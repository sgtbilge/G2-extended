// Virtual Nord Modular G2X front panel driven by a real hardware G2 / G2 Engine
// (or Virtual G2) over USB via g2::proto::SynthState. Plain C++ (no JUCE), so
// snapshot rendering, knob resolution, and button/encoder handling are unit-testable.
#pragma once

#include "G2Panel.h"

#include "g2/edit.hpp"
#include "g2/module_db.hpp"
#include "g2/param_text.hpp"
#include "g2/proto/state.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace g2ui {

struct HardwarePanelAction {
    enum class Kind {
        None,
        SelectSlot,      // slot = 0..3
        SelectVariation, // slot = 0..3, variation = 0..7
        SetParam,        // slot, location, module, param, variation, value
        SetPageFocus,    // slot = 0..3 (or -1 for global panel), page = 0..14
        TogglePerfMode,  // perfMode = bool
    };
    Kind kind = Kind::None;
    int slot = 0;
    g2::Location location = g2::Location::Va;
    std::uint8_t module = 0;
    std::uint8_t param = 0;
    std::uint8_t variation = 0;
    std::uint8_t value = 0;
    std::uint8_t page = 0;
    bool perfMode = false;
};

struct HardwareKnobTarget {
    int slot = 0; // 0..3
    g2::Location location = g2::Location::Va;
    std::uint8_t module = 0;
    std::uint8_t param = 0;
    std::uint8_t variation = 0;
    int value = 0;
    int min = 0;
    int max = 127;
    int defaultValue = 0;
    std::string label;     // top LCD row (up to 7/8 chars)
    std::string valueText; // bottom LCD row (up to 7/8 chars)
};

class HardwarePanel {
public:
    static constexpr int kRingSegments = 15;

    void reset()
    {
        page_ = 0;
        col_ = 0;
        morphMode_ = false;
        patchSettingsMode_ = false;
        globalPanel_ = false;
        displayModuleNames_ = false;
        shiftHeld_ = false;
        octaveShift_ = 0;
        pendingParam_.reset();
        pendingSlot_.reset();
        pendingVariation_.reset();
        lastRevision_ = 0;
        lastSlotPage_.fill(0xFF);
        lastGlobalPage_ = 0xFF;
        ++localGen_;
    }

    int page() const { return page_; }
    int column() const { return col_; }
    bool morphMode() const { return morphMode_; }
    bool patchSettingsMode() const { return patchSettingsMode_; }
    bool globalPanel() const { return globalPanel_; }
    bool displayModuleNames() const { return displayModuleNames_; }
    int octaveShift() const { return octaveShift_; }

    // Effective active slot (0..3), respecting an optimistic local slot click before the bridge echoes back.
    int activeSlot(const g2::proto::SynthState& st, std::uint64_t stateRevision) const
    {
        if (pendingSlot_ && pendingSlot_->baseRevision == stateRevision)
            return pendingSlot_->slot;
        return st.slotFocus < 4 ? static_cast<int>(st.slotFocus) : 0;
    }

    // Effective active variation (0..7) for a slot, respecting an optimistic local variation click.
    std::uint8_t activeVariation(const g2::proto::SynthState& st, std::uint64_t stateRevision, int slot) const
    {
        if (pendingVariation_ && pendingVariation_->baseRevision == stateRevision && pendingVariation_->slot == slot)
            return pendingVariation_->variation;
        if (slot < 0 || slot >= 4)
            return 0;
        const auto v = st.slots[static_cast<std::size_t>(slot)].patch.header.activeVariation;
        return v < g2::kUserVariations ? v : std::uint8_t{0};
    }

    // Active slot's Patch Gain (0..1) for showing/syncing the Master Level knob in hardware mode.
    float activeGainNormalized(const g2::proto::SynthState& st, std::uint64_t stateRevision) const
    {
        const int slot = activeSlot(st, stateRevision);
        const auto var = activeVariation(st, stateRevision, slot);
        constexpr auto loc = g2::Location::Settings;
        constexpr auto mod = static_cast<std::uint8_t>(g2::edit::Setting::Gain);
        int val = static_cast<int>(g2::edit::settingValue(st.slots[static_cast<std::size_t>(slot)].patch,
                                                          g2::edit::Setting::Gain, 0, var));
        if (pendingParam_ && pendingParam_->baseRevision == stateRevision && pendingParam_->matches(slot, loc, mod, 0, var))
            val = pendingParam_->value;
        return std::clamp(static_cast<float>(val) / 127.0f, 0.0f, 1.0f);
    }

