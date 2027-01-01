#include "NetworkShareController.h"

#include "EmulatedSoundEngine.h"
#include "G2Panel.h"
#include "SynthSync.h"

#include "g2/bridge/bridge_link.hpp"
#include "g2/bridge/bridge_usb_adapter.hpp"
#include "g2/bridge/server.hpp"
#include "g2/bridge/virtual_usb.hpp"
#include "g2emu/panel.hpp"
#include "g2emu/transport.hpp"

#include <juce_events/juce_events.h>

#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <utility>
#include <vector>

#ifdef __APPLE__
#include <arpa/inet.h>
#include <dns_sd.h>
#endif

namespace {

std::string randomHexToken()
{
    std::random_device rd;
    std::mt19937_64 gen(rd());
    const auto a = gen();
    const auto b = gen();
    char buf[33];
    std::snprintf(buf, sizeof buf, "%016llx%016llx",
                  static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
    return buf;
}

void drainMachineUsbIn(g2emu::Machine& machine)
{
    g2emu::Machine::UsbIn unused;
    while (machine.usbTake(unused)) {
    }
}

// Mirrors EmulatorController's exact g2emu::PanelLed -> g2ui::PanelLed mapping so
// remote tablet companions render the exact same LEDs as the desktop Live panel.
g2ui::PanelLed mapEmuLedToUi(g2emu::PanelLed l)
{
    using U = g2ui::PanelLed;
    using E = g2emu::PanelLed;
    const int i = static_cast<int>(l);
    auto from = [i](E first, U uiFirst) { return static_cast<U>(static_cast<int>(uiFirst) + i - static_cast<int>(first)); };
    if (l >= E::SlotA && l <= E::SlotD) return from(E::SlotA, U::FocusA);
    if (l >= E::SlotKbA && l <= E::SlotKbD) return from(E::SlotKbA, U::SlotA);
    if (l >= E::OctaveMinus2 && l <= E::OctavePlus2) return from(E::OctaveMinus2, U::Octave1);
    if (l >= E::KbSplit1 && l <= E::KbSplit4) return from(E::KbSplit1, U::Split1);
    if (l >= E::Variation1 && l <= E::Variation8) return from(E::Variation1, U::Var1);
    if (l >= E::PageA && l <= E::PageE) return from(E::PageA, U::PageA);
    if (l >= E::Page1 && l <= E::Page3) return from(E::Page1, U::Column1);
    if (l >= E::Knob1 && l <= E::Knob8) return from(E::Knob1, U::KnobUpper1);
    if (l >= E::Button1 && l <= E::Button8) return from(E::Button1, U::KnobLower1);
    static constexpr std::pair<E, U> named[] = {
        {E::Midi, U::Midi},
        {E::Mic20, U::MicLow},
        {E::Mic12, U::MicMid},
        {E::Mic0, U::MicHigh},
        {E::System, U::System},
        {E::Patch, U::Patch},
        {E::Store, U::Store},
        {E::LoadPatch, U::LoadPatch},
        {E::KbHold, U::KbHold},
        {E::KbSplit, U::KbSplit},
        {E::PerfMode, U::PerformanceMode},
        {E::SubFunc, U::SubFunc},
        {E::PatchSettings, U::PatchSettings},
        {E::GlobalPanel, U::GlobalPanel},
        {E::Morph, U::Morph},
    };
    for (const auto& [key, value] : named)
        if (key == l)
            return value;
    return U::Count;
}

g2::proto::PanelMirrorState capturePanelMirror(EmulatedSoundEngine& engine)
{
    g2::proto::PanelMirrorState out;
    const auto p = engine.machine().panel();
    out.valid = true;
    for (int i = 0; i < g2emu::PanelLedCount; ++i) {
        if (!p.leds[static_cast<std::size_t>(i)])
            continue;
        const auto u = mapEmuLedToUi(static_cast<g2emu::PanelLed>(i));
        if (u != g2ui::PanelLed::Count)
            out.setLed(static_cast<std::size_t>(u), true);
    }
    for (const auto l : {g2ui::PanelLed::ModWheel, g2ui::PanelLed::GlobalWheel1, g2ui::PanelLed::GlobalWheel2})
        out.setLed(static_cast<std::size_t>(l), true);

    for (std::size_t k = 0; k < 8 && k < p.rings.size(); ++k) {
        std::uint16_t mask = 0;
        for (std::size_t s = 0; s < 15 && s < p.rings[k].size(); ++s)
            if (p.rings[k][s])
                mask |= static_cast<std::uint16_t>(1u << s);
        out.ringMasks[k] = mask;
    }

    bool anyOn = false;
    for (std::size_t d = 0; d < 5 && d < p.displays.size(); ++d) {
        if (!p.displays[d].on)
            continue;
        anyOn = true;
        out.displayLines[d][0] = p.displays[d].text(0);
        out.displayLines[d][1] = p.displays[d].text(1);
    }
    out.hasDisplays = anyOn;
    return out;
}

} // namespace

struct NetworkShareController::VirtualUsbWatch {
    NetworkShareController& owner;
    g2::bridge::VirtualUsbServer server;
    std::unique_ptr<g2::bridge::BridgeUsbAdapter> adapter;
    std::shared_ptr<int> alive = std::make_shared<int>(0);

