#include "HardwarePanelController.h"

#include "g2/edit.hpp"

#include <algorithm>
#include <cmath>

HardwarePanelController::HardwarePanelController(g2ui::SynthSync& synth, MidiForwarder& midiOut,
                                                 g2ui::LiveMidiTracker& liveMidi, std::atomic<float>& pitchStick)
    : synth_(synth), midiOut_(midiOut), liveMidi_(liveMidi), pitchStick_(pitchStick)
{
}

bool HardwarePanelController::active(bool emulatorRunning) const
{
    return !emulatorRunning
        && (synth_.kind() == g2ui::SynthSync::Kind::G2 || synth_.kind() == g2ui::SynthSync::Kind::Virtual)
        && synth_.link() != nullptr;
}

void HardwarePanelController::reset(bool emulatorRunning)
{
    usbNoteBridgeActive_.store(false, std::memory_order_release);
    usbNotes_.releaseAll([this](std::uint8_t note, bool on) { synth_.playNote(note, on); });
    releaseKeys();
    hardwarePanel_.reset();
    hwModWheel_ = 0.5f;
    hwGlobalWheel1_ = 0.5f;
    hwGlobalWheel2_ = 0.5f;
    updateUsbNoteBridge(emulatorRunning);
}

void HardwarePanelController::applyAction(const g2ui::HardwarePanelAction& action)
{
    using Kind = g2ui::HardwarePanelAction::Kind;
    switch (action.kind) {
    case Kind::None: break;
    case Kind::SelectSlot: synth_.hardwareSelectSlot(action.slot); break;
    case Kind::SelectVariation: synth_.hardwareSelectVariation(action.slot, action.variation); break;
    case Kind::SetParam:
        synth_.hardwareSetParam(action.slot, action.location, action.module, action.param, action.value, action.variation);
        break;
    case Kind::SetPageFocus: synth_.hardwareSetPageFocus(action.slot, action.page); break;
    case Kind::TogglePerfMode: synth_.hardwareSetPerfMode(action.perfMode); break;
    }
}

void HardwarePanelController::releaseKeys()
{
    for (auto& k : hardwareKeys_) {
        if (k.note < 0)
            continue;
        const auto note = static_cast<std::uint8_t>(k.note);
        if (k.usedUsb) {
            synth_.playNote(note, false);
        } else {
            const std::uint8_t msg[3] = {static_cast<std::uint8_t>(0x80 | (k.channel & 0x0F)), note, 64};
            midiOut_.sendNow(msg);
        }
        k = {};
    }
}

void HardwarePanelController::updateUsbNoteBridge(bool emulatorRunning)
{
    const bool on = active(emulatorRunning) && synth_.ready() && !midiOut_.isActive();
    const bool was = usbNoteBridgeActive_.exchange(on, std::memory_order_acq_rel);
    if (was && !on) {
        drainUsbMidi(emulatorRunning);
        usbNotes_.releaseAll([this](std::uint8_t note, bool noteOn) { synth_.playNote(note, noteOn); });
    }
}

void HardwarePanelController::pushAudioMidi(const std::uint8_t* raw, std::size_t size)
{
    if (!usbNoteBridgeActive_.load(std::memory_order_relaxed))
        return;
    if (!g2ui::UsbNoteTracker::isRelevant(raw, size))
        return;
    const auto scope = usbMidiFifo_.write(1);
    if (scope.blockSize1 > 0) {
        auto& dst = usbMidiRing_[static_cast<std::size_t>(scope.startIndex1)];
        dst.size = static_cast<std::uint8_t>((std::min<std::size_t>)(size, 3));
        std::copy(raw, raw + dst.size, dst.data.begin());
    }
}

void HardwarePanelController::drainUsbMidi(bool emulatorRunning)
{
    const int ready = usbMidiFifo_.getNumReady();
    if (ready <= 0)
        return;
    const auto scope = usbMidiFifo_.read(ready);
    const bool send = active(emulatorRunning) && synth_.ready() && !midiOut_.isActive();
    auto handle = [&](const UsbMidiMsg& msg) {
        if (!send)
            return;
        usbNotes_.process(msg.data.data(), msg.size, [this](std::uint8_t note, bool on) { synth_.playNote(note, on); });
    };
    for (int i = 0; i < scope.blockSize1; ++i)
        handle(usbMidiRing_[static_cast<std::size_t>(scope.startIndex1 + i)]);
    for (int i = 0; i < scope.blockSize2; ++i)
        handle(usbMidiRing_[static_cast<std::size_t>(scope.startIndex2 + i)]);
}

float HardwarePanelController::masterLevel() const
{
    const auto* link = synth_.link();
    return hardwarePanel_.activeGainNormalized(link->state(), link->stateRevision());
}

g2ui::PanelSnapshot HardwarePanelController::snapshot() const
{
    const auto* link = synth_.link();
    const auto rev = link->stateRevision();
    hardwarePanel_.syncFromState(link->state(), rev);
    const auto m = liveMidi_.snapshot();
    return hardwarePanel_.snapshot(link->state(), rev, link->connected(), synth_.ready(),
                                   m.anyActive() || m.sustain);
}

void HardwarePanelController::handleButton(g2ui::PanelButton button, bool down)
{
    if (!synth_.ready())
        return;
    const auto* link = synth_.link();
    const auto rev = link->stateRevision();
    hardwarePanel_.syncFromState(link->state(), rev);
    applyAction(hardwarePanel_.handleButton(link->state(), rev, button, down));
}

