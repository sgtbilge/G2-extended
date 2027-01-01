// Localhost Virtual USB cable between an emulated Nord Modular G2 (G2-extended
// or g2emurun) and a local USB host client on the same computer (such as
// G2Tablet running in the iPad Simulator, where iPadOS DriverKit .dext
// extensions cannot load).
//
// Unlike g2bridge (which speaks high-level BridgeLink state snapshots), Virtual
// USB carries raw Nord G2 USB bus events — device arrival/removal, 16-byte
// EP 0x81 Interrupt-IN packets, EP 0x82 Bulk-IN transfers (including empty
// ISP1181 zero-length packets), and EP 0x03 Bulk-OUT frames (capped at 32 KB,
// re/notes/usb-protocol.md §1.3, §2) — strictly over 127.0.0.1 loopback.
#pragma once

#include "g2/proto/link.hpp"
#include "g2/proto/transport.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace g2::proto {
class Emulator;
}

namespace g2::bridge {

inline constexpr std::uint16_t kDefaultVirtualUsbPort = 17621;
inline constexpr std::size_t kVirtualUsbHeaderBytes = 8;
inline constexpr std::size_t kVirtualUsbMaxBulkOutBytes = 32768; // X-19 hardware safety cap
inline constexpr std::size_t kVirtualUsbMaxBulkInBytes = 65536;
inline constexpr std::size_t kVirtualUsbMaxZeroLengthReads = 4;

enum class VirtualUsbEvent : std::uint8_t {
    Arrived = 1,        // 0 bytes (device -> host)
    Removed = 2,        // 0 bytes (device -> host)
    Interrupt = 3,      // 16 bytes (device -> host, EP 0x81)
    BulkIn = 4,         // 0..65536 bytes (device -> host, EP 0x82; 0 bytes = ISP1181 ZLP)
    BulkOut = 5,        // 1..32768 bytes (host -> device, EP 0x03)
    PanelState = 6,     // sideband: live Emulated G2 OS LEDs, 8x15 knob rings, 5x2 LCDs (device -> host)
    PanelWheels = 7,    // sideband: live Emulated G2 wheels & pitch stick (device -> host)
    SetPanelAnalog = 8, // sideband: PitchStick / ModWheel / GlobalWheel 1-2 write (host -> device)
};

enum class VirtualUsbParseResult : std::uint8_t {
    NeedMore = 0,
    Packet = 1,
    Invalid = 2,
};

// Resolves `configuredPort` if non-zero, else `G2_SIM_USB_PORT` if valid (1..65535),
// else `kDefaultVirtualUsbPort` (17621).
std::uint16_t resolveVirtualUsbPort(std::uint16_t configuredPort = 0);

// Wire framing: ['U', '2', version=1, kind, u32_le payloadLen][payload].
void appendVirtualUsbPacket(std::vector<std::uint8_t>& out, VirtualUsbEvent kind,
                            std::span<const std::uint8_t> payload = {});

VirtualUsbParseResult extractVirtualUsbPacket(std::vector<std::uint8_t>& rxBuf,
                                              std::size_t& rxCursor,
                                              VirtualUsbEvent& kindOut,
                                              std::vector<std::uint8_t>& payloadOut);

// Sideband encoders/decoders for mirroring exact Emulated G2 OS front-panel LEDs,
// knob rings, LCDs, and wheels over the Simulator <-> Emulator Virtual USB cable.
std::vector<std::uint8_t> encodeVirtualUsbPanelState(const g2::proto::PanelMirrorState& state);
bool decodeVirtualUsbPanelState(std::span<const std::uint8_t> payload, g2::proto::PanelMirrorState& out);

std::vector<std::uint8_t> encodeVirtualUsbPanelWheels(const g2::proto::PanelWheels& wheels);
bool decodeVirtualUsbPanelWheels(std::span<const std::uint8_t> payload, g2::proto::PanelWheels& out);

std::vector<std::uint8_t> encodeVirtualUsbSetAnalog(g2::proto::PanelAnalogControl control, float value);
bool decodeVirtualUsbSetAnalog(std::span<const std::uint8_t> payload,
                               g2::proto::PanelAnalogControl& controlOut,
                               float& valueOut);

// Raw device-side USB port callbacks (satisfied by g2emu::Machine or g2::proto::Emulator).
struct VirtualUsbDevicePort {
    std::function<bool()> arrived;
    // Dequeues oldest device -> host transfer: `isBulk = false` for 16-byte Interrupt-IN,
    // `isBulk = true` for Bulk-IN (empty `data` = ISP1181 zero-length Bulk-IN packet).
    std::function<bool(bool& isBulk, std::vector<std::uint8_t>& data)> takeIn;
    // Feeds one Bulk-OUT frame (host -> device).
    std::function<void(std::span<const std::uint8_t> frame)> sendOut;
};

// Wraps a protocol Emulator (g2::proto::Emulator) as a VirtualUsbDevicePort (optionally
// injecting ISP1181 zero-length Bulk-IN packets before extended payloads, as real hardware
// and g2emu do). Templated so targets that exclude emulator.cpp (e.g. G2Tablet app) pay
// zero link dependency unless a test instantiates it.
template <typename EmulatorT>
VirtualUsbDevicePort makeEmulatorUsbPort(EmulatorT& emulator, bool injectIsp1181Zlps = false)
{
    struct QueueItem {
        bool isBulk = false;
        std::vector<std::uint8_t> bytes;
    };
    struct State {
        EmulatorT* emu = nullptr;
        bool injectZlps = false;
        std::vector<QueueItem> queue;
        std::size_t head = 0;
    };
    auto st = std::make_shared<State>();
    st->emu = &emulator;
    st->injectZlps = injectIsp1181Zlps;

    VirtualUsbDevicePort port;
    port.arrived = [] { return true; };
    port.sendOut = [st](std::span<const std::uint8_t> frame) {
        st->emu->receive(frame);
    };
    port.takeIn = [st](bool& isBulk, std::vector<std::uint8_t>& data) {
        if (st->head >= st->queue.size()) {
            st->queue.clear();
            st->head = 0;
        }
        while (!st->emu->outgoing().empty()) {
            auto d = std::move(st->emu->outgoing().front());
            st->emu->outgoing().pop_front();
            st->queue.push_back({false, std::vector<std::uint8_t>(d.interrupt.begin(), d.interrupt.end())});
            if ((d.interrupt[0] & 0x03u) == 1u) {
                if (st->injectZlps) {
                    st->queue.push_back({true, {}});
                    st->queue.push_back({true, {}});
                }
                st->queue.push_back({true, std::move(d.bulk)});
            }
        }
        if (st->head >= st->queue.size())
            return false;
        auto& item = st->queue[st->head++];
        isBulk = item.isBulk;
        data = std::move(item.bytes);
        return true;
    };
    return port;
}

// Loopback-only (127.0.0.1) Virtual USB device server.
// Supports both:
//   1. Coordinated handover (`pollHandover` + `activateDevice`), where a GUI host
//      (G2-extended) parks its internal SynthSync link on the message thread before
//      handing exclusive USB access to the external client, and restores SynthSync
//      when the external client disconnects.
//   2. Standalone mode (`setStandaloneDevice`), where a dedicated background pump
//      automatically attaches/detaches one USB host client at a time.
class VirtualUsbServer {
public:
    VirtualUsbServer();
    ~VirtualUsbServer();
    VirtualUsbServer(const VirtualUsbServer&) = delete;
    VirtualUsbServer& operator=(const VirtualUsbServer&) = delete;

