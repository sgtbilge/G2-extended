#pragma once
// Non-modal in-app Help windows:
//   - ModuleHelpWindow: searchable reference for all 183 placeable modules (inputs,
//     outputs, signal rates, parameter ranges, modes, firmware requirement). Opened
//     via right-click Module > Help..., Help > Module Reference..., or F1.
//   - QuickReferenceWindow: tabbed Quick Reference & Keyboard Shortcuts window.
//     Opened via Help > Quick Reference & Shortcuts... or Cmd/Ctrl+/.

#include <juce_gui_basics/juce_gui_basics.h>

#include <cstdint>

namespace g2ui {

class ModuleHelpWindow final : public juce::DocumentWindow {
public:
    ModuleHelpWindow();
    ~ModuleHelpWindow() override;

    void showModule(std::uint8_t typeId);
    void closeButtonPressed() override { setVisible(false); }

private:
    class Content;
    Content* content_ = nullptr;
};

class QuickReferenceWindow final : public juce::DocumentWindow {
public:
    QuickReferenceWindow();
    ~QuickReferenceWindow() override;

    void closeButtonPressed() override { setVisible(false); }

private:
    class Content;
    Content* content_ = nullptr;
};

} // namespace g2ui
