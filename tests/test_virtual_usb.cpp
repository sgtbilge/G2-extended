#include <catch2/catch_test_macros.hpp>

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
