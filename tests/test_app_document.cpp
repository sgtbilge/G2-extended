// Application-layer unit tests for g2app (PatchDocument + SynthSync + CableLayout)
// tested directly against LocalLink::virtualG2() without GUI dependencies (X-40, X-14, X-22).
#include "PatchDocument.h"
#include "ProjectState.h"
#include "SynthSync.h"

#include "g2/edit.hpp"
#include "g2/proto/emulator.hpp"

#include <catch2/catch_test_macros.hpp>

#include <memory>

using namespace g2ui;

namespace {

// Headless JUCE MessageManager lifetime for ChangeBroadcaster / Timer inside g2app tests.
struct JuceScopedInit {
    JuceScopedInit() { juce::initialiseJuce_GUI(); }
    ~JuceScopedInit() { juce::shutdownJuce_GUI(); }
};

void ensureJuce()
{
    static JuceScopedInit init;
}

void settleSync(SynthSync& sync, int ticks = 30)
{
    for (int i = 0; i < ticks; ++i)
        sync.tickNow();
}

} // namespace

TEST_CASE("g2app: SynthSync binds to virtual G2, syncs edits, and reports refused stores (X-40)", "[g2app]")
{
    ensureJuce();
    PatchDocument doc;
    SynthSync sync(doc);
    sync.connectVirtual();
    settleSync(sync);
    REQUIRE(sync.ready());

    // Add a module and send to slot 0.
    REQUIRE(doc.perform("Add OscB", [](g2::Patch& p) { g2::edit::addModule(p, g2::Location::Va, 7, 0, 0); }));
    sync.sendPatch(0);
    settleSync(sync);
    REQUIRE(sync.bound());
    REQUIRE(sync.boundSlot() == 0);

    // Further document edit reaches the synth mirror incrementally.
    REQUIRE(doc.perform("Add FltLP", [](g2::Patch& p) { g2::edit::addModule(p, g2::Location::Va, 92, 1, 0); }));
    settleSync(sync);
    const auto remote = sync.synthSlotPatch(0);
    REQUIRE(remote.has_value());
    CHECK(remote->first.va.modules.size() == 2u);

    // Store while Memory Protect is ON reports failure via onNextFlashResult / onFlashProblem.
    auto settings = sync.link()->state().settings;
    settings.memoryProtect = true;
    sync.setSynthSettings(settings);
    settleSync(sync);

    bool gotFlashResult = false;
    bool accepted = true;
    sync.onNextFlashResult = [&](const g2::proto::FlashResult& r) {
        gotFlashResult = true;
        accepted = (r.result == 0 || r.result == 2 || r.result == 5);
    };
    sync.storeToBank(0, 0, 0);
    settleSync(sync);
    CHECK(gotFlashResult);
    CHECK_FALSE(accepted);

    sync.disconnect();
}

TEST_CASE("g2app: PatchDocument undo preserves interleaved external live changes (X-14)", "[g2app]")
{
    ensureJuce();
    PatchDocument doc;

    // Seed patch with two modules: OscB (index 1) and FltLP (index 2).
    g2::Patch base = g2::Patch::makeDefault();
    const auto oscIdx = g2::edit::addModule(base, g2::Location::Va, 7, 0, 0);
    const auto fltIdx = g2::edit::addModule(base, g2::Location::Va, 92, 1, 0);
    doc.loadPatch(base, "Interleave");

    const auto origFltParam0 = doc.patch().va.find(fltIdx)->params[0][0];
    const auto newFltParam0 = static_cast<g2::u8>(origFltParam0 == 100 ? 40 : 100);

    // 1. User performs desktop edit A: add a 3rd module (2-Out).
    REQUIRE(doc.perform("Add 2-Out", [](g2::Patch& p) { g2::edit::addModule(p, g2::Location::Va, 4, 2, 0); }));
    REQUIRE(doc.patch().va.modules.size() == 3u);

    // 2. External change B arrives outside undo history (synth panel knob / tablet / DAW automation):
    //    moves FltLP param 0 to newFltParam0.
    REQUIRE(doc.performLive([&](g2::Patch& p) { g2::edit::setParam(p, g2::Location::Va, fltIdx, 0, 0, newFltParam0); }));
    REQUIRE(doc.patch().va.find(fltIdx)->params[0][0] == newFltParam0);

    // 3. User undoes edit A: the 2-Out module MUST go away, AND external change B MUST SURVIVE!
    REQUIRE(doc.undo());
    CHECK(doc.patch().va.modules.size() == 2u);
    CHECK(doc.patch().va.find(oscIdx) != nullptr);
    REQUIRE(doc.patch().va.find(fltIdx) != nullptr);
    CHECK(doc.patch().va.find(fltIdx)->params[0][0] == newFltParam0);

    // 4. User redoes edit A: the 2-Out module comes back, AND external change B STILL SURVIVES!
    REQUIRE(doc.redo());
    CHECK(doc.patch().va.modules.size() == 3u);
    REQUIRE(doc.patch().va.find(fltIdx) != nullptr);
    CHECK(doc.patch().va.find(fltIdx)->params[0][0] == newFltParam0);
}

