#include "PluginProcessor.h"

#include "EmulatorFollow.h"

#include <algorithm>
#include <cstdio>
#include <random>
#include <utility>
#include "AudioIo.h"
#include "ModulePainter.h"
#include "PluginEditor.h"
#include "Skin.h"

#if G2FRESH_EMULATOR
#include "EmulatedMachine.h"
#include "EmulatedSoundEngine.h"
#include "G2BenchData.h"
#include "g2/bridge/bridge_link.hpp"
#include "g2/bridge/server.hpp"
#include "g2emu/speedtest.hpp"
#include "g2emu/transport.hpp"
#ifdef __APPLE__
#include <arpa/inet.h>
#include <dns_sd.h>
#endif
#endif

// The state stored in the host project (and by the stand-alone app between
// sessions): the patch or performance as a .pch2/.prf2, its name and file.
// Reuses projectState_'s cached base64 flash encoding so edits and wheel drags
// do not re-encode up to 8 MB of flash on every change (X-41).
std::vector<std::uint8_t> G2EditorProcessor::encodeState() const
{
    const auto& doc = document_;
    projectState_.version = g2io::ProjectState::kCurrentVersion;
    projectState_.name = doc.name();
    projectState_.file = doc.file().getFullPathName();
    projectState_.edited = doc.isDirty();
    projectState_.convertedFrom = doc.convertedFrom();
    projectState_.patchBytes = doc.saveBytes();
    projectState_.layout = doc.layoutJson();
    projectState_.midiOut = midiOut_.deviceIdentifier();
    projectState_.midiOutName = midiOut_.deviceName();
    projectState_.midiChannel = midiOut_.channel();
    projectState_.emulated = emulatorWanted_;
    projectState_.hostClock = hostClockOn_.load();
    projectState_.masterLevel = static_cast<double>(masterLevel_.load());
    projectState_.mixOut34 = mixOut34_.load();
    projectState_.micInput = micInput_.load();
    projectState_.micLevel = static_cast<double>(micLevel_.load());
    projectState_.modWheel = static_cast<double>(modWheel_.load());
    projectState_.globalWheel1 = static_cast<double>(globalWheel1_.load());
    projectState_.globalWheel2 = static_cast<double>(globalWheel2_.load());
    return projectState_.encode();
}

// The G2's jacks as buses (AudioIo.h). In a host: In 1/2 and Out 1/2, and a second stereo pair each way, if routed.
// The stand-alone app plays an audio device: its inputs 1-4 are IN 1-4, its outputs Out 1/2.
juce::AudioProcessor::BusesProperties G2EditorProcessor::buses()
{
    using Set = juce::AudioChannelSet;
    if (juce::PluginHostType::getPluginLoadedAs() == wrapperType_Standalone)
        return BusesProperties().withInput("In 1-4", Set::discreteChannels(4), true).withOutput("Out 1/2", Set::stereo(), true);
    return BusesProperties()
        .withInput("In 1/2", Set::stereo(), true)
        .withInput("In 3/4", Set::stereo(), false)
        .withOutput("Out 1/2", Set::stereo(), true)
        .withOutput("Out 3/4", Set::stereo(), false);
}

namespace {

// A bus's channels for g2io::layoutSupported: mono, stereo or off; for an input also plain channels (the
// stand-alone app's device inputs, which JUCE's player may also name by a surround format of that size).
int channelsOf(const juce::AudioChannelSet& set, bool input)
{
    if (set.isDisabled())
        return 0;
    if (set == juce::AudioChannelSet::mono())
        return 1;
    if (set == juce::AudioChannelSet::stereo())
        return 2;
    const int n = set.size();
    return input && (set == juce::AudioChannelSet::discreteChannels(n) || set == juce::AudioChannelSet::canonicalChannelSet(n)) ? n : -1;
}

} // namespace

G2EditorProcessor::G2EditorProcessor() : AudioProcessor(buses())
{
    g2ui::registerGuiLedSpecProvider();
    g2ui::SynthSync::setUsbLogStore(
        [] { return g2ui::userSettings().getBoolValue("fullUsbLog", false); },
        [](bool on) { g2ui::userSettings().setValue("fullUsbLog", on); });
    auto& us = g2ui::userSettings();
    modWheel_ = std::clamp(static_cast<float>(us.getDoubleValue("wheelMod", 0.5)), 0.0f, 1.0f);
    globalWheel1_ = std::clamp(static_cast<float>(us.getDoubleValue("wheelGlobal1", 0.5)), 0.0f, 1.0f);
    globalWheel2_ = std::clamp(static_cast<float>(us.getDoubleValue("wheelGlobal2", 0.5)), 0.0f, 1.0f);
    stateBytes_ = encodeState();
    document_.addChangeListener(this);
    automation_ = std::make_unique<AutomationBank>(*this, document_);
    midiOut_.onChange = [this] {
        updateUsbNoteBridge();
        refreshState();
    };
    synth_.onBeforeTick = [this] { drainUsbMidi(); };
    synth_.addChangeListener(this);
#if G2FRESH_EMULATOR
    // A new instance plays the emulated G2 at once; a project's instance once its state is in (setStateInformation
    // comes right after the constructor, before this runs).
    juce::MessageManager::callAsync([this, alive = std::weak_ptr<int>(alive_)] {
        if (alive.lock())
            autoStartEmulator();
    });
    startTimer(1000);
#endif
}

G2EditorProcessor::~G2EditorProcessor()
{
    stopTimer();
    stateRefreshTimer_.stopTimer();
    flushStateIfDirty();
    usbNoteBridgeActive_.store(false, std::memory_order_release);
    synth_.onBeforeTick = nullptr;
    usbNotes_.releaseAll([this](std::uint8_t note, bool on) { synth_.playNote(note, on); });
    releaseHardwareKeys();
    synth_.removeChangeListener(this);
    document_.removeChangeListener(this);
    synth_.disconnect(); // the emulated G2's link, before the emulator goes
#if G2FRESH_EMULATOR
    ++flashCaptureEpoch_;
    if (flashCompressThread_.joinable())
        flashCompressThread_.join();
    emuBridge_.reset();
    stopExpansionTest_ = true;
    if (expansionTest_.joinable())
        expansionTest_.join();
#endif
}

#if G2FRESH_EMULATOR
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

std::optional<g2ui::PanelAnalog> toUiAnalog(g2::proto::PanelAnalogControl ctrl)
{
    using C = g2::proto::PanelAnalogControl;
    using U = g2ui::PanelAnalog;
    switch (ctrl) {
    case C::PitchStick:   return U::PitchStick;
    case C::ModWheel:     return U::ModWheel;
    case C::GlobalWheel1: return U::GlobalWheel1;
    case C::GlobalWheel2: return U::GlobalWheel2;
    }
    return std::nullopt;
}

std::optional<g2emu::PanelAnalog> toEmuAnalog(g2ui::PanelAnalog control)
{
    using U = g2ui::PanelAnalog;
    using E = g2emu::PanelAnalog;
    switch (control) {
    case U::MasterLevel:  return E::MasterLevel;
    case U::PitchStick:   return E::PitchStick;
    case U::ModWheel:     return E::ModWheel;
    case U::GlobalWheel1: return E::GlobalWheel1;
    case U::GlobalWheel2: return E::GlobalWheel2;
    case U::MicLevel:
    case U::Count:
        return std::nullopt;
    }
    return std::nullopt;
}

} // namespace

struct G2EditorProcessor::EmuNetworkBridge final : private juce::Timer {
    g2::bridge::BridgeServer server;
#ifdef __APPLE__
    DNSServiceRef bonjourRef = nullptr;
#endif

    EmuNetworkBridge(std::unique_ptr<g2::proto::LocalLink> link, g2::bridge::BridgeServer::Options opts)
        : server(std::move(link), std::move(opts)) {}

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

