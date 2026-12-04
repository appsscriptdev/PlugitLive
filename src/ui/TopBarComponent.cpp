#include "TopBarComponent.h"

namespace plugit {

TopBarComponent::TopBarComponent(AudioEngine& eng, PluginCacheManager& cacheMgr, SessionManager& sessMgr)
    : engine(eng), cache(cacheMgr), session(sessMgr), cpuGauge(eng) {
    engine.addChangeListener(this);
    cache.addChangeListener(this);
    session.addChangeListener(this);

    addAndMakeVisible(titleLabel);
    titleLabel.setFont(juce::Font(juce::FontOptions(17.0f, juce::Font::bold)));
    titleLabel.setColour(juce::Label::textColourId, theme::textPrimary);

    addAndMakeVisible(audioStatusLabel);
    audioStatusLabel.setFont(juce::Font(juce::FontOptions(11.5f)));

    addAndMakeVisible(cpuGauge);

    addAndMakeVisible(syncLatencyLabel);
    syncLatencyLabel.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    syncLatencyLabel.setColour(juce::Label::textColourId, theme::accent);

    addAndMakeVisible(scanStatusLabel);
    scanStatusLabel.setFont(juce::Font(juce::FontOptions(11.5f)));
    scanStatusLabel.setColour(juce::Label::textColourId, theme::amber);

    addAndMakeVisible(addChannelButton);
    addChannelButton.setTooltip("Add Channel Strip");
    addChannelButton.onClick = [this] {
        if (onAddChannel)
            onAddChannel();
    };

    addAndMakeVisible(settingsButton);
    settingsButton.onClick = [this] {
        if (onOpenSettings)
            onOpenSettings();
    };

    addAndMakeVisible(snapshotCombo);
    snapshotCombo.setTooltip("Recall or manage session snapshots");
    snapshotCombo.onChange = [this] {
        if (updatingCombo)
            return;
        const int chosenId = snapshotCombo.getSelectedId();
        if (chosenId >= 1000) {
            const auto snaps = session.getSnapshots();
            const size_t idx = static_cast<size_t>(chosenId - 1000);
            if (idx < snaps.size())
                session.recallSnapshot(snaps[idx].snapshotId);
        } else if (chosenId == 1) {
            refreshSnapshotsCombo();
            if (onOpenSnapshotEditor)
                onOpenSnapshotEditor(0);
        } else if (chosenId == 2) {
            const auto activeId = session.getActiveSnapshotId();
            if (activeId > 0)
                session.updateSnapshot(activeId);
            refreshSnapshotsCombo();
        } else if (chosenId == 3) {
            refreshSnapshotsCombo();
            if (onManageSnapshots)
                onManageSnapshots();
        }
    };

    addAndMakeVisible(saveSnapshotButton);
    saveSnapshotButton.setTooltip("Save Scoped Snapshot...");
    saveSnapshotButton.onClick = [this] {
        if (onOpenSnapshotEditor)
            onOpenSnapshotEditor(0);
    };

    refreshLabels();
    refreshSnapshotsCombo();
    startTimerHz(4);
}

TopBarComponent::~TopBarComponent() {
    stopTimer();
    engine.removeChangeListener(this);
    cache.removeChangeListener(this);
    session.removeChangeListener(this);
}

void TopBarComponent::changeListenerCallback(juce::ChangeBroadcaster* source) {
    if (source == &session)
        refreshSnapshotsCombo();
    refreshLabels();
}

void TopBarComponent::timerCallback() {
    refreshLabels();
}

void TopBarComponent::refreshSnapshotsCombo() {
    updatingCombo = true;
    snapshotCombo.clear(juce::dontSendNotification);

    const auto snaps = session.getSnapshots();
    const uint64_t activeId = session.getActiveSnapshotId();
    int selectedItemId = 0;

    for (size_t i = 0; i < snaps.size(); ++i) {
        const int itemId = 1000 + static_cast<int>(i);
        snapshotCombo.addItem(snaps[i].name, itemId);
        if (snaps[i].snapshotId == activeId)
            selectedItemId = itemId;
    }

    if (!snaps.empty())
        snapshotCombo.addSeparator();

    snapshotCombo.addItem("Save New Snapshot...", 1);
    snapshotCombo.addItem("Update Active Snapshot", 2);
    snapshotCombo.setItemEnabled(2, activeId > 0);
    snapshotCombo.addItem("Manage Snapshots...", 3);

    if (selectedItemId > 0)
        snapshotCombo.setSelectedId(selectedItemId, juce::dontSendNotification);
    else
        snapshotCombo.setTextWhenNothingSelected(
            snaps.empty() ? "Snapshots (0)" : "Recall Snapshot...");

    updatingCombo = false;
}

void TopBarComponent::refreshLabels() {
    const auto metrics = engine.getLatencyMetrics();
    const double sr = metrics.sampleRate > 0.0 ? metrics.sampleRate : 48000.0;
    const int bs = metrics.bufferSize;

    if (engine.isAudioRunning()) {
        audioStatusLabel.setColour(juce::Label::textColourId, theme::green);
        audioStatusLabel.setText(
            juce::String::fromUTF8("LIVE \xe2\x80\xa2 ") + juce::String(static_cast<int>(sr)) + " Hz / " + juce::String(bs) + " smp",
            juce::dontSendNotification);
    } else {
        audioStatusLabel.setColour(juce::Label::textColourId, theme::red);
        audioStatusLabel.setText("Audio Stopped", juce::dontSendNotification);
    }

    const double rttMs = (static_cast<double>(metrics.totalRoundTripSamples) / sr) * 1000.0;
    syncLatencyLabel.setText(
        "RTT: " + juce::String(rttMs, 1) + " ms (" + juce::String(metrics.totalRoundTripSamples) + " smp)" +
            juce::String::fromUTF8("  \xe2\x80\xa2  PDC: ") + juce::String(metrics.pdcSamples) + " smp",
        juce::dontSendNotification);

    const auto p = cache.getScanProgress();
    if (p.scanning) {
        scanStatusLabel.setVisible(true);
        scanStatusLabel.setText(
            "Scan " + juce::String(p.scannedCount) + "/" + juce::String(p.totalCount),
            juce::dontSendNotification);
    } else {
        scanStatusLabel.setVisible(false);
    }
    resized();
}

void TopBarComponent::paint(juce::Graphics& g) {
    g.fillAll(theme::bgTopBar);
    g.setColour(theme::border);
    g.drawLine(0.0f, static_cast<float>(getHeight()) - 0.5f, static_cast<float>(getWidth()), static_cast<float>(getHeight()) - 0.5f);
}

void TopBarComponent::resized() {
    auto area = getLocalBounds().reduced(10, 6);

    titleLabel.setBounds(area.removeFromLeft(90));
    audioStatusLabel.setBounds(area.removeFromLeft(152));

    // Top-right anchored Snapshot dropdown + quick Save button
    saveSnapshotButton.setBounds(area.removeFromRight(28));
    area.removeFromRight(4);
    snapshotCombo.setBounds(area.removeFromRight(170));
    area.removeFromRight(10);

    settingsButton.setBounds(area.removeFromRight(70));
    area.removeFromRight(6);
    addChannelButton.setBounds(area.removeFromRight(50));
    area.removeFromRight(8);

    cpuGauge.setBounds(area.removeFromRight(225));
    area.removeFromRight(8);

    if (scanStatusLabel.isVisible()) {
        scanStatusLabel.setBounds(area.removeFromRight(92));
        area.removeFromRight(6);
    }

    syncLatencyLabel.setBounds(area);
}

} // namespace plugit
