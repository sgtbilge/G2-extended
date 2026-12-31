#pragma once
// Platform-correct modifier key labels for tooltips and menus (X-39). Plain C++.

namespace g2ui::shortcuts {

constexpr bool isMac()
{
#ifdef __APPLE__
    return true;
#else
    return false;
#endif
}

constexpr const char* modKeyName(bool mac = isMac()) { return mac ? "Cmd" : "Ctrl"; }
constexpr const char* altKeyName(bool mac = isMac()) { return mac ? "Option" : "Alt"; }
constexpr const char* morphKeyName(bool mac = isMac()) { return mac ? "Option" : "Ctrl"; }
constexpr const char* menuCmdPrefix(bool mac = isMac()) { return mac ? "\xe2\x8c\x98" : "Ctrl+"; }
constexpr const char* menuShiftPrefix(bool mac = isMac()) { return mac ? "\xe2\x87\xa7" : "Shift+"; }

} // namespace g2ui::shortcuts