    // MIDI channel (0..15) for the active slot based on the synth's system settings, used when "Channel: As Played"
    // is active on MidiForwarder. Falls back to globalChannel, then Channel 1 (0).
    int activeMidiChannel(const g2::proto::SynthState& st, std::uint64_t stateRevision) const
    {
        const int slot = activeSlot(st, stateRevision);
        if (slot >= 0 && slot < 4) {
            const auto ch = st.settings.midiChannels[static_cast<std::size_t>(slot)];
            if (ch < 16)
                return static_cast<int>(ch);
        }
        if (st.settings.globalChannel < 16)
            return static_cast<int>(st.settings.globalChannel);
        return 0;
    }

    // Sync local page/column cursors from hardware state changes and clear acknowledged optimistic state.
    void syncFromState(const g2::proto::SynthState& st, std::uint64_t stateRevision)
    {
        if (stateRevision == lastRevision_)
            return;
        lastRevision_ = stateRevision;

        if (pendingParam_ && pendingParam_->baseRevision != stateRevision)
            pendingParam_.reset();
        if (pendingSlot_ && pendingSlot_->baseRevision != stateRevision)
            pendingSlot_.reset();
        if (pendingVariation_ && pendingVariation_->baseRevision != stateRevision)
            pendingVariation_.reset();

        const int slot = st.slotFocus < 4 ? static_cast<int>(st.slotFocus) : 0;
        const auto slotPage = st.slots[static_cast<std::size_t>(slot)].page;
        if (slotPage < 15 && slotPage != lastSlotPage_[static_cast<std::size_t>(slot)]) {
            lastSlotPage_[static_cast<std::size_t>(slot)] = slotPage;
            if (!globalPanel_ && !morphMode_ && !patchSettingsMode_) {
                page_ = slotPage / 3;
                col_ = slotPage % 3;
            }
        }
        if (st.globalPage < 15 && st.globalPage != lastGlobalPage_) {
            lastGlobalPage_ = st.globalPage;
            if (globalPanel_ && !morphMode_ && !patchSettingsMode_) {
                page_ = st.globalPage / 3;
                col_ = st.globalPage % 3;
            }
        }
    }

    // Resolves what assignable knob `k` (0..7) currently controls on the hardware G2.
    std::optional<HardwareKnobTarget> resolveKnob(const g2::proto::SynthState& st, std::uint64_t stateRevision, int k) const
    {
        if (k < 0 || k >= kPanelKnobs)
            return std::nullopt;
        const int focusSlot = activeSlot(st, stateRevision);
        const auto focusVar = activeVariation(st, stateRevision, focusSlot);

        // 1. Morph Mode: Knobs 1..8 directly control Morph Group 1..8 dials.
        if (morphMode_) {
            return makeSettingsTarget(st, stateRevision, focusSlot, focusVar, g2::edit::Setting::Morph,
                                      static_cast<std::uint8_t>(k),
                                      g2::edit::morphLabel(st.slots[static_cast<std::size_t>(focusSlot)].patch, k));
        }

        // 2. Patch Settings Mode: Knobs 1..8 control the 8 primary Patch Settings.
        if (patchSettingsMode_) {
            struct SettingSlot {
                g2::edit::Setting setting;
                std::uint8_t param;
                const char* label;
            };
            static constexpr std::array<SettingSlot, kPanelKnobs> kPatchSettings = {{
                {g2::edit::Setting::Gain, 0, "Level"},
                {g2::edit::Setting::Glide, 0, "Glide"},
                {g2::edit::Setting::Glide, 1, "GldTime"},
                {g2::edit::Setting::Bend, 1, "BendRng"},
                {g2::edit::Setting::Vibrato, 1, "VibDpth"},
                {g2::edit::Setting::Vibrato, 2, "VibRate"},
                {g2::edit::Setting::Arpeggiator, 0, "ArpRun"},
                {g2::edit::Setting::Misc, 0, "Octave"},
            }};
            const auto& spec = kPatchSettings[static_cast<std::size_t>(k)];
            return makeSettingsTarget(st, stateRevision, focusSlot, focusVar, spec.setting, spec.param, spec.label);
        }

        // 3. Global Panel or Active Slot Parameter Pages (A..E x Columns 1..3 = 15 pages x 8 knobs = 120 knobs).
        const int knobIndex = (page_ * 3 + col_) * kPanelKnobs + k;
        if (knobIndex < 0 || knobIndex >= g2::kKnobCount)
            return std::nullopt;

        std::optional<g2::file::KnobAssign> ka;
        int targetSlot = focusSlot;
        if (globalPanel_) {
            if (static_cast<std::size_t>(knobIndex) < st.globalKnobs.size())
                ka = st.globalKnobs[static_cast<std::size_t>(knobIndex)];
            if (ka && ka->slot < 4)
                targetSlot = static_cast<int>(ka->slot);
        } else {
            const auto& knobs = st.slots[static_cast<std::size_t>(focusSlot)].patch.knobs;
            if (static_cast<std::size_t>(knobIndex) < knobs.size())
                ka = knobs[static_cast<std::size_t>(knobIndex)];
        }
        if (!ka || ka->assignType == g2::edit::kKnobToLed)
            return std::nullopt;

        const auto targetLoc = static_cast<g2::Location>(ka->location);
        const auto targetVar = activeVariation(st, stateRevision, targetSlot);
        return makeTarget(st, stateRevision, targetSlot, targetLoc, ka->module, ka->param, targetVar, globalPanel_);
    }

