#include "NetworkShareController.h"

#include "EmulatedSoundEngine.h"
#include "SynthSync.h"

#include "g2/bridge/bridge_link.hpp"
#include "g2/bridge/server.hpp"
#include "g2emu/transport.hpp"

#include <juce_events/juce_events.h>

#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#ifdef __APPLE__
#include <arpa/inet.h>
#include <dns_sd.h>
#endif

namespace {

std::string randomHexToken()
{
    std::random_device rd;
    std::mt19937_64 gen(rd());
    const auto a = gen();
    const auto b = gen();
    char buf[33];
    std::snprintf(buf, sizeof buf, "%016llx%016llx",
                  static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
    return buf;
}

} // namespace

struct NetworkShareController::Bridge final : private juce::Timer {
    g2::bridge::BridgeServer server;
#ifdef __APPLE__
    DNSServiceRef bonjourRef = nullptr;
#endif

    Bridge(std::unique_ptr<g2::proto::LocalLink> link, g2::bridge::BridgeServer::Options opts)
        : server(std::move(link), std::move(opts))
    {
    }

    bool start(std::string* error = nullptr)
    {
        if (!server.start(error))
            return false;
#ifdef __APPLE__
        // Advertise _g2bridge._tcp over Bonjour so G2Tablet discovers this desktop host (T-32).
        std::vector<std::uint8_t> txt;
        auto addTxt = [&](const char* kv) {
            const auto len = static_cast<std::uint8_t>(std::strlen(kv));
            txt.push_back(len);
            txt.insert(txt.end(), kv, kv + len);
        };
        const std::string protoRec = "proto=" + std::to_string(g2::bridge::kProtocolVersion);
        addTxt(protoRec.c_str());
        addTxt("device=G2-extended");
        addTxt("pin=required");
        DNSServiceRegister(&bonjourRef, 0, 0, "G2-extended Emulated G2", "_g2bridge._tcp",
                           nullptr, nullptr, htons(server.tcpPort()),
                           static_cast<std::uint16_t>(txt.size()), txt.data(), nullptr, nullptr);
#endif
        startTimerHz(100);
        return true;
    }

    ~Bridge() override
    {
        stopTimer();
#ifdef __APPLE__
        if (bonjourRef != nullptr) {
            DNSServiceRefDeallocate(bonjourRef);
            bonjourRef = nullptr;
        }
#endif
    }

private:
    void timerCallback() override { server.pump(0); }
};

NetworkShareController::NetworkShareController() = default;
NetworkShareController::~NetworkShareController() = default;

std::uint16_t NetworkShareController::port() const
{
    return bridge_ ? bridge_->server.tcpPort() : 0;
}

juce::String NetworkShareController::pin() const
{
    return bridge_ ? juce::String(bridge_->server.authToken()) : juce::String{};
}

void NetworkShareController::detach()
{
    bridge_.reset();
}

void NetworkShareController::setPanelWheels(const g2::proto::PanelWheels& wheels)
{
    if (bridge_)
        bridge_->server.setPanelWheels(wheels);
}

bool NetworkShareController::attach(EmulatedSoundEngine& engine, g2ui::SynthSync& synth,
                                    const g2::proto::PanelWheels& initialWheels, AnalogCallback onAnalog,
                                    juce::String* error)
{
    synth.disconnect();
    bridge_.reset();
    if (enabled_) {
        const std::string adminToken = randomHexToken();
        g2::bridge::BridgeServer::Options opts;
        opts.socketPath.clear();
        opts.tcpListen = true;
        opts.tcpHost = "0.0.0.0"; // explicitly opted in via "Share on Network"
        opts.tcpPort = g2::bridge::kDefaultTcpPort;
        opts.requireTcpAuth = true;
        opts.adminToken = adminToken;
        opts.allowTcpDestructiveOps = false;
        opts.stay = true;
        auto next = std::make_unique<Bridge>(g2emu::emulatedG2Link(engine.machine()), opts);
        std::string bindError;
        if (next->start(&bindError)) {
            next->server.setPanelWheels(initialWheels);
            next->server.setPanelAnalogHandler(std::move(onAnalog));
            const auto listenPort = next->server.tcpPort();
            bridge_ = std::move(next);
            g2::bridge::BridgeLink::Options linkOpts;
            linkOpts.socketPath.clear();
            linkOpts.tcpHost = "127.0.0.1";
            linkOpts.tcpPort = listenPort;
            linkOpts.authToken = adminToken;
            linkOpts.reconnectMs = 100;
            synth.connectEmulated(std::make_unique<g2::bridge::BridgeLink>(linkOpts));
            return true;
        }
        enabled_ = false;
        if (error != nullptr)
            *error = bindError.empty() ? juce::String("Could not bind TCP port 17620") : juce::String(bindError);
        synth.connectEmulated(g2emu::emulatedG2Link(engine.machine()));
        return false;
    }
    synth.connectEmulated(g2emu::emulatedG2Link(engine.machine()));
    return true;
}