    ~EmuNetworkBridge() override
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

bool G2EditorProcessor::attachEmulatorLink(EmulatedSoundEngine& engine, juce::String* error)
{
    synth_.disconnect();
    emuBridge_.reset();
    if (networkShare_) {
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
        auto bridge = std::make_unique<EmuNetworkBridge>(g2emu::emulatedG2Link(engine.machine()), opts);
        std::string bindError;
        if (bridge->start(&bindError)) {
            bridge->server.setPanelWheels({true, modWheel_.load(), globalWheel1_.load(), globalWheel2_.load(), pitchStick_.load()});
            bridge->server.setPanelAnalogHandler([this](g2::bridge::PanelAnalogControl ctrl, float val) {
                if (const auto u = toUiAnalog(ctrl))
                    panelAnalog(*u, val);
            });
            const auto port = bridge->server.tcpPort();
            emuBridge_ = std::move(bridge);
            g2::bridge::BridgeLink::Options linkOpts;
            linkOpts.socketPath.clear();
            linkOpts.tcpHost = "127.0.0.1";
            linkOpts.tcpPort = port;
            linkOpts.authToken = adminToken;
            linkOpts.reconnectMs = 100;
            synth_.connectEmulated(std::make_unique<g2::bridge::BridgeLink>(linkOpts));
            return true;
        }
        // Sharing failed (e.g. port 17620 already in use by another instance): clear flag and report (X-34).
        networkShare_ = false;
        if (error != nullptr)
            *error = bindError.empty() ? juce::String("Could not bind TCP port 17620") : juce::String(bindError);
        synth_.connectEmulated(g2emu::emulatedG2Link(engine.machine()));
        return false;
    }
    synth_.connectEmulated(g2emu::emulatedG2Link(engine.machine()));
    return true;
}

bool G2EditorProcessor::setNetworkShare(bool on, juce::String* error)
{
    if (networkShare_ == on)
        return true;
    networkShare_ = on;
    if (emulated_ != nullptr) {
        emulatedSentGeneration_ = -1;
        return attachEmulatorLink(static_cast<EmulatedSoundEngine&>(*emulated_), error);
    }
    return true;
}

std::uint16_t G2EditorProcessor::networkSharePort() const
{
    return emuBridge_ ? emuBridge_->server.tcpPort() : 0;
}

juce::String G2EditorProcessor::networkSharePin() const
{
    return emuBridge_ ? juce::String(emuBridge_->server.authToken()) : juce::String{};
}
#endif

void G2EditorProcessor::setEmulated(std::unique_ptr<SoundEngine> engine)
{
    if (engine == nullptr) {
#if G2FRESH_EMULATOR
        emuBridge_.reset();
#endif
    }
    {
        const juce::ScopedLock lock(getCallbackLock());
        std::swap(emulated_, engine);
    }
    engine.reset(); // the old one: stops its threads, saves its flash
}

#if G2FRESH_EMULATOR
namespace {

juce::MemoryBlock gzip(const std::vector<std::uint8_t>& bytes)
{
    juce::MemoryOutputStream out;
    {
        // Level 3 balances speed and compression ratio on 8 MB flash images (X-41).
        juce::GZIPCompressorOutputStream z(out, 3);
        z.write(bytes.data(), bytes.size());
    }
    return out.getMemoryBlock();
}

std::vector<std::uint8_t> gunzip(const juce::MemoryBlock& gz)
{
    juce::MemoryInputStream in(gz, false);
    juce::GZIPDecompressorInputStream z(in);
    juce::MemoryBlock out;
    z.readIntoMemoryBlock(out);
    const auto* p = static_cast<const std::uint8_t*>(out.getData());
    return {p, p + out.getSize()};
}

} // namespace

void G2EditorProcessor::applySynthSettings()
{
    const auto* link = synth_.link();
    if (link == nullptr || !synth_.ready() || synth_.kind() != g2ui::SynthSync::Kind::Emulated)
        return;
    auto settings = link->state().settings;
    bool change = false;
    // A new emulated G2 starts with the OS's own system settings. It gets those a G2 leaves the factory with once,
    // sent as Clavia's editor sends them (g2emu::factorySettings: Global channel Off, Memory Protect On); the OS
    // stores them in its EEPROM. A memory in use keeps what its user set.
    if (emulatedFresh_) {
        emulatedFresh_ = false;
        settings = g2emu::factorySettings(settings);
        change = true;
    }
    // Following the host's tempo (opt-in) needs the G2 to follow an external clock.
    if (hostClockOn_ && settings.ignoreExternalClock) {
        settings.ignoreExternalClock = false;
        change = true;
    }
    if (change)
        synth_.setSynthSettings(settings);
}

void G2EditorProcessor::setMixOut34(bool on)
{
    mixOut34_ = on;
#if G2FRESH_EMULATOR
    if (emulated_ != nullptr)
        static_cast<EmulatedSoundEngine&>(*emulated_).setMixOut34(on);
#endif
    refreshState();
}

void G2EditorProcessor::setMicInput(bool on)
{
    micInput_ = on;
    if (emulated_ != nullptr)
        static_cast<EmulatedSoundEngine&>(*emulated_).setMic(on, micLevel_);
    refreshState();
}

void G2EditorProcessor::setHostClock(bool on)
{
    hostClockOn_ = on;
    resetClock_ = true;
    applySynthSettings();
    refreshState();
}

int G2EditorProcessor::emulatorsInHost() const
{
    return EmulatedSoundEngine::running();
}

namespace {

// The buffer the user chose for this computer (Synth > Emulated G2 > Buffer), from the settings every instance
// shares. The environment variable G2FRESH_EMULATOR_BUFFER (low, normal or safe) goes first: for tests, which do
// not touch the user's settings.
g2io::Buffer chosenBuffer()
{
    const auto env = juce::SystemStats::getEnvironmentVariable("G2FRESH_EMULATOR_BUFFER", {});
    const auto key = env.isNotEmpty() ? env : g2ui::userSettings().getValue("emulatorBuffer");
    return g2io::bufferFromKey(key.toStdString(), g2io::kDefaultBuffer);
}

// Whether the user fitted the voice expansion board (Synth > Emulated G2 > Voice Expansion Board), from the settings
// every instance shares: a choice for this computer, which must run twice the DSPs. G2FRESH_EMULATOR_EXPANSION (on or
// off) goes first: for tests, which do not touch the user's settings.
bool chosenExpansion()
{
    const auto env = juce::SystemStats::getEnvironmentVariable("G2FRESH_EMULATOR_EXPANSION", {});
    const auto key = env.isNotEmpty() ? env : g2ui::userSettings().getValue("emulatorExpansion");
    return g2io::expansionFromKey(key.toStdString());
}

// The DSP threads the computer test found fastest with the board, for this computer (-1, never tested:
// Machine::autoThreads).
int chosenExpansionThreads()
{
    return g2ui::userSettings().getIntValue("emulatorExpansionThreads", -1);
}

} // namespace

bool G2EditorProcessor::emulatorExpansion() const
{
    return chosenExpansion();
}

void G2EditorProcessor::setEmulatorExpansion(bool on)
{
    const auto key = g2io::expansionKey(on);
    g2ui::userSettings().setValue("emulatorExpansion", juce::String(key.data(), key.size()));
    // The OS finds the board at power-on only (re/notes §3.12): the running emulated G2 restarts, its memory kept.
    // Other instances take the choice when they next start.
    if (emulated_ != nullptr && static_cast<EmulatedSoundEngine&>(*emulated_).expansion() != on)
        if (const auto error = startEmulator(emulatorFirmware_); error.isNotEmpty())
            DBG("G2fresh: " << error);
}

bool G2EditorProcessor::testExpansion(std::function<void(const g2ui::ExpansionTest&)> done)
{
    if (testingExpansion_)
        return false;
    if (expansionTest_.joinable())
        expansionTest_.join(); // the last one's thread, done
    const juce::File firmware = emulatorFirmware_ != juce::File() ? emulatorFirmware_
                                                                 : juce::File(g2ui::userSettings().getValue("emulatorFirmware"));
    if (!firmware.exists())
        return false;
    // The running emulated G2 would take the CPU the test measures: it stops (its memory kept) and starts again after
    const bool wasRunning = emulated_ != nullptr;
    if (wasRunning) {
        captureFlash();
        synth_.disconnect();
        setEmulated(nullptr);
    }
    testingExpansion_ = true;
    stopExpansionTest_ = false;
    expansionTest_ = std::thread([this, firmware, wasRunning, onDone = std::move(done), alive = std::weak_ptr<int>(alive_)] {
        g2ui::ExpansionTest t;
        std::vector<std::pair<int, double>> tried;
        try {
            const auto fw = g2emu::Firmware::load(firmware.getFullPathName().toStdString());
            const auto* data = reinterpret_cast<const std::uint8_t*>(G2BenchData::B13_Voices_Heavy_pch2);
            const auto patch = std::get<g2::Patch>(
                g2::load(std::span(data, static_cast<std::size_t>(G2BenchData::B13_Voices_Heavy_pch2Size))).content);
            for (const int threads : g2io::kExpansionTestThreads) {
                g2emu::Machine::Options o;
                g2io::pluginMachine(o, true, threads);
                const auto r = g2emu::measureSpeed(fw, o, patch, g2io::kExpansionTestNotes, g2io::kExpansionTestSeconds,
                                                   &stopExpansionTest_);
                if (!r.error.empty()) {
                    t.error = r.error;
                    break;
                }
                tried.emplace_back(r.threads, r.speed);
                if (r.speed > t.speed) {
                    t.speed = r.speed;
                    t.voices = r.voices;
                }
            }
        } catch (const std::exception& e) {
            t.error = e.what();
        }
        t.threads = g2io::fastestThreads(tried);
        const auto advice = g2io::expansionAdvice(t.speed);
        t.advice = advice == g2io::ExpansionAdvice::Holds       ? g2ui::ExpansionTest::Holds
                 : advice == g2io::ExpansionAdvice::QuietOnly   ? g2ui::ExpansionTest::QuietOnly
                                                                 : g2ui::ExpansionTest::TooSlow;
        t.othersRunning = EmulatedSoundEngine::running();
        juce::MessageManager::callAsync([this, t, firmware, wasRunning, onDone, alive] {
            if (!alive.lock())
                return;
            testingExpansion_ = false;
            if (t.error.isEmpty())
                g2ui::userSettings().setValue("emulatorExpansionThreads", t.threads);
            if (wasRunning && emulated_ == nullptr)
                if (const auto error = startEmulator(firmware); error.isNotEmpty())
                    DBG("G2fresh: " << error);
            if (onDone)
                onDone(t);
        });
    });
    return true;
}

int G2EditorProcessor::emulatorBuffer() const
{
    return static_cast<int>(chosenBuffer());
}

void G2EditorProcessor::setEmulatorBuffer(int buffer)
{
    const auto key = g2io::bufferKey(g2io::bufferOf(buffer));
    g2ui::userSettings().setValue("emulatorBuffer", juce::String(key.data(), key.size()));
    applyBuffer();
}

void G2EditorProcessor::applyBuffer()
{
    if (emulated_ == nullptr)
        return;
    auto& engine = static_cast<EmulatedSoundEngine&>(*emulated_);
    if (const auto chosen = chosenBuffer(); engine.buffer() != chosen) {
        engine.setBuffer(chosen);
        setLatencySamples(engine.latencySamples()); // the host compensates the new latency
        dropoutsShown_ = 0;
        synth_.sendChangeMessage();
    }
}

double G2EditorProcessor::emulatorLatencyMs(int buffer) const
{
    if (emulated_ == nullptr || sampleRate_ <= 0)
        return 0.0;
    return static_cast<EmulatedSoundEngine&>(*emulated_).latencySamples(g2io::bufferOf(buffer)) * 1000.0 / sampleRate_;
}

int G2EditorProcessor::emulatorDropouts() const
{
    return emulated_ != nullptr ? static_cast<int>(static_cast<EmulatedSoundEngine&>(*emulated_).dropouts()) : 0;
}

std::vector<std::uint8_t> G2EditorProcessor::startingFlash() const
{
    // the project's, else (a new instance, or the stand-alone app) the one kept next to the settings
    if (wrapperType != wrapperType_Standalone && projectState_.flashGz().getSize() > 0)
        return gunzip(projectState_.flashGz());
    return EmulatedSoundEngine::readFlash(EmulatedSoundEngine::defaultFlashFile());
}

void G2EditorProcessor::captureFlash()
{
    if (emulated_ == nullptr)
        return;
    ++flashCaptureEpoch_;
    auto& engine = static_cast<EmulatedSoundEngine&>(*emulated_);
    flashSeen_ = engine.flashChanges();
    projectState_.setFlashGz(gzip(engine.flashSnapshot()));
    if (wrapperType == wrapperType_Standalone) {
        // Persist standalone emulated flash on the flash-quiet timer so a crash or force-quit
        // does not lose stored patches (X-17), and surface any write failure (X-33).
        juce::String saveError;
        if (!engine.saveFlashNow(&saveError) && saveError.isNotEmpty() && synth_.onStatus)
            synth_.onStatus(saveError);
    }
    refreshState();
}

void G2EditorProcessor::captureFlashAsync()
{
    if (emulated_ == nullptr || flashCompressing_)
        return;
    auto& engine = static_cast<EmulatedSoundEngine&>(*emulated_);
    flashSeen_ = engine.flashChanges();
    if (wrapperType == wrapperType_Standalone) {
        juce::String saveError;
        if (!engine.saveFlashNow(&saveError) && saveError.isNotEmpty() && synth_.onStatus)
            synth_.onStatus(saveError);
    }
    if (flashCompressThread_.joinable())
        flashCompressThread_.join();
    auto snapshot = engine.flashSnapshot();
    const auto epoch = ++flashCaptureEpoch_;
    flashCompressing_ = true;
    flashCompressThread_ = std::thread([this, epoch, snap = std::move(snapshot), alive = std::weak_ptr<int>(alive_)]() mutable {
        auto gz = gzip(snap);
        auto b64 = gz.getSize() > 0 ? gz.toBase64Encoding() : juce::String{};
        juce::MessageManager::callAsync([this, epoch, gz = std::move(gz), b64 = std::move(b64), alive]() mutable {
            if (!alive.lock())
                return;
            flashCompressing_ = false;
            if (epoch != flashCaptureEpoch_)
                return;
            projectState_.setFlashGzWithBase64(std::move(gz), std::move(b64));
            refreshState();
        });
    });
}

void G2EditorProcessor::checkCapture()
{
    const auto folder = EmulatedSoundEngine::defaultFlashFile().getParentDirectory();
    const auto rate = sampleRate_ > 0 ? sampleRate_ : 48000.0;
    if (!capturing_ && folder.getChildFile("capture").existsAsFile()) {
        folder.getChildFile("capture").deleteFile();
        const auto seconds = juce::jlimit(1, 120, juce::SystemStats::getEnvironmentVariable("G2FRESH_CAPTURE_SECONDS", "20").getIntValue());
        capture_.assign(static_cast<std::size_t>(rate * seconds) * 2, 0.0f);
        captured_ = 0;
        captureMissing_ = emulated_ != nullptr ? static_cast<EmulatedSoundEngine&>(*emulated_).framesMissing() : 0;
        capturing_.store(true, std::memory_order_release);
        return;
    }
    if (!capturing_ || captured_.load(std::memory_order_acquire) < capture_.size() / 2)
        return;
    capturing_ = false;
    const auto missing = (emulated_ != nullptr ? static_cast<EmulatedSoundEngine&>(*emulated_).framesMissing() : 0) - captureMissing_;
    const auto file = juce::File::getSpecialLocation(juce::File::userDesktopDirectory).getChildFile("G2fresh capture.wav");
    juce::AudioBuffer<float> audio(2, static_cast<int>(capture_.size() / 2));
    for (int i = 0; i < audio.getNumSamples(); ++i)
        for (int c = 0; c < 2; ++c)
            audio.setSample(c, i, capture_[static_cast<std::size_t>(i) * 2 + static_cast<std::size_t>(c)]);
    file.deleteFile();
    if (std::unique_ptr<juce::OutputStream> stream = file.createOutputStream()) {
        juce::WavAudioFormat wav;
        const auto options = juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(2).withBitsPerSample(32);
        if (auto writer = wav.createWriterFor(stream, options))
            writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
    }
    file.withFileExtension(".txt").replaceWithText("sample rate " + juce::String(rate) + ", block " + juce::String(blockSize_)
                                                   + ", wrapper " + juce::String(static_cast<int>(wrapperType))
                                                   + ", 96 kHz frames missing during the capture: " + juce::String(missing)
                                                   + (emulated_ != nullptr ? "\n" + static_cast<EmulatedSoundEngine&>(*emulated_).diagnostics() : juce::String())
                                                   + "\n");
}

void G2EditorProcessor::timerCallback()
{
    checkCapture();
    if (emulated_ == nullptr)
        return;
    applyBuffer(); // another instance may have changed the setting
    // dropouts are for the user to see (the editor's status line): never traded silently for latency
    if (const int dropouts = emulatorDropouts(); dropouts != dropoutsShown_) {
        dropoutsShown_ = dropouts;
        synth_.sendChangeMessage();
    }
    // The emulated G2 runs but the link gave up on it (it ran too slowly to answer in time, e.g. while the host
    // loaded a project): talk to it again, and send it the patch once it answers.
    if (synth_.kind() == g2ui::SynthSync::Kind::Emulated && synth_.linkFailed()) {
        emulatedSentGeneration_ = -1;
        emulatedLocal_ = false;
        synth_.restartLink();
        return;
    }
    // The OS changed the flash (a stored patch, a setting): into the state once it is quiet for a second. Not before a
    // new G2 got its factory settings: until then the project keeps the empty memory, so that they still apply.
    if (emulatedFresh_ || flashCompressing_)
        return;
    const auto changes = static_cast<EmulatedSoundEngine&>(*emulated_).flashChanges();
    if (changes == flashSeen_) {
        flashQuiet_ = 0;
        return;
    }
    if (++flashQuiet_ < 2)
        return;
    flashQuiet_ = 0;
    captureFlashAsync();
}

void G2EditorProcessor::autoStartEmulator()
{
    if (!emulatorWanted_ || emulated_ != nullptr || testingExpansion_)
        return; // (the computer test stopped it and starts it again)
    if (emulated_ == nullptr && synth_.kind() != g2ui::SynthSync::Kind::None)
        return; // the editor talks to another synth
    const juce::File firmware{g2ui::userSettings().getValue("emulatorFirmware")};
    if (!firmware.exists())
        return; // never set up: Synth > Emulated G2 asks for it
    // One emulated G2 starts by itself per host: each takes about 1.5 cores, and a few of them overload a laptop
    // (they then drop out, which sounds like distortion). The others start from the Synth menu or the Live view.
    if (EmulatedSoundEngine::running() > 0)
        return;
    if (const auto error = startEmulator(firmware); error.isNotEmpty())
        DBG("G2fresh: " << error);
}

juce::String G2EditorProcessor::startEmulator(const juce::File& firmware)
{
    // One emulated G2 at a time: the running one hands its flash over.
    if (emulated_ != nullptr) {
        captureFlash();
        synth_.disconnect();
        setEmulated(nullptr);
    }
    std::unique_ptr<EmulatedSoundEngine> engine;
    try {
        const auto fw = g2emu::Firmware::load(firmware.getFullPathName().toStdString());
        if (fw.code() == nullptr)
            return "no G2 OS in " + firmware.getFileName();
        // The stand-alone app keeps its flash in a file; a plugin instance in the host's project.
        const auto saveTo = wrapperType == wrapperType_Standalone ? EmulatedSoundEngine::defaultFlashFile() : juce::File();
        auto flash = startingFlash();
        emulatedFresh_ = g2emu::newMemory(flash);
        engine = std::make_unique<EmulatedSoundEngine>(fw, std::move(flash), saveTo, chosenExpansion(),
                                                       chosenExpansionThreads());
    } catch (const std::exception& e) {
        return juce::String("the emulated G2 cannot start: ") + e.what();
    }
    emulatorFirmware_ = firmware;
    engine->setBuffer(chosenBuffer());
    const double preparedRate = sampleRate_ > 0 ? sampleRate_ : 48000.0;
    const int preparedBlock = blockSize_;
    engine->prepare(preparedRate, preparedBlock);
    engine->setMixOut34(mixOut34_);
    engine->setMic(micInput_, micLevel_);
    engine->machine().panelAnalog(g2emu::PanelAnalog::MasterLevel, masterLevel_); // the knob where it was left
    engine->machine().panelAnalog(g2emu::PanelAnalog::ModWheel, modWheel_);
    engine->machine().panelAnalog(g2emu::PanelAnalog::GlobalWheel1, globalWheel1_);
    engine->machine().panelAnalog(g2emu::PanelAnalog::GlobalWheel2, globalWheel2_);
    pitchStick_ = 0.5f;
    flashSeen_ = engine->flashChanges();
    attachEmulatorLink(*engine);
    emulatedSentGeneration_ = -1;
    emulatedLocal_ = false;
    emulatorWanted_ = true;
    dropoutsShown_ = 0;
    liveMidi_.clear();
    // Re-check sampleRate_/blockSize_ under the callback lock in case prepareToPlay ran concurrently (X-08).
    {
        std::unique_ptr<SoundEngine> next = std::move(engine);
        const juce::ScopedLock lock(getCallbackLock());
        const double currentRate = sampleRate_ > 0 ? sampleRate_ : 48000.0;
        if (std::abs(currentRate - preparedRate) > 0.5 || blockSize_ != preparedBlock)
            next->prepare(currentRate, blockSize_);
        setLatencySamples(static_cast<EmulatedSoundEngine&>(*next).latencySamples());
        std::swap(emulated_, next);
    }
    // A new instance that started from the stand-alone app's memory keeps it in the project from now on, so that the
    // project reopens with it and not with what the stand-alone app holds by then. (A new G2's empty memory goes in
    // once it has its factory settings: checkFlash.)
    if (wrapperType != wrapperType_Standalone && !emulatedFresh_ && projectState_.flashGz().getSize() == 0)
        captureFlash();
    refreshState();
    return {};
}
#else
// Without the emulator: no emulated G2 to keep or set up.
void G2EditorProcessor::timerCallback() {}
void G2EditorProcessor::applySynthSettings() {}
#endif

bool G2EditorProcessor::hardwarePanelActive() const
{
    return emulated_ == nullptr
        && (synth_.kind() == g2ui::SynthSync::Kind::G2 || synth_.kind() == g2ui::SynthSync::Kind::Virtual)
        && synth_.link() != nullptr;
}

void G2EditorProcessor::applyHardwareAction(const g2ui::HardwarePanelAction& action)
{
    using Kind = g2ui::HardwarePanelAction::Kind;
    switch (action.kind) {
    case Kind::None: break;
    case Kind::SelectSlot: synth_.hardwareSelectSlot(action.slot); break;
    case Kind::SelectVariation: synth_.hardwareSelectVariation(action.slot, action.variation); break;
    case Kind::SetParam:
        synth_.hardwareSetParam(action.slot, action.location, action.module, action.param, action.value, action.variation);
        break;
    case Kind::SetPageFocus: synth_.hardwareSetPageFocus(action.slot, action.page); break;
    case Kind::TogglePerfMode: synth_.hardwareSetPerfMode(action.perfMode); break;
    }
}

void G2EditorProcessor::releaseHardwareKeys()
{
    for (auto& k : hardwareKeys_) {
        if (k.note < 0)
            continue;
        const auto note = static_cast<std::uint8_t>(k.note);
        if (k.usedUsb) {
            synth_.playNote(note, false);
        } else {
            const std::uint8_t msg[3] = {static_cast<std::uint8_t>(0x80 | (k.channel & 0x0F)), note, 64};
            midiOut_.sendNow(msg);
        }
        k = {};
    }
}

void G2EditorProcessor::updateUsbNoteBridge()
{
    const bool active = hardwarePanelActive() && synth_.ready() && !midiOut_.isActive();
    const bool was = usbNoteBridgeActive_.exchange(active, std::memory_order_acq_rel);
    if (was && !active) {
        drainUsbMidi();
        usbNotes_.releaseAll([this](std::uint8_t note, bool on) { synth_.playNote(note, on); });
    }
}

void G2EditorProcessor::drainUsbMidi()
{
    const int ready = usbMidiFifo_.getNumReady();
    if (ready <= 0)
        return;
    const auto scope = usbMidiFifo_.read(ready);
    const bool send = hardwarePanelActive() && synth_.ready() && !midiOut_.isActive();
    auto handle = [&](const UsbMidiMsg& msg) {
        if (!send)
            return;
        usbNotes_.process(msg.data.data(), msg.size, [this](std::uint8_t note, bool on) { synth_.playNote(note, on); });
    };
    for (int i = 0; i < scope.blockSize1; ++i)
        handle(usbMidiRing_[static_cast<std::size_t>(scope.startIndex1 + i)]);
    for (int i = 0; i < scope.blockSize2; ++i)
        handle(usbMidiRing_[static_cast<std::size_t>(scope.startIndex2 + i)]);
}

float G2EditorProcessor::masterLevel() const
{
    if (hardwarePanelActive() && synth_.ready()) {
        const auto* link = synth_.link();
        return hardwarePanel_.activeGainNormalized(link->state(), link->stateRevision());
    }
    return masterLevel_;
}

float G2EditorProcessor::modWheel() const
{
    return hardwarePanelActive() ? hwModWheel_.load() : modWheel_.load();
}

float G2EditorProcessor::globalWheel1() const
{
    return hardwarePanelActive() ? hwGlobalWheel1_.load() : globalWheel1_.load();
}

float G2EditorProcessor::globalWheel2() const
{
    return hardwarePanelActive() ? hwGlobalWheel2_.load() : globalWheel2_.load();
}

void G2EditorProcessor::emulatorMidi(std::span<const std::uint8_t> bytes)
{
    liveMidi_.processRaw(bytes.data(), bytes.size());
#if G2FRESH_EMULATOR
    // The machine's MIDI queue is thread-safe; emulated_ changes only on this thread.
    if (emulated_ != nullptr) {
        static_cast<EmulatedSoundEngine&>(*emulated_).machine().midiIn(bytes);
        return;
    }
#endif
    midiOut_.sendNow(bytes);
}

#if G2FRESH_EMULATOR
namespace {

// The Live view's panel (ui/G2Panel.h) <-> the emulated panel (g2emu/panel.hpp).
std::optional<g2emu::PanelButton> toEmu(g2ui::PanelButton b)
{
    using U = g2ui::PanelButton;
    using E = g2emu::PanelButton;
    const int i = static_cast<int>(b);
    auto offset = [](E first, int n) { return static_cast<E>(static_cast<int>(first) + n); };
    if (b >= U::Knob1 && b <= U::Knob8)
        return offset(E::Button1, i - static_cast<int>(U::Knob1));
    if (b >= U::Var1 && b <= U::Var8)
        return offset(E::Variation1, i - static_cast<int>(U::Var1));
    if (b >= U::PageA && b <= U::PageE)
        return offset(E::PageA, i - static_cast<int>(U::PageA));
    if (b >= U::Column1 && b <= U::Column3)
        return offset(E::Page1, i - static_cast<int>(U::Column1));
    if (b >= U::SlotA && b <= U::SlotD)
        return offset(E::SlotA, i - static_cast<int>(U::SlotA));
    static constexpr std::pair<U, E> named[] = {
        {U::System, E::System},
        {U::Patch, E::Patch},
        {U::Store, E::Store},
        {U::DisplayMode, E::DisplayMode},
        {U::NavUp, E::NavUp},
        {U::NavLeft, E::NavLeft},
        {U::NavRight, E::NavRight},
        {U::NavDown, E::NavDown},
        {U::LoadPatch, E::LoadPatch},
        {U::PerformanceMode, E::PerfMode},
        {U::KbSplit, E::KbSplit},
        {U::OctaveDown, E::OctaveDown},
        {U::OctaveUp, E::OctaveUp},
        {U::KbHold, E::KbHold},
        {U::FocusCopy, E::FocusCopy},
        {U::Shift, E::Shift},
        {U::Morph, E::Morph},
        {U::PatchSettings, E::PatchSettings},
    };
    for (const auto& [key, value] : named)
        if (key == b)
            return value;
    return std::nullopt;
}

// The view's LED for each emulated one (g2emu::PanelLed order).
g2ui::PanelLed toUi(g2emu::PanelLed l)
{
    using U = g2ui::PanelLed;
    using E = g2emu::PanelLed;
    const int i = static_cast<int>(l);
    auto from = [i](E first, U uiFirst) { return static_cast<U>(static_cast<int>(uiFirst) + i - static_cast<int>(first)); };
    if (l >= E::SlotA && l <= E::SlotD) return from(E::SlotA, U::FocusA);       // Active Slots/Focus, below the buttons
    if (l >= E::SlotKbA && l <= E::SlotKbD) return from(E::SlotKbA, U::SlotA);  // Keyboard Assign, above them
    if (l >= E::OctaveMinus2 && l <= E::OctavePlus2) return from(E::OctaveMinus2, U::Octave1);
    if (l >= E::KbSplit1 && l <= E::KbSplit4) return from(E::KbSplit1, U::Split1);
    if (l >= E::Variation1 && l <= E::Variation8) return from(E::Variation1, U::Var1);
    if (l >= E::PageA && l <= E::PageE) return from(E::PageA, U::PageA);
    if (l >= E::Page1 && l <= E::Page3) return from(E::Page1, U::Column1);
    if (l >= E::Knob1 && l <= E::Knob8) return from(E::Knob1, U::KnobUpper1);
    if (l >= E::Button1 && l <= E::Button8) return from(E::Button1, U::KnobLower1);
    static constexpr std::pair<E, U> named[] = {
        {E::Midi, U::Midi},
        {E::Mic20, U::MicLow},
        {E::Mic12, U::MicMid},
        {E::Mic0, U::MicHigh},
        {E::System, U::System},
        {E::Patch, U::Patch},
        {E::Store, U::Store},
        {E::LoadPatch, U::LoadPatch},
        {E::KbHold, U::KbHold},
        {E::KbSplit, U::KbSplit},
        {E::PerfMode, U::PerformanceMode},
        {E::SubFunc, U::SubFunc},
        {E::PatchSettings, U::PatchSettings},
        {E::GlobalPanel, U::GlobalPanel},
        {E::Morph, U::Morph},
    };
    for (const auto& [key, value] : named)
        if (key == l)
            return value;
    return U::Count;
}

} // namespace
#endif

g2ui::PanelSnapshot G2EditorProcessor::panel() const
{
    g2ui::PanelSnapshot s;
#if G2FRESH_EMULATOR
    if (emulated_ != nullptr) {
        const auto p = static_cast<EmulatedSoundEngine&>(*emulated_).machine().panel();
        s.live = true;
        s.generation = p.generation;
        for (std::size_t d = 0; d < p.displays.size() && d < s.displays.size(); ++d) {
            if (!p.displays[d].on)
                continue;
            auto& out = s.displays[d];
            out.columns = g2emu::PanelDisplay::Columns;
            out.rows = g2emu::PanelDisplay::Rows;
            for (int r = 0; r < out.rows; ++r)
                out.text.push_back(p.displays[d].text(r));
        }
        for (int i = 0; i < g2emu::PanelLedCount; ++i)
            if (const auto u = toUi(static_cast<g2emu::PanelLed>(i)); u != g2ui::PanelLed::Count)
                s.leds[static_cast<std::size_t>(u)] = p.leds[static_cast<std::size_t>(i)] ? 1.0f : 0.0f;
        // the wheels' LEDs are not the OS's: lit while the instrument is on
        for (auto l : {g2ui::PanelLed::ModWheel, g2ui::PanelLed::GlobalWheel1, g2ui::PanelLed::GlobalWheel2})
            s.leds[static_cast<std::size_t>(l)] = 1.0f;
        for (std::size_t k = 0; k < s.rings.size(); ++k)
            for (const bool on : p.rings[k])
                s.rings[k].push_back(on ? 1.0f : 0.0f);
        return s;
    }
#endif
    if (hardwarePanelActive()) {
        const auto* link = synth_.link();
        const auto rev = link->stateRevision();
        hardwarePanel_.syncFromState(link->state(), rev);
        const auto m = liveMidi_.snapshot();
        return hardwarePanel_.snapshot(link->state(), rev, link->connected(), synth_.ready(),
                                       m.anyActive() || m.sustain);
    }
    return s;
}

void G2EditorProcessor::panelButton(g2ui::PanelButton button, bool down)
{
#if G2FRESH_EMULATOR
    if (emulated_ != nullptr) {
        if (const auto b = toEmu(button))
            static_cast<EmulatedSoundEngine&>(*emulated_).machine().panelButton(*b, down);
        return;
    }
#endif
    if (hardwarePanelActive() && synth_.ready()) {
        const auto* link = synth_.link();
        const auto rev = link->stateRevision();
        hardwarePanel_.syncFromState(link->state(), rev);
        applyHardwareAction(hardwarePanel_.handleButton(link->state(), rev, button, down));
    }
}

void G2EditorProcessor::panelEncoder(int encoder, int steps)
{
#if G2FRESH_EMULATOR
    if (emulated_ != nullptr) {
        if (encoder >= 0 && encoder < g2emu::PanelEncoderCount)
            static_cast<EmulatedSoundEngine&>(*emulated_).machine().panelEncoder(static_cast<g2emu::PanelEncoder>(encoder), steps);
        return;
    }
#endif
    if (hardwarePanelActive() && synth_.ready()) {
        const auto* link = synth_.link();
        const auto rev = link->stateRevision();
        hardwarePanel_.syncFromState(link->state(), rev);
        applyHardwareAction(hardwarePanel_.handleEncoder(link->state(), rev, encoder, steps));
    }
}

void G2EditorProcessor::panelAnalog(g2ui::PanelAnalog control, float value)
{
    using U = g2ui::PanelAnalog;
    if (hardwarePanelActive() && synth_.ready()) {
        const auto* link = synth_.link();
        const auto rev = link->stateRevision();
        const auto& st = link->state();
        const int slot = hardwarePanel_.activeSlot(st, rev);
        const auto var = hardwarePanel_.activeVariation(st, rev, slot);
        const auto ch = static_cast<std::uint8_t>(hardwarePanel_.activeMidiChannel(st, rev) & 0x0F);

        if (control == U::MasterLevel) {
            const auto val = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(value * 127.0f)), 0, 127));
            constexpr auto loc = g2::Location::Settings;
            constexpr auto mod = static_cast<std::uint8_t>(g2::edit::Setting::Gain);
            if (g2::edit::settingValue(st.slots[static_cast<std::size_t>(slot)].patch, g2::edit::Setting::Gain, 1, var) == 0)
                synth_.hardwareSetParam(slot, loc, mod, 1, 1, var);
            hardwarePanel_.recordPendingParam(slot, loc, mod, 0, var, val, rev);
            synth_.hardwareSetParam(slot, loc, mod, 0, val, var);
            return;
        }
        if (control == U::PitchStick) {
            pitchStick_ = std::clamp(value, 0.0f, 1.0f);
            const float centered = (pitchStick_.load() - 0.5f) * 2.0f;
            const int bend = std::clamp(static_cast<int>(std::lround(8192.0f + centered * 8191.0f)), 0, 16383);
            const std::uint8_t msg[3] = {static_cast<std::uint8_t>(0xE0 | ch), static_cast<std::uint8_t>(bend & 0x7F),
                                         static_cast<std::uint8_t>((bend >> 7) & 0x7F)};
            liveMidi_.processRaw(msg, 3);
            midiOut_.sendNow(msg);
            return;
        }
        if (control == U::ModWheel) {
            hwModWheel_ = std::clamp(value, 0.0f, 1.0f);
            const auto cc = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(value * 127.0f)), 0, 127));
            const std::uint8_t msg[3] = {static_cast<std::uint8_t>(0xB0 | ch), 1, cc};
            liveMidi_.processRaw(msg, 3);
            midiOut_.sendNow(msg);
            return;
        }
        if (control == U::GlobalWheel1 || control == U::GlobalWheel2) {
            const float clamped = std::clamp(value, 0.0f, 1.0f);
            if (control == U::GlobalWheel1)
                hwGlobalWheel1_ = clamped;
            else
                hwGlobalWheel2_ = clamped;
            const auto param = static_cast<std::uint8_t>(control == U::GlobalWheel1 ? 4 : 7);
            const auto val = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(value * 127.0f)), 0, 127));
            constexpr auto loc = g2::Location::Settings;
            constexpr auto mod = static_cast<std::uint8_t>(g2::edit::Setting::Morph);
            hardwarePanel_.recordPendingParam(slot, loc, mod, param, var, val, rev);
            synth_.hardwareSetParam(slot, loc, mod, param, val, var);
            return;
        }
        return;
    }

    if (control == U::MasterLevel) { // kept with the project, as the knob stays where it is on a G2
        masterLevel_ = std::clamp(value, 0.0f, 1.0f);
        scheduleStateRefresh();
    }
    bool panelCtrlChanged = false;
    if (control == U::PitchStick) { // spring-driven: live sync only, never persisted
        pitchStick_ = std::clamp(value, 0.0f, 1.0f);
        panelCtrlChanged = true;
    }
    if (control == U::ModWheel) { // non-sprung stone wheel: persists where left in the emulator
        modWheel_ = std::clamp(value, 0.0f, 1.0f);
        g2ui::userSettings().setValue("wheelMod", static_cast<double>(modWheel_.load()));
        panelCtrlChanged = true;
        scheduleStateRefresh();
    }
    if (control == U::GlobalWheel1) {
        globalWheel1_ = std::clamp(value, 0.0f, 1.0f);
        g2ui::userSettings().setValue("wheelGlobal1", static_cast<double>(globalWheel1_.load()));
        panelCtrlChanged = true;
        scheduleStateRefresh();
    }
    if (control == U::GlobalWheel2) {
        globalWheel2_ = std::clamp(value, 0.0f, 1.0f);
        g2ui::userSettings().setValue("wheelGlobal2", static_cast<double>(globalWheel2_.load()));
        panelCtrlChanged = true;
        scheduleStateRefresh();
    }