    // Builds the full LiveView PanelSnapshot (5 LCDs, 8 LED rings, all LEDs) from the hardware G2's live SynthState.
    PanelSnapshot snapshot(const g2::proto::SynthState& st, std::uint64_t stateRevision, bool connected, bool synced,
                           bool midiActivity) const
    {
        PanelSnapshot s;
        s.live = connected && synced;
        // Combine hardware state revision, local panel changes, and MIDI indicator state into one generation counter.
        s.generation = (stateRevision << 18) ^ (localGen_ << 2) ^ (s.live ? 1ULL : 0ULL) ^ (midiActivity ? 2ULL : 0ULL);

        for (auto& d : s.displays) {
            d.columns = 16;
            d.rows = 2;
            d.text = {"                ", "                "};
        }
        for (auto& ring : s.rings)
            ring.assign(kRingSegments, 0.0f);

        if (!connected)
            return s;

        if (!synced) {
            s.displays[0].text[0] = fit16("Nord Modular G2");
            s.displays[0].text[1] = fit16("Syncing USB...");
            return s;
        }

        const int slot = activeSlot(st, stateRevision);
        const auto var = activeVariation(st, stateRevision, slot);
        const auto& slotState = st.slots[static_cast<std::size_t>(slot)];
        const char slotChar = static_cast<char>('A' + slot);
        const std::string slotName = slotState.name.empty() ? std::string("No name") : slotState.name;

        // ---- Main LCD (16x2) ----
        if (st.settings.perfMode) {
            const std::string pName = st.perfName.empty() ? std::string("Performance") : st.perfName;
            s.displays[0].text[0] = fit16("P:" + fitWidth(pName, 11) + " V" + std::to_string(var + 1));
            if (morphMode_)
                s.displays[0].text[1] = fit16(std::string(1, slotChar) + ":" + fitWidth(slotName, 8) + " MORPH");
            else if (patchSettingsMode_)
                s.displays[0].text[1] = fit16(std::string(1, slotChar) + ":" + fitWidth(slotName, 8) + " P.SET");
            else if (globalPanel_)
                s.displays[0].text[1] = fit16(std::string(1, slotChar) + ":" + fitWidth(slotName, 8) + " GLB" + pageTag());
            else
                s.displays[0].text[1] = fit16(std::string(1, slotChar) + ":" + slotName);
        } else {
            s.displays[0].text[0] = fit16(std::string(1, slotChar) + ":" + slotName);
            if (morphMode_) {
                s.displays[0].text[1] = fit16("Var " + std::to_string(var + 1) + "  MORPH 1-8");
            } else if (patchSettingsMode_) {
                s.displays[0].text[1] = fit16("Var " + std::to_string(var + 1) + "  PATCH SET");
            } else if (globalPanel_) {
                s.displays[0].text[1] = fit16("Var " + std::to_string(var + 1) + "  GLOBAL " + pageTag());
            } else {
                std::string right;
                if (st.voicesReceived)
                    right = std::to_string(st.voices[static_cast<std::size_t>(slot)]) + "v";
                else if (st.clock.bpm > 0)
                    right = std::to_string(st.clock.bpm) + "b";
                else
                    right = "USB";
                s.displays[0].text[1] = fit16("Var " + std::to_string(var + 1) + "  " + pageTag() + "   " + right);
            }
        }

        // ---- Four assignable LCDs (16x2 each = 2 knobs x 8 cols) + 8 LED collars ----
        for (int k = 0; k < kPanelKnobs; ++k) {
            const auto target = resolveKnob(st, stateRevision, k);
            const std::size_t lcdIdx = static_cast<std::size_t>(1 + k / 2);
            const bool isRight = (k % 2) == 1;
            const std::string topCell = target ? fitCell(target->label, isRight) : std::string(8, ' ');
            const std::string botCell = target ? fitCell(target->valueText, isRight) : std::string(8, ' ');
            const std::size_t colOffset = isRight ? 8u : 0u;
            s.displays[lcdIdx].text[0].replace(colOffset, 8, topCell);
            s.displays[lcdIdx].text[1].replace(colOffset, 8, botCell);

            if (target) {
                s.leds[static_cast<std::size_t>(PanelLed::KnobUpper1) + static_cast<std::size_t>(k)] = 1.0f;
                const int range = std::max(1, target->max - target->min);
                const float norm = std::clamp(static_cast<float>(target->value - target->min) / static_cast<float>(range), 0.0f, 1.0f);
                const int seg = std::clamp(static_cast<int>(std::lround(norm * static_cast<float>(kRingSegments - 1))),
                                           0, kRingSegments - 1);
                s.rings[static_cast<std::size_t>(k)][static_cast<std::size_t>(seg)] = 1.0f;
                if (target->max <= 15 && target->value > 0)
                    s.leds[static_cast<std::size_t>(PanelLed::KnobLower1) + static_cast<std::size_t>(k)] = 1.0f;
            }
        }

        // ---- Panel LEDs ----
        s.leds[static_cast<std::size_t>(PanelLed::Midi)] = midiActivity ? 1.0f : 0.0f;
        s.leds[static_cast<std::size_t>(PanelLed::Patch)] = st.settings.perfMode ? 0.0f : 1.0f;
        s.leds[static_cast<std::size_t>(PanelLed::PerformanceMode)] = st.settings.perfMode ? 1.0f : 0.0f;
        s.leds[static_cast<std::size_t>(PanelLed::SubFunc)] = displayModuleNames_ ? 1.0f : 0.0f;

        for (int i = 0; i < 4; ++i) {
            const bool kb = st.keyboardEnabled[static_cast<std::size_t>(i)]
                         || st.perfHeader.slots[static_cast<std::size_t>(i)].keyboard != 0;
            s.leds[static_cast<std::size_t>(PanelLed::SlotA) + static_cast<std::size_t>(i)] = kb ? 1.0f : 0.0f;
            s.leds[static_cast<std::size_t>(PanelLed::FocusA) + static_cast<std::size_t>(i)] = (i == slot) ? 1.0f : 0.0f;
        }
        s.leds[static_cast<std::size_t>(PanelLed::KbHold)] =
            st.perfHeader.slots[static_cast<std::size_t>(slot)].hold != 0 ? 1.0f : 0.0f;
        s.leds[static_cast<std::size_t>(PanelLed::KbSplit)] = st.perfHeader.kbdRangeEnabled != 0 ? 1.0f : 0.0f;

        if (var < g2::kUserVariations)
            s.leds[static_cast<std::size_t>(PanelLed::Var1) + static_cast<std::size_t>(var)] = 1.0f;
        s.leds[static_cast<std::size_t>(PanelLed::Morph)] = morphMode_ ? 1.0f : 0.0f;
        s.leds[static_cast<std::size_t>(PanelLed::PatchSettings)] = patchSettingsMode_ ? 1.0f : 0.0f;
        s.leds[static_cast<std::size_t>(PanelLed::GlobalPanel)] = globalPanel_ ? 1.0f : 0.0f;

        if (!morphMode_ && !patchSettingsMode_) {
            s.leds[static_cast<std::size_t>(PanelLed::PageA) + static_cast<std::size_t>(page_)] = 1.0f;
            s.leds[static_cast<std::size_t>(PanelLed::Column1) + static_cast<std::size_t>(col_)] = 1.0f;
        }

        const int octLed = std::clamp(octaveShift_ + 2, 0, 4);
        s.leds[static_cast<std::size_t>(PanelLed::Octave1) + static_cast<std::size_t>(octLed)] = 1.0f;

        for (auto l : {PanelLed::ModWheel, PanelLed::GlobalWheel1, PanelLed::GlobalWheel2})
            s.leds[static_cast<std::size_t>(l)] = 1.0f;

        return s;
    }

