// Keyboard shortcut routing and focus arrow-key handling for MainView (extracted from MainView.cpp, X-44).
#include "MainView.h"

#include "CableView.h"
#include "Dialogs.h"
#include "FocusKeys.h"
#include "HintOverlay.h"
#include "IncDec.h"
#include "PatchKeys.h"
#include "Skin.h"

#include "g2/edit.hpp"

#include <algorithm>

namespace g2ui {

bool MainView::keyPressed(const juce::KeyPress& key)
{
    const int code = key.getKeyCode();
    const bool repeat = heldKey_ == code;
    heldKey_ = code;
    // The module bar first, as the original hands every key to its toolbar first (CPatchView::HandleKeyDownUp
    // @000f93d4 -> CTBWindow::RouteKeySpec).
    if (!liveMode_ && browser_.routeKey(key, repeat))
        return true;
    // F5-F8 show the hint boxes while held (CPatchView::KeyHintView*; KeyBringDownHintViews on release).
    if (!liveMode_ && code >= juce::KeyPress::F5Key && code <= juce::KeyPress::F8Key && !key.getModifiers().isAnyModifierKeyDown()) {
        const auto mode = hintModeForKey(5 + (code - juce::KeyPress::F5Key));
        va_.setHintMode(mode);
        fx_.setHintMode(mode);
        return true;
    }
    // Esc aborts every drag (each one asked, none skipped), as CPatchView::KeyAbortDragOperations @000f7cde; an area's
    // own Esc comes to it first.
    if (code == juce::KeyPress::escapeKey && !liveMode_) {
        const bool divider = divider_.abortDrag(), va = va_.abortDrag(), fx = fx_.abortDrag();
        if (divider || va || fx)
            return true;
    }
    if (code == juce::KeyPress::spaceKey && !liveMode_ && !repeat) {
        const auto m = key.getModifiers();
#if JUCE_MAC
        const SpaceMods mods{m.isCtrlDown(), m.isShiftDown(), m.isAltDown(), m.isCommandDown()};
#else
        const SpaceMods mods{m.isCtrlDown(), m.isShiftDown(), m.isAltDown(), false};
#endif
        switch (spaceKey(mods)) {
        case SpaceAction::HideAll:
            doc_.toggleCablesShown();
            setStatus(doc_.cablesShown() ? "Cables shown" : "All cables hidden (Space shows them)");
            return true;
        case SpaceAction::Shake:
            va_.shakeCables();
            fx_.shakeCables();
            return true;
        case SpaceAction::None:
            break;
        }
    }
    if (code == juce::KeyPress::upKey || code == juce::KeyPress::downKey || code == juce::KeyPress::leftKey
        || code == juce::KeyPress::rightKey) {
        const auto arrow = code == juce::KeyPress::upKey     ? Arrow::Up
                         : code == juce::KeyPress::downKey   ? Arrow::Down
                         : code == juce::KeyPress::leftKey   ? Arrow::Left
                                                             : Arrow::Right;
        const auto m = key.getModifiers();
#if JUCE_MAC
        const FocusMods mods{m.isShiftDown(), m.isAltDown(), m.isCommandDown() || m.isCtrlDown()};
#else
        const FocusMods mods{m.isShiftDown(), m.isCtrlDown(), m.isAltDown()}; // the manual's Ctrl (p115)
#endif
        heldArrow_ = code;
        return focusKeyPressed(focusKey(arrow, mods, repeat, mutator_ && mutator_->isVisible()));
    }
    const auto cmd = juce::ModifierKeys::commandModifier;
    if (key == juce::KeyPress('z', cmd, 0))
        return doc_.undo(), true;
    if (key == juce::KeyPress('z', cmd | juce::ModifierKeys::shiftModifier, 0) || key == juce::KeyPress('y', cmd, 0))
        return doc_.redo(), true;
    if (key == juce::KeyPress('s', cmd, 0))
        return save(false), true;
    if (key == juce::KeyPress('s', cmd | juce::ModifierKeys::shiftModifier, 0))
        return save(true), true;
    if (key == juce::KeyPress('o', cmd, 0))
        return open(), true;
    if (key == juce::KeyPress('n', cmd, 0))
        return newPatch(), true;
    if (key == juce::KeyPress('b', cmd, 0))
        return showLibrary(), true;
    // Parameter Pages & Overview (classic Cmd+F, manual p125); Find a module is Shift+Cmd+F.
    if (key == juce::KeyPress('f', cmd, 0))
        return showParameterPages(), true;
    // Find a module (an addition; the original's Command+F is Parameter Pages, so Shift is added).
    if (key == juce::KeyPress('f', cmd | juce::ModifierKeys::shiftModifier, 0) && !liveMode_)
        return browser_.focusSearch(), true;
    if (key == juce::KeyPress('c', cmd, 0))
        return copySelection(false), true;
    if (key == juce::KeyPress('x', cmd, 0))
        return copySelection(true), true;
    if (key == juce::KeyPress('v', cmd, 0))
        return pasteClipboard(), true;
    if (key == juce::KeyPress('e', cmd, 0)) { // Paste Params (the original's Cmd-E)
        if (auto* a = areaWithSelection())
            a->pasteParams(AreaView::clipboard());
        return true;
    }
    if (key == juce::KeyPress('d', cmd, 0)) {
        if (auto* a = areaWithSelection())
            a->duplicateSelection();
        return true;
    }
    if (key == juce::KeyPress('a', cmd, 0))
        return activeArea().selectAll(), true;
    if (key == juce::KeyPress('=', cmd, 0) || key == juce::KeyPress('+', cmd, 0)
        || key == juce::KeyPress('=', cmd | juce::ModifierKeys::shiftModifier, 0))
        return setZoom(zoom_ * 1.25f), true;
    if (key == juce::KeyPress('g', cmd, 0)) {
        showSynthSettings();
        return true;
    }
    if (key == juce::KeyPress('l', cmd, 0)) {
        setLiveMode(!liveMode_);
        return true;
    }
    if (key == juce::KeyPress('-', cmd, 0))
        return setZoom(zoom_ / 1.25f), true;
    if (key == juce::KeyPress('0', cmd, 0))
        return setZoom(1.0f), true;
    if (key == juce::KeyPress('0', cmd | juce::ModifierKeys::shiftModifier, 0) || key == juce::KeyPress(')', cmd | juce::ModifierKeys::shiftModifier, 0))
        return zoomToFit(), true;
    // The original's Ctrl (Mac: Command) shortcuts G2fresh has the functions for (manual p116).
    if (key.getModifiers().isCommandDown() && !key.getModifiers().isAltDown() && !liveMode_) {
        const int k = key.getKeyCode();
        switch (commandKey(k > 0 && k < 128 ? static_cast<char>(k) : 0, key.getModifiers().isShiftDown())) {
        case CommandKey::PatchSettings:
            settings_.setCollapsed(!settings_.isCollapsed());
            return true;
        case CommandKey::PerformanceSettings:
            if (doc_.isPerformance())
                showPerformanceSettings(doc_, this);
            return true;
        case CommandKey::Textpad:
            showNotesWindow();
            return true;
        case CommandKey::UploadSlot:
            if (const int slot = synth_ != nullptr ? synth_->synthFocusedSlot() : -1; slot >= 0)
                confirmDiscard([this, slot] { synth_->getPatch(slot); });
            else
                setStatus("Get Patch: no G2 connected");
            return true;
        case CommandKey::None:
            break;
        }
    }
    // ⌘1 Dump One, ⌘2 Patch Mutator, ⌘3 Patch Adjuster, ⌘M Controller Snapshot (manual pp. 113-125).
    if (key == juce::KeyPress('1', cmd, 0) && synth_ != nullptr && synth_->ready())
        return synth_->dumpOne(), setStatus("Requested SysEx Dump One on synth MIDI OUT"), true;
    if (key == juce::KeyPress('2', cmd, 0))
        return showMutator(), true;
    if (key == juce::KeyPress('3', cmd, 0))
        return showAdjuster(), true;
    if (key == juce::KeyPress(juce::KeyPress::F1Key, 0, 0))
        return showModuleHelp(), true;
    if (key == juce::KeyPress('/', cmd, 0))
        return showQuickReference(), true;
    if (key == juce::KeyPress('m', cmd, 0) && synth_ != nullptr && synth_->ready())
        return synth_->sendControllerSnapshot(), setStatus("Sent MIDI Controller Snapshot to synth MIDI OUT"), true;
    // 1 to 8 select the variation, A to D a performance's slot (CPatchView::InitializeShortcutKeys @000fafd8).
    if (!liveMode_) {
        const auto c = key.getTextCharacter();
        const auto m = key.getModifiers();
        // The Mutator's keys, while it is open.
        if (mutator_ && mutator_->isVisible())
            if (const auto mk = mutatorKey(c > 0 && c < 128 ? static_cast<char>(c) : 0,
                                           m.isCommandDown() || m.isCtrlDown() || m.isAltDown() || m.isShiftDown(), repeat);
                mk != MutatorKey::None) {
                mutator_->keyAction(mk);
                return true;
            }
        std::array<bool, 4> enabled{true, true, true, true};
        if (const auto* perf = doc_.performance())
            for (std::size_t s = 0; s < 4; ++s)
                enabled[s] = perf->header.slots[s].enabled != 0;
        const auto k = patchKey(c > 0 && c < 128 ? static_cast<char>(c) : 0,
                                m.isCommandDown() || m.isCtrlDown() || m.isAltDown() || m.isShiftDown(), repeat,
                                doc_.isPerformance(), enabled);
        if (k.kind == PatchKey::Kind::Variation)
            return doc_.setVariation(k.index), true;
        if (k.kind == PatchKey::Kind::Slot)
            return doc_.setSlot(k.index), true;
        if (k.kind == PatchKey::Kind::ToggleClock) {
            doc_.editPerformance([](g2::file::PerfHeader& h) { h.masterClockRun = h.masterClockRun != 0 ? 0 : 1; });
            if (const auto* perf = doc_.performance())
                setStatus(perf->header.masterClockRun != 0 ? "Master clock running" : "Master clock stopped");
            return true;
        }
        if (k.kind == PatchKey::Kind::AssignMidi) {
            const auto f = doc_.focus();
            if (g2::edit::canAssignMidiCc(doc_.patch(), f.location, f.module, f.param))
                showMidiCcDialog(doc_, f.location, f.module, f.param, this);
            return true;
        }
        if (k.kind == PatchKey::Kind::LearnMidi) {
            // The focused parameter takes the last CC the synth received, unless it holds a pre-assigned one
            // (CPatchView::KeyLearnMidi @000f99fe).
            const auto cc = synth_ != nullptr ? synth_->lastMidiCc() : std::nullopt;
            const auto f = doc_.focus();
            if (!cc) {
                setStatus("No MIDI CC received: move a controller on the synth's MIDI input first");
                return true;
            }
            juce::String error;
            if (doc_.perform("Learn MIDI controller", [&](g2::Patch& p) {
                    g2::edit::assignMidiCc(p, *cc, f.location, f.module, f.param);
                }, &error))
                setStatus("CC " + juce::String(*cc) + " assigned to the focused parameter");
            else
                setStatus("Cannot assign CC " + juce::String(*cc) + ": " + error);
            return true;
        }
        if (k.kind == PatchKey::Kind::ShowVoice || k.kind == PatchKey::Kind::ShowFx) {
            k.kind == PatchKey::Kind::ShowVoice ? split_.showVoice(splitTotal()) : split_.showFx(splitTotal());
            return splitMoved(), true;
        }
    }
    return false;
}

bool MainView::keyStateChanged(bool)
{
    if (!juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::F5Key) && !juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::F6Key)
        && !juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::F7Key) && !juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::F8Key)) {
        va_.setHintMode(HintMode::None);
        fx_.setHintMode(HintMode::None);
    }
    if (heldKey_ != 0 && !juce::KeyPress::isKeyCurrentlyDown(heldKey_))
        heldKey_ = 0;
    if (heldArrow_ != 0 && !juce::KeyPress::isKeyCurrentlyDown(heldArrow_)) {
        heldArrow_ = 0;
        // Releasing the key releases a push button Up pressed (CPatchView::KeyRelParamValue @000f8474 ->
        // CPanel::CtrlRelease @000c0794).
        if (const auto f = std::exchange(heldButton_, std::nullopt)) {
            const auto variation = static_cast<std::uint8_t>(doc_.focusedVariation());
            doc_.performMomentary([held = *f, variation](g2::Patch& p) {
                g2::edit::setParam(p, held.location, held.module, held.param, variation, 0);
            });
        }
    }
    return false;
}

