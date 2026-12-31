// Owns the USB hardware / virtual G2 front-panel mirror, held-key tracking, and the
// lock-free external-MIDI -> USB CMPlayNote bridge (extracted from G2EditorProcessor, X-42).
#pragma once

#include "G2Panel.h"
#include "HardwarePanel.h"
#include "LiveMidiTelemetry.h"
#include "MidiForwarder.h"
#include "SynthSync.h"
#include "UsbNoteTracker.h"

#include <juce_core/juce_core.h>

#include <array>
#include <atomic>
#include <cstdint>

class HardwarePanelController {
public:
    HardwarePanelController(g2ui::SynthSync& synth, MidiForwarder& midiOut, g2ui::LiveMidiTracker& liveMidi,
                            std::atomic<float>& pitchStick);

    bool active(bool emulatorRunning) const;
    void reset(bool emulatorRunning);
    void releaseKeys();
    void updateUsbNoteBridge(bool emulatorRunning);

    // Audio thread: lock-free enqueue of note/sustain messages for the USB note bridge.
    void pushAudioMidi(const std::uint8_t* raw, std::size_t size);
    // Message thread (SynthSync::onBeforeTick): drains queued note messages into CMPlayNote.
    void drainUsbMidi(bool emulatorRunning);

    // Live panel state & input while synced to a USB/Virtual G2 (not emulated).
    float masterLevel() const;
    float modWheel() const { return hwModWheel_.load(); }
    float globalWheel1() const { return hwGlobalWheel1_.load(); }
    float globalWheel2() const { return hwGlobalWheel2_.load(); }
    g2ui::PanelSnapshot snapshot() const;
    void handleButton(g2ui::PanelButton button, bool down);
    void handleEncoder(int encoder, int steps);
    void handleAnalog(g2ui::PanelAnalog control, float value);
    bool handleKey(int midiNote, bool down, float velocity);

private:
    void applyAction(const g2ui::HardwarePanelAction& action);

    g2ui::SynthSync& synth_;
    MidiForwarder& midiOut_;
    g2ui::LiveMidiTracker& liveMidi_;
    std::atomic<float>& pitchStick_;

    mutable g2ui::HardwarePanel hardwarePanel_;
    std::atomic<float> hwModWheel_{0.5f};
    std::atomic<float> hwGlobalWheel1_{0.5f};
    std::atomic<float> hwGlobalWheel2_{0.5f};

    struct HeldHardwareKey {
        std::int8_t note = -1;
        std::uint8_t channel = 0;
        bool usedUsb = false;
    };
    std::array<HeldHardwareKey, 128> hardwareKeys_{};

    struct UsbMidiMsg {
        std::array<std::uint8_t, 3> data{};
        std::uint8_t size = 0;
    };
    static constexpr int kUsbMidiFifoSize = 512;
    juce::AbstractFifo usbMidiFifo_{kUsbMidiFifoSize};
    std::array<UsbMidiMsg, kUsbMidiFifoSize> usbMidiRing_{};
    std::atomic<bool> usbNoteBridgeActive_{false};
    g2ui::UsbNoteTracker usbNotes_;
};