#if G2FRESH_EMULATOR
    if (panelCtrlChanged && emuBridge_)
        emuBridge_->server.setPanelWheels({true, modWheel_.load(), globalWheel1_.load(), globalWheel2_.load(), pitchStick_.load()});
#endif
    if (control == U::MicLevel) { // not the OS's: the microphone preamp's gain (kept with the project too)
        micLevel_ = std::clamp(value, 0.0f, 1.0f);
#if G2FRESH_EMULATOR
        if (emulated_ != nullptr)
            static_cast<EmulatedSoundEngine&>(*emulated_).setMic(micInput_, micLevel_);
#endif
        scheduleStateRefresh();
        return;
    }
#if G2FRESH_EMULATOR
    if (emulated_ == nullptr)
        return;
    if (const auto e = toEmuAnalog(control))
        static_cast<EmulatedSoundEngine&>(*emulated_).machine().panelAnalog(*e, value);
#endif
}

bool G2EditorProcessor::panelKey(int midiNote, bool down, float velocity)
{
#if G2FRESH_EMULATOR
    if (emulated_ != nullptr) {
        // The G2X's 61 keys: key 0 is C1 (MIDI 36), as the OS plays it (test "on a G2X: the lowest key...").
        const int key = midiNote - 36;
        if (key < 0 || key > 60)
            return false;
        const int vel = std::clamp(static_cast<int>(std::lround(velocity * 127)), 1, 127);
        liveMidi_.noteEvent(midiNote, down, vel, false);
        static_cast<EmulatedSoundEngine&>(*emulated_).machine().panelKey(key, down, vel);
        return true;
    }
#endif
    if (hardwarePanelActive() && synth_.ready() && midiNote >= 0 && midiNote < 128) {
        const auto* link = synth_.link();
        const auto rev = link->stateRevision();
        auto& held = hardwareKeys_[static_cast<std::size_t>(midiNote)];
        if (down) {
            const int shifted = std::clamp(midiNote + hardwarePanel_.octaveShift() * 12, 0, 127);
            const int vel = std::clamp(static_cast<int>(std::lround(velocity * 127.0f)), 1, 127);
            const auto ch = static_cast<std::uint8_t>(hardwarePanel_.activeMidiChannel(link->state(), rev) & 0x0F);
            liveMidi_.noteEvent(shifted, true, vel, false);
            const std::uint8_t msg[3] = {static_cast<std::uint8_t>(0x90 | ch), static_cast<std::uint8_t>(shifted),
                                         static_cast<std::uint8_t>(vel)};
            const bool sentMidi = midiOut_.sendNow(msg);
            if (!sentMidi)
                synth_.playNote(static_cast<std::uint8_t>(shifted), true);
            held = {static_cast<std::int8_t>(shifted), ch, !sentMidi};
        } else {
            const int shifted = held.note >= 0 ? static_cast<int>(held.note)
                                               : std::clamp(midiNote + hardwarePanel_.octaveShift() * 12, 0, 127);
            const auto ch = held.note >= 0
                                ? held.channel
                                : static_cast<std::uint8_t>(hardwarePanel_.activeMidiChannel(link->state(), rev) & 0x0F);
            const bool usedUsb = held.note >= 0 ? held.usedUsb : midiOut_.deviceIdentifier().isEmpty();
            held = {};
            liveMidi_.noteEvent(shifted, false, 64, false);
            if (usedUsb) {
                synth_.playNote(static_cast<std::uint8_t>(shifted), false);
            } else {
                const std::uint8_t msg[3] = {static_cast<std::uint8_t>(0x80 | ch), static_cast<std::uint8_t>(shifted), 64};
                if (!midiOut_.sendNow(msg))
                    synth_.playNote(static_cast<std::uint8_t>(shifted), false);
            }
        }
        return true;
    }
    return false;
}

