#include "g2/bridge/bridge_usb_adapter.hpp"

#include "g2/proto/bubble.hpp"
#include "g2/proto/emulator.hpp"
#include "g2/proto/frame.hpp"
#include "g2/proto/molecules.hpp"
#include "g2/proto/sections.hpp"
#include "g2/proto/state.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace g2::bridge {
namespace {

template <class... F>
struct Overloaded : F... {
    using F::operator()...;
};
template <class... F>
Overloaded(F...) -> Overloaded<F...>;

void copySlotExtras(g2::proto::SlotState& dst, const g2::proto::SlotState& src)
{
    dst.page = src.page;
    dst.focus = src.focus;
    dst.load = src.load;
    dst.leds = src.leds;
    dst.meters = src.meters;
}

} // namespace

struct BridgeUsbAdapter::Impl final : private g2::proto::SynthLink::Listener {
    struct UsbOutItem {
        bool isBulk = false;
        std::vector<std::uint8_t> bytes;
    };

    struct PendingFlashReply {
        enum class Kind : std::uint8_t { Store, DeleteSingle, DeleteBank };
        Kind kind = Kind::Store;
        g2::u8 hdrSlot = 0;
        g2::u8 sourceSlot = 0;
        bool isVoid = true;
        g2::u8 type = 0;
        g2::u8 bank = 0;
        g2::u8 prog = 0;
    };

    using BridgeOp = std::function<void(g2::proto::SynthLink&)>;

    BridgeLink bridgeLink;
    bool injectZlps = true;
    std::atomic<bool> ready{false};

    mutable std::mutex mutex;
    g2::proto::Emulator emu;
    std::deque<UsbOutItem> outboundQueue;
    std::vector<std::uint8_t> partialBytes;
    std::deque<BridgeOp> pendingBridgeOps;
    std::optional<PendingFlashReply> pendingFlash;
    std::array<std::uint64_t, 4> syncedSlotSnapRev{};
    std::array<std::uint64_t, 4> syncedSlotMutRev{};

    Impl(BridgeLink::Options opts, bool zlps)
        : bridgeLink(std::move(opts)), injectZlps(zlps)
    {
        bridgeLink.setListener(this);
    }

    ~Impl() override
    {
        bridgeLink.setListener(nullptr);
    }

    void pushDeliveryLocked(g2::proto::Delivery d)
    {
        outboundQueue.push_back({false, std::vector<std::uint8_t>(d.interrupt.begin(), d.interrupt.end())});
        if ((d.interrupt[0] & 0x03u) == 1u) {
            if (injectZlps) {
                outboundQueue.push_back({true, {}});
                outboundQueue.push_back({true, {}});
            }
            outboundQueue.push_back({true, std::move(d.bulk)});
        }
    }

    void pushCustomMessageLocked(g2::u8 hdr, g2::u8 session, const std::vector<g2::proto::Molecule>& molecules)
    {
        auto msg = g2::proto::deviceMessage(hdr, session, g2::proto::encode(molecules));
        pushDeliveryLocked(g2::proto::deliver(msg, msg.size() > g2::proto::kMaxEmbedded));
    }

    void drainEmulatorOutgoingLocked()
    {
        while (!emu.outgoing().empty()) {
            auto d = std::move(emu.outgoing().front());
            emu.outgoing().pop_front();
            pushDeliveryLocked(std::move(d));
        }
    }

    std::uint16_t flashUsageLocked()
    {
        const auto total = emu.flash()[0].size() + emu.flash()[1].size();
        return static_cast<std::uint16_t>(total * 1000 / (40 * 128));
    }

    void syncFlashNamesLocked(const g2::proto::SynthState& src, g2::u8 type)
    {
        if (type > 1)
            return;
        auto& dstMap = emu.flash()[type];
        std::map<std::pair<g2::u8, g2::u8>, g2::proto::Emulator::FlashEntry> next;
        for (const auto& fn : src.flash[type]) {
            g2::proto::Emulator::FlashEntry entry;
            entry.name = fn.name;
            entry.category = fn.category;
            if (const auto it = dstMap.find({fn.bank, fn.prog}); it != dstMap.end())
                entry.file = it->second.file;
            next.emplace(std::make_pair(fn.bank, fn.prog), std::move(entry));
        }
        dstMap = std::move(next);
    }

