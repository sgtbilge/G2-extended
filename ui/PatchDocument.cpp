#include "PatchDocument.h"

#include "CableLayout.h"
#include "g2/firmware.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace g2ui {

namespace {

std::size_t approximateAreaBytes(const g2::Area& area)
{
    std::size_t bytes = area.modules.size() * sizeof(g2::Module) + area.cables.size() * sizeof(g2::Cable);
    for (const auto& m : area.modules) {
        bytes += m.name.capacity() + m.modes.capacity();
        for (const auto& vp : m.params)
            bytes += vp.capacity();
    }
    return bytes;
}

std::size_t approximatePatchBytes(const g2::Patch& p)
{
    std::size_t bytes = sizeof(g2::Patch) + approximateAreaBytes(p.va) + approximateAreaBytes(p.fx);
    bytes += p.knobs.capacity() * sizeof(std::optional<g2::KnobAssign>);
    bytes += p.morphs.capacity() * sizeof(g2::MorphVariation);
    bytes += p.controllers.capacity() * sizeof(g2::CtrlAssign);
    bytes += p.notes.capacity();
    for (const auto& s : p.settings) {
        for (const auto& vp : s.params)
            bytes += vp.capacity();
    }
    return bytes;
}

} // namespace

// An undo step holds the edited patch before and after the edit (and, in a
// performance, its slot), plus the recorded molecules (g2/live.hpp).
// External live edits (synth panel, tablet, DAW automation) are rebased into
// stored steps so undoing an editor action preserves them (X-14), and each step
// reports its approximate byte footprint to JUCE's UndoManager budget (X-22).
class PatchDocument::Step : public juce::UndoableAction {
public:
    Step(PatchDocument& doc, int slot, int historySlot, g2::Patch before, g2::Patch after, g2::live::Edit edit)
        : doc_(doc),
          slot_(slot),
          historySlot_(historySlot),
          before_(std::move(before)),
          after_(std::move(after)),
          edit_(std::move(edit))
    {
        recomputeBytes();
        doc_.registerStep(historySlot_, this);
    }

    ~Step() override
    {
        doc_.unregisterStep(historySlot_, this);
    }

    bool perform() override
    {
        doc_.replace(slot_, after_, &edit_, false);
        return true;
    }
    bool undo() override
    {
        doc_.replace(slot_, before_, &edit_, true);
        return true;
    }
    int getSizeInUnits() override
    {
        return static_cast<int>(std::clamp<std::size_t>(bytes_, 256u, 4u * 1024u * 1024u));
    }

    std::size_t bytes() const { return bytes_; }

    void setAfter(g2::Patch after)
    {
        after_ = std::move(after);
        recomputeBytes();
    }
    void addEdit(const g2::live::Edit& more) { edit_.append(more); }

    // Rebase an external live edit (synth panel / tablet / DAW automation) onto both
    // snapshots so undoing or redoing this step preserves the live change (X-14).
    void rebaseLive(const std::function<void(g2::Patch&)>& edit)
    {
        auto applyBestEffort = [&](g2::Patch& target) {
            g2::Patch copy = target;
            try {
                edit(copy);
                target = std::move(copy);
            } catch (...) {
                // Target snapshot may predate or lack the module touched by the live edit.
            }
        };
        applyBestEffort(before_);
        applyBestEffort(after_);
        recomputeBytes();
    }

private:
    void recomputeBytes()
    {
        bytes_ = sizeof(Step) + approximatePatchBytes(before_) + approximatePatchBytes(after_);
    }

    PatchDocument& doc_;
    int slot_;
    int historySlot_;
    g2::Patch before_, after_;
    g2::live::Edit edit_;
    std::size_t bytes_ = 0;
};

PatchDocument::PatchDocument()
    : patch_(g2::Patch::makeDefault())
{
    setMaxUndoHistoryBytes(kMaxUndoBytesPerSlot);
}