    // Handles a front-panel button press/release in hardware USB mode.
    HardwarePanelAction handleButton(const g2::proto::SynthState& st, std::uint64_t stateRevision,
                                     PanelButton button, bool down)
    {
        if (button == PanelButton::Shift) {
            shiftHeld_ = down;
            ++localGen_;
            return {};
        }
        if (!down)
            return {};

        const int slot = activeSlot(st, stateRevision);
        const int i = static_cast<int>(button);

        // Slots A..D
        if (button >= PanelButton::SlotA && button <= PanelButton::SlotD) {
            const int targetSlot = i - static_cast<int>(PanelButton::SlotA);
            pendingSlot_ = PendingSlot{targetSlot, stateRevision};
            pendingParam_.reset();
            if (!globalPanel_ && !morphMode_ && !patchSettingsMode_) {
                const auto sp = st.slots[static_cast<std::size_t>(targetSlot)].page;
                if (sp < 15) {
                    page_ = sp / 3;
                    col_ = sp % 3;
                }
            }
            ++localGen_;
            return HardwarePanelAction{HardwarePanelAction::Kind::SelectSlot, targetSlot};
        }

        // Variations 1..8
        if (button >= PanelButton::Var1 && button <= PanelButton::Var8) {
            const auto var = static_cast<std::uint8_t>(i - static_cast<int>(PanelButton::Var1));
            pendingVariation_ = PendingVariation{slot, var, stateRevision};
            pendingParam_.reset();
            ++localGen_;
            HardwarePanelAction a;
            a.kind = HardwarePanelAction::Kind::SelectVariation;
            a.slot = slot;
            a.variation = var;
            return a;
        }

        // Parameter Pages A..E
        if (button >= PanelButton::PageA && button <= PanelButton::PageE) {
            morphMode_ = false;
            patchSettingsMode_ = false;
            page_ = i - static_cast<int>(PanelButton::PageA);
            ++localGen_;
            return makePageFocusAction(slot);
        }

        // Parameter Columns 1..3
        if (button >= PanelButton::Column1 && button <= PanelButton::Column3) {
            morphMode_ = false;
            patchSettingsMode_ = false;
            col_ = i - static_cast<int>(PanelButton::Column1);
            ++localGen_;
            return makePageFocusAction(slot);
        }

        // Navigator arrows step Parameter Pages / Columns
        if (button == PanelButton::NavUp || button == PanelButton::NavDown) {
            morphMode_ = false;
            patchSettingsMode_ = false;
            page_ = std::clamp(page_ + (button == PanelButton::NavDown ? 1 : -1), 0, 4);
            ++localGen_;
            return makePageFocusAction(slot);
        }
        if (button == PanelButton::NavLeft || button == PanelButton::NavRight) {
            morphMode_ = false;
            patchSettingsMode_ = false;
            col_ = std::clamp(col_ + (button == PanelButton::NavRight ? 1 : -1), 0, 2);
            ++localGen_;
            return makePageFocusAction(slot);
        }

        // Morph mode toggle
        if (button == PanelButton::Morph) {
            morphMode_ = !morphMode_;
            if (morphMode_)
                patchSettingsMode_ = false;
            ++localGen_;
            return {};
        }

        // Patch Settings (or Shift: Global Panel)
        if (button == PanelButton::PatchSettings) {
            if (shiftHeld_) {
                globalPanel_ = !globalPanel_;
                morphMode_ = false;
                patchSettingsMode_ = false;
                const auto p = globalPanel_ ? st.globalPage : st.slots[static_cast<std::size_t>(slot)].page;
                if (p < 15) {
                    page_ = p / 3;
                    col_ = p % 3;
                }
            } else {
                patchSettingsMode_ = !patchSettingsMode_;
                if (patchSettingsMode_)
                    morphMode_ = false;
            }
            ++localGen_;
            return {};
        }

        // Display Mode: switch top LCD label between Parameter Name and Module Name
        if (button == PanelButton::DisplayMode) {
            displayModuleNames_ = !displayModuleNames_;
            ++localGen_;
            return {};
        }

        // Octave Shift for the Live Keyboard
        if (button == PanelButton::OctaveDown || button == PanelButton::OctaveUp) {
            octaveShift_ = std::clamp(octaveShift_ + (button == PanelButton::OctaveUp ? 1 : -1), -2, 2);
            ++localGen_;
            return {};
        }

        // Performance Mode / Patch Mode
        if (button == PanelButton::PerformanceMode) {
            HardwarePanelAction a;
            a.kind = HardwarePanelAction::Kind::TogglePerfMode;
            a.perfMode = !st.settings.perfMode;
            ++localGen_;
            return a;
        }
        if (button == PanelButton::Patch) {
            if (st.settings.perfMode) {
                HardwarePanelAction a;
                a.kind = HardwarePanelAction::Kind::TogglePerfMode;
                a.perfMode = false;
                ++localGen_;
                return a;
            }
            morphMode_ = false;
            patchSettingsMode_ = false;
            ++localGen_;
            return {};
        }

        // Knob Buttons 1..8: toggle switches (0/1), cycle small-range selectors (<=15), or Shift-reset to default.
        if (button >= PanelButton::Knob1 && button <= PanelButton::Knob8) {
            const int k = i - static_cast<int>(PanelButton::Knob1);
            const auto target = resolveKnob(st, stateRevision, k);
            if (!target)
                return {};
            int nextVal = target->value;
            if (shiftHeld_) {
                nextVal = std::clamp(target->defaultValue, target->min, target->max);
            } else if (target->max - target->min == 1) {
                nextVal = target->value == target->min ? target->max : target->min;
            } else if (target->max - target->min <= 15 && target->max > target->min) {
                nextVal = target->value >= target->max ? target->min : target->value + 1;
            } else {
                return {};
            }
            if (nextVal == target->value)
                return {};
            return commitParam(*target, static_cast<std::uint8_t>(nextVal), stateRevision);
        }

        return {};
    }

