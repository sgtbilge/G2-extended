#include <catch2/catch_test_macros.hpp>

#include "BankTransfer.h"
#include "g2/edit.hpp"
#include "g2/proto/emulator.hpp"

#include <map>
#include <string>
#include <vector>

using namespace g2;
using namespace g2::proto;
using namespace g2ui;

namespace {

struct LinkHarness : SynthLink::Listener {
    std::unique_ptr<LocalLink> link = LocalLink::virtualG2();
    BankExportMachine exporter;
    BankImportMachine importer;
    std::vector<FlashResult> results;

    LinkHarness() { link->setListener(this); }

    void settle(int ticks = 8)
    {
        for (int i = 0; i < ticks; ++i)
            link->tick();
    }

    void slotChanged(int slot) override { exporter.onSlotChanged(slot); }
    void performanceChanged() override { exporter.onPerformanceChanged(); }
    void flashResult(const FlashResult& r) override
    {
        results.push_back(r);
        importer.onFlashResult(r);
    }
};

} // namespace

TEST_CASE("BankExport: ignores unrelated revision bumps and writes no file on timeout (X-12)")
{
    LinkHarness h;
    // Populate two distinct patches in flash Bank 0.
    Patch p1 = Patch::makeDefault();
    const u8 osc1 = edit::addModule(p1, Location::Va, 7, 0, 0);
    Patch p2 = Patch::makeDefault();
    const u8 osc2 = edit::addModule(p2, Location::Va, 9, 0, 0);
    h.link->emulator()->flash()[0][{0, 0}] = {"Lead One", 0, savePatch(p1)};
    h.link->emulator()->flash()[0][{0, 1}] = {"Bass Two", 1, savePatch(p2)};
    h.settle(20);
    REQUIRE(h.link->synced());

    // 1. Export while the synth does NOT respond: unrelated revision bumps (knob turns) must NOT trigger a save,
    //    and timeout counts as an error with 0 files written.
    h.link->emulator()->setResponding(false);
    h.exporter.start(0, 1, 0, {{0, "Lead One"}}, 1000);
    std::vector<std::string> written;
    auto sendLoad = [&](int slot, u8 bank, u8 prog) { h.link->loadFromFlash(slot, bank, prog); };
    auto writePatch = [&](const BankExportMachine::Item& it, const Patch&) {
        written.push_back(it.name);
        return true;
    };
    auto writePerf = [&](const BankExportMachine::Item&, const Performance&) { return false; };

    REQUIRE(h.exporter.tick(0, h.link->state(), sendLoad, writePatch, writePerf));
    // Simulate unrelated stateRevision bump (panel knob turn in another slot).
    h.link->emulator()->turnKnob(0, 1, 1, 0, 42);
    h.settle(4);
    CHECK(h.exporter.tick(500, h.link->state(), sendLoad, writePatch, writePerf));
    CHECK(written.empty()); // NOT fooled by stateRevision() bump!

    // Advance past timeout: counted as failure, zero files written.
    CHECK_FALSE(h.exporter.tick(1200, h.link->state(), sendLoad, writePatch, writePerf));
    CHECK(written.empty());
    CHECK(h.exporter.succeeded() == 0);
    CHECK(h.exporter.failed() == 1);

    // 2. Real export on a fresh synced link saves exact matching patches into the captured slot.
    LinkHarness h2;
    h2.link->emulator()->flash()[0][{0, 0}] = {"Lead One", 0, savePatch(p1)};
    h2.link->emulator()->flash()[0][{0, 1}] = {"Bass Two", 1, savePatch(p2)};
    h2.settle(20);
    REQUIRE(h2.link->synced());

    std::map<std::string, Patch> exported;
    auto sendLoad2 = [&](int slot, u8 bank, u8 prog) { h2.link->loadFromFlash(slot, bank, prog); };
    auto writePatch2 = [&](const BankExportMachine::Item& it, const Patch& patch) {
        exported[it.name] = patch;
        return true;
    };
    h2.exporter.start(0, 2, 0, {{0, "Lead One"}, {1, "Bass Two"}}, 5000);
    for (std::uint64_t t = 0; h2.exporter.active() && t < 10000; t += 100) {
        h2.exporter.tick(t, h2.link->state(), sendLoad2, writePatch2, writePerf);
        h2.settle(6);
    }
    CHECK_FALSE(h2.exporter.active());
    CHECK(h2.exporter.succeeded() == 2);
    CHECK(h2.exporter.failed() == 0);
    REQUIRE(exported.count("Lead One") == 1);
    REQUIRE(exported.count("Bass Two") == 1);
    CHECK(exported["Lead One"].va.find(osc1) != nullptr);
    CHECK(exported["Bass Two"].va.find(osc2) != nullptr);
}

