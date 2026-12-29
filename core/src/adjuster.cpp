#include "g2/adjuster.hpp"

#include "g2/edit.hpp"
#include "g2/mutate.hpp"

#include <algorithm>
#include <cmath>

namespace g2::adjuster {

const char* knobName(Knob k)
{
    switch (k) {
    case Knob::Attack:    return "Attack";
    case Knob::Decay:     return "Decay";
    case Knob::Sustain:   return "Sustain";
    case Knob::Release:   return "Release";
    case Knob::ModRate:   return "Mod. Rate";
    case Knob::Timbre:    return "Timbre";
    case Knob::Resonance: return "Resonance";
    case Knob::Effects:   return "Effects";
    case Knob::Count:     break;
    }
    return "";
}

std::optional<Knob> knobFor(u8 moduleType, std::size_t param)
{
    const auto clsOpt = mutate::paramClass(moduleType, param);
    if (!clsOpt)
        return std::nullopt;
    switch (*clsOpt) {
    // Attack: envelope, compressor, noise gate, envelope follower Attack (manual p113).
    case 0x0b:
        return Knob::Attack;
    // Decay: envelope Decay, multi-stage Time 2..4, drum/string decay.
    case 0x0c:
    case 0x10:
    case 0x53:
        return Knob::Decay;
    // Sustain: envelope Sustain, multi-stage Levels / Breakpoints.
    case 0x0d:
        return Knob::Sustain;
    // Release: envelope Release, EnvD Decay, compressor/gate/follower Release.
    case 0x0e:
        return Knob::Release;
    // Mod. Rate: LFO rates, Random rates, Flanger/Phaser LFO rates.
    case 0x16:
    case 0x41:
    case 0x88:
        return Knob::ModRate;
    // Timbre: filter cutoff, FM amounts, osc/shaper wave shape & drive, brightness, feedback, bits.
    case 0x05:
    case 0x06:
    case 0x11:
    case 0x22:
    case 0x25:
    case 0x54:
    case 0x62:
    case 0x86:
    case 0x8b:
    case 0x8e:
        return Knob::Timbre;
    // Resonance: filter resonance, phaser/flanger/comb feedback.
    case 0x12:
    case 0x21:
    case 0x87:
        return Knob::Resonance;
    // Effects: dry/wet mixes (Reverb Mix, StChorus Amount, Delay Dry/Wet).
    case 0x29:
    case 0x83:
        return Knob::Effects;
    default:
        return std::nullopt;
    }
}

Baseline capture(const Patch& patch, u8 variation)
{
    Baseline base;
    base.variation = variation;
    for (Location loc : {Location::Va, Location::Fx}) {
        for (const auto& m : patch.area(loc).modules) {
            const auto* def = m.def();
            if (!def || variation >= m.params.size())
                continue;
            const auto& vals = m.params[variation];
            for (std::size_t p = 0; p < vals.size() && p < def->params.size(); ++p) {
                const auto k = knobFor(m.type, p);
                if (!k)
                    continue;
                const u8 maxVal = def->params[p].max;
                if (maxVal == 0)
                    continue;
                base.entries.push_back({loc, m.index, static_cast<u8>(p), vals[p], maxVal, *k});
                ++base.counts[static_cast<std::size_t>(*k)];
            }
        }
    }
    return base;
}

int apply(Patch& patch, const Baseline& base, const Offsets& offsets)
{
    int changed = 0;
    for (const auto& e : base.entries) {
        const auto* m = patch.area(e.location).find(e.module);
        if (!m || base.variation >= m->params.size() || e.param >= m->params[base.variation].size())
            continue;
        const int off = std::clamp(offsets.values[static_cast<std::size_t>(e.knob)], kMinOffset, kMaxOffset);
        const int delta = static_cast<int>(std::lround((static_cast<double>(off) / static_cast<double>(kMaxOffset))
                                                       * static_cast<double>(e.maxValue)));
        const auto target = static_cast<u8>(std::clamp(static_cast<int>(e.baseValue) + delta, 0, static_cast<int>(e.maxValue)));
        if (m->params[base.variation][e.param] != target) {
            edit::setParam(patch, e.location, e.module, e.param, base.variation, target);
            ++changed;
        }
    }
    return changed;
}

} // namespace g2::adjuster
