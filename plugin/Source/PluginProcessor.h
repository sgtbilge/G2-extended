#pragma once

#include "AutomationBank.h"
#include "EmulatorHost.h"
#include "HardwarePanel.h"
#include "MidiForwarder.h"
#include "PatchDocument.h"
#include "HostClock.h"
#include "ProjectState.h"
#include "SoundEngine.h"
#include "SynthSync.h"
#include "UsbNoteTracker.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <thread>

// The patch editor as a plugin (and the stand-alone app). It owns the patch
// being edited and stores it in the host's project, so the patch is recalled
// with the project; exposes the patch's knobs, morph dials and variation as
// automatable parameters (AutomationBank); forwards its MIDI to a hardware
// port into a G2 (MidiForwarder); and holds the editor's connection to a G2
// (SynthSync). Its audio output is the emulated G2's, while the editor is
// connected to it; otherwise silence (a G2 makes its own sound). Its audio
// inputs are the emulated G2's IN 1-4 (the buses and levels: AudioIo.h), its
// MIDI output the emulated G2's MIDI OUT.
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
    // The emulated G2's MIDI OUT (notes from the Live view's keyboard, controllers, clock, dumps, MIDI modules);
    // a build without the emulator sends nothing.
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
    // VST3: the inputs are side-chain (aux) buses, as an instrument's are; it has no main input.
    juce::VST3ClientExtensions* getVST3ClientExtensions() override { return &vst3_; }

    g2ui::PatchDocument& document() { return document_; }
    MidiForwarder& midiOutput() { return midiOut_; }
    g2ui::SynthSync& synth() { return synth_; }

    // EmulatorHost: the emulated G2 (when built with G2_BUILD_EMU) and the USB hardware front panel / Live keyboard.
    float masterLevel() const override;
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
    bool emulatorAvailable() const override { return true; }
    juce::String startEmulator(const juce::File& firmware) override;
    bool emulatorRunning() const override { return emulated_ != nullptr; }
    int emulatorsInHost() const override;
    int emulatorBuffer() const override;
    void setEmulatorBuffer(int buffer) override;
    bool emulatorExpansion() const override;
    void setEmulatorExpansion(bool on) override;
    bool testExpansion(std::function<void(const g2ui::ExpansionTest&)> done) override;
    double emulatorLatencyMs(int buffer) const override;
    int emulatorDropouts() const override;
    bool hostClock() const override { return hostClockOn_; }
    bool mixOut34() const override { return mixOut34_; }
    float micLevel() const override { return micLevel_; }
    bool micInput() const override { return micInput_; }
    void setMicInput(bool on) override;
    void setMixOut34(bool on) override;
    void setHostClock(bool on) override;
    bool networkShare() const override { return networkShare_; }
    bool setNetworkShare(bool on, juce::String* error = nullptr) override;
    std::uint16_t networkSharePort() const override;
    juce::String networkSharePin() const override;
#endif
    // Non-empty if the last host state restore had errors (shown when editor opens, X-13).
    juce::String restoreWarning() const { return restoreWarning_; }
    void clearRestoreWarning() { restoreWarning_.clear(); }

private:
    static BusesProperties buses();
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void timerCallback() override; // keeps the emulated G2's flash in the state
    void loadState(std::vector<std::uint8_t> bytes, std::uint64_t loadSeq);
    std::vector<std::uint8_t> encodeState() const;
    void refreshState();
    void scheduleStateRefresh();
    void flushStateIfDirty();
    // Swaps the emulated G2's engine (nullptr: none) while the audio thread
    // does not run; the old one is destroyed here, on the message thread.
    void setEmulated(std::unique_ptr<SoundEngine> engine);
    bool hardwarePanelActive() const;
    void applyHardwareAction(const g2ui::HardwarePanelAction& action);
    void releaseHardwareKeys();
    void updateUsbNoteBridge();
    void drainUsbMidi();
    // The emulated G2's system settings once it is up: a factory G2's on an erased memory, and what the options need.
    void applySynthSettings();
#if G2FRESH_EMULATOR
    // Starts the emulated G2 if it should run (it ran when the project was saved, or a new instance), does not run
    // yet, and the G2 OS is known.
    void autoStartEmulator();
    // The running emulated G2's flash into the state (synchronously for teardown/restart,
    // or gzipped/base64-encoded on a worker thread during periodic timer captures, X-41).
    void captureFlash();
    void captureFlashAsync();
    std::vector<std::uint8_t> startingFlash() const;
    // The running emulated G2 takes the buffer the settings ask for, and the host learns the new latency.
    void applyBuffer();
    juce::File emulatorFirmware_; // the G2 OS the running emulated G2 started from (for a restart)
    // The computer test (testExpansion): its thread, asked to stop and joined when the processor goes.
    std::thread expansionTest_;
    std::atomic<bool> stopExpansionTest_{false};
    bool testingExpansion_ = false;
    std::thread flashCompressThread_;
    bool flashCompressing_ = false;
    std::uint64_t flashCaptureEpoch_ = 0;
    int dropoutsShown_ = 0; // as the editor last heard of them
