#pragma once
// The menu bar (MainView::getMenuBarNames, getMenuForIndex): a streamlined 7-menu layout
// (File, Edit, View, Patch, Synth, Settings, Help) following macOS/Windows HIG ordering while
// keeping every Clavia G2 and G2-extended command grouped intuitively. Plain C++.

#include "MenuIds.h"

#include <string>
#include <vector>

namespace g2ui::menubar {

constexpr int kSeparator = 0;

// `synth`: this window talks to a synth (the stand-alone app and the plugin both do).
inline std::vector<std::string> names(bool synth)
{
    std::vector<std::string> n{"File", "Edit", "View", "Patch"};
    if (synth)
        n.push_back("Synth");
    n.push_back("Settings");
    n.push_back("Help");
    return n;
}

// Each menu's commands, top to bottom; a submenu by its id, kSeparator between groups.
// Commands a window cannot offer (e.g. Audio/MIDI Settings in the plugin) are omitted by MainView.
inline std::vector<int> items(const std::string& menu)
{
    using namespace menuid;
    if (menu == "File")
        return {kNew, kNewPerformance, kSeparator,
                kOpen, kRecentBase, kPatchLibrary, kSeparator,
                kSave, kSaveAs, kSaveSelection, kSeparator,
                kSlotFileMenu};
    if (menu == "Slot Actions")
        return {kNewToBase, kOpenToBase, kSaveFromBase, kSeparator, kSaveInitPatch1, kSaveInitPatch2};
    if (menu == "Edit")
        return {kUndo, kRedo, kSeparator,
                kCut, kCopy, kPaste, kPasteParams, kDuplicate, kDelete, kSeparator,
                kSelectAll, kFindModule};
    if (menu == "View")
        return {kLiveMode, kSeparator,
                kZoomIn, kZoomOut, kZoomReset, kZoomFit, kSeparator,
                kHideAllCables, kShakeCables, kCablesBase, kCableStyleBase, kCableOpacityBase, kAnimateCables, kSeparator,
                kClassicLook, kMorphGroupColours, kShowLoadEstimate};
    if (menu == "Patch")
        return {kShowSettings, kPatchNotes, kRename, kPerformanceSettings, kSeparator,
                kParameterPages, kPatchAdjuster, kSeparator,
                kCopyVariationBase, kRecallInit, kSeparator,
                kMutator, kRandomize, kMutate, kSeparator,
                kInsertPatch, kDeleteUnused, kRemoveBendPoints, kSeparator,
                kMidiControllersMenu};
    if (menu == "MIDI Controllers")
        return {kAssignMidiSelection, kDeassignMidiSelection, kDeassignAllMidi};
    if (menu == "Synth")
        return {kSynthG2, kSynthEmulated, kSynthDisconnect, kSeparator,
                kSendPatchBase, kSendPerformance, kGetPatchBase, kGetPerformance, kUnbind, kPerfModeToggle, kSeparator,
                kSynthMemory, kSynthSettings, kSeparator,
                kSendControllerSnapshot, kDumpOne, kSeparator,
                kEmulatedMenu};
    if (menu == "Emulated G2")
        return {kEmulatorFirmware, kSeparator,
                kEmulatorBufferBase, kEmulatorExpansion, kSeparator,
                kHostClock, kMixOut34, kSeparator,
                kEmulatorNetworkShare, kEmulatorVirtualUsb};
    if (menu == "Settings")
        return {kAudioSettings, kMidiOutOff, kSeparator,
                kKnobModeVertical, kWheelEditsKnobs, kDoubleClickMorph, kSeparator,
                kShowG2xModules, kSeparator,
                kDiagnosticsMenu};
    if (menu == "Diagnostics")
        return {kShowUsbLog, kFullUsbLog};
    if (menu == "Help")
        return {kModuleHelp, kQuickReference, kSeparator, kUserGuide, kAbout};
    return {};
}

} // namespace g2ui::menubar
