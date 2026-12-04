#include "SettingsDialog.h"
#include <algorithm>

namespace plugit {

SettingsContentComponent::SettingsContentComponent(AudioEngine& eng,
                                                   PluginCacheManager& cacheMgr,
                                                   MidiController& midiCtrl)
    : engine(eng), cache(cacheMgr), midi(midiCtrl) {
    engine.addChangeListener(this);
    cache.addChangeListener(this);
    midi.addChangeListener(this);

    auto styleHeader = [](juce::Label& l) {
        l.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        l.setColour(juce::Label::textColourId, theme::accent);
    };

    styleHeader(audioSectionLabel);
    addAndMakeVisible(audioSectionLabel);

    addAndMakeVisible(inputLabel);
    addAndMakeVisible(inputDeviceCombo);
    inputDeviceCombo.onChange = [this] {
        if (!updatingUi)
            applyCurrentDeviceSelection();
    };

    addAndMakeVisible(outputLabel);
    addAndMakeVisible(outputDeviceCombo);
    outputDeviceCombo.onChange = [this] {
        if (!updatingUi)
            applyCurrentDeviceSelection();
    };

    addAndMakeVisible(sampleRateLabel);
    addAndMakeVisible(sampleRateCombo);
    sampleRateCombo.onChange = [this] {
        if (!updatingUi)
            applyCurrentDeviceSelection();
    };

    addAndMakeVisible(bufferSizeLabel);
    addAndMakeVisible(bufferSizeCombo);
    bufferSizeCombo.onChange = [this] {
        if (!updatingUi)
            applyCurrentDeviceSelection();
    };

    addAndMakeVisible(deviceStatusLabel);
    deviceStatusLabel.setFont(juce::Font(juce::FontOptions(11.5f)));
    deviceStatusLabel.setColour(juce::Label::textColourId, theme::textMuted);

    styleHeader(engineSectionLabel);
    addAndMakeVisible(engineSectionLabel);

    addAndMakeVisible(parallelToggle);
    parallelToggle.onClick = [this] {
        engine.setParallelProcessingEnabled(parallelToggle.getToggleState());
    };

    addAndMakeVisible(spinSyncToggle);
    spinSyncToggle.onClick = [this] {
        engine.setLowLatencySpinEnabled(spinSyncToggle.getToggleState());
    };

    addAndMakeVisible(bpmLabel);
    addAndMakeVisible(bpmSlider);
    bpmSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    bpmSlider.setRange(40.0, 240.0, 0.5);
    bpmSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 56, 22);
    bpmSlider.onValueChange = [this] {
        if (!updatingUi)
            engine.setBpm(bpmSlider.getValue());
    };

    styleHeader(pluginSectionLabel);
    addAndMakeVisible(pluginSectionLabel);

    addAndMakeVisible(pluginSummaryLabel);
    pluginSummaryLabel.setFont(juce::Font(juce::FontOptions(12.0f)));

    addAndMakeVisible(rescanButton);
    rescanButton.onClick = [this] { cache.startScanAsync(false); };

    addAndMakeVisible(clearRescanButton);
    clearRescanButton.onClick = [this] { cache.startScanAsync(true); };

    addAndMakeVisible(viewFailuresButton);
    viewFailuresButton.onClick = [this] {
        const juce::String log = cache.getFailureLogText();
        juce::AlertWindow::showMessageBoxAsync(
            juce::MessageBoxIconType::InfoIcon,
            "Plugin Scan Failures",
            log.isNotEmpty() ? log : "No scan failures recorded.");
    };

    styleHeader(midiSectionLabel);
    addAndMakeVisible(midiSectionLabel);

    addAndMakeVisible(midiEnableToggle);
    midiEnableToggle.onClick = [this] {
        if (!updatingUi)
            midi.setMidiEnabled(midiEnableToggle.getToggleState());
    };

    addAndMakeVisible(midiDeviceLabel);
    addAndMakeVisible(midiDeviceCombo);
    midiDeviceCombo.onChange = [this] {
        if (updatingUi)
            return;
        const int sel = midiDeviceCombo.getSelectedId();
        if (sel == 1) {
            midi.setSelectedDeviceIdentifier({});
        } else {
            const auto devs = midi.getAvailableMidiInputs();
            const int idx = sel - 100;
            if (idx >= 0 && idx < devs.size())
                midi.setSelectedDeviceIdentifier(devs[idx].identifier);
        }
    };

    addAndMakeVisible(midiStatusLabel);
    midiStatusLabel.setFont(juce::Font(juce::FontOptions(11.5f)));
    midiStatusLabel.setColour(juce::Label::textColourId, theme::textMuted);

    refreshFromEngine();
    refreshPluginStatus();
    refreshMidiStatus();
    setSize(580, 555);
    startTimerHz(4);
}

SettingsContentComponent::~SettingsContentComponent() {
    stopTimer();
    engine.removeChangeListener(this);
    cache.removeChangeListener(this);
    midi.removeChangeListener(this);
}

void SettingsContentComponent::timerCallback() {
    refreshLatencyLine();
}