    // Binds 127.0.0.1:`port` (`port == 0` picks an ephemeral port; pass
    // `resolveVirtualUsbPort()` for the standard 17621 port).
    bool start(std::uint16_t port, std::string* error = nullptr);
    void stop();

    bool listening() const;
    std::uint16_t port() const;
    bool clientConnected() const;

    // Standalone mode (used by g2emurun and headless tests): background thread accepts
    // and pumps clients directly against `device` (called serially by the pump thread).
    void setStandaloneDevice(VirtualUsbDevicePort device);

    // Coordinated handover mode (used by G2-extended on its message thread):
    struct HandoverEvents {
        bool clientWaitingForDevice = false; // call activateDevice(...) after parking local SynthSync
        bool clientDisconnected = false;     // restore local SynthSync
    };
    HandoverEvents pollHandover();
    void activateDevice(VirtualUsbDevicePort device);

    // Optional Emulated G2 front-panel LED/ring/LCD & wheel sideband mirror.
    void setPanelState(const g2::proto::PanelMirrorState& state);
    void setPanelWheels(const g2::proto::PanelWheels& wheels);
    void setPanelAnalogHandler(std::function<void(g2::proto::PanelAnalogControl, float)> handler);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Host-side g2::proto::Transport over a localhost Virtual USB cable (127.0.0.1:port).
class VirtualUsbTransport final : public g2::proto::Transport {
public:
    explicit VirtualUsbTransport(std::uint16_t port = 0, int reconnectMs = 200);
    ~VirtualUsbTransport() override;

    bool send(std::span<const std::uint8_t> frame) override;
    void poll() override;

    bool connected() const;
    std::string lastError() const;

    // Latest sideband front-panel LED/ring/LCD & wheel mirror received from Emulated G2.
    g2::proto::PanelMirrorState panelState() const;
    g2::proto::PanelWheels panelWheels() const;
    std::uint64_t panelRevision() const;
    bool sendPanelAnalog(g2::proto::PanelAnalogControl control, float value);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace g2::bridge
