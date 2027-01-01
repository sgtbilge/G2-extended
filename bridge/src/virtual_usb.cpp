#include "g2/bridge/virtual_usb.hpp"

#include "g2/bridge/socket.hpp"
#include "g2/proto/frame.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace g2::bridge {

std::uint16_t resolveVirtualUsbPort(std::uint16_t configuredPort)
{
    if (configuredPort != 0)
        return configuredPort;
    if (const char* env = std::getenv("G2_SIM_USB_PORT")) {
        char* end = nullptr;
        const unsigned long val = std::strtoul(env, &end, 10);
        if (end && *end == '\0' && val >= 1ul && val <= 65535ul)
            return static_cast<std::uint16_t>(val);
    }
    return kDefaultVirtualUsbPort;
}

void appendVirtualUsbPacket(std::vector<std::uint8_t>& out, VirtualUsbEvent kind,
                            std::span<const std::uint8_t> payload)
{
    const auto len = static_cast<std::uint32_t>(payload.size());
    const std::uint8_t hdr[kVirtualUsbHeaderBytes] = {
        static_cast<std::uint8_t>('U'),
        static_cast<std::uint8_t>('2'),
        1u,
        static_cast<std::uint8_t>(kind),
        static_cast<std::uint8_t>(len & 0xFFu),
        static_cast<std::uint8_t>((len >> 8) & 0xFFu),
        static_cast<std::uint8_t>((len >> 16) & 0xFFu),
        static_cast<std::uint8_t>((len >> 24) & 0xFFu),
    };
    out.insert(out.end(), hdr, hdr + kVirtualUsbHeaderBytes);
    if (!payload.empty())
        out.insert(out.end(), payload.begin(), payload.end());
}

namespace {

bool validPacketSize(VirtualUsbEvent kind, std::uint32_t len)
{
    switch (kind) {
    case VirtualUsbEvent::Arrived:
    case VirtualUsbEvent::Removed:
        return len == 0;
    case VirtualUsbEvent::Interrupt:
        return len == g2::proto::kInterruptPacketSize;
    case VirtualUsbEvent::BulkIn:
        return len <= kVirtualUsbMaxBulkInBytes;
    case VirtualUsbEvent::BulkOut:
        return len >= 1 && len <= kVirtualUsbMaxBulkOutBytes;
    case VirtualUsbEvent::PanelState:
        return len >= 34 && len <= 4096;
    case VirtualUsbEvent::PanelWheels:
        return len >= 9 && len <= 32;
    case VirtualUsbEvent::SetPanelAnalog:
        return len == 3;
    }
    return false;
}

void putU16Le(std::vector<std::uint8_t>& out, std::uint16_t v)
{
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
}

void putU64Le(std::vector<std::uint8_t>& out, std::uint64_t v)
{
    for (int i = 0; i < 8; ++i)
        out.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFFu));
}

bool getU8(std::span<const std::uint8_t> buf, std::size_t& pos, std::uint8_t& out)
{
    if (pos + 1 > buf.size())
        return false;
    out = buf[pos++];
    return true;
}

bool getU16Le(std::span<const std::uint8_t> buf, std::size_t& pos, std::uint16_t& out)
{
    if (pos + 2 > buf.size())
        return false;
    out = static_cast<std::uint16_t>(buf[pos]) | static_cast<std::uint16_t>(buf[pos + 1] << 8);
    pos += 2;
    return true;
}

bool getU64Le(std::span<const std::uint8_t> buf, std::size_t& pos, std::uint64_t& out)
{
    if (pos + 8 > buf.size())
        return false;
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i)
        v |= static_cast<std::uint64_t>(buf[pos + static_cast<std::size_t>(i)]) << (8 * i);
    pos += 8;
    out = v;
    return true;
}

std::uint16_t encodeUnit16(float v)
{
    const float clamped = std::clamp(v, 0.0f, 1.0f);
    return static_cast<std::uint16_t>(std::clamp(static_cast<int>(std::lround(clamped * 65535.0f)), 0, 65535));
}