    void syncSynthFieldsLocked(const g2::proto::SynthState& src)
    {
        emu.version() = src.version;
        emu.state().settings = src.settings;
        emu.state().voices = src.voices;
        emu.state().voicesReceived = src.voicesReceived;
        emu.state().clock = src.clock;
        emu.state().midiLearn = src.midiLearn;
        emu.state().flashUsage = src.flashUsage;
    }

    void syncFullStateLocked(const g2::proto::SynthState& src, bool emitRelease)
    {
        syncSynthFieldsLocked(src);
        syncFlashNamesLocked(src, 0);
        syncFlashNamesLocked(src, 1);

        if (emitRelease) {
            emu.loadPerformance(src.performance(), src.perfName);
        } else {
            const auto prevPerfSess = emu.state().perfSession;
            std::array<g2::u8, 4> prevSlotSess{};
            for (int i = 0; i < g2::proto::kSlots; ++i)
                prevSlotSess[static_cast<std::size_t>(i)] = emu.state().slots[static_cast<std::size_t>(i)].session;
            emu.state().setPerformance(src.performance(), src.perfName);
            emu.state().perfSession = static_cast<g2::u8>((src.perfSessionKnown ? src.perfSession : prevPerfSess) & g2::proto::kSessionMask);
            emu.state().perfSessionKnown = true;
            for (int i = 0; i < g2::proto::kSlots; ++i) {
                const auto idx = static_cast<std::size_t>(i);
                emu.state().slots[idx].session = static_cast<g2::u8>(
                    (src.slots[idx].sessionKnown ? src.slots[idx].session : prevSlotSess[idx]) & g2::proto::kSessionMask);
                emu.state().slots[idx].sessionKnown = true;
            }
        }
        emu.state().slotFocus = src.slotFocus;
        emu.state().globalPage = src.globalPage;
        emu.state().slotEnabled = src.slotEnabled;
        emu.state().keyboardEnabled = src.keyboardEnabled;
        for (int i = 0; i < g2::proto::kSlots; ++i) {
            const auto idx = static_cast<std::size_t>(i);
            copySlotExtras(emu.state().slots[idx], src.slots[idx]);
            syncedSlotSnapRev[idx] = bridgeLink.slotSnapshotRevision(i);
            syncedSlotMutRev[idx] = bridgeLink.slotMutationRevision(i);
        }
        drainEmulatorOutgoingLocked();
    }

    g2::u8 replySessionForLocked(g2::u8 slot, bool isVoid, std::size_t count) const
    {
        if (isVoid)
            return static_cast<g2::u8>(g2::proto::kVoidSession | (count & g2::proto::kSessionMask));
        return slot < g2::proto::kSlots ? emu.state().slots[slot].session : emu.state().perfSession;
    }

