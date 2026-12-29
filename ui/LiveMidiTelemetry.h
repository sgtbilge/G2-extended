// Lock-free MIDI key & expression telemetry for the Live view keyboard and deck HUD.
// Plain C++ (no JUCE) so parsing, per-key state transitions, and visual fill math are unit-testable.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace g2ui {

struct LiveKeyState {
    bool held = false;
    bool sustained = false;
    float velocity = 0.0f;        // 0 .. 1 from Note On
    float polyPressure = 0.0f;    // 0 .. 1 from Polyphonic Aftertouch (0xA0)
    float releaseVelocity = 0.0f; // 0 .. 1 from Note Off (0x80)
    bool active() const { return held || sustained; }
};

struct LiveMidiSnapshot {
    std::uint64_t generation = 0;
    std::array<LiveKeyState, 128> keys{};
    float channelPressure = 0.0f;     // 0 .. 1 from Channel Aftertouch (0xD0)
    float pitchBend = 0.0f;           // -1 .. +1 from Pitch Bend (0xE0)
    std::uint64_t pitchBendGen = 0;   // advances on MIDI Pitch Bend
    float modWheel = 0.0f;            // 0 .. 1 from CC 1
    std::uint64_t modWheelGen = 0;    // advances on MIDI CC 1
    bool sustain = false;             // CC 64 >= 64
    float lastVelocity = 0.0f;        // 0 .. 1 most recent Note On velocity
    int lastNote = -1;                // most recent Note On MIDI note
    float lastReleaseVelocity = 0.0f; // 0 .. 1 most recent 0x80 Note Off velocity
    int lastReleaseNote = -1;
    std::uint64_t releaseGen = 0;     // advances on 0x80 Note Off (drives brief REL readout)

    float effectivePressure(int note) const
    {
        if (note < 0 || note >= 128)
            return channelPressure;
        return (std::max)(channelPressure, keys[static_cast<std::size_t>(note)].polyPressure);
    }

    // True when `note` is driven by per-key Polyphonic Aftertouch (0xA0) rather than Channel AT (0xD0).
    bool isPolyPressureOn(int note) const
    {
        if (note < 0 || note >= 128)
            return false;
        const float poly = keys[static_cast<std::size_t>(note)].polyPressure;
        return poly > 0.01f && poly >= channelPressure;
    }

    int heldCount() const
    {
        int n = 0;
        for (const auto& k : keys)
            if (k.held)
                ++n;
        return n;
    }

    int sustainedCount() const
    {
        int n = 0;
        for (const auto& k : keys)
            if (k.sustained && !k.held)
                ++n;
        return n;
    }

    bool anyActive() const
    {
        for (const auto& k : keys)
            if (k.active())
                return true;
        return false;
    }

    float peakVelocity() const
    {
        float peak = 0.0f;
        bool any = false;
        for (const auto& k : keys) {
            if (k.active()) {
                any = true;
                peak = (std::max)(peak, k.velocity);
            }
        }
        return any ? peak : lastVelocity;
    }

    float peakPressure() const
    {
        float peak = channelPressure;
        for (const auto& k : keys)
            if (k.active())
                peak = (std::max)(peak, k.polyPressure);
        return peak;
    }

    bool polyPressureActive() const
    {
        for (const auto& k : keys)
            if (k.active() && k.polyPressure > 0.01f && k.polyPressure >= channelPressure)
                return true;
        return false;
    }

    bool activeBelow(int lowNote) const
    {
        const int lim = std::clamp(lowNote, 0, 128);
        for (int i = 0; i < lim; ++i)
            if (keys[static_cast<std::size_t>(i)].active())
                return true;
        return false;
    }

    bool activeAbove(int highNote) const
    {
        const int start = std::clamp(highNote + 1, 0, 128);
        for (int i = start; i < 128; ++i)
            if (keys[static_cast<std::size_t>(i)].active())
                return true;
        return false;
    }
};

struct RgbaF {
    float r = 0, g = 0, b = 0, a = 0;
};

struct KeyFillStyle {
    float heightFraction = 0.0f; // fraction of key height filled from the bottom (1/3 .. 1)
    RgbaF top{};
    RgbaF bottom{};
};

struct KeyPressureStyle {
    bool visible = false;
    bool isPoly = false;         // true: electric cyan (PolyAT 0xA0); false: hot coral-amber (Channel AT 0xD0)
    float fillFraction = 0.0f;   // 0 .. 1 inside the unoccluded front-face pressure meter trough
    RgbaF barTop{};              // bright top of the pressure meter bar
    RgbaF barBottom{};           // deeper base of the pressure meter bar
    RgbaF crest{};               // high-contrast glowing meniscus line at the top of the bar
    RgbaF rimGlow{};             // subtle halo around the active key
};

