#include "EmulatorController.h"

#include "AudioIo.h"
#include "EmulatedMachine.h"
#include "EmulatorFollow.h"
#include "G2BenchData.h"
#include "Skin.h"

#include "g2emu/speedtest.hpp"
#include "g2emu/transport.hpp"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace {

juce::MemoryBlock gzipFlash(const std::vector<std::uint8_t>& bytes)
{
    juce::MemoryOutputStream out;
    {
        // Level 3 balances speed and compression ratio on 8 MB flash images (X-41).
        juce::GZIPCompressorOutputStream z(out, 3);
        z.write(bytes.data(), bytes.size());
    }
    return out.getMemoryBlock();
}

std::vector<std::uint8_t> gunzipFlash(const juce::MemoryBlock& gz)
{
    juce::MemoryInputStream in(gz, false);
    juce::GZIPDecompressorInputStream z(in);
    juce::MemoryBlock out;
    z.readIntoMemoryBlock(out);
    const auto* p = static_cast<const std::uint8_t*>(out.getData());
    return {p, p + out.getSize()};
}

g2io::Buffer chosenBuffer()
{
    const auto env = juce::SystemStats::getEnvironmentVariable("G2FRESH_EMULATOR_BUFFER", {});
    const auto key = env.isNotEmpty() ? env : g2ui::userSettings().getValue("emulatorBuffer");
    return g2io::bufferFromKey(key.toStdString(), g2io::kDefaultBuffer);
}

bool chosenExpansion()
{
    const auto env = juce::SystemStats::getEnvironmentVariable("G2FRESH_EMULATOR_EXPANSION", {});
    const auto key = env.isNotEmpty() ? env : g2ui::userSettings().getValue("emulatorExpansion");
    return g2io::expansionFromKey(key.toStdString());
}