float decodeUnit16(std::uint16_t raw)
{
    return static_cast<float>(raw) / 65535.0f;
}

bool samePanelWheels(const g2::proto::PanelWheels& a, const g2::proto::PanelWheels& b)
{
    return a.valid == b.valid
        && encodeUnit16(a.modWheel) == encodeUnit16(b.modWheel)
        && encodeUnit16(a.globalWheel1) == encodeUnit16(b.globalWheel1)
        && encodeUnit16(a.globalWheel2) == encodeUnit16(b.globalWheel2)
        && encodeUnit16(a.pitchStick) == encodeUnit16(b.pitchStick);
}

void compactBuffer(std::vector<std::uint8_t>& buf, std::size_t& cursor)
{
    if (cursor == 0)
        return;
    if (cursor >= buf.size()) {
        buf.clear();
        cursor = 0;
    } else if (cursor >= 32768u) {
        buf.erase(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(cursor));
        cursor = 0;
    }
}

bool flushSocketTx(Socket& sock, std::vector<std::uint8_t>& txBuf, std::size_t& txCursor)
{
    while (sock.valid() && txCursor < txBuf.size()) {
        const std::span<const std::uint8_t> rem(txBuf.data() + txCursor, txBuf.size() - txCursor);
        const long written = sock.write(rem);
        if (written < 0)
            return false;
        if (written == 0)
            break;
        txCursor += static_cast<std::size_t>(written);
    }
    compactBuffer(txBuf, txCursor);
    return true;
}

std::uint64_t steadyNowMs()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

} // namespace

VirtualUsbParseResult extractVirtualUsbPacket(std::vector<std::uint8_t>& rxBuf,
                                              std::size_t& rxCursor,
                                              VirtualUsbEvent& kindOut,
                                              std::vector<std::uint8_t>& payloadOut)
{
    if (rxCursor > rxBuf.size()) {
        rxBuf.clear();
        rxCursor = 0;
        return VirtualUsbParseResult::NeedMore;
    }
    const std::size_t avail = rxBuf.size() - rxCursor;
    if (avail < kVirtualUsbHeaderBytes)
        return VirtualUsbParseResult::NeedMore;

    const std::uint8_t* p = rxBuf.data() + rxCursor;
    if (p[0] != static_cast<std::uint8_t>('U') || p[1] != static_cast<std::uint8_t>('2') || p[2] != 1u)
        return VirtualUsbParseResult::Invalid;

    const auto kindVal = p[3];
    if (kindVal < static_cast<std::uint8_t>(VirtualUsbEvent::Arrived)
        || kindVal > static_cast<std::uint8_t>(VirtualUsbEvent::SetPanelAnalog))
        return VirtualUsbParseResult::Invalid;

    const auto kind = static_cast<VirtualUsbEvent>(kindVal);
    const std::uint32_t len = static_cast<std::uint32_t>(p[4])
                            | (static_cast<std::uint32_t>(p[5]) << 8)
                            | (static_cast<std::uint32_t>(p[6]) << 16)
                            | (static_cast<std::uint32_t>(p[7]) << 24);
    if (!validPacketSize(kind, len))
        return VirtualUsbParseResult::Invalid;

    const std::size_t total = kVirtualUsbHeaderBytes + static_cast<std::size_t>(len);
    if (avail < total)
        return VirtualUsbParseResult::NeedMore;

    kindOut = kind;
    payloadOut.assign(p + kVirtualUsbHeaderBytes, p + total);
    rxCursor += total;
    compactBuffer(rxBuf, rxCursor);
    return VirtualUsbParseResult::Packet;
}

