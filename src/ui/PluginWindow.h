#pragma once

#include "LookAndFeel.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace plugit {

/**
 * Floating native AU/VST3 editor window. Closing the window destroys only the
 * UI editor, keeping the plugin loaded and processing audio.
 */
class PluginWindow final : public juce::DocumentWindow {
public:
    PluginWindow(const juce::String& title,
                 juce::AudioProcessor& processor,
                 std::function<void()> onClose)
        : DocumentWindow(title, theme::bgMain, DocumentWindow::closeButton | DocumentWindow::minimiseButton),
          closeCallback(std::move(onClose)) {
        setUsingNativeTitleBar(true);

        juce::AudioProcessorEditor* editor = processor.createEditorAndMakeActive();
        if (editor == nullptr)
            editor = new juce::GenericAudioProcessorEditor(processor);

        setContentOwned(editor, true);
        setResizable(editor->isResizable(), false);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
        toFront(true);
    }

    void closeButtonPressed() override {
        if (closeCallback)
            closeCallback();
    }

private:
    std::function<void()> closeCallback;
};

} // namespace plugit
