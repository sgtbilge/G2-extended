#include <catch2/catch_test_macros.hpp>

#include "g2/bridge/bridge_link.hpp"
#include "g2/bridge/server.hpp"
#include "g2/edit.hpp"
#include "g2/proto/emulator.hpp"

#ifdef G2_HAVE_USB
#include "g2/usb/libusb_transport.hpp"
#endif

#include <atomic>
#include <filesystem>
#include <system_error>
#include <functional>
#include <thread>

using namespace g2;
using namespace g2::bridge;
using namespace g2::proto;

namespace {

std::string testSocketPath()
{
    static std::atomic<int> counter{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count() % 1000000;
    return (std::filesystem::temp_directory_path()
            / ("g2b-" + std::to_string(stamp) + "-" + std::to_string(counter++) + ".sock"))
        .string();
}

// Records what a listener hears.
struct Recorder : SynthLink::Listener {
    int params = 0, slots = 0, variations = 0, edits = 0, syncs = 0, statuses = 0, synthChanges = 0;
    std::optional<ParamChange> lastParam;
    std::vector<FlashResult> flashResults;
    std::vector<std::string> opFailures;
    void paramChanged(int, const ParamChange& p) override
    {
        ++params;
        lastParam = p;
    }
    void slotChanged(int) override { ++slots; }
    void variationChanged(int, u8) override { ++variations; }
    void patchEdited(int, const Molecule&) override { ++edits; }
    void synced() override { ++syncs; }
    void statusChanged(Status) override { ++statuses; }
    void synthChanged() override { ++synthChanges; }
    void flashResult(const FlashResult& r) override { flashResults.push_back(r); }
    void opFailed(const std::string& reason) override { opFailures.push_back(reason); }
};

struct Bridge {
    std::string path = testSocketPath();
    BridgeServer server;
    explicit Bridge(int idleExitMs = 60'000) : server(LocalLink::virtualG2(), options(idleExitMs))
    {
        std::string error;
        REQUIRE(server.start(&error));
    }
    BridgeServer::Options options(int idleExitMs) const
    {
        BridgeServer::Options o;
        o.socketPath = path;
        o.idleExitMs = idleExitMs;
        return o;
    }
    std::unique_ptr<BridgeLink> link()
    {
        BridgeLink::Options o;
        o.socketPath = path;
        o.reconnectMs = 20;
        return std::make_unique<BridgeLink>(o);
    }
    Emulator& emulator() { return *server.link().emulator(); }
    // Runs the bridge and the links until `done` (or a few seconds).
    bool run(std::initializer_list<BridgeLink*> links, const std::function<bool()>& done)
    {
        for (int i = 0; i < 5000; ++i) {
            server.pump(0);
            for (auto* l : links)
                l->tick();
            if (done())
                return true;
            std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
        return false;
    }
    void settle(std::initializer_list<BridgeLink*> links, int rounds = 50)
    {
        run(links, [&, n = 0]() mutable { return ++n >= rounds; });
    }
};

// What the synth holds and an editor shows: the patches, their names, the
// performance and the settings (the emulator keeps device-side details the
// client does not mirror).
bool samePatches(const SynthState& editor, const SynthState& synth)
{
    if (editor.perfName != synth.perfName || encode(std::vector<Molecule>{SynthData{editor.settings}})
                                                 != encode(std::vector<Molecule>{SynthData{synth.settings}}))
        return false;
    for (int slot = 0; slot < kSlots; ++slot) {
        const auto& e = editor.slots[static_cast<std::size_t>(slot)];
        const auto& s = synth.slots[static_cast<std::size_t>(slot)];
        if (e.name != s.name || savePatch(e.patch) != savePatch(s.patch))
            return false;
    }
    return true;
}

bool sameMirror(const SynthState& a, const SynthState& b)
{
    if (synthSnapshot(a) != synthSnapshot(b))
        return false;
    for (int slot = 0; slot < kSlots; ++slot)
        if (slotSnapshot(a, slot) != slotSnapshot(b, slot))
            return false;
    return true;
}

} // namespace

TEST_CASE("bridge: two editors sync and mirror the bridge")
{
    Bridge bridge;
    auto a = bridge.link();
    auto b = bridge.link();
    Recorder ra, rb;
    a->setListener(&ra);
    b->setListener(&rb);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return a->synced() && b->synced(); }));
    CHECK(a->connected());
    CHECK(b->connected());
    CHECK(a->statusLine() == "G2 V1.50");
    CHECK(ra.syncs == 1);
    CHECK(ra.statuses >= 1);
    CHECK(sameMirror(a->state(), bridge.server.link().state()));
    CHECK(sameMirror(b->state(), bridge.server.link().state()));
    CHECK(samePatches(a->state(), bridge.emulator().state()));
}