std::vector<std::uint8_t> encodeVirtualUsbPanelState(const g2::proto::PanelMirrorState& state)
{
    std::vector<std::uint8_t> out;
    out.reserve(state.hasDisplays ? 240 : 34);
    out.push_back(state.valid ? 1u : 0u);
    putU64Le(out, state.ledMaskLo);
    putU64Le(out, state.ledMaskHi);
    for (const auto mask : state.ringMasks)
        putU16Le(out, mask);
    out.push_back(state.hasDisplays ? 1u : 0u);
    if (state.hasDisplays) {
        for (const auto& disp : state.displayLines) {
            for (const auto& line : disp) {
                const auto n = static_cast<std::uint16_t>((std::min)(line.size(), static_cast<std::size_t>(256)));
                putU16Le(out, n);
                out.insert(out.end(), line.data(), line.data() + n);
            }
        }
    }
    return out;
}

bool decodeVirtualUsbPanelState(std::span<const std::uint8_t> payload, g2::proto::PanelMirrorState& out)
{
    g2::proto::PanelMirrorState tmp;
    std::size_t pos = 0;
    std::uint8_t valid = 0;
    std::uint8_t hasDisp = 0;
    if (!getU8(payload, pos, valid)
        || !getU64Le(payload, pos, tmp.ledMaskLo)
        || !getU64Le(payload, pos, tmp.ledMaskHi))
        return false;
    tmp.valid = (valid != 0);
    for (auto& mask : tmp.ringMasks) {
        if (!getU16Le(payload, pos, mask))
            return false;
    }
    if (!getU8(payload, pos, hasDisp))
        return false;
    tmp.hasDisplays = (hasDisp != 0);
    if (tmp.hasDisplays) {
        for (auto& disp : tmp.displayLines) {
            for (auto& line : disp) {
                std::uint16_t n = 0;
                if (!getU16Le(payload, pos, n) || n > 256u || pos + n > payload.size())
                    return false;
                line.assign(reinterpret_cast<const char*>(payload.data() + pos), n);
                pos += n;
            }
        }
    }
    out = std::move(tmp);
    return true;
}

std::vector<std::uint8_t> encodeVirtualUsbPanelWheels(const g2::proto::PanelWheels& wheels)
{
    std::vector<std::uint8_t> out;
    out.reserve(9);
    out.push_back(wheels.valid ? 1u : 0u);
    putU16Le(out, encodeUnit16(wheels.modWheel));
    putU16Le(out, encodeUnit16(wheels.globalWheel1));
    putU16Le(out, encodeUnit16(wheels.globalWheel2));
    putU16Le(out, encodeUnit16(wheels.pitchStick));
    return out;
}

bool decodeVirtualUsbPanelWheels(std::span<const std::uint8_t> payload, g2::proto::PanelWheels& out)
{
    std::size_t pos = 0;
    std::uint8_t valid = 0;
    std::uint16_t mw = 0;
    std::uint16_t w1 = 0;
    std::uint16_t w2 = 0;
    std::uint16_t ps = 32768;
    if (!getU8(payload, pos, valid)
        || !getU16Le(payload, pos, mw)
        || !getU16Le(payload, pos, w1)
        || !getU16Le(payload, pos, w2)
        || !getU16Le(payload, pos, ps))
        return false;
    out.valid = (valid != 0);
    out.modWheel = decodeUnit16(mw);
    out.globalWheel1 = decodeUnit16(w1);
    out.globalWheel2 = decodeUnit16(w2);
    out.pitchStick = decodeUnit16(ps);
    return true;
}

std::vector<std::uint8_t> encodeVirtualUsbSetAnalog(g2::proto::PanelAnalogControl control, float value)
{
    std::vector<std::uint8_t> out;
    out.reserve(3);
    out.push_back(static_cast<std::uint8_t>(control));
    putU16Le(out, encodeUnit16(value));
    return out;
}

