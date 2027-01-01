#include <catch2/catch_test_macros.hpp>

#include "g2/bridge/bridge_link.hpp"
#include "g2/bridge/bridge_usb_adapter.hpp"
#include "g2/bridge/server.hpp"
#include "g2/bridge/virtual_usb.hpp"
#include "g2/edit.hpp"
#include "g2/proto/emulator.hpp"
#include "g2/proto/link.hpp"

#include <chrono>
#include <functional>
#include <thread>
#include <vector>

using namespace g2;
using namespace g2::bridge;
using namespace g2::proto;

namespace {

bool waitUntil(const std::function<bool()>& pred, LocalLink* linkA = nullptr, LocalLink* linkB = nullptr,
               VirtualUsbServer* handoverServer = nullptr,
               const std::function<void(const VirtualUsbServer::HandoverEvents&)>& onHandover = {})
{
    for (int i = 0; i < 4000; ++i) {
        if (handoverServer) {
            const auto ev = handoverServer->pollHandover();
            if ((ev.clientWaitingForDevice || ev.clientDisconnected) && onHandover)
                onHandover(ev);
        }
        if (linkA)
            linkA->tick();
        if (linkB)
            linkB->tick();
        if (pred())
            return true;
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    return false;
}

} // namespace

TEST_CASE("Virtual USB framing round-trips packets and rejects oversize Bulk-OUT frames", "[virtual_usb]")
{
    std::vector<std::uint8_t> wire;
    const std::uint8_t irq[16] = {0x01, 0x00, 0x05, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
    const std::uint8_t bulk[5] = {0x80, 0x0A, 0x01, 0x12, 0x34};

    appendVirtualUsbPacket(wire, VirtualUsbEvent::Arrived);
    appendVirtualUsbPacket(wire, VirtualUsbEvent::Interrupt, irq);
    appendVirtualUsbPacket(wire, VirtualUsbEvent::BulkIn); // 0-byte ISP1181 ZLP
    appendVirtualUsbPacket(wire, VirtualUsbEvent::BulkIn, bulk);

    std::size_t cursor = 0;
    VirtualUsbEvent kind{};
    std::vector<std::uint8_t> payload;

    REQUIRE(extractVirtualUsbPacket(wire, cursor, kind, payload) == VirtualUsbParseResult::Packet);
    CHECK(kind == VirtualUsbEvent::Arrived);
    CHECK(payload.empty());

    REQUIRE(extractVirtualUsbPacket(wire, cursor, kind, payload) == VirtualUsbParseResult::Packet);
    CHECK(kind == VirtualUsbEvent::Interrupt);
    CHECK(payload == std::vector<std::uint8_t>(irq, irq + 16));

    REQUIRE(extractVirtualUsbPacket(wire, cursor, kind, payload) == VirtualUsbParseResult::Packet);
    CHECK(kind == VirtualUsbEvent::BulkIn);
    CHECK(payload.empty());

    REQUIRE(extractVirtualUsbPacket(wire, cursor, kind, payload) == VirtualUsbParseResult::Packet);
    CHECK(kind == VirtualUsbEvent::BulkIn);
    CHECK(payload == std::vector<std::uint8_t>(bulk, bulk + 5));

    CHECK(extractVirtualUsbPacket(wire, cursor, kind, payload) == VirtualUsbParseResult::NeedMore);

    // Oversize Bulk-OUT (> 32 KB hardware safety limit, re/notes/usb-protocol.md / X-19) is rejected as Invalid.
    std::vector<std::uint8_t> bad;
    std::vector<std::uint8_t> huge(kVirtualUsbMaxBulkOutBytes + 1, 0xAA);
    appendVirtualUsbPacket(bad, VirtualUsbEvent::BulkOut, huge);
    std::size_t badCursor = 0;
    CHECK(extractVirtualUsbPacket(bad, badCursor, kind, payload) == VirtualUsbParseResult::Invalid);
}

TEST_CASE("Virtual USB server syncs LocalLink over raw USB frames with ISP1181 zero-length Bulk-IN packets", "[virtual_usb]")
{
    // Models the Nord G2's ISP1181 USB chip (re/notes/usb-crosscheck.md H1): extended messages emit
    // empty zero-length Bulk-IN transfers before their payload, which the host transport must skip.
    Emulator emu;
    Patch p = Patch::makeDefault();
    edit::addModule(p, Location::Va, 7, 0, 0); // OscB
    emu.loadPatch(0, p, "SimUsbOsc");

    VirtualUsbServer server;
    server.setStandaloneDevice(makeEmulatorUsbPort(emu, /*injectIsp1181Zlps=*/true));
    std::string err;
    REQUIRE(server.start(0, &err));
    REQUIRE(server.listening());
    REQUIRE(server.port() != 0);

    LocalLink hostLink(std::make_unique<VirtualUsbTransport>(server.port(), /*reconnectMs=*/20));
    REQUIRE(waitUntil([&] { return hostLink.synced(); }, &hostLink));

    CHECK(hostLink.state().slots[0].name == "SimUsbOsc");
    CHECK(hostLink.state().slots[0].patch.va.modules.size() == 1);

    // Live edit from USB host -> device: upload an updated patch into slot B.
    Patch p2 = Patch::makeDefault();
    const auto modIdx = edit::addModule(p2, Location::Va, 20, 1, 2); // EnvADSR
    hostLink.sendPatch(1, p2, "FromSim");
    REQUIRE(waitUntil([&] { return emu.state().slots[1].name == "FromSim"; }, &hostLink));
    CHECK(emu.state().slots[1].patch.va.modules.size() == 1);

    // Front-panel encoder turn on device -> USB host via 16-byte Interrupt-IN notification (0x40).
    emu.turnKnob(1, 1, modIdx, 1, 99);
    REQUIRE(waitUntil([&] {
        const auto* m = hostLink.state().slots[1].patch.va.find(modIdx);
        return m && !m->params.empty() && m->params[0].size() > 1 && m->params[0][1] == 99;
    }, &hostLink));
}

TEST_CASE("Virtual USB coordinated handover parks desktop host while Simulator USB cable is plugged in", "[virtual_usb]")
{
    Emulator emu;
    Patch initial = Patch::makeDefault();
    edit::addModule(initial, Location::Va, 7, 0, 0);
    emu.loadPatch(0, initial, "DesktopStart");

    VirtualUsbServer server;
    std::string err;
    REQUIRE(server.start(0, &err));

    bool desktopParked = false;
    bool desktopRestored = false;

    auto onHandover = [&](const VirtualUsbServer::HandoverEvents& ev) {
        if (ev.clientWaitingForDevice) {
            desktopParked = true;
            server.activateDevice(makeEmulatorUsbPort(emu, /*injectIsp1181Zlps=*/true));
        }
        if (ev.clientDisconnected) {
            desktopRestored = true;
        }
    };

    {
        LocalLink simLink(std::make_unique<VirtualUsbTransport>(server.port(), /*reconnectMs=*/20));
        REQUIRE(waitUntil([&] { return simLink.synced(); }, &simLink, nullptr, &server, onHandover));
        CHECK(desktopParked);
        CHECK(server.clientConnected());
        CHECK(simLink.state().slots[0].name == "DesktopStart");

        // Simulator edits slot A over USB.
        Patch edited = initial;
        edit::addModule(edited, Location::Va, 87, 1, 0); // FltClassic
        simLink.sendPatch(0, edited, "EditedOnIpad");
        REQUIRE(waitUntil([&] { return emu.state().slots[0].name == "EditedOnIpad"; },
                          &simLink, nullptr, &server, onHandover));
    } // simLink destroyed -> unplugs Virtual USB cable

    REQUIRE(waitUntil([&] { return desktopRestored && !server.clientConnected(); },
                      nullptr, nullptr, &server, onHandover));
    CHECK(emu.state().slots[0].name == "EditedOnIpad");
    CHECK(emu.state().slots[0].patch.va.modules.size() == 2);
}

TEST_CASE("Virtual USB mirrors exact Emulated G2 OS PanelMirrorState LEDs, rings, LCDs, and wheels", "[virtual_usb]")
{
    Emulator emu;
    VirtualUsbServer server;
    server.setStandaloneDevice(makeEmulatorUsbPort(emu, /*injectIsp1181Zlps=*/true));

    PanelMirrorState initialPanel;
    initialPanel.valid = true;
    initialPanel.setLed(11, true); // FocusA
    initialPanel.setLed(31, true); // Var1
    // Deliberately leave Patch (5) and KnobUpper1..8 (47..54) OFF, matching real G2 OS 1.62!
    initialPanel.ringMasks[0] = 0x0080u; // center LED 7
    initialPanel.hasDisplays = true;
    initialPanel.displayLines[0][0] = "A:Init Patch    ";
    initialPanel.displayLines[0][1] = "Var 1  Page A1  ";
    server.setPanelState(initialPanel);

    PanelWheels initialWheels;
    initialWheels.valid = true;
    initialWheels.modWheel = 0.75f;
    initialWheels.globalWheel1 = 0.25f;
    initialWheels.globalWheel2 = 0.50f;
    initialWheels.pitchStick = 0.50f;
    server.setPanelWheels(initialWheels);

    std::optional<std::pair<PanelAnalogControl, float>> receivedAnalog;
    server.setPanelAnalogHandler([&](PanelAnalogControl ctrl, float val) {
        receivedAnalog = std::make_pair(ctrl, val);
    });

    std::string err;
    REQUIRE(server.start(0, &err));

    auto usbPtr = std::make_unique<VirtualUsbTransport>(server.port(), /*reconnectMs=*/20);
    auto* usbRaw = usbPtr.get();
    LocalLink hostLink(std::move(usbPtr));

    REQUIRE(waitUntil([&] {
        return hostLink.synced() && usbRaw->panelState().valid && usbRaw->panelWheels().valid;
    }, &hostLink));

    const auto gotPanel = usbRaw->panelState();
    CHECK(gotPanel.led(11));
    CHECK(gotPanel.led(31));
    CHECK_FALSE(gotPanel.led(5));  // Patch menu LED stays OFF
    CHECK_FALSE(gotPanel.led(47)); // KnobUpper1 stays OFF
    CHECK(gotPanel.ringMasks[0] == 0x0080u);
    CHECK(gotPanel.hasDisplays);
    CHECK(gotPanel.displayLines[0][0] == "A:Init Patch    ");

    const auto gotWheels = usbRaw->panelWheels();
    CHECK(std::abs(gotWheels.modWheel - 0.75f) < 0.002f);
    CHECK(std::abs(gotWheels.globalWheel1 - 0.25f) < 0.002f);

    // Live OS LED update from Emulator -> USB host.
    const auto prevRev = usbRaw->panelRevision();
    PanelMirrorState updatedPanel = initialPanel;
    updatedPanel.setLed(31, false);
    updatedPanel.setLed(32, true); // Var2
    server.setPanelState(updatedPanel);

    REQUIRE(waitUntil([&] { return usbRaw->panelRevision() > prevRev && usbRaw->panelState().led(32); }, &hostLink));
    CHECK_FALSE(usbRaw->panelState().led(31));

    // Analog wheel move from USB host -> Emulator.
    CHECK(usbRaw->sendPanelAnalog(PanelAnalogControl::ModWheel, 0.90f));
    REQUIRE(waitUntil([&] { return receivedAnalog.has_value(); }, &hostLink));
    CHECK(receivedAnalog->first == PanelAnalogControl::ModWheel);
    CHECK(std::abs(receivedAnalog->second - 0.90f) < 0.002f);
}

TEST_CASE("BridgeUsbAdapter keeps desktop host live while Simulator Virtual USB cable is connected", "[virtual_usb]")
{
    // Reproduces and guards against the "No Cat" bug: when G2Tablet in the iPad Simulator
    // connects to 127.0.0.1:17621 at startup (even before G2-extended has uploaded its
    // initial patch), G2-extended's desktop link must NEVER be parked — both G2-extended
    // and Simulator Direct USB stay live and sync patches, parameters, and flash bidirectionally.
    auto directLink = LocalLink::virtualG2();
    Emulator* emu = directLink->emulator();
    REQUIRE(emu != nullptr);
    emu->state().settings.memoryProtect = false;

    BridgeServer::Options serverOpts;
    serverOpts.socketPath.clear();
    serverOpts.tcpListen = true;
    serverOpts.tcpHost = "127.0.0.1";
    serverOpts.tcpPort = 0;
    serverOpts.requireTcpAuth = true;
    serverOpts.adminToken = "local-admin-token";
    serverOpts.stay = true;

    BridgeServer bridgeServer(std::move(directLink), serverOpts);
    std::string bindErr;
    REQUIRE(bridgeServer.start(&bindErr));
    REQUIRE(bridgeServer.tcpPort() != 0);

    BridgeLink::Options adminLinkOpts;
    adminLinkOpts.socketPath.clear();
    adminLinkOpts.tcpHost = "127.0.0.1";
    adminLinkOpts.tcpPort = bridgeServer.tcpPort();
    adminLinkOpts.authToken = "local-admin-token";
    adminLinkOpts.reconnectMs = 10;

    // 1. Simulator connects over Virtual USB BEFORE desktop sends its initial patch.
    BridgeUsbAdapter usbAdapter(adminLinkOpts, /*injectIsp1181Zlps=*/true);
    VirtualUsbServer usbServer;
    usbServer.setStandaloneDevice(usbAdapter.devicePort());
    REQUIRE(usbServer.start(0, &bindErr));

    LocalLink simUsbLink(std::make_unique<VirtualUsbTransport>(usbServer.port(), /*reconnectMs=*/15));
    BridgeLink desktopLink(adminLinkOpts);

    auto pumpAll = [&](const std::function<bool()>& pred) {
        for (int i = 0; i < 4000; ++i) {
            bridgeServer.pump(0);
            desktopLink.tick();
            usbAdapter.tick();
            bridgeServer.pump(0);
            simUsbLink.tick();
            if (pred())
                return true;
            std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
        return false;
    };

    REQUIRE(pumpAll([&] { return desktopLink.synced() && simUsbLink.synced(); }));

    // 2. Desktop uploads initial patch via sendPerformance (SynthSync::sendPatchAlone() path that clears "No Cat").
    Patch pMain = Patch::makeDefault();
    const u8 oscMod = edit::addModule(pMain, Location::Va, 7, 0, 0); // OscB
    desktopLink.sendPerformance(Performance::playing(pMain, "MainEmuLoaded"), "MainEmuLoaded", false);

    REQUIRE(pumpAll([&] {
        return emu->state().slots[0].name == "MainEmuLoaded"
            && simUsbLink.state().slots[0].name == "MainEmuLoaded";
    }));
    CHECK(desktopLink.synced());
    CHECK(simUsbLink.state().slots[0].patch.va.modules.size() == 1);

    // 3. Desktop loads another patch into Slot A while Simulator USB stays plugged in.
    Patch pNext = pMain;
    edit::addModule(pNext, Location::Va, 87, 1, 0); // FltClassic
    desktopLink.sendPatch(0, pNext, "MainPatchTwo");

    REQUIRE(pumpAll([&] {
        return emu->state().slots[0].name == "MainPatchTwo"
            && simUsbLink.state().slots[0].name == "MainPatchTwo"
            && simUsbLink.state().slots[0].patch.va.modules.size() == 2;
    }));

    // 4. Simulator Direct USB edits Slot B and turns a realtime parameter on Slot A -> desktop & emu both update!
    Patch pIpad = Patch::makeDefault();
    edit::addModule(pIpad, Location::Va, 20, 0, 0); // EnvADSR
    simUsbLink.sendPatch(1, pIpad, "FromIpadUsb");
    simUsbLink.setParam(0, Location::Va, oscMod, 0, 101, 0);

    REQUIRE(pumpAll([&] {
        const auto* emuOsc = emu->state().slots[0].patch.va.find(oscMod);
        const auto* deskOsc = desktopLink.state().slots[0].patch.va.find(oscMod);
        return emu->state().slots[1].name == "FromIpadUsb"
            && desktopLink.state().slots[1].name == "FromIpadUsb"
            && emuOsc && !emuOsc->params.empty() && emuOsc->params[0][0] == 101
            && deskOsc && !deskOsc->params.empty() && deskOsc->params[0][0] == 101;
    }));

    // 5. Desktop turns a realtime parameter on Slot A -> Simulator USB receives 16-byte Interrupt-IN 0x40!
    desktopLink.setParam(0, Location::Va, oscMod, 1, 77, 0);
    REQUIRE(pumpAll([&] {
        const auto* simOsc = simUsbLink.state().slots[0].patch.va.find(oscMod);
        return simOsc && !simOsc->params.empty() && simOsc->params[0].size() > 1 && simOsc->params[0][1] == 77;
    }));

    // 6. Simulator stores Slot B to flash bank 0:0 and loads it into Slot C -> emu, desktop, and Simulator all sync!
    simUsbLink.storeToFlash(1, 0, 0);
    REQUIRE(pumpAll([&] { return emu->flash()[0].count({0, 0}) == 1; }));
    simUsbLink.loadFromFlash(2, 0, 0);
    REQUIRE(pumpAll([&] {
        return emu->state().slots[2].name == "FromIpadUsb"
            && desktopLink.state().slots[2].name == "FromIpadUsb"
            && simUsbLink.state().slots[2].name == "FromIpadUsb";
    }));
}