TEST_CASE("bridge: an edit from one editor reaches the synth and the other editor")
{
    Bridge bridge;
    auto a = bridge.link();
    auto b = bridge.link();
    Recorder ra, rb;
    a->setListener(&ra);
    b->setListener(&rb);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return a->synced() && b->synced(); }));

    // A patch with an OscB, sent from A.
    Patch p = Patch::makeDefault();
    const u8 osc = edit::addModule(p, Location::Va, 7, 0, 0);
    a->sendPatch(0, p, "Bridge test");
    REQUIRE(bridge.run({a.get(), b.get()}, [&] {
        return bridge.server.link().client().idle() && b->state().slots[0].patch.va.find(osc) != nullptr;
    }));
    CHECK(bridge.emulator().state().slots[0].patch.va.find(osc) != nullptr);
    CHECK(b->state().slots[0].name == "Bridge test");
    CHECK(rb.slots >= 1); // B hears that slot A changed

    // A knob turned in A's editor.
    a->setParam(0, Location::Va, osc, 0, 99, 0);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] {
        const auto* m = bridge.emulator().state().slots[0].patch.va.find(osc);
        return m && m->params[0][0] == 99 && rb.params > 0;
    }));
    CHECK(b->state().slots[0].patch.va.find(osc)->params[0][0] == 99);
    CHECK(a->state().slots[0].patch.va.find(osc)->params[0][0] == 99); // A's mirror follows the bridge
    REQUIRE(rb.lastParam);
    CHECK(rb.lastParam->value == 99);
    CHECK(ra.params == 0);

    // A variation selected in B.
    b->selectVariation(0, 3);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return ra.variations > 0; }));
    bridge.settle({a.get(), b.get()});
    CHECK(sameMirror(a->state(), bridge.server.link().state()));
    CHECK(sameMirror(b->state(), bridge.server.link().state()));
}

TEST_CASE("bridge: a knob turned on the synth reaches every editor")
{
    Bridge bridge;
    auto a = bridge.link();
    auto b = bridge.link();
    Recorder ra, rb;
    a->setListener(&ra);
    b->setListener(&rb);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return a->synced() && b->synced(); }));
    Patch p = Patch::makeDefault();
    const u8 osc = edit::addModule(p, Location::Va, 7, 0, 0);
    a->sendPatch(1, p, "Panel");
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return bridge.server.link().client().idle() && b->state().slots[1].patch.va.find(osc); }));

    bridge.emulator().turnKnob(1, 1, osc, 0, 17);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return ra.params > 0 && rb.params > 0; }));
    CHECK(a->state().slots[1].patch.va.find(osc)->params[0][0] == 17);
    CHECK(b->state().slots[1].patch.va.find(osc)->params[0][0] == 17);
}

TEST_CASE("bridge: synth settings from one editor reach the synth and the other editor; a refused store answers its editor")
{
    Bridge bridge;
    auto a = bridge.link();
    auto b = bridge.link();
    Recorder ra, rb;
    a->setListener(&ra);
    b->setListener(&rb);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return a->synced() && b->synced(); }));

    // The Synth Settings window in A: Memory Protect on, a name, slot B's channel off.
    auto s = a->state().settings;
    s.memoryProtect = true;
    s.name = "Bridged";
    s.midiChannels[1] = 16;
    a->setSynthSettings(s);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] {
        return bridge.emulator().state().settings == s && a->state().settings == s && b->state().settings == s;
    }));
    bridge.settle({a.get(), b.get()});
    CHECK(rb.synthChanges == 1); // B hears it, as a change made on the synth
    CHECK(ra.synthChanges == 0);

    // A store from B: the synth refuses, and B alone is told.
    b->storeToFlash(0, 0, 0);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return !rb.flashResults.empty(); }));
    bridge.settle({a.get(), b.get()});
    CHECK(rb.flashResults.size() == 1);
    CHECK(rb.flashResults[0].result == 4);
    CHECK(ra.flashResults.empty());
    CHECK(bridge.emulator().flash()[0].empty());

    // Protect off from B, then A stores: A is told it went well.
    s.memoryProtect = false;
    b->setSynthSettings(s);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return !bridge.emulator().state().settings.memoryProtect; }));
    a->storeToFlash(0, 0, 0);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return !ra.flashResults.empty(); }));
    bridge.settle({a.get(), b.get()});
    CHECK(ra.flashResults[0].result == 2);
    CHECK(rb.flashResults.size() == 1);
    CHECK(bridge.emulator().flash()[0].count({0, 0}) == 1);
    CHECK(sameMirror(a->state(), bridge.server.link().state()));
    CHECK(sameMirror(b->state(), bridge.server.link().state()));
}

TEST_CASE("bridge: an editor leaving does not disturb the others, and the bridge exits when idle")
{
    Bridge bridge(100);
    auto a = bridge.link();
    auto b = bridge.link();
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return a->synced() && b->synced(); }));
    a.reset();
    bridge.settle({b.get()});
    CHECK(bridge.server.clientCount() == 1);
    CHECK(b->connected());
    Patch p = Patch::makeDefault();
    const u8 osc = edit::addModule(p, Location::Va, 7, 0, 0);
    b->sendPatch(2, p, "Still here");
    REQUIRE(bridge.run({b.get()}, [&] { return bridge.emulator().state().slots[2].patch.va.find(osc) != nullptr; }));

    CHECK_FALSE(bridge.server.shouldExit());
    b.reset();
    REQUIRE(bridge.run({}, [&] { return bridge.server.clientCount() == 0; }));
    CHECK_FALSE(bridge.server.shouldExit()); // not yet: 100 ms of grace
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    CHECK(bridge.server.shouldExit());
}