bool decodeVirtualUsbSetAnalog(std::span<const std::uint8_t> payload,
                               g2::proto::PanelAnalogControl& controlOut,
                               float& valueOut)
{
    std::size_t pos = 0;
    std::uint8_t rawCtrl = 0;
    std::uint16_t rawVal = 0;
    if (!getU8(payload, pos, rawCtrl) || !getU16Le(payload, pos, rawVal))
        return false;
    if (!g2::proto::isValidPanelAnalogControl(rawCtrl))
        return false;
    controlOut = static_cast<g2::proto::PanelAnalogControl>(rawCtrl);
    valueOut = decodeUnit16(rawVal);
    return true;
}

// ---- VirtualUsbServer -------------------------------------------------------

struct VirtualUsbServer::Impl {
    mutable std::mutex mutex;
    Socket listener;
    Socket client;
    std::uint16_t boundPort = 0;

    bool standaloneMode = false;
    VirtualUsbDevicePort standaloneDevice;
    VirtualUsbDevicePort activeDevice;

    bool waitingForDevice = false;
    bool deviceWasActivated = false;
    bool pendingWaitingEvent = false;
    bool pendingDisconnectEvent = false;
    bool announcedArrival = false;

    std::vector<std::uint8_t> rxBuf;
    std::size_t rxCursor = 0;
    std::vector<std::uint8_t> txBuf;
    std::size_t txCursor = 0;
    std::deque<std::vector<std::uint8_t>> earlyBulkOut;

    g2::proto::PanelMirrorState panelState{};
    g2::proto::PanelWheels panelWheels{};
    bool panelStatePending = false;
    bool panelWheelsPending = false;
    std::function<void(g2::proto::PanelAnalogControl, float)> analogHandler;

    std::atomic<bool> stopFlag{false};
    std::atomic<bool> hasClientFlag{false};
    std::thread worker;

    ~Impl() { stop(); }

    void dropClientLocked(bool sendRemoved)
    {
        if (client.valid() && sendRemoved) {
            std::vector<std::uint8_t> bye;
            appendVirtualUsbPacket(bye, VirtualUsbEvent::Removed);
            std::size_t cur = 0;
            flushSocketTx(client, bye, cur);
        }
        client.close();
        hasClientFlag.store(false, std::memory_order_release);
        activeDevice = {};
        rxBuf.clear();
        rxCursor = 0;
        txBuf.clear();
        txCursor = 0;
        earlyBulkOut.clear();
        announcedArrival = false;
        panelStatePending = false;
        panelWheelsPending = false;

        if (!standaloneMode) {
            if (deviceWasActivated)
                pendingDisconnectEvent = true;
            pendingWaitingEvent = false;
        }
        waitingForDevice = false;
        deviceWasActivated = false;
    }

    void stop()
    {
        stopFlag.store(true, std::memory_order_release);
        if (worker.joinable())
            worker.join();
        std::lock_guard<std::mutex> lock(mutex);
        dropClientLocked(/*sendRemoved=*/true);
        listener.close();
        boundPort = 0;
        pendingWaitingEvent = false;
        pendingDisconnectEvent = false;
    }

    void pumpOnce()
    {
        SocketHandle handles[2]{kNoSocket, kNoSocket};
        std::size_t handleCount = 0;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (listener.valid())
                handles[handleCount++] = listener.handle();
            if (client.valid())
                handles[handleCount++] = client.handle();
        }
        if (handleCount == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            return;
        }
        waitReadable(std::span<const SocketHandle>(handles, handleCount), 1);