TEST_CASE("g2app: PatchDocument undo history uses a bounded byte budget rather than 30000 unit steps (X-22)", "[g2app]")
{
    ensureJuce();
    PatchDocument doc;
    // Build a medium-sized patch (~20 modules) and perform many edits; total stored steps must be bounded
    // well below the old 30,000-step ceiling once the byte budget (<= 16 MB) is enforced.
    g2::Patch p = g2::Patch::makeDefault();
    for (int i = 0; i < 16; ++i)
        g2::edit::addModule(p, g2::Location::Va, 7, static_cast<g2::u8>(i % 4), static_cast<g2::u8>((i / 4) * 4));
    doc.loadPatch(p, "BudgetTest");

    // Verify approximate step byte size is realistic (> 1000 bytes, not literal 1 unit).
    REQUIRE(doc.perform("Edit 0", [](g2::Patch& patch) { g2::edit::setParam(patch, g2::Location::Va, 1, 0, 0, 42); }));
    CHECK(doc.undoHistoryBytes() >= 1000u);
    CHECK(doc.maxUndoHistoryBytes() <= 16u * 1024u * 1024u);

    // Tighten budget and verify older steps are evicted cleanly instead of growing unbounded.
    doc.setMaxUndoHistoryBytes(64u * 1024u);
    for (int i = 0; i < 60; ++i) {
        const auto v = static_cast<g2::u8>(i % 120);
        REQUIRE(doc.perform("Step", [v](g2::Patch& patch) { g2::edit::setParam(patch, g2::Location::Va, 1, 0, 0, v); }));
    }
    CHECK(doc.undoHistoryBytes() <= 128u * 1024u);
}

TEST_CASE("g2app: SynthSync bound undo preserves remote synth panel knob turn (X-14, X-40)", "[g2app]")
{
    ensureJuce();
    PatchDocument doc;
    g2::Patch base = g2::Patch::makeDefault();
    const auto fltIdx = g2::edit::addModule(base, g2::Location::Va, 92, 0, 0);
    doc.loadPatch(base, "LiveUndo");

    SynthSync sync(doc);
    sync.connectVirtual();
    settleSync(sync);
    REQUIRE(sync.ready());
    sync.sendPatch(0);
    settleSync(sync);
    REQUIRE(sync.bound());

    // 1. Desktop adds a second module (OscB).
    REQUIRE(doc.perform("Add OscB", [](g2::Patch& p) { g2::edit::addModule(p, g2::Location::Va, 7, 1, 0); }));
    settleSync(sync);
    REQUIRE(sync.synthSlotPatch(0)->first.va.modules.size() == 2u);

    // 2. Remote synth hardware / tablet turns FltLP param 0 to 111.
    auto* local = dynamic_cast<const g2::proto::LocalLink*>(sync.link());
    REQUIRE(local != nullptr);
    const_cast<g2::proto::LocalLink*>(local)->emulator()->turnKnob(0, static_cast<g2::u8>(g2::Location::Va), fltIdx, 0, 111);
    settleSync(sync);
    REQUIRE(doc.patch().va.find(fltIdx)->params[0][0] == 111);

    // 3. Desktop undoes Add OscB: OscB is removed on BOTH doc and synth, AND FltLP param 0 == 111 survives on BOTH!
    REQUIRE(doc.undo());
    settleSync(sync);
    CHECK(doc.patch().va.modules.size() == 1u);
    CHECK(doc.patch().va.find(fltIdx)->params[0][0] == 111);
    const auto afterUndo = sync.synthSlotPatch(0);
    REQUIRE(afterUndo.has_value());
    CHECK(afterUndo->first.va.modules.size() == 1u);
    CHECK(afterUndo->first.va.find(fltIdx)->params[0][0] == 111);

    sync.disconnect();
}

