#pragma once

#include "LookAndFeel.h"
#include "../engine/AudioEngine.h"
#include "../midi/MidiController.h"
#include "../plugins/PluginCacheManager.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace plugit {

class SettingsContentComponent final : public juce::Component,
                                       private juce::ChangeListener,
                                       private juce::Timer {
public:
    SettingsContentComponent(AudioEngine& engine, PluginCacheManager& cache, MidiController& midi);
    ~SettingsContentComponent() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void refreshFromEngine();
    void refreshLatencyLine();
    void refreshPluginStatus();
    void refreshMidiStatus();
    void applyCurrentDeviceSelection();

    AudioEngine& engine;
    PluginCacheManager& cache;
    MidiController& midi;

    juce::Label audioSectionLabel{"", "AUDIO INTERFACE (COREAUDIO)"};
    juce::Label inputLabel{"", "Input Device"};
    juce::ComboBox inputDeviceCombo;
    juce::Label outputLabel{"", "Output Device"};
    juce::ComboBox outputDeviceCombo;
    juce::Label sampleRateLabel{"", "Sample Rate"};
    juce::ComboBox sampleRateCombo;
    juce::Label bufferSizeLabel{"", "Buffer Size"};
    juce::ComboBox bufferSizeCombo;
    juce::Label deviceStatusLabel;

    juce::Label engineSectionLabel{"", "APPLE SILICON ENGINE & CLOCK"};
    juce::ToggleButton parallelToggle{"Enable Multi-Core Channel Processing (Mach RT + CoreAudio Workgroup)"};
    juce::ToggleButton spinSyncToggle{"Ultra-Low-Latency Spin Sync (M4 Performance Mode)"};
    juce::Label bpmLabel{"", "Master Clock BPM"};
    juce::Slider bpmSlider;

    juce::Label pluginSectionLabel{"", "AU / VST3 PLUGIN CACHE"};
    juce::Label pluginSummaryLabel;
    juce::TextButton rescanButton{"Rescan New Plugins"};
    juce::TextButton clearRescanButton{"Clear Cache & Full Rescan"};
    juce::TextButton viewFailuresButton{"View Failures"};

    juce::Label midiSectionLabel{"", "MIDI CONTROL"};
    juce::ToggleButton midiEnableToggle{"Enable MIDI Recall & Assign MIDI Note"};
    juce::Label midiDeviceLabel{"", "MIDI Input"};
    juce::ComboBox midiDeviceCombo;
    juce::Label midiStatusLabel;

    bool updatingUi = false;
};

class SettingsDialog final : public juce::DocumentWindow {
public:
    SettingsDialog(AudioEngine& engine,
                   PluginCacheManager& cache,
                   MidiController& midi,
                   std::function<void()> onClose)
        : DocumentWindow("PlugitLive Settings",
                         theme::bgMain,
                         DocumentWindow::closeButton),
          closeCallback(std::move(onClose)) {
        setUsingNativeTitleBar(true);
        setContentOwned(new SettingsContentComponent(engine, cache, midi), true);
        setResizable(false, false);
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