TEST_CASE("bridge: malformed input is dropped without harm")
{
    Bridge bridge;
    auto good = bridge.link();
    REQUIRE(bridge.run({good.get()}, [&] { return good->synced(); }));

    // A call before Hello, garbage lengths, an unknown message type.
    Socket noHello = Socket::connect(bridge.path);
    REQUIRE(noHello.valid());
    noHello.write(Writer(MessageType::Op).u8(static_cast<u8>(Op::Restart)).finish());
    Socket garbage = Socket::connect(bridge.path);
    REQUIRE(garbage.valid());
    const std::vector<u8> junk{0xFF, 0xFF, 0xFF, 0x7F, 1, 2, 3};
    garbage.write(junk);
    Socket zero = Socket::connect(bridge.path);
    REQUIRE(zero.valid());
    zero.write(std::vector<u8>{0, 0, 0, 0});
    bridge.settle({good.get()}, 100);
    CHECK(bridge.server.clientCount() == 1); // only the good editor is left

    // After Hello: unknown types and truncated calls are ignored.
    Socket odd = Socket::connect(bridge.path);
    Writer hello(MessageType::Hello);
    for (const char c : {'G', '2', 'B', 'R'})
        hello.u8(static_cast<u8>(c));
    odd.write(hello.u16(kProtocolVersion).finish());
    odd.write(Writer(static_cast<MessageType>(0x55)).u32(1234).finish());
    odd.write(Writer(MessageType::Op).u8(static_cast<u8>(Op::SetParam)).u8(0).finish());
    odd.write(Writer(MessageType::Op).u8(static_cast<u8>(Op::SendPatch)).u8(0).bytes(junk).string("x").finish());
    odd.write(Writer(MessageType::Op).u8(200).finish());
    bridge.settle({good.get()}, 100);
    CHECK(bridge.server.clientCount() == 2);
    CHECK(good->connected());
    CHECK(bridge.server.link().connected());
}