int chosenExpansionThreads()
{
    return g2ui::userSettings().getIntValue("emulatorExpansionThreads", -1);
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

std::optional<g2emu::PanelButton> toEmuButton(g2ui::PanelButton b)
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

g2ui::PanelLed toUiLed(g2emu::PanelLed l)
{
    using U = g2ui::PanelLed;
    using E = g2emu::PanelLed;
    const int i = static_cast<int>(l);
    auto from = [i](E first, U uiFirst) { return static_cast<U>(static_cast<int>(uiFirst) + i - static_cast<int>(first)); };
    if (l >= E::SlotA && l <= E::SlotD) return from(E::SlotA, U::FocusA);
    if (l >= E::SlotKbA && l <= E::SlotKbD) return from(E::SlotKbA, U::SlotA);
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

EmulatorController::EmulatorController(Host host) : host_(std::move(host)) {}

EmulatorController::~EmulatorController()
{
    ++flashCaptureEpoch_;
    if (flashCompressThread_.joinable())
        flashCompressThread_.join();
    networkShare_.detach();
    stopExpansionTest_ = true;
    if (expansionTest_.joinable())
        expansionTest_.join();
    setEngine(nullptr);
}

void EmulatorController::setEngine(std::unique_ptr<EmulatedSoundEngine> next)
{
    if (next == nullptr)
        networkShare_.detach();
    {
        const juce::ScopedLock lock(host_.callbackLock);
        std::swap(emulated_, next);
    }
    next.reset(); // old engine stops its threads and saves flash on the message thread
}

void EmulatorController::reportError(const juce::String& error)
{
    lastError_ = error;
    DBG("G2-extended: " << error);
    if (host_.synth.onStatus)
        host_.synth.onStatus("Emulated G2: " + error);
    host_.synth.sendChangeMessage();
}

void EmulatorController::scheduleAutoStart()
{
    juce::MessageManager::callAsync([this, alive = std::weak_ptr<int>(alive_)] {
        if (alive.lock())
            autoStart();
    });
}

void EmulatorController::autoStart()
{
    if (!emulatorWanted_ || emulated_ != nullptr || testingExpansion_)
        return;
    if (host_.synth.kind() != g2ui::SynthSync::Kind::None)
        return;
    const juce::String savedPath = g2ui::userSettings().getValue("emulatorFirmware");
    if (savedPath.isEmpty())
        return; // never set up yet: first-run guidance explains how to choose G2 OS (X-32)
    const juce::File firmware{savedPath};
    if (!firmware.exists()) {
        // Saved firmware path moved or deleted: surface clearly instead of silent failure (X-33).
        reportError("saved G2 OS file not found (" + firmware.getFileName() + ") — choose G2 OS in Synth > Emulated G2");
        return;
    }
    if (EmulatedSoundEngine::running() > 0)
        return;
    if (const auto error = start(firmware); error.isNotEmpty())
        reportError(error);
}

bool EmulatorController::attachLink(EmulatedSoundEngine& engine, juce::String* error)
{
    const g2::proto::PanelWheels wheels{true, host_.modWheel.load(), host_.globalWheel1.load(),
                                        host_.globalWheel2.load(), host_.pitchStick.load()};
    return networkShare_.attach(
        engine, host_.synth, wheels,
        [this](g2::proto::PanelAnalogControl ctrl, float val) {
            if (const auto u = toUiAnalog(ctrl); u && host_.onRemotePanelAnalog)
                host_.onRemotePanelAnalog(*u, val);
        },
        error);
}

bool EmulatorController::setNetworkShare(bool on, juce::String* error)
{
    if (networkShare_.enabled() == on)
        return true;
    networkShare_.setEnabledFlag(on);
    if (emulated_ != nullptr) {
        emulatedSentGeneration_ = -1;
        return attachLink(*emulated_, error);
    }
    return true;
}

void EmulatorController::syncNetworkWheels()
{
    networkShare_.setPanelWheels({true, host_.modWheel.load(), host_.globalWheel1.load(),
                                  host_.globalWheel2.load(), host_.pitchStick.load()});
}

void EmulatorController::applySynthSettings()
{
    const auto* link = host_.synth.link();
    if (link == nullptr || !host_.synth.ready() || host_.synth.kind() != g2ui::SynthSync::Kind::Emulated)
        return;
    auto settings = link->state().settings;
    bool change = false;
    if (emulatedFresh_) {
        emulatedFresh_ = false;
        settings = g2emu::factorySettings(settings);
        change = true;
    }
    if (host_.hostClockOn.load() && settings.ignoreExternalClock) {
        settings.ignoreExternalClock = false;
        change = true;
    }
    if (change)
        host_.synth.setSynthSettings(settings);
}

void EmulatorController::setMixOut34(bool on)
{
    if (emulated_ != nullptr)
        emulated_->setMixOut34(on);
}

void EmulatorController::setMic(bool in1IsMic, float level)
{
    if (emulated_ != nullptr)
        emulated_->setMic(in1IsMic, level);
}

void EmulatorController::applyLoadedWheels()
{
    if (emulated_ == nullptr)
        return;
    emulated_->setMic(host_.micInput.load(), host_.micLevel.load());
    emulated_->machine().panelAnalog(g2emu::PanelAnalog::ModWheel, host_.modWheel.load());
    emulated_->machine().panelAnalog(g2emu::PanelAnalog::GlobalWheel1, host_.globalWheel1.load());
    emulated_->machine().panelAnalog(g2emu::PanelAnalog::GlobalWheel2, host_.globalWheel2.load());
    syncNetworkWheels();
}

int EmulatorController::emulatorsInHost() const
{
    return EmulatedSoundEngine::running();
}

int EmulatorController::buffer() const
{
    return static_cast<int>(chosenBuffer());
}

void EmulatorController::setBuffer(int buf)
{
    const auto key = g2io::bufferKey(g2io::bufferOf(buf));
    g2ui::userSettings().setValue("emulatorBuffer", juce::String(key.data(), key.size()));
    applyBuffer();
}

void EmulatorController::applyBuffer()
{
    if (emulated_ == nullptr)
        return;
    if (const auto chosen = chosenBuffer(); emulated_->buffer() != chosen) {
        emulated_->setBuffer(chosen);
        host_.setLatencySamples(emulated_->latencySamples());
        dropoutsShown_ = 0;
        host_.synth.sendChangeMessage();
    }
}

bool EmulatorController::expansion() const
{
    return chosenExpansion();
}

void EmulatorController::setExpansion(bool on)
{
    const auto key = g2io::expansionKey(on);
    g2ui::userSettings().setValue("emulatorExpansion", juce::String(key.data(), key.size()));
    if (emulated_ != nullptr && emulated_->expansion() != on)
        if (const auto error = start(emulatorFirmware_); error.isNotEmpty())
            reportError(error);
}

bool EmulatorController::testExpansion(std::function<void(const g2ui::ExpansionTest&)> done)
{
    if (testingExpansion_)
        return false;
    if (expansionTest_.joinable())
        expansionTest_.join();
    const juce::File firmware = emulatorFirmware_ != juce::File() ? emulatorFirmware_
                                                                  : juce::File(g2ui::userSettings().getValue("emulatorFirmware"));
    if (!firmware.exists()) {
        reportError("cannot test voice expansion: G2 OS file not found");
        return false;
    }
    const bool wasRunning = emulated_ != nullptr;
    if (wasRunning)
        stop(true);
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
        t.advice = advice == g2io::ExpansionAdvice::Holds     ? g2ui::ExpansionTest::Holds
                 : advice == g2io::ExpansionAdvice::QuietOnly ? g2ui::ExpansionTest::QuietOnly
                                                              : g2ui::ExpansionTest::TooSlow;
        t.othersRunning = EmulatedSoundEngine::running();
        juce::MessageManager::callAsync([this, t, firmware, wasRunning, onDone, alive] {
            if (!alive.lock())
                return;
            testingExpansion_ = false;
            if (t.error.isEmpty())
                g2ui::userSettings().setValue("emulatorExpansionThreads", t.threads);
            if (wasRunning && emulated_ == nullptr)
                if (const auto error = start(firmware); error.isNotEmpty())
                    reportError(error);
            if (onDone)
                onDone(t);
        });
    });
    return true;
}

