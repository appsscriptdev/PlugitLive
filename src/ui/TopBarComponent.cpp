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

    addAndMakeVisible(snapshotMenuButton);
    snapshotMenuButton.onClick = [this] { showLayeredSnapshotMenu(); };

    addAndMakeVisible(saveSnapshotButton);
    saveSnapshotButton.setTooltip("Create Snapshot Group or Scoped Snapshot...");
    saveSnapshotButton.onClick = [this] { showQuickCreateMenu(); };

    refreshLabels();
    refreshSnapshotButton();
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
        refreshSnapshotButton();
    refreshLabels();
}

void TopBarComponent::timerCallback() {
    refreshLabels();
}

void TopBarComponent::refreshSnapshotButton() {
    const auto groups = session.getSnapshotGroups();
    const uint64_t activeStandalone = session.getActiveSnapshotId();

    juce::StringArray activeLabels;
    for (const auto& g : groups) {
        if (g.activeSnapshotId > 0) {
            if (const auto* s = session.findSnapshot(g.activeSnapshotId))
                activeLabels.add(g.name + ": " + s->name);
        }
    }
    if (activeStandalone > 0) {
        if (const auto* s = session.findSnapshot(activeStandalone))
            activeLabels.add(s->name);
    }

    const juce::String chevron = juce::String::fromUTF8(" \xe2\x96\xbe");
    if (activeLabels.isEmpty()) {
        const auto totalCount = session.getSnapshots().size();
        const auto groupCount = groups.size();
        if (groupCount > 0)
            snapshotMenuButton.setButtonText("Snapshots (" + juce::String(groupCount) + " grp)" + chevron);
        else
            snapshotMenuButton.setButtonText("Snapshots (" + juce::String(totalCount) + ")" + chevron);
        snapshotMenuButton.setColour(juce::TextButton::buttonColourId, theme::bgControl);
        snapshotMenuButton.setTooltip("Recall or manage snapshots and snapshot groups");
    } else if (activeLabels.size() == 1) {
        snapshotMenuButton.setButtonText(activeLabels[0] + chevron);
        snapshotMenuButton.setColour(juce::TextButton::buttonColourId, theme::accent.withAlpha(0.22f));
        snapshotMenuButton.setTooltip("Active: " + activeLabels[0]);
    } else {
        snapshotMenuButton.setButtonText(
            activeLabels[0] + " +" + juce::String(activeLabels.size() - 1) + chevron);
        snapshotMenuButton.setColour(juce::TextButton::buttonColourId, theme::accent.withAlpha(0.22f));
        snapshotMenuButton.setTooltip("Live Snapshots:\n" + activeLabels.joinIntoString("\n"));
    }
}