void G2EditorProcessor::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    if (source == &synth_) {
        using Kind = g2ui::SynthSync::Kind;
        if (synth_.kind() != lastSynthKind_) {
            usbNotes_.releaseAll([this](std::uint8_t note, bool on) { synth_.playNote(note, on); });
            releaseHardwareKeys();
            hardwarePanel_.reset();
            liveMidi_.clear();
            hwModWheel_ = 0.5f;
            hwGlobalWheel1_ = 0.5f;
            hwGlobalWheel2_ = 0.5f;
            pitchStick_ = 0.5f;
            lastSynthKind_ = synth_.kind();
        }
        if (emulated_ != nullptr && synth_.kind() != Kind::Emulated) { // the editor left the emulated G2
#if G2FRESH_EMULATOR
            captureFlash();
#endif
            emulatorWanted_ = false;
            setLatencySamples(0);
            setEmulated(nullptr);
            refreshState();
        }
        updateUsbNoteBridge();
        // The G2's system settings, once it is up: only what the user asked for, or a factory G2's.
        if (synth_.kind() == Kind::Emulated && synth_.ready() && !emulatedLocal_) {
            emulatedLocal_ = true;
            applySynthSettings();
        }
        // Once up, the emulated G2 plays the document, and each one opened or made since (EmulatorFollow.h).
        if (g2io::emulatorSendsDocument(synth_.kind() == Kind::Emulated, synth_.ready(), synth_.bound(),
                                        document_.generation(), emulatedSentGeneration_)) {
            emulatedSentGeneration_ = document_.generation();
            if (document_.isPerformance())
                synth_.sendPerformance();
            else
                synth_.sendPatchAlone();
        }
        return;
    }
    scheduleStateRefresh();
}

