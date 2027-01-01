// An editor's link to the G2 through the g2bridge process (server.hpp), which
// owns the USB device and serves every editor at once: the stand-alone app and
// each plugin instance.
//
// The mirror (state()) follows the bridge's: changes arrive in tick(), the
// editor's own edits included, so they show in state() after the next tick()
// (a LocalLink applies them at once). Listener callbacks come from tick():
// synth-initiated news, and edits made by other editors, which a LocalLink
// would never report.
//
// TCP connections are non-blocking: DNS resolution (for non-IP hostnames) runs
// off-thread and socket connect is polled inside tick() with a deadline and
// exponential backoff, so tick() never stalls a UI thread.
#pragma once

#include "g2/bridge/socket.hpp"
#include "g2/bridge/wire.hpp"
#include "g2/proto/link.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace g2::bridge {

class BridgeLink final : public proto::SynthLink, public proto::PanelControl {
public:
    enum class LinkState : u8 {
        Disconnected = 0,
        Resolving = 1,
        Connecting = 2,
        Handshaking = 3,
        Attached = 4,
        Incompatible = 5,
        AuthFailed = 6,
        ServerFull = 7,
    };

    struct Options {
        std::string socketPath = defaultSocketPath();
        // When both tcpHost and tcpPort are set, connect over TCP instead of
        // the local Unix domain socket (used by tablet / remote editors).
        std::string tcpHost;
        std::uint16_t tcpPort = 0;
        // Pairing PIN / token presented in Hello for TCP connections.
        std::string authToken;
        // When set, a missing local bridge is started from this executable.
        std::string bridgeExecutable;
        std::vector<std::string> bridgeArguments;
        int reconnectMs = 1000;
        int maxReconnectMs = 5000;
        int connectTimeoutMs = 5000;
        // Optional injected clock for deterministic tests; defaults to SteadyClock.
        proto::Clock* clock = nullptr;
    };

    BridgeLink();
    explicit BridgeLink(Options options);
    ~BridgeLink() override;

    // Attached to a bridge (it said Welcome).
    bool attached() const { return attached_; }
    LinkState linkState() const { return linkState_; }
    const std::string& lastFailure() const { return lastFailure_; }
    std::uint32_t clientId() const { return clientId_; }

    void setListener(Listener* listener) override { listener_ = listener; }
    void tick() override;

    proto::Status status() const override;
    bool synced() const override { return attached_ && synced_; }
    std::string statusLine() const override;
    const proto::SynthState& state() const override { return state_; }
    std::uint64_t stateRevision() const override { return stateRevision_; }
    std::uint64_t synthRevision() const { return synthRevision_; }
    std::uint64_t flashRevision() const { return flashRevision_; }
    std::uint64_t ledRevision() const { return ledRevision_; }
    std::uint64_t panelAnalogRevision() const { return panelAnalogRevision_; }
    std::uint64_t slotSnapshotRevision(int slot) const
    {
        return (slot >= 0 && slot < proto::kSlots) ? slotSnapshotRevision_[static_cast<std::size_t>(slot)] : 0;
    }
    std::uint64_t slotMutationRevision(int slot) const
    {
        return (slot >= 0 && slot < proto::kSlots) ? slotMutationRevision_[static_cast<std::size_t>(slot)] : 0;
    }

    void restart() override;
    void resync() override;
    void resyncSlot(int slot) override;
    void sendPatch(int slot, const Patch& patch, const std::string& name) override;
    void sendPerformance(const Performance& perf, const std::string& name,
                         std::optional<bool> performanceMode = std::nullopt) override;
    void setParam(int slot, Location loc, u8 module, u8 param, u8 value, u8 variation) override;
    void selectParam(int slot, Location loc, u8 module, u8 param) override;
    void setMorph(int slot, Location loc, u8 module, u8 param, u8 group, int range, u8 variation, bool dragging) override;
    void selectVariation(int slot, u8 variation) override;
    void copyVariation(int slot, u8 from, u8 to) override;
    void setMode(int slot, Location loc, u8 module, u8 mode, u8 value) override;
    void assignKnob(int slot, int knob, Location loc, u8 module, u8 param) override;
    void deassignKnob(int slot, int knob) override;
    void assignMidiCc(int slot, u8 cc, Location loc, u8 module, u8 param) override;
    void deassignMidiCc(int slot, u8 cc) override;
    void selectSlot(int slot) override;
    void loadFromFlash(int slot, u8 bank, u8 prog) override;
    void storeToFlash(int slot, u8 bank, u8 prog) override;
    void storeToFlashBulk(int slot, u8 bank, u8 prog) override;
    void refreshFlashNames() override;
    void deleteFromFlash(u8 type, u8 bank, u8 prog) override;
    void deleteFlashBank(u8 type, u8 bank) override;
    void dumpOne() override;
    void playNote(u8 note, bool on) override;
    void setSynthSettings(const proto::SynthSettings& settings) override;
    void edit(int slot, std::vector<proto::Molecule> molecules) override;

    proto::PanelControl* panelControl() override { return this; }
    const proto::PanelControl* panelControl() const override { return this; }

    // Live stone wheel & OS front-panel state reported by a bridge hosting an emulated G2 (if any).
    const PanelWheels& panelWheels() const override { return panelWheels_; }
    const PanelMirrorState& panelState() const { return panelState_; }
    void setPanelAnalog(PanelAnalogControl control, float value) override;

private:
    struct ResolveJob {
        std::atomic<bool> done{false};
        bool ok = false;
        std::string ip;
    };

    std::uint64_t nowMs() const { return clock_->nowMs(); }
    void tryAttach();
    void beginConnectTcp(const std::string& ip);
    void sendHello();
    void scheduleReconnect(LinkState nextState = LinkState::Disconnected);
    void detach(LinkState nextState = LinkState::Disconnected);
    void handle(const MessageBuffer::Message& m);
    void event(Reader& r);
    void op(Writer&& w);
    void flush();

    Options options_;
    proto::SteadyClock steadyClock_;
    proto::Clock* clock_ = nullptr;
    Listener* listener_ = nullptr;
    Socket socket_;
    std::shared_ptr<ResolveJob> resolveJob_;
    MessageBuffer in_;
    std::vector<std::uint8_t> out_;
    LinkState linkState_ = LinkState::Disconnected;
    bool attached_ = false;      // Welcome received
    bool spawned_ = false;       // we started a bridge (once per detachment)
    std::uint32_t clientId_ = 0;
    std::uint64_t nextAttemptMs_ = 0;
    std::uint64_t connectDeadlineMs_ = 0;
    int currentReconnectMs_ = 1000;
    proto::Status status_ = proto::Status::NoDevice;
    proto::Status reported_ = proto::Status::NoDevice; // the status the listener last heard
    bool synced_ = false;
    std::string statusLine_;
    std::string lastFailure_;
    proto::SynthState state_;
    std::uint64_t stateRevision_ = 0;
    std::uint64_t synthRevision_ = 0;
    std::uint64_t flashRevision_ = 0;
    std::uint64_t ledRevision_ = 0;
    std::uint64_t panelAnalogRevision_ = 0;
    std::array<std::uint64_t, proto::kSlots> slotSnapshotRevision_{};
    std::array<std::uint64_t, proto::kSlots> slotMutationRevision_{};
    PanelWheels panelWheels_;
    PanelMirrorState panelState_;
};

// Starts the bridge executable detached from this process (it outlives it).
// Returns false if it could not be started.
bool spawnBridge(const std::string& executable, const std::vector<std::string>& arguments = {});

} // namespace g2::bridge
