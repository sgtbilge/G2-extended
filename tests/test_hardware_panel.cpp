// Unit tests for HardwarePanel (ui/HardwarePanel.h): virtual Nord Modular G2X front panel synced to a real
// hardware G2 / G2 Engine (or Virtual G2) over USB.
#include "HardwarePanel.h"
#include "UsbNoteTracker.h"

#include "g2/edit.hpp"
#include "g2/proto/state.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

namespace {

g2::proto::SynthState makeHardwareState()
{
    g2::proto::SynthState st;
    st.version.model = g2::proto::VersionInfo::Engine;
    st.version.firmware = 162;
    st.settings.perfMode = false;
    st.settings.midiChannels = {0, 1, 2, 3};
    st.settings.globalChannel = 15;
    st.voices = {8, 4, 2, 1};
    st.voicesReceived = true;
    st.clock.bpm = 128;
    st.slotFocus = 0;
    st.perfName = "Live Rack";

    for (int s = 0; s < 4; ++s) {
        auto& slot = st.slots[static_cast<std::size_t>(s)];
        slot.patch = g2::Patch::makeDefault();
        slot.name = std::string("Patch ") + static_cast<char>('A' + s);
        st.perfHeader.slots[static_cast<std::size_t>(s)].patchName = slot.name;
        st.perfHeader.slots[static_cast<std::size_t>(s)].enabled = 1;
        st.perfHeader.slots[static_cast<std::size_t>(s)].keyboard = (s == 0) ? 1 : 0;
    }
    st.keyboardEnabled = {true, false, false, false};

    // Put an OscA (type 96) and FltLP (type 92) into Slot A VA and assign them to Page A1 knobs 0..2.
    auto& pA = st.slots[0].patch;
    const auto osc = g2::edit::addModule(pA, g2::Location::Va, 96, 0, 0);
    g2::edit::renameModule(pA, g2::Location::Va, osc, "LeadOsc");
    // Param 0 on OscA is Coarse (0..127), Param 4 is Waveform (small discrete selector).
    g2::edit::setParam(pA, g2::Location::Va, osc, 0, 0, 64);
    g2::edit::setParam(pA, g2::Location::Va, osc, 4, 0, 1);
    g2::edit::assignKnob(pA, 0, g2::Location::Va, osc, 0); // Page A1 Knob 1
    g2::edit::assignKnob(pA, 1, g2::Location::Va, osc, 4); // Page A1 Knob 2

    // Assign Morph Group 1 dial to Page B2 Knob 1 (page = 1*3 + 1 = 4, knob = 4*8 + 0 = 32).
    g2::edit::setSetting(pA, g2::edit::Setting::Morph, 0, 0, 100);
    g2::edit::assignKnob(pA, 32, g2::Location::Settings, static_cast<g2::u8>(g2::edit::Setting::Morph), 0);

    // Put a Global Knob on Page A1 Knob 1 targeting Slot B's Gain Level.
    g2::edit::setSetting(st.slots[1].patch, g2::edit::Setting::Gain, 0, 0, 90);
    st.globalKnobs[0] = g2::file::KnobAssign{
        static_cast<g2::u8>(g2::Location::Settings),
        static_cast<g2::u8>(g2::edit::Setting::Gain),
        0,
        0,
        1, // Slot B
    };

    return st;
}

int litRingIndex(const std::vector<float>& ring)
{
    for (std::size_t i = 0; i < ring.size(); ++i)
        if (ring[i] > 0.5f)
            return static_cast<int>(i);
    return -1;
}

} // namespace