void TopBarComponent::showLayeredSnapshotMenu() {
    const auto groups = session.getSnapshotGroups();
    const auto allSnaps = session.getSnapshots();
    const uint64_t activeStandalone = session.getActiveSnapshotId();
    const uint64_t lastRecalled = session.getLastRecalledSnapshotId();

    juce::PopupMenu menu;

    constexpr int kActionNewGroup = 1;
    constexpr int kActionNewStandalone = 2;
    constexpr int kActionUpdateLast = 3;
    constexpr int kActionManage = 4;
    constexpr int kQuickCaptureBase = 1000;
    constexpr int kEditGroupBase = 2000;
    constexpr int kRecallSnapBase = 10000;

    auto findGlobalIndex = [&](uint64_t snapshotId) -> int {
        for (size_t i = 0; i < allSnaps.size(); ++i) {
            if (allSnaps[i].snapshotId == snapshotId)
                return static_cast<int>(i);
        }
        return -1;
    };

    // 1. Layered Snapshot Groups (Group -> arrow -> child snapshots)
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        const auto& g = groups[gi];
        juce::PopupMenu subMenu;

        const auto children = session.getSnapshotsInGroup(g.groupId);
        if (children.empty()) {
            subMenu.addItem(99, "(No snapshots yet)", false, false);
        } else {
            for (const auto& s : children) {
                const int globalIdx = findGlobalIndex(s.snapshotId);
                if (globalIdx >= 0) {
                    subMenu.addItem(kRecallSnapBase + globalIdx,
                                    s.name,
                                    true,
                                    s.snapshotId == g.activeSnapshotId);
                }
            }
        }

        subMenu.addSeparator();
        subMenu.addItem(kQuickCaptureBase + static_cast<int>(gi), "+ Save Snapshot to \"" + g.name + "\"...");
        subMenu.addItem(kEditGroupBase + static_cast<int>(gi), "Edit \"" + g.name + "\" Scope...");

        juce::String groupTitle = g.name;
        if (g.activeSnapshotId > 0) {
            if (const auto* activeChild = session.findSnapshot(g.activeSnapshotId))
                groupTitle += "  [" + activeChild->name + "]";
        }

        menu.addSubMenu(groupTitle, subMenu, true, nullptr, g.activeSnapshotId > 0);
    }

    // 2. Standalone (ungrouped) snapshots
    bool hasStandalone = false;
    for (size_t i = 0; i < allSnaps.size(); ++i) {
        if (allSnaps[i].groupId == 0) {
            if (!hasStandalone && !groups.empty())
                menu.addSeparator();
            hasStandalone = true;
            menu.addItem(kRecallSnapBase + static_cast<int>(i),
                         allSnaps[i].name,
                         true,
                         allSnaps[i].snapshotId == activeStandalone);
        }
    }

    if (!groups.empty() || hasStandalone)
        menu.addSeparator();

    menu.addItem(kActionNewGroup, "New Snapshot Group...");
    menu.addItem(kActionNewStandalone, "Save Standalone Snapshot...");
    menu.addItem(kActionUpdateLast, "Update Last Recalled Snapshot", lastRecalled > 0, false);
    menu.addItem(kActionManage, "Manage Snapshots & Groups...");

    juce::Component::SafePointer<TopBarComponent> safeThis(this);
    menu.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(&snapshotMenuButton).withMinimumWidth(210),
        [safeThis, groups, allSnaps, lastRecalled](int chosenId) {
            if (safeThis == nullptr || chosenId == 0)
                return;

            if (chosenId >= kRecallSnapBase) {
                const size_t idx = static_cast<size_t>(chosenId - kRecallSnapBase);
                if (idx < allSnaps.size())
                    safeThis->session.recallSnapshot(allSnaps[idx].snapshotId);
            } else if (chosenId >= kEditGroupBase) {
                const size_t gi = static_cast<size_t>(chosenId - kEditGroupBase);
                if (gi < groups.size() && safeThis->onOpenGroupEditor)
                    safeThis->onOpenGroupEditor(groups[gi].groupId);
            } else if (chosenId >= kQuickCaptureBase) {
                const size_t gi = static_cast<size_t>(chosenId - kQuickCaptureBase);
                if (gi < groups.size() && safeThis->onQuickCaptureInGroup)
                    safeThis->onQuickCaptureInGroup(groups[gi].groupId);
            } else if (chosenId == kActionNewGroup) {
                if (safeThis->onOpenGroupEditor)
                    safeThis->onOpenGroupEditor(0);
            } else if (chosenId == kActionNewStandalone) {
                if (safeThis->onOpenSnapshotEditor)
                    safeThis->onOpenSnapshotEditor(0);
            } else if (chosenId == kActionUpdateLast) {
                if (lastRecalled > 0)
                    safeThis->session.updateSnapshot(lastRecalled);
            } else if (chosenId == kActionManage) {
                if (safeThis->onManageSnapshots)
                    safeThis->onManageSnapshots();
            }
        });
}

void TopBarComponent::showQuickCreateMenu() {
    const auto groups = session.getSnapshotGroups();
    if (groups.empty()) {
        juce::PopupMenu menu;
        menu.addItem(1, "New Snapshot Group...");
        menu.addItem(2, "Save Standalone Snapshot...");
        juce::Component::SafePointer<TopBarComponent> safeThis(this);
        menu.showMenuAsync(
            juce::PopupMenu::Options().withTargetComponent(&saveSnapshotButton),
            [safeThis](int chosen) {
                if (safeThis == nullptr)
                    return;
                if (chosen == 1 && safeThis->onOpenGroupEditor)
                    safeThis->onOpenGroupEditor(0);
                else if (chosen == 2 && safeThis->onOpenSnapshotEditor)
                    safeThis->onOpenSnapshotEditor(0);
            });
        return;
    }

    juce::PopupMenu menu;
    for (size_t i = 0; i < groups.size(); ++i) {
        menu.addItem(100 + static_cast<int>(i), "+ Save Snapshot to \"" + groups[i].name + "\"...");
    }
    menu.addSeparator();
    menu.addItem(1, "New Snapshot Group...");
    menu.addItem(2, "Save Standalone Snapshot...");

    juce::Component::SafePointer<TopBarComponent> safeThis(this);
    menu.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(&saveSnapshotButton),
        [safeThis, groups](int chosen) {
            if (safeThis == nullptr || chosen == 0)
                return;
            if (chosen >= 100) {
                const size_t gi = static_cast<size_t>(chosen - 100);
                if (gi < groups.size() && safeThis->onQuickCaptureInGroup)
                    safeThis->onQuickCaptureInGroup(groups[gi].groupId);
            } else if (chosen == 1 && safeThis->onOpenGroupEditor) {
                safeThis->onOpenGroupEditor(0);
            } else if (chosen == 2 && safeThis->onOpenSnapshotEditor) {
                safeThis->onOpenSnapshotEditor(0);
            }
        });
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

    // Top-right anchored Layered Snapshot dropdown + quick '+' button
    saveSnapshotButton.setBounds(area.removeFromRight(28));
    area.removeFromRight(4);
    snapshotMenuButton.setBounds(area.removeFromRight(188));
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