// Warm amber key-on gradient (matching EigenGoom's PianoKeyboard / Theme):
// velocity sets opacity and fills the bottom third; aftertouch pressure grows the fill up the key
// and shifts the amber progressively brighter and more vivid. Sustained-only keys dim slightly so
// held fingers remain visually distinct from pedal-held notes.
inline KeyFillStyle computeKeyFill(bool isBlack, bool held, bool sustained, float velocity, float pressure)
{
    const float v = std::clamp(velocity, 0.0f, 1.0f);
    const float p = std::clamp(pressure, 0.0f, 1.0f);
    const float sustainScale = (!held && sustained) ? 0.58f : 1.0f;

    KeyFillStyle out;
    out.heightFraction = (1.0f + 2.0f * p) / 3.0f;
    if (!isBlack) {
        // Keep velocity base warm & translucent so the dedicated PolyAT meter pops crisply above it
        const float alpha = (std::min)(0.85f, 0.18f + 0.58f * v + 0.12f * p) * sustainScale;
        out.top    = {1.00f,            0.86f - 0.16f * p, 0.58f - 0.44f * p, alpha};
        out.bottom = {0.96f + 0.04f * p, 0.70f - 0.18f * p, 0.30f - 0.26f * p, alpha};
    } else {
        const float alpha = (std::min)(0.88f, 0.24f + 0.58f * v + 0.12f * p) * sustainScale;
        out.top    = {0.85f + 0.15f * p, 0.50f + 0.18f * p, 0.14f - 0.08f * p, alpha};
        out.bottom = {0.45f + 0.40f * p, 0.24f + 0.18f * p, 0.06f - 0.04f * p, alpha};
    }
    return out;
}

// High-clarity per-key pressure gauge rendered directly in the unoccluded front face of each key:
//   - PolyAT (0xA0): electric cyan -> white-cyan crest (complements Nord Red & contrasts sharply with amber velocity)
//   - Channel AT (0xD0): hot coral-orange -> bright gold crest (clearly distinct from per-key PolyAT)
inline KeyPressureStyle computeKeyPressure(bool isBlack, bool held, bool sustained, float pressure, bool isPoly)
{
    KeyPressureStyle out;
    const float p = std::clamp(pressure, 0.0f, 1.0f);
    if (p <= 0.01f)
        return out;
    const float sustainScale = (!held && sustained) ? 0.65f : 1.0f;
    out.visible = true;
    out.isPoly = isPoly;
    out.fillFraction = p;

    if (isPoly) {
        if (!isBlack) {
            out.barTop    = {0.10f + 0.45f * p, 0.88f + 0.12f * p, 1.00f, 0.96f * sustainScale};
            out.barBottom = {0.00f,             0.54f + 0.16f * p, 0.90f + 0.10f * p, 0.96f * sustainScale};
            out.crest     = {0.85f,             0.99f,             1.00f, (0.80f + 0.20f * p) * sustainScale};
            out.rimGlow   = {0.05f,             0.78f,             1.00f, (0.35f + 0.55f * p) * sustainScale};
        } else {
            out.barTop    = {0.35f + 0.55f * p, 0.95f + 0.05f * p, 1.00f, 0.98f * sustainScale};
            out.barBottom = {0.04f,             0.64f + 0.18f * p, 0.96f, 0.98f * sustainScale};
            out.crest     = {0.95f,             1.00f,             1.00f, (0.85f + 0.15f * p) * sustainScale};
            out.rimGlow   = {0.20f,             0.92f,             1.00f, (0.45f + 0.55f * p) * sustainScale};
        }
    } else {
        if (!isBlack) {
            out.barTop    = {1.00f, 0.56f - 0.18f * p, 0.14f, 0.95f * sustainScale};
            out.barBottom = {0.94f, 0.24f - 0.06f * p, 0.08f, 0.95f * sustainScale};
            out.crest     = {1.00f, 0.93f,             0.68f, (0.80f + 0.20f * p) * sustainScale};
            out.rimGlow   = {1.00f, 0.42f,             0.12f, (0.30f + 0.50f * p) * sustainScale};
        } else {
            out.barTop    = {1.00f, 0.68f - 0.10f * p, 0.22f, 0.98f * sustainScale};
            out.barBottom = {0.95f, 0.30f,             0.10f, 0.98f * sustainScale};
            out.crest     = {1.00f, 0.95f,             0.75f, (0.85f + 0.15f * p) * sustainScale};
            out.rimGlow   = {1.00f, 0.52f,             0.16f, (0.40f + 0.55f * p) * sustainScale};
        }
    }
    return out;
}

// Lock-free MIDI input state tracker: safe to update from both the audio thread (processBlock) and
// the message thread (on-screen keyboard), and safe to snapshot from the UI timer at 60 Hz.
class LiveMidiTracker {
public:
    LiveMidiTracker() { clear(); }