void G2EditorProcessor::scheduleStateRefresh()
{
    stateDirty_ = true;
    if (!stateRefreshTimer_.isTimerRunning())
        stateRefreshTimer_.startTimer(150);
}

void G2EditorProcessor::flushStateIfDirty()
{
    if (stateDirty_)
        refreshState();
}

void G2EditorProcessor::refreshState()
{
    stateRefreshTimer_.stopTimer();
    stateDirty_ = false;
    // Never overwrite incoming host state bytes while a background setStateInformation() is queued.
    if (appliedStateLoadSeq_ != stateLoadSeq_.load(std::memory_order_acquire))
        return;
    if (preserveCorruptState_) {
        if (document_.generation() == preservedStateGeneration_)
            return; // preserve the original host blob until the user edits (X-13)
        preserveCorruptState_ = false;
    }
    // Runs from the message loop, where an exception would end the app: if the
    // patch cannot be encoded, keep the last state that could.
    std::vector<std::uint8_t> bytes;
    try {
        bytes = encodeState();
    } catch (const std::exception& e) {
        DBG("G2fresh: cannot encode the state: " << e.what());
        return;
    }
    const juce::SpinLock::ScopedLockType lock(stateLock_);
    stateBytes_ = std::move(bytes);
}

void G2EditorProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    midiOut_.prepare(sampleRate);
    clockMidi_.ensureSize(4096); // the track's MIDI plus a block's clock, without allocating on the audio thread
    resetClock_ = true;
    const juce::ScopedLock lock(getCallbackLock());
    sampleRate_ = sampleRate;
    blockSize_ = samplesPerBlock;
    inputs_.setSize(4, std::max(1, samplesPerBlock));
    if (emulated_ != nullptr) {
        emulated_->prepare(sampleRate, samplesPerBlock);
#if G2FRESH_EMULATOR
        setLatencySamples(static_cast<EmulatedSoundEngine&>(*emulated_).latencySamples());
#endif
    }
}

