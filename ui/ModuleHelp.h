#pragma once
// Pure C++ formatting for in-app Module Reference sheets and Quick Reference /
// Keyboard Shortcuts pages. Generated directly from g2::db (no Clavia text or
// assets shipped; all prose is G2-extended's own). Headless-testable.

#include "g2/firmware.hpp"
#include "g2/module_db.hpp"

#include <algorithm>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace g2ui {

struct ModuleHelpConnector {
    std::string name;
    std::string signalType; // Audio, Control, Logic
    std::string bandwidth;  // 96 kHz (Audio), 24 kHz (Control), Dynamic (24/96 kHz)
};

struct ModuleHelpParam {
    std::string name;
    std::string rangeText;
    std::string defaultText;
    bool morphable = false;
    bool midiAssignable = false;
};

struct ModuleHelpMode {
    std::string name;
    std::string rangeText;
    std::string defaultText;
};

struct ModuleHelpDoc {
    std::uint8_t typeId = 0;
    std::string shortName;
    std::string longName;
    std::string category;
    std::string firmwareBadge;
    std::string areasText;
    std::string description;
    bool requiresCustomFirmware = false;
    std::vector<ModuleHelpConnector> inputs;
    std::vector<ModuleHelpConnector> outputs;
    std::vector<ModuleHelpParam> params;
    std::vector<ModuleHelpMode> modes;

    std::string toPlainText() const
    {
        std::ostringstream out;
        out << (longName.empty() ? shortName : longName);
        if (!longName.empty() && longName != shortName)
            out << " (" << shortName << ")";
        out << "\n";
        out << "Category: " << category
            << "   |   ID: " << static_cast<int>(typeId)
            << "   |   Areas: " << areasText
            << "   |   Firmware: " << firmwareBadge << "\n\n";

        if (!description.empty())
            out << description << "\n\n";

        out << "INPUTS (" << inputs.size() << ")\n";
        if (inputs.empty()) {
            out << "  (none)\n";
        } else {
            for (const auto& c : inputs)
                out << "  - " << c.name << "  [" << c.signalType << ", " << c.bandwidth << "]\n";
        }
        out << "\n";

        out << "OUTPUTS (" << outputs.size() << ")\n";
        if (outputs.empty()) {
            out << "  (none)\n";
        } else {
            for (const auto& c : outputs)
                out << "  - " << c.name << "  [" << c.signalType << ", " << c.bandwidth << "]\n";
        }
        out << "\n";

        out << "CONTROLS (" << params.size() << ")\n";
        if (params.empty()) {
            out << "  (none)\n";
        } else {
            for (const auto& p : params) {
                out << "  - " << p.name << ": " << p.rangeText
                    << "  (default: " << p.defaultText << ")";
                if (p.morphable || p.midiAssignable) {
                    out << "  [";
                    if (p.morphable)
                        out << "Morph";
                    if (p.morphable && p.midiAssignable)
                        out << ", ";
                    if (p.midiAssignable)
                        out << "MIDI";
                    out << "]";
                }
                out << "\n";
            }
        }

        if (!modes.empty()) {
            out << "\nMODES (" << modes.size() << ")\n";
            for (const auto& m : modes)
                out << "  - " << m.name << ": " << m.rangeText
                    << "  (default: " << m.defaultText << ")\n";
        }
        return out.str();
    }
};

namespace detail {

inline std::string signalTypeName(g2::db::SignalType t)
{
    switch (t) {
    case g2::db::SignalType::Audio: return "Audio";
    case g2::db::SignalType::Control: return "Control";
    case g2::db::SignalType::Logic: return "Logic";
    }
    return "Signal";
}

inline std::string connectorRateText(const g2::db::ConnectorDef& c)
{
    if (c.bandwidth == g2::db::Bandwidth::Dynamic)
        return "Dynamic (24/96 kHz)";
    if (c.type == g2::db::SignalType::Audio || c.color == g2::db::ConnColor::Red)
        return "96 kHz";
    return "24 kHz";
}

inline std::string areasAllowedText(std::uint8_t contexts)
{
    const bool fx = (contexts & 0b001) != 0;
    const bool va = (contexts & 0b010) != 0;
    if (va && fx)
        return "Voice Area & FX Area";
    if (va)
        return "Voice Area only";
    if (fx)
        return "FX Area only";
    return "Internal";
}

inline std::string formatValueOrRaw(const std::string& formatted, std::uint8_t raw)
{
    return formatted.empty() ? std::to_string(static_cast<int>(raw)) : formatted;
}

} // namespace detail