    void clear()
    {
        for (auto& k : keys_)
            k.store(0, std::memory_order_relaxed);
        channelPressure_.store(0, std::memory_order_relaxed);
        pitchBendRaw_.store(8192, std::memory_order_relaxed);
        modWheel_.store(0, std::memory_order_relaxed);
        sustain_.store(false, std::memory_order_relaxed);
        lastNoteVel_.store(0, std::memory_order_relaxed);
        lastReleaseNoteVel_.store(0, std::memory_order_relaxed);
        generation_.fetch_add(1, std::memory_order_release);
    }

    void noteEvent(int note, bool down, int velocity, bool hasReleaseVelocity = false)
    {
        if (note < 0 || note >= 128)
            return;
        const auto v = static_cast<std::uint32_t>(std::clamp(velocity, 0, 127));
        const auto idx = static_cast<std::size_t>(note);
        if (down && v > 0) {
            const std::uint32_t packed = kHeldBit | v; // velocity in bits 0..6, polyPressure reset to 0
            keys_[idx].store(packed, std::memory_order_relaxed);
            lastNoteVel_.store(kValidBit | (static_cast<std::uint32_t>(note) << 8) | v, std::memory_order_relaxed);
            generation_.fetch_add(1, std::memory_order_release);
            return;
        }
        // Note Off (or Note On vel 0)
        const bool sus = sustain_.load(std::memory_order_relaxed);
        std::uint32_t cur = keys_[idx].load(std::memory_order_relaxed);
        for (;;) {
            std::uint32_t next = 0;
            if (sus && (cur & (kHeldBit | kSustainedBit)) != 0) {
                next = (cur & ~(kHeldBit | kRelMask)) | kSustainedBit;
                if (hasReleaseVelocity)
                    next |= (v << kRelShift);
            } else {
                // Fully released: clear held, sustained, polyPressure; preserve release velocity for diagnostics
                next = hasReleaseVelocity ? (v << kRelShift) : 0;
            }
            if (keys_[idx].compare_exchange_weak(cur, next, std::memory_order_relaxed))
                break;
        }
        if (hasReleaseVelocity) {
            lastReleaseNoteVel_.store(kValidBit | (static_cast<std::uint32_t>(note) << 8) | v, std::memory_order_relaxed);
            releaseGen_.fetch_add(1, std::memory_order_relaxed);
        }
        generation_.fetch_add(1, std::memory_order_release);
    }

    void processRaw(const std::uint8_t* data, std::size_t size)
    {
        if (data == nullptr || size == 0)
            return;
        const std::uint8_t status = data[0];
        if (status < 0x80 || status >= 0xF0)
            return;
        const std::uint8_t type = status & 0xF0;

        if (type == 0x90 && size >= 3) {
            const int note = data[1] & 0x7F;
            const int vel = data[2] & 0x7F;
            noteEvent(note, vel > 0, vel, false);
        } else if (type == 0x80 && size >= 3) {
            const int note = data[1] & 0x7F;
            const int rel = data[2] & 0x7F;
            noteEvent(note, false, rel, true);
        } else if (type == 0xA0 && size >= 3) {
            const int note = data[1] & 0x7F;
            const auto p = static_cast<std::uint32_t>(data[2] & 0x7F);
            const auto idx = static_cast<std::size_t>(note);
            std::uint32_t cur = keys_[idx].load(std::memory_order_relaxed);
            for (;;) {
                const std::uint32_t next = (cur & ~kPolyMask) | (p << kPolyShift);
                if (keys_[idx].compare_exchange_weak(cur, next, std::memory_order_relaxed))
                    break;
            }
            generation_.fetch_add(1, std::memory_order_release);
        } else if (type == 0xD0 && size >= 2) {
            channelPressure_.store(static_cast<std::uint32_t>(data[1] & 0x7F), std::memory_order_relaxed);
            generation_.fetch_add(1, std::memory_order_release);
        } else if (type == 0xE0 && size >= 3) {
            const int raw = (data[1] & 0x7F) | ((data[2] & 0x7F) << 7);
            pitchBendRaw_.store(raw, std::memory_order_relaxed);
            pitchBendGen_.fetch_add(1, std::memory_order_relaxed);
            generation_.fetch_add(1, std::memory_order_release);
        } else if (type == 0xB0 && size >= 3) {
            const int cc = data[1] & 0x7F;
            const int val = data[2] & 0x7F;
            if (cc == 1) {
                modWheel_.store(static_cast<std::uint32_t>(val), std::memory_order_relaxed);
                modWheelGen_.fetch_add(1, std::memory_order_relaxed);
                generation_.fetch_add(1, std::memory_order_release);
            } else if (cc == 64) {
                const bool down = val >= 64;
                const bool wasDown = sustain_.exchange(down, std::memory_order_relaxed);
                if (wasDown && !down)
                    releaseSustainedNotes();
                generation_.fetch_add(1, std::memory_order_release);
            } else if (cc == 120 || cc == 123) {
                for (auto& k : keys_)
                    k.store(0, std::memory_order_relaxed);
                channelPressure_.store(0, std::memory_order_relaxed);
                generation_.fetch_add(1, std::memory_order_release);
            } else if (cc == 121) {
                channelPressure_.store(0, std::memory_order_relaxed);
                pitchBendRaw_.store(8192, std::memory_order_relaxed);
                pitchBendGen_.fetch_add(1, std::memory_order_relaxed);
                modWheel_.store(0, std::memory_order_relaxed);
                modWheelGen_.fetch_add(1, std::memory_order_relaxed);
                if (sustain_.exchange(false, std::memory_order_relaxed))
                    releaseSustainedNotes();
                generation_.fetch_add(1, std::memory_order_release);
            }
        }
    }

