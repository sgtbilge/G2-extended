// Owns the in-process Emulated G2 lifecycle, flash capture (sync + async worker),
// expansion benchmark, network bridge sharing, and G2X panel translation
// (extracted from G2EditorProcessor, X-42, X-33).
#pragma once

#include "EmulatedSoundEngine.h"
#include "EmulatorHost.h"
#include "LiveMidiTelemetry.h"
#include "NetworkShareController.h"
#include "PatchDocument.h"
#include "ProjectState.h"
#include "SynthSync.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <thread>
#include <vector>

class EmulatorController {
public:
    struct Host {
        g2ui::PatchDocument& document;
        g2ui::SynthSync& synth;
        g2io::ProjectState& projectState;
        g2ui::LiveMidiTracker& liveMidi;
        const juce::CriticalSection& callbackLock;
        double& sampleRate;
        int& blockSize;
        std::atomic<bool>& hostClockOn;
        std::atomic<bool>& mixOut34;
        std::atomic<bool>& micInput;
        std::atomic<float>& masterLevel;
        std::atomic<float>& micLevel;
        std::atomic<float>& modWheel;
        std::atomic<float>& globalWheel1;
        std::atomic<float>& globalWheel2;
        std::atomic<float>& pitchStick;
        bool isStandalone = false;
        int wrapperType = 0;
        std::function<void(int)> setLatencySamples;
        std::function<void()> refreshState;
        std::function<void(g2ui::PanelAnalog, float)> onRemotePanelAnalog;
    };

    explicit EmulatorController(Host host);
    ~EmulatorController();

    // Direct pointer to the running engine (audio thread holds callbackLock; message thread swaps under callbackLock).
    EmulatedSoundEngine* engine() const { return emulated_.get(); }
    bool running() const { return emulated_ != nullptr; }
    bool wanted() const { return emulatorWanted_; }
    void setWanted(bool wanted) { emulatorWanted_ = wanted; }
    juce::String lastError() const { return lastError_; }
    void clearError() { lastError_.clear(); }

    // Lifecycle & state sync (message thread).
    void scheduleAutoStart();
    void autoStart();
    juce::String start(const juce::File& firmware);
    void stop(bool captureFlashFirst);
    void onSynthChanged();
    void onStateLoaded(bool hasProjectFlash);
    void invalidatePendingFlashCapture() { ++flashCaptureEpoch_; }
    void tick1Hz();

    // Audio settings & expansion.
    int emulatorsInHost() const;
    int buffer() const;
    void setBuffer(int buffer);
    bool expansion() const;
    void setExpansion(bool on);
    bool testExpansion(std::function<void(const g2ui::ExpansionTest&)> done);
    double latencyMs(int buffer) const;
    int dropouts() const;
    void setMixOut34(bool on);
    void setMic(bool in1IsMic, float level);
    void applySynthSettings();
    void applyLoadedWheels();

    // LAN sharing (g2bridge TCP + Bonjour).
    bool networkShare() const { return networkShare_.enabled(); }
    bool setNetworkShare(bool on, juce::String* error = nullptr);
    std::uint16_t networkSharePort() const { return networkShare_.port(); }
    juce::String networkSharePin() const { return networkShare_.pin(); }
    void syncNetworkWheels();

    // Localhost Virtual USB port (127.0.0.1:17621) for iPad Simulator Direct USB.
    bool virtualUsbEnabled() const { return networkShare_.virtualUsbEnabled(); }
    bool setVirtualUsbEnabled(bool on, juce::String* error = nullptr) { return networkShare_.setVirtualUsbEnabled(on, error); }
    std::uint16_t virtualUsbPort() const { return networkShare_.virtualUsbPort(); }
    bool virtualUsbClientConnected() const { return networkShare_.virtualUsbClientConnected(); }

    // Front panel & MIDI (message thread).
    void midiIn(std::span<const std::uint8_t> bytes);
    g2ui::PanelSnapshot panelSnapshot() const;
    void panelButton(g2ui::PanelButton button, bool down);
    void panelEncoder(int encoder, int steps);
    void panelAnalog(g2ui::PanelAnalog control, float value);
    bool panelKey(int midiNote, bool down, float velocity);

    // Audio-thread diagnostic output capture.
    void recordAudioCapture(const juce::AudioBuffer<float>& buffer, int outs);

private:
    void setEngine(std::unique_ptr<EmulatedSoundEngine> next);
    bool attachLink(EmulatedSoundEngine& engine, juce::String* error = nullptr);
    void reportError(const juce::String& error);
    void captureFlash();
    void captureFlashAsync();
    std::vector<std::uint8_t> startingFlash() const;
    void applyBuffer();
    void checkCapture();

    Host host_;
    std::unique_ptr<EmulatedSoundEngine> emulated_;
    NetworkShareController networkShare_;
    juce::File emulatorFirmware_;
    int emulatedSentGeneration_ = -1;
    bool emulatedLocal_ = false;
    bool emulatedFresh_ = false;
    bool emulatorWanted_ = true;
    std::uint64_t flashSeen_ = 0;
    int flashQuiet_ = 0;
    int dropoutsShown_ = 0;
    juce::String lastError_;

    std::thread expansionTest_;
    std::atomic<bool> stopExpansionTest_{false};
    bool testingExpansion_ = false;

    std::thread flashCompressThread_;
    bool flashCompressing_ = false;
    std::uint64_t flashCaptureEpoch_ = 0;

    std::vector<float> capture_;
    std::atomic<std::size_t> captured_{0};
    std::atomic<bool> capturing_{false};
    std::uint64_t captureMissing_ = 0;

    std::shared_ptr<int> alive_ = std::make_shared<int>(0);
};
