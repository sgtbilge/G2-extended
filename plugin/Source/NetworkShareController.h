// Owns the optional in-process TCP g2bridge server and Bonjour _g2bridge._tcp advertisement
// for sharing the running Emulated G2 with tablet companions (extracted from G2EditorProcessor, X-42).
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

    // Connects `synth` to `engine` either directly (when sharing is off) or through the local TCP bridge
    // (when sharing is on). If binding port 17620 fails, clears `enabled_`, sets `error`, and falls back
    // to a direct local link to `engine` (X-34).
    bool attach(EmulatedSoundEngine& engine, g2ui::SynthSync& synth, const g2::proto::PanelWheels& initialWheels,
                AnalogCallback onAnalog, juce::String* error = nullptr);
    void detach();
    void setPanelWheels(const g2::proto::PanelWheels& wheels);

private:
    struct Bridge;
    std::unique_ptr<Bridge> bridge_;
    bool enabled_ = false;
};