    void handleUsbFrameLocked(std::span<const std::uint8_t> frame)
    {
        using namespace g2::proto;
        const auto f = parseHostFrame(frame);
        if (!f) {
            emu.receive(frame);
            drainEmulatorOutgoingLocked();
            return;
        }
        if (f->versionRequest) {
            emu.receive(frame);
            drainEmulatorOutgoingLocked();
            return;
        }
        if (f->realtime()) {
            const u8 slot = f->slot();
            const bool sessionOk = (slot < kSlots && f->session == emu.state().slots[slot].session);
            emu.receive(frame);
            drainEmulatorOutgoingLocked();
            if (!sessionOk)
                return;
            for (const auto& mol : decode(f->molecules)) {
                std::visit(
                    Overloaded{
                        [&](const ParamChange& m) {
                            const auto loc = static_cast<g2::Location>(m.location);
                            pendingBridgeOps.push_back([=](SynthLink& l) {
                                l.setParam(slot, loc, m.module, m.param, m.value, m.variation);
                            });
                        },
                        [&](const ParamFocus& m) {
                            const auto loc = static_cast<g2::Location>(m.location);
                            pendingBridgeOps.push_back([=](SynthLink& l) {
                                l.selectParam(slot, loc, m.module, m.param);
                            });
                        },
                        [&](const MorphChange& m) {
                            const auto loc = static_cast<g2::Location>(m.location);
                            pendingBridgeOps.push_back([=](SynthLink& l) {
                                l.setMorph(slot, loc, m.module, m.param, m.morph, m.range, m.variation, true);
                            });
                        },
                        [&](const auto&) {},
                    },
                    mol);
            }
            return;
        }

        // Non-realtime bubble (may span multiple frames).
        if (!(f->hdr & kBubbleEnd)) {
            partialBytes.insert(partialBytes.end(), f->molecules.begin(), f->molecules.end());
            emu.receive(frame);
            drainEmulatorOutgoingLocked();
            return;
        }

        std::vector<u8> bubbleBytes;
        if (!partialBytes.empty()) {
            bubbleBytes = std::move(partialBytes);
            partialBytes.clear();
            bubbleBytes.insert(bubbleBytes.end(), f->molecules.begin(), f->molecules.end());
        } else {
            bubbleBytes = f->molecules;
        }

        const u8 slot = f->slot();
        const bool isVoid = f->voidSession();
        const auto molecules = decode(bubbleBytes);

        // Intercept flash load / store / delete commands so they execute against the real
        // BridgeServer / EmulatedSoundEngine flash image instead of an empty local map.
        if (molecules.size() == 1) {
            if (const auto* fc = std::get_if<FlashCommand>(&molecules.front())) {
                const u8 type = (fc->slot == kSlotSynth) ? 1 : 0;
                if (fc->id == id::FlashLoad) {
                    const int targetSlot = fc->slot;
                    const u8 bank = fc->bank;
                    const u8 prog = fc->prog;
                    pendingBridgeOps.push_back([=](SynthLink& l) { l.loadFromFlash(targetSlot, bank, prog); });
                    const std::vector<Molecule> rep{Ack{}};
                    pushCustomMessageLocked(static_cast<u8>(kResponse | slot), replySessionForLocked(slot, isVoid, rep.size()), rep);
                    return;
                }
                if (fc->id == id::FlashStore) {
                    if (emu.state().settings.memoryProtect) {
                        emu.receive(frame);
                        drainEmulatorOutgoingLocked();
                        return;
                    }
                    pendingFlash = PendingFlashReply{PendingFlashReply::Kind::Store, slot, fc->slot, isVoid, type, fc->bank, fc->prog};
                    const int targetSlot = fc->slot;
                    const u8 bank = fc->bank;
                    const u8 prog = fc->prog;
                    pendingBridgeOps.push_back([=](SynthLink& l) { l.storeToFlash(targetSlot, bank, prog); });
                    return;
                }
            } else if (const auto* fd = std::get_if<FlashDelete>(&molecules.front())) {
                if (emu.state().settings.memoryProtect) {
                    emu.receive(frame);
                    drainEmulatorOutgoingLocked();
                    return;
                }
                pendingFlash = PendingFlashReply{PendingFlashReply::Kind::DeleteSingle, slot, slot, isVoid, static_cast<u8>(fd->type & 1u), fd->bank, fd->prog};
                const u8 type = fd->type;
                const u8 bank = fd->bank;
                const u8 prog = fd->prog;
                pendingBridgeOps.push_back([=](SynthLink& l) { l.deleteFromFlash(type, bank, prog); });
                return;
            } else if (const auto* fdr = std::get_if<FlashDeleteRange>(&molecules.front())) {
                if (fdr->id == id::FlashDeleteRange) {
                    if (emu.state().settings.memoryProtect) {
                        const std::vector<Molecule> rep{FlashResult{static_cast<u8>(fdr->type & 1u), fdr->bank1, 0, fdr->origin, 4}};
                        pushCustomMessageLocked(static_cast<u8>(kResponse | slot), replySessionForLocked(slot, isVoid, rep.size()), rep);
                        return;
                    }
                    pendingFlash = PendingFlashReply{PendingFlashReply::Kind::DeleteBank, slot, slot, isVoid, static_cast<u8>(fdr->type & 1u), fdr->bank1, 0};
                    const u8 type = fdr->type;
                    const u8 bank = fdr->bank1;
                    pendingBridgeOps.push_back([=](SynthLink& l) { l.deleteFlashBank(type, bank); });
                    return;
                }
            }
        }

        const bool upload = !molecules.empty() && std::holds_alternative<DumpDestination>(molecules.front());
        if (upload && slot < kSlots) {
            const u8 prevSess = emu.state().slots[slot].session;
            emu.receive(frame);
            drainEmulatorOutgoingLocked();
            if (emu.state().slots[slot].session != prevSess) {
                g2::Patch uploadedPatch = emu.state().slots[slot].patch;
                std::string uploadedName = emu.state().slots[slot].name;
                pendingBridgeOps.push_back([slot, p = std::move(uploadedPatch), n = std::move(uploadedName)](SynthLink& l) {
                    l.sendPatch(slot, p, n);
                });
            }
            return;
        }
        if (upload && molecules.size() >= 2 && std::holds_alternative<CompletePerformance>(molecules[1])) {
            const u8 prevPerfSess = emu.state().perfSession;
            emu.receive(frame);
            drainEmulatorOutgoingLocked();
            if (emu.state().perfSession != prevPerfSess) {
                g2::Performance uploadedPerf = emu.state().performance();
                std::string uploadedName = emu.state().perfName;
                pendingBridgeOps.push_back([pf = std::move(uploadedPerf), n = std::move(uploadedName)](SynthLink& l) {
                    l.sendPerformance(pf, n, std::nullopt);
                });
            }
            return;
        }

        const bool sessionOk = isVoid || (slot < kSlots ? f->session == emu.state().slots[slot].session
                                                        : f->session == emu.state().perfSession);
        emu.receive(frame);
        drainEmulatorOutgoingLocked();
        if (!sessionOk)
            return;

        std::vector<Molecule> forwardEdits;
        auto flushEdits = [&] {
            if (forwardEdits.empty())
                return;
            auto batch = std::move(forwardEdits);
            forwardEdits.clear();
            pendingBridgeOps.push_back([slot, m = std::move(batch)](SynthLink& l) mutable {
                l.edit(slot, std::move(m));
            });
        };

        for (const auto& mol : molecules) {
            std::visit(
                Overloaded{
                    [&](const Request& r) {
                        if (r.id == id::DumpOneRequest) {
                            flushEdits();
                            pendingBridgeOps.push_back([](SynthLink& l) { l.dumpOne(); });
                        }
                    },
                    [&](const LocationRequest&) {},
                    [&](const SessionRequest&) {},
                    [&](const EditorSync&) {},
                    [&](const FlashCommand&) {},
                    [&](const SynthData& m) {
                        flushEdits();
                        const auto settings = m.settings;
                        pendingBridgeOps.push_back([settings](SynthLink& l) { l.setSynthSettings(settings); });
                    },
                    [&](const PerformanceMode& m) {
                        flushEdits();
                        auto settings = emu.state().settings;
                        settings.perfMode = (m.perfMode != 0);
                        pendingBridgeOps.push_back([settings](SynthLink& l) { l.setSynthSettings(settings); });
                    },
                    [&](const PlayNote& m) {
                        flushEdits();
                        const u8 note = m.note;
                        const bool on = !m.off;
                        pendingBridgeOps.push_back([note, on](SynthLink& l) { l.playNote(note, on); });
                    },
                    [&](const SlotFocus& m) {
                        if (m.slot < kSlots) {
                            flushEdits();
                            const int s = m.slot;
                            pendingBridgeOps.push_back([s](SynthLink& l) { l.selectSlot(s); });
                        }
                    },
                    [&](const auto& m) {
                        forwardEdits.push_back(m);
                    },
                },
                mol);
        }
        flushEdits();
    }