void HardwarePanelController::handleEncoder(int encoder, int steps)
{
    if (!synth_.ready())
        return;
    const auto* link = synth_.link();
    const auto rev = link->stateRevision();
    hardwarePanel_.syncFromState(link->state(), rev);
    applyAction(hardwarePanel_.handleEncoder(link->state(), rev, encoder, steps));
}

void HardwarePanelController::handleAnalog(g2ui::PanelAnalog control, float value)
{
    using U = g2ui::PanelAnalog;
    if (!synth_.ready())
        return;
    const auto* link = synth_.link();
    const auto rev = link->stateRevision();
    const auto& st = link->state();
    const int slot = hardwarePanel_.activeSlot(st, rev);
    const auto var = hardwarePanel_.activeVariation(st, rev, slot);
    const auto ch = static_cast<std::uint8_t>(hardwarePanel_.activeMidiChannel(st, rev) & 0x0F);

    if (control == U::MasterLevel) {
        const auto val = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(value * 127.0f)), 0, 127));
        constexpr auto loc = g2::Location::Settings;
        constexpr auto mod = static_cast<std::uint8_t>(g2::edit::Setting::Gain);
        if (g2::edit::settingValue(st.slots[static_cast<std::size_t>(slot)].patch, g2::edit::Setting::Gain, 1, var) == 0)
            synth_.hardwareSetParam(slot, loc, mod, 1, 1, var);
        hardwarePanel_.recordPendingParam(slot, loc, mod, 0, var, val, rev);
        synth_.hardwareSetParam(slot, loc, mod, 0, val, var);
        return;
    }
    if (control == U::PitchStick) {
        pitchStick_ = std::clamp(value, 0.0f, 1.0f);
        const float centered = (pitchStick_.load() - 0.5f) * 2.0f;
        const int bend = std::clamp(static_cast<int>(std::lround(8192.0f + centered * 8191.0f)), 0, 16383);
        const std::uint8_t msg[3] = {static_cast<std::uint8_t>(0xE0 | ch), static_cast<std::uint8_t>(bend & 0x7F),
                                     static_cast<std::uint8_t>((bend >> 7) & 0x7F)};
        liveMidi_.processRaw(msg, 3);
        midiOut_.sendNow(msg);
        return;
    }
    if (control == U::ModWheel) {
        hwModWheel_ = std::clamp(value, 0.0f, 1.0f);
        const auto cc = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(value * 127.0f)), 0, 127));
        const std::uint8_t msg[3] = {static_cast<std::uint8_t>(0xB0 | ch), 1, cc};
        liveMidi_.processRaw(msg, 3);
        midiOut_.sendNow(msg);
        return;
    }
    if (control == U::GlobalWheel1 || control == U::GlobalWheel2) {
        const float clamped = std::clamp(value, 0.0f, 1.0f);
        if (control == U::GlobalWheel1)
            hwGlobalWheel1_ = clamped;
        else
            hwGlobalWheel2_ = clamped;
        const auto param = static_cast<std::uint8_t>(control == U::GlobalWheel1 ? 4 : 7);
        const auto val = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(value * 127.0f)), 0, 127));
        constexpr auto loc = g2::Location::Settings;
        constexpr auto mod = static_cast<std::uint8_t>(g2::edit::Setting::Morph);
        hardwarePanel_.recordPendingParam(slot, loc, mod, param, var, val, rev);
        synth_.hardwareSetParam(slot, loc, mod, param, val, var);
    }
}

bool HardwarePanelController::handleKey(int midiNote, bool down, float velocity)
{
    if (!synth_.ready() || midiNote < 0 || midiNote >= 128)
        return false;
    const auto* link = synth_.link();
    const auto rev = link->stateRevision();
    auto& held = hardwareKeys_[static_cast<std::size_t>(midiNote)];
    if (down) {
        const int shifted = std::clamp(midiNote + hardwarePanel_.octaveShift() * 12, 0, 127);
        const int vel = std::clamp(static_cast<int>(std::lround(velocity * 127.0f)), 1, 127);
        const auto ch = static_cast<std::uint8_t>(hardwarePanel_.activeMidiChannel(link->state(), rev) & 0x0F);
        liveMidi_.noteEvent(shifted, true, vel, false);
        const std::uint8_t msg[3] = {static_cast<std::uint8_t>(0x90 | ch), static_cast<std::uint8_t>(shifted),
                                     static_cast<std::uint8_t>(vel)};
        const bool sentMidi = midiOut_.sendNow(msg);
        if (!sentMidi)
            synth_.playNote(static_cast<std::uint8_t>(shifted), true);
        held = {static_cast<std::int8_t>(shifted), ch, !sentMidi};
    } else {
        const int shifted = held.note >= 0 ? static_cast<int>(held.note)
                                           : std::clamp(midiNote + hardwarePanel_.octaveShift() * 12, 0, 127);
        const auto ch = held.note >= 0
                            ? held.channel
                            : static_cast<std::uint8_t>(hardwarePanel_.activeMidiChannel(link->state(), rev) & 0x0F);
        const bool usedUsb = held.note >= 0 ? held.usedUsb : midiOut_.deviceIdentifier().isEmpty();
        held = {};
        liveMidi_.noteEvent(shifted, false, 64, false);
        if (usedUsb) {
            synth_.playNote(static_cast<std::uint8_t>(shifted), false);
        } else {
            const std::uint8_t msg[3] = {static_cast<std::uint8_t>(0x80 | ch), static_cast<std::uint8_t>(shifted), 64};
            if (!midiOut_.sendNow(msg))
                synth_.playNote(static_cast<std::uint8_t>(shifted), false);
        }
    }
    return true;
}
