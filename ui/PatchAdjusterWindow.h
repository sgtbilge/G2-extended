// Patch > Patch Adjuster... (Cmd/Ctrl-3, manual pp. 113-114):
// Floating macro window with 8 bipolar offset knobs (-50..+50) for quick global
// sculpting of Attack, Decay, Sustain, Release, Mod. Rate, Timbre, Resonance, Effects.
#pragma once

#include "PatchDocument.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>

namespace g2ui {

class PatchAdjusterWindow : public juce::DocumentWindow {
public:
    explicit PatchAdjusterWindow(PatchDocument& doc);
    ~PatchAdjusterWindow() override;

    void open();
    void closeButtonPressed() override;

private:
    std::unique_ptr<class PatchAdjusterPanel> panel_;
};

} // namespace g2ui
