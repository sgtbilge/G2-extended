// The emulated G2 and live front panel as the editor sees them, split into
// focused capability interfaces (X-42):
//   - EmulatorControl:     emulator lifecycle, buffer/expansion, audio routing, status/errors
//   - NetworkShareControl: LAN tablet bridge sharing (g2bridge TCP + Bonjour)
//   - LivePanelControl:    Live view front panel, stone wheels, pitch stick, keyboard & MIDI
// EmulatorHost composes all three so existing callers can use one pointer while
// individual views can narrow to the capability they need.
#pragma once

#include "G2Panel.h"
#include "LiveMidiTelemetry.h"

#include <juce_core/juce_core.h>

#include <cstdint>
#include <functional>
#include <span>

namespace g2ui {

// What the computer test found (EmulatorControl::testExpansion).
struct ExpansionTest {
    juce::String error;      // why it did not measure; empty when it did
    double speed = 0;        // a heavy patch on eight DSPs, x real time (off-line), on the fastest threads tried
    int threads = 0;         // those threads, which the emulated G2 then uses with the board
    int voices = 0;          // the voices the G2 OS gave that patch (7 on eight DSPs, as the manual says)
    enum Advice { Holds, QuietOnly, TooSlow } advice = TooSlow;
    int othersRunning = 0;   // other emulated G2s in this host while it measured (they slow it down)
};

class EmulatorControl {
public:
    virtual ~EmulatorControl() = default;
    virtual bool emulatorAvailable() const { return false; }
    // Starts it from the OS updater or .nmg2 image at `firmware` and connects the editor to
    // it (SynthSync::connectEmulated). Returns why not, or "" when started.
    virtual juce::String startEmulator(const juce::File& firmware)
    {
        juce::ignoreUnused(firmware);
        return "this build has no emulator";
    }
    // Whether it runs now.
    virtual bool emulatorRunning() const { return false; }
    // Last emulator start/restart/firmware-missing error surfaced to the user (X-33).
    virtual juce::String lastEmulatorError() const { return {}; }
    // Whether the host's tempo and transport drive the emulated G2's master clock (MIDI clock into its MIDI IN).
    virtual bool hostClock() const { return false; }
    virtual void setHostClock(bool on) { juce::ignoreUnused(on); }
    // Whether Out 3/4 are mixed into Out 1/2 when the host does not take the Out 3/4 output.
    virtual bool mixOut34() const { return false; }
    virtual void setMixOut34(bool on) { juce::ignoreUnused(on); }
    // Whether the audio input In 1 is the XLR microphone input, through its preamp, instead of the IN 1 jack.
    virtual bool micInput() const { return false; }
    virtual void setMicInput(bool on) { juce::ignoreUnused(on); }
    // Its buffer: 0 Low, 1 Normal, 2 Safe (plugin/Source/AudioIo.h).
    virtual int emulatorBuffer() const { return 0; }
    virtual void setEmulatorBuffer(int buffer) { juce::ignoreUnused(buffer); }
    // Whether it has the voice expansion board (eight DSPs instead of four).
    virtual bool emulatorExpansion() const { return false; }
    virtual void setEmulatorExpansion(bool on) { juce::ignoreUnused(on); }
    // Measures how fast this computer runs a heavy patch on eight DSPs (about 20 s, off the message thread).
    virtual bool testExpansion(std::function<void(const ExpansionTest&)> done)
    {
        juce::ignoreUnused(done);
        return false;
    }
    // Latency from MIDI or input to output with that buffer, in milliseconds (0: not running).
    virtual double emulatorLatencyMs(int buffer) const
    {
        juce::ignoreUnused(buffer);
        return 0.0;
    }
    // Blocks of audio it was late for since it started.
    virtual int emulatorDropouts() const { return 0; }
    // How many emulated G2s run in this host process (all plugin instances).
    virtual int emulatorsInHost() const { return 0; }
};

class NetworkShareControl {
public:
    virtual ~NetworkShareControl() = default;
    // Shares the running Emulated G2 over TCP (g2bridge protocol, default port 17620)
    // so remote tablet companions (G2Tablet on iPad/Android) can use it as live hardware.
    // Returns false and writes `error` if listening failed (networkShare() stays false).
    virtual bool networkShare() const { return false; }
    virtual bool setNetworkShare(bool on, juce::String* error = nullptr)
    {
        juce::ignoreUnused(on, error);
        return false;
    }
    virtual std::uint16_t networkSharePort() const { return 0; }
    virtual juce::String networkSharePin() const { return {}; }

    // Localhost Virtual USB port (127.0.0.1:17621 by default while the Emulated G2 runs)
    // so G2Tablet in the iPad Simulator can plug directly into the emulated G2's USB chip.
    virtual bool virtualUsbEnabled() const { return false; }
    virtual bool setVirtualUsbEnabled(bool on, juce::String* error = nullptr)
    {
        juce::ignoreUnused(on, error);
        return false;
    }
    virtual std::uint16_t virtualUsbPort() const { return 0; }
    virtual bool virtualUsbClientConnected() const { return false; }
};

class LivePanelControl {
public:
    virtual ~LivePanelControl() = default;
    // The panel's Master Level knob, 0 .. 1 (kept by the host with the project).
    virtual float masterLevel() const { return 1.0f; }
    // The panel's Mic Level knob, 0 .. 1 (kept with the project): XLR mic preamp gain.
    virtual float micLevel() const { return 0.5f; }
    // The three stone modulation wheels (0 .. 1, center 0.5) and spring-driven Pitch Stick.
    virtual float modWheel() const { return 0.5f; }
    virtual float globalWheel1() const { return 0.5f; }
    virtual float globalWheel2() const { return 0.5f; }
    virtual float pitchStick() const { return 0.5f; }
    // MIDI into its MIDI IN (e.g. the on-screen keyboard), from the message thread.
    virtual void emulatorMidi(std::span<const std::uint8_t> bytes) { juce::ignoreUnused(bytes); }

    // Front panel state & input (Live view), from the message thread.
    virtual PanelSnapshot panel() const { return {}; }
    virtual void panelButton(PanelButton button, bool down) { juce::ignoreUnused(button, down); }
    virtual void panelEncoder(int encoder, int steps) { juce::ignoreUnused(encoder, steps); }
    virtual void panelAnalog(PanelAnalog control, float value) { juce::ignoreUnused(control, value); }
    virtual bool panelKey(int midiNote, bool down, float velocity)
    {
        juce::ignoreUnused(midiNote, down, velocity);
        return false;
    }
    virtual LiveMidiSnapshot liveMidi() const { return {}; }
};

class EmulatorHost : public EmulatorControl, public NetworkShareControl, public LivePanelControl {
public:
    ~EmulatorHost() override = default;
};

} // namespace g2ui