    explicit VirtualUsbWatch(NetworkShareController& o) : owner(o) {}

    void attachAdapter(const g2::bridge::BridgeLink::Options& adminOpts)
    {
        // Replace the adapter cleanly after swapping the standalone device port so
        // VirtualUsbServer's worker thread never touches a destroyed adapter.
        auto next = std::make_unique<g2::bridge::BridgeUsbAdapter>(adminOpts, /*injectIsp1181Zlps=*/true);
        server.setStandaloneDevice(next->devicePort());
        adapter = std::move(next);
    }

    void detachAdapter()
    {
        g2::bridge::VirtualUsbDevicePort emptyPort;
        emptyPort.arrived = [] { return false; };
        emptyPort.takeIn = [](bool&, std::vector<std::uint8_t>&) { return false; };
        emptyPort.sendOut = [](std::span<const std::uint8_t>) {};
        server.setStandaloneDevice(std::move(emptyPort));
        adapter.reset();
    }

    bool start(std::string* error = nullptr)
    {
        server.setPanelAnalogHandler([this, weakAlive = std::weak_ptr<int>(alive)](
                                         g2::proto::PanelAnalogControl ctrl, float val) {
            juce::MessageManager::callAsync([this, weakAlive, ctrl, val] {
                if (!weakAlive.lock())
                    return;
                if (owner.onAnalog_)
                    owner.onAnalog_(ctrl, val);
            });
        });
        if (!server.start(g2::bridge::resolveVirtualUsbPort(), error))
            return false;
        server.setPanelWheels(owner.latestWheels_);
        if (owner.engine_ != nullptr)
            server.setPanelState(capturePanelMirror(*owner.engine_));
        return true;
    }

    ~VirtualUsbWatch()
    {
        alive.reset();
        server.stop();
        adapter.reset();
    }
};

struct NetworkShareController::Bridge final : private juce::Timer {
    NetworkShareController& owner;
    EmulatedSoundEngine& engine;
    g2::bridge::BridgeServer server;
    std::string adminToken;
    bool publicLanShare = false;
    std::uint64_t lastPanelGeneration = 0;
    int panelPollDivider = 0;
#ifdef __APPLE__
    DNSServiceRef bonjourRef = nullptr;
#endif

    Bridge(NetworkShareController& own, EmulatedSoundEngine& eng,
           std::unique_ptr<g2::proto::LocalLink> link,
           g2::bridge::BridgeServer::Options opts,
           std::string adminTok,
           bool lanShare)
        : owner(own), engine(eng), server(std::move(link), std::move(opts)),
          adminToken(std::move(adminTok)), publicLanShare(lanShare)
    {
    }