TEST_CASE("HardwarePanel renders LCDs, LEDs, and LED collars from SynthState", "[hardware-panel]")
{
    g2ui::HardwarePanel panel;
    auto st = makeHardwareState();

    // Disconnected -> not live
    {
        const auto s = panel.snapshot(st, 1, false, false, false);
        CHECK_FALSE(s.live);
    }

    // Connected but still syncing -> shows syncing message, not yet live
    {
        const auto s = panel.snapshot(st, 1, true, false, false);
        CHECK_FALSE(s.live);
        CHECK(s.displays[0].text[0].find("Nord Modular G2") != std::string::npos);
        CHECK(s.displays[0].text[1].find("Syncing USB") != std::string::npos);
    }

    // Connected and synced -> live panel populated from hardware state
    const auto s = panel.snapshot(st, 10, true, true, true);
    REQUIRE(s.live);
    CHECK(s.displays[0].text[0] == "A:Patch A       ");
    CHECK(s.displays[0].text[1] == "Var 1  A1   8v  ");

    // Slot A focused & keyboard assigned, Variation 1, Page A, Column 1, Patch mode, MIDI LED, Octave center
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::FocusA)] == 1.0f);
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::FocusB)] == 0.0f);
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::SlotA)] == 1.0f);
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::Var1)] == 1.0f);
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::PageA)] == 1.0f);
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::Column1)] == 1.0f);
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::Patch)] == 1.0f);
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::PerformanceMode)] == 0.0f);
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::Midi)] == 1.0f);
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::Octave3)] == 1.0f);
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::ModWheel)] == 1.0f);

    // Knob 1 (OscA Coarse = 64/127 -> ring LED 7) & Knob 2 (assigned, KnobUpper1/2 lit)
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::KnobUpper1)] == 1.0f);
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::KnobUpper2)] == 1.0f);
    CHECK(s.leds[static_cast<std::size_t>(g2ui::PanelLed::KnobUpper3)] == 0.0f);
    CHECK(s.rings[0].size() == 15);
    CHECK(litRingIndex(s.rings[0]) == 7);
    CHECK(litRingIndex(s.rings[2]) == -1);
    CHECK(s.displays[1].text[0].size() == 16);
    CHECK(s.displays[1].text[1].size() == 16);
}

TEST_CASE("HardwarePanel buttons and encoders emit protocol actions and accumulate optimistic edits", "[hardware-panel]")
{
    g2ui::HardwarePanel panel;
    auto st = makeHardwareState();
    std::uint64_t rev = 10;

    // Rapid encoder turns before stateRevision advances must accumulate seamlessly (64 -> 67 -> 70)
    const auto a1 = panel.handleEncoder(st, rev, 0, +3);
    REQUIRE(a1.kind == g2ui::HardwarePanelAction::Kind::SetParam);
    CHECK(a1.slot == 0);
    CHECK(a1.location == g2::Location::Va);
    CHECK(a1.param == 0);
    CHECK(a1.value == 67);

    const auto a2 = panel.handleEncoder(st, rev, 0, +3);
    REQUIRE(a2.kind == g2ui::HardwarePanelAction::Kind::SetParam);
    CHECK(a2.value == 70);

    // Clamping at upper bound 127
    const auto a3 = panel.handleEncoder(st, rev, 0, +100);
    REQUIRE(a3.kind == g2ui::HardwarePanelAction::Kind::SetParam);
    CHECK(a3.value == 127);
    const auto a4 = panel.handleEncoder(st, rev, 0, +1);
    CHECK(a4.kind == g2ui::HardwarePanelAction::Kind::None);

    // Once bridge echoes the updated SynthState and bumps stateRevision, pending clears and syncs cleanly
    g2::edit::setParam(st.slots[0].patch, g2::Location::Va, a1.module, 0, 0, 100);
    rev = 11;
    panel.syncFromState(st, rev);
    const auto t = panel.resolveKnob(st, rev, 0);
    REQUIRE(t.has_value());
    CHECK(t->value == 100);

    // Rotary dial steps variation 1 -> 2 -> 3
    const auto d1 = panel.handleEncoder(st, rev, g2ui::kPanelDial, +2);
    REQUIRE(d1.kind == g2ui::HardwarePanelAction::Kind::SelectVariation);
    CHECK(d1.slot == 0);
    CHECK(d1.variation == 2);

    // Slot button switches slot focus and updates MIDI channel routing
    const auto sl = panel.handleButton(st, rev, g2ui::PanelButton::SlotC, true);
    REQUIRE(sl.kind == g2ui::HardwarePanelAction::Kind::SelectSlot);
    CHECK(sl.slot == 2);
    CHECK(panel.activeSlot(st, rev) == 2);
    CHECK(panel.activeMidiChannel(st, rev) == 2); // Slot C -> MIDI channel 3 (0-based 2)
}