    // ---- SynthLink::Listener (events from desktop G2-extended / Emulated G2) ----

    void statusChanged(g2::proto::Status s) override
    {
        if (s != g2::proto::Status::Connected) {
            ready.store(false, std::memory_order_release);
            std::lock_guard<std::mutex> lock(mutex);
            outboundQueue.clear();
            partialBytes.clear();
            pendingFlash.reset();
            emu.outgoing().clear();
        }
    }

    void synced() override
    {
        std::lock_guard<std::mutex> lock(mutex);
        syncFullStateLocked(bridgeLink.state(), /*emitRelease=*/false);
        ready.store(true, std::memory_order_release);
    }

    void slotChanged(int slot) override
    {
        if (!ready.load(std::memory_order_acquire) || slot < 0 || slot >= g2::proto::kSlots)
            return;
        std::lock_guard<std::mutex> lock(mutex);
        const auto idx = static_cast<std::size_t>(slot);
        const auto nowSnapRev = bridgeLink.slotSnapshotRevision(slot);
        const auto& srcSlot = bridgeLink.state().slots[idx];
        if (nowSnapRev == syncedSlotSnapRev[idx]
            && emu.state().slots[idx].name == srcSlot.name) {
            copySlotExtras(emu.state().slots[idx], srcSlot);
            return;
        }
        syncedSlotSnapRev[idx] = nowSnapRev;
        syncedSlotMutRev[idx] = bridgeLink.slotMutationRevision(slot);
        emu.loadPatch(static_cast<g2::u8>(slot), srcSlot.patch, srcSlot.name);
        copySlotExtras(emu.state().slots[idx], srcSlot);
        emu.state().perfHeader.slots[idx].patchName = srcSlot.name;
        drainEmulatorOutgoingLocked();
    }