        std::function<void(g2::proto::PanelAnalogControl, float)> analogCb;
        std::vector<std::pair<g2::proto::PanelAnalogControl, float>> analogUpdates;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!listener.valid())
                return;

            // 1. Accept at most one USB host client; reject additional concurrent cables cleanly.
            for (;;) {
                Socket incoming = listener.accept();
                if (!incoming.valid())
                    break;
                if (!client.valid()) {
                    client = std::move(incoming);
                    hasClientFlag.store(true, std::memory_order_release);
                    rxBuf.clear();
                    rxCursor = 0;
                    txBuf.clear();
                    txCursor = 0;
                    earlyBulkOut.clear();
                    announcedArrival = false;
                    panelStatePending = panelState.valid;
                    panelWheelsPending = panelWheels.valid;
                    if (standaloneMode) {
                        activeDevice = standaloneDevice;
                        waitingForDevice = false;
                        deviceWasActivated = true;
                    } else {
                        activeDevice = {};
                        waitingForDevice = true;
                        deviceWasActivated = false;
                        pendingWaitingEvent = true;
                    }
                } else {
                    incoming.close();
                }
            }

            if (!client.valid())
                return;

            // 2. Read host -> device Bulk-OUT frames and SetPanelAnalog sideband messages.
            std::uint8_t scratch[16384];
            for (int loops = 0; loops < 16; ++loops) {
                const long n = client.read(scratch);
                if (n < 0) {
                    dropClientLocked(/*sendRemoved=*/false);
                    return;
                }
                if (n == 0)
                    break;
                rxBuf.insert(rxBuf.end(), scratch, scratch + n);
            }

            for (;;) {
                VirtualUsbEvent kind{};
                std::vector<std::uint8_t> payload;
                const auto res = extractVirtualUsbPacket(rxBuf, rxCursor, kind, payload);
                if (res == VirtualUsbParseResult::NeedMore)
                    break;
                if (res == VirtualUsbParseResult::Invalid) {
                    dropClientLocked(/*sendRemoved=*/false);
                    return;
                }
                if (kind == VirtualUsbEvent::BulkOut) {
                    if (waitingForDevice) {
                        if (earlyBulkOut.size() < 16)
                            earlyBulkOut.push_back(std::move(payload));
                    } else if (activeDevice.sendOut) {
                        activeDevice.sendOut(payload);
                    }
                } else if (kind == VirtualUsbEvent::SetPanelAnalog) {
                    g2::proto::PanelAnalogControl ctrl{};
                    float val = 0.0f;
                    if (!decodeVirtualUsbSetAnalog(payload, ctrl, val)) {
                        dropClientLocked(/*sendRemoved=*/false);
                        return;
                    }
                    if (analogHandler) {
                        analogCb = analogHandler;
                        analogUpdates.emplace_back(ctrl, val);
                    }
                } else {
                    dropClientLocked(/*sendRemoved=*/false);
                    return;
                }
            }

            // 3. Pump device -> host USB events (Arrived, 16-byte Interrupt-IN, Bulk-IN)
            //    plus live Emulated G2 front-panel sideband state.
            if (!waitingForDevice && activeDevice.arrived) {
                const bool nowArrived = activeDevice.arrived();
                if (!announcedArrival && nowArrived) {
                    announcedArrival = true;
                    panelStatePending = panelState.valid;
                    panelWheelsPending = panelWheels.valid;
                    appendVirtualUsbPacket(txBuf, VirtualUsbEvent::Arrived);
                } else if (announcedArrival && !nowArrived) {
                    dropClientLocked(/*sendRemoved=*/true);
                    return;
                }
                if (announcedArrival) {
                    if (activeDevice.takeIn) {
                        bool isBulk = false;
                        std::vector<std::uint8_t> data;
                        for (int drained = 0; drained < 128 && activeDevice.takeIn(isBulk, data); ++drained) {
                            appendVirtualUsbPacket(
                                txBuf,
                                isBulk ? VirtualUsbEvent::BulkIn : VirtualUsbEvent::Interrupt,
                                data);
                        }
                    }
                    if (panelStatePending) {
                        panelStatePending = false;
                        const auto encoded = encodeVirtualUsbPanelState(panelState);
                        appendVirtualUsbPacket(txBuf, VirtualUsbEvent::PanelState, encoded);
                    }
                    if (panelWheelsPending) {
                        panelWheelsPending = false;
                        const auto encoded = encodeVirtualUsbPanelWheels(panelWheels);
                        appendVirtualUsbPacket(txBuf, VirtualUsbEvent::PanelWheels, encoded);
                    }
                }
            }

            // 4. Flush pending bytes to host client.
            if (!flushSocketTx(client, txBuf, txCursor)) {
                dropClientLocked(/*sendRemoved=*/false);
                return;
            }
        }

        if (analogCb) {
            for (const auto& [ctrl, val] : analogUpdates)
                analogCb(ctrl, val);
        }
    }
};

