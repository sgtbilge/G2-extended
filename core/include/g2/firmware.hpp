// Firmware requirement & capability analysis for Nord Modular G2 patches and
// performances. Derived directly from patch contents (module type IDs, VA
// PolyAT morphs/Device.AftTouch, Keyboard.Release) so it works on any file,
// plus helpers to write backwards-compatible Info= header tags on line 4
// (ignored by Clavia's original editor and outside the CRC).
#pragma once

#include "g2/patch.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace g2::firmware {

inline constexpr std::uint16_t kStockFirmware = 140; // stock Nord Modular G2 OS v1.40+
inline constexpr std::uint16_t kG2xV200       = 200; // custom G2X+ OS v2.00 (custom modules + PolyAT)

struct Requirement {
    std::uint16_t minFirmware = kStockFirmware; // hard requirement (synth < minFirmware will reject the patch)
    std::uint16_t recFirmware = kStockFirmware; // recommended firmware (e.g. v2.00 for true per-voice PolyAT)
    bool usesCustomModules = false;
    bool usesPolyAt = false;   // VA Morph Group 4 (Aft.Tch) or VA Device.AftTouch
    bool usesRelVel = false;   // VA Keyboard.Release (pin 3)
    std::vector<std::string> customModules; // sorted unique short names of custom modules used

    bool requiresCustomFirmware() const { return minFirmware >= kG2xV200; }
    bool recommendsCustomFirmware() const { return !requiresCustomFirmware() && recFirmware >= kG2xV200; }

    // Short badge text: "v2.00" (required), "v2.00*" (PolyAT enhanced), or "Stock".
    std::string badge() const;
    // Concise comma-separated list of custom modules, e.g. "Diode303, WaveFold".
    std::string customModuleList() const;
    // Single-line human-readable summary for detail panes and tooltips.
    std::string summary() const;
};

// Format firmware x100 as "v2.00", "v1.62", etc.
std::string formatVersion(std::uint16_t fw);

// Analyze a single patch or all active/non-empty slots of a performance.
Requirement analyze(const Patch& patch);
Requirement analyze(const Performance& perf);

// Merge `other` into `dst` (max firmware versions, union of flags and custom module names).
void merge(Requirement& dst, const Requirement& other);

// Build line 4 of the .pch2/.prf2 text header ("Info=BUILD 320; MIN_FW=...").
// Preserves the existing build prefix before any previous "; MIN_FW=" tag.
// Pure stock patches with no expressive tags return the clean base Info= line unchanged.
std::string buildInfoLine(std::string_view existingLine, const Requirement& req);

// Return a copy of `textHeader` with line 4 updated via buildInfoLine().
std::vector<std::string> withFirmwareInfoHeader(std::vector<std::string> textHeader,
                                                file::FileType type,
                                                const Requirement& req);

} // namespace g2::firmware