    void synthChanged() override
    {
        if (!ready.load(std::memory_order_acquire))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        const auto& src = bridgeLink.state();
        syncSynthFieldsLocked(src);
        std::vector<g2::proto::Molecule> news{
            g2::proto::SynthData{src.settings},
            g2::proto::Voices{src.voices},
            g2::proto::ClockInfo{src.clock},
        };
        emu.notify(g2::proto::kSlotSynth, std::move(news));
        drainEmulatorOutgoingLocked();
    }

    void performanceChanged() override
    {
        if (!ready.load(std::memory_order_acquire))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        const auto& src = bridgeLink.state();
        bool anySlotSnapshotChanged = false;
        for (int i = 0; i < g2::proto::kSlots; ++i) {
            if (bridgeLink.slotSnapshotRevision(i) != syncedSlotSnapRev[static_cast<std::size_t>(i)]) {
                anySlotSnapshotChanged = true;
                break;
            }
        }
        if (anySlotSnapshotChanged) {
            syncFullStateLocked(src, /*emitRelease=*/true);
            return;
        }

        // Lightweight performance header / focus / slot enable change: update state & notify without re-uploading 4 patches.
        emu.state().perfName = src.perfName;
        emu.state().perfHeader = src.perfHeader;
        emu.state().globalKnobs = src.globalKnobs;
        emu.state().slotFocus = src.slotFocus;
        emu.state().globalPage = src.globalPage;
        emu.state().slotEnabled = src.slotEnabled;
        emu.state().keyboardEnabled = src.keyboardEnabled;

        auto header = emu.state().perfHeader;
        for (int i = 0; i < g2::proto::kSlots; ++i)
            header.slots[static_cast<std::size_t>(i)].patchName = emu.state().slots[static_cast<std::size_t>(i)].name;

        std::vector<g2::proto::Molecule> news{
            g2::proto::SlotFlags{g2::proto::id::SlotSelection, src.slotEnabled},
            g2::proto::SlotFocus{src.slotFocus},
            g2::proto::SlotFlags{g2::proto::id::KeyboardFocus, src.keyboardEnabled},
            g2::proto::PageFocus{g2::proto::id::GlobalPageFocus, src.globalPage},
            g2::proto::NameDump{g2::proto::id::PerfName, src.perfName},
            g2::proto::SectionDump{g2::file::Section{g2::file::kPerfHeader, header, 0, {}}},
        };
        emu.notify(g2::proto::kSlotSynth, std::move(news));
        drainEmulatorOutgoingLocked();
    }

