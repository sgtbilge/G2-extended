// Tools > Parameter Pages & Overview (Cmd/Ctrl-F, manual pp. 89-91, 125-127):
// Unified floating window for inspecting, playing, assigning and reorganizing
// the 120 assignable front-panel knobs (Pages A1..E3) and Performance Global Pages.
#pragma once

#include "PatchDocument.h"
#include "SynthSync.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

namespace g2ui {

class ParameterPagesWindow : public juce::DocumentWindow {
public:
    ParameterPagesWindow(PatchDocument& doc, SynthSync* synth);
    ~ParameterPagesWindow() override;

    void setSynth(SynthSync* synth);
    // Optional callback when the user asks to jump to / focus a parameter on the patch canvas.
    std::function<void()> onJumpToFocus;

    void open(bool overviewMode = false);
    void closeButtonPressed() override;

private:
    std::unique_ptr<class ParameterPagesPanel> panel_;
};

} // namespace g2ui
