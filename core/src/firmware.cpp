#include "g2/firmware.hpp"

#include "g2/module_db.hpp"

#include <algorithm>
#include <cstdio>

namespace g2::firmware {
namespace {

constexpr u8 kKeyboardType = 1;
constexpr u8 kDeviceType   = 30;

void addCustomName(std::vector<std::string>& list, const char* name)
{
    if (name == nullptr || *name == '\0')
        return;
    const std::string s(name);
    if (std::find(list.begin(), list.end(), s) == list.end())
        list.push_back(s);
}

bool morphGroup4IsAftertouch(const Patch& patch, std::size_t varIdx)
{
    for (const auto& sm : patch.settings) {
        if (sm.index == 1) {
            if (varIdx < sm.params.size() && sm.params[varIdx].size() >= 12)
                return sm.params[varIdx][11] == 1; // Src Gr4: 1 = Aftertouch, 0 = manual dial
            if (!sm.params.empty() && sm.params[0].size() >= 12)
                return sm.params[0][11] == 1;
            return true;
        }
    }
    return true;
}

} // namespace

std::string formatVersion(std::uint16_t fw)
{
    char buf[16];
    std::snprintf(buf, sizeof buf, "v%u.%02u", static_cast<unsigned>(fw / 100), static_cast<unsigned>(fw % 100));
    return buf;
}

std::string Requirement::customModuleList() const
{
    std::string out;
    for (const auto& m : customModules) {
        if (!out.empty())
            out += ", ";
        out += m;
    }
    return out;
}

std::string Requirement::badge() const
{
    if (requiresCustomFirmware())
        return formatVersion(minFirmware);
    if (recommendsCustomFirmware())
        return formatVersion(recFirmware) + "*";
    return "Stock";
}

std::string Requirement::summary() const
{
    if (requiresCustomFirmware()) {
        std::string s = "Requires G2X+ firmware " + formatVersion(minFirmware);
        if (!customModules.empty())
            s += " (uses " + customModuleList() + ")";
        if (usesPolyAt || usesRelVel) {
            s += "; ";
            if (usesPolyAt && usesRelVel)
                s += "PolyAT + Release Velocity";
            else if (usesPolyAt)
                s += "PolyAT";
            else
                s += "Release Velocity";
        }
        return s;
    }
    if (recommendsCustomFirmware()) {
        std::string s = "Stock OS compatible; enhanced on G2X+ " + formatVersion(recFirmware) + " (per-voice PolyAT";
        if (usesRelVel)
            s += " + Release Velocity";
        s += ")";
        return s;
    }
    if (usesRelVel)
        return "Stock OS (" + formatVersion(kStockFirmware) + "+) with Release Velocity";
    return "Stock OS (" + formatVersion(kStockFirmware) + "+)";
}

void merge(Requirement& dst, const Requirement& other)
{
    dst.minFirmware = std::max(dst.minFirmware, other.minFirmware);
    dst.recFirmware = std::max(dst.recFirmware, other.recFirmware);
    dst.usesCustomModules = dst.usesCustomModules || other.usesCustomModules;
    dst.usesPolyAt = dst.usesPolyAt || other.usesPolyAt;
    dst.usesRelVel = dst.usesRelVel || other.usesRelVel;
    for (const auto& name : other.customModules)
        addCustomName(dst.customModules, name.c_str());
    std::sort(dst.customModules.begin(), dst.customModules.end());
}

Requirement analyze(const Patch& patch)
{
    Requirement req;
    for (const auto loc : {Location::Va, Location::Fx}) {
        for (const auto& m : patch.area(loc).modules) {
            if (const auto* def = db::find(m.type)) {
                if (def->minFirmware > kStockFirmware) {
                    req.minFirmware = std::max(req.minFirmware, def->minFirmware);
                    req.usesCustomModules = true;
                    addCustomName(req.customModules, def->shortName);
                }
            }
        }
    }
    std::sort(req.customModules.begin(), req.customModules.end());

    // Check VA cables for Device.AftTouch (pin 1) and Keyboard.Release (pin 3).
    for (const auto& c : patch.va.cables) {
        if (!c.fromIsOutput)
            continue;
        if (const auto* src = patch.va.find(c.fromModule)) {
            if (src->type == kDeviceType && c.fromConn == 1)
                req.usesPolyAt = true;
            else if (src->type == kKeyboardType && c.fromConn == 3)
                req.usesRelVel = true;
        }
    }

    // Check VA Morph Group 4 (morph == 3, Aft.Tch) when Src Gr4 == Aftertouch.
    if (!req.usesPolyAt) {
        const std::size_t nvars = std::min(patch.morphs.size(), static_cast<std::size_t>(kUserVariations));
        for (std::size_t v = 0; v < nvars && !req.usesPolyAt; ++v) {
            if (!morphGroup4IsAftertouch(patch, v))
                continue;
            for (const auto& a : patch.morphs[v].assigns) {
                if (a.location == static_cast<u8>(Location::Va) && a.morph == 3) {
                    req.usesPolyAt = true;
                    break;
                }
            }
        }
    }

    req.recFirmware = std::max(req.minFirmware, req.usesPolyAt ? kG2xV200 : kStockFirmware);
    return req;
}

Requirement analyze(const Performance& perf)
{
    Requirement total;
    for (std::size_t s = 0; s < perf.slots.size(); ++s) {
        const auto& p = perf.slots[s];
        // Analyze enabled slots, plus any non-empty slot that contains custom modules (since the synth instantiates all 4 slots).
        auto r = analyze(p);
        if (perf.header.slots[s].enabled != 0) {
            merge(total, r);
        } else if (r.usesCustomModules) {
            // Disabled slots with custom modules still fail to load on stock firmware!
            total.minFirmware = std::max(total.minFirmware, r.minFirmware);
            total.recFirmware = std::max(total.recFirmware, r.minFirmware);
            total.usesCustomModules = true;
            for (const auto& name : r.customModules)
                addCustomName(total.customModules, name.c_str());
            std::sort(total.customModules.begin(), total.customModules.end());
        }
    }
    return total;
}

std::string buildInfoLine(std::string_view existingLine, const Requirement& req)
{
    std::string base(existingLine);
    if (base.rfind("Info=", 0) != 0)
        base = "Info=BUILD 320";
    // Strip any previously appended "; MIN_FW=..." suffix so repeated saves stay idempotent.
    if (const auto pos = base.find("; MIN_FW="); pos != std::string::npos)
        base.erase(pos);

    if (!req.requiresCustomFirmware() && !req.recommendsCustomFirmware() && !req.usesRelVel)
        return base;

    std::string out = base + "; MIN_FW=" + formatVersion(req.minFirmware).substr(1);
    if (req.recFirmware > req.minFirmware)
        out += "; REC_FW=" + formatVersion(req.recFirmware).substr(1);

    std::vector<std::string> feats;
    if (req.usesCustomModules)
        feats.emplace_back("G2X_MODS");
    if (req.usesPolyAt)
        feats.emplace_back("POLYAT");
    if (req.usesRelVel)
        feats.emplace_back("RELVEL");
    if (!feats.empty()) {
        out += "; FEATURES=";
        for (std::size_t i = 0; i < feats.size(); ++i) {
            if (i != 0)
                out += ',';
            out += feats[i];
        }
    }
    return out;
}

std::vector<std::string> withFirmwareInfoHeader(std::vector<std::string> textHeader,
                                                file::FileType type,
                                                const Requirement& req)
{
    if (textHeader.size() < 4) {
        auto def = file::defaultTextHeader(type);
        for (std::size_t i = textHeader.size(); i < 4; ++i)
            textHeader.push_back(def[i]);
    }
    textHeader[3] = buildInfoLine(textHeader[3], req);
    return textHeader;
}

} // namespace g2::firmware