    g2::bridge::BridgeLink::Options localAdminLinkOptions() const
    {
        g2::bridge::BridgeLink::Options linkOpts;
        linkOpts.socketPath.clear();
        linkOpts.tcpHost = "127.0.0.1";
        linkOpts.tcpPort = server.tcpPort();
        linkOpts.authToken = adminToken;
        linkOpts.reconnectMs = 50;
        return linkOpts;
    }

    void syncPanelState(bool force = false)
    {
        const auto gen = engine.machine().panel().generation;
        if (!force && gen == lastPanelGeneration)
            return;
        lastPanelGeneration = gen;
        const auto mirror = capturePanelMirror(engine);
        server.setPanelState(mirror);
        if (owner.virtualUsb_ != nullptr)
            owner.virtualUsb_->server.setPanelState(mirror);
    }

    bool start(std::string* error = nullptr)
    {
        if (!server.start(error))
            return false;
#ifdef __APPLE__
        if (publicLanShare) {
            // Advertise _g2bridge._tcp over Bonjour ONLY when the user enabled "Share on Network" (T-32).
            std::vector<std::uint8_t> txt;
            auto addTxt = [&](const char* kv) {
                const auto len = static_cast<std::uint8_t>(std::strlen(kv));
                txt.push_back(len);
                txt.insert(txt.end(), kv, kv + len);
            };
            const std::string protoRec = "proto=" + std::to_string(g2::bridge::kProtocolVersion);
            addTxt(protoRec.c_str());
            addTxt("device=G2-extended");
            addTxt("pin=required");
            DNSServiceRegister(&bonjourRef, 0, 0, "G2-extended Emulated G2", "_g2bridge._tcp",
                               nullptr, nullptr, htons(server.tcpPort()),
                               static_cast<std::uint16_t>(txt.size()), txt.data(), nullptr, nullptr);
        }
#endif
        startTimerHz(100);
        return true;
    }