TEST_CASE("BankImport: counts occupied slots, advances on FlashResult, and counts refused stores as failed (X-10, X-11)")
{
    LinkHarness h;
    Patch existing = Patch::makeDefault();
    h.link->emulator()->flash()[0][{0, 0}] = {"Keep Me", 0, savePatch(existing)};
    h.settle(20);
    REQUIRE(h.link->synced());

    // Occupancy lookup detects occupied slot (X-10, X-11).
    CHECK(flashOccupantName(h.link->state(), 0, 0, 0) == std::optional<std::string>("Keep Me"));
    CHECK_FALSE(flashOccupantName(h.link->state(), 0, 0, 1).has_value());
    const std::vector<BankImportMachine::Item> items{{0, "New A"}, {1, "New B"}};
    CHECK(BankImportMachine::countOccupied(h.link->state(), 0, 0, items) == 1);

    // 1. With Memory Protect ON: stores are refused (FlashResult 4) and counted as FAILED, not succeeded!
    auto settings = h.link->state().settings;
    settings.memoryProtect = true;
    h.link->setSynthSettings(settings);
    h.settle(10);

    auto sendStore = [&](const BankImportMachine::Item& it, int slot, u8 bank) {
        h.link->sendPatch(slot, Patch::makeDefault(), it.name);
        h.link->storeToFlash(slot, bank, it.prog);
        return true;
    };
    h.importer.start(0, 0, 0, items, 5000);
    for (std::uint64_t t = 0; h.importer.active() && t < 10000; t += 100) {
        h.importer.tick(t, sendStore);
        h.settle(6);
    }
    CHECK_FALSE(h.importer.active());
    CHECK(h.importer.succeeded() == 0);
    CHECK(h.importer.failed() == 2);
    CHECK(h.importer.lastFailure() == "Memory protect on");
    CHECK(h.link->emulator()->flash()[0][{0, 0}].name == "Keep Me");

    // 2. With Memory Protect OFF: both items advance on FlashResult and succeed.
    settings.memoryProtect = false;
    h.link->setSynthSettings(settings);
    h.settle(10);

    h.importer.start(0, 0, 0, items, 5000);
    for (std::uint64_t t = 0; h.importer.active() && t < 10000; t += 100) {
        h.importer.tick(t, sendStore);
        h.settle(6);
    }
    CHECK_FALSE(h.importer.active());
    CHECK(h.importer.succeeded() == 2);
    CHECK(h.importer.failed() == 0);
    CHECK(h.link->emulator()->flash()[0][{0, 0}].name == "New A");
    CHECK(h.link->emulator()->flash()[0][{0, 1}].name == "New B");
}

TEST_CASE("BankImport: bulk storeToFlashBulk skips per-item 0x14 directory rescans and updates flash mirror immediately")
{
    LinkHarness h;
    auto* emu = h.link->emulator();
    REQUIRE(emu != nullptr);
    emu->state().settings.memoryProtect = false;

    // Seed 64 existing patches across Bank 1 (4 chunks of 16 names per full 0x14 rescan).
    const auto seedBytes = savePatch(Patch::makeDefault());
    for (u8 p = 0; p < 64; ++p)
        emu->flash()[0][{1, p}] = {"Seed " + std::to_string(p), 0, seedBytes};

    h.settle(30);
    REQUIRE(h.link->synced());
    REQUIRE(h.link->state().flash[0].size() == 64);

    auto countFlashDataRequests = [&]() {
        std::size_t count = 0;
        for (const auto& f : emu->received()) {
            if (f.versionRequest)
                continue;
            for (const auto& m : decode(f.molecules)) {
                if (const auto* fc = std::get_if<FlashCommand>(&m); fc && fc->id == id::FlashDataRequest)
                    ++count;
            }
        }
        return count;
    };

    const std::size_t baselineReqs = countFlashDataRequests();

    // Bulk-import 8 patches into Bank 0 using storeToFlashBulk (no 0x14 scan per patch!).
    std::vector<BankImportMachine::Item> items;
    for (u8 p = 0; p < 8; ++p)
        items.push_back({p, "Fast " + std::to_string(p)});

    auto sendBulkStore = [&](const BankImportMachine::Item& it, int slot, u8 bank) {
        h.link->sendPatch(slot, Patch::makeDefault(), it.name);
        h.link->storeToFlashBulk(slot, bank, it.prog);
        return true;
    };

    h.importer.start(0, 3, 0, items, 5000);
    for (std::uint64_t t = 0; h.importer.active() && t < 10000; t += 20) {
        h.importer.tick(t, sendBulkStore);
        h.settle(6);
    }
    REQUIRE_FALSE(h.importer.active());
    CHECK(h.importer.succeeded() == 8);
    CHECK(h.importer.failed() == 0);

    // Zero 0x14 FlashDataRequest rescans during the 8-patch bulk import, yet the client's
    // flash mirror ALREADY reflects all 72 patches (64 seeded + 8 newly stored) from the
    // flag=0 FlashData fragments inside each FlashStore reply (capture-006)!
    CHECK(countFlashDataRequests() == baselineReqs);
    CHECK(h.link->state().flash[0].size() == 72);
    CHECK(flashOccupantName(h.link->state(), 0, 0, 7) == std::optional<std::string>("Fast 7"));

    // One final refreshFlashNames() at the end performs a single directory verification pass.
    h.link->refreshFlashNames();
    h.settle(25);
    CHECK(countFlashDataRequests() > baselineReqs);
    CHECK(h.link->state().flash[0].size() == 72);
}

TEST_CASE("BankImport: chooseBankImportScratchSlot avoids the audible focused slot in Patch Mode")
{
    // In Patch Mode (!perfMode), only focusedSlot is active on the G2 DACs: importing via an
    // inactive background slot avoids compiling/sounding transient drone patches on Slot A.
    CHECK(chooseBankImportScratchSlot(0, 0, false) == 3);
    CHECK(chooseBankImportScratchSlot(1, 1, false) == 0);
    CHECK(chooseBankImportScratchSlot(2, 0, false) == 2); // already a non-focused slot
    CHECK(chooseBankImportScratchSlot(0, 0, true) == 0);  // Performance Mode keeps requested slot
}
