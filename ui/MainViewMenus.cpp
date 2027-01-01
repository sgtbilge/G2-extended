// Menu bar construction and command dispatch for MainView (extracted from MainView.cpp, X-44).
#include "MainView.h"

#include "CableColours.h"
#include "CableView.h"
#include "Dialogs.h"
#include "LiveEditing.h"
#include "LiveShow.h"
#include "MenuBar.h"
#include "MenuIds.h"
#include "PatchKeys.h"
#include "PlatformShortcuts.h"
#include "ResetKnob.h"
#include "Skin.h"

#include "g2/proto/logging_transport.hpp"

#include <algorithm>
#include <cmath>

namespace g2ui {
namespace {

using namespace menuid;

juce::PopupMenu::Item item(int id, const juce::String& text, const juce::String& shortcut = {}, bool enabled = true,
                           bool ticked = false)
{
    juce::PopupMenu::Item i(text);
    i.itemID = id;
    i.shortcutKeyDescription = shortcut;
    i.isEnabled = enabled;
    i.isTicked = ticked;
    return i;
}

const juce::String kCmd = juce::String::fromUTF8(shortcuts::menuCmdPrefix());
const juce::String kShift = juce::String::fromUTF8(shortcuts::menuShiftPrefix());

} // namespace

// ---- Menus ----------------------------------------------------------------------

juce::StringArray MainView::getMenuBarNames()
{
    juce::StringArray names;
    for (const auto& name : menubar::names(synth_ != nullptr))
        names.add(name);
    return names;
}

juce::PopupMenu MainView::getMenuForIndex(int, const juce::String& name)
{
    return buildMenu(name.toStdString());
}

// A menu from its plan (MenuBar.h): the commands this window offers, a separator only between two of them.
juce::PopupMenu MainView::buildMenu(const std::string& name)
{
    juce::PopupMenu m;
    bool separator = false;
    for (const int id : menubar::items(name)) {
        if (id == menubar::kSeparator) {
            separator = true;
            continue;
        }
        juce::PopupMenu one;
        addMenuItem(one, id);
        if (one.getNumItems() == 0)
            continue;
        if (separator && m.getNumItems() > 0)
            m.addSeparator();
        separator = false;
        for (juce::PopupMenu::MenuItemIterator it(one); it.next();)
            m.addItem(it.getItem());
    }
    return m;
}

bool MainView::liveAvailable() const
{
    const bool usbG2 = synth_ != nullptr
                    && (synth_->kind() == SynthSync::Kind::G2 || synth_->kind() == SynthSync::Kind::Virtual);
    return liveViewAvailable(emulator_ != nullptr && emulator_->emulatorAvailable(), usbG2);
}

// One command of the menu bar, with its label, shortcut and state; nothing if this window cannot offer it.
void MainView::addMenuItem(juce::PopupMenu& m, int id)
{
    using Kind = SynthSync::Kind;
    const bool selected = va_.hasSelection() || fx_.hasSelection();
    const bool emulator = emulator_ != nullptr && emulator_->emulatorAvailable();
    const bool ready = synth_ != nullptr && synth_->ready();
    const auto kind = synth_ != nullptr ? synth_->kind() : Kind::None;
    auto slotLabel = [this](int s) {
        const auto name = synth_->slotName(s);
        return "Slot " + juce::String::charToString(static_cast<juce::juce_wchar>('A' + s))
             + (name.isNotEmpty() ? "  (" + name + ")" : juce::String());
    };
    // The original's New To, Open To and Save From (SMNU File 110, 107, 113).
    auto slotMenu = [&](int base, const juce::String& label) {
        juce::PopupMenu slots;
        for (int s = 0; s < 4; ++s)
            slots.addItem(item(base + s, "Slot " + juce::String::charToString(static_cast<juce::juce_wchar>('A' + s))));
        m.addSubMenu(label, slots, slotTarget(doc_.isPerformance(), ready) != SlotTarget::None);
    };
    const juce::String variation = juce::String(doc_.variation() + 1);
    switch (id) {
    // File
    case kNew: m.addItem(item(kNew, "New Patch", kCmd + "N")); break;
    case kNewPerformance: m.addItem(item(kNewPerformance, "New Performance")); break;
    case kOpen: m.addItem(item(kOpen, "Open...", kCmd + "O")); break;
    case kNewToBase: slotMenu(kNewToBase, "New To"); break;
    case kOpenToBase: slotMenu(kOpenToBase, "Open To"); break;
    case kRecentBase: {
        juce::PopupMenu recent;
        recent_.createPopupMenuItems(recent, kRecentBase, false, true);
        if (recent.getNumItems() > 0) {
            recent.addSeparator();
            recent.addItem(item(kClearRecent, "Clear Menu"));
        }
        m.addSubMenu("Open Recent", recent, recent.getNumItems() > 0);
        break;
    }
    case kPatchLibrary: m.addItem(item(kPatchLibrary, "Patch Library...", kCmd + "B")); break;
    case kSave: m.addItem(item(kSave, "Save", kCmd + "S")); break;
    case kSaveAs: m.addItem(item(kSaveAs, "Save As...", kShift + kCmd + "S")); break;
    case kSaveFromBase: slotMenu(kSaveFromBase, "Save From"); break;
    case kSaveInitPatch1: m.addItem(item(kSaveInitPatch1, "Save InitPatch 1")); break; // SMNU File 108, 109
    case kSaveInitPatch2: m.addItem(item(kSaveInitPatch2, "Save InitPatch 2")); break;
    case kSlotFileMenu: m.addSubMenu("Slot Actions", buildMenu("Slot Actions")); break;
    // Edit
    case kUndo: m.addItem(item(kUndo, "Undo", kCmd + "Z", doc_.canUndo())); break;
    case kRedo: m.addItem(item(kRedo, "Redo", kShift + kCmd + "Z", doc_.canRedo())); break;
    case kCut: m.addItem(item(kCut, "Cut", kCmd + "X", selected)); break;
    case kCopy: m.addItem(item(kCopy, "Copy", kCmd + "C", selected)); break;
    case kPaste: m.addItem(item(kPaste, "Paste", kCmd + "V", !AreaView::clipboard().empty())); break;
    case kDuplicate: m.addItem(item(kDuplicate, "Duplicate", kCmd + "D", selected)); break;
    case kPasteParams:
        m.addItem(item(kPasteParams, "Paste Params", kCmd + "E", selected && !AreaView::clipboard().empty()));
        break;
    case kDelete:
        m.addItem(item(kDelete, "Delete", "Delete", selected || va_.hasHighlightedCable() || fx_.hasHighlightedCable()));
        break;
    case kSelectAll: m.addItem(item(kSelectAll, "Select All", kCmd + "A")); break;
    case kFindModule: m.addItem(item(kFindModule, "Find Module...", kShift + kCmd + "F", !liveMode_)); break;
    // View
    case kLiveMode:
        m.addItem(item(kLiveMode, "Live (Panel and Keyboard)", kCmd + "L", liveAvailable(), liveMode_));
        break;
    case kZoomIn: m.addItem(item(kZoomIn, "Zoom In", kCmd + "+", zoom_ < kMaxZoom)); break;
    case kZoomOut: m.addItem(item(kZoomOut, "Zoom Out", kCmd + "-", zoom_ > kMinZoom)); break;
    case kZoomReset: m.addItem(item(kZoomReset, "Actual Size", kCmd + "0")); break;
    case kZoomFit: m.addItem(item(kZoomFit, "Zoom to Fit", kShift + kCmd + "0")); break;
    case kCablesBase: {
        juce::PopupMenu cables;
        static const char* const names[7] = {"Red", "Blue", "Yellow", "Orange", "Green", "Purple", "White"};
        for (int c = 0; c < 7; ++c)
            cables.addItem(item(kCablesBase + c, names[c], {}, true, doc_.patch().header.cablesVisible[static_cast<std::size_t>(c)]));
        m.addSubMenu("Show Cable Colors", cables);
        break;
    }
    // The original's H and S buttons and their keys (Space, Control+Space).
    case kHideAllCables: m.addItem(item(kHideAllCables, "Hide All Cables", "Space", true, !doc_.cablesShown())); break;
    case kShakeCables: m.addItem(item(kShakeCables, "Shake Cables", "Ctrl+Space", isCurved(cableStyle()))); break;
    case kClassicLook: m.addItem(item(kClassicLook, "Classic Look", {}, true, currentLook() == Look::Classic)); break;
    case kCableStyleBase: {
        juce::PopupMenu styles;
        static const char* const styleNames[4] = {"Straight 3D", "Curved 3D", "Straight Thin", "Curved Thin"};
        for (int st = 0; st < 4; ++st)
            styles.addItem(item(kCableStyleBase + st, styleNames[st], {}, true, static_cast<int>(cableStyle()) == st));
        m.addSubMenu("Cable Style", styles);
        break;
    }
    case kCableOpacityBase: {
        juce::PopupMenu opacity;
        for (std::size_t i = 0; i < kCableOpacities.size(); ++i)
            opacity.addItem(item(kCableOpacityBase + static_cast<int>(i), juce::String(kCableOpacities[i]) + "%", {}, true,
                                 cableOpacity() == kCableOpacities[i]));
        m.addSubMenu("Cable Opacity", opacity);
        break;
    }
    case kAnimateCables: m.addItem(item(kAnimateCables, "Animate Cables", {}, true, cableAnimation())); break;
    case kMorphGroupColours:
        m.addItem(item(kMorphGroupColours, "Morph Groups in Eight Colours", {}, true, morphGroupColours()));
        break;
    case kShowLoadEstimate:
        m.addItem(item(kShowLoadEstimate, "Show Load Estimate Offline", {}, true, showLoadEstimate()));
        break;
    // Patch
    case kShowSettings:
        m.addItem(item(kShowSettings, "Patch Settings", kCmd + "P", true, !settings_.isCollapsed()));
        break;
    case kPatchNotes: m.addItem(item(kPatchNotes, "Textpad (Patch Notes)...", kCmd + "J")); break;
    case kRename: m.addItem(item(kRename, doc_.isPerformance() ? "Rename Slot..." : "Rename Patch...")); break;
    case kParameterPages:
        m.addItem(item(kParameterPages, "Parameter Pages & Overview...", kCmd + "F", true,
                       paramPages_ != nullptr && paramPages_->isVisible()));
        break;
    case kPatchAdjuster:
        m.addItem(item(kPatchAdjuster, "Patch Adjuster...", kCmd + "3", true,
                       adjuster_ != nullptr && adjuster_->isVisible()));
        break;
    case kCopyVariationBase: {
        juce::PopupMenu variations;
        for (int v = 0; v < g2::kFileVariations; ++v)
            variations.addItem(item(kCopyVariationBase + v, v < g2::kUserVariations ? "Variation " + juce::String(v + 1) : juce::String("Init"),
                                    {}, v != doc_.variation()));
        m.addSubMenu("Copy Variation " + variation + " To", variations);
        break;
    }
    case kRecallInit: m.addItem(item(kRecallInit, "Recall Init into Variation " + variation)); break;
    // G2fresh's own: a patch file's modules into this patch, and a selection as a patch file.
    case kInsertPatch: m.addItem(item(kInsertPatch, "Insert Patch File...")); break;
    case kSaveSelection: m.addItem(item(kSaveSelection, "Save Selection as Patch...", {}, selected)); break;
    case kDeleteUnused: m.addItem(item(kDeleteUnused, "Delete Unused Modules")); break;
    case kRemoveBendPoints:
        m.addItem(item(kRemoveBendPoints, "Remove All Bend Points", {}, g2::edit::hasCableBends(doc_.patch())));
        break;
    // Performance
    case kPerformanceSettings:
        m.addItem(item(kPerformanceSettings, "Performance Settings...", kCmd + "R", doc_.isPerformance()));
        break;
    // Synth: a G2 or G2X on USB, or the Emulated G2.
    case kSynthG2:
        if (synth_ != nullptr)
            m.addItem(item(kSynthG2, "Connect Hardware G2 / G2X (USB)", {}, kind != Kind::G2, kind == Kind::G2));
        break;
    case kSynthEmulated:
        if (synth_ != nullptr && emulator)
            m.addItem(item(kSynthEmulated, "Use Emulated G2", {}, kind != Kind::Emulated,
                           kind == Kind::Emulated));
        break;
    case kSynthDisconnect:
        if (synth_ != nullptr)
            m.addItem(item(kSynthDisconnect, "Disconnect", {}, kind != Kind::None));
        break;
    case kSynthSettings:
        if (synth_ != nullptr)
            m.addItem(item(kSynthSettings, "Synth Settings...", kCmd + "G", ready));
        break;
    case kSendPatchBase:
        if (synth_ != nullptr && !doc_.isPerformance()) {
            juce::PopupMenu send;
            for (int sl = 0; sl < 4; ++sl)
                send.addItem(item(kSendPatchBase + sl, slotLabel(sl), {}, ready, synth_->boundSlot() == sl));
            m.addSubMenu("Send Patch to Slot", send, ready);
        }
        break;
    case kSendPerformance:
        if (synth_ != nullptr && doc_.isPerformance())
            m.addItem(item(kSendPerformance, "Send Performance to G2", {}, ready));
        break;
    case kGetPatchBase:
        if (synth_ != nullptr) {
            juce::PopupMenu get;
            for (int sl = 0; sl < 4; ++sl)
                get.addItem(item(kGetPatchBase + sl, slotLabel(sl), {}, ready));
            m.addSubMenu("Get Patch from Slot", get, ready);
        }
        break;
    case kGetPerformance:
        if (synth_ != nullptr)
            m.addItem(item(kGetPerformance, "Get Performance from G2", {}, ready));
        break;
    case kUnbind:
        // Live Editing (LiveEditing.h): stops it, or sends the document again to start it (round-6 hand tests).
        if (synth_ != nullptr) {
            const auto live = liveEditingItem(ready, synth_->bound(), doc_.isPerformance(), kind == Kind::Emulated,
                                              juce::jlimit(0, 3, synth_->lastSlot()));
            m.addItem(item(kUnbind, live.label, {}, live.enabled, live.ticked));
        }
        break;
    case kPerfModeToggle:
        if (synth_ != nullptr)
            m.addItem(item(kPerfModeToggle, "Performance Mode", {}, ready, ready && synth_->isPerformanceMode()));
        break;
    case kSynthMemory:
        if (synth_ != nullptr)
            m.addItem(item(kSynthMemory, "Synth Memory (Banks)...", {}, true));
        break;
    case kSendControllerSnapshot:
        if (synth_ != nullptr)
            m.addItem(item(kSendControllerSnapshot, "Send Controller Snapshot", kCmd + "M", ready));
        break;
    case kDumpOne:
        if (synth_ != nullptr)
            m.addItem(item(kDumpOne, "Dump One (SysEx to MIDI OUT)", kCmd + "1", ready));
        break;
    // Its options are the Emulated G2's: not while the editor is on a G2 on USB.
    case kEmulatedMenu:
        if (synth_ != nullptr && emulator)
            m.addSubMenu("Emulated G2", buildMenu("Emulated G2"), kind != Kind::G2);
        break;
    case kEmulatorFirmware: m.addItem(item(kEmulatorFirmware, "Choose G2 OS...")); break;
    case kEmulatorBufferBase: {
        juce::PopupMenu buffer;
        for (int b = 0; b < 3; ++b)
            buffer.addItem(item(kEmulatorBufferBase + b, emulatorBufferName(b), {}, true, emulator_->emulatorBuffer() == b));
        m.addSubMenu("Buffer (latency)", buffer);
        break;
    }
    case kEmulatorExpansion:
        m.addItem(item(kEmulatorExpansion, "Voice Expansion Board (8 DSPs)", {}, true,
                       emulator_->emulatorExpansion()));
        break;
    case kHostClock:
        m.addItem(item(kHostClock, "Follow Host Tempo (MIDI Clock)", {}, true, emulator_->hostClock()));
        break;
    case kMixOut34:
        m.addItem(item(kMixOut34, "Mix Out 3/4 into Out 1/2", {}, true,
                       emulator_->mixOut34()));
        break;
    case kEmulatorNetworkShare: {
        const bool on = emulator_->networkShare();
        const auto port = emulator_->networkSharePort();
        const auto pin = emulator_->networkSharePin();
        juce::String label = "Share on Network (TCP :17620)";
        if (on && port != 0) {
            label = "Share on Network (TCP :" + juce::String(port);
            if (pin.isNotEmpty())
                label += ", PIN " + pin;
            label += ")";
        }
        m.addItem(item(kEmulatorNetworkShare, label, {}, true, on));
        break;
    }
    case kEmulatorVirtualUsb: {
        const bool on = emulator_->virtualUsbEnabled();
        const auto port = emulator_->virtualUsbPort();
        const bool plugged = emulator_->virtualUsbClientConnected();
        juce::String label = "Virtual USB Port for Simulator (127.0.0.1:17621)";
        if (on && port != 0) {
            label = "Virtual USB Port (127.0.0.1:" + juce::String(port)
                  + (plugged ? " — Simulator Connected)" : ")");
        }
        m.addItem(item(kEmulatorVirtualUsb, label, {}, true, on));
        break;
    }
    // Settings
    case kAudioSettings:
        if (onAudioSettings)
            m.addItem(item(kAudioSettings, "Audio/MIDI Settings..."));
        break;
    case kMidiOutOff:
        if (midiOut_ != nullptr) {
            // The G2's USB connection carries no notes: MIDI goes to the
            // synth through a MIDI interface. (Not the emulated G2's MIDI
            // OUT, which is the plugin's MIDI output: Audio/MIDI Settings
            // in the stand-alone app.)
            juce::PopupMenu out;
            const auto current = midiOut_->deviceIdentifier();
            out.addItem(item(kMidiOutOff, "Off", {}, true, current.isEmpty()));
            const auto devices = midiOut_->availableDevices();
            if (!devices.isEmpty())
                out.addSeparator();
            for (int i = 0; i < devices.size() && i < kMidiChannelBase - kMidiOutBase; ++i)
                out.addItem(item(kMidiOutBase + i, devices[i].name, {}, true, devices[i].identifier == current));
            out.addSeparator();
            juce::PopupMenu channels;
            channels.addItem(item(kMidiChannelBase, "As Played", {}, true, midiOut_->channel() == 0));
            for (int c = 1; c <= 16; ++c)
                channels.addItem(item(kMidiChannelBase + c, "Channel " + juce::String(c), {}, true, midiOut_->channel() == c));
            out.addSubMenu("Channel", channels, current.isNotEmpty());
            m.addSubMenu("Forward MIDI to Hardware G2", out);
        }
        break;
    // Deliberate deviations & classic options.
    case kKnobModeVertical: {
        juce::PopupMenu km;
        const auto mode = knobControlMode();
        km.addItem(item(kKnobModeVertical, "Vertical (Drag Up / Down)", {}, true, mode == KnobControlMode::Vertical));
        km.addItem(item(kKnobModeCircular, "Circular (Rotate Around Knob)", {}, true, mode == KnobControlMode::Circular));
        km.addItem(item(kKnobModeHorizontal, "Horizontal (Drag Left / Right)", {}, true, mode == KnobControlMode::Horizontal));
        m.addSubMenu("Knob Control", km);
        break;
    }
    case kWheelEditsKnobs: m.addItem(item(kWheelEditsKnobs, "Mouse Wheel Edits Knobs", {}, true, wheelEditsKnobs())); break;
    case kDoubleClickMorph: {
        juce::PopupMenu doubleClick;
        const auto dc = knobDoubleClick();
        doubleClick.addItem(item(kDoubleClickMorph, "Drag the Morph Range (as the original)", {}, true, dc == KnobDoubleClick::Morph));
        doubleClick.addItem(item(kDoubleClickReset, "Reset to the Default Value", {}, true, dc == KnobDoubleClick::Reset));
        doubleClick.addItem(item(kDoubleClickNothing, "Nothing", {}, true, dc == KnobDoubleClick::Nothing));
        m.addSubMenu("Double-Click on a Knob", doubleClick);
        break;
    }
    case kShowG2xModules:
        m.addItem(item(kShowG2xModules, "Show G2X+ v2.00 Modules (Preview)", {}, true, effectiveShowG2xModules()));
        break;
    // Patch > Mutator & MIDI Controllers
    case kMutator: m.addItem(item(kMutator, "Patch Mutator...", kCmd + "2")); break;
    case kRandomize:
    case kMutate: {
        const juce::String target = selected ? "Selected Modules" : "Variation " + variation;
        m.addItem(item(id, (id == kRandomize ? "Randomize " : "Mutate ") + target));
        break;
    }
    case kMidiControllersMenu: m.addSubMenu("MIDI Controllers", buildMenu("MIDI Controllers")); break;
    case kAssignMidiSelection: m.addItem(item(kAssignMidiSelection, "Assign MIDI to Selection", {}, selected)); break;
    case kDeassignMidiSelection:
        m.addItem(item(kDeassignMidiSelection, "Deassign MIDI from Selection", {}, selected));
        break;
    case kDeassignAllMidi: m.addItem(item(kDeassignAllMidi, "Deassign All MIDI")); break;
    // Settings > Diagnostics (USB log)
    case kDiagnosticsMenu:
        if (synth_ != nullptr)
            m.addSubMenu("Diagnostics", buildMenu("Diagnostics"));
        break;
    case kShowUsbLog: m.addItem(item(kShowUsbLog, "Show USB Log (for bug reports)")); break;
    case kFullUsbLog:
        m.addItem(item(kFullUsbLog, "Full USB Log (includes patch data)", {}, true, SynthSync::fullUsbLog()));
        break;
    // Help
    case kModuleHelp:
        m.addItem(item(kModuleHelp, "Module Reference...", "F1", true,
                       moduleHelp_ != nullptr && moduleHelp_->isVisible()));
        break;
    case kQuickReference:
        m.addItem(item(kQuickReference, "Quick Reference & Shortcuts...", kCmd + "/", true,
                       quickRef_ != nullptr && quickRef_->isVisible()));
        break;
    case kUserGuide:
        m.addItem(item(kUserGuide, "User Guide..."));
        break;
    case kAbout:
        m.addItem(item(kAbout, "About G2-extended..."));
        break;
    default: break;
    }
}

void MainView::menuItemSelected(int id, int)
{
    if (id == kWheelEditsKnobs) {
        setWheelEditsKnobs(!wheelEditsKnobs());
        setStatus(wheelEditsKnobs() ? juce::String("The mouse wheel over a knob changes its value")
                                    : juce::String("The mouse wheel scrolls the patch, as in the original editor"));
        menuItemsChanged();
        return;
    }
    if (id >= kDoubleClickMorph && id <= kDoubleClickNothing) {
        setKnobDoubleClick(id == kDoubleClickMorph   ? KnobDoubleClick::Morph
                           : id == kDoubleClickReset ? KnobDoubleClick::Reset
                                                     : KnobDoubleClick::Nothing);
        menuItemsChanged();
        return;
    }
    if (id >= kKnobModeVertical && id <= kKnobModeHorizontal) {
        const auto mode = id == kKnobModeCircular   ? KnobControlMode::Circular
                        : id == kKnobModeHorizontal ? KnobControlMode::Horizontal
                                                    : KnobControlMode::Vertical;
        setKnobControlMode(mode);
        setStatus(mode == KnobControlMode::Circular     ? "Knob control: Circular"
                  : mode == KnobControlMode::Horizontal ? "Knob control: Horizontal"
                                                        : "Knob control: Vertical");
        menuItemsChanged();
        return;
    }
    if (id == kMorphGroupColours) {
        setMorphGroupColours(!morphGroupColours());
        setStatus(morphGroupColours()
                      ? juce::String("Morphed parameters show their group's colour")
                      : juce::String("Morphed parameters show the focused group, red, and other groups, blue, as in the original editor"));
        for (auto* a : {&va_, &fx_})
            a->settingsChanged();
        settings_.repaintAll();
        menuItemsChanged();
        return;
    }
    if (id == kShowLoadEstimate) {
        setShowLoadEstimate(!showLoadEstimate());
        updateLoad();
        menuItemsChanged();
        return;
    }
    if (id == kShowG2xModules) {
        const bool next = !showG2xModules();
        setShowG2xModules(next);
        updateG2xModuleVisibility();
        if (!next && synth_ != nullptr && synth_->supportsG2xModules())
            setStatus("G2X+ v2.00 modules remain shown automatically while connected to a v2.00 synth");
        else
            setStatus(next ? juce::String("Showing preview G2X+ v2.00 custom modules (require unreleased v2.00 firmware)")
                           : juce::String("Hiding preview G2X+ v2.00 modules (showing stock OS v1.62 modules only)"));
        menuItemsChanged();
        return;
    }
    if (id >= kEmulatorBufferBase && id < kEmulatorBufferBase + 3 && emulator_ != nullptr) {
        emulator_->setEmulatorBuffer(id - kEmulatorBufferBase);
        setStatus("Emulated G2 buffer: " + emulatorBufferName(id - kEmulatorBufferBase)
                  + ". A smaller buffer plays sooner; if you hear clicks or gaps, choose a larger one");
        updateSynthStatus();
        menuItemsChanged();
        return;
    }
    if (id == kEmulatorExpansion && emulator_ != nullptr) {
        if (emulator_->emulatorExpansion()) {
            emulator_->setEmulatorExpansion(false);
            setStatus("Voice expansion board removed: four DSPs, a G2's voices");
            updateSynthStatus();
            menuItemsChanged();
            return;
        }
        // Before fitting it: how fast this computer runs a heavy patch on eight DSPs, and the user decides
        juce::Component::SafePointer<MainView> self(this);
        if (!emulator_->testExpansion([self](const ExpansionTest& t) {
                if (self != nullptr)
                    self->offerExpansion(t);
            })) {
            setStatus("The computer test cannot start: choose the G2 OS first (Synth > Emulated G2 > Choose the G2 OS...)");
            return;
        }
        setStatus("Testing this computer with eight DSPs (about 20 s; the Emulated G2 stops meanwhile)...");
        return;
    }
    if (id == kMixOut34 && emulator_ != nullptr) {
        emulator_->setMixOut34(!emulator_->mixOut34());
        setStatus(emulator_->mixOut34() ? juce::String("Out 3/4 are mixed into Out 1/2 unless the host takes the Out 3/4 output")
                                        : juce::String("Out 1/2 only, as the G2's headphones: route the Out 3/4 output to hear Out 3/4"));
        return;
    }
    if (id == kEmulatorNetworkShare && emulator_ != nullptr) {
        const bool next = !emulator_->networkShare();
        juce::String error;
        const bool ok = emulator_->setNetworkShare(next, &error);
        if (!ok) {
            setStatus("Could not share Emulated G2 on network: "
                      + (error.isNotEmpty() ? error : juce::String("TCP port 17620 unavailable")));
        } else if (next && emulator_->networkSharePort() != 0) {
            const auto pin = emulator_->networkSharePin();
            setStatus("Emulated G2 shared on TCP :" + juce::String(emulator_->networkSharePort())
                      + (pin.isNotEmpty() ? (" — Pairing PIN: " + pin) : juce::String{}));
        } else if (next) {
            setStatus("Emulated G2 network share enabled (TCP :17620 when Emulated G2 starts)");
        } else {
            setStatus("Emulated G2 network share stopped");
        }
        menuItemsChanged();
        return;
    }
    if (id == kEmulatorVirtualUsb && emulator_ != nullptr) {
        const bool next = !emulator_->virtualUsbEnabled();
        juce::String error;
        const bool ok = emulator_->setVirtualUsbEnabled(next, &error);
        if (!ok) {
            setStatus("Could not bind Virtual USB port: "
                      + (error.isNotEmpty() ? error : juce::String("127.0.0.1:17621 unavailable")));
        } else if (next && emulator_->virtualUsbPort() != 0) {
            setStatus("Virtual USB port ready on 127.0.0.1:" + juce::String(emulator_->virtualUsbPort())
                      + " — tap Direct USB-C in G2Tablet on iPad Simulator");
        } else if (next) {
            setStatus("Virtual USB port enabled (127.0.0.1:17621 when Emulated G2 starts)");
        } else {
            setStatus("Virtual USB port stopped");
        }
        menuItemsChanged();
        return;
    }
    if (id == kHostClock && emulator_ != nullptr) {
        emulator_->setHostClock(!emulator_->hostClock());
        setStatus(emulator_->hostClock() ? juce::String("The Emulated G2's master clock follows the host's tempo and transport")
                                         : juce::String("The Emulated G2's master clock runs on its own"));
        return;
    }
    if (synth_ != nullptr && (id == kSynthEmulated || id == kEmulatorFirmware)) {
        startEmulator(id == kEmulatorFirmware);
        return;
    }
    if (synth_ != nullptr && ((id >= kSynthG2 && id < kGetPatchBase + 4)
                              || (id >= kPerfModeToggle && id <= kDumpOne))) {
        if (id == kSynthG2)
            synth_->connectG2();
        else if (id == kSynthDisconnect)
            synth_->disconnect();
        else if (id == kSendPerformance)
            synth_->sendPerformance();
        else if (id == kGetPerformance)
            confirmDiscard([this] { synth_->getPerformance(); });
        else if (id == kUnbind) {
            const auto live = liveEditingItem(synth_->ready(), synth_->bound(), doc_.isPerformance(),
                                              synth_->kind() == SynthSync::Kind::Emulated, juce::jlimit(0, 3, synth_->lastSlot()));
            switch (live.action) {
            case LiveEditingAction::Stop: synth_->unbind(); break;
            case LiveEditingAction::SendPatch: synth_->sendPatch(live.slot); break;
            case LiveEditingAction::SendPatchAlone: synth_->sendPatchAlone(); break;
            case LiveEditingAction::SendPerformance: synth_->sendPerformance(); break;
            case LiveEditingAction::None: break;
            }
        }
        else if (id == kShowUsbLog) {
            // Written by g2bridge while it talks to a real G2.
            const juce::File log{juce::String(g2::proto::defaultUsbLogPath())};
            if (log.existsAsFile())
                log.revealToUser();
            else
                setStatus("No USB log yet: it is written while G2-extended talks to a real G2 (" + log.getFullPathName() + ")");
        }
        else if (id == kFullUsbLog) {
            SynthSync::setFullUsbLog(!SynthSync::fullUsbLog());
            setStatus(SynthSync::fullUsbLog()
                          ? juce::String("The USB log will include patch contents (from the next connection to a G2)")
                          : juce::String("The USB log will leave patch contents out (from the next connection to a G2)"));
        }
        else if (id == kSynthSettings)
            showSynthSettings();
        else if (id == kPerfModeToggle) {
            const bool next = !synth_->isPerformanceMode();
            synth_->hardwareSetPerfMode(next);
            setStatus(next ? "Switched synth to Performance Mode" : "Switched synth to Patch Mode");
            menuItemsChanged();
        }
        else if (id == kSendControllerSnapshot) {
            synth_->sendControllerSnapshot();
            setStatus("Sent MIDI Controller Snapshot to synth MIDI OUT");
        }
        else if (id == kDumpOne) {
            synth_->dumpOne();
            setStatus("Requested SysEx Dump One on synth MIDI OUT");
        }
        else if (id == kSynthMemory) {
            showLibrary(PatchLibrary::Tab::SynthPatches);
        }
        else if (id >= kGetPatchBase)
            confirmDiscard([this, slot = id - kGetPatchBase] { synth_->getPatch(slot); });
        else if (id >= kSendPatchBase)
            synth_->sendPatch(id - kSendPatchBase);
        return;
    }
    if (midiOut_ != nullptr && id >= kMidiOutOff && id < kMidiChannelBase) {
        const auto devices = midiOut_->availableDevices();
        const int i = id - kMidiOutBase;
        midiOut_->setDevice(juce::isPositiveAndBelow(i, devices.size()) ? devices[i].identifier : juce::String());
        setStatus(midiOut_->deviceIdentifier().isEmpty() ? juce::String("MIDI forwarded to a hardware G2: off")
                                                         : "MIDI forwarded to a hardware G2 through " + devices[i].name);
        return;
    }
    if (midiOut_ != nullptr && id >= kMidiChannelBase && id <= kMidiChannelBase + 16) {
        midiOut_->setChannel(id - kMidiChannelBase);
        return;
    }
    if (id >= kCableOpacityBase && id < kCableOpacityBase + static_cast<int>(kCableOpacities.size())) {
        setCableOpacity(kCableOpacities[static_cast<std::size_t>(id - kCableOpacityBase)]);
        va_.settingsChanged();
        fx_.settingsChanged();
        menuItemsChanged();
        return;
    }
    if (id >= kCableStyleBase && id < kCableStyleBase + 4) {
        setCableStyle(cableStyleFromSetting(id - kCableStyleBase));
        va_.settingsChanged();
        fx_.settingsChanged();
        menuItemsChanged();
        return;
    }
    if (id >= kCablesBase && id < kCablesBase + 7) {
        const auto colour = static_cast<g2::CableColor>(id - kCablesBase);
        const bool visible = !doc_.patch().header.cablesVisible[static_cast<std::size_t>(colour)];
        doc_.perform(visible ? "Show cables" : "Hide cables",
                     [&](g2::Patch& p) { g2::edit::setCablesVisible(p, colour, visible); });
        return;
    }
    if (id >= kCopyVariationBase && id < kCopyVariationBase + g2::kFileVariations) {
        const auto from = static_cast<std::uint8_t>(doc_.variation());
        const auto to = static_cast<std::uint8_t>(id - kCopyVariationBase);
        doc_.perform("Copy variation", [&](g2::Patch& p) { g2::edit::copyVariation(p, from, to); });
        setStatus("Copied variation " + juce::String(from + 1) + " to "
                  + (to < g2::kUserVariations ? "variation " + juce::String(to + 1) : juce::String("the init variation")));
        return;
    }
    if (isRecentFileItem(id)) {
        const auto f = recent_.getFile(id - kRecentBase);
        confirmDiscard([this, f] { openFile(f); });
        return;
    }
    switch (id) {
    case kNew: newPatch(); break;
    case kNewPerformance:
        confirmDiscard([this] {
            doc_.newPerformance();
            setZoom(1.0f);
        });
        break;
    case kPerformanceSettings: showPerformanceSettings(doc_, this); break;
    case kCut: copySelection(true); break;
    case kCopy: copySelection(false); break;
    case kPaste: pasteClipboard(); break;
    case kDuplicate:
        if (auto* a = areaWithSelection())
            a->duplicateSelection();
        break;
    case kSelectAll: activeArea().selectAll(); break;
    case kFindModule:
        if (!liveMode_)
            browser_.focusSearch();
        break;
    case kSaveSelection: saveSelection(); break;
    case kRecallInit: recallVariationInit(); break;
    case kPasteParams:
        if (auto* a = areaWithSelection())
            a->pasteParams(AreaView::clipboard());
        break;
    case kDeleteUnused: {
        const auto before = doc_.patch().va.modules.size() + doc_.patch().fx.modules.size();
        doc_.perform("Delete unused modules", [](g2::Patch& p) { g2::edit::deleteUnusedModules(p); });
        const auto gone = before - (doc_.patch().va.modules.size() + doc_.patch().fx.modules.size());
        setStatus(gone == 0 ? juce::String("No unused module") : juce::String(static_cast<int>(gone)) + (gone == 1 ? " unused module deleted" : " unused modules deleted"));
        break;
    }
    case kAssignMidiSelection:
    case kDeassignMidiSelection:
        if (auto* a = areaWithSelection()) {
            const auto loc = a->location();
            const auto modules = a->selection();
            doc_.perform(id == kAssignMidiSelection ? "Assign MIDI to selection" : "Deassign MIDI from selection",
                         [&](g2::Patch& p) {
                             id == kAssignMidiSelection ? g2::edit::autoAssignMidiCcs(p, loc, modules)
                                                        : g2::edit::deassignMidiCcs(p, loc, modules);
                         });
        }
        break;
    case kDeassignAllMidi:
        doc_.perform("Deassign all MIDI", [](g2::Patch& p) { g2::edit::deassignAllMidiCcs(p); });
        break;
    case kInsertPatch: insertPatchFile(); break;
    case kRemoveBendPoints:
        doc_.perform("Remove all bend points", [](g2::Patch& p) { g2::edit::clearCableBends(p); });
        break;
    case kPatchNotes: showNotesWindow(); break;
    case kParameterPages: showParameterPages(); break;
    case kPatchAdjuster: showAdjuster(); break;
    case kModuleHelp: showModuleHelp(); break;
    case kQuickReference: showQuickReference(); break;
    case kUserGuide: showUserGuide(); break;
    case kAbout: showAboutDialog(); break;
    case kRandomize: randomize(false); break;
    case kMutate: randomize(true); break;
    case kMutator: showMutator(); break;
    case kOpen: open(); break;
    case kPatchLibrary: showLibrary(); break;
    case kSave: save(false); break;
    case kSaveAs: save(true); break;
    case kSaveInitPatch1: saveInitPatch(1); break;
    case kNewToBase: case kNewToBase + 1: case kNewToBase + 2: case kNewToBase + 3: newTo(id - kNewToBase); break;
    case kOpenToBase: case kOpenToBase + 1: case kOpenToBase + 2: case kOpenToBase + 3: openTo(id - kOpenToBase); break;
    case kSaveFromBase: case kSaveFromBase + 1: case kSaveFromBase + 2: case kSaveFromBase + 3: saveFrom(id - kSaveFromBase); break;
    case kSaveInitPatch2: saveInitPatch(2); break;
    case kClearRecent:
        recent_.clear();
        userSettings().setValue("recentFiles", recent_.toString());
        menuItemsChanged(); // the native menu bar shows the list it was given until told
        break;
    case kUndo: doc_.undo(); break;
    case kRedo: doc_.redo(); break;
    case kDelete:
        // A highlighted cable first (clicked on its cord), else the selected modules.
        if (activeArea().hasHighlightedCable())
            activeArea().deleteHighlightedCable();
        else if (auto* a = areaWithSelection())
            a->deleteSelected();
        break;
    case kRename: name_.showEditor(); break;
    case kLiveMode: setLiveMode(!liveMode_); break;
    case kZoomIn: setZoom(zoom_ * 1.25f); break;
    case kZoomOut: setZoom(zoom_ / 1.25f); break;
    case kZoomReset: setZoom(1.0f); break;
    case kZoomFit: zoomToFit(); break;
    case kShowSettings: settings_.setCollapsed(!settings_.isCollapsed()); break;
    case kClassicLook: setLook(currentLook() == Look::Classic ? Look::Modern : Look::Classic); break;
    case kAnimateCables: setAnimation(!cableAnimation()); break;
    case kHideAllCables: doc_.toggleCablesShown(); break;
    case kShakeCables:
        va_.shakeCables();
        fx_.shakeCables();
        break;
    case kAudioSettings:
        if (onAudioSettings)
            onAudioSettings();
        break;
    default: break;
    }
}

} // namespace g2ui