void SettingsContentComponent::changeListenerCallback(juce::ChangeBroadcaster* source) {
    if (source == &engine)
        refreshFromEngine();
    else if (source == &cache)
        refreshPluginStatus();
    else if (source == &midi)
        refreshMidiStatus();
}

void SettingsContentComponent::refreshFromEngine() {
    updatingUi = true;

    const auto current = engine.getCurrentAudioSettings();
    const auto inputs = engine.getAvailableInputDevices();
    const auto outputs = engine.getAvailableOutputDevices();
    const auto rates = engine.getAvailableSampleRates();
    const auto buffers = engine.getAvailableBufferSizes();

    inputDeviceCombo.clear(juce::dontSendNotification);
    inputDeviceCombo.addItem("None", 1);
    int selectedInId = 1;
    for (int i = 0; i < inputs.size(); ++i) {
        const int id = 100 + i;
        inputDeviceCombo.addItem(inputs[i], id);
        if (inputs[i] == current.inputDeviceName)
            selectedInId = id;
    }
    inputDeviceCombo.setSelectedId(selectedInId, juce::dontSendNotification);

    outputDeviceCombo.clear(juce::dontSendNotification);
    outputDeviceCombo.addItem("None", 1);
    int selectedOutId = 1;
    for (int i = 0; i < outputs.size(); ++i) {
        const int id = 100 + i;
        outputDeviceCombo.addItem(outputs[i], id);
        if (outputs[i] == current.outputDeviceName)
            selectedOutId = id;
    }
    outputDeviceCombo.setSelectedId(selectedOutId, juce::dontSendNotification);

    sampleRateCombo.clear(juce::dontSendNotification);
    int selectedRateId = 0;
    for (int i = 0; i < rates.size(); ++i) {
        const int id = 100 + i;
        sampleRateCombo.addItem(juce::String(static_cast<int>(rates[i])) + " Hz", id);
        if (std::abs(rates[i] - current.sampleRate) < 1.0)
            selectedRateId = id;
    }
    if (selectedRateId > 0)
        sampleRateCombo.setSelectedId(selectedRateId, juce::dontSendNotification);

    bufferSizeCombo.clear(juce::dontSendNotification);
    int selectedBufId = 0;
    for (int i = 0; i < buffers.size(); ++i) {
        const int id = 100 + i;
        bufferSizeCombo.addItem(juce::String(buffers[i]) + " samples", id);
        if (buffers[i] == current.bufferSize)
            selectedBufId = id;
    }
    if (selectedBufId > 0)
        bufferSizeCombo.setSelectedId(selectedBufId, juce::dontSendNotification);

    refreshLatencyLine();

    parallelToggle.setToggleState(engine.isParallelProcessingEnabled(), juce::dontSendNotification);
    spinSyncToggle.setToggleState(engine.isLowLatencySpinEnabled(), juce::dontSendNotification);
    bpmSlider.setValue(engine.getBpm(), juce::dontSendNotification);

    updatingUi = false;
}

void SettingsContentComponent::refreshLatencyLine() {
    if (engine.getLastAudioError().isNotEmpty()) {
        deviceStatusLabel.setColour(juce::Label::textColourId, theme::red);
        deviceStatusLabel.setText("Error: " + engine.getLastAudioError(), juce::dontSendNotification);
        return;
    }

    const auto m = engine.getLatencyMetrics();
    const double sr = m.sampleRate > 0.0 ? m.sampleRate : 48000.0;
    auto toMs = [sr](int smp) { return (static_cast<double>(smp) / sr) * 1000.0; };

    const int inCh = engine.getInputChannelNames().size();
    const int outCh = engine.getOutputChannelNames().size();

    juce::String text = "I/O: " + juce::String(inCh) + " In / " + juce::String(outCh) + " Out"
                        + juce::String::fromUTF8("  \xe2\x80\xa2  HAL: ") + juce::String(toMs(m.halDeltaSamples), 1) + " ms"
                        + juce::String::fromUTF8("  \xe2\x80\xa2  HW: ") + juce::String(toMs(m.hardwareDriverSamples), 1) + " ms"
                        + juce::String::fromUTF8("  \xe2\x80\xa2  PDC: ") + juce::String(toMs(m.pdcSamples), 1) + " ms"
                        + juce::String::fromUTF8("  \xe2\x80\xa2  Total RTT: ") + juce::String(toMs(m.totalRoundTripSamples), 1)
                        + " ms (" + juce::String(m.totalRoundTripSamples) + " smp)";
    if (m.isPrivateAggregate)
        text += juce::String::fromUTF8("  [Aggregate \xe2\x80\xa2 Zero FIFO]");

    deviceStatusLabel.setColour(juce::Label::textColourId, theme::textMuted);
    deviceStatusLabel.setText(text, juce::dontSendNotification);
}