TEST_CASE("bridge: an editor waits for a missing bridge and attaches when it comes")
{
    const auto path = testSocketPath();
    BridgeLink::Options o;
    o.socketPath = path;
    o.reconnectMs = 20;
    BridgeLink link(o);
    Recorder r;
    link.setListener(&r);
    link.tick();
    CHECK(link.status() == Status::NoDevice);
    CHECK(link.statusLine() == "No G2 bridge");
    link.setParam(0, Location::Va, 1, 0, 1, 0); // dropped, no crash

    BridgeServer::Options so;
    so.socketPath = path;
    BridgeServer server(LocalLink::virtualG2(), so);
    REQUIRE(server.start());
    for (int i = 0; i < 5000 && !link.synced(); ++i) {
        server.pump(0);
        link.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    CHECK(link.synced());
    CHECK(r.syncs == 1);

    // A second bridge on the same socket refuses to start.
    BridgeServer second(LocalLink::virtualG2(), so);
    std::string error;
    CHECK_FALSE(second.start(&error));
    CHECK(error == "in use");
}

TEST_CASE("bridge wire: messages split anywhere are reassembled; bad lengths are corrupt")
{
    const auto m1 = Writer(MessageType::Status).u8(13).u8(1).string("G2 V1.50").finish();
    const auto m2 = Writer(MessageType::Event).u8(1).u8(2).u8(3).bytes({}).finish();
    std::vector<u8> stream(m1);
    stream.insert(stream.end(), m2.begin(), m2.end());
    MessageBuffer buffer;
    for (const u8 b : stream)
        buffer.append({&b, 1});
    const auto first = buffer.next();
    REQUIRE(first);
    CHECK(first->type == MessageType::Status);
    Reader r(first->payload);
    CHECK(r.u8() == 13);
    CHECK(r.u8() == 1);
    CHECK(r.string() == "G2 V1.50");
    CHECK_FALSE(r.failed());
    CHECK(r.u32() == 0);
    CHECK(r.failed()); // read past the end
    REQUIRE(buffer.next());
    CHECK_FALSE(buffer.next());

    MessageBuffer bad;
    const std::vector<u8> huge{0xFF, 0xFF, 0xFF, 0xFF, 1};
    bad.append(huge);
    CHECK_FALSE(bad.next());
    CHECK(bad.corrupt());
}

#ifdef G2_HAVE_USB
TEST_CASE("usb: without a G2 the link waits quietly")
{
    auto transport = std::make_unique<usb::LibusbTransport>();
    if (!transport->available()) {
        WARN("libusb could not start here; skipped");
        return;
    }
    LocalLink link(std::move(transport));
    for (int i = 0; i < 20; ++i) {
        link.tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    // A G2 plugged into the machine running the tests would connect instead.
    CHECK((link.status() == Status::NoDevice || link.status() == Status::Looking || link.connected()));
}
#endif

#ifdef G2_BRIDGE_EXECUTABLE
TEST_CASE("bridge: an editor starts the bridge executable on demand")
{
    BridgeLink::Options o;
    o.socketPath = testSocketPath();
    o.reconnectMs = 50;
    o.bridgeExecutable = G2_BRIDGE_EXECUTABLE;
    o.bridgeArguments = {"--emulator", "--idle-exit", "300", "--socket", o.socketPath};
    auto link = std::make_unique<BridgeLink>(o);
    for (int i = 0; i < 4000 && !link->synced(); ++i) {
        link->tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(link->synced());
    CHECK(link->statusLine() == "G2 V1.50");

    // It exits once the last editor left, removing its socket file (probing
    // with connections would count as editors and keep it alive).
    link.reset();
    bool gone = false;
    for (int i = 0; i < 400 && !gone; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        // The non-throwing overload: on Windows, querying an AF_UNIX socket
        // file fails ("cannot be accessed") instead of reporting it; that
        // counts as still there.
        std::error_code ec;
        gone = !std::filesystem::exists(o.socketPath, ec) && !ec;
    }
    CHECK(gone);
}
#endif

TEST_CASE("bridge tcp: parseTcpEndpoint parses host and port variants with loopback default")
{
    std::string host;
    std::uint16_t port = 0;

    CHECK(parseTcpEndpoint("17620", host, port));
    CHECK(host == "127.0.0.1");
    CHECK(port == 17620);

    CHECK(parseTcpEndpoint(":17621", host, port));
    CHECK(host == "127.0.0.1");
    CHECK(port == 17621);

    CHECK(parseTcpEndpoint("0.0.0.0:17620", host, port));
    CHECK(host == "0.0.0.0");
    CHECK(port == 17620);

    CHECK(parseTcpEndpoint("127.0.0.1:17622", host, port));
    CHECK(host == "127.0.0.1");
    CHECK(port == 17622);

    CHECK_FALSE(parseTcpEndpoint("", host, port));
    CHECK_FALSE(parseTcpEndpoint("127.0.0.1:", host, port));
    CHECK_FALSE(parseTcpEndpoint("127.0.0.1:99999", host, port));
    CHECK_FALSE(parseTcpEndpoint("127.0.0.1:abc", host, port));

    // Default socket path embeds the protocol version so old/new bridges do not collide (X-35).
    CHECK(defaultSocketPath().find("v" + std::to_string(kProtocolVersion)) != std::string::npos);
}

TEST_CASE("bridge tcp: remote TCP tablet client and local Unix editor stay in sync")
{
    const auto sockPath = testSocketPath();
    BridgeServer::Options so;
    so.socketPath = sockPath;
    so.tcpListen = true;
    so.tcpHost = "127.0.0.1";
    so.tcpPort = 0; // ephemeral port

    BridgeServer server(LocalLink::virtualG2(), so);
    REQUIRE(server.start());
    const std::uint16_t port = server.tcpPort();
    REQUIRE(port != 0);
    REQUIRE(server.authToken().size() == 6); // auto-generated 6-digit pairing PIN

    BridgeLink::Options unixOpts;
    unixOpts.socketPath = sockPath;
    unixOpts.reconnectMs = 20;
    BridgeLink unixClient(unixOpts);

    BridgeLink::Options tcpOpts;
    tcpOpts.socketPath.clear();
    tcpOpts.tcpHost = "127.0.0.1";
    tcpOpts.tcpPort = port;
    tcpOpts.authToken = server.authToken();
    tcpOpts.reconnectMs = 20;
    BridgeLink tcpClient(tcpOpts);

    Recorder rUnix, rTcp;
    unixClient.setListener(&rUnix);
    tcpClient.setListener(&rTcp);

    for (int i = 0; i < 4000 && !(unixClient.synced() && tcpClient.synced()); ++i) {
        server.pump(0);
        unixClient.tick();
        tcpClient.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    REQUIRE(unixClient.synced());
    REQUIRE(tcpClient.synced());
    CHECK(server.clientCount() == 2);
    CHECK(tcpClient.statusLine() == "G2 V1.50");

    // A variation change from the TCP tablet client propagates to the local Unix editor.
    tcpClient.selectVariation(0, 3);
    for (int i = 0; i < 2000 && rUnix.variations == 0; ++i) {
        server.pump(0);
        unixClient.tick();
        tcpClient.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    for (int i = 0; i < 20; ++i) {
        server.pump(0);
        unixClient.tick();
        tcpClient.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    CHECK(rUnix.variations == 1);
    CHECK(sameMirror(tcpClient.state(), server.link().state()));
    CHECK(sameMirror(unixClient.state(), server.link().state()));
}

TEST_CASE("bridge tcp: persisted emulator wheel positions sync to tablet and remote analog writes reach host")
{
    BridgeServer::Options so;
    so.socketPath.clear();
    so.tcpListen = true;
    so.tcpHost = "127.0.0.1";
    so.tcpPort = 0;

    BridgeServer server(LocalLink::virtualG2(), so);
    REQUIRE(server.start());
    // Host advertises persisted stone wheel positions before the tablet connects.
    server.setPanelWheels({true, 0.82f, 0.25f, 0.71f});

    PanelAnalogControl lastCtrl = PanelAnalogControl::PitchStick;
    float lastVal = -1.0f;
    server.setPanelAnalogHandler([&](PanelAnalogControl ctrl, float val) {
        lastCtrl = ctrl;
        lastVal = val;
        if (ctrl == PanelAnalogControl::ModWheel)
            server.setPanelWheels({true, val, 0.25f, 0.71f, 0.5f});
        else if (ctrl == PanelAnalogControl::PitchStick)
            server.setPanelWheels({true, 0.37f, 0.25f, 0.71f, val});
    });

    BridgeLink::Options tcpOpts;
    tcpOpts.socketPath.clear();
    tcpOpts.tcpHost = "127.0.0.1";
    tcpOpts.tcpPort = server.tcpPort();
    tcpOpts.authToken = server.authToken();
    tcpOpts.reconnectMs = 20;
    BridgeLink tablet(tcpOpts);

    for (int i = 0; i < 4000 && !(tablet.synced() && tablet.panelWheels().valid); ++i) {
        server.pump(0);
        tablet.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    REQUIRE(tablet.synced());
    REQUIRE(tablet.panelWheels().valid);
    CHECK(std::abs(tablet.panelWheels().modWheel - 0.82f) < 0.001f);
    CHECK(std::abs(tablet.panelWheels().globalWheel1 - 0.25f) < 0.001f);
    CHECK(std::abs(tablet.panelWheels().globalWheel2 - 0.71f) < 0.001f);

    // Tablet moves Mod Wheel -> host receives PanelAnalogControl::ModWheel and echoes updated state.
    tablet.setPanelAnalog(PanelAnalogControl::ModWheel, 0.37f);
    for (int i = 0; i < 2000 && lastVal < 0.0f; ++i) {
        server.pump(0);
        tablet.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    for (int i = 0; i < 20; ++i) {
        server.pump(0);
        tablet.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    CHECK(lastCtrl == PanelAnalogControl::ModWheel);
    CHECK(std::abs(lastVal - 0.37f) < 0.001f);
    CHECK(std::abs(tablet.panelWheels().modWheel - 0.37f) < 0.001f);

    // Tablet bends Pitch Stick -> host receives PitchStick and echoes live position.
    lastVal = -1.0f;
    tablet.setPanelAnalog(PanelAnalogControl::PitchStick, 0.90f);
    for (int i = 0; i < 2000 && lastVal < 0.0f; ++i) {
        server.pump(0);
        tablet.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    for (int i = 0; i < 20; ++i) {
        server.pump(0);
        tablet.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    CHECK(lastCtrl == PanelAnalogControl::PitchStick);
    CHECK(std::abs(lastVal - 0.90f) < 0.001f);
    CHECK(std::abs(tablet.panelWheels().pitchStick - 0.90f) < 0.001f);
}

TEST_CASE("bridge safety: buffered command before immediate close is still processed (X-15)")
{
    Bridge bridge;
    auto observer = bridge.link();
    REQUIRE(bridge.run({observer.get()}, [&] { return observer->synced(); }));

    Socket fast = Socket::connect(bridge.path);
    REQUIRE(fast.valid());
    Writer hello(MessageType::Hello);
    for (const char c : {'G', '2', 'B', 'R'})
        hello.u8(static_cast<u8>(c));
    hello.u16(kProtocolVersion);
    const auto hBytes = hello.finish();
    const auto varBytes = Writer(MessageType::Op).u8(static_cast<u8>(Op::SelectVariation)).u8(0).u8(6).finish();
    std::vector<u8> burst;
    burst.insert(burst.end(), hBytes.begin(), hBytes.end());
    burst.insert(burst.end(), varBytes.begin(), varBytes.end());
    REQUIRE(fast.write(burst) == static_cast<long>(burst.size()));
    fast.close(); // peer closes immediately after sending

    REQUIRE(bridge.run({observer.get()}, [&] {
        return bridge.emulator().state().slots[0].patch.header.activeVariation == 6;
    }));
}

TEST_CASE("bridge safety: disconnecting client releases its held notes and recentres pitch stick (X-16)")
{
    Bridge bridge;
    float lastPitch = 0.5f;
    bridge.server.setPanelAnalogHandler([&](PanelAnalogControl ctrl, float val) {
        if (ctrl == PanelAnalogControl::PitchStick)
            lastPitch = val;
    });
    auto player = bridge.link();
    auto watcher = bridge.link();
    REQUIRE(bridge.run({player.get(), watcher.get()}, [&] { return player->synced() && watcher->synced(); }));

    player->playNote(60, true);
    player->setPanelAnalog(PanelAnalogControl::PitchStick, 0.95f);
    REQUIRE(bridge.run({player.get(), watcher.get()}, [&] { return std::abs(lastPitch - 0.95f) < 0.01f; }));
    const auto framesBeforeDisconnect = bridge.emulator().received().size();

    player.reset(); // abrupt disconnect while holding note 60 and bending pitch stick
    bridge.settle({watcher.get()}, 80);

    bool sawNoteOff = false;
    for (std::size_t i = framesBeforeDisconnect; i < bridge.emulator().received().size(); ++i) {
        const auto& f = bridge.emulator().received()[i];
        const auto mols = decode(f.molecules);
        for (const auto& m : mols)
            if (const auto* pn = std::get_if<PlayNote>(&m); pn && pn->note == 60 && pn->off)
                sawNoteOff = true;
    }
    CHECK(sawNoteOff);
    CHECK(std::abs(lastPitch - 0.5f) < 0.01f);
}

TEST_CASE("bridge safety: unknown PanelAnalogControl byte is ignored (X-43)")
{
    Bridge bridge;
    int calls = 0;
    bridge.server.setPanelAnalogHandler([&](PanelAnalogControl, float) { ++calls; });
    auto good = bridge.link();
    REQUIRE(bridge.run({good.get()}, [&] { return good->synced(); }));

    Socket s = Socket::connect(bridge.path);
    REQUIRE(s.valid());
    Writer hello(MessageType::Hello);
    for (const char c : {'G', '2', 'B', 'R'})
        hello.u8(static_cast<u8>(c));
    s.write(hello.u16(kProtocolVersion).finish());
    s.write(Writer(MessageType::Op).u8(static_cast<u8>(Op::SetPanelAnalog)).u8(99).u16(32768).finish());
    bridge.settle({good.get()}, 80);
    CHECK(calls == 0);

    // BridgeLink exposes the optional PanelControl capability through SynthLink (X-43).
    g2::proto::SynthLink& asBase = *good;
    REQUIRE(asBase.panelControl() != nullptr);
    asBase.panelControl()->setPanelAnalog(PanelAnalogControl::ModWheel, 0.75f);
    bridge.settle({good.get()}, 80);
    CHECK(calls == 1);
}

TEST_CASE("bridge safety: invalid store and delete do not misroute another editor's FlashResult (X-21)")
{
    Bridge bridge;
    auto a = bridge.link();
    auto b = bridge.link();
    Recorder ra, rb;
    a->setListener(&ra);
    b->setListener(&rb);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return a->synced() && b->synced(); }));

    // A sends an out-of-range store (Client ignores it: no FlashResult produced).
    a->storeToFlash(99, 0, 0);
    // B stores validly to (0, 0) and should be the editor that gets the result.
    b->storeToFlash(0, 0, 0);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return !ra.flashResults.empty() || !rb.flashResults.empty(); }));
    bridge.settle({a.get(), b.get()}, 60);
    CHECK(ra.flashResults.empty());
    CHECK(rb.flashResults.size() == 1);
}

TEST_CASE("bridge security: TCP requires pairing PIN and blocks destructive flash/settings writes by default (X-01)")
{
    BridgeServer::Options defaults;
    CHECK(defaults.tcpHost == "127.0.0.1");
    CHECK(defaults.requireTcpAuth);
    CHECK_FALSE(defaults.allowTcpDestructiveOps);

    BridgeServer::Options so;
    so.socketPath.clear();
    so.tcpListen = true;
    so.tcpHost = "127.0.0.1";
    so.tcpPort = 0;
    so.authToken = "654321";
    so.adminToken = "local-admin-secret";
    BridgeServer server(LocalLink::virtualG2(), so);
    REQUIRE(server.start());
    const auto port = server.tcpPort();

    // 1. Missing token is refused with AuthFailed.
    BridgeLink::Options noPinOpts;
    noPinOpts.socketPath.clear();
    noPinOpts.tcpHost = "127.0.0.1";
    noPinOpts.tcpPort = port;
    noPinOpts.reconnectMs = 20;
    BridgeLink noPin(noPinOpts);
    Recorder rNoPin;
    noPin.setListener(&rNoPin);
    for (int i = 0; i < 2000 && noPin.linkState() != BridgeLink::LinkState::AuthFailed; ++i) {
        server.pump(0);
        noPin.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    CHECK(noPin.linkState() == BridgeLink::LinkState::AuthFailed);
    CHECK_FALSE(noPin.attached());
    CHECK_FALSE(rNoPin.opFailures.empty());

    // 2. Wrong token is refused with AuthFailed.
    BridgeLink::Options wrongPinOpts = noPinOpts;
    wrongPinOpts.authToken = "000000";
    BridgeLink wrongPin(wrongPinOpts);
    for (int i = 0; i < 2000 && wrongPin.linkState() != BridgeLink::LinkState::AuthFailed; ++i) {
        server.pump(0);
        wrongPin.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    CHECK(wrongPin.linkState() == BridgeLink::LinkState::AuthFailed);

    // 3. Valid PIN connects, can edit params/variations, but destructive ops are refused with OpFailed.
    BridgeLink::Options tabletOpts = noPinOpts;
    tabletOpts.authToken = "654321";
    BridgeLink tablet(tabletOpts);
    Recorder rTablet;
    tablet.setListener(&rTablet);
    for (int i = 0; i < 4000 && !tablet.synced(); ++i) {
        server.pump(0);
        tablet.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    REQUIRE(tablet.synced());
    auto s = tablet.state().settings;
    s.name = "Hacked";
    s.memoryProtect = false;
    tablet.setSynthSettings(s);
    tablet.storeToFlash(0, 0, 0);
    tablet.deleteFromFlash(0, 0, 0);
    tablet.deleteFlashBank(0, 0);
    for (int i = 0; i < 2000 && rTablet.opFailures.size() < 4; ++i) {
        server.pump(0);
        tablet.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    CHECK(rTablet.opFailures.size() == 4);
    CHECK(server.link().emulator()->state().settings.name != "Hacked");
    CHECK(server.link().emulator()->flash()[0].empty());

    // 4. Admin token retains full write access (used by desktop's own loopback link).
    BridgeLink::Options adminOpts = noPinOpts;
    adminOpts.authToken = "local-admin-secret";
    BridgeLink admin(adminOpts);
    Recorder rAdmin;
    admin.setListener(&rAdmin);
    for (int i = 0; i < 4000 && !admin.synced(); ++i) {
        server.pump(0);
        admin.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    REQUIRE(admin.synced());
    admin.storeToFlash(0, 0, 0);
    for (int i = 0; i < 2000 && rAdmin.flashResults.empty(); ++i) {
        server.pump(0);
        admin.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    REQUIRE(rAdmin.flashResults.size() == 1);
    CHECK(server.link().emulator()->flash()[0].count({0, 0}) == 1);
}

TEST_CASE("bridge safety: oversized Op::Edit and oversized patch fail that request only (X-02)")
{
    Bridge bridge;
    auto good = bridge.link();
    auto bad = bridge.link();
    Recorder rBad;
    bad->setListener(&rBad);
    REQUIRE(bridge.run({good.get(), bad.get()}, [&] { return good->synced() && bad->synced(); }));

    // 1. Oversized Raw molecule (>64 KB) sent through Op::Edit.
    Raw bigMol{0x7F, std::vector<u8>(70'000, 0xBB)};
    bad->edit(0, {bigMol});
    REQUIRE(bridge.run({good.get(), bad.get()}, [&] { return !rBad.opFailures.empty(); }));
    CHECK(good->connected());

    // 2. Oversized Op::Edit body exceeding kMaxEditBody (sent directly over socket).
    Socket raw = Socket::connect(bridge.path);
    REQUIRE(raw.valid());
    Writer hello(MessageType::Hello);
    for (const char c : {'G', '2', 'B', 'R'})
        hello.u8(static_cast<u8>(c));
    raw.write(hello.u16(kProtocolVersion).string("").finish());
    std::vector<u8> hugeEdit(kMaxEditBody + 1024, 0x7F);
    raw.write(Writer(MessageType::Op).u8(static_cast<u8>(Op::Edit)).u8(0).bytes(hugeEdit).finish());
    bridge.settle({good.get(), bad.get()}, 80);

    // 3. Oversized patch (>64 KB textpad) fails that request only; server keeps serving.
    Patch hugePatch = Patch::makeDefault();
    hugePatch.notes.assign(70'000, 'z');
    const auto failCount = rBad.opFailures.size();
    bad->sendPatch(0, hugePatch, "Huge");
    REQUIRE(bridge.run({good.get(), bad.get()}, [&] { return rBad.opFailures.size() > failCount; }));

    good->selectVariation(0, 4);
    REQUIRE(bridge.run({good.get(), bad.get()}, [&] {
        return bridge.emulator().state().slots[0].patch.header.activeVariation == 4;
    }));
}

TEST_CASE("bridge lifecycle: silent client times out on manual clock, pre-Hello size limit and maxClients cap (X-04)")
{
    ManualClock clock;
    BridgeServer::Options so;
    so.socketPath = testSocketPath();
    so.clock = &clock;
    so.pingIntervalMs = 5000;
    so.clientTimeoutMs = 15000;
    so.maxClients = 2;
    BridgeServer server(LocalLink::virtualG2(), so);
    REQUIRE(server.start());

    // Active client answers Ping -> stays alive past clientTimeoutMs.
    BridgeLink::Options lo;
    lo.socketPath = so.socketPath;
    lo.clock = &clock;
    lo.reconnectMs = 20;
    BridgeLink active(lo);
    for (int i = 0; i < 4000 && !active.synced(); ++i) {
        server.pump(0);
        active.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    REQUIRE(active.synced());

    // Silent client says Hello then never responds to Ping.
    Socket silent = Socket::connect(so.socketPath);
    REQUIRE(silent.valid());
    Writer hello(MessageType::Hello);
    for (const char c : {'G', '2', 'B', 'R'})
        hello.u8(static_cast<u8>(c));
    silent.write(hello.u16(kProtocolVersion).string("").finish());
    for (int i = 0; i < 100 && server.clientCount() < 2; ++i) {
        server.pump(0);
        active.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    REQUIRE(server.clientCount() == 2);

    // A 3rd client hits maxClients and gets refused with ServerFull.
    BridgeLink third(lo);
    for (int i = 0; i < 2000 && third.linkState() != BridgeLink::LinkState::ServerFull; ++i) {
        server.pump(0);
        active.tick();
        third.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    CHECK(third.linkState() == BridgeLink::LinkState::ServerFull);

    // Advance manual clock past pingIntervalMs (active responds Pong, silent does not).
    clock.advance(6000);
    for (int i = 0; i < 40; ++i) {
        server.pump(0);
        active.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    CHECK(server.clientCount() == 2);

    // Advance past clientTimeoutMs: silent client is dropped while active stays connected!
    clock.advance(12000);
    for (int i = 0; i < 40; ++i) {
        server.pump(0);
        active.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    CHECK(server.clientCount() == 1);
    CHECK(active.connected());

    // Pre-Hello client sending > kMaxPreHelloMessage is dropped immediately.
    Socket abuser = Socket::connect(so.socketPath);
    REQUIRE(abuser.valid());
    std::vector<u8> preHelloBig(4 + kMaxPreHelloMessage + 64, 0x41);
    const std::uint32_t bigLen = kMaxPreHelloMessage + 64;
    for (int b = 0; b < 4; ++b)
        preHelloBig[static_cast<std::size_t>(b)] = static_cast<u8>(bigLen >> (8 * b));
    abuser.write(preHelloBig);
    for (int i = 0; i < 60; ++i) {
        server.pump(0);
        active.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    CHECK(server.clientCount() == 1);
}

TEST_CASE("bridge tcp: non-blocking connect returns immediately and times out on manual clock (T-03)")
{
    ManualClock clock;
    BridgeLink::Options opts;
    opts.socketPath.clear();
    opts.tcpHost = "192.0.2.1"; // RFC 5737 TEST-NET-1 (unroutable)
    opts.tcpPort = 17620;
    opts.connectTimeoutMs = 2000;
    opts.reconnectMs = 500;
    opts.clock = &clock;

    BridgeLink link(opts);
    const auto t0 = std::chrono::steady_clock::now();
    link.tick();
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    // Must not block on OS TCP connect timeout (which is 30-75 s).
    CHECK(elapsedMs < 200);
    // On hosts without a default route, connect() may fail immediately with ENETUNREACH;
    // on hosts with a route, it enters LinkState::Connecting until our manual clock expires.
    if (link.linkState() == BridgeLink::LinkState::Connecting) {
        clock.advance(1000);
        link.tick();
        CHECK(link.linkState() == BridgeLink::LinkState::Connecting);
        clock.advance(1500);
        link.tick();
        CHECK(link.linkState() == BridgeLink::LinkState::Disconnected);
        CHECK_FALSE(link.lastFailure().empty());
    }
}

TEST_CASE("bridge safety: incompatible protocol version reports VersionMismatch and clear status (X-35)")
{
    const auto path = testSocketPath();
    Socket fakeServer = Socket::listen(path);
    REQUIRE(fakeServer.valid());

    BridgeLink::Options opts;
    opts.socketPath = path;
    opts.reconnectMs = 20;
    BridgeLink link(opts);
    Recorder r;
    link.setListener(&r);

    Socket peer;
    for (int i = 0; i < 500 && !peer.valid(); ++i) {
        link.tick();
        peer = fakeServer.accept();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    REQUIRE(peer.valid());
    // Reply with an older protocol version (2) and clientId 0.
    const auto refuse = Writer(MessageType::Welcome).u16(2).u32(0).u8(static_cast<u8>(RefuseReason::VersionMismatch)).finish();
    peer.write(refuse);
    for (int i = 0; i < 500 && link.linkState() != BridgeLink::LinkState::Incompatible; ++i) {
        link.tick();
        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
    CHECK(link.linkState() == BridgeLink::LinkState::Incompatible);
    CHECK(link.status() == Status::VersionMismatch);
    CHECK(link.statusLine().find("Incompatible") != std::string::npos);
}

TEST_CASE("bridge sync: per-category revisions stay separated from LEDs and synced() broadcasts full snapshot")
{
    Bridge bridge;
    auto a = bridge.link();
    auto b = bridge.link();
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return a->synced() && b->synced(); }));

    // Initial full snapshot bumped synth, flash, and all 4 slot snapshot revisions on both clients.
    CHECK(b->synthRevision() > 0);
    CHECK(b->flashRevision() > 0);
    for (int s = 0; s < kSlots; ++s)
        CHECK(b->slotSnapshotRevision(s) > 0);

    // Streaming LED blink packets bumps ledRevision ONLY — never synth/flash/slot revisions.
    const auto synthBefore = b->synthRevision();
    const auto flashBefore = b->flashRevision();
    const auto slot0SnapBefore = b->slotSnapshotRevision(0);
    const auto slot0MutBefore = b->slotMutationRevision(0);
    const auto ledBefore = b->ledRevision();
    std::array<u8, kLedsPerSlot> leds{};
    leds[0] = 3;
    bridge.emulator().sendLeds(0, leds);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return b->ledRevision() > ledBefore; }));
    CHECK(b->synthRevision() == synthBefore);
    CHECK(b->flashRevision() == flashBefore);
    CHECK(b->slotSnapshotRevision(0) == slot0SnapBefore);
    CHECK(b->slotMutationRevision(0) == slot0MutBefore);

    // Concurrent LED traffic alongside a remote patch upload + param edit still advances slot revisions cleanly.
    Patch p = Patch::makeDefault();
    const u8 osc = edit::addModule(p, Location::Va, 7, 0, 0);
    a->sendPatch(1, p, "LiveSync");
    leds[1] = 2;
    bridge.emulator().sendLeds(1, leds);
    const auto slot1SnapBefore = b->slotSnapshotRevision(1);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] {
        return b->slotSnapshotRevision(1) > slot1SnapBefore && b->state().slots[1].name == "LiveSync";
    }));
    CHECK(b->state().slots[1].patch.va.find(osc) != nullptr);

    const auto slot1MutBefore = b->slotMutationRevision(1);
    a->setParam(1, Location::Va, osc, 0, 77, 0);
    leds[2] = 1;
    bridge.emulator().sendLeds(1, leds);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return b->slotMutationRevision(1) > slot1MutBefore; }));
    CHECK(b->state().slots[1].patch.va.find(osc)->params[0][0] == 77);

    // Live OS PanelState (67 LEDs + 8x15 knob rings + 5x2 LCD displays) syncs without bumping synth/flash/slot revisions.
    const auto synthBeforePanel = b->synthRevision();
    const auto flashBeforePanel = b->flashRevision();
    const auto slot0BeforePanel = b->slotSnapshotRevision(0);
    const auto ledBeforePanel = b->ledRevision();
    PanelMirrorState ps;
    ps.valid = true;
    ps.setLed(5, true);  // Patch
    ps.setLed(14, true); // FocusA
    ps.setLed(25, true); // KnobUpper1
    ps.setLed(64, true); // ModWheel
    ps.ringMasks[0] = 0x0080; // center dot (segment 7)
    ps.hasDisplays = true;
    ps.displayLines[0] = {"A:EmuLivePatch  ", "Var 1  Pg A1    "};
    bridge.server.setPanelState(ps);
    REQUIRE(bridge.run({a.get(), b.get()}, [&] { return b->ledRevision() > ledBeforePanel && b->panelState().valid; }));
    CHECK(b->panelState() == ps);
    CHECK(b->synthRevision() == synthBeforePanel);
    CHECK(b->flashRevision() == flashBeforePanel);
    CHECK(b->slotSnapshotRevision(0) == slot0BeforePanel);
}