inline ModuleHelpDoc formatModuleHelp(const g2::db::ModuleDef& def)
{
    ModuleHelpDoc doc;
    doc.typeId = def.typeId;
    doc.shortName = def.shortName ? def.shortName : "";
    doc.longName = def.longName ? def.longName : doc.shortName;
    const auto cats = g2::db::categories();
    if (def.category >= 0 && static_cast<std::size_t>(def.category) < cats.size())
        doc.category = cats[static_cast<std::size_t>(def.category)].name;
    else
        doc.category = "Utility";
    doc.requiresCustomFirmware = def.minFirmware >= g2::firmware::kG2xV200;
    if (doc.requiresCustomFirmware)
        doc.firmwareBadge = "G2X+ " + g2::firmware::formatVersion(def.minFirmware) + " (Preview / Unreleased)";
    else if (def.typeId == 30) // Device module: Aftertouch jack gets per-voice PolyAT on G2X+ v2.00
        doc.firmwareBadge = "Stock OS (PolyAT preview on G2X+ v2.00)";
    else
        doc.firmwareBadge = "Stock OS (v1.40+)";
    doc.areasText = detail::areasAllowedText(def.contexts);
    doc.description = def.description ? def.description : "";

    for (const auto& c : def.inputs)
        doc.inputs.push_back({c.name ? c.name : "", detail::signalTypeName(c.type), detail::connectorRateText(c)});
    for (const auto& c : def.outputs)
        doc.outputs.push_back({c.name ? c.name : "", detail::signalTypeName(c.type), detail::connectorRateText(c)});

    std::vector<std::uint8_t> defParams(def.params.size());
    for (std::size_t i = 0; i < def.params.size(); ++i)
        defParams[i] = def.params[i].defaultValue;
    std::vector<std::uint8_t> defModes(def.modes.size());
    for (std::size_t i = 0; i < def.modes.size(); ++i)
        defModes[i] = def.modes[i].defaultValue;

    for (std::size_t i = 0; i < def.params.size(); ++i) {
        const auto& p = def.params[i];
        auto valsMin = defParams;
        valsMin[i] = p.min;
        auto valsMax = defParams;
        valsMax[i] = p.max;
        const auto lo = detail::formatValueOrRaw(g2::db::formatParam(def, i, valsMin, defModes), p.min);
        const auto hi = detail::formatValueOrRaw(g2::db::formatParam(def, i, valsMax, defModes), p.max);
        const auto dv = detail::formatValueOrRaw(g2::db::formatParam(def, i, defParams, defModes), p.defaultValue);
        std::string range = (lo == hi) ? lo : (lo + " .. " + hi);
        if (p.momentary)
            range += " (momentary)";
        doc.params.push_back({p.name ? p.name : ("Param " + std::to_string(i)), range, dv, p.morphable, p.midiAssignable});
    }

    for (std::size_t i = 0; i < def.modes.size(); ++i) {
        const auto& m = def.modes[i];
        const auto lo = detail::formatValueOrRaw(g2::db::formatMode(def, i, m.min), m.min);
        const auto hi = detail::formatValueOrRaw(g2::db::formatMode(def, i, m.max), m.max);
        const auto dv = detail::formatValueOrRaw(g2::db::formatMode(def, i, m.defaultValue), m.defaultValue);
        doc.modes.push_back({m.name ? m.name : ("Mode " + std::to_string(i)),
                             (lo == hi) ? lo : (lo + " .. " + hi), dv});
    }
    return doc;
}