double EmulatorController::latencyMs(int buf) const
{
    if (emulated_ == nullptr || host_.sampleRate <= 0)
        return 0.0;
    return emulated_->latencySamples(g2io::bufferOf(buf)) * 1000.0 / host_.sampleRate;
}

int EmulatorController::dropouts() const
{
    return emulated_ != nullptr ? static_cast<int>(emulated_->dropouts()) : 0;
}

std::vector<std::uint8_t> EmulatorController::startingFlash() const
{
    if (!host_.isStandalone && host_.projectState.flashGz().getSize() > 0)
        return gunzipFlash(host_.projectState.flashGz());
    return EmulatedSoundEngine::readFlash(EmulatedSoundEngine::defaultFlashFile());
}

void EmulatorController::captureFlash()
{
    if (emulated_ == nullptr)
        return;
    ++flashCaptureEpoch_;
    flashSeen_ = emulated_->flashChanges();
    host_.projectState.setFlashGz(gzipFlash(emulated_->flashSnapshot()));
    if (host_.isStandalone) {
        juce::String saveError;
        if (!emulated_->saveFlashNow(&saveError) && saveError.isNotEmpty() && host_.synth.onStatus)
            host_.synth.onStatus(saveError);
    }
    host_.refreshState();
}

void EmulatorController::captureFlashAsync()
{
    if (emulated_ == nullptr || flashCompressing_)
        return;
    flashSeen_ = emulated_->flashChanges();
    if (host_.isStandalone) {
        juce::String saveError;
        if (!emulated_->saveFlashNow(&saveError) && saveError.isNotEmpty() && host_.synth.onStatus)
            host_.synth.onStatus(saveError);
    }
    if (flashCompressThread_.joinable())
        flashCompressThread_.join();
    auto snapshot = emulated_->flashSnapshot();
    const auto epoch = ++flashCaptureEpoch_;
    flashCompressing_ = true;
    flashCompressThread_ = std::thread([this, epoch, snap = std::move(snapshot), alive = std::weak_ptr<int>(alive_)]() mutable {
        auto gz = gzipFlash(snap);
        auto b64 = gz.getSize() > 0 ? gz.toBase64Encoding() : juce::String{};
        juce::MessageManager::callAsync([this, epoch, movedGz = std::move(gz), movedB64 = std::move(b64), alive]() mutable {
            if (!alive.lock())
                return;
            flashCompressing_ = false;
            if (epoch != flashCaptureEpoch_)
                return;
            host_.projectState.setFlashGzWithBase64(std::move(movedGz), std::move(movedB64));
            host_.refreshState();
        });
    });
}

void EmulatorController::stop(bool captureFlashFirst)
{
    if (captureFlashFirst && emulated_ != nullptr)
        captureFlash();
    host_.synth.disconnect();
    host_.setLatencySamples(0);
    setEngine(nullptr);
}