VirtualUsbServer::VirtualUsbServer() : impl_(std::make_unique<Impl>()) {}
VirtualUsbServer::~VirtualUsbServer() = default;

bool VirtualUsbServer::start(std::uint16_t port, std::string* error)
{
    stop();
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->listener = Socket::listenTcp("127.0.0.1", port, error);
    if (!impl_->listener.valid())
        return false;
    impl_->boundPort = impl_->listener.localPort();
    impl_->stopFlag.store(false, std::memory_order_release);
    impl_->worker = std::thread([impl = impl_.get()] {
        while (!impl->stopFlag.load(std::memory_order_acquire))
            impl->pumpOnce();
    });
    return true;
}

void VirtualUsbServer::stop()
{
    impl_->stop();
}

bool VirtualUsbServer::listening() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->listener.valid();
}

std::uint16_t VirtualUsbServer::port() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->boundPort;
}

bool VirtualUsbServer::clientConnected() const
{
    return impl_->hasClientFlag.load(std::memory_order_acquire);
}

void VirtualUsbServer::setStandaloneDevice(VirtualUsbDevicePort device)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->standaloneMode = true;
    impl_->standaloneDevice = std::move(device);
    if (impl_->client.valid()) {
        impl_->activeDevice = impl_->standaloneDevice;
        impl_->waitingForDevice = false;
        impl_->deviceWasActivated = true;
    }
}

VirtualUsbServer::HandoverEvents VirtualUsbServer::pollHandover()
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    HandoverEvents out;
    out.clientWaitingForDevice = impl_->pendingWaitingEvent;
    out.clientDisconnected = impl_->pendingDisconnectEvent;
    impl_->pendingWaitingEvent = false;
    impl_->pendingDisconnectEvent = false;
    return out;
}

void VirtualUsbServer::activateDevice(VirtualUsbDevicePort device)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->client.valid())
        return;
    impl_->activeDevice = std::move(device);
    impl_->waitingForDevice = false;
    impl_->deviceWasActivated = true;
        while (!impl_->earlyBulkOut.empty()) {
        if (impl_->activeDevice.sendOut)
            impl_->activeDevice.sendOut(impl_->earlyBulkOut.front());
        impl_->earlyBulkOut.pop_front();
    }
}

void VirtualUsbServer::setPanelState(const g2::proto::PanelMirrorState& state)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->panelState == state)
        return;
    impl_->panelState = state;
    if (impl_->client.valid())
        impl_->panelStatePending = true;
}

void VirtualUsbServer::setPanelWheels(const g2::proto::PanelWheels& wheels)
{
    g2::proto::PanelWheels clamped;
    clamped.valid = wheels.valid;
    clamped.modWheel = std::clamp(wheels.modWheel, 0.0f, 1.0f);
    clamped.globalWheel1 = std::clamp(wheels.globalWheel1, 0.0f, 1.0f);
    clamped.globalWheel2 = std::clamp(wheels.globalWheel2, 0.0f, 1.0f);
    clamped.pitchStick = std::clamp(wheels.pitchStick, 0.0f, 1.0f);

    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (samePanelWheels(impl_->panelWheels, clamped))
        return;
    impl_->panelWheels = clamped;
    if (impl_->client.valid())
        impl_->panelWheelsPending = true;
}

void VirtualUsbServer::setPanelAnalogHandler(std::function<void(g2::proto::PanelAnalogControl, float)> handler)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->analogHandler = std::move(handler);
}

// ---- VirtualUsbTransport ----------------------------------------------------