void SettingsContentComponent::refreshPluginStatus() {
    const auto [auCount, vstCount] = cache.getCachedFormatCounts();
    const auto p = cache.getScanProgress();

    if (p.scanning) {
        pluginSummaryLabel.setText(
            "Scanning (" + juce::String(p.scannedCount) + "/" + juce::String(p.totalCount) + "): " +
                p.currentPlugin,
            juce::dontSendNotification);
    } else {
        pluginSummaryLabel.setText(
            "Cached: " + juce::String(auCount) + " AudioUnits, " + juce::String(vstCount) +
                " VST3  (Failures: " + juce::String(p.failureCount) + ")",
            juce::dontSendNotification);
    }

    rescanButton.setEnabled(!p.scanning);
    clearRescanButton.setEnabled(!p.scanning);
    viewFailuresButton.setEnabled(cache.getFailuresFile().existsAsFile());
}

void SettingsContentComponent::refreshMidiStatus() {
    updatingUi = true;
    const bool enabled = midi.isMidiEnabled();
    midiEnableToggle.setToggleState(enabled, juce::dontSendNotification);

    const auto devs = midi.getAvailableMidiInputs();
    const juce::String selectedId = midi.getSelectedDeviceIdentifier();
    midiDeviceCombo.clear(juce::dontSendNotification);
    midiDeviceCombo.addItem("All MIDI Inputs", 1);
    int targetId = 1;
    for (int i = 0; i < devs.size(); ++i) {
        const int id = 100 + i;
        midiDeviceCombo.addItem(devs[i].name, id);
        if (devs[i].identifier == selectedId)
            targetId = id;
    }
    midiDeviceCombo.setSelectedId(targetId, juce::dontSendNotification);
    midiDeviceCombo.setEnabled(enabled);

    if (!enabled) {
        midiStatusLabel.setText("MIDI recall disabled.", juce::dontSendNotification);
    } else if (devs.isEmpty()) {
        midiStatusLabel.setText("MIDI enabled — no CoreMIDI input devices detected.", juce::dontSendNotification);
    } else {
        midiStatusLabel.setText(
            "MIDI enabled — listening on " + juce::String(midi.getActiveInputCount()) + " input device(s).",
            juce::dontSendNotification);
    }
    updatingUi = false;
}

void SettingsContentComponent::applyCurrentDeviceSelection() {
    AudioEngine::AudioDeviceSettings s;
    s.inputDeviceName = inputDeviceCombo.getSelectedId() == 1 ? juce::String() : inputDeviceCombo.getText();
    s.outputDeviceName = outputDeviceCombo.getSelectedId() == 1 ? juce::String() : outputDeviceCombo.getText();

    const auto rates = engine.getAvailableSampleRates();
    const int rateIdx = sampleRateCombo.getSelectedId() - 100;
    s.sampleRate = (rateIdx >= 0 && rateIdx < rates.size()) ? rates[rateIdx] : engine.getSampleRate();

    const auto buffers = engine.getAvailableBufferSizes();
    const int bufIdx = bufferSizeCombo.getSelectedId() - 100;
    s.bufferSize = (bufIdx >= 0 && bufIdx < buffers.size()) ? buffers[bufIdx] : engine.getBufferSize();

    engine.applyAudioSettings(s);
}

void SettingsContentComponent::paint(juce::Graphics& g) {
    g.fillAll(theme::bgMain);
}

void SettingsContentComponent::resized() {
    auto area = getLocalBounds().reduced(16);

    audioSectionLabel.setBounds(area.removeFromTop(20));
    area.removeFromTop(6);

    auto row = [&](juce::Label& lbl, juce::Component& comp) {
        auto r = area.removeFromTop(26);
        lbl.setBounds(r.removeFromLeft(130));
        comp.setBounds(r);
        area.removeFromTop(6);
    };

    row(inputLabel, inputDeviceCombo);
    row(outputLabel, outputDeviceCombo);
    row(sampleRateLabel, sampleRateCombo);
    row(bufferSizeLabel, bufferSizeCombo);
    deviceStatusLabel.setBounds(area.removeFromTop(20));
    area.removeFromTop(14);

    engineSectionLabel.setBounds(area.removeFromTop(20));
    area.removeFromTop(6);
    parallelToggle.setBounds(area.removeFromTop(24));
    area.removeFromTop(4);
    spinSyncToggle.setBounds(area.removeFromTop(24));
    area.removeFromTop(6);
    row(bpmLabel, bpmSlider);
    area.removeFromTop(10);

    pluginSectionLabel.setBounds(area.removeFromTop(20));
    area.removeFromTop(6);
    pluginSummaryLabel.setBounds(area.removeFromTop(22));
    area.removeFromTop(8);

    auto btnRow = area.removeFromTop(28);
    rescanButton.setBounds(btnRow.removeFromLeft(155));
    btnRow.removeFromLeft(8);
    clearRescanButton.setBounds(btnRow.removeFromLeft(195));
    btnRow.removeFromLeft(8);
    viewFailuresButton.setBounds(btnRow);

    area.removeFromTop(14);
    midiSectionLabel.setBounds(area.removeFromTop(20));
    area.removeFromTop(6);
    midiEnableToggle.setBounds(area.removeFromTop(24));
    area.removeFromTop(6);
    row(midiDeviceLabel, midiDeviceCombo);
    midiStatusLabel.setBounds(area.removeFromTop(20));
}

} // namespace plugit