    void flashNamesChanged(g2::u8 type) override
    {
        if (type > 1)
            return;
        std::lock_guard<std::mutex> lock(mutex);
        const auto& src = bridgeLink.state();
        const bool forwardToUsb = ready.load(std::memory_order_acquire) && !pendingFlash.has_value();
        std::vector<g2::proto::Molecule> updates;
        if (forwardToUsb) {
            const auto& oldMap = emu.flash()[type];
            std::map<std::pair<g2::u8, g2::u8>, std::pair<std::string, g2::u8>> newMap;
            for (const auto& fn : src.flash[type])
                newMap.emplace(std::make_pair(fn.bank, fn.prog), std::make_pair(fn.name, fn.category));

            for (const auto& [key, _] : oldMap) {
                if (newMap.find(key) == newMap.end())
                    updates.push_back(g2::proto::FlashCommand{g2::proto::id::FlashDeleteDump, type, key.first, key.second});
            }

            std::vector<g2::proto::FlashName> upserts;
            for (const auto& fn : src.flash[type]) {
                const auto it = oldMap.find({fn.bank, fn.prog});
                if (it == oldMap.end() || it->second.name != fn.name || it->second.category != fn.category)
                    upserts.push_back(fn);
            }
            for (std::size_t i = 0; i < upserts.size(); i += 16) {
                g2::proto::FlashData frag{0, type, {}};
                const std::size_t end = (std::min)(upserts.size(), i + 16);
                for (std::size_t j = i; j < end; ++j) {
                    const auto& fn = upserts[j];
                    frag.items.push_back({g2::proto::FlashItem::Kind::SetEntry, fn.bank, fn.prog, {}, 0});
                    frag.items.push_back({g2::proto::FlashItem::Kind::Name, 0, 0, fn.name, fn.category});
                }
                frag.items.push_back({g2::proto::FlashItem::Kind::EndOfChunk, 0, 0, {}, 0});
                updates.push_back(std::move(frag));
            }
        }
        syncFlashNamesLocked(src, type);
        if (!updates.empty()) {
            emu.notify(g2::proto::kSlotSynth, std::move(updates));
            drainEmulatorOutgoingLocked();
        }
    }

    void paramChanged(int slot, const g2::proto::ParamChange& p) override
    {
        if (!ready.load(std::memory_order_acquire) || slot < 0 || slot >= g2::proto::kSlots)
            return;
        std::lock_guard<std::mutex> lock(mutex);
        g2::proto::applyToSlot(emu.state().slots[static_cast<std::size_t>(slot)], p);
        emu.notify(static_cast<g2::u8>(slot), {p});
        drainEmulatorOutgoingLocked();
    }

    void morphChanged(int slot, const g2::proto::MorphChange& m) override
    {
        if (!ready.load(std::memory_order_acquire) || slot < 0 || slot >= g2::proto::kSlots)
            return;
        std::lock_guard<std::mutex> lock(mutex);
        g2::proto::applyToSlot(emu.state().slots[static_cast<std::size_t>(slot)], m);
        emu.notify(static_cast<g2::u8>(slot), {m});
        drainEmulatorOutgoingLocked();
    }

    void variationChanged(int slot, g2::u8 variation) override
    {
        if (!ready.load(std::memory_order_acquire) || slot < 0 || slot >= g2::proto::kSlots)
            return;
        std::lock_guard<std::mutex> lock(mutex);
        emu.selectVariation(static_cast<g2::u8>(slot), variation);
        drainEmulatorOutgoingLocked();
    }