// All user-placeable modules sorted alphabetically by shortName (for the Module Reference browser).
inline std::vector<const g2::db::ModuleDef*> helpableModules()
{
    std::vector<const g2::db::ModuleDef*> out;
    for (const auto& m : g2::db::modules()) {
        if (m.kind == g2::db::ModuleKind::Module && m.selectable)
            out.push_back(&m);
    }
    std::sort(out.begin(), out.end(), [](const g2::db::ModuleDef* a, const g2::db::ModuleDef* b) {
        return std::string(a->shortName ? a->shortName : "") < std::string(b->shortName ? b->shortName : "");
    });
    return out;
}

struct QuickRefSection {
    std::string title;
    std::string body;
};

inline std::vector<QuickRefSection> quickReferenceSections(bool isMac)
{
    const std::string cmd = isMac ? "Cmd" : "Ctrl";
    const std::string alt = isMac ? "Option" : "Alt";
    const std::string copyMod = isMac ? "Option" : "Ctrl";

    std::ostringstream shortcuts;
    shortcuts
        << "GENERAL & WINDOWS\n"
        << "  " << cmd << "+N              New Patch\n"
        << "  " << cmd << "+O              Open Patch or Performance\n"
        << "  " << cmd << "+B              Patch Library & Synth Memory (Disk / Patches / Perfs)\n"
        << "  " << cmd << "+S / Shift+" << cmd << "+S   Save / Save As\n"
        << "  " << cmd << "+L              Toggle Edit / Live View (Emulated G2 or USB hardware)\n"
        << "  " << cmd << "+F              Parameter Pages & Overview (120 knobs + Global Pages)\n"
        << "  Shift+" << cmd << "+F        Find Module in Module Bar\n"
        << "  " << cmd << "+P              Toggle Patch Settings Strip\n"
        << "  " << cmd << "+R              Performance Settings (when editing a Performance)\n"
        << "  " << cmd << "+J              Floating Patch Notes (Textpad)\n"
        << "  " << cmd << "+2              Patch Mutator\n"
        << "  " << cmd << "+3              Patch Adjuster (8 macro tone/envelope knobs)\n"
        << "  " << cmd << "+G              Synth Settings\n"
        << "  " << cmd << "+U              Get Patch from Synth's Focused Slot\n"
        << "  " << cmd << "+M              Send MIDI Controller Snapshot\n"
        << "  " << cmd << "+1              Request SysEx Dump One\n"
        << "  F1                 Module Reference (for selected module, or browse all)\n"
        << "  " << cmd << "+/              Quick Reference & Shortcuts\n\n"
        << "EDITING & VIEW\n"
        << "  " << cmd << "+Z / Shift+" << cmd << "+Z   Undo / Redo\n"
        << "  " << cmd << "+X / C / V      Cut / Copy / Paste Modules\n"
        << "  " << cmd << "+E              Paste Parameters into matching selected modules\n"
        << "  " << cmd << "+D              Duplicate Selection\n"
        << "  " << cmd << "+A              Select All in Active Area\n"
        << "  Delete / Backspace Delete selected modules or highlighted cable chain\n"
        << "  " << cmd << "+= / - / 0      Zoom In / Zoom Out / Reset 100%\n"
        << "  Shift+" << cmd << "+0        Zoom to Fit both areas\n"
        << "  Space              Hide / Show All Cables\n"
        << "  Ctrl+Space         Shake Curved Cables\n\n"
        << "CLASSIC SINGLE-KEY SHORTCUTS (Patch Canvas)\n"
        << "  1 .. 8             Select Variation 1..8 (Right-click Variation for Copy/Init)\n"
        << "  A .. D             Select Performance Slot A..D\n"
        << "  V / F              Focus Voice Area / FX Area\n"
        << "  L                  Learn Last MIDI CC for focused parameter\n"
        << "  M                  Open MIDI Controller dialog for focused parameter\n"
        << "  R                  Start / Stop Performance Master Clock\n"
        << "  Arrows             Step focused parameter (Up/Down) or walk params (Left/Right)\n"
        << "  Shift+Arrows       Move focus to neighbouring module\n"
        << "  " << copyMod << "+Up/Down        Step morph range in focused morph group\n"
        << "  Tab / Shift+Tab    Switch Module Bar category; < / > walks modules; Return adds\n"
        << "  F5 .. F8 (hold)    Hint overlays (Knobs, MIDI CCs, Morphs, Parameter Values)\n\n"
        << "PATCH MUTATOR KEYS (while Mutator window is open)\n"
        << "  U Mutate Mother  |  N Randomize  |  I Interpolate  |  X Cross\n"
        << "  S Store Child    |  O Set Mother |  T Set Father   |  E Mutate Current\n\n"
        << "MOUSE & LIVE VIEW MODIFIERS\n"
        << "  Shift + drag       Fine adjustment on any knob or slider\n"
        << "  " << alt << " + drag         Adjust morph range in focused morph group\n"
        << "  " << copyMod << " + drag module   Copy selected modules to drop position\n"
        << "  Right-click module Cut/Copy/Assign/Help/Replace/Colour/Exclude From Mutation\n"
        << "  Right-click knob   Morph Assign, Knob Page, MIDI CC, Default, Type a Value...\n"
        << "  Right-click cable  Chain Colour, Delete Chain, Add/Remove Bend Point\n"
        << "  Live View          Z/X octave; " << alt << "+click latches panel buttons;\n"
        << "                     double-click LCD above Keyboard Assign for Patch Library;\n"
        << "                     right-click Mic Level knob to toggle Mic preamp on In 1.\n";

    std::ostringstream g2x;
    g2x
        << "G2X+ v2.00 CUSTOM DSP56367 MODULES (14 Modules - Preview / Unreleased Firmware)\n"
        << "NOTE: Today, G2-extended runs on Clavia's official Nord Modular G2 OS v1.62.\n"
        << "The augmented G2X+ v2.00 firmware extensions are NOT publicly released yet\n"
        << "(pending discussion with Clavia), and no Clavia binaries are ever distributed.\n"
        << "These 14 modules are hidden by default on stock OS v1.62; enable\n"
        << "Settings > Show G2X+ v2.00 Modules (Preview) to inspect them, or connect a\n"
        << "v2.00 synth/emulator to unlock them automatically.\n\n"
        << "SHAPERS & DYNAMICS\n"
        << "  WaveFold  (ID  2)  3-pass West-Coast triangle wavefolder (In -> Out; Fold, Bias)\n"
        << "  TanhDrive (ID 14)  Cubic soft-clipping saturator x - x^3/3 (In -> Out; Drive)\n"
        << "  RectMix   (ID 16)  Continuous Dry / Half-Wave / Full-Wave rectifier (In -> Out; Mix)\n"
        << "  BitCrush  (ID 37)  Exponential S&H sample-rate reducer (In -> Out; Rate)\n\n"
        << "FILTERS, GATES & RESONATORS\n"
        << "  LPG       (ID 10)  Buchla coupled 1-pole LPF + VCA gate (In, CV -> Out; Level)\n"
        << "  Diode303  (ID 77)  Acid TB-303 4-pole nonlinear diode ladder (In, CV -> Out; Cut, Res)\n"
        << "  CombDamp  (ID 93)  Damped 4-sample micro-comb resonator (In -> Out; Fdbk, Damp)\n\n"
        << "OSCILLATORS & DELAY\n"
        << "  Supersaw  (ID 73)  3-osc detuned JP-8000 supersaw (Pitch -> Out; Tune, Detune)\n"
        << "  SubOct    (ID 80)  CMOS flip-flop -1/-2 sub-octave generator (In -> Out, -1, -2; Mix)\n"
        << "  Z1Delay   (ID 11)  Exact 1-sample delay z^-1 (In -> Out; no controls)\n\n"
        << "CONTROL, LOGIC & SEQUENCING\n"
        << "  MathOps   (ID 39)  4-output analog computer (A, B -> Sum, Diff, Min, Max)\n"
        << "  Maths     (ID 67)  Dual-slope Rise/Fall slew + EOC gate (In -> Out, EOC; Rise, Fall)\n"
        << "  Turing    (ID 65)  8-step looping random shift-register CV+Gate (Clk -> CV, Gate; Lock)\n"
        << "  Euclidean (ID 70)  Bjorklund Euclidean rhythm generator (Clk, Rst -> Trig; Steps, Hits)\n\n"
        << "EXPRESSIVE CONTROLLERS (PolyAT & Release Velocity)\n"
        << "  PolyAT (MIDI 0xA0) On G2X+ v2.00 firmware, both Voice Area Morph Group 4 (Aft.Tch)\n"
        << "                     and the Voice Area Device.Aftertouch jack respond per voice.\n"
        << "                     Channel Aftertouch (0xD0) remains 100% compatible.\n"
        << "  Release Velocity   Available on Keyboard.Release (works on stock OS & v2.00).\n"
        << "  Firmware Badges    [Stock] runs on stock OS v1.40+ / v1.62;\n"
        << "                     [v2.00*] stock-compatible, enhanced with per-voice PolyAT on v2.00;\n"
        << "                     [v2.00] requires G2X+ v2.00 custom modules.\n";

    std::ostringstream workflows;
    workflows
        << "EMULATED G2 & CUSTOM FIRMWARE\n"
        << "  1. Choose Synth > Use Emulated G2 (or press " << cmd << "+L for Live View).\n"
        << "  2. Point it at Clavia's free 'Nord Modular G2 OS v1.62 Update.dmg' for stock OS,\n"
        << "     or choose an augmented G2X+ v2.00 '.nmg2' image via\n"
        << "     Synth > Emulated G2 > Choose G2 OS...\n"
        << "  3. Use Synth > Emulated G2 > Buffer to trade latency vs CPU headroom, or\n"
        << "     Voice Expansion Board to benchmark and enable 8-DSP G2X polyphony.\n\n"
        << "CONNECTING A REAL G2 / G2X OVER USB\n"
        << "  - Choose Synth > G2 or G2X (USB). Live View (" << cmd << "+L), Parameter Pages (" << cmd << "+F),\n"
        << "    Patch Library (" << cmd << "+B), and Synth Memory all sync live over USB.\n"
        << "  - For full expressive MIDI (velocity, PolyAT, pitch/mod wheels) into hardware,\n"
        << "    select your MIDI port in Settings > Forward MIDI to Hardware G2.\n"
        << "  - Windows requires the WinUSB driver (via Zadig); Linux needs a udev rule\n"
        << "    for VID 0x0FFC / PID 0x0002. Check Settings > Diagnostics > Show USB Log\n"
        << "    if troubleshooting.\n\n"
        << "UNIFIED PATCH LIBRARY & SYNTH MEMORY (" << cmd << "+B)\n"
        << "  - Disk tab: add folders via Folders > Add Folder..., filter with clickable\n"
        << "    category/module/firmware facets, press Space to audition without modifying\n"
        << "    your open document, click Slot [A][B][C][D] to open directly into a slot,\n"
        << "    or right-click -> Store in Synth... to write straight to flash.\n"
        << "  - Synth Patches / Synth Perfs tabs: browse hardware/emulated banks, sort by\n"
        << "    Num/Name/Cat, Delete Program/Bank, Import Bank (folder/.pchList -> flash),\n"
        << "    and Export Bank (flash -> folder + .pchList).\n\n"
        << "CLASSIC LOOK & SETTINGS STORAGE\n"
        << "  - View > Classic Look extracts Clavia's original module artwork at run time\n"
        << "    from your local v1.62 '.dmg' (never bundled).\n"
        << "  - Settings, Emulated G2 flash.bin, ClassicSkin cache, and PatchLibrary.cache\n"
        << "    live in the shared G2fresh settings folder (~/Library/Application Support/G2fresh\n"
        << "    on macOS, %APPDATA%\\G2fresh on Windows, ~/.config/G2fresh on Linux).\n";

    return {
        {"Shortcuts & Mouse", shortcuts.str()},
        {"G2X+ v2.00 Modules", g2x.str()},
        {"Workflows & Setup", workflows.str()},
    };
}

} // namespace g2ui