bool G2EditorProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    // The rule is g2io::layoutSupported's: Out 1/2 stereo or mono, Out 3/4 off or stereo next to a stereo Out 1/2;
    // In 1/2 off, mono or stereo, In 3/4 off or stereo; or a single input bus of up to 4 channels (stand-alone)
    if (layouts.inputBuses.size() > 2 || layouts.outputBuses.size() > 2)
        return false;
    int in[2] = {0, 0}, out[2] = {0, 0};
    for (int b = 0; b < layouts.inputBuses.size(); ++b)
        in[b] = channelsOf(layouts.getChannelSet(true, b), true);
    for (int b = 0; b < layouts.outputBuses.size(); ++b)
        out[b] = channelsOf(layouts.getChannelSet(false, b), false);
    return g2io::layoutSupported({in, static_cast<std::size_t>(layouts.inputBuses.size())},
                                 {out, static_cast<std::size_t>(layouts.outputBuses.size())});
}

void G2EditorProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    const bool usbNoteBridge = usbNoteBridgeActive_.load(std::memory_order_relaxed);
    for (const auto meta : midi) {
        const auto m = meta.getMessage();
        const auto* raw = m.getRawData();
        const auto sz = static_cast<std::size_t>(m.getRawDataSize());
        liveMidi_.processRaw(raw, sz);
        if (usbNoteBridge && g2ui::UsbNoteTracker::isRelevant(raw, sz)) {
            const auto scope = usbMidiFifo_.write(1);
            if (scope.blockSize1 > 0) {
                auto& dst = usbMidiRing_[static_cast<std::size_t>(scope.startIndex1)];
                dst.size = static_cast<std::uint8_t>(std::min<std::size_t>(sz, 3));
                std::copy(raw, raw + dst.size, dst.data.begin());
            }
        }
    }
    midiOut_.process(midi); // the track's MIDI to the G2's MIDI IN