    // Handles turning an assignable knob (0..7) or the rotary dial (kPanelDial) in hardware USB mode.
    HardwarePanelAction handleEncoder(const g2::proto::SynthState& st, std::uint64_t stateRevision,
                                      int encoder, int steps)
    {
        if (steps == 0)
            return {};

        if (encoder == kPanelDial) {
            const int slot = activeSlot(st, stateRevision);
            const int cur = static_cast<int>(activeVariation(st, stateRevision, slot));
            const int next = std::clamp(cur + steps, 0, g2::kUserVariations - 1);
            if (next == cur)
                return {};
            pendingVariation_ = PendingVariation{slot, static_cast<std::uint8_t>(next), stateRevision};
            pendingParam_.reset();
            ++localGen_;
            HardwarePanelAction a;
            a.kind = HardwarePanelAction::Kind::SelectVariation;
            a.slot = slot;
            a.variation = static_cast<std::uint8_t>(next);
            return a;
        }

        if (encoder >= 0 && encoder < kPanelKnobs) {
            const auto target = resolveKnob(st, stateRevision, encoder);
            if (!target)
                return {};
            const int next = std::clamp(target->value + steps, target->min, target->max);
            if (next == target->value)
                return {};
            return commitParam(*target, static_cast<std::uint8_t>(next), stateRevision);
        }

        return {};
    }