TEST_CASE("HardwarePanel supports Morph, Patch Settings, Global Panel, Display Mode, and Octave Shift", "[hardware-panel]")
{
    g2ui::HardwarePanel panel;
    auto st = makeHardwareState();
    const std::uint64_t rev = 20;

    // Display Mode toggles top LCD row between param name and module name ("LeadOsc")
    const auto sParam = panel.snapshot(st, rev, true, true, false);
    panel.handleButton(st, rev, g2ui::PanelButton::DisplayMode, true);
    const auto sMod = panel.snapshot(st, rev, true, true, false);
    CHECK(panel.displayModuleNames());
    CHECK(sMod.displays[1].text[0].substr(0, 7) == "LeadOsc");
    CHECK(sMod.generation != sParam.generation);

    // Morph Mode maps Knobs 1..8 directly to Morph Groups 1..8
    panel.handleButton(st, rev, g2ui::PanelButton::Morph, true);
    CHECK(panel.morphMode());
    const auto m0 = panel.resolveKnob(st, rev, 0);
    REQUIRE(m0.has_value());
    CHECK(m0->location == g2::Location::Settings);
    CHECK(m0->module == static_cast<g2::u8>(g2::edit::Setting::Morph));
    CHECK(m0->param == 0);
    CHECK(m0->value == 100);
    const auto sMorph = panel.snapshot(st, rev, true, true, false);
    CHECK(sMorph.leds[static_cast<std::size_t>(g2ui::PanelLed::Morph)] == 1.0f);
    CHECK(sMorph.displays[0].text[1].find("MORPH 1-8") != std::string::npos);

    // Patch Settings Mode maps Knobs 1..8 to Gain/Glide/Bend/Vibrato/Arp/Octave
    panel.handleButton(st, rev, g2ui::PanelButton::PatchSettings, true);
    CHECK(panel.patchSettingsMode());
    CHECK_FALSE(panel.morphMode());
    const auto ps0 = panel.resolveKnob(st, rev, 0);
    REQUIRE(ps0.has_value());
    CHECK(ps0->module == static_cast<g2::u8>(g2::edit::Setting::Gain));
    CHECK(ps0->label == "Level");

    // Shift + PatchSettings toggles Global Panel (reads st.globalKnobs across slots)
    panel.handleButton(st, rev, g2ui::PanelButton::Shift, true);
    panel.handleButton(st, rev, g2ui::PanelButton::PatchSettings, true);
    panel.handleButton(st, rev, g2ui::PanelButton::Shift, false);
    CHECK(panel.globalPanel());
    CHECK_FALSE(panel.patchSettingsMode());
    const auto g0 = panel.resolveKnob(st, rev, 0);
    REQUIRE(g0.has_value());
    CHECK(g0->slot == 1); // Slot B Gain Level = 90
    CHECK(g0->value == 90);

    // Page B + Column 2 exits Global? No, stays in Global and emits SetPageFocus(-1, 4)
    const auto pg = panel.handleButton(st, rev, g2ui::PanelButton::PageB, true);
    CHECK(pg.kind == g2ui::HardwarePanelAction::Kind::SetPageFocus);
    CHECK(pg.slot == -1);
    CHECK(pg.page == 3); // B1 = 1*3 + 0

    // Octave shift clamps to [-2, +2] and drives Octave1..5 LEDs
    panel.handleButton(st, rev, g2ui::PanelButton::OctaveUp, true);
    panel.handleButton(st, rev, g2ui::PanelButton::OctaveUp, true);
    panel.handleButton(st, rev, g2ui::PanelButton::OctaveUp, true);
    CHECK(panel.octaveShift() == 2);
    const auto sOct = panel.snapshot(st, rev, true, true, false);
    CHECK(sOct.leds[static_cast<std::size_t>(g2ui::PanelLed::Octave5)] == 1.0f);
    CHECK(sOct.leds[static_cast<std::size_t>(g2ui::PanelLed::Octave3)] == 0.0f);
}