#if G2FRESH_EMULATOR
    if (emulated_ != nullptr) { // the editor's synth is the emulated G2: it plays
        auto& emulated = static_cast<EmulatedSoundEngine&>(*emulated_);
        emulated.setOffline(isNonRealtime());
        // The host's tempo and transport as MIDI clock, next to the track's MIDI
        auto* toG2 = &midi;
        if (resetClock_.exchange(false))
            hostClock_.reset();
        if (hostClockOn_.load(std::memory_order_relaxed)) {
            if (auto* head = getPlayHead()) {
                if (const auto pos = head->getPosition()) {
                    HostClock::Position p;
                    p.bpm = pos->getBpm().orFallback(0.0);
                    p.playing = pos->getIsPlaying();
                    if (const auto ppq = pos->getPpqPosition())
                        p.ppq = *ppq;
                    clockMidi_.clear();
                    clockMidi_.addEvents(midi, 0, buffer.getNumSamples(), 0);
                    hostClock_.process(p, getSampleRate(), buffer.getNumSamples(),
                                       [this](int at, std::uint8_t status, std::uint8_t d1, std::uint8_t d2, int size) {
                                           const std::uint8_t bytes[3] = {status, d1, d2};
                                           clockMidi_.addEvent(bytes, size, at);
                                       });
                    toG2 = &clockMidi_;
                }
            }
        }
        // The host's inputs as IN 1-4 (the first bus from IN 1, "In 3/4" from IN 3), taken before the outputs are
        // written: they share the buffer's channels.
        const int samples = buffer.getNumSamples();
        if (inputs_.getNumSamples() < samples)
            inputs_.setSize(4, samples, false, false, true); // a block larger than the host announced
        inputs_.clear();
        for (int bus = 0; bus < getBusCount(true); ++bus)
            for (int ch = 0; ch < getChannelCountOfBus(true, bus); ++ch)
                if (const int input = g2io::inputOf(bus, ch); input >= 0)
                    inputs_.copyFrom(input, 0, buffer, getChannelIndexInProcessBlockBuffer(true, bus, ch), 0, samples);
        // The outputs are the buffer's first channels; a channel only the inputs use is left silent
        const int outs = std::min(getTotalNumOutputChannels(), buffer.getNumChannels());
        juce::AudioBuffer<float> out(buffer.getArrayOfWritePointers(), outs, samples);
        emulated.render(out, *toG2, &inputs_);
        for (int c = outs; c < buffer.getNumChannels(); ++c)
            buffer.clear(c, 0, samples);
        // The plugin's MIDI output is the G2's MIDI OUT, nothing else: what came in is not passed on (a G2 has a
        // MIDI THRU jack for that, which a host does itself).
        midi.clear();
        emulated.takeMidiOut(midi);
        if (capturing_.load(std::memory_order_acquire)) {
            const auto at = captured_.load(std::memory_order_relaxed);
            const auto n = std::min<std::size_t>(static_cast<std::size_t>(buffer.getNumSamples()), capture_.size() / 2 - at);
            for (std::size_t i = 0; i < n; ++i)
                for (int c = 0; c < 2; ++c)
                    capture_[(at + i) * 2 + static_cast<std::size_t>(c)] = buffer.getSample(std::min(c, outs - 1), static_cast<int>(i));
            captured_.store(at + n, std::memory_order_release);
        }
        return;
    }
