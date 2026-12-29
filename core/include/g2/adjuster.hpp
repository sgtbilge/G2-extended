// The Patch Adjuster (manual pp. 113-114, Cmd/Ctrl-3): 8 bipolar macro offset
// knobs (-50..+50) that relatively adjust all parameters of a category across
// the active variation without modifying the patch's routing or morphs.
#pragma once

#include "g2/patch.hpp"

#include <array>
#include <optional>
#include <vector>

namespace g2::adjuster {

enum class Knob : int {
    Attack = 0,
    Decay = 1,
    Sustain = 2,
    Release = 3,
    ModRate = 4,
    Timbre = 5,
    Resonance = 6,
    Effects = 7,
    Count = 8,
};

inline constexpr int kKnobCount = static_cast<int>(Knob::Count);
inline constexpr int kMinOffset = -50;
inline constexpr int kMaxOffset = 50;

const char* knobName(Knob k);
// Classifies a module parameter into one of the 8 Patch Adjuster macros using
// the editor's paramClass taxonomy, or nullopt if unaffected.
std::optional<Knob> knobFor(u8 moduleType, std::size_t param);

struct Offsets {
    std::array<int, kKnobCount> values{};
    bool isZero() const
    {
        for (int v : values)
            if (v != 0)
                return false;
        return true;
    }
};

struct Baseline {
    struct Entry {
        Location location = Location::Va;
        u8 module = 0;
        u8 param = 0;
        u8 baseValue = 0;
        u8 maxValue = 127;
        Knob knob = Knob::Attack;
    };
    u8 variation = 0;
    std::vector<Entry> entries;
    std::array<int, kKnobCount> counts{};
};

// Captures the baseline values of all affected parameters in `variation`.
Baseline capture(const Patch& patch, u8 variation);

// Applies relative offsets against `base` into `patch` (in `base.variation`).
// Returns the number of parameters whose value changed.
int apply(Patch& patch, const Baseline& base, const Offsets& offsets);

} // namespace g2::adjuster
