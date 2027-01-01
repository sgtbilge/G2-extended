#include "g2/bridge/server.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

namespace g2::bridge {

using namespace g2::proto;

namespace {

bool constantTimeEquals(const std::string& a, const std::string& b)
{
    if (a.size() != b.size())
        return false;
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

std::string generatePin()
{
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<int> dist(0, 999999);
    char buf[8];
    std::snprintf(buf, sizeof buf, "%06d", dist(gen));
    return buf;
}

} // namespace

BridgeServer::BridgeServer(std::unique_ptr<LocalLink> link, Options options)
    : link_(std::move(link)), options_(std::move(options)), clock_(options_.clock ? options_.clock : &steadyClock_),
      idleSinceMs_(clock_->nowMs())
{
    link_->client().setObserver(this);
    link_->setListener(this);
}

BridgeServer::~BridgeServer()
{
    link_->client().setObserver(nullptr);
    link_->setListener(nullptr);
}

bool BridgeServer::start(std::string* error)
{
    if (!options_.socketPath.empty()) {
        listener_ = Socket::listen(options_.socketPath, error);
        if (!listener_.valid())
            return false;
    }
    if (options_.tcpListen) {
        if (options_.requireTcpAuth && options_.authToken.empty())
            options_.authToken = generatePin();
        tcpListener_ = Socket::listenTcp(options_.tcpHost, options_.tcpPort, error);
        if (!tcpListener_.valid()) {
            listener_.close();
            return false;
        }
    }
    if (!listener_.valid() && !tcpListener_.valid()) {
        if (error)
            *error = "no listener configured";
        return false;
    }
    idleSinceMs_ = nowMs();
    return true;
}

bool BridgeServer::shouldExit() const
{
    if (options_.stay || !clients_.empty())
        return false;
    const auto now = nowMs();
    return now >= idleSinceMs_ && (now - idleSinceMs_) >= static_cast<std::uint64_t>((std::max)(0, options_.idleExitMs));
}

void BridgeServer::pump(int waitMs)
{
    std::vector<SocketHandle> sockets;
    if (listener_.valid())
        sockets.push_back(listener_.handle());
    if (tcpListener_.valid())
        sockets.push_back(tcpListener_.handle());
    for (const auto& c : clients_)
        sockets.push_back(c->socket.handle());
    waitReadable(sockets, waitMs);

    acceptAll();
    readAll();
    try {
        link_->tick();
    } catch (const std::exception&) {
        // Last-resort containment: never let an internal protocol exception terminate the host/bridge.
    }

    const auto now = nowMs();
    for (auto& c : clients_) {
        if (c->dead)
            continue;
        if (!c->hello) {
            if (options_.helloTimeoutMs > 0 && now >= c->sinceMs
                && now - c->sinceMs > static_cast<std::uint64_t>(options_.helloTimeoutMs))
                c->dead = true; // not an editor
            continue;
        }
        if (options_.clientTimeoutMs > 0 && now >= c->lastRecvMs
            && now - c->lastRecvMs >= static_cast<std::uint64_t>(options_.clientTimeoutMs)) {
            c->dead = true; // silent/sleeping peer timed out
            continue;
        }
        if (options_.pingIntervalMs > 0 && now >= c->lastRecvMs
            && now - c->lastRecvMs >= static_cast<std::uint64_t>(options_.pingIntervalMs)
            && now >= c->lastPingMs
            && now - c->lastPingMs >= static_cast<std::uint64_t>(options_.pingIntervalMs)) {
            send(*c, Writer(MessageType::Ping).finish());
            c->lastPingMs = now;
        }
    }

    flushAll();

    bool releasedAny = false;
    for (auto& c : clients_) {
        if (c->dead) {
            cleanupClient(*c);
            releasedAny = true;
        }
    }
    const auto before = clients_.size();
    std::erase_if(clients_, [](const auto& c) { return c->dead; });
    if (releasedAny) {
        try {
            link_->tick();
        } catch (const std::exception&) {
        }
    }
    if (before > 0 && clients_.empty())
        idleSinceMs_ = nowMs();
}

void BridgeServer::cleanupClient(Editor& c)
{
    for (int note = 0; note < 128; ++note) {
        if (!c.heldNotes[static_cast<std::size_t>(note)])
            continue;
        c.heldNotes[static_cast<std::size_t>(note)] = false;
        bool stillHeld = false;
        for (const auto& other : clients_) {
            if (other->id != c.id && !other->dead && other->heldNotes[static_cast<std::size_t>(note)]) {
                stillHeld = true;
                break;
            }
        }
        if (!stillHeld)
            link_->playNote(static_cast<u8>(note), false);
    }
    if (c.pitchStickMoved) {
        c.pitchStickMoved = false;
        bool stillMoved = false;
        for (const auto& other : clients_) {
            if (other->id != c.id && !other->dead && other->pitchStickMoved) {
                stillMoved = true;
                break;
            }
        }
        if (!stillMoved && panelAnalogHandler_)
            panelAnalogHandler_(PanelAnalogControl::PitchStick, 0.5f);
    }
}

void BridgeServer::acceptAll()
{
    auto drain = [this](Socket& sock) {
        if (!sock.valid())
            return;
        for (;;) {
            Socket s = sock.accept();
            if (!s.valid())
                return;
            if (options_.maxClients > 0 && clients_.size() >= options_.maxClients) {
                const auto refuse = Writer(MessageType::Welcome)
                                        .u16(kProtocolVersion)
                                        .u32(0)
                                        .u8(static_cast<u8>(RefuseReason::ServerFull))
                                        .finish();
                s.write(refuse);
                s.close();
                continue;
            }
            const auto now = nowMs();
            auto c = std::make_unique<Editor>();
            c->id = nextId_++;
            c->isTcp = s.isTcp();
            c->isAdmin = !c->isTcp; // local Unix socket clients are trusted
            c->socket = std::move(s);
            c->sinceMs = now;
            c->lastRecvMs = now;
            c->lastPingMs = now;
            clients_.push_back(std::move(c));
        }
    };
    drain(listener_);
    drain(tcpListener_);
}

void BridgeServer::readAll()
{
    std::array<std::uint8_t, 64 * 1024> buffer;
    for (std::size_t i = 0; i < clients_.size(); ++i) {
        auto& c = *clients_[i];
        bool peerClosed = false;
        for (int reads = 0; reads < 64 && !c.dead && !peerClosed; ++reads) {
            const long n = c.socket.read(buffer);
            if (n < 0) {
                peerClosed = true;
                break;
            }
            if (n == 0)
                break;
            c.lastRecvMs = nowMs();
            c.in.append({buffer.data(), static_cast<std::size_t>(n)});
            if (c.in.corrupt())
                break;
        }
        // Drain every complete message already buffered BEFORE honouring EOF
        // so commands sent right before closing (e.g. note-off, store) are not lost (X-15).
        while (!c.dead) {
            auto m = c.in.next();
            if (!m)
                break;
            try {
                handle(c, *m);
            } catch (const std::exception& e) {
                sendOpFailed(c, originOp_, e.what());
                origin_ = 0;
            }
        }
        if (peerClosed || c.in.corrupt())
            c.dead = true;
    }
}

void BridgeServer::flushAll()
{
    for (auto& c : clients_) {
        if (c->dead)
            continue;
        while (c->outPos < c->out.size()) {
            const long n = c->socket.write({c->out.data() + c->outPos, c->out.size() - c->outPos});
            if (n < 0) {
                c->dead = true;
                break;
            }
            if (n == 0)
                break;
            c->outPos += static_cast<std::size_t>(n);
        }
        if (c->outPos == c->out.size()) {
            c->out.clear();
            c->outPos = 0;
        } else if (c->outPos > (1u << 20)) {
            c->out.erase(c->out.begin(), c->out.begin() + static_cast<std::ptrdiff_t>(c->outPos));
            c->outPos = 0;
        }
        if (c->out.size() - c->outPos > options_.maxBacklog)
            c->dead = true; // not reading: let it go
    }
}

void BridgeServer::send(Editor& c, std::vector<std::uint8_t> message)
{
    if (c.dead)
        return;
    c.out.insert(c.out.end(), message.begin(), message.end());
}

void BridgeServer::sendOpFailed(Editor& c, Op op, const std::string& reason)
{
    send(c, Writer(MessageType::OpFailed).u8(static_cast<u8>(op)).string(reason).finish());
}

void BridgeServer::broadcast(const std::vector<std::uint8_t>& message, std::uint32_t except)
{
    for (auto& c : clients_)
        if (c->hello && !c->dead && c->id != except)
            c->out.insert(c->out.end(), message.begin(), message.end());
}

// ---- Requests ------------------------------------------------------------------

void BridgeServer::handle(Editor& c, const MessageBuffer::Message& m)
{
    Reader r(m.payload);
    switch (m.type) {
    case MessageType::Hello: {
        char magic[4];
        for (char& ch : magic)
            ch = static_cast<char>(r.u8());
        const auto version = r.u16();
        if (r.failed() || std::memcmp(magic, "G2BR", 4) != 0 || version != kProtocolVersion) {
            // One attempt to tell the editor our version (client id 0: refused).
            const auto welcome = Writer(MessageType::Welcome)
                                     .u16(kProtocolVersion)
                                     .u32(0)
                                     .u8(static_cast<u8>(RefuseReason::VersionMismatch))
                                     .finish();
            c.socket.write(welcome);
            c.dead = true;
            return;
        }
        const std::string token = r.string(); // optional on local Unix; required on TCP when requireTcpAuth
        if (c.isTcp) {
            const bool matchedAdmin = !options_.adminToken.empty() && constantTimeEquals(token, options_.adminToken);
            const bool matchedAuth = !options_.authToken.empty() && constantTimeEquals(token, options_.authToken);
            if (options_.requireTcpAuth && !matchedAdmin && !matchedAuth) {
                const auto welcome = Writer(MessageType::Welcome)
                                         .u16(kProtocolVersion)
                                         .u32(0)
                                         .u8(static_cast<u8>(RefuseReason::AuthFailed))
                                         .finish();
                c.socket.write(welcome);
                c.dead = true;
                return;
            }
            if (matchedAdmin)
                c.isAdmin = true;
        }
        c.hello = true;
        c.in.setMaxMessage(kMaxMessage);
        c.lastRecvMs = nowMs();
        c.lastPingMs = c.lastRecvMs;
        send(c, Writer(MessageType::Welcome)
                    .u16(kProtocolVersion)
                    .u32(c.id)
                    .u8(static_cast<u8>(RefuseReason::None))
                    .finish());
        sendSnapshot(c);
        send(c, statusMessage());
        if (panelWheels_.valid)
            send(c, panelAnalogMessage());
        if (panelState_.valid)
            send(c, panelStateMessage());
        return;
    }
    case MessageType::Pong:
        return; // lastRecvMs already updated in readAll()
    case MessageType::Op:
        if (!c.hello) {
            c.dead = true;
            return;
        }
        execute(c, r);
        return;
    default:
        return; // unknown: ignored
    }
}

void BridgeServer::execute(Editor& c, Reader& r)
{
    origin_ = c.id;
    const auto op = static_cast<Op>(r.u8());
    originOp_ = op;
    auto& l = *link_;
    const auto loc = [](u8 v) { return static_cast<Location>(v); };
    const auto requireWriteAllowed = [&]() -> bool {
        if (c.isTcp && !c.isAdmin && !options_.allowTcpDestructiveOps) {
            sendOpFailed(c, op, "Flash and synth settings writes are disabled for remote TCP clients");
            return false;
        }
        return true;
    };
    switch (op) {
    case Op::Restart: l.restart(); break;
    case Op::Resync: l.resync(); break;
    case Op::ResyncSlot: l.resyncSlot(r.u8()); break;
    case Op::SendPatch: {
        const int slot = r.u8();
        const auto bytes = r.bytes();
        const auto name = r.string();
        if (!r.failed()) {
            try {
                l.sendPatch(slot, loadPatch(bytes), name);
            } catch (const std::exception& e) {
                sendOpFailed(c, op, e.what());
            }
        }
        break;
    }
    case Op::SendPerformance: {
        const auto bytes = r.bytes();
        const auto name = r.string();
        const auto mode = r.u8(); // 0 off, 1 on, 2 as it is
        const std::optional<bool> performanceMode = mode < 2 ? std::optional<bool>(mode == 1) : std::nullopt;
        if (!r.failed()) {
            try {
                l.sendPerformance(loadPerformance(bytes), name, performanceMode);
            } catch (const std::exception& e) {
                sendOpFailed(c, op, e.what());
            }
        }
        break;
    }
    case Op::SetParam: {
        const int slot = r.u8();
        const auto location = r.u8(), module = r.u8(), param = r.u8(), value = r.u8(), variation = r.u8();
        if (!r.failed())
            l.setParam(slot, loc(location), module, param, value, variation);
        break;
    }
    case Op::SelectParam: {
        const int slot = r.u8();
        const auto location = r.u8(), module = r.u8(), param = r.u8();
        if (!r.failed())
            l.selectParam(slot, loc(location), module, param);
        break;
    }
    case Op::SetMorph: {
        const int slot = r.u8();
        const auto location = r.u8(), module = r.u8(), param = r.u8(), group = r.u8();
        const auto range = static_cast<std::int16_t>(r.u16());
        const auto variation = r.u8();
        const bool dragging = r.u8() != 0;
        if (!r.failed())
            l.setMorph(slot, loc(location), module, param, group, range, variation, dragging);
        break;
    }
    case Op::SelectVariation: {
        const int slot = r.u8();
        const auto v = r.u8();
        if (!r.failed())
            l.selectVariation(slot, v);
        break;
    }
    case Op::CopyVariation: {
        const int slot = r.u8();
        const auto from = r.u8(), to = r.u8();
        if (!r.failed())
            l.copyVariation(slot, from, to);
        break;
    }
    case Op::SetMode: {
        const int slot = r.u8();
        const auto location = r.u8(), module = r.u8(), mode = r.u8(), value = r.u8();
        if (!r.failed())
            l.setMode(slot, loc(location), module, mode, value);
        break;
    }
    case Op::AssignKnob: {
        const int slot = r.u8();
        const int knob = r.u16();
        const auto location = r.u8(), module = r.u8(), param = r.u8();
        if (!r.failed())
            l.assignKnob(slot, knob, loc(location), module, param);
        break;
    }
    case Op::DeassignKnob: {
        const int slot = r.u8();
        const int knob = r.u16();
        if (!r.failed())
            l.deassignKnob(slot, knob);
        break;
    }
    case Op::AssignMidiCc: {
        const int slot = r.u8();
        const auto cc = r.u8(), location = r.u8(), module = r.u8(), param = r.u8();
        if (!r.failed())
            l.assignMidiCc(slot, cc, loc(location), module, param);
        break;
    }
    case Op::DeassignMidiCc: {
        const int slot = r.u8();
        const auto cc = r.u8();
        if (!r.failed())
            l.deassignMidiCc(slot, cc);
        break;
    }
    case Op::SelectSlot: {
        const int slot = r.u8();
        if (!r.failed())
            l.selectSlot(slot);
        break;
    }
    case Op::LoadFromFlash:
    case Op::StoreToFlash:
    case Op::StoreToFlashBulk: {
        const int slot = r.u8();
        const auto bank = r.u8(), prog = r.u8();
        if (!r.failed()) {
            if (op == Op::LoadFromFlash) {
                l.loadFromFlash(slot, bank, prog);
            } else if (requireWriteAllowed()) {
                if (slot < 0 || slot > kSlotSynth) {
                    sendOpFailed(c, op, "Invalid flash store slot");
                } else if (!l.connected()) {
                    sendOpFailed(c, op, "Synth not connected");
                } else {
                    flashOrigins_.push_back({c.id, op});
                    if (op == Op::StoreToFlashBulk)
                        l.storeToFlashBulk(slot, bank, prog);
                    else
                        l.storeToFlash(slot, bank, prog);
                }
            }
        }
        break;
    }
    case Op::RefreshFlashNames:
        l.refreshFlashNames();
        break;
    case Op::SetSynthSettings: {
        const auto m = r.molecule();
        if (const auto* d = m ? std::get_if<SynthData>(&*m) : nullptr; d && !r.failed()) {
            if (requireWriteAllowed())
                l.setSynthSettings(d->settings);
        }
        break;
    }
    case Op::PlayNote: {
        const auto note = r.u8();
        const bool on = r.u8() != 0;
        if (!r.failed()) {
            c.heldNotes[static_cast<std::size_t>(note & 0x7Fu)] = on;
            l.playNote(note, on);
        }
        break;
    }
    case Op::DeleteFromFlash: {
        const auto type = r.u8(), bank = r.u8(), prog = r.u8();
        if (!r.failed() && requireWriteAllowed()) {
            if (type > 1) {
                sendOpFailed(c, op, "Invalid flash delete type");
            } else if (!l.connected()) {
                sendOpFailed(c, op, "Synth not connected");
            } else {
                flashOrigins_.push_back({c.id, Op::DeleteFromFlash});
                l.deleteFromFlash(type, bank, prog);
            }
        }
        break;
    }
    case Op::DeleteFlashBank: {
        const auto type = r.u8(), bank = r.u8();
        if (!r.failed() && requireWriteAllowed()) {
            if (type > 1) {
                sendOpFailed(c, op, "Invalid flash delete bank type");
            } else if (!l.connected()) {
                sendOpFailed(c, op, "Synth not connected");
            } else {
                flashOrigins_.push_back({c.id, Op::DeleteFlashBank});
                l.deleteFlashBank(type, bank);
            }
        }
        break;
    }
    case Op::DumpOne:
        l.dumpOne();
        break;
    case Op::Edit: {
        const int slot = r.u8();
        const auto bytes = r.bytes();
        if (!r.failed()) {
            if (bytes.size() > kMaxEditBody) {
                sendOpFailed(c, op, "Edit payload exceeds size limit");
            } else {
                try {
                    l.edit(slot, decode(bytes));
                } catch (const std::exception& e) {
                    sendOpFailed(c, op, e.what());
                }
            }
        }
        break;
    }
    case Op::SetPanelAnalog: {
        const u8 rawCtrl = r.u8();
        const auto raw = r.u16();
        if (!r.failed() && isValidPanelAnalogControl(rawCtrl) && panelAnalogHandler_) {
            const auto ctrl = static_cast<PanelAnalogControl>(rawCtrl);
            const float val = std::clamp(static_cast<float>(raw) / 65535.0f, 0.0f, 1.0f);
            if (ctrl == PanelAnalogControl::PitchStick)
                c.pitchStickMoved = std::abs(val - 0.5f) > 0.001f;
            panelAnalogHandler_(ctrl, val);
        }
        break;
    }
    default:
        break; // unknown: ignored
    }
    origin_ = 0;
}

// ---- State to the editors ------------------------------------------------------

std::vector<std::uint8_t> BridgeServer::statusMessage() const
{
    return Writer(MessageType::Status)
        .u8(static_cast<u8>(link_->status()))
        .u8(link_->synced() ? 1 : 0)
        .string(link_->statusLine())
        .finish();
}

std::vector<std::uint8_t> BridgeServer::panelAnalogMessage() const
{
    auto enc = [](float v) -> std::uint16_t {
        return static_cast<std::uint16_t>(
            std::clamp(static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 65535.0f)), 0, 65535));
    };
    return Writer(MessageType::PanelAnalog)
        .u8(panelWheels_.valid ? 1 : 0)
        .u16(enc(panelWheels_.modWheel))
        .u16(enc(panelWheels_.globalWheel1))
        .u16(enc(panelWheels_.globalWheel2))
        .u16(enc(panelWheels_.pitchStick))
        .finish();
}