    void paramFocused(int slot, const g2::proto::ParamFocus& f) override
    {
        if (!ready.load(std::memory_order_acquire) || slot < 0 || slot >= g2::proto::kSlots)
            return;
        std::lock_guard<std::mutex> lock(mutex);
        emu.selectParam(static_cast<g2::u8>(slot), f.location, f.module, f.param);
        drainEmulatorOutgoingLocked();
    }

    void patchEdited(int slot, const g2::proto::Molecule& m) override
    {
        if (!ready.load(std::memory_order_acquire) || slot < 0 || slot >= g2::proto::kSlots)
            return;
        std::lock_guard<std::mutex> lock(mutex);
        g2::proto::applyToSlot(emu.state().slots[static_cast<std::size_t>(slot)], m);
        emu.notify(static_cast<g2::u8>(slot), {m});
        drainEmulatorOutgoingLocked();
    }

    void ledsChanged(int slot) override
    {
        if (!ready.load(std::memory_order_acquire) || slot < 0 || slot >= g2::proto::kSlots)
            return;
        std::lock_guard<std::mutex> lock(mutex);
        const auto& srcSlot = bridgeLink.state().slots[static_cast<std::size_t>(slot)];
        if (emu.state().slots[static_cast<std::size_t>(slot)].leds != srcSlot.leds)
            emu.sendLeds(static_cast<g2::u8>(slot), srcSlot.leds);
        if (emu.state().slots[static_cast<std::size_t>(slot)].meters != srcSlot.meters)
            emu.sendMeters(static_cast<g2::u8>(slot), srcSlot.meters);
        drainEmulatorOutgoingLocked();
    }

    void midiLearned(const g2::proto::MidiLearn& l) override
    {
        if (!ready.load(std::memory_order_acquire))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        emu.midiLearn(l.slot, l.cc);
        drainEmulatorOutgoingLocked();
    }

    void flashResult(const g2::proto::FlashResult& r) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        syncFlashNamesLocked(bridgeLink.state(), 0);
        syncFlashNamesLocked(bridgeLink.state(), 1);
        if (!pendingFlash.has_value())
            return;
        const auto pf = *pendingFlash;
        pendingFlash.reset();

        std::vector<g2::proto::Molecule> rep;
        const bool accepted = (r.result == 0 || r.result == 2 || r.result == 5);
        if (pf.kind == PendingFlashReply::Kind::Store) {
            if (accepted) {
                g2::proto::Emulator::FlashEntry entry;
                if (pf.type == 0 && pf.sourceSlot < g2::proto::kSlots) {
                    entry.name = emu.state().slots[pf.sourceSlot].name;
                    entry.category = emu.state().slots[pf.sourceSlot].patch.header.category;
                } else {
                    entry.name = emu.state().perfName;
                }
                emu.flash()[pf.type][{pf.bank, pf.prog}] = entry;
                g2::proto::FlashData frag{
                    0,
                    pf.type,
                    {{g2::proto::FlashItem::Kind::SetEntry, pf.bank, pf.prog, {}, 0},
                     {g2::proto::FlashItem::Kind::Name, 0, 0, entry.name, entry.category},
                     {g2::proto::FlashItem::Kind::EndOfChunk, 0, 0, {}, 0}}};
                rep.push_back(g2::proto::FlashUsage{flashUsageLocked()});
                rep.push_back(std::move(frag));
            }
            rep.push_back(r);
        } else if (pf.kind == PendingFlashReply::Kind::DeleteSingle) {
            if (accepted) {
                emu.flash()[pf.type].erase({pf.bank, pf.prog});
                rep.push_back(g2::proto::FlashCommand{g2::proto::id::FlashDeleteDump, pf.type, pf.bank, pf.prog});
                rep.push_back(g2::proto::FlashUsage{flashUsageLocked()});
            }
            rep.push_back(r);
        } else if (pf.kind == PendingFlashReply::Kind::DeleteBank) {
            if (accepted) {
                auto& map = emu.flash()[pf.type];
                for (auto it = map.begin(); it != map.end();) {
                    if (it->first.first == pf.bank)
                        it = map.erase(it);
                    else
                        ++it;
                }
                rep.push_back(g2::proto::FlashDeleteRange{
                    g2::proto::id::FlashDeleteRangeDump, pf.type, pf.bank, 0, pf.bank, 127, 0});
                rep.push_back(g2::proto::FlashUsage{flashUsageLocked()});
            }
            rep.push_back(r);
        }
        pushCustomMessageLocked(static_cast<g2::u8>(g2::proto::kResponse | pf.hdrSlot),
                                replySessionForLocked(pf.hdrSlot, pf.isVoid, rep.size()),
                                rep);
    }

    void opFailed(const std::string&) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!pendingFlash.has_value())
            return;
        const auto pf = *pendingFlash;
        pendingFlash.reset();
        const std::vector<g2::proto::Molecule> rep{
            g2::proto::FlashResult{pf.type, pf.bank, pf.prog, 0, 4}};
        pushCustomMessageLocked(static_cast<g2::u8>(g2::proto::kResponse | pf.hdrSlot),
                                replySessionForLocked(pf.hdrSlot, pf.isVoid, rep.size()),
                                rep);
    }
};

