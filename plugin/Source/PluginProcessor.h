#pragma once

#include "AutomationBank.h"
#include "EmulatorHost.h"
#include "HardwarePanelController.h"
#include "HostClock.h"
#include "MidiForwarder.h"
#include "PatchDocument.h"
#include "ProjectState.h"
#include "SynthSync.h"

#if G2FRESH_EMULATOR
#include "EmulatorController.h"
#endif

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

// The patch editor as a plugin (and the stand-alone app). Coordinates the patch
// document, host state (ProjectState), MIDI forwarding, synth sync (SynthSync),
// USB front-panel controller (HardwarePanelController), and optional Emulated G2
// controller (EmulatorController, X-42).
class G2EditorProcessor final : public juce::AudioProcessor,
                                public g2ui::EmulatorHost,
                                private juce::ChangeListener,
                                private juce::Timer {
public:
    G2EditorProcessor();
    ~G2EditorProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return JucePlugin_ProducesMidiOutput; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;
    juce::VST3ClientExtensions* getVST3ClientExtensions() override { return &vst3_; }

    g2ui::PatchDocument& document() { return document_; }
    MidiForwarder& midiOutput() { return midiOut_; }
    g2ui::SynthSync& synth() { return synth_; }

    // LivePanelControl
    float masterLevel() const override;
    float micLevel() const override { return micLevel_; }
    float modWheel() const override;
    float globalWheel1() const override;
    float globalWheel2() const override;
    float pitchStick() const override { return pitchStick_.load(); }
    void emulatorMidi(std::span<const std::uint8_t> bytes) override;
    g2ui::PanelSnapshot panel() const override;
    void panelButton(g2ui::PanelButton button, bool down) override;
    void panelEncoder(int encoder, int steps) override;
    void panelAnalog(g2ui::PanelAnalog control, float value) override;
    bool panelKey(int midiNote, bool down, float velocity) override;
    g2ui::LiveMidiSnapshot liveMidi() const override { return liveMidi_.snapshot(); }

#if G2FRESH_EMULATOR
    // EmulatorControl
    bool emulatorAvailable() const override { return true; }
    juce::String startEmulator(const juce::File& firmware) override { return emu_->start(firmware); }
    bool emulatorRunning() const override { return emu_ && emu_->running(); }
    juce::String lastEmulatorError() const override { return emu_ ? emu_->lastError() : juce::String{}; }
    int emulatorsInHost() const override { return emu_->emulatorsInHost(); }
    int emulatorBuffer() const override { return emu_->buffer(); }
    void setEmulatorBuffer(int buffer) override { emu_->setBuffer(buffer); }
    bool emulatorExpansion() const override { return emu_->expansion(); }
    void setEmulatorExpansion(bool on) override { emu_->setExpansion(on); }
    bool testExpansion(std::function<void(const g2ui::ExpansionTest&)> done) override { return emu_->testExpansion(std::move(done)); }
    double emulatorLatencyMs(int buffer) const override { return emu_->latencyMs(buffer); }
    int emulatorDropouts() const override { return emu_->dropouts(); }
    bool hostClock() const override { return hostClockOn_; }
    bool mixOut34() const override { return mixOut34_; }
    bool micInput() const override { return micInput_; }
    void setMicInput(bool on) override;
    void setMixOut34(bool on) override;
    void setHostClock(bool on) override;

    // NetworkShareControl
    bool networkShare() const override { return emu_->networkShare(); }
    bool setNetworkShare(bool on, juce::String* error = nullptr) override { return emu_->setNetworkShare(on, error); }
    std::uint16_t networkSharePort() const override { return emu_->networkSharePort(); }
    juce::String networkSharePin() const override { return emu_->networkSharePin(); }
    bool virtualUsbEnabled() const override { return emu_->virtualUsbEnabled(); }
    bool setVirtualUsbEnabled(bool on, juce::String* error = nullptr) override { return emu_->setVirtualUsbEnabled(on, error); }
    std::uint16_t virtualUsbPort() const override { return emu_->virtualUsbPort(); }
    bool virtualUsbClientConnected() const override { return emu_->virtualUsbClientConnected(); }
#endif

    // Non-empty if the last host state restore had errors (shown when editor opens, X-13).
    juce::String restoreWarning() const { return restoreWarning_; }
    void clearRestoreWarning() { restoreWarning_.clear(); }

private:
    static BusesProperties buses();
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void loadState(std::vector<std::uint8_t> bytes, std::uint64_t loadSeq);
    std::vector<std::uint8_t> encodeState() const;
    void refreshState();
    void scheduleStateRefresh();
    void flushStateIfDirty();
    bool hasEmulatorRunning() const
    {
#if G2FRESH_EMULATOR
        return emu_ && emu_->running();
#else
        return false;
#endif
    }

    g2ui::PatchDocument document_;
    MidiForwarder midiOut_;
    std::unique_ptr<AutomationBank> automation_;

    bool emulatorWanted_ = true;
    mutable g2io::ProjectState projectState_;

    std::atomic<bool> hostClockOn_{false};
    std::atomic<float> masterLevel_{1.0f};
    std::atomic<bool> mixOut34_{false};
    std::atomic<bool> micInput_{false};
    std::atomic<float> micLevel_{0.5f};
    std::atomic<float> modWheel_{0.5f};
    std::atomic<float> globalWheel1_{0.5f};
    std::atomic<float> globalWheel2_{0.5f};
    std::atomic<float> pitchStick_{0.5f};

    juce::AudioBuffer<float> inputs_;
    struct Vst3 final : juce::VST3ClientExtensions {
        bool getPluginHasMainInput() const override { return false; }
    } vst3_;
    std::atomic<bool> resetClock_{false};
    HostClock hostClock_;
    juce::MidiBuffer clockMidi_;
    double sampleRate_ = 0.0;
    int blockSize_ = 512;

    g2ui::SynthSync synth_{document_};
    g2ui::SynthSync::Kind lastSynthKind_ = g2ui::SynthSync::Kind::None;
    g2ui::LiveMidiTracker liveMidi_;
    HardwarePanelController hwPanel_{synth_, midiOut_, liveMidi_, pitchStick_};
#if G2FRESH_EMULATOR
    std::unique_ptr<EmulatorController> emu_;
#endif

    struct StateRefreshTimer final : juce::Timer {
        explicit StateRefreshTimer(G2EditorProcessor& o) : owner(o) {}
        void timerCallback() override
        {
            stopTimer();
            owner.flushStateIfDirty();
        }
        G2EditorProcessor& owner;
    };
    StateRefreshTimer stateRefreshTimer_{*this};
    bool stateDirty_ = false;
    std::atomic<std::uint64_t> stateLoadSeq_{0};
    std::uint64_t appliedStateLoadSeq_ = 0;
    juce::SpinLock stateLock_;
    std::vector<std::uint8_t> stateBytes_;
    bool preserveCorruptState_ = false;
    int preservedStateGeneration_ = -1;
    juce::String restoreWarning_;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(G2EditorProcessor)
};