    ~Bridge() override
    {
        stopTimer();
#ifdef __APPLE__
        if (bonjourRef != nullptr) {
            DNSServiceRefDeallocate(bonjourRef);
            bonjourRef = nullptr;
        }
#endif
    }

private:
    void timerCallback() override
    {
        server.pump(0);
        if (owner.virtualUsb_ != nullptr && owner.virtualUsb_->adapter != nullptr) {
            owner.virtualUsb_->adapter->tick();
            server.pump(0);
            owner.virtualUsb_->adapter->tick();
        }
        if (++panelPollDivider >= 3) { // ~33 Hz live OS panel LED/ring/LCD mirror
            panelPollDivider = 0;
            syncPanelState(false);
        }
    }
};

NetworkShareController::NetworkShareController() = default;
NetworkShareController::~NetworkShareController() = default;

std::uint16_t NetworkShareController::port() const
{
    return (enabled_ && bridge_ && bridge_->publicLanShare) ? bridge_->server.tcpPort() : 0;
}

juce::String NetworkShareController::pin() const
{
    return (enabled_ && bridge_ && bridge_->publicLanShare)
        ? juce::String(bridge_->server.authToken())
        : juce::String{};
}

std::uint16_t NetworkShareController::virtualUsbPort() const
{
    return virtualUsb_ ? virtualUsb_->server.port() : 0;
}

bool NetworkShareController::virtualUsbClientConnected() const
{
    return virtualUsb_ && virtualUsb_->server.clientConnected();
}

bool NetworkShareController::setVirtualUsbEnabled(bool on, juce::String* error)
{
    if (virtualUsbEnabled_ == on)
        return true;
    virtualUsbEnabled_ = on;
    if (engine_ == nullptr || synth_ == nullptr)
        return true;

    if (!on) {
        virtualUsb_.reset();
        return true;
    }

    auto watch = std::make_unique<VirtualUsbWatch>(*this);
    std::string bindErr;
    if (!watch->start(&bindErr)) {
        virtualUsbEnabled_ = false;
        if (error != nullptr)
            *error = bindErr.empty() ? juce::String("Could not bind Virtual USB port 127.0.0.1:17621")
                                     : juce::String(bindErr);
        return false;
    }
    if (bridge_ != nullptr)
        watch->attachAdapter(bridge_->localAdminLinkOptions());
    virtualUsb_ = std::move(watch);
    return true;
}

void NetworkShareController::detach()
{
    if (virtualUsb_ != nullptr)
        virtualUsb_->detachAdapter();
    virtualUsb_.reset();
    bridge_.reset();
    engine_ = nullptr;
    synth_ = nullptr;
}

void NetworkShareController::setPanelWheels(const g2::proto::PanelWheels& wheels)
{
    latestWheels_ = wheels;
    if (bridge_)
        bridge_->server.setPanelWheels(wheels);
    if (virtualUsb_)
        virtualUsb_->server.setPanelWheels(wheels);
}

bool NetworkShareController::attachDesktopLink(juce::String* error)
{
    if (engine_ == nullptr || synth_ == nullptr)
        return false;

    if (virtualUsb_ != nullptr)
        virtualUsb_->detachAdapter();
    bridge_.reset();
    drainMachineUsbIn(engine_->machine());

    auto startBridge = [&](bool lanShare, std::string* bindErrOut) -> bool {
        const std::string adminToken = randomHexToken();
        g2::bridge::BridgeServer::Options opts;
        opts.socketPath.clear();
        opts.tcpListen = true;
        opts.tcpHost = lanShare ? "0.0.0.0" : "127.0.0.1";
        opts.tcpPort = lanShare ? g2::bridge::kDefaultTcpPort : 0;
        opts.requireTcpAuth = true;
        opts.adminToken = adminToken;
        opts.allowTcpDestructiveOps = false;
        opts.stay = true;
        auto next = std::make_unique<Bridge>(*this, *engine_, g2emu::emulatedG2Link(engine_->machine()),
                                             std::move(opts), adminToken, lanShare);
        if (!next->start(bindErrOut))
            return false;
        next->server.setPanelWheels(latestWheels_);
        next->syncPanelState(true);
        next->server.setPanelAnalogHandler(onAnalog_);
        const auto adminOpts = next->localAdminLinkOptions();
        bridge_ = std::move(next);
        if (virtualUsb_ != nullptr)
            virtualUsb_->attachAdapter(adminOpts);
        synth_->connectEmulated(std::make_unique<g2::bridge::BridgeLink>(adminOpts));
        return true;
    };

    if (enabled_) {
        std::string bindError;
        if (startBridge(/*lanShare=*/true, &bindError))
            return true;
        enabled_ = false;
        if (error != nullptr)
            *error = bindError.empty() ? juce::String("Could not bind TCP port 17620") : juce::String(bindError);
    }

    std::string localErr;
    if (startBridge(/*lanShare=*/false, &localErr))
        return true;

    // Fallback if even loopback ephemeral TCP failed: connect directly to Emulated G2.
    synth_->connectEmulated(g2emu::emulatedG2Link(engine_->machine()));
    return true;
}

bool NetworkShareController::attach(EmulatedSoundEngine& engine, g2ui::SynthSync& synth,
                                    const g2::proto::PanelWheels& initialWheels, AnalogCallback onAnalog,
                                    juce::String* error)
{
    engine_ = &engine;
    synth_ = &synth;
    latestWheels_ = initialWheels;
    onAnalog_ = std::move(onAnalog);

    if (virtualUsbEnabled_ && (!virtualUsb_ || !virtualUsb_->server.listening())) {
        virtualUsb_.reset();
        auto watch = std::make_unique<VirtualUsbWatch>(*this);
        if (watch->start(nullptr))
            virtualUsb_ = std::move(watch);
    }

    if (virtualUsb_ != nullptr)
        virtualUsb_->server.setPanelWheels(latestWheels_);

    return attachDesktopLink(error);
}