struct VirtualUsbTransport::Impl {
    std::uint16_t configuredPort = 0;
    int reconnectMs = 200;
    Socket sock;
    bool connecting = false;
    bool announced = false;
    bool expectingBulk = false;
    std::size_t zlpCount = 0;
    std::uint64_t nextRetryAtMs = 0;

    std::vector<std::uint8_t> rxBuf;
    std::size_t rxCursor = 0;
    std::vector<std::uint8_t> txBuf;
    std::size_t txCursor = 0;
    std::string error;

    g2::proto::PanelMirrorState panelState{};
    g2::proto::PanelWheels panelWheels{};
    std::uint64_t panelRevision = 0;

    void resetConnection(Transport::Sink* sink, const std::string& reason)
    {
        sock.close();
        connecting = false;
        expectingBulk = false;
        zlpCount = 0;
        rxBuf.clear();
        rxCursor = 0;
        txBuf.clear();
        txCursor = 0;
        if (panelState.valid || panelWheels.valid) {
            panelState = {};
            panelWheels = {};
            ++panelRevision;
        }
        error = reason;
        nextRetryAtMs = steadyNowMs() + static_cast<std::uint64_t>((std::max)(10, reconnectMs));
        if (announced) {
            announced = false;
            if (sink)
                sink->deviceRemoved();
        }
    }
};

VirtualUsbTransport::VirtualUsbTransport(std::uint16_t port, int reconnectMs)
    : impl_(std::make_unique<Impl>())
{
    impl_->configuredPort = port;
    impl_->reconnectMs = reconnectMs;
}

VirtualUsbTransport::~VirtualUsbTransport() = default;

bool VirtualUsbTransport::connected() const
{
    return impl_->sock.valid() && !impl_->connecting;
}

std::string VirtualUsbTransport::lastError() const
{
    return impl_->error;
}

g2::proto::PanelMirrorState VirtualUsbTransport::panelState() const
{
    return impl_->panelState;
}

g2::proto::PanelWheels VirtualUsbTransport::panelWheels() const
{
    return impl_->panelWheels;
}

std::uint64_t VirtualUsbTransport::panelRevision() const
{
    return impl_->panelRevision;
}

bool VirtualUsbTransport::sendPanelAnalog(g2::proto::PanelAnalogControl control, float value)
{
    if (!g2::proto::isValidPanelAnalogControl(static_cast<std::uint8_t>(control)) || !connected())
        return false;
    const auto payload = encodeVirtualUsbSetAnalog(control, value);
    appendVirtualUsbPacket(impl_->txBuf, VirtualUsbEvent::SetPanelAnalog, payload);
    if (!flushSocketTx(impl_->sock, impl_->txBuf, impl_->txCursor)) {
        impl_->resetConnection(sink_, "Virtual USB connection closed");
        return false;
    }
    return true;
}

bool VirtualUsbTransport::send(std::span<const std::uint8_t> frame)
{
    if (frame.empty() || frame.size() > kVirtualUsbMaxBulkOutBytes) {
        impl_->error = "Invalid USB Bulk-OUT frame length";
        return false;
    }
    if (!connected())
        return false;
    appendVirtualUsbPacket(impl_->txBuf, VirtualUsbEvent::BulkOut, frame);
    if (!flushSocketTx(impl_->sock, impl_->txBuf, impl_->txCursor)) {
        impl_->resetConnection(sink_, "Virtual USB connection closed");
        return false;
    }
    return true;
}

