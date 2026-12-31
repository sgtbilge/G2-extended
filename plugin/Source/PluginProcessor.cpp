#include "PluginProcessor.h"

#include "AudioIo.h"
#include "EmulatorFollow.h"
#include "ModulePainter.h"
#include "PluginEditor.h"
#include "Skin.h"

#include <algorithm>
#include <utility>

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
#if G2FRESH_EMULATOR
    projectState_.emulated = emu_ ? emu_->wanted() : emulatorWanted_;
#else
    projectState_.emulated = emulatorWanted_;
#endif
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
#if G2FRESH_EMULATOR
    emu_ = std::make_unique<EmulatorController>(EmulatorController::Host{
        document_,
        synth_,
        projectState_,
        liveMidi_,
        getCallbackLock(),
        sampleRate_,
        blockSize_,
        hostClockOn_,
        mixOut34_,
        micInput_,
        masterLevel_,
        micLevel_,
        modWheel_,
        globalWheel1_,
        globalWheel2_,
        pitchStick_,
        wrapperType == wrapperType_Standalone,
        static_cast<int>(wrapperType),
        [this](int samples) { setLatencySamples(samples); },
        [this] { refreshState(); },
        [this](g2ui::PanelAnalog ctrl, float val) { panelAnalog(ctrl, val); },
    });
#endif
    stateBytes_ = encodeState();
    document_.addChangeListener(this);
    automation_ = std::make_unique<AutomationBank>(*this, document_);
    midiOut_.onChange = [this] {
        hwPanel_.updateUsbNoteBridge(hasEmulatorRunning());
        refreshState();
    };
    synth_.onBeforeTick = [this] { hwPanel_.drainUsbMidi(hasEmulatorRunning()); };
    synth_.addChangeListener(this);
#if G2FRESH_EMULATOR
    emu_->scheduleAutoStart();
    startTimer(1000);
#endif
}

G2EditorProcessor::~G2EditorProcessor()
{
    stopTimer();
    stateRefreshTimer_.stopTimer();
    flushStateIfDirty();
    synth_.onBeforeTick = nullptr;
    hwPanel_.reset(hasEmulatorRunning());
    synth_.removeChangeListener(this);
    document_.removeChangeListener(this);
    synth_.disconnect(); // disconnect emulated link before EmulatorController destroys the engine
#if G2FRESH_EMULATOR
    emu_.reset();
#endif
}

#if G2FRESH_EMULATOR
void G2EditorProcessor::setMixOut34(bool on)
{
    mixOut34_ = on;
    emu_->setMixOut34(on);
    refreshState();
}

void G2EditorProcessor::setMicInput(bool on)
{
    micInput_ = on;
    emu_->setMic(on, micLevel_);
    refreshState();
}

void G2EditorProcessor::setHostClock(bool on)
{
    hostClockOn_ = on;
    resetClock_ = true;
    emu_->applySynthSettings();
    refreshState();
}

void G2EditorProcessor::timerCallback()
{
    emu_->tick1Hz();
}
#else
void G2EditorProcessor::timerCallback() {}
#endif

float G2EditorProcessor::masterLevel() const
{
    if (hwPanel_.active(hasEmulatorRunning()) && synth_.ready())
        return hwPanel_.masterLevel();
    return masterLevel_;
}

float G2EditorProcessor::modWheel() const
{
    return hwPanel_.active(hasEmulatorRunning()) ? hwPanel_.modWheel() : modWheel_.load();
}

float G2EditorProcessor::globalWheel1() const
{
    return hwPanel_.active(hasEmulatorRunning()) ? hwPanel_.globalWheel1() : globalWheel1_.load();
}

float G2EditorProcessor::globalWheel2() const
{
    return hwPanel_.active(hasEmulatorRunning()) ? hwPanel_.globalWheel2() : globalWheel2_.load();
}

void G2EditorProcessor::emulatorMidi(std::span<const std::uint8_t> bytes)
{
    liveMidi_.processRaw(bytes.data(), bytes.size());
#if G2FRESH_EMULATOR
    if (emu_->running()) {
        emu_->midiIn(bytes);
        return;
    }
#endif
    midiOut_.sendNow(bytes);
}

g2ui::PanelSnapshot G2EditorProcessor::panel() const
{
#if G2FRESH_EMULATOR
    if (emu_->running())
        return emu_->panelSnapshot();
#endif
    if (hwPanel_.active(false))
        return hwPanel_.snapshot();
    return {};
}

void G2EditorProcessor::panelButton(g2ui::PanelButton button, bool down)
{
#if G2FRESH_EMULATOR
    if (emu_->running()) {
        emu_->panelButton(button, down);
        return;
    }
#endif
    if (hwPanel_.active(false))
        hwPanel_.handleButton(button, down);
}

void G2EditorProcessor::panelEncoder(int encoder, int steps)
{
#if G2FRESH_EMULATOR
    if (emu_->running()) {
        emu_->panelEncoder(encoder, steps);
        return;
    }
#endif
    if (hwPanel_.active(false))
        hwPanel_.handleEncoder(encoder, steps);
}