void PatchDocument::setMaxUndoHistoryBytes(std::size_t maxBytes)
{
    maxUndoBytes_ = std::clamp<std::size_t>(maxBytes, 4096u, 64u * 1024u * 1024u);
    for (auto& u : undo_)
        u.setMaxNumberOfStoredUnits(static_cast<int>(maxUndoBytes_), 4);
}

void PatchDocument::registerStep(int historySlot, Step* step)
{
    if (historySlot >= 0 && historySlot < 4 && step)
        liveSteps_[static_cast<std::size_t>(historySlot)].push_back(step);
}

void PatchDocument::unregisterStep(int historySlot, Step* step)
{
    if (historySlot >= 0 && historySlot < 4 && step) {
        auto& v = liveSteps_[static_cast<std::size_t>(historySlot)];
        v.erase(std::remove(v.begin(), v.end(), step), v.end());
    }
    if (lastStep_ == step)
        lastStep_ = nullptr;
}

void PatchDocument::rebaseLiveSteps(int historySlot, const std::function<void(g2::Patch&)>& edit)
{
    if (historySlot < 0 || historySlot >= 4)
        return;
    for (Step* step : liveSteps_[static_cast<std::size_t>(historySlot)])
        step->rebaseLive(edit);
}

void PatchDocument::replace(int slot, const g2::Patch& p, const g2::live::Edit* edit, bool undo)
{
    if (perf_) {
        perf_->slots[static_cast<std::size_t>(slot)] = p;
        slot_ = slot; // show the slot an undo/redo touched
    } else {
        patch_ = p;
    }
    if (auto& f = focus_[static_cast<std::size_t>(perf_ ? slot : 0)]; !g2::focus::exists(p, f))
        f = g2::focus::kDefault;
    dirty_ = true;
    edited(slot, edit, undo);
    sendChangeMessage();
}

void PatchDocument::resetHistory()
{
    focus_.fill(g2::focus::kDefault); // a new or loaded document (CPatch::CPatch @000d96d4)
    cablesShown_.fill(true);
    ++generation_;
    for (auto& u : undo_)
        u.clearUndoHistory();
    endCoalescing();
    lastStep_ = nullptr;
}

void PatchDocument::setSlot(int slot)
{
    if (!perf_)
        return;
    endCoalescing();
    lastStep_ = nullptr;
    slot_ = juce::jlimit(0, 3, slot);
    perf_->header.focusedSlot = static_cast<std::uint8_t>(slot_);
    variation_ = juce::jlimit(0, g2::kUserVariations - 1, static_cast<int>(patch().header.activeVariation));
    sendChangeMessage();
}

bool PatchDocument::perform(const juce::String& name, const std::function<void(g2::Patch&)>& edit,
                            juce::String* error)
{
    endCoalescing();
    g2::Patch next = patch();
    // The edit works on a copy: whatever it throws leaves the document as it
    // was. It records what a synth gets.
    g2::live::Edit recorded;
    try {
        g2::live::Recorder recorder;
        edit(next);
        recorded = recorder.edit();
    } catch (const std::exception& e) {
        if (error)
            *error = e.what();
        return false;
    }
    const int histSlot = perf_ ? slot_ : 0;
    history().beginNewTransaction(name);
    auto* step = new Step(*this, slot_, histSlot, patch(), std::move(next), std::move(recorded));
    if (!history().perform(step, name))
        return false;
    lastStep_ = step;
    return true;
}

bool PatchDocument::performCoalesced(const juce::String& key, const std::function<void(g2::Patch&)>& edit)
{
    if (key != coalesceKey_ || !lastStep_ || !history().canUndo()) {
        const bool ok = perform(key, edit);
        coalesceKey_ = key;
        return ok;
    }
    // Extend the last step: keep its "before", replace its "after".
    g2::Patch next = patch();
    g2::live::Edit recorded;
    try {
        g2::live::Recorder recorder;
        edit(next);
        recorded = recorder.edit();
    } catch (const std::exception&) {
        return false;
    }
    lastStep_->setAfter(next);
    lastStep_->addEdit(recorded);
    replace(slot_, next, &recorded);
    return true;
}