bool MainView::focusKeyPressed(FocusKey key)
{
    using Action = FocusKey::Action;
    const auto f = doc_.focus();
    const auto variation = static_cast<std::uint8_t>(doc_.focusedVariation());
    const auto name = [&] { return juce::String(f.location == g2::Location::Settings ? 0 : static_cast<int>(f.location)) + ":"
                                   + juce::String(f.module) + ":" + juce::String(f.param); };
    switch (key.action) {
    case Action::None:
        return false;
    case Action::StepValue:
        if (f.location != g2::Location::Settings && g2::edit::isMomentary(doc_.patch(), f.location, f.module, f.param)) {
            // A push button: Up presses it until the key is released; Down, at 0, does nothing.
            if (key.delta > 0 && !heldButton_) {
                heldButton_ = f;
                doc_.performMomentary([f, variation](g2::Patch& p) {
                    g2::edit::setParam(p, f.location, f.module, f.param, variation, 1);
                });
            }
            return true;
        }
        // The original records no undo step for the arrow keys; G2fresh makes the steps on one parameter one undo
        // step (a deliberate deviation, README).
        doc_.performCoalesced("Key value " + name(), [&](g2::Patch& p) {
            if (!g2::focus::stepValue(p, f, variation, key.delta))
                throw std::invalid_argument("at the end of its range");
        });
        break;
    case Action::NextParam:
        doc_.setFocus(key.delta > 0 ? g2::focus::nextParam(doc_.patch(), f) : g2::focus::previousParam(doc_.patch(), f));
        break;
    case Action::NavModule:
        doc_.setFocus(g2::focus::navModule(doc_.patch(), f, key.direction));
        break;
    case Action::StepMorph: {
        const auto group = static_cast<std::uint8_t>(doc_.focusedMorphGroup());
        doc_.performCoalesced("Key morph " + name(), [&](g2::Patch& p) {
            if (!g2::focus::stepMorph(p, f, variation, group, key.delta))
                throw std::invalid_argument("no morph step");
        });
        break;
    }
    }
    showFocus();
    return true;
}

void MainView::showFocus()
{
    const auto f = doc_.focus();
    if (f.location != g2::Location::Settings) {
        auto& area = f.location == g2::Location::Va ? va_ : fx_;
        if (!area.selection().empty() && area.selection() == std::vector<std::uint8_t>{f.module})
            return showFocusStatus();
        (&area == &va_ ? fx_ : va_).clearSelection(); // one selection for the patch
        area.selectFocused(f.module);
    }
    showFocusStatus();
}

void MainView::showFocusStatus()
{
    const auto f = doc_.focus();
    const auto variation = static_cast<std::uint8_t>(doc_.focusedVariation());
    const auto summary = juce::String(g2::edit::targetName(doc_.patch(), f)) + ": "
                       + juce::String(g2::edit::targetText(doc_.patch(), f, variation));
    setStatus(summary);
    // Keep the focused patch canvas's accessible description synced with the focused parameter (X-38).
    if (f.location == g2::Location::Va)
        va_.setFocusedParameterDescription(summary);
    else if (f.location == g2::Location::Fx)
        fx_.setFocusedParameterDescription(summary);
}

} // namespace g2ui
