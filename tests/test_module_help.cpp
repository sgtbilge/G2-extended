// In-app Module Reference & Quick Reference tests (ModuleHelp.h).
#include <catch2/catch_test_macros.hpp>

#include "ModuleHelp.h"

#include <array>
#include <string>

using namespace g2ui;

TEST_CASE("Every selectable module has a help description and formats cleanly")
{
    const auto mods = helpableModules();
    REQUIRE(mods.size() >= 175);
    for (const auto* def : mods) {
        INFO("Module: " << (def->shortName ? def->shortName : "?"));
        REQUIRE(def->description != nullptr);
        CHECK(std::string(def->description).size() >= 40);
        const auto doc = formatModuleHelp(*def);
        CHECK_FALSE(doc.shortName.empty());
        CHECK_FALSE(doc.category.empty());
        CHECK_FALSE(doc.firmwareBadge.empty());
        CHECK_FALSE(doc.areasText.empty());
        CHECK(doc.inputs.size() == def->inputs.size());
        CHECK(doc.outputs.size() == def->outputs.size());
        CHECK(doc.params.size() == def->params.size());
        CHECK(doc.modes.size() == def->modes.size());
        const auto text = doc.toPlainText();
        CHECK(text.find("INPUTS") != std::string::npos);
        CHECK(text.find("OUTPUTS") != std::string::npos);
        CHECK(text.find("CONTROLS") != std::string::npos);
    }
}

TEST_CASE("All 14 G2X+ v2.00 custom modules carry detailed descriptions and v2.00 badges")
{
    constexpr std::array<std::uint8_t, 14> kCustomIds{2, 10, 11, 14, 16, 37, 39, 65, 67, 70, 73, 77, 80, 93};
    for (const auto id : kCustomIds) {
        const auto* def = g2::db::find(id);
        REQUIRE(def != nullptr);
        const auto doc = formatModuleHelp(*def);
        INFO("Custom module: " << doc.shortName);
        CHECK(doc.requiresCustomFirmware);
        CHECK(doc.firmwareBadge.find("v2.00") != std::string::npos);
        CHECK(doc.description.size() >= 120);
        CHECK(doc.toPlainText().find("G2X+ v2.00") != std::string::npos);
    }
}

TEST_CASE("Device module documents PolyAT enhancement and stock OscB formats parameter ranges")
{
    const auto* dev = g2::db::find(30);
    REQUIRE(dev != nullptr);
    const auto devDoc = formatModuleHelp(*dev);
    CHECK_FALSE(devDoc.requiresCustomFirmware);
    CHECK(devDoc.firmwareBadge.find("PolyAT") != std::string::npos);
    CHECK(devDoc.description.find("Polyphonic Aftertouch") != std::string::npos);

    const auto* osc = g2::db::find(7); // OscB
    REQUIRE(osc != nullptr);
    const auto oscDoc = formatModuleHelp(*osc);
    CHECK_FALSE(oscDoc.requiresCustomFirmware);
    CHECK(oscDoc.firmwareBadge == "Stock OS (v1.40+)");
    REQUIRE_FALSE(oscDoc.params.empty());
    CHECK(oscDoc.params[0].rangeText.find("..") != std::string::npos);
}

TEST_CASE("Quick reference sections adapt platform modifier keys")
{
    const auto mac = quickReferenceSections(true);
    const auto win = quickReferenceSections(false);
    REQUIRE(mac.size() == 3);
    REQUIRE(win.size() == 3);
    CHECK(mac[0].body.find("Cmd+F") != std::string::npos);
    CHECK(win[0].body.find("Ctrl+F") != std::string::npos);
    CHECK(mac[1].body.find("WaveFold") != std::string::npos);
    CHECK(mac[1].body.find("Diode303") != std::string::npos);
    CHECK(mac[2].body.find("Emulated G2") != std::string::npos);
}
