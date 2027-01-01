// Owns the optional in-process TCP g2bridge server (Bonjour _g2bridge._tcp) AND
// the localhost Virtual USB port (127.0.0.1:17621) so G2Tablet in the iPad
// Simulator can plug directly into the running Emulated G2's USB chip.
#pragma once

#include "g2/proto/link.hpp"

#include <juce_core/juce_core.h>

#include <cstdint>
#include <functional>
#include <memory>

class EmulatedSoundEngine;
namespace g2ui {
class SynthSync;
}

class NetworkShareController {
public:
    using AnalogCallback = std::function<void(g2::proto::PanelAnalogControl, float)>;

    NetworkShareController();
    ~NetworkShareController();

    bool enabled() const { return enabled_; }
    void setEnabledFlag(bool on) { enabled_ = on; }
    std::uint16_t port() const;
    juce::String pin() const;

    // Localhost Virtual USB port (127.0.0.1:17621), enabled by default so iPad Simulator
    // Direct USB works out-of-the-box whenever the Emulated G2 is running.
    bool virtualUsbEnabled() const { return virtualUsbEnabled_; }
    bool setVirtualUsbEnabled(bool on, juce::String* error = nullptr);
    std::uint16_t virtualUsbPort() const;
    bool virtualUsbClientConnected() const;

    // Connects `synth` to `engine` through an in-process BridgeServer (loopback-only when sharing is off,
    // LAN + Bonjour when sharing is on) so BOTH G2-extended and any Simulator Direct USB client on
    // 127.0.0.1:17621 stay simultaneously synced without parking the desktop editor.
    bool attach(EmulatedSoundEngine& engine, g2ui::SynthSync& synth, const g2::proto::PanelWheels& initialWheels,
                AnalogCallback onAnalog, juce::String* error = nullptr);
    void detach();
    void setPanelWheels(const g2::proto::PanelWheels& wheels);

private:
    bool attachDesktopLink(juce::String* error = nullptr);

    struct Bridge;
    struct VirtualUsbWatch;
    std::unique_ptr<Bridge> bridge_;
    std::unique_ptr<VirtualUsbWatch> virtualUsb_;
    EmulatedSoundEngine* engine_ = nullptr;
    g2ui::SynthSync* synth_ = nullptr;
    g2::proto::PanelWheels latestWheels_{};
    AnalogCallback onAnalog_;
    bool enabled_ = false;
    bool virtualUsbEnabled_ = true;
};