void BridgeServer::setPanelWheels(const PanelWheels& wheels)
{
    panelWheels_.valid = wheels.valid;
    panelWheels_.modWheel = std::clamp(wheels.modWheel, 0.0f, 1.0f);
    panelWheels_.globalWheel1 = std::clamp(wheels.globalWheel1, 0.0f, 1.0f);
    panelWheels_.globalWheel2 = std::clamp(wheels.globalWheel2, 0.0f, 1.0f);
    panelWheels_.pitchStick = std::clamp(wheels.pitchStick, 0.0f, 1.0f);
    broadcast(panelAnalogMessage());
}

std::vector<std::uint8_t> BridgeServer::panelStateMessage() const
{
    Writer w(MessageType::PanelState);
    w.u8(panelState_.valid ? 1 : 0);
    w.u64(panelState_.ledMaskLo);
    w.u64(panelState_.ledMaskHi);
    for (const auto mask : panelState_.ringMasks)
        w.u16(mask);
    w.u8(panelState_.hasDisplays ? 1 : 0);
    if (panelState_.hasDisplays) {
        for (const auto& disp : panelState_.displayLines) {
            w.string(disp[0]);
            w.string(disp[1]);
        }
    }
    return w.finish();
}

void BridgeServer::setPanelState(const PanelMirrorState& state)
{
    if (panelState_ == state)
        return;
    panelState_ = state;
    broadcast(panelStateMessage());
}

