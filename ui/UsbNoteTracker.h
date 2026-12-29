// Bridges incoming MIDI note & sustain messages to the G2's USB CMPlayNote (0x56)
// protocol when connected to a hardware G2 over USB without a separate DIN MIDI output port.
// Plain C++ (no JUCE), unit-testable.
#pragma once

#include <array>
#include <cstdint>

namespace g2ui {

class UsbNoteTracker {
public:
    // Fast pre-filter suitable for the audio thread: returns true only for messages that
    // affect USB PlayNote state (Note On, Note Off, Sustain CC 64, All Sound/Notes Off CC 120/123).
    static bool isRelevant(const std::uint8_t* data, std::size_t size)
    {
        if (data == nullptr || size < 3)
            return false;
        const std::uint8_t hi = data[0] & 0xF0;
        if (hi == 0x80 || hi == 0x90)
            return true;
        if (hi == 0xB0)
            return data[1] == 64 || data[1] == 120 || data[1] == 123;
        return false;
    }

    // Processes one short MIDI message and invokes `emit(note, on)` for each USB PlayNote transition.
    template <typename Emit>
    void process(const std::uint8_t* data, std::size_t size, Emit&& emit)
    {
        if (!isRelevant(data, size))
            return;
        const std::uint8_t hi = data[0] & 0xF0;
        const std::uint8_t d1 = data[1] & 0x7F;
        const std::uint8_t d2 = data[2] & 0x7F;

        if (hi == 0x90 && d2 > 0) {
            held_[d1] = true;
            sustained_[d1] = false;
            if (sounding_[d1])
                emit(d1, false); // re-trigger cleanly if already sustained
            sounding_[d1] = true;
            emit(d1, true);
            return;
        }
        if (hi == 0x80 || (hi == 0x90 && d2 == 0)) {
            held_[d1] = false;
            if (sustainPedal_) {
                if (sounding_[d1])
                    sustained_[d1] = true;
            } else if (sounding_[d1]) {
                sounding_[d1] = false;
                sustained_[d1] = false;
                emit(d1, false);
            }
            return;
        }
        if (hi == 0xB0) {
            if (d1 == 64) {
                const bool down = d2 >= 64;
                if (sustainPedal_ && !down) {
                    sustainPedal_ = false;
                    for (int n = 0; n < 128; ++n) {
                        const auto idx = static_cast<std::size_t>(n);
                        if (sustained_[idx] && !held_[idx] && sounding_[idx]) {
                            sustained_[idx] = false;
                            sounding_[idx] = false;
                            emit(static_cast<std::uint8_t>(n), false);
                        }
                    }
                } else {
                    sustainPedal_ = down;
                }
            } else if (d1 == 120 || d1 == 123) {
                releaseAll(emit);
            }
        }
    }

    template <typename Emit>
    void releaseAll(Emit&& emit)
    {
        sustainPedal_ = false;
        for (int n = 0; n < 128; ++n) {
            const auto idx = static_cast<std::size_t>(n);
            held_[idx] = false;
            sustained_[idx] = false;
            if (sounding_[idx]) {
                sounding_[idx] = false;
                emit(static_cast<std::uint8_t>(n), false);
            }
        }
    }

    bool anySounding() const
    {
        for (bool b : sounding_)
            if (b)
                return true;
        return false;
    }

private:
    std::array<bool, 128> held_{};
    std::array<bool, 128> sustained_{};
    std::array<bool, 128> sounding_{};
    bool sustainPedal_ = false;
};

} // namespace g2ui