TEST_CASE("UsbNoteTracker forwards external MIDI notes and sustain pedal cleanly to USB PlayNote", "[hardware-panel]")
{
    g2ui::UsbNoteTracker tracker;
    std::vector<std::pair<std::uint8_t, bool>> events;
    auto emit = [&](std::uint8_t note, bool on) { events.emplace_back(note, on); };

    // PolyAT / Channel AT / Pitch Bend / non-sustain CCs are filtered out so expressive controllers never flood USB
    const std::uint8_t polyAt[3] = {0xA0, 60, 80};
    const std::uint8_t chanAt[2] = {0xD0, 64};
    const std::uint8_t pitchBend[3] = {0xE0, 0, 80};
    const std::uint8_t modWheel[3] = {0xB0, 1, 100};
    CHECK_FALSE(g2ui::UsbNoteTracker::isRelevant(polyAt, 3));
    CHECK_FALSE(g2ui::UsbNoteTracker::isRelevant(chanAt, 2));
    CHECK_FALSE(g2ui::UsbNoteTracker::isRelevant(pitchBend, 3));
    CHECK_FALSE(g2ui::UsbNoteTracker::isRelevant(modWheel, 3));

    // Note On -> Note Off (vel=0 style)
    const std::uint8_t on60[3] = {0x90, 60, 100};
    const std::uint8_t off60Vel0[3] = {0x90, 60, 0};
    tracker.process(on60, 3, emit);
    tracker.process(off60Vel0, 3, emit);
    REQUIRE(events.size() == 2);
    CHECK(events[0] == std::pair<std::uint8_t, bool>{60, true});
    CHECK(events[1] == std::pair<std::uint8_t, bool>{60, false});
    CHECK_FALSE(tracker.anySounding());
    events.clear();

    // Sustain pedal holds released notes, re-triggering sends off+on, pedal up releases sustained notes only
    const std::uint8_t susDown[3] = {0xB0, 64, 127};
    const std::uint8_t susUp[3] = {0xB0, 64, 0};
    const std::uint8_t on64[3] = {0x90, 64, 90};
    const std::uint8_t off60[3] = {0x80, 60, 64};
    tracker.process(susDown, 3, emit);
    tracker.process(on60, 3, emit);
    tracker.process(on64, 3, emit);
    tracker.process(off60, 3, emit); // sustained, no Note Off yet
    REQUIRE(events.size() == 2);
    CHECK(tracker.anySounding());

    // Re-strike sustained note 60 -> sends off then on
    tracker.process(on60, 3, emit);
    REQUIRE(events.size() == 4);
    CHECK(events[2] == std::pair<std::uint8_t, bool>{60, false});
    CHECK(events[3] == std::pair<std::uint8_t, bool>{60, true});

    // Release 60 while still sustained, then lift sustain -> only 60 stops (64 still held!)
    tracker.process(off60, 3, emit);
    tracker.process(susUp, 3, emit);
    REQUIRE(events.size() == 5);
    CHECK(events[4] == std::pair<std::uint8_t, bool>{60, false});
    CHECK(tracker.anySounding());

    // All Notes Off (CC 123) stops remaining held note 64
    const std::uint8_t allNotesOff[3] = {0xB0, 123, 0};
    tracker.process(allNotesOff, 3, emit);
    REQUIRE(events.size() == 6);
    CHECK(events[5] == std::pair<std::uint8_t, bool>{64, false});
    CHECK_FALSE(tracker.anySounding());
}