void BridgeServer::sendSnapshot(Editor& c)
{
    const auto& s = link_->state();
    send(c, synthSnapshot(s));
    for (int slot = 0; slot < kSlots; ++slot)
        send(c, slotSnapshot(s, slot));
}

void BridgeServer::broadcastSnapshot()
{
    const auto& s = link_->state();
    broadcast(synthSnapshot(s));
    for (int slot = 0; slot < kSlots; ++slot)
        broadcast(slotSnapshot(s, slot));
}

std::vector<std::uint8_t> BridgeServer::eventMessage(EventKind kind, int slot, u8 value, const Molecule* molecule) const
{
    Writer w(MessageType::Event);
    w.u8(static_cast<u8>(kind)).u8(static_cast<u8>(slot)).u8(value);
    if (molecule)
        w.molecule(*molecule);
    else
        w.bytes({});
    return w.finish();
}

void BridgeServer::editEvents(u8 target, const Molecule& m)
{
    // What the other editors' listeners would hear had the edit come from
    // the synth's panel.
    if (target >= kSlots) {
        const bool settings = std::holds_alternative<SynthData>(m);
        broadcast(eventMessage(settings ? EventKind::SynthChanged : EventKind::PerformanceChanged, kSlotSynth), origin_);
        return;
    }
    if (std::holds_alternative<ParamChange>(m))
        broadcast(eventMessage(EventKind::ParamChanged, target, 0, &m), origin_);
    else if (std::holds_alternative<MorphChange>(m))
        broadcast(eventMessage(EventKind::MorphChanged, target, 0, &m), origin_);
    else if (const auto* v = std::get_if<VariationSelect>(&m))
        broadcast(eventMessage(EventKind::VariationChanged, target, v->variation), origin_);
    else if (std::holds_alternative<ParamFocus>(m))
        broadcast(eventMessage(EventKind::ParamFocused, target, 0, &m), origin_);
    else
        broadcast(eventMessage(EventKind::PatchEdited, target, 0, &m), origin_);
}