BridgeUsbAdapter::BridgeUsbAdapter(BridgeLink::Options bridgeOptions, bool injectIsp1181Zlps)
    : impl_(std::make_unique<Impl>(std::move(bridgeOptions), injectIsp1181Zlps))
{
}

BridgeUsbAdapter::~BridgeUsbAdapter() = default;

void BridgeUsbAdapter::tick()
{
    std::deque<Impl::BridgeOp> ops;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        ops.swap(impl_->pendingBridgeOps);
    }
    if (impl_->bridgeLink.synced()) {
        for (auto& op : ops)
            op(impl_->bridgeLink);
    }
    impl_->bridgeLink.tick();

    // Sync any silent Applied updates (e.g. deferred 0x27 PatchName read right after 0x3C CompletePatchRequest).
    if (impl_->ready.load(std::memory_order_acquire) && impl_->bridgeLink.synced()) {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto& st = impl_->bridgeLink.state();
        for (int i = 0; i < g2::proto::kSlots; ++i) {
            const auto idx = static_cast<std::size_t>(i);
            const auto mutRev = impl_->bridgeLink.slotMutationRevision(i);
            if (mutRev != impl_->syncedSlotMutRev[idx]) {
                impl_->syncedSlotMutRev[idx] = mutRev;
                const auto& srcSlot = st.slots[idx];
                copySlotExtras(impl_->emu.state().slots[idx], srcSlot);
                if (impl_->emu.state().slots[idx].name != srcSlot.name) {
                    impl_->emu.state().slots[idx].name = srcSlot.name;
                    impl_->emu.state().perfHeader.slots[idx].patchName = srcSlot.name;
                    impl_->emu.notify(static_cast<g2::u8>(i),
                                      {g2::proto::NameDump{g2::proto::id::PatchName, srcSlot.name}});
                    impl_->drainEmulatorOutgoingLocked();
                }
            }
        }
    }
}

bool BridgeUsbAdapter::synced() const
{
    return impl_->ready.load(std::memory_order_acquire);
}

VirtualUsbDevicePort BridgeUsbAdapter::devicePort()
{
    auto* raw = impl_.get();
    VirtualUsbDevicePort port;
    port.arrived = [raw] {
        return raw->ready.load(std::memory_order_acquire);
    };
    port.takeIn = [raw](bool& isBulk, std::vector<std::uint8_t>& data) {
        std::lock_guard<std::mutex> lock(raw->mutex);
        if (raw->outboundQueue.empty())
            return false;
        auto item = std::move(raw->outboundQueue.front());
        raw->outboundQueue.pop_front();
        isBulk = item.isBulk;
        data = std::move(item.bytes);
        return true;
    };
    port.sendOut = [raw](std::span<const std::uint8_t> frame) {
        std::lock_guard<std::mutex> lock(raw->mutex);
        raw->handleUsbFrameLocked(frame);
    };
    return port;
}

} // namespace g2::bridge