bool PatchDocument::performLive(const std::function<void(g2::Patch&)>& edit)
{
    g2::Patch next = patch();
    try {
        edit(next);
    } catch (const std::exception&) {
        return false;
    }
    // Rebase live changes into stored undo/redo steps so future Undo/Redo preserves them (X-14).
    rebaseLiveSteps(perf_ ? slot_ : 0, edit);
    replace(slot_, next);
    return true;
}

bool PatchDocument::performMomentary(const std::function<void(g2::Patch&)>& edit)
{
    g2::Patch next = patch();
    try {
        edit(next);
    } catch (const std::exception&) {
        return false;
    }
    const bool wasDirty = dirty_;
    replace(slot_, next);
    dirty_ = wasDirty;
    // The press must reach the synth before the release: no coalescing.
    sendSynchronousChangeMessage();
    return true;
}

bool PatchDocument::performLiveOnSlot(int slot, const std::function<void(g2::Patch&)>& edit)
{
    if (!perf_ || slot == slot_)
        return performLive(edit);
    if (!juce::isPositiveAndBelow(slot, 4))
        return false;
    g2::Patch next = perf_->slots[static_cast<std::size_t>(slot)];
    try {
        edit(next);
    } catch (const std::exception&) {
        return false;
    }
    perf_->slots[static_cast<std::size_t>(slot)] = std::move(next);
    rebaseLiveSteps(slot, edit);
    dirty_ = true;
    edited(slot);
    sendChangeMessage();
    return true;
}

void PatchDocument::loadPatch(const g2::Patch& patch, const juce::String& name)
{
    resetHistory();
    perf_.reset();
    patch_ = patch;
    slot_ = 0;
    file_ = juce::File();
    name_ = juce::String(g2::edit::modularName(name.toStdString()));
    variation_ = juce::jlimit(0, g2::kUserVariations - 1, static_cast<int>(patch_.header.activeVariation));
    dirty_ = false;
    loadReport_.clear();
    convertedFrom_ = 0;
    sendChangeMessage();
}

void PatchDocument::loadPerformance(const g2::Performance& perf, const juce::String& name)
{
    resetHistory();
    perf_ = perf;
    perfName_ = juce::String(g2::edit::modularName(name.toStdString()));
    slot_ = juce::jlimit(0, 3, static_cast<int>(perf_->header.focusedSlot));
    file_ = juce::File();
    variation_ = juce::jlimit(0, g2::kUserVariations - 1, static_cast<int>(patch().header.activeVariation));
    dirty_ = false;
    loadReport_.clear();
    convertedFrom_ = 0;
    sendChangeMessage();
}

bool PatchDocument::undo()
{
    endCoalescing();
    lastStep_ = nullptr;
    return history().undo();
}

bool PatchDocument::redo()
{
    endCoalescing();
    lastStep_ = nullptr;
    return history().redo();
}

std::size_t PatchDocument::undoHistoryBytes() const
{
    const auto& steps = liveSteps_[static_cast<std::size_t>(perf_ ? slot_ : 0)];
    std::size_t total = 0;
    for (const Step* s : steps)
        total += s->bytes();
    return total;
}

void PatchDocument::setVariation(int v)
{
    // Choosing a variation also leaves the Mutator's audition variation.
    variation_ = juce::jlimit(0, g2::kUserVariations - 1, v);
    // The selected variation is saved with the patch, like in the original editor.
    auto& header = perf_ ? perf_->slots[static_cast<std::size_t>(slot_)].header : patch_.header;
    header.activeVariation = static_cast<std::uint8_t>(variation_);
    edited(slot_);
    sendChangeMessage();
}

void PatchDocument::setFocus(const g2::focus::Focus& f)
{
    const int slot = perf_ ? slot_ : 0;
    auto& now = focus_[static_cast<std::size_t>(slot)];
    if (f == now || !g2::focus::exists(patch(), f))
        return;
    now = f;
    if (editListener_)
        editListener_->paramFocused(slot, f);
    sendChangeMessage();
}

void PatchDocument::toggleCablesShown()
{
    auto& shown = cablesShown_[static_cast<std::size_t>(perf_ ? slot_ : 0)];
    shown = !shown;
    sendChangeMessage();
}