    LiveMidiSnapshot snapshot() const
    {
        LiveMidiSnapshot s;
        s.generation = generation_.load(std::memory_order_acquire);
        for (std::size_t i = 0; i < 128; ++i) {
            const std::uint32_t packed = keys_[i].load(std::memory_order_relaxed);
            auto& k = s.keys[i];
            k.held = (packed & kHeldBit) != 0;
            k.sustained = (packed & kSustainedBit) != 0;
            k.velocity = static_cast<float>(packed & 0x7Fu) / 127.0f;
            k.polyPressure = static_cast<float>((packed & kPolyMask) >> kPolyShift) / 127.0f;
            k.releaseVelocity = static_cast<float>((packed & kRelMask) >> kRelShift) / 127.0f;
        }
        s.channelPressure = static_cast<float>(channelPressure_.load(std::memory_order_relaxed)) / 127.0f;
        const int pb = pitchBendRaw_.load(std::memory_order_relaxed) - 8192;
        s.pitchBend = pb >= 0 ? static_cast<float>(pb) / 8191.0f : static_cast<float>(pb) / 8192.0f;
        s.pitchBendGen = pitchBendGen_.load(std::memory_order_relaxed);
        s.modWheel = static_cast<float>(modWheel_.load(std::memory_order_relaxed)) / 127.0f;
        s.modWheelGen = modWheelGen_.load(std::memory_order_relaxed);
        s.sustain = sustain_.load(std::memory_order_relaxed);
        const std::uint32_t lv = lastNoteVel_.load(std::memory_order_relaxed);
        if ((lv & kValidBit) != 0) {
            s.lastNote = static_cast<int>((lv >> 8) & 0x7Fu);
            s.lastVelocity = static_cast<float>(lv & 0x7Fu) / 127.0f;
        }
        const std::uint32_t rv = lastReleaseNoteVel_.load(std::memory_order_relaxed);
        if ((rv & kValidBit) != 0) {
            s.lastReleaseNote = static_cast<int>((rv >> 8) & 0x7Fu);
            s.lastReleaseVelocity = static_cast<float>(rv & 0x7Fu) / 127.0f;
        }
        s.releaseGen = releaseGen_.load(std::memory_order_relaxed);
        return s;
    }

private:
    static constexpr std::uint32_t kPolyShift = 7;
    static constexpr std::uint32_t kPolyMask = 0x7Fu << kPolyShift;
    static constexpr std::uint32_t kHeldBit = 1u << 14;
    static constexpr std::uint32_t kSustainedBit = 1u << 15;
    static constexpr std::uint32_t kRelShift = 16;
    static constexpr std::uint32_t kRelMask = 0x7Fu << kRelShift;
    static constexpr std::uint32_t kValidBit = 1u << 16;

    void releaseSustainedNotes()
    {
        for (auto& k : keys_) {
            std::uint32_t cur = k.load(std::memory_order_relaxed);
            while ((cur & kSustainedBit) != 0) {
                const std::uint32_t next = (cur & kHeldBit) != 0 ? (cur & ~kSustainedBit) : 0u;
                if (k.compare_exchange_weak(cur, next, std::memory_order_relaxed))
                    break;
            }
        }
    }

    std::array<std::atomic<std::uint32_t>, 128> keys_{};
    std::atomic<std::uint32_t> channelPressure_{0};
    std::atomic<int> pitchBendRaw_{8192};
    std::atomic<std::uint64_t> pitchBendGen_{0};
    std::atomic<std::uint32_t> modWheel_{0};
    std::atomic<std::uint64_t> modWheelGen_{0};
    std::atomic<bool> sustain_{false};
    std::atomic<std::uint32_t> lastNoteVel_{0};
    std::atomic<std::uint32_t> lastReleaseNoteVel_{0};
    std::atomic<std::uint64_t> releaseGen_{0};
    std::atomic<std::uint64_t> generation_{0};
};

} // namespace g2ui
