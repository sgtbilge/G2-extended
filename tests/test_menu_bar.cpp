// The menu bar (MenuBar.h): streamlined 7-menu layout (File, Edit, View, Patch, Synth, Settings, Help)
// keeping every G2 and G2-extended command in one clear place with zero duplicates or orphans.
#include <catch2/catch_test_macros.hpp>

#include "LiveShow.h"
#include "MenuBar.h"
#include "PlatformShortcuts.h"

#include <algorithm>
#include <map>
#include <set>

using namespace g2ui;
using namespace g2ui::menuid;
using g2ui::menubar::kSeparator;

namespace {

bool has(const std::vector<int>& items, int id)
{
    return std::find(items.begin(), items.end(), id) != items.end();
}

} // namespace

TEST_CASE("The menu bar uses the streamlined 7-menu organization")
{
    CHECK(menubar::names(true) == std::vector<std::string>{"File", "Edit", "View", "Patch", "Synth", "Settings", "Help"});
    CHECK(menubar::names(false) == std::vector<std::string>{"File", "Edit", "View", "Patch", "Settings", "Help"});
}

TEST_CASE("Each menu holds its own commands, and every command is in exactly one menu")
{
    using menubar::items;

    CHECK(items("Edit")
          == std::vector<int>{kUndo, kRedo, kSeparator, kCut, kCopy, kPaste, kPasteParams, kDuplicate, kDelete,
                              kSeparator, kSelectAll, kFindModule});

    // Patch consolidates patch settings, performance settings, parameter pages, adjuster, variations, mutator, and MIDI controller tools
    for (const int id : {int(kShowSettings), int(kPatchNotes), int(kRename), int(kPerformanceSettings),
                         int(kParameterPages), int(kPatchAdjuster),
                         int(kCopyVariationBase), int(kRecallInit), int(kMutator), int(kRandomize), int(kMutate),
                         int(kInsertPatch), int(kDeleteUnused), int(kRemoveBendPoints), int(kMidiControllersMenu)})
        CHECK(has(items("Patch"), id));
    CHECK(items("MIDI Controllers")
          == std::vector<int>{kAssignMidiSelection, kDeassignMidiSelection, kDeassignAllMidi});

    // File keeps standard document actions up front and groups Clavia slot actions cleanly in a submenu
    CHECK(has(items("File"), kSlotFileMenu));
    CHECK(items("Slot Actions")
          == std::vector<int>{kNewToBase, kOpenToBase, kSaveFromBase, kSeparator, kSaveInitPatch1, kSaveInitPatch2});

    // Synth consolidates hardware G2, emulated G2, transfers, banks, synth settings, and MIDI dump utilities
    CHECK(items("Synth")
          == std::vector<int>{kSynthG2, kSynthEmulated, kSynthDisconnect, kSeparator,
                              kSendPatchBase, kSendPerformance, kGetPatchBase, kGetPerformance, kUnbind, kPerfModeToggle,
                              kSeparator, kSynthMemory, kSynthSettings, kSeparator,
                              kSendControllerSnapshot, kDumpOne, kSeparator, kEmulatedMenu});
    CHECK(items("Emulated G2")
          == std::vector<int>{kEmulatorFirmware, kSeparator, kEmulatorBufferBase, kEmulatorExpansion, kSeparator,
                              kHostClock, kMixOut34, kSeparator, kEmulatorNetworkShare, kEmulatorVirtualUsb});

    // Settings consolidates Audio/MIDI, knob control mode, editor controls, preview module toggle, and USB diagnostics
    CHECK(items("Settings")
          == std::vector<int>{kAudioSettings, kMidiOutOff, kSeparator, kKnobModeVertical, kWheelEditsKnobs,
                              kDoubleClickMorph, kSeparator, kShowG2xModules, kSeparator, kDiagnosticsMenu});
    CHECK(items("Diagnostics") == std::vector<int>{kShowUsbLog, kFullUsbLog});
    CHECK(items("Help") == std::vector<int>{kModuleHelp, kQuickReference, kSeparator, kUserGuide, kAbout});

    // Every leaf command appears in exactly one menu or submenu (and never Virtual G2)
    const std::set<int> all{kNew, kNewPerformance, kOpen, kNewToBase, kOpenToBase, kRecentBase, kPatchLibrary, kSave,
                            kSaveAs, kSaveFromBase, kSaveInitPatch1, kSaveInitPatch2, kPerformanceSettings, kUndo, kRedo,
                            kCut, kCopy, kPaste, kDuplicate, kSelectAll, kSaveSelection, kInsertPatch, kCopyVariationBase,
                            kRecallInit, kRandomize, kMutate, kMutator, kParameterPages, kPatchAdjuster, kRename,
                            kPatchNotes, kDeleteUnused, kAssignMidiSelection, kDeassignMidiSelection, kDeassignAllMidi,
                            kLiveMode, kZoomIn, kZoomOut, kZoomReset, kZoomFit, kShowSettings, kCablesBase, kHideAllCables,
                            kShakeCables, kCableStyleBase, kCableOpacityBase, kRemoveBendPoints, kClassicLook,
                            kAnimateCables, kKnobModeVertical, kWheelEditsKnobs, kDoubleClickMorph, kMorphGroupColours,
                            kShowLoadEstimate, kAudioSettings, kMidiOutOff, kSynthG2, kSynthEmulated, kEmulatorFirmware,
                            kHostClock, kMixOut34, kEmulatorBufferBase, kEmulatorExpansion, kEmulatorNetworkShare,
                            kEmulatorVirtualUsb, kSynthDisconnect,
                            kSynthSettings, kSendPerformance, kSendPatchBase, kGetPatchBase, kGetPerformance, kSynthMemory,
                            kUnbind, kPerfModeToggle, kSendControllerSnapshot, kDumpOne, kShowUsbLog, kFullUsbLog,
                            kModuleHelp, kQuickReference, kUserGuide, kAbout, kFindModule, kShowG2xModules, kDelete, kPasteParams};
    std::map<int, int> seen;
    for (const auto& menu : menubar::names(true))
        for (const int id : items(menu))
            ++seen[id];
    for (const std::string sub : {"Slot Actions", "MIDI Controllers", "Emulated G2", "Diagnostics"})
        for (const int id : items(sub))
            ++seen[id];
    for (const int id : all) {
        INFO("command " << id);
        CHECK(seen[id] == 1);
    }
    CHECK(seen.count(kSynthVirtual) == 0);
}

TEST_CASE("The Live view is available with the Emulated G2 or a connected G2 on USB")
{
    CHECK(liveViewAvailable(true, false));
    CHECK(liveViewAvailable(true, true));
    CHECK(liveViewAvailable(false, true));
    CHECK_FALSE(liveViewAvailable(false, false));
}

TEST_CASE("Platform shortcut labels match macOS vs Windows/Linux conventions (X-39)")
{
    CHECK(std::string(shortcuts::modKeyName(true)) == "Cmd");
    CHECK(std::string(shortcuts::modKeyName(false)) == "Ctrl");
    CHECK(std::string(shortcuts::altKeyName(true)) == "Option");
    CHECK(std::string(shortcuts::altKeyName(false)) == "Alt");
    CHECK(std::string(shortcuts::morphKeyName(true)) == "Option");
    CHECK(std::string(shortcuts::morphKeyName(false)) == "Ctrl");
    CHECK(std::string(shortcuts::menuCmdPrefix(false)) == "Ctrl+");
    CHECK(std::string(shortcuts::menuShiftPrefix(false)) == "Shift+");
}
