#include "NetworkShareController.h"

#include "EmulatedSoundEngine.h"
#include "G2Panel.h"
#include "SynthSync.h"

#include "g2/bridge/bridge_link.hpp"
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

// Dormant SynthLink installed on SynthSync (`Kind::Emulated`) while an external
// USB host (G2Tablet in iPad Simulator) owns the Emulated G2's single ISP1181
// USB port. Keeps EmulatedSoundEngine's 96 kHz DSPs, audio output, MIDI, and
// Live Front Panel running uninterrupted while showing clear toolbar status.
class ParkedUsbLink final : public g2::proto::SynthLink {
public:
    explicit ParkedUsbLink(std::string label) : label_(std::move(label)) {}

    void setListener(Listener*) override {}
    void tick() override {}
    g2::proto::Status status() const override { return g2::proto::Status::NoDevice; }
    bool synced() const override { return false; }
    std::string statusLine() const override { return label_; }
    const g2::proto::SynthState& state() const override { return empty_; }
    void restart() override {}
    void resync() override {}
    void resyncSlot(int) override {}

    void sendPatch(int, const g2::Patch&, const std::string&) override {}
    void sendPerformance(const g2::Performance&, const std::string&, std::optional<bool>) override {}
    void setParam(int, g2::Location, g2::u8, g2::u8, g2::u8, g2::u8) override {}
    void selectParam(int, g2::Location, g2::u8, g2::u8) override {}
    void setMorph(int, g2::Location, g2::u8, g2::u8, g2::u8, int, g2::u8, bool) override {}
    void selectVariation(int, g2::u8) override {}
    void copyVariation(int, g2::u8, g2::u8) override {}
    void setMode(int, g2::Location, g2::u8, g2::u8, g2::u8) override {}
    void assignKnob(int, int, g2::Location, g2::u8, g2::u8) override {}
    void deassignKnob(int, int) override {}
    void assignMidiCc(int, g2::u8, g2::Location, g2::u8, g2::u8) override {}
    void deassignMidiCc(int, g2::u8) override {}
    void selectSlot(int) override {}
    void loadFromFlash(int, g2::u8, g2::u8) override {}
    void storeToFlash(int, g2::u8, g2::u8) override {}
    void playNote(g2::u8, bool) override {}
    void edit(int, std::vector<g2::proto::Molecule>) override {}

private:
    std::string label_;
    g2::proto::SynthState empty_{};
};

void drainMachineUsbIn(g2emu::Machine& machine)
{
    g2emu::Machine::UsbIn unused;
    while (machine.usbTake(unused)) {
    }
}