    // Records an optimistic parameter edit (e.g. from Master Level -> Patch Gain or Global Wheels -> Morph 5/8).
    void recordPendingParam(int slot, g2::Location loc, std::uint8_t module, std::uint8_t param,
                            std::uint8_t variation, std::uint8_t value, std::uint64_t stateRevision)
    {
        pendingParam_ = PendingParam{slot, loc, module, param, variation, value, stateRevision};
        ++localGen_;
    }

private:
    struct PendingParam {
        int slot = 0;
        g2::Location location = g2::Location::Va;
        std::uint8_t module = 0;
        std::uint8_t param = 0;
        std::uint8_t variation = 0;
        std::uint8_t value = 0;
        std::uint64_t baseRevision = 0;
        bool matches(int s, g2::Location l, std::uint8_t m, std::uint8_t p, std::uint8_t v) const
        {
            return slot == s && location == l && module == m && param == p && variation == v;
        }
    };
    struct PendingSlot {
        int slot = 0;
        std::uint64_t baseRevision = 0;
    };
    struct PendingVariation {
        int slot = 0;
        std::uint8_t variation = 0;
        std::uint64_t baseRevision = 0;
    };

    static std::string sanitizeAscii(std::string_view in)
    {
        std::string out;
        out.reserve(in.size());
        for (const char ch : in) {
            const auto u = static_cast<unsigned char>(ch);
            out.push_back(u >= 0x20 && u <= 0x7E ? ch : ' ');
        }
        return out;
    }

