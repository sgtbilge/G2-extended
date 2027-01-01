// How an editor talks to a G2. The editor codes against SynthLink; behind it
// is either the connection itself (LocalLink: a Client on a transport in this
// process) or the g2bridge process that owns the USB device and serves every
// editor (the stand-alone app and each plugin instance) at once (BridgeLink,
// bridge/include/g2/bridge/bridge_link.hpp, in the g2bridgelib library).
//
// Like Client, a link is single-threaded: the editor calls tick() regularly
// (e.g. 100 times a second) on its own thread, and listener callbacks come
// from there. A LocalLink applies the editor's own edits to state() at once;
// a BridgeLink's state() shows them after the next tick().
#pragma once

#include "g2/proto/client.hpp"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace g2::proto {

class Emulator;

// Front-panel continuous controls synced over links that support panel wheels (e.g. BridgeLink -> Emulated G2).
enum class PanelAnalogControl : u8 {
    PitchStick = 0,   // 0..1, 0.5 = center (spring-driven)
    ModWheel = 1,     // 0..1 (non-sprung stone wheel)
    GlobalWheel1 = 2, // 0..1 (non-sprung stone wheel, G2X)
    GlobalWheel2 = 3, // 0..1 (non-sprung stone wheel, G2X)
};

constexpr bool isValidPanelAnalogControl(u8 v)
{
    return v <= static_cast<u8>(PanelAnalogControl::GlobalWheel2);
}

struct PanelWheels {
    bool valid = false;
    float modWheel = 0.5f;
    float globalWheel1 = 0.5f;
    float globalWheel2 = 0.5f;
    float pitchStick = 0.5f; // spring-driven: 0.5 = center (never persisted)
};

// Live front-panel visual state (67 LEDs, 8x15 knob LED rings, 5x2 LCD lines) streamed
// from a host running the emulated Nord G2 so remote tablet companions mirror the exact
// OS-driven LEDs, rings, and LCDs bit-for-bit. LED bit indices 0..66 match g2ui::PanelLed.
struct PanelMirrorState {
    bool valid = false;
    std::uint64_t ledMaskLo = 0;               // LEDs 0..63
    std::uint64_t ledMaskHi = 0;               // LEDs 64..127 (64=ModWheel, 65=GlobalWheel1, 66=GlobalWheel2)
    std::array<std::uint16_t, 8> ringMasks{};  // 15-bit LED collar per knob (bits 0..14)
    bool hasDisplays = false;
    std::array<std::array<std::string, 2>, 5> displayLines{}; // 5 LCDs x 2 rows

    bool led(std::size_t index) const
    {
        if (index < 64)
            return ((ledMaskLo >> index) & 1ULL) != 0;
        if (index < 128)
            return ((ledMaskHi >> (index - 64)) & 1ULL) != 0;
        return false;
    }

    void setLed(std::size_t index, bool on)
    {
        if (index < 64) {
            if (on)
                ledMaskLo |= (1ULL << index);
            else
                ledMaskLo &= ~(1ULL << index);
        } else if (index < 128) {
            const auto b = index - 64;
            if (on)
                ledMaskHi |= (1ULL << b);
            else
                ledMaskHi &= ~(1ULL << b);
        }
    }

    bool operator==(const PanelMirrorState&) const = default;
};

// Optional panel-wheel / pitch-stick capability exposed via SynthLink::panelControl() (X-43).
class PanelControl {
public:
    virtual ~PanelControl() = default;
    virtual const PanelWheels& panelWheels() const = 0;
    virtual void setPanelAnalog(PanelAnalogControl control, float value) = 0;
};

class SynthLink {
public:
    using Listener = Client::Listener;

    virtual ~SynthLink() = default;
    virtual void setListener(Listener* listener) = 0;
    virtual void tick() = 0;

    virtual PanelControl* panelControl() { return nullptr; }
    virtual const PanelControl* panelControl() const { return nullptr; }

    virtual Status status() const = 0;
    bool connected() const { return status() == Status::Connected; }
    virtual bool synced() const = 0;
    // "G2 V1.50" when connected, else the status text.
    virtual std::string statusLine() const = 0;
    // The mirror of the synth: performance, slots' patches, settings, LEDs.
    virtual const SynthState& state() const = 0;
    // Monotonically incremented whenever state() changes.
    virtual std::uint64_t stateRevision() const { return 0; }

    virtual void restart() = 0;
    virtual void resync() = 0;
    virtual void resyncSlot(int slot) = 0;