void PatchDocument::setFocusedMorphGroup(int group)
{
    group = juce::jlimit(0, g2::kMorphGroups - 1, group);
    if (group == morphGroup_)
        return;
    morphGroup_ = group;
    sendChangeMessage();
}

int PatchDocument::focusedVariation() const
{
    const auto& p = patch();
    if (p.header.activeVariation == g2::kAuditionVariation && g2::edit::hasAuditionVariation(p))
        return g2::kAuditionVariation;
    return variation_;
}

void PatchDocument::setFile(const juce::File& f)
{
    file_ = f;
    if (f != juce::File()) {
        // As the original names a patch or performance after its file
        // (Utils::MakePatchNameFromFileName).
        const auto name = juce::String(g2::edit::modularName(f.getFileNameWithoutExtension().toStdString()));
        (perf_ ? perfName_ : name_) = name;
    }
    edited(slot_);
    sendChangeMessage();
}

void PatchDocument::setPerformanceName(const juce::String& name)
{
    const auto trimmed = juce::String(g2::edit::modularName(name.trim().toStdString())).trim();
    if (trimmed.isEmpty() || trimmed == perfName_)
        return;
    perfName_ = trimmed;
    dirty_ = true;
    sendChangeMessage();
}

void PatchDocument::markSaved()
{
    bool differs = false;
    if (file_ != juce::File()) {
        juce::MemoryBlock onDisk;
        try {
            const auto bytes = saveBytes();
            differs = !file_.loadFileAsData(onDisk) || onDisk.getSize() != bytes.size()
                   || std::memcmp(onDisk.getData(), bytes.data(), bytes.size()) != 0;
            // An old file not saved since it was converted: the document is
            // what the file converts to.
            if (differs && convertedFrom_ != 0 && onDisk.getSize() > 0) {
                const auto* p = static_cast<const std::uint8_t*>(onDisk.getData());
                const auto converted = g2::load(std::vector<std::uint8_t>(p, p + onDisk.getSize()), {true});
                const auto* perf = std::get_if<g2::Performance>(&converted.content);
                differs = (perf ? g2::savePerformance(*perf) : g2::savePatch(std::get<g2::Patch>(converted.content))) != bytes;
            }
        } catch (const std::exception&) {
            differs = true;
        }
    }
    dirty_ = differs;
    sendChangeMessage();
}

juce::String PatchDocument::name() const
{
    if (perf_)
        return fromG2Bytes(perf_->header.slots[static_cast<std::size_t>(slot_)].patchName);
    return name_;
}

void PatchDocument::setName(const juce::String& name)
{
    const auto trimmed = juce::String(g2::edit::modularName(name.trim().toStdString())).trim();
    if (trimmed.isEmpty() || trimmed == this->name())
        return;
    if (perf_)
        perf_->header.slots[static_cast<std::size_t>(slot_)].patchName = trimmed.toStdString();
    else
        name_ = trimmed;
    dirty_ = true;
    edited(slot_);
    sendChangeMessage();
}

void PatchDocument::newPatch()
{
    resetHistory();
    patch_ = g2::Patch::makeDefault();
    perf_.reset();
    slot_ = 0;
    variation_ = 0;
    file_ = juce::File();
    name_ = g2::kNewPatchName;
    dirty_ = false;
    loadReport_.clear();
    convertedFrom_ = 0;
    sendChangeMessage();
}

void PatchDocument::newPerformance()
{
    resetHistory();
    perf_ = g2::Performance::makeNew();
    perfName_ = g2::kNewPerformanceName;
    slot_ = 0;
    variation_ = 0;
    file_ = juce::File();
    dirty_ = false;
    convertedFrom_ = 0;
    sendChangeMessage();
}

void PatchDocument::editPerformance(const std::function<void(g2::file::PerfHeader&)>& edit)
{
    if (!perf_)
        return;
    edit(perf_->header);
    dirty_ = true;
    sendChangeMessage();
}

