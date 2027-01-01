#pragma once
// Non-UI state machines for Synth Memory bulk transfers (Bank Export, Bank Import)
// and occupancy lookup (Store in Synth). Plain C++ with zero JUCE dependency so it
// can be tested deterministically against LocalLink::virtualG2() (X-10, X-11, X-12).

#include "g2/proto/link.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace g2ui {

// Returns the name of the existing entry occupying (type, bank, prog) in flash, or nullopt if empty.
inline std::optional<std::string> flashOccupantName(const g2::proto::SynthState& state, int type, g2::u8 bank, g2::u8 prog)
{
    if (type < 0 || type > 1)
        return std::nullopt;
    for (const auto& entry : state.flash[static_cast<std::size_t>(type)])
        if (entry.bank == bank && entry.prog == prog)
            return entry.name;
    return std::nullopt;
}

inline bool flashResultAccepted(const g2::proto::FlashResult& r)
{
    // CFlashData::HandleFlashCommandResult 0x11b062: 0, 2 and 5 are accepted.
    return r.result == 0 || r.result == 2 || r.result == 5;
}

// Selects an inactive background slot for Patch Bank Import in Patch Mode (!perfMode)
// whenever `requestedSlot` is the currently audible `focusedSlot`, preventing transient
// drone/sequencer patches from sounding through the DACs and preserving the focused slot.
inline int chooseBankImportScratchSlot(int requestedSlot, int focusedSlot, bool perfMode)
{
    const int req = (requestedSlot >= 0 && requestedSlot < 4) ? requestedSlot : 0;
    if (perfMode)
        return req;
    const int focus = (focusedSlot >= 0 && focusedSlot < 4) ? focusedSlot : 0;
    return (req == focus) ? ((focus + 3) % 4) : req;
}

// ---- Bank Export (X-12) ----------------------------------------------------
// Captures the scratch slot once, waits for a real slot/performance arrival event
// (NOT stateRevision(), which also moves on knob turns and LEDs), verifies the
// loaded name matches the requested flash entry, and treats timeouts as errors
// without writing a file.
class BankExportMachine {
public:
    struct Item {
        g2::u8 prog = 0;
        std::string name;
    };

    using LoadFn = std::function<void(int slot, g2::u8 bank, g2::u8 prog)>;
    using WritePatchFn = std::function<bool(const Item&, const g2::Patch&)>;
    using WritePerfFn = std::function<bool(const Item&, const g2::Performance&)>;

    void start(int type, int scratchSlot, g2::u8 bank, std::vector<Item> items, std::uint64_t timeoutMs = 5000)
    {
        type_ = type;
        scratchSlot_ = scratchSlot;
        bank_ = bank;
        items_ = std::move(items);
        timeoutMs_ = timeoutMs;
        index_ = 0;
        succeeded_ = 0;
        failed_ = 0;
        waiting_ = false;
        arrived_ = false;
        startedAtMs_ = 0;
        active_ = !items_.empty();
    }

    void cancel()
    {
        active_ = false;
        waiting_ = false;
        arrived_ = false;
    }

    // Call ONLY from SynthLink::Listener::slotChanged(slot) / performanceChanged().
    void onSlotChanged(int slot)
    {
        if (active_ && waiting_ && type_ == 0 && slot == scratchSlot_)
            arrived_ = true;
    }

    void onPerformanceChanged()
    {
        if (active_ && waiting_ && type_ == 1)
            arrived_ = true;
    }

    // Advances one step. Returns true while still running; false once complete/inactive.
    bool tick(std::uint64_t nowMs, const g2::proto::SynthState& state,
              const LoadFn& sendLoad, const WritePatchFn& writePatch, const WritePerfFn& writePerf)
    {
        if (!active_)
            return false;
        if (!waiting_) {
            if (index_ >= items_.size()) {
                active_ = false;
                return false;
            }
            const auto& item = items_[index_];
            arrived_ = false;
            startedAtMs_ = nowMs;
            waiting_ = true;
            sendLoad(type_ == 0 ? scratchSlot_ : static_cast<int>(g2::proto::kSlotSynth), bank_, item.prog);
            return true;
        }

        const auto& item = items_[index_];
        if (arrived_) {
            const std::string& loadedName = (type_ == 0)
                ? state.slots[static_cast<std::size_t>(scratchSlot_)].name
                : state.perfName;
            if (loadedName == item.name) {
                bool ok = false;
                if (type_ == 0)
                    ok = writePatch(item, state.slots[static_cast<std::size_t>(scratchSlot_)].patch);
                else
                    ok = writePerf(item, state.performance());
                if (ok)
                    ++succeeded_;
                else
                    ++failed_;
                waiting_ = false;
                arrived_ = false;
                ++index_;
                if (index_ >= items_.size())
                    active_ = false;
                return active_;
            }
            // Arrived event belonged to an unrelated load (name mismatch); keep waiting until timeout.
            arrived_ = false;
        }

        if (nowMs >= startedAtMs_ && nowMs - startedAtMs_ >= timeoutMs_) {
            // Timeout is an error: write NO file! (X-12)
            ++failed_;
            waiting_ = false;
            arrived_ = false;
            ++index_;
            if (index_ >= items_.size())
                active_ = false;
        }
        return active_;
    }