juce::String EmulatorController::start(const juce::File& firmware)
{
    if (emulated_ != nullptr)
        stop(true);
    std::unique_ptr<EmulatedSoundEngine> engine;
    try {
        const auto fw = g2emu::Firmware::load(firmware.getFullPathName().toStdString());
        if (fw.code() == nullptr) {
            const juce::String msg = "no G2 OS in " + firmware.getFileName();
            lastError_ = msg;
            return msg;
        }
        const auto saveTo = host_.isStandalone ? EmulatedSoundEngine::defaultFlashFile() : juce::File();
        auto flash = startingFlash();
        emulatedFresh_ = g2emu::newMemory(flash);
        engine = std::make_unique<EmulatedSoundEngine>(fw, std::move(flash), saveTo, chosenExpansion(),
                                                       chosenExpansionThreads());
    } catch (const std::exception& e) {
        const juce::String msg = juce::String("the emulated G2 cannot start: ") + e.what();
        lastError_ = msg;
        return msg;
    }
    lastError_.clear();
    emulatorFirmware_ = firmware;
    engine->setBuffer(chosenBuffer());
    const double preparedRate = host_.sampleRate > 0 ? host_.sampleRate : 48000.0;
    const int preparedBlock = host_.blockSize;
    engine->prepare(preparedRate, preparedBlock);
    engine->setMixOut34(host_.mixOut34.load());
    engine->setMic(host_.micInput.load(), host_.micLevel.load());
    engine->machine().panelAnalog(g2emu::PanelAnalog::MasterLevel, host_.masterLevel.load());
    engine->machine().panelAnalog(g2emu::PanelAnalog::ModWheel, host_.modWheel.load());
    engine->machine().panelAnalog(g2emu::PanelAnalog::GlobalWheel1, host_.globalWheel1.load());
    engine->machine().panelAnalog(g2emu::PanelAnalog::GlobalWheel2, host_.globalWheel2.load());
    host_.pitchStick = 0.5f;
    flashSeen_ = engine->flashChanges();
    attachLink(*engine);
    emulatedSentGeneration_ = -1;
    emulatedLocal_ = false;
    emulatorWanted_ = true;
    dropoutsShown_ = 0;
    host_.liveMidi.clear();
    {
        const juce::ScopedLock lock(host_.callbackLock);
        const double currentRate = host_.sampleRate > 0 ? host_.sampleRate : 48000.0;
        if (std::abs(currentRate - preparedRate) > 0.5 || host_.blockSize != preparedBlock)
            engine->prepare(currentRate, host_.blockSize);
        host_.setLatencySamples(engine->latencySamples());
        std::swap(emulated_, engine);
    }
    if (!host_.isStandalone && !emulatedFresh_ && host_.projectState.flashGz().getSize() == 0)
        captureFlash();
    host_.refreshState();
    return {};
}

void EmulatorController::onSynthChanged()
{
    using Kind = g2ui::SynthSync::Kind;
    if (emulated_ != nullptr && host_.synth.kind() != Kind::Emulated) {
        captureFlash();
        emulatorWanted_ = false;
        lastError_.clear();
        host_.setLatencySamples(0);
        setEngine(nullptr);
        host_.refreshState();
    }
    if (emulated_ != nullptr)
        emulated_->setTransferMuted(host_.synth.bulkTransferActive());
    if (host_.synth.kind() == Kind::Emulated && host_.synth.ready() && !emulatedLocal_) {
        emulatedLocal_ = true;
        applySynthSettings();
    }
    if (!host_.synth.bulkTransferActive()
        && g2io::emulatorSendsDocument(host_.synth.kind() == Kind::Emulated, host_.synth.ready(), host_.synth.bound(),
                                       host_.document.generation(), emulatedSentGeneration_)) {
        emulatedSentGeneration_ = host_.document.generation();
        if (host_.document.isPerformance())
            host_.synth.sendPerformance();
        else
            host_.synth.sendPatchAlone();
    }
}

void EmulatorController::onStateLoaded(bool hasProjectFlash)
{
    if (emulated_ != nullptr && (!emulatorWanted_ || hasProjectFlash)) {
        host_.setLatencySamples(0);
        setEngine(nullptr);
        host_.synth.disconnect();
    }
    autoStart();
}

void EmulatorController::checkCapture()
{
    const auto folder = EmulatedSoundEngine::defaultFlashFile().getParentDirectory();
    const auto rate = host_.sampleRate > 0 ? host_.sampleRate : 48000.0;
    if (!capturing_ && folder.getChildFile("capture").existsAsFile()) {
        folder.getChildFile("capture").deleteFile();
        const auto seconds = juce::jlimit(1, 120, juce::SystemStats::getEnvironmentVariable("G2FRESH_CAPTURE_SECONDS", "20").getIntValue());
        capture_.assign(static_cast<std::size_t>(rate * seconds) * 2, 0.0f);
        captured_ = 0;
        captureMissing_ = emulated_ != nullptr ? emulated_->framesMissing() : 0;
        capturing_.store(true, std::memory_order_release);
        return;
    }
    if (!capturing_ || captured_.load(std::memory_order_acquire) < capture_.size() / 2)
        return;
    capturing_ = false;
    const auto missing = (emulated_ != nullptr ? emulated_->framesMissing() : 0) - captureMissing_;
    const auto file = juce::File::getSpecialLocation(juce::File::userDesktopDirectory).getChildFile("G2-extended capture.wav");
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
    file.withFileExtension(".txt").replaceWithText("sample rate " + juce::String(rate) + ", block " + juce::String(host_.blockSize)
                                                   + ", wrapper " + juce::String(host_.wrapperType)
                                                   + ", 96 kHz frames missing during the capture: " + juce::String(missing)
                                                   + (emulated_ != nullptr ? "\n" + emulated_->diagnostics() : juce::String())
                                                   + "\n");
}

