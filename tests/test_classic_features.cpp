// Tests for classic Nord Modular G2 Editor features: Parameter Pages & Overview helpers,
// Performance Global Knobs, auto-assign MIDI CCs from knobs, and the Patch Adjuster.
#include <catch2/catch_test_macros.hpp>

#include "g2/adjuster.hpp"
#include "g2/edit.hpp"
#include "g2/module_db.hpp"

using namespace g2;
namespace edit = g2::edit;
namespace adj = g2::adjuster;

namespace {

u8 typeOf(const char* shortName)
{
    for (const auto& def : db::modules())
        if (def.shortName && std::string(def.shortName) == shortName)
            return def.typeId;
    FAIL("module not found: " << shortName);
    return 0;
}

} // namespace

TEST_CASE("classic: moveKnob swaps and moves knob assignments cleanly")
{
    auto p = Patch::makeDefault();
    const u8 osc = edit::addModule(p, Location::Va, typeOf("OscB"), 0, 0);
    const u8 flt = edit::addModule(p, Location::Va, typeOf("FltLP"), 1, 0);

    edit::assignKnob(p, 0, Location::Va, osc, 0);
    edit::assignKnob(p, 5, Location::Va, flt, 0);

    // Move into empty slot
    edit::moveKnob(p, 0, 12);
    CHECK_FALSE(p.knobs[0].has_value());
    REQUIRE(p.knobs[12].has_value());
    CHECK(p.knobs[12]->module == osc);

    // Swap two occupied slots
    edit::moveKnob(p, 12, 5);
    REQUIRE(p.knobs[5].has_value());
    REQUIRE(p.knobs[12].has_value());
    CHECK(p.knobs[5]->module == osc);
    CHECK(p.knobs[12]->module == flt);
}

TEST_CASE("classic: autoAssignMidiCcsFromKnobs maps valid CCs to knob targets in page order")
{
    auto p = Patch::makeDefault();
    const u8 osc = edit::addModule(p, Location::Va, typeOf("OscB"), 0, 0);
    const u8 flt = edit::addModule(p, Location::Va, typeOf("FltLP"), 1, 0);

    edit::assignKnob(p, 2, Location::Va, osc, 0);
    edit::assignKnob(p, 9, Location::Va, flt, 0);
    // Pre-assign CC 20 to flt param 0 so autoAssign preserves it and assigns a different valid CC to osc param 0.
    edit::assignMidiCc(p, 20, Location::Va, flt, 0);

    edit::autoAssignMidiCcsFromKnobs(p);

    const auto oscCc = edit::midiCcOf(p, Location::Va, osc, 0);
    const auto fltCc = edit::midiCcOf(p, Location::Va, flt, 0);
    REQUIRE(oscCc.has_value());
    REQUIRE(fltCc.has_value());
    CHECK(*fltCc == 20);
    CHECK(*oscCc != 20);
    CHECK(edit::isValidMidiCc(*oscCc));
    CHECK_FALSE(edit::isPreAssignedMidiCc(*oscCc));
}

TEST_CASE("classic: Performance Global Knobs assign, query, move, and format names")
{
    auto perf = Performance::makeNew();
    const u8 oscA = edit::addModule(perf.slots[0], Location::Va, typeOf("OscB"), 0, 0);
    const u8 fltC = edit::addModule(perf.slots[2], Location::Va, typeOf("FltClassic"), 0, 0);

    edit::assignGlobalKnob(perf, 3, 0, Location::Va, oscA, 0);
    edit::assignGlobalKnob(perf, 10, 2, Location::Va, fltC, 0);

    CHECK(edit::globalKnobOf(perf, 0, Location::Va, oscA, 0) == 3);
    CHECK(edit::globalKnobOf(perf, 2, Location::Va, fltC, 0) == 10);
    REQUIRE(perf.globalKnobs[3].has_value());
    CHECK(edit::globalTargetName(perf, *perf.globalKnobs[3]).rfind("A: ", 0) == 0);
    REQUIRE(perf.globalKnobs[10].has_value());
    CHECK(edit::globalTargetName(perf, *perf.globalKnobs[10]).rfind("C: ", 0) == 0);

    edit::moveGlobalKnob(perf, 3, 10);
    CHECK(edit::globalKnobOf(perf, 0, Location::Va, oscA, 0) == 10);
    CHECK(edit::globalKnobOf(perf, 2, Location::Va, fltC, 0) == 3);

    edit::clearGlobalKnob(perf, 10);
    CHECK_FALSE(edit::globalKnobOf(perf, 0, Location::Va, oscA, 0).has_value());
}

TEST_CASE("classic: Patch Adjuster classifies parameters and applies reversible macro offsets")
{
    auto p = Patch::makeDefault();
    const u8 env = edit::addModule(p, Location::Va, typeOf("EnvADSR"), 0, 0);
    const u8 flt = edit::addModule(p, Location::Va, typeOf("FltClassic"), 1, 0);
    const u8 lfo = edit::addModule(p, Location::Va, typeOf("LfoA"), 2, 0);
    const u8 rev = edit::addModule(p, Location::Fx, typeOf("Reverb"), 0, 0);
    (void)lfo;
    (void)rev;

    // Set known mid-range values on EnvADSR (Attack/Decay/Sustain/Release) and FltClassic (Freq/Res)
    const auto* envMod = p.va.find(env);
    const auto* fltMod = p.va.find(flt);
    REQUIRE(envMod != nullptr);
    REQUIRE(fltMod != nullptr);
    const u8 atkOrig = envMod->params[0][1];
    const u8 fltOrig = fltMod->params[0][0];

    const auto base = adj::capture(p, 0);
    CHECK(base.counts[static_cast<std::size_t>(adj::Knob::Attack)] >= 1);
    CHECK(base.counts[static_cast<std::size_t>(adj::Knob::Decay)] >= 1);
    CHECK(base.counts[static_cast<std::size_t>(adj::Knob::Sustain)] >= 1);
    CHECK(base.counts[static_cast<std::size_t>(adj::Knob::Release)] >= 1);
    CHECK(base.counts[static_cast<std::size_t>(adj::Knob::ModRate)] >= 1);
    CHECK(base.counts[static_cast<std::size_t>(adj::Knob::Timbre)] >= 1);
    CHECK(base.counts[static_cast<std::size_t>(adj::Knob::Resonance)] >= 1);
    CHECK(base.counts[static_cast<std::size_t>(adj::Knob::Effects)] >= 1);

    // Push Timbre and Attack up
    adj::Offsets off;
    off.values[static_cast<std::size_t>(adj::Knob::Attack)] = 25;
    off.values[static_cast<std::size_t>(adj::Knob::Timbre)] = 25;
    CHECK(adj::apply(p, base, off) > 0);
    CHECK(p.va.find(env)->params[0][1] > atkOrig);
    CHECK(p.va.find(flt)->params[0][0] >= fltOrig);

    // Return offsets to zero -> exact restoration of baseline values
    adj::Offsets zero;
    adj::apply(p, base, zero);
    CHECK(p.va.find(env)->params[0][1] == atkOrig);
    CHECK(p.va.find(flt)->params[0][0] == fltOrig);
}