#endif
    buffer.clear();
    midi.clear();
}

juce::AudioProcessorEditor* G2EditorProcessor::createEditor()
{
    return new G2EditorView(*this);
}

void G2EditorProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    if (stateDirty_ && juce::MessageManager::getInstance()->isThisTheMessageThread())
        refreshState();
    const juce::SpinLock::ScopedLockType lock(stateLock_);
    destData.replaceAll(stateBytes_.data(), stateBytes_.size());
}

void G2EditorProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;
    const auto* p = static_cast<const std::uint8_t*>(data);
    std::vector<std::uint8_t> bytes(p, p + sizeInBytes);
    // Store the incoming bytes synchronously so an immediate getStateInformation()
    // (duplicate track, preset scan) never reads back stale state (X-20).
    const auto seq = stateLoadSeq_.fetch_add(1, std::memory_order_acq_rel) + 1;
    {
        const juce::SpinLock::ScopedLockType lock(stateLock_);
        stateBytes_ = bytes;
    }
    if (juce::MessageManager::getInstance()->isThisTheMessageThread())
        loadState(std::move(bytes), seq);
    else
        juce::MessageManager::callAsync([this, alive = std::weak_ptr<int>(alive_), b = std::move(bytes), seq]() mutable {
            if (alive.lock())
                loadState(std::move(b), seq);
        });
}

void G2EditorProcessor::loadState(std::vector<std::uint8_t> bytes, std::uint64_t loadSeq)
{
    if (loadSeq != stateLoadSeq_.load(std::memory_order_acquire))
        return; // a newer setStateInformation() is already queued
    appliedStateLoadSeq_ = loadSeq;
    if (bytes.empty())
        return;
#if G2FRESH_EMULATOR
    ++flashCaptureEpoch_; // discard any stale background flash compression
#endif
    const std::vector<std::uint8_t> rawBytes = bytes;
    restoreWarning_.clear();
    preserveCorruptState_ = false;
    stateRefreshTimer_.stopTimer();
    stateDirty_ = false;

    g2io::ProjectState decoded;
    decoded.modWheel = static_cast<double>(modWheel_.load());
    decoded.globalWheel1 = static_cast<double>(globalWheel1_.load());
    decoded.globalWheel2 = static_cast<double>(globalWheel2_.load());
    auto res = decoded.decode(bytes);
    juce::StringArray problems = std::move(res.problems);

    if (res.legacyRawPatch) {
        try {
            document_.loadBytes(decoded.patchBytes, true); // v0.1: the raw patch file
        } catch (const std::exception& e) {
            problems.add(juce::String("Could not restore saved patch: ") + e.what());
        }
    } else {
        // Restore each field independently so a corrupt patch blob never skips restoring
        // emulator flash, MIDI routing, or panel wheels (X-13).
        bool patchRestored = false;
        if (res.hasPatchBytes) {
            try {
                document_.loadBytes(decoded.patchBytes, true);
                patchRestored = true;
            } catch (const std::exception& e) {
                problems.add(juce::String("Could not restore saved patch: ") + e.what());
            }
        }

        if (patchRestored) {
            try {
                if (decoded.file.isNotEmpty() && juce::File::isAbsolutePath(decoded.file))
                    document_.setFile(juce::File(decoded.file));
                document_.setName(decoded.name);
                document_.setConvertedFrom(decoded.convertedFrom);
                document_.applyLayoutJson(decoded.layout);
            } catch (const std::exception& e) {
                problems.add(juce::String("Could not restore patch metadata/layout: ") + e.what());
            }
        }

        try {
            midiOut_.restore(decoded.midiOut, decoded.midiOutName, decoded.midiChannel);
            emulatorWanted_ = g2io::emulatorAtLaunch(wrapperType == wrapperType_Standalone, decoded.emulated);
            hostClockOn_ = decoded.hostClock;
            masterLevel_ = static_cast<float>(decoded.masterLevel);
            setMixOut34(decoded.mixOut34);
            micLevel_ = static_cast<float>(decoded.micLevel);
            micInput_ = decoded.micInput;
            modWheel_ = static_cast<float>(decoded.modWheel);
            globalWheel1_ = static_cast<float>(decoded.globalWheel1);
            globalWheel2_ = static_cast<float>(decoded.globalWheel2);
#if G2FRESH_EMULATOR
            if (emulated_ != nullptr) {
                auto& eng = static_cast<EmulatedSoundEngine&>(*emulated_);
                eng.setMic(micInput_, micLevel_);
                eng.machine().panelAnalog(g2emu::PanelAnalog::ModWheel, modWheel_);
                eng.machine().panelAnalog(g2emu::PanelAnalog::GlobalWheel1, globalWheel1_);
                eng.machine().panelAnalog(g2emu::PanelAnalog::GlobalWheel2, globalWheel2_);
                if (emuBridge_)
                    emuBridge_->server.setPanelWheels({true, modWheel_.load(), globalWheel1_.load(), globalWheel2_.load(), pitchStick_.load()});
            }
#endif
        } catch (const std::exception& e) {
            problems.add(juce::String("Could not restore settings: ") + e.what());
        }

        projectState_.setFlashGzWithBase64(decoded.flashGz(), decoded.flashGzBase64());

#if G2FRESH_EMULATOR
        // The project's emulated G2, with the project's flash. If the new instance's one already runs, it goes
        // without handing its flash over (that would replace the project's).
        if (emulated_ != nullptr && (!emulatorWanted_ || projectState_.flashGz().getSize() > 0)) {
            setLatencySamples(0);
            setEmulated(nullptr);
            synth_.disconnect();
        }
        autoStartEmulator();
#endif
        if (patchRestored) {
            document_.markSaved();
            if (decoded.edited)
                document_.markEdited();
        }
    }

    if (!problems.isEmpty()) {
        restoreWarning_ = problems.joinIntoString("\n");
        preserveCorruptState_ = true;
        preservedStateGeneration_ = document_.generation();
        const juce::SpinLock::ScopedLockType lock(stateLock_);
        stateBytes_ = rawBytes;
        DBG("G2fresh: state restore warning: " << restoreWarning_);
    } else {
        refreshState();
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new G2EditorProcessor();
}