void EmulatorController::recordAudioCapture(const juce::AudioBuffer<float>& buffer, int outs)
{
    if (!capturing_.load(std::memory_order_acquire))
        return;
    const auto at = captured_.load(std::memory_order_relaxed);
    const auto n = (std::min<std::size_t>)(static_cast<std::size_t>(buffer.getNumSamples()), capture_.size() / 2 - at);
    for (std::size_t i = 0; i < n; ++i)
        for (int c = 0; c < 2; ++c)
            capture_[(at + i) * 2 + static_cast<std::size_t>(c)] = buffer.getSample((std::min)(c, outs - 1), static_cast<int>(i));
    captured_.store(at + n, std::memory_order_release);
}

void EmulatorController::tick1Hz()
{
    checkCapture();
    if (emulated_ == nullptr)
        return;
    applyBuffer();
    if (const int d = dropouts(); d != dropoutsShown_) {
        dropoutsShown_ = d;
        host_.synth.sendChangeMessage();
    }
    if (host_.synth.kind() == g2ui::SynthSync::Kind::Emulated && host_.synth.linkFailed()) {
        emulatedSentGeneration_ = -1;
        emulatedLocal_ = false;
        host_.synth.restartLink();
        return;
    }
    if (emulatedFresh_ || flashCompressing_ || host_.synth.bulkTransferActive())
        return;
    const auto changes = emulated_->flashChanges();
    if (changes == flashSeen_) {
        flashQuiet_ = 0;
        return;
    }
    if (++flashQuiet_ < 2)
        return;
    flashQuiet_ = 0;
    captureFlashAsync();
}

void EmulatorController::midiIn(std::span<const std::uint8_t> bytes)
{
    if (emulated_ != nullptr)
        emulated_->machine().midiIn(bytes);
}

g2ui::PanelSnapshot EmulatorController::panelSnapshot() const
{
    g2ui::PanelSnapshot s;
    if (emulated_ == nullptr)
        return s;
    const auto p = emulated_->machine().panel();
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
        if (const auto u = toUiLed(static_cast<g2emu::PanelLed>(i)); u != g2ui::PanelLed::Count)
            s.leds[static_cast<std::size_t>(u)] = p.leds[static_cast<std::size_t>(i)] ? 1.0f : 0.0f;
    for (auto l : {g2ui::PanelLed::ModWheel, g2ui::PanelLed::GlobalWheel1, g2ui::PanelLed::GlobalWheel2})
        s.leds[static_cast<std::size_t>(l)] = 1.0f;
    for (std::size_t k = 0; k < s.rings.size(); ++k)
        for (const bool on : p.rings[k])
            s.rings[k].push_back(on ? 1.0f : 0.0f);
    return s;
}

void EmulatorController::panelButton(g2ui::PanelButton button, bool down)
{
    if (emulated_ == nullptr)
        return;
    if (const auto b = toEmuButton(button))
        emulated_->machine().panelButton(*b, down);
}

void EmulatorController::panelEncoder(int encoder, int steps)
{
    if (emulated_ == nullptr)
        return;
    if (encoder >= 0 && encoder < g2emu::PanelEncoderCount)
        emulated_->machine().panelEncoder(static_cast<g2emu::PanelEncoder>(encoder), steps);
}

void EmulatorController::panelAnalog(g2ui::PanelAnalog control, float value)
{
    if (emulated_ == nullptr)
        return;
    if (const auto e = toEmuAnalog(control))
        emulated_->machine().panelAnalog(*e, value);
}

bool EmulatorController::panelKey(int midiNote, bool down, float velocity)
{
    if (emulated_ == nullptr)
        return false;
    const int key = midiNote - 36;
    if (key < 0 || key > 60)
        return false;
    const int vel = std::clamp(static_cast<int>(std::lround(velocity * 127)), 1, 127);
    host_.liveMidi.noteEvent(midiNote, down, vel, false);
    emulated_->machine().panelKey(key, down, vel);
    return true;
}