void G2EditorProcessor::panelAnalog(g2ui::PanelAnalog control, float value)
{
    using U = g2ui::PanelAnalog;
    if (hwPanel_.active(hasEmulatorRunning())) {
        hwPanel_.handleAnalog(control, value);
        return;
    }

    if (control == U::MasterLevel) {
        masterLevel_ = std::clamp(value, 0.0f, 1.0f);
        scheduleStateRefresh();
    }
    bool panelCtrlChanged = false;
    if (control == U::PitchStick) {
        pitchStick_ = std::clamp(value, 0.0f, 1.0f);
        panelCtrlChanged = true;
    }
    if (control == U::ModWheel) {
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
    if (panelCtrlChanged)
        emu_->syncNetworkWheels();
#else
    juce::ignoreUnused(panelCtrlChanged);
#endif
    if (control == U::MicLevel) {
        micLevel_ = std::clamp(value, 0.0f, 1.0f);
#if G2FRESH_EMULATOR
        emu_->setMic(micInput_, micLevel_);
#endif
        scheduleStateRefresh();
        return;
    }
#if G2FRESH_EMULATOR
    emu_->panelAnalog(control, value);
#endif
}

bool G2EditorProcessor::panelKey(int midiNote, bool down, float velocity)
{
#if G2FRESH_EMULATOR
    if (emu_->running())
        return emu_->panelKey(midiNote, down, velocity);
#endif
    if (hwPanel_.active(false))
        return hwPanel_.handleKey(midiNote, down, velocity);
    return false;
}

void G2EditorProcessor::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    if (source == &synth_) {
        if (synth_.kind() != lastSynthKind_) {
            hwPanel_.reset(hasEmulatorRunning());
            liveMidi_.clear();
            pitchStick_ = 0.5f;
            lastSynthKind_ = synth_.kind();
        }
#if G2FRESH_EMULATOR
        emu_->onSynthChanged();
        emulatorWanted_ = emu_->wanted();
#endif
        hwPanel_.updateUsbNoteBridge(hasEmulatorRunning());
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
    if (appliedStateLoadSeq_ != stateLoadSeq_.load(std::memory_order_acquire))
        return;
    if (preserveCorruptState_) {
        if (document_.generation() == preservedStateGeneration_)
            return;
        preserveCorruptState_ = false;
    }
    std::vector<std::uint8_t> bytes;
    try {
        bytes = encodeState();
    } catch (const std::exception& e) {
        DBG("G2-extended: cannot encode the state: " << e.what());
        return;
    }
    const juce::SpinLock::ScopedLockType lock(stateLock_);
    stateBytes_ = std::move(bytes);
}

void G2EditorProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    midiOut_.prepare(sampleRate);
    clockMidi_.ensureSize(4096);
    resetClock_ = true;
    const juce::ScopedLock lock(getCallbackLock());
    sampleRate_ = sampleRate;
    blockSize_ = samplesPerBlock;
    inputs_.setSize(4, (std::max)(1, samplesPerBlock));
#if G2FRESH_EMULATOR
    if (auto* engine = emu_->engine()) {
        engine->prepare(sampleRate, samplesPerBlock);
        setLatencySamples(engine->latencySamples());
    }
#endif
}

bool G2EditorProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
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
    for (const auto meta : midi) {
        const auto m = meta.getMessage();
        const auto* raw = m.getRawData();
        const auto sz = static_cast<std::size_t>(m.getRawDataSize());
        liveMidi_.processRaw(raw, sz);
        hwPanel_.pushAudioMidi(raw, sz);
    }
    midiOut_.process(midi);
#if G2FRESH_EMULATOR
    if (auto* emulated = emu_->engine()) {
        emulated->setOffline(isNonRealtime());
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
        const int samples = buffer.getNumSamples();
        if (inputs_.getNumSamples() < samples)
            inputs_.setSize(4, samples, false, false, true);
        inputs_.clear();
        for (int bus = 0; bus < getBusCount(true); ++bus)
            for (int ch = 0; ch < getChannelCountOfBus(true, bus); ++ch)
                if (const int input = g2io::inputOf(bus, ch); input >= 0)
                    inputs_.copyFrom(input, 0, buffer, getChannelIndexInProcessBlockBuffer(true, bus, ch), 0, samples);
        const int outs = (std::min)(getTotalNumOutputChannels(), buffer.getNumChannels());
        juce::AudioBuffer<float> out(buffer.getArrayOfWritePointers(), outs, samples);
        emulated->render(out, *toG2, &inputs_);
        for (int c = outs; c < buffer.getNumChannels(); ++c)
            buffer.clear(c, 0, samples);
        midi.clear();
        emulated->takeMidiOut(midi);
        emu_->recordAudioCapture(buffer, outs);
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
        return;
    appliedStateLoadSeq_ = loadSeq;
    if (bytes.empty())
        return;
#if G2FRESH_EMULATOR
    emu_->invalidatePendingFlashCapture();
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
            document_.loadBytes(decoded.patchBytes, true);
        } catch (const std::exception& e) {
            problems.add(juce::String("Could not restore saved patch: ") + e.what());
        }
    } else {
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
            mixOut34_ = decoded.mixOut34;
            micLevel_ = static_cast<float>(decoded.micLevel);
            micInput_ = decoded.micInput;
            modWheel_ = static_cast<float>(decoded.modWheel);
            globalWheel1_ = static_cast<float>(decoded.globalWheel1);
            globalWheel2_ = static_cast<float>(decoded.globalWheel2);
#if G2FRESH_EMULATOR
            emu_->setWanted(emulatorWanted_);
            emu_->setMixOut34(mixOut34_);
            emu_->applyLoadedWheels();
#endif
        } catch (const std::exception& e) {
            problems.add(juce::String("Could not restore settings: ") + e.what());
        }

        projectState_.setFlashGzWithBase64(decoded.flashGz(), decoded.flashGzBase64());

#if G2FRESH_EMULATOR
        emu_->onStateLoaded(projectState_.flashGz().getSize() > 0);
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
        DBG("G2-extended: state restore warning: " << restoreWarning_);
    } else {
        refreshState();
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new G2EditorProcessor();
}