void PatchDocument::editGlobalKnobs(const std::function<void(g2::Performance&)>& edit)
{
    if (!perf_)
        return;
    edit(*perf_);
    dirty_ = true;
    sendChangeMessage();
}

void PatchDocument::loadBytes(const std::vector<std::uint8_t>& bytes, bool ignoreChecksum)
{
    auto loaded = g2::load(bytes, {ignoreChecksum});
    resetHistory();
    embeddedNameFiltered_ = false;
    convertedFrom_ = loaded.convertedFrom;
    if (auto* perf = std::get_if<g2::Performance>(&loaded.content)) {
        perf_ = std::move(*perf);
        slot_ = juce::jlimit(0, 3, static_cast<int>(perf_->header.focusedSlot));
    } else {
        perf_.reset();
        patch_ = std::move(std::get<g2::Patch>(loaded.content));
        slot_ = 0;
        if (!loaded.embeddedName.empty()) {
            const auto filtered = g2::edit::modularBytes(loaded.embeddedName.substr(0, kMaxNameLength));
            if (filtered != loaded.embeddedName.substr(0, kMaxNameLength))
                embeddedNameFiltered_ = true;
            name_ = juce::String(filtered);
        }
    }
    variation_ = juce::jlimit(0, g2::kUserVariations - 1, static_cast<int>(patch().header.activeVariation));
    dirty_ = false;
    repairLoaded();
    sendChangeMessage();
}

void PatchDocument::repairLoaded()
{
    // As the original loads a file: the controller and morph maps are
    // validated and repaired (CCtrlMap/CMorphMap::ValidateAndRepairMap, "Ctrl
    // assignment problem", "Morph assignment problem") and module names are
    // filtered to the G2 characters (CModule::SetName).
    bool ctrl = false, morph = false, names = false;
    auto fix = [&](g2::Patch& p) {
        ctrl = g2::edit::repairMidiCcs(p) || ctrl;
        morph = g2::edit::repairMorphs(p) || morph;
        names = g2::edit::filterLoadedNames(p) || names;
    };
    if (perf_)
        for (auto& slot : perf_->slots)
            fix(slot);
    else
        fix(patch_);
    if (embeddedNameFiltered_)
        names = true;
    juce::StringArray report;
    if (ctrl)
        report.add("Ctrl assignment problem: invalid MIDI controller assignments were removed");
    if (morph)
        report.add("Morph assignment problem: morphs of parameters the patch does not have were removed");
    if (names)
        report.add("characters a G2 cannot show were replaced by spaces in names");
    loadReport_ = report.joinIntoString("; ");
}

juce::String PatchDocument::layoutJson() const
{
    std::vector<std::pair<int, const g2::Patch*>> patches;
    if (perf_)
        for (int i = 0; i < 4; ++i)
            patches.emplace_back(i, &perf_->slots[static_cast<std::size_t>(i)]);
    else
        patches.emplace_back(0, &patch_);
    return cablelayout::toJson(patches);
}

void PatchDocument::applyLayoutJson(const juce::String& json)
{
    const int shaped = cablelayout::apply(json, [this](int slot) -> g2::Patch* {
        if (perf_)
            return juce::isPositiveAndBelow(slot, 4) ? &perf_->slots[static_cast<std::size_t>(slot)] : nullptr;
        return slot == 0 ? &patch_ : nullptr;
    });
    if (shaped > 0)
        sendChangeMessage();
}

std::vector<std::uint8_t> PatchDocument::saveBytes() const
{
    if (perf_) {
        g2::Performance copy = *perf_;
        const auto req = g2::firmware::analyze(copy);
        copy.textHeader = g2::firmware::withFirmwareInfoHeader(copy.textHeader, g2::file::FileType::Performance, req);
        return g2::savePerformance(copy);
    }
    g2::Patch copy = patch_;
    const auto req = g2::firmware::analyze(copy);
    copy.textHeader = g2::firmware::withFirmwareInfoHeader(copy.textHeader, g2::file::FileType::Patch, req);
    return g2::savePatch(copy);
}

} // namespace g2ui