#endif

    g2ui::PatchDocument document_;
    MidiForwarder midiOut_;
    std::unique_ptr<AutomationBank> automation_;
    // The emulated G2 (EmulatedSoundEngine) while the editor is connected to
    // it: the only sound G2fresh makes. Before synth_, whose link uses it.
    std::unique_ptr<SoundEngine> emulated_;
#if G2FRESH_EMULATOR
    struct EmuNetworkBridge;
    bool attachEmulatorLink(class EmulatedSoundEngine& engine, juce::String* error = nullptr);
    std::unique_ptr<EmuNetworkBridge> emuBridge_;
    bool networkShare_ = false;
#endif
    int emulatedSentGeneration_ = -1; // the document (PatchDocument::generation) last sent to the emulated G2, -1: none
    bool emulatedLocal_ = false; // its system settings applied once it was up (applySynthSettings)
    bool emulatedFresh_ = false; // it started from an erased memory and has not got a factory G2's settings yet
    // In the state: whether the emulated G2 runs (it starts again with the project), and its flash (gzip + cached
    // base64 in projectState_): each plugin instance keeps its own synth memory in the host's project.
    bool emulatorWanted_ = true;
    mutable g2io::ProjectState projectState_;
    // Diagnostics: a file named "capture" in G2fresh's settings folder makes the plugin record 20 s of its output
    // to "G2fresh capture.wav" on the Desktop (with the dropouts counted), for checking what a host hears.
    std::vector<float> capture_; // interleaved stereo
    std::atomic<std::size_t> captured_{0};
    std::atomic<bool> capturing_{false};
    std::uint64_t captureMissing_ = 0;
    void checkCapture();
    std::uint64_t flashSeen_ = 0;
    int flashQuiet_ = 0;
    // The host's tempo and transport as MIDI clock into the emulated G2 (HostClock: audio thread only).
    std::atomic<bool> hostClockOn_{false}; // opt-in: it changes the patch's tempo
    std::atomic<float> masterLevel_{1.0f}; // the panel's Master Level knob (in the state)
    std::atomic<bool> mixOut34_{false}; // Out 3/4 into Out 1/2 when not routed (in the state)
    // The microphone (in the state): whether In 1 is the XLR input instead of the IN 1 jack, and the Mic Level knob
    std::atomic<bool> micInput_{false};
    std::atomic<float> micLevel_{0.5f};
    std::atomic<float> modWheel_{0.5f};       // emulated G2 stone Mod Wheel (0..1, center default, persisted)
    std::atomic<float> globalWheel1_{0.5f};   // emulated G2 stone Global Wheel 1 (0..1, center default, persisted)
    std::atomic<float> globalWheel2_{0.5f};   // emulated G2 stone Global Wheel 2 (0..1, center default, persisted)
    std::atomic<float> hwModWheel_{0.5f};     // runtime wheel state when controlling physical hardware (not persisted)
    std::atomic<float> hwGlobalWheel1_{0.5f};
    std::atomic<float> hwGlobalWheel2_{0.5f};
    std::atomic<float> pitchStick_{0.5f};     // live spring-driven Pitch Stick (0..1, 0.5 = center, never persisted)
    juce::AudioBuffer<float> inputs_; // the block's In 1-4, taken before the outputs are written (sized in prepareToPlay)
    struct Vst3 final : juce::VST3ClientExtensions {
        bool getPluginHasMainInput() const override { return false; }
    } vst3_;
    std::atomic<bool> resetClock_{false};
    HostClock hostClock_;
    juce::MidiBuffer clockMidi_; // the track's MIDI plus the clock, made on the audio thread (sized in prepareToPlay)
    double sampleRate_ = 0.0;
    int blockSize_ = 512;
    g2ui::SynthSync synth_{document_}; // the G2 connection outlives the editor window
    g2ui::SynthSync::Kind lastSynthKind_ = g2ui::SynthSync::Kind::None;
    mutable g2ui::HardwarePanel hardwarePanel_; // Live front-panel state when synced to a USB/Virtual G2
    struct HeldHardwareKey {
        std::int8_t note = -1;
        std::uint8_t channel = 0;
        bool usedUsb = false;
    };
    std::array<HeldHardwareKey, 128> hardwareKeys_{};
    // Lock-free external MIDI -> USB CMPlayNote bridge (used when connected to a hardware G2 on USB without DIN MIDI out).
    struct UsbMidiMsg {
        std::array<std::uint8_t, 3> data{};
        std::uint8_t size = 0;
    };
    static constexpr int kUsbMidiFifoSize = 512;
    juce::AbstractFifo usbMidiFifo_{kUsbMidiFifoSize};
    std::array<UsbMidiMsg, kUsbMidiFifoSize> usbMidiRing_{};
    std::atomic<bool> usbNoteBridgeActive_{false};
    g2ui::UsbNoteTracker usbNotes_;
    g2ui::LiveMidiTracker liveMidi_;   // lock-free live MIDI key/expression state for LiveView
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
    std::vector<std::uint8_t> stateBytes_; // the patch as a .pch2, for the host
    bool preserveCorruptState_ = false;    // keep original stateBytes_ until the user edits after a failed restore (X-13)
    int preservedStateGeneration_ = -1;
    juce::String restoreWarning_;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0); // guards deferred state loads

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(G2EditorProcessor)
};