// Client::Observer

void BridgeServer::applied(u8 target, const Molecule& m)
{
    broadcast(Writer(MessageType::Applied).u8(target).molecule(m).finish());
    if (origin_ != 0)
        editEvents(target, m);
}

void BridgeServer::slotReplaced(int slot)
{
    broadcast(slotSnapshot(link_->state(), slot));
    if (origin_ != 0)
        broadcast(eventMessage(EventKind::SlotChanged, slot), origin_);
}

void BridgeServer::stateReplaced()
{
    broadcastSnapshot();
    if (origin_ != 0) {
        broadcast(eventMessage(EventKind::PerformanceChanged, kSlotSynth), origin_);
        for (int slot = 0; slot < kSlots; ++slot)
            broadcast(eventMessage(EventKind::SlotChanged, slot), origin_);
    }
}

// Client::Listener: synth-initiated news, to every editor.

void BridgeServer::statusChanged(Status s)
{
    if (s != Status::Connected)
        flashOrigins_.clear(); // flash ops in flight are dropped with the connection
    broadcast(statusMessage());
}
void BridgeServer::synced()
{
    broadcastSnapshot();
    broadcast(statusMessage());
    if (panelWheels_.valid)
        broadcast(panelAnalogMessage());
    if (panelState_.valid)
        broadcast(panelStateMessage());
}
void BridgeServer::slotChanged(int slot) { broadcast(eventMessage(EventKind::SlotChanged, slot)); }
void BridgeServer::synthChanged() { broadcast(eventMessage(EventKind::SynthChanged, kSlotSynth)); }
void BridgeServer::performanceChanged() { broadcast(eventMessage(EventKind::PerformanceChanged, kSlotSynth)); }