g2::bridge::VirtualUsbDevicePort makeMachineUsbPort(g2emu::Machine& machine)
{
    machine.plugUsb();
    drainMachineUsbIn(machine);

    g2::bridge::VirtualUsbDevicePort port;
    port.arrived = [&machine] { return machine.usbArrived(); };
    port.takeIn = [&machine](bool& isBulk, std::vector<std::uint8_t>& data) {
        g2emu::Machine::UsbIn in;
        if (!machine.usbTake(in))
            return false;
        isBulk = in.bulk;
        data = std::move(in.data);
        return true;
    };
    port.sendOut = [&machine](std::span<const std::uint8_t> frame) {
        machine.usbSend(frame);
    };
    return port;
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

struct NetworkShareController::Bridge final : private juce::Timer {
    EmulatedSoundEngine& engine;
    g2::bridge::BridgeServer server;
    std::uint64_t lastPanelGeneration = 0;
    int panelPollDivider = 0;
#ifdef __APPLE__
    DNSServiceRef bonjourRef = nullptr;
#endif

    Bridge(EmulatedSoundEngine& eng, std::unique_ptr<g2::proto::LocalLink> link, g2::bridge::BridgeServer::Options opts)
        : engine(eng), server(std::move(link), std::move(opts))
    {
    }

    void syncPanelState(bool force = false)
    {
        const auto gen = engine.machine().panel().generation;
        if (!force && gen == lastPanelGeneration)
            return;
        lastPanelGeneration = gen;
        server.setPanelState(capturePanelMirror(engine));
    }

    bool start(std::string* error = nullptr)
    {
        if (!server.start(error))
            return false;
#ifdef __APPLE__
        // Advertise _g2bridge._tcp over Bonjour so G2Tablet discovers this desktop host (T-32).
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
        if (++panelPollDivider >= 3) { // ~33 Hz live OS panel LED/ring/LCD mirror
            panelPollDivider = 0;
            syncPanelState(false);
        }
    }
};

struct NetworkShareController::VirtualUsbWatch final : private juce::Timer {
    NetworkShareController& owner;
    g2::bridge::VirtualUsbServer server;
    std::uint64_t lastPanelGeneration = 0;
    int panelPollDivider = 0;
    std::shared_ptr<int> alive = std::make_shared<int>(0);

    explicit VirtualUsbWatch(NetworkShareController& o) : owner(o) {}

    void syncPanelState(bool force = false)
    {
        if (owner.engine_ == nullptr)
            return;
        const auto gen = owner.engine_->machine().panel().generation;
        if (!force && gen == lastPanelGeneration)
            return;
        lastPanelGeneration = gen;
        server.setPanelState(capturePanelMirror(*owner.engine_));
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
        syncPanelState(true);
        startTimerHz(100);
        return true;
    }

    ~VirtualUsbWatch() override
    {
        alive.reset();
        stopTimer();
        server.stop();
    }

private:
    void timerCallback() override
    {
        if (owner.engine_ == nullptr || owner.synth_ == nullptr)
            return;
        const auto ev = server.pollHandover();
        if (ev.clientWaitingForDevice) {
            owner.parkDesktopLinkForVirtualUsb();
            server.setPanelWheels(owner.latestWheels_);
            syncPanelState(true);
            server.activateDevice(makeMachineUsbPort(owner.engine_->machine()));
        } else if (ev.clientDisconnected) {
            drainMachineUsbIn(owner.engine_->machine());
            owner.attachDesktopLink(nullptr);
        }
        if (server.clientConnected() && ++panelPollDivider >= 3) { // ~33 Hz live OS panel LED/ring/LCD mirror
            panelPollDivider = 0;
            syncPanelState(false);
        }
    }
};

NetworkShareController::NetworkShareController() = default;
NetworkShareController::~NetworkShareController() = default;

std::uint16_t NetworkShareController::port() const
{
    return bridge_ ? bridge_->server.tcpPort() : 0;
}

juce::String NetworkShareController::pin() const
{
    return bridge_ ? juce::String(bridge_->server.authToken()) : juce::String{};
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
        const bool hadClient = virtualUsbClientConnected();
        virtualUsb_.reset();
        if (hadClient) {
            drainMachineUsbIn(engine_->machine());
            attachDesktopLink(nullptr);
        }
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
    virtualUsb_ = std::move(watch);
    return true;
}

void NetworkShareController::detach()
{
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

void NetworkShareController::parkDesktopLinkForVirtualUsb()
{
    if (synth_ == nullptr)
        return;
    bridge_.reset();
    const auto p = virtualUsbPort();
    std::string msg = "Emulated G2 (USB -> Simulator";
    if (p != 0)
        msg += " :" + std::to_string(p);
    msg += ")";
    synth_->connectEmulated(std::make_unique<ParkedUsbLink>(std::move(msg)));
}

bool NetworkShareController::attachDesktopLink(juce::String* error)
{
    if (engine_ == nullptr || synth_ == nullptr)
        return false;

    bridge_.reset();
    drainMachineUsbIn(engine_->machine());

    if (enabled_) {
        const std::string adminToken = randomHexToken();
        g2::bridge::BridgeServer::Options opts;
        opts.socketPath.clear();
        opts.tcpListen = true;
        opts.tcpHost = "0.0.0.0"; // explicitly opted in via "Share on Network"
        opts.tcpPort = g2::bridge::kDefaultTcpPort;
        opts.requireTcpAuth = true;
        opts.adminToken = adminToken;
        opts.allowTcpDestructiveOps = false;
        opts.stay = true;
        auto next = std::make_unique<Bridge>(*engine_, g2emu::emulatedG2Link(engine_->machine()), opts);
        std::string bindError;
        if (next->start(&bindError)) {
            next->server.setPanelWheels(latestWheels_);
            next->syncPanelState(true);
            next->server.setPanelAnalogHandler(onAnalog_);
            const auto listenPort = next->server.tcpPort();
            bridge_ = std::move(next);
            g2::bridge::BridgeLink::Options linkOpts;
            linkOpts.socketPath.clear();
            linkOpts.tcpHost = "127.0.0.1";
            linkOpts.tcpPort = listenPort;
            linkOpts.authToken = adminToken;
            linkOpts.reconnectMs = 100;
            synth_->connectEmulated(std::make_unique<g2::bridge::BridgeLink>(linkOpts));
            return true;
        }
        enabled_ = false;
        if (error != nullptr)
            *error = bindError.empty() ? juce::String("Could not bind TCP port 17620") : juce::String(bindError);
        synth_->connectEmulated(g2emu::emulatedG2Link(engine_->machine()));
        return false;
    }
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

    if (virtualUsb_ != nullptr) {
        virtualUsb_->server.setPanelWheels(latestWheels_);
        virtualUsb_->syncPanelState(true);
    }

    if (virtualUsbClientConnected()) {
        parkDesktopLinkForVirtualUsb();
        virtualUsb_->server.activateDevice(makeMachineUsbPort(engine.machine()));
        return true;
    }

    return attachDesktopLink(error);
}