    static std::string trimSpaces(std::string_view s)
    {
        std::size_t a = 0;
        while (a < s.size() && s[a] == ' ')
            ++a;
        std::size_t b = s.size();
        while (b > a && s[b - 1] == ' ')
            --b;
        return std::string(s.substr(a, b - a));
    }

    static std::string fitWidth(std::string_view s, std::size_t width)
    {
        std::string out = sanitizeAscii(s);
        if (out.size() > width)
            out.resize(width);
        else if (out.size() < width)
            out.append(width - out.size(), ' ');
        return out;
    }

    static std::string fit16(std::string_view s) { return fitWidth(s, 16); }

    // 8-char half-LCD cell: left knob uses 7 chars + 1-space gutter so adjacent knob labels never collide.
    static std::string fitCell(std::string_view s, bool isRight)
    {
        std::string clean = trimSpaces(sanitizeAscii(s));
        const std::size_t maxChars = isRight ? 8u : 7u;
        if (clean.size() > maxChars)
            clean.resize(maxChars);
        if (clean.size() < 8u)
            clean.append(8u - clean.size(), ' ');
        return clean;
    }

    std::string pageTag() const
    {
        std::string tag;
        tag.push_back(static_cast<char>('A' + std::clamp(page_, 0, 4)));
        tag.push_back(static_cast<char>('1' + std::clamp(col_, 0, 2)));
        return tag;
    }

    HardwarePanelAction makePageFocusAction(int slot) const
    {
        HardwarePanelAction a;
        a.kind = HardwarePanelAction::Kind::SetPageFocus;
        a.slot = globalPanel_ ? -1 : slot;
        a.page = static_cast<std::uint8_t>(std::clamp(page_, 0, 4) * 3 + std::clamp(col_, 0, 2));
        return a;
    }

    HardwarePanelAction commitParam(const HardwareKnobTarget& target, std::uint8_t value, std::uint64_t stateRevision)
    {
        pendingParam_ = PendingParam{target.slot, target.location, target.module, target.param,
                                     target.variation, value, stateRevision};
        ++localGen_;
        HardwarePanelAction a;
        a.kind = HardwarePanelAction::Kind::SetParam;
        a.slot = target.slot;
        a.location = target.location;
        a.module = target.module;
        a.param = target.param;
        a.variation = target.variation;
        a.value = value;
        return a;
    }

    std::optional<HardwareKnobTarget> makeSettingsTarget(const g2::proto::SynthState& st, std::uint64_t stateRevision,
                                                         int slot, std::uint8_t var, g2::edit::Setting setting,
                                                         std::uint8_t param, std::string label) const
    {
        const auto* def = g2::edit::settingDef(setting);
        if (def == nullptr || param >= def->params.size())
            return std::nullopt;
        const auto& pdef = def->params[param];
        const auto modId = static_cast<std::uint8_t>(setting);
        const auto& patch = st.slots[static_cast<std::size_t>(slot)].patch;
        int val = static_cast<int>(g2::edit::settingValue(patch, setting, param, var));
        if (pendingParam_ && pendingParam_->baseRevision == stateRevision
            && pendingParam_->matches(slot, g2::Location::Settings, modId, param, var))
            val = pendingParam_->value;
        val = std::clamp(val, static_cast<int>(pdef.min), static_cast<int>(pdef.max));

        HardwareKnobTarget t;
        t.slot = slot;
        t.location = g2::Location::Settings;
        t.module = modId;
        t.param = param;
        t.variation = var;
        t.value = val;
        t.min = pdef.min;
        t.max = pdef.max;
        t.defaultValue = pdef.defaultValue;
        t.label = std::move(label);
        t.valueText = g2::paramtext::formatSingle(pdef.textFunc, static_cast<std::uint8_t>(val));
        return t;
    }