void BridgeServer::flashNamesChanged(u8 type)
{
    broadcast(eventMessage(EventKind::FlashNamesChanged, kSlotSynth, type));
}

void BridgeServer::paramChanged(int slot, const ParamChange& p)
{
    const Molecule m = p;
    broadcast(eventMessage(EventKind::ParamChanged, slot, 0, &m));
}

void BridgeServer::morphChanged(int slot, const MorphChange& mc)
{
    const Molecule m = mc;
    broadcast(eventMessage(EventKind::MorphChanged, slot, 0, &m));
}

void BridgeServer::variationChanged(int slot, u8 variation)
{
    broadcast(eventMessage(EventKind::VariationChanged, slot, variation));
}

void BridgeServer::paramFocused(int slot, const ParamFocus& f)
{
    const Molecule m = f;
    broadcast(eventMessage(EventKind::ParamFocused, slot, 0, &m));
}

void BridgeServer::patchEdited(int slot, const Molecule& m) { broadcast(eventMessage(EventKind::PatchEdited, slot, 0, &m)); }
void BridgeServer::ledsChanged(int slot) { broadcast(eventMessage(EventKind::LedsChanged, slot)); }

void BridgeServer::midiLearned(const MidiLearn& l)
{
    const Molecule m = l;
    broadcast(eventMessage(EventKind::MidiLearned, kSlotSynth, 0, &m));
}

void BridgeServer::error(u8 code) { broadcast(eventMessage(EventKind::Error, kSlotSynth, code)); }

void BridgeServer::opFailed(const std::string& reason)
{
    if (origin_ != 0) {
        for (auto& c : clients_)
            if (c->id == origin_ && c->hello && !c->dead)
                sendOpFailed(*c, originOp_, reason);
        return;
    }
    broadcast(Writer(MessageType::OpFailed).u8(static_cast<u8>(originOp_)).string(reason).finish());
}

void BridgeServer::flashResult(const FlashResult& r)
{
    const Molecule m = r;
    if (flashOrigins_.empty()) {
        broadcast(eventMessage(EventKind::FlashResult, kSlotSynth, 0, &m));
        return;
    }
    const auto origin = flashOrigins_.front();
    flashOrigins_.pop_front();
    for (auto& c : clients_)
        if (c->id == origin.clientId && c->hello && !c->dead)
            send(*c, eventMessage(EventKind::FlashResult, kSlotSynth, static_cast<u8>(origin.op), &m));
}

} // namespace g2::bridge