void VirtualUsbTransport::poll()
{
    const auto now = steadyNowMs();
    const std::uint16_t targetPort = resolveVirtualUsbPort(impl_->configuredPort);

    if (!impl_->sock.valid()) {
        if (now < impl_->nextRetryAtMs)
            return;
        ConnectState st = ConnectState::Failed;
        impl_->sock = Socket::beginConnectTcpIp("127.0.0.1", targetPort, &st);
        if (!impl_->sock.valid() || st == ConnectState::Failed) {
            impl_->resetConnection(
                sink_,
                "Waiting for G2 Emulator on Virtual USB (127.0.0.1:" + std::to_string(targetPort) + ")");
            return;
        }
        impl_->connecting = (st == ConnectState::InProgress);
        if (!impl_->connecting)
            impl_->error.clear();
    }

    if (impl_->connecting) {
        const auto st = impl_->sock.pollConnect();
        if (st == ConnectState::InProgress)
            return;
        if (st == ConnectState::Failed) {
            impl_->resetConnection(
                sink_,
                "Waiting for G2 Emulator on Virtual USB (127.0.0.1:" + std::to_string(targetPort) + ")");
            return;
        }
        impl_->connecting = false;
        impl_->error.clear();
    }

    if (!flushSocketTx(impl_->sock, impl_->txBuf, impl_->txCursor)) {
        impl_->resetConnection(sink_, "Virtual USB connection closed");
        return;
    }

    std::uint8_t scratch[16384];
    for (int loops = 0; loops < 32; ++loops) {
        const long n = impl_->sock.read(scratch);
        if (n < 0) {
            impl_->resetConnection(sink_, "G2 Emulator unplugged Virtual USB");
            return;
        }
        if (n == 0)
            break;
        impl_->rxBuf.insert(impl_->rxBuf.end(), scratch, scratch + n);
    }

    for (int drained = 0; drained < 256; ++drained) {
        VirtualUsbEvent kind{};
        std::vector<std::uint8_t> payload;
        const auto res = extractVirtualUsbPacket(impl_->rxBuf, impl_->rxCursor, kind, payload);
        if (res == VirtualUsbParseResult::NeedMore)
            break;
        if (res == VirtualUsbParseResult::Invalid) {
            impl_->resetConnection(sink_, "Corrupt packet on Virtual USB");
            return;
        }
        switch (kind) {
        case VirtualUsbEvent::Arrived:
            if (!impl_->announced) {
                impl_->announced = true;
                if (sink_)
                    sink_->deviceArrived();
            }
            break;
        case VirtualUsbEvent::Removed:
            impl_->resetConnection(sink_, "G2 Emulator disconnected Virtual USB");
            return;
        case VirtualUsbEvent::Interrupt:
            if (!impl_->announced) {
                impl_->announced = true;
                if (sink_)
                    sink_->deviceArrived();
            }
            impl_->expectingBulk = (payload.size() >= 3 && (payload[0] & 0x03u) == 1u);
            impl_->zlpCount = 0;
            if (sink_)
                sink_->interruptPacket(payload);
            break;
        case VirtualUsbEvent::BulkIn:
            if (payload.empty() && impl_->expectingBulk && impl_->zlpCount < kVirtualUsbMaxZeroLengthReads) {
                ++impl_->zlpCount;
                break;
            }
            impl_->expectingBulk = false;
            impl_->zlpCount = 0;
            if (sink_ && !payload.empty())
                sink_->bulkIn(payload);
            break;
        case VirtualUsbEvent::BulkOut:
        case VirtualUsbEvent::SetPanelAnalog:
            break;
        case VirtualUsbEvent::PanelState: {
            g2::proto::PanelMirrorState next;
            if (!decodeVirtualUsbPanelState(payload, next)) {
                impl_->resetConnection(sink_, "Corrupt panel state on Virtual USB");
                return;
            }
            if (!(impl_->panelState == next)) {
                impl_->panelState = std::move(next);
                ++impl_->panelRevision;
            }
            break;
        }
        case VirtualUsbEvent::PanelWheels: {
            g2::proto::PanelWheels next;
            if (!decodeVirtualUsbPanelWheels(payload, next)) {
                impl_->resetConnection(sink_, "Corrupt panel wheels on Virtual USB");
                return;
            }
            if (!samePanelWheels(impl_->panelWheels, next)) {
                impl_->panelWheels = next;
                ++impl_->panelRevision;
            }
            break;
        }
        }
    }
}

} // namespace g2::bridge
