#include "PluginEditor.h"

G2EditorView::G2EditorView(G2EditorProcessor& p)
    : AudioProcessorEditor(p), main_(p.document(), p.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
{
    main_.setMidiOutput(&p.midiOutput());
    main_.setSynth(&p.synth());
    main_.setEmulator(&p);
    addAndMakeVisible(main_);
    setResizable(true, true);
    setResizeLimits(800, 500, 8192, 8192);
    setSize(1280, 800);
    if (const auto warning = p.restoreWarning(); warning.isNotEmpty()) {
        p.clearRestoreWarning();
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<G2EditorView>(this), warning] {
            if (!safe)
                return;
            juce::AlertWindow::showMessageBoxAsync(
                juce::MessageBoxIconType::WarningIcon, "Project State Restore Warning",
                warning + "\n\nThe original project state bytes are preserved until you edit this patch.",
                "OK", safe.getComponent());
        });
    }
}