    bool active() const { return active_; }
    bool waiting() const { return waiting_; }
    int type() const { return type_; }
    int scratchSlot() const { return scratchSlot_; }
    g2::u8 bank() const { return bank_; }
    std::size_t index() const { return index_; }
    std::size_t total() const { return items_.size(); }
    int succeeded() const { return succeeded_; }
    int failed() const { return failed_; }
    const Item* currentItem() const { return index_ < items_.size() ? &items_[index_] : nullptr; }

private:
    int type_ = 0;
    int scratchSlot_ = 0;
    g2::u8 bank_ = 0;
    std::uint64_t timeoutMs_ = 5000;
    std::vector<Item> items_;
    std::size_t index_ = 0;
    int succeeded_ = 0;
    int failed_ = 0;
    bool active_ = false;
    bool waiting_ = false;
    bool arrived_ = false;
    std::uint64_t startedAtMs_ = 0;
};

// ---- Bank Import (X-10) ----------------------------------------------------
// Counts occupied destinations up front so the UI can confirm before overwriting,
// advances on actual FlashResult answers (NOT a blind 450 ms timer), and reports
// accepted stores vs failures accurately.
class BankImportMachine {
public:
    struct Item {
        g2::u8 prog = 0;
        std::string name;
    };

    using SendStoreFn = std::function<bool(const Item&, int scratchSlot, g2::u8 bank)>;

    static std::size_t countOccupied(const g2::proto::SynthState& state, int type, g2::u8 bank,
                                     const std::vector<Item>& items)
    {
        std::size_t n = 0;
        for (const auto& item : items)
            if (flashOccupantName(state, type, bank, item.prog).has_value())
                ++n;
        return n;
    }

    void start(int type, int scratchSlot, g2::u8 bank, std::vector<Item> items, std::uint64_t timeoutMs = 5000)
    {
        type_ = type;
        scratchSlot_ = scratchSlot;
        bank_ = bank;
        items_ = std::move(items);
        timeoutMs_ = timeoutMs;
        index_ = 0;
        succeeded_ = 0;
        failed_ = 0;
        waiting_ = false;
        startedAtMs_ = 0;
        lastFailure_.clear();
        active_ = !items_.empty();
    }

    void cancel()
    {
        active_ = false;
        waiting_ = false;
    }

    // Call from SynthLink::Listener::flashResult().
    void onFlashResult(const g2::proto::FlashResult& r)
    {
        if (!active_ || !waiting_)
            return;
        if (flashResultAccepted(r)) {
            ++succeeded_;
        } else {
            ++failed_;
            const char* text = g2::proto::flashResultText(r.result);
            lastFailure_ = (text && *text) ? std::string(text) : "Flash store refused";
        }
        waiting_ = false;
        ++index_;
        if (index_ >= items_.size())
            active_ = false;
    }

    // Advances one step. Returns true while active.
    bool tick(std::uint64_t nowMs, const SendStoreFn& sendStore)
    {
        if (!active_)
            return false;
        if (!waiting_) {
            if (index_ >= items_.size()) {
                active_ = false;
                return false;
            }
            const auto& item = items_[index_];
            startedAtMs_ = nowMs;
            if (!sendStore(item, scratchSlot_, bank_)) {
                ++failed_;
                lastFailure_ = "Could not queue store for \"" + item.name + "\"";
                ++index_;
                if (index_ >= items_.size())
                    active_ = false;
                return active_;
            }
            waiting_ = true;
            return true;
        }
        if (nowMs >= startedAtMs_ && nowMs - startedAtMs_ >= timeoutMs_) {
            ++failed_;
            lastFailure_ = "Timed out waiting for synth flash reply";
            waiting_ = false;
            ++index_;
            if (index_ >= items_.size())
                active_ = false;
        }
        return active_;
    }

    bool active() const { return active_; }
    bool waiting() const { return waiting_; }
    int type() const { return type_; }
    int scratchSlot() const { return scratchSlot_; }
    g2::u8 bank() const { return bank_; }
    std::size_t index() const { return index_; }
    std::size_t total() const { return items_.size(); }
    int succeeded() const { return succeeded_; }
    int failed() const { return failed_; }
    const std::string& lastFailure() const { return lastFailure_; }
    const Item* currentItem() const { return index_ < items_.size() ? &items_[index_] : nullptr; }

private:
    int type_ = 0;
    int scratchSlot_ = 0;
    g2::u8 bank_ = 0;
    std::uint64_t timeoutMs_ = 5000;
    std::vector<Item> items_;
    std::size_t index_ = 0;
    int succeeded_ = 0;
    int failed_ = 0;
    bool active_ = false;
    bool waiting_ = false;
    std::uint64_t startedAtMs_ = 0;
    std::string lastFailure_;
};

} // namespace g2ui