    // The same calls as Client (see client.hpp).
    virtual void sendPatch(int slot, const Patch& patch, const std::string& name) = 0;
    virtual void sendPerformance(const Performance& perf, const std::string& name,
                                 std::optional<bool> performanceMode = std::nullopt) = 0;
    virtual void setParam(int slot, Location loc, u8 module, u8 param, u8 value, u8 variation) = 0;
    virtual void selectParam(int slot, Location loc, u8 module, u8 param) = 0;
    virtual void setMorph(int slot, Location loc, u8 module, u8 param, u8 group, int range, u8 variation,
                          bool dragging) = 0;
    virtual void selectVariation(int slot, u8 variation) = 0;
    virtual void copyVariation(int slot, u8 from, u8 to) = 0;
    virtual void setMode(int slot, Location loc, u8 module, u8 mode, u8 value) = 0;
    virtual void assignKnob(int slot, int knob, Location loc, u8 module, u8 param) = 0;
    virtual void deassignKnob(int slot, int knob) = 0;
    virtual void assignMidiCc(int slot, u8 cc, Location loc, u8 module, u8 param) = 0;
    virtual void deassignMidiCc(int slot, u8 cc) = 0;
    virtual void selectSlot(int slot) = 0;
    virtual void loadFromFlash(int slot, u8 bank, u8 prog) = 0;
    virtual void storeToFlash(int slot, u8 bank, u8 prog) = 0;
    virtual void storeToFlashBulk(int slot, u8 bank, u8 prog) { storeToFlash(slot, bank, prog); }
    virtual void refreshFlashNames() {}
    virtual void deleteFromFlash(u8 /*type*/, u8 /*bank*/, u8 /*prog*/) {}
    virtual void deleteFlashBank(u8 /*type*/, u8 /*bank*/) {}
    virtual void dumpOne() {}
    virtual void playNote(u8 note, bool on) = 0;
    // The synth settings (Client::setSynthSettings).
    virtual void setSynthSettings(const SynthSettings& settings) { (void)settings; }
    virtual void edit(int slot, std::vector<Molecule> molecules) = 0;
};

// A Client on a transport owned by the link, timed by the steady clock.
class LocalLink final : public SynthLink {
public:
    LocalLink(std::unique_ptr<Transport> transport, Client::Options options = {});
    ~LocalLink() override;

    // A link to a virtual G2 (the emulator, in this process): for trying the
    // synth features without hardware, and for tests.
    static std::unique_ptr<LocalLink> virtualG2();
    // The virtual G2 of a link made by virtualG2(), else nullptr.
    Emulator* emulator() { return emulator_.get(); }

    Client& client() { return client_; }

    void setListener(Listener* listener) override { client_.setListener(listener); }
    void tick() override { client_.tick(); }
    Status status() const override { return client_.status(); }
    bool synced() const override { return client_.synced(); }
    std::string statusLine() const override { return client_.statusLine(); }
    const SynthState& state() const override { return client_.state(); }
    std::uint64_t stateRevision() const override { return client_.stateRevision(); }
    void restart() override { client_.restart(); }
    void resync() override { client_.resync(); }
    void resyncSlot(int slot) override { client_.resyncSlot(slot); }

    void sendPatch(int slot, const Patch& patch, const std::string& name) override { client_.sendPatch(slot, patch, name); }
    void sendPerformance(const Performance& perf, const std::string& name,
                         std::optional<bool> performanceMode = std::nullopt) override
    {
        client_.sendPerformance(perf, name, performanceMode);
    }
    void setParam(int slot, Location loc, u8 module, u8 param, u8 value, u8 variation) override
    {
        client_.setParam(slot, loc, module, param, value, variation);
    }
    void selectParam(int slot, Location loc, u8 module, u8 param) override { client_.selectParam(slot, loc, module, param); }
    void setMorph(int slot, Location loc, u8 module, u8 param, u8 group, int range, u8 variation, bool dragging) override
    {
        client_.setMorph(slot, loc, module, param, group, range, variation, dragging);
    }
    void selectVariation(int slot, u8 variation) override { client_.selectVariation(slot, variation); }
    void copyVariation(int slot, u8 from, u8 to) override { client_.copyVariation(slot, from, to); }
    void setMode(int slot, Location loc, u8 module, u8 mode, u8 value) override { client_.setMode(slot, loc, module, mode, value); }
    void assignKnob(int slot, int knob, Location loc, u8 module, u8 param) override
    {
        client_.assignKnob(slot, knob, loc, module, param);
    }
    void deassignKnob(int slot, int knob) override { client_.deassignKnob(slot, knob); }
    void assignMidiCc(int slot, u8 cc, Location loc, u8 module, u8 param) override
    {
        client_.assignMidiCc(slot, cc, loc, module, param);
    }
    void deassignMidiCc(int slot, u8 cc) override { client_.deassignMidiCc(slot, cc); }
    void selectSlot(int slot) override { client_.selectSlot(slot); }
    void loadFromFlash(int slot, u8 bank, u8 prog) override { client_.loadFromFlash(slot, bank, prog); }
    void storeToFlash(int slot, u8 bank, u8 prog) override { client_.storeToFlash(slot, bank, prog, true); }
    void storeToFlashBulk(int slot, u8 bank, u8 prog) override { client_.storeToFlash(slot, bank, prog, false); }
    void refreshFlashNames() override { client_.refreshFlashNames(); }
    void deleteFromFlash(u8 type, u8 bank, u8 prog) override { client_.deleteFromFlash(type, bank, prog); }
    void deleteFlashBank(u8 type, u8 bank) override { client_.deleteFlashBank(type, bank); }
    void dumpOne() override { client_.dumpOne(); }
    void playNote(u8 note, bool on) override { client_.playNote(note, on); }
    void setSynthSettings(const SynthSettings& settings) override { client_.setSynthSettings(settings); }
    void edit(int slot, std::vector<Molecule> molecules) override { client_.edit(slot, std::move(molecules)); }

private:
    std::shared_ptr<Emulator> emulator_; // virtualG2() only; outlives the transport
    std::unique_ptr<Transport> transport_;
    SteadyClock clock_;
    Client client_;
};

} // namespace g2::proto