TEST_CASE("g2app: ProjectState caches flash base64 across repeated encodes and isolates corrupt fields (X-41, X-13)", "[g2app]")
{
    ensureJuce();
    g2io::ProjectState st;
    st.name = "BassLine";
    st.file = "/tmp/BassLine.pch2";
    st.edited = true;
    st.patchBytes = {0x56, 0x65, 0x72, 0x73, 0x69, 0x6F, 0x6E};
    st.layout = "{\"v\":1}";
    st.midiOut = "midi-id-1";
    st.midiOutName = "Nord G2";
    st.midiChannel = 3;
    st.emulated = true;
    st.hostClock = true;
    st.masterLevel = 0.85;
    st.mixOut34 = true;
    st.micInput = true;
    st.micLevel = 0.4;
    st.modWheel = 0.25;
    st.globalWheel1 = 0.75;
    st.globalWheel2 = 0.1;

    // Seed a 256 KB synthetic compressed flash blob.
    std::vector<std::uint8_t> flashBuf(256u * 1024u);
    for (std::size_t i = 0; i < flashBuf.size(); ++i)
        flashBuf[i] = static_cast<std::uint8_t>((i * 37u + 11u) & 0xFFu);
    st.setFlashGz(juce::MemoryBlock(flashBuf.data(), flashBuf.size()));
    REQUIRE(st.flashBase64Rebuilds() == 1u);

    // Calling setFlashGz with identical data or calling encode() repeatedly must NOT rebuild flash base64.
    st.setFlashGz(juce::MemoryBlock(flashBuf.data(), flashBuf.size()));
    CHECK(st.flashBase64Rebuilds() == 1u);

    std::vector<std::uint8_t> encoded;
    for (int i = 0; i < 20; ++i) {
        st.modWheel = static_cast<double>(i) / 20.0;
        encoded = st.encode();
    }
    CHECK(st.flashBase64Rebuilds() == 1u);
    REQUIRE_FALSE(encoded.empty());

    // Round-trip decode caches the flash base64 directly without any base64 rebuild.
    g2io::ProjectState restored;
    const auto res = restored.decode(encoded);
    CHECK_FALSE(res.legacyRawPatch);
    CHECK(res.hasPatchBytes);
    CHECK(res.problems.isEmpty());
    CHECK(restored.flashBase64Rebuilds() == 0u);
    CHECK(restored.name == "BassLine");
    CHECK(restored.edited);
    CHECK(restored.midiChannel == 3);
    CHECK(restored.hostClock);
    CHECK(restored.mixOut34);
    CHECK(restored.micInput);
    CHECK(restored.patchBytes == st.patchBytes);
    CHECK(restored.flashGz().getSize() == flashBuf.size());
    CHECK(restored.flashGzBase64() == st.flashGzBase64());

    // Corrupt patch data must still restore settings & flash while reporting a problem (X-13).
    juce::ValueTree badTree = juce::ValueTree::readFromData(encoded.data(), encoded.size());
    REQUIRE(badTree.hasType("G2fresh"));
    badTree.setProperty("data", "", nullptr);
    juce::MemoryOutputStream badOut;
    badTree.writeToStream(badOut);
    const auto* bp = static_cast<const std::uint8_t*>(badOut.getData());
    g2io::ProjectState partial;
    const auto partialRes = partial.decode({bp, bp + badOut.getDataSize()});
    CHECK_FALSE(partialRes.hasPatchBytes);
    CHECK_FALSE(partialRes.problems.isEmpty());
    CHECK(partial.midiChannel == 3);
    CHECK(partial.flashGz().getSize() == flashBuf.size());

    // Legacy raw patch bytes (not a G2fresh ValueTree) are detected cleanly.
    const std::vector<std::uint8_t> rawLegacy = {'V', 'e', 'r', 's', 'i', 'o', 'n', '=', '2', '3'};
    g2io::ProjectState legacy;
    const auto legacyRes = legacy.decode(rawLegacy);
    CHECK(legacyRes.legacyRawPatch);
    CHECK(legacyRes.hasPatchBytes);
    CHECK(legacy.patchBytes == rawLegacy);
}

TEST_CASE("g2app: SynthLink::panelControl() is null on LocalLink::virtualG2() (X-43)", "[g2app]")
{
    auto local = g2::proto::LocalLink::virtualG2();
    g2::proto::SynthLink& link = *local;
    CHECK(link.panelControl() == nullptr);
}