    std::optional<HardwareKnobTarget> makeTarget(const g2::proto::SynthState& st, std::uint64_t stateRevision,
                                                 int slot, g2::Location loc, std::uint8_t module, std::uint8_t param,
                                                 std::uint8_t var, bool showSlotPrefix) const
    {
        if (slot < 0 || slot >= 4)
            return std::nullopt;
        const auto& patch = st.slots[static_cast<std::size_t>(slot)].patch;

        if (loc == g2::Location::Settings) {
            const auto setting = static_cast<g2::edit::Setting>(module);
            const auto* def = g2::edit::settingDef(setting);
            if (def == nullptr || param >= def->params.size())
                return std::nullopt;
            std::string label;
            if (displayModuleNames_) {
                label = showSlotPrefix ? std::string(1, static_cast<char>('A' + slot)) + ":" + def->shortName
                                       : std::string(def->shortName);
            } else if (setting == g2::edit::Setting::Morph && param < g2::kMorphGroups) {
                label = g2::edit::morphLabel(patch, param);
            } else {
                label = def->params[param].name != nullptr ? def->params[param].name : def->shortName;
            }
            return makeSettingsTarget(st, stateRevision, slot, var, setting, param, std::move(label));
        }

        const auto* mod = patch.area(loc).find(module);
        if (mod == nullptr)
            return std::nullopt;
        const auto* def = mod->def();
        if (def == nullptr || param >= def->params.size())
            return std::nullopt;
        if (var >= mod->params.size() || param >= mod->params[var].size())
            return std::nullopt;

        const auto& pdef = def->params[param];
        std::vector<std::uint8_t> values = mod->params[var];
        int val = static_cast<int>(values[param]);
        if (pendingParam_ && pendingParam_->baseRevision == stateRevision
            && pendingParam_->matches(slot, loc, module, param, var)) {
            val = pendingParam_->value;
            values[param] = static_cast<std::uint8_t>(std::clamp(val, static_cast<int>(pdef.min), static_cast<int>(pdef.max)));
        }

        std::string label;
        if (displayModuleNames_) {
            const std::string mname = !mod->name.empty() ? mod->name : std::string(def->shortName);
            label = showSlotPrefix ? std::string(1, static_cast<char>('A' + slot)) + ":" + mname : mname;
        } else {
            const std::string custom = g2::edit::paramLabel(patch, loc, module, param);
            label = !custom.empty() ? custom : (pdef.name != nullptr ? std::string(pdef.name) : std::string(def->shortName));
        }

        HardwareKnobTarget t;
        t.slot = slot;
        t.location = loc;
        t.module = module;
        t.param = param;
        t.variation = var;
        t.value = std::clamp(val, static_cast<int>(pdef.min), static_cast<int>(pdef.max));
        t.min = pdef.min;
        t.max = pdef.max;
        t.defaultValue = pdef.defaultValue;
        t.label = std::move(label);
        t.valueText = g2::db::formatParam(*def, param, values, mod->modes);
        return t;
    }

    int page_ = 0; // 0..4 (A..E)
    int col_ = 0;  // 0..2 (1..3)
    bool morphMode_ = false;
    bool patchSettingsMode_ = false;
    bool globalPanel_ = false;
    bool displayModuleNames_ = false;
    bool shiftHeld_ = false;
    int octaveShift_ = 0; // -2..+2
    std::uint64_t localGen_ = 1;
    std::uint64_t lastRevision_ = 0;
    std::array<std::uint8_t, 4> lastSlotPage_{0xFF, 0xFF, 0xFF, 0xFF};
    std::uint8_t lastGlobalPage_ = 0xFF;
    std::optional<PendingParam> pendingParam_;
    std::optional<PendingSlot> pendingSlot_;
    std::optional<PendingVariation> pendingVariation_;
};

} // namespace g2ui
