#include "MainComponent.h"

namespace plugit {

namespace {
constexpr int kMenuNewSession = 101;
constexpr int kMenuOpenSession = 102;
constexpr int kMenuSaveSession = 103;
constexpr int kMenuSaveSessionAs = 104;
constexpr int kMenuSettings = 105;

constexpr int kMenuNewGroup = 201;
constexpr int kMenuSaveSnapshot = 202;
constexpr int kMenuUpdateSnapshot = 203;
constexpr int kMenuManageSnapshots = 204;

constexpr int kMenuOpenSetList = 301;
constexpr int kMenuNextCue = 302;
constexpr int kMenuPrevCue = 303;

constexpr int kMenuQuickCaptureBase = 1000;
constexpr int kMenuEditGroupBase = 2000;
constexpr int kMenuSnapshotBase = 10000;
constexpr int kMenuCueBase = 30000;
} // namespace

MainComponent::MainComponent()
    : sessionManager(audioEngine),
      topBar(audioEngine, pluginCache, sessionManager),
      channelRack(audioEngine, pluginCache) {
    setLookAndFeel(&lookAndFeel);
    setWantsKeyboardFocus(true);

    audioEngine.onBeforeUnloadSlot = [this](uint64_t chId, uint64_t sId) {
        closePluginEditor(chId, sId);
    };

    midiController.onMidiNoteReceived = [this](int channel, int noteNumber) {
        sessionManager.handleMidiNoteOn(channel, noteNumber);
    };

    audioEngine.addChangeListener(this);
    sessionManager.addChangeListener(this);

    topBar.onAddChannel = [this] {
        const auto chId = audioEngine.addChannel({}, 4);
        audioEngine.setChannelOutputRouting(chId, {RoutingMode::Stereo, 0, 1});
    };
    topBar.onOpenSettings = [this] { openSettingsDialog(); };
    topBar.onOpenGroupEditor = [this](uint64_t grpId) { openGroupEditor(grpId); };
    topBar.onQuickCaptureInGroup = [this](uint64_t grpId) { openQuickGroupSnapshot(grpId); };
    topBar.onOpenSnapshotEditor = [this](uint64_t id) { openSnapshotEditor(id); };
    topBar.onManageSnapshots = [this] { openManageSnapshotsDialog(); };

    channelRack.onOpenPluginEditor = [this](uint64_t chId, uint64_t sId, juce::AudioPluginInstance* inst, const juce::String& title) {
        openPluginEditor(chId, sId, inst, title);
    };

    addAndMakeVisible(topBar);
    addAndMakeVisible(channelRack);

    audioEngine.initializeAudio();
    midiController.initializeMidi();

    if (sessionManager.hasAutoSaveFile()) {
        if (!sessionManager.restoreAutoSave())
            sessionManager.newSession();
    } else {
        sessionManager.newSession();
    }

    sessionManager.startPeriodicAutoSave(30000);

    pluginCache.loadCacheFromDisk();
    if (pluginCache.getCachedPluginsSnapshot().isEmpty()) {
        pluginCache.startScanAsync(false);
    }

    channelRack.rebuildFromEngine();
    setSize(1180, 640);

    juce::MenuBarModel::setMacMainMenu(this);
}

MainComponent::~MainComponent() {
    prepareForQuit();
    juce::MenuBarModel::setMacMainMenu(nullptr);
    audioEngine.removeChangeListener(this);
    sessionManager.removeChangeListener(this);
    pluginWindows.clear();
    setListDialog.reset();
    quickGroupSnapshotDialog.reset();
    snapshotEditorDialog.reset();
    manageSnapshotsDialog.reset();
    settingsDialog.reset();
    midiController.shutdownMidi();
    audioEngine.shutdownAudio();
    pluginCache.stopScan();
    setLookAndFeel(nullptr);
}

void MainComponent::prepareForQuit() {
    if (preparedForQuit)
        return;
    preparedForQuit = true;
    sessionManager.stopPeriodicAutoSave();
    sessionManager.autoSaveNow();
}

void MainComponent::parentHierarchyChanged() {
    updateWindowTitle();
}

void MainComponent::changeListenerCallback(juce::ChangeBroadcaster* source) {
    if (source == &audioEngine) {
        channelRack.rebuildFromEngine();
    } else if (source == &sessionManager) {
        channelRack.rebuildFromEngine();
        updateWindowTitle();
        menuItemsChanged();
    }
}

void MainComponent::updateWindowTitle() {
    if (auto* win = findParentComponentOfClass<juce::DocumentWindow>()) {
        const juce::String dirtyMark = sessionManager.isDirty() ? "*" : "";
        win->setName("PlugitLive - " + sessionManager.getSessionDisplayName() + dirtyMark);
    }
}

// -----------------------------------------------------------------------------
// macOS MenuBarModel & Shortcuts
// -----------------------------------------------------------------------------

juce::StringArray MainComponent::getMenuBarNames() {
    return {"File", "Snapshots", "Set List"};
}

juce::PopupMenu MainComponent::getMenuForIndex(int topLevelMenuIndex, const juce::String&) {
    juce::PopupMenu menu;
    if (topLevelMenuIndex == 0) {
        menu.addItem(kMenuNewSession, "New Session\tCmd+N");
        menu.addItem(kMenuOpenSession, "Open Session...\tCmd+O");
        menu.addSeparator();
        menu.addItem(kMenuSaveSession, "Save Session\tCmd+S");
        menu.addItem(kMenuSaveSessionAs, "Save Session As...\tShift+Cmd+S");
        menu.addSeparator();
        menu.addItem(kMenuSettings, "Settings...\tCmd+,");
    } else if (topLevelMenuIndex == 1) {
        const uint64_t lastRecalled = sessionManager.getLastRecalledSnapshotId();
        const uint64_t activeStandalone = sessionManager.getActiveSnapshotId();
        const auto groups = sessionManager.getSnapshotGroups();
        const auto allSnaps = sessionManager.getSnapshots();

        menu.addItem(kMenuNewGroup, "New Snapshot Group...");
        menu.addItem(kMenuSaveSnapshot, "Save Standalone Snapshot...\tCmd+K");
        menu.addItem(kMenuUpdateSnapshot, "Update Last Recalled Snapshot\tShift+Cmd+K", lastRecalled > 0, false);
        menu.addItem(kMenuManageSnapshots, "Manage Snapshots & Groups...");

        auto findGlobalIdx = [&](uint64_t sid) -> int {
            for (size_t i = 0; i < allSnaps.size(); ++i) {
                if (allSnaps[i].snapshotId == sid)
                    return static_cast<int>(i);
            }
            return -1;
        };

        if (!groups.empty()) {
            menu.addSeparator();
            for (size_t gi = 0; gi < groups.size(); ++gi) {
                const auto& g = groups[gi];
                juce::PopupMenu sub;
                const auto children = sessionManager.getSnapshotsInGroup(g.groupId);
                if (children.empty()) {
                    sub.addItem(99, "(No snapshots yet)", false, false);
                } else {
                    for (const auto& s : children) {
                        const int idx = findGlobalIdx(s.snapshotId);
                        if (idx >= 0) {
                            sub.addItem(kMenuSnapshotBase + idx,
                                        s.name,
                                        true,
                                        s.snapshotId == g.activeSnapshotId);
                        }
                    }
                }
                sub.addSeparator();
                sub.addItem(kMenuQuickCaptureBase + static_cast<int>(gi), "+ Save Snapshot to \"" + g.name + "\"...");
                sub.addItem(kMenuEditGroupBase + static_cast<int>(gi), "Edit \"" + g.name + "\" Scope...");

                juce::String grpTitle = g.name;
                if (g.activeSnapshotId > 0) {
                    if (const auto* activeChild = sessionManager.findSnapshot(g.activeSnapshotId))
                        grpTitle += "  [" + activeChild->name + "]";
                }
                menu.addSubMenu(grpTitle, sub, true, nullptr, g.activeSnapshotId > 0);
            }
        }

        bool hasStandalone = false;
        int shortcutNum = 1;
        for (size_t i = 0; i < allSnaps.size(); ++i) {
            if (allSnaps[i].groupId == 0) {
                if (!hasStandalone) {
                    menu.addSeparator();
                    hasStandalone = true;
                }
                const juce::String shortcut = shortcutNum <= 9 ? ("\tCmd+" + juce::String(shortcutNum++)) : juce::String();
                menu.addItem(kMenuSnapshotBase + static_cast<int>(i),
                             allSnaps[i].name + shortcut,
                             true,
                             allSnaps[i].snapshotId == activeStandalone);
            }
        }
    } else if (topLevelMenuIndex == 2) {
        const auto cues = sessionManager.getSetListCues();
        const uint64_t activeCue = sessionManager.getActiveCueId();

        menu.addItem(kMenuOpenSetList, "Open Cue Set List...\tCmd+L");
        menu.addSeparator();
        menu.addItem(kMenuNextCue, "Fire Next Cue\tCmd+]", !cues.empty(), false);
        menu.addItem(kMenuPrevCue, "Fire Previous Cue\tCmd+[", !cues.empty(), false);

        if (!cues.empty()) {
            menu.addSeparator();
            for (size_t i = 0; i < cues.size(); ++i) {
                const auto& c = cues[i];
                juce::String label = juce::String(i + 1).paddedLeft('0', 2) + ". " + c.name;
                if (c.hotkeyDescription.isNotEmpty())
                    label += "\t" + c.hotkeyDescription;
                menu.addItem(kMenuCueBase + static_cast<int>(i), label, true, c.cueId == activeCue);
            }
        }
    }
    return menu;
}

void MainComponent::menuItemSelected(int menuItemID, int) {
    if (menuItemID == kMenuNewSession) {
        handleNewSession();
    } else if (menuItemID == kMenuOpenSession) {
        handleOpenSession();
    } else if (menuItemID == kMenuSaveSession) {
        handleSaveSession();
    } else if (menuItemID == kMenuSaveSessionAs) {
        handleSaveSessionAs();
    } else if (menuItemID == kMenuSettings) {
        openSettingsDialog();
    } else if (menuItemID == kMenuNewGroup) {
        openGroupEditor(0);
    } else if (menuItemID == kMenuSaveSnapshot) {
        openSnapshotEditor(0);
    } else if (menuItemID == kMenuUpdateSnapshot) {
        const auto lastId = sessionManager.getLastRecalledSnapshotId();
        if (lastId > 0)
            sessionManager.updateSnapshot(lastId);
    } else if (menuItemID == kMenuManageSnapshots) {
        openManageSnapshotsDialog();
    } else if (menuItemID == kMenuOpenSetList) {
        openSetListDialog();
    } else if (menuItemID == kMenuNextCue) {
        sessionManager.fireNextCue();
    } else if (menuItemID == kMenuPrevCue) {
        sessionManager.firePreviousCue();
    } else if (menuItemID >= kMenuCueBase) {
        const auto cues = sessionManager.getSetListCues();
        const size_t idx = static_cast<size_t>(menuItemID - kMenuCueBase);
        if (idx < cues.size())
            sessionManager.fireCue(cues[idx].cueId);
    } else if (menuItemID >= kMenuSnapshotBase) {
        const auto snaps = sessionManager.getSnapshots();
        const size_t idx = static_cast<size_t>(menuItemID - kMenuSnapshotBase);
        if (idx < snaps.size())
            sessionManager.recallSnapshot(snaps[idx].snapshotId);
    } else if (menuItemID >= kMenuEditGroupBase) {
        const auto groups = sessionManager.getSnapshotGroups();
        const size_t gi = static_cast<size_t>(menuItemID - kMenuEditGroupBase);
        if (gi < groups.size())
            openGroupEditor(groups[gi].groupId);
    } else if (menuItemID >= kMenuQuickCaptureBase) {
        const auto groups = sessionManager.getSnapshotGroups();
        const size_t gi = static_cast<size_t>(menuItemID - kMenuQuickCaptureBase);
        if (gi < groups.size())
            openQuickGroupSnapshot(groups[gi].groupId);
    }
}

bool MainComponent::keyPressed(const juce::KeyPress& key) {
    // User-assigned cue hotkeys take priority
    if (sessionManager.handleHotkey(key))
        return true;

    const auto mods = key.getModifiers();
    if (!mods.isCommandDown())
        return false;

    const int ch = std::tolower(key.getTextCharacter());
    if (ch == 'n' && !mods.isShiftDown()) {
        handleNewSession();
        return true;
    }
    if (ch == 'o' && !mods.isShiftDown()) {
        handleOpenSession();
        return true;
    }
    if (ch == 's') {
        if (mods.isShiftDown())
            handleSaveSessionAs();
        else
            handleSaveSession();
        return true;
    }
    if (ch == ',' && !mods.isShiftDown()) {
        openSettingsDialog();
        return true;
    }
    if (ch == 'l' && !mods.isShiftDown()) {
        openSetListDialog();
        return true;
    }
    if (ch == ']' && !mods.isShiftDown()) {
        sessionManager.fireNextCue();
        return true;
    }
    if (ch == '[' && !mods.isShiftDown()) {
        sessionManager.firePreviousCue();
        return true;
    }
    if (ch == 'k') {
        if (mods.isShiftDown()) {
            const auto lastId = sessionManager.getLastRecalledSnapshotId();
            if (lastId > 0)
                sessionManager.updateSnapshot(lastId);
        } else {
            openSnapshotEditor(0);
        }
        return true;
    }
    if (ch >= '1' && ch <= '9' && !mods.isShiftDown()) {
        const size_t idx = static_cast<size_t>(ch - '1');
        const auto standalone = sessionManager.getSnapshotsInGroup(0);
        if (idx < standalone.size()) {
            sessionManager.recallSnapshot(standalone[idx].snapshotId);
            return true;
        }
    }
    return false;
}

// -----------------------------------------------------------------------------
// Session File Actions
// -----------------------------------------------------------------------------

void MainComponent::handleNewSession() {
    sessionManager.newSession();
    sessionManager.autoSaveNow();
}

void MainComponent::handleOpenSession() {
    auto defaultDir = sessionManager.getCurrentSessionFile().existsAsFile()
                          ? sessionManager.getCurrentSessionFile().getParentDirectory()
                          : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);

    activeFileChooser = std::make_unique<juce::FileChooser>(
        "Open PlugitLive Session",
        defaultDir,
        "*.plugitlive");

    activeFileChooser->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& chooser) {
            const juce::File chosen = chooser.getResult();
            activeFileChooser.reset();
            if (chosen.existsAsFile()) {
                sessionManager.loadSessionFromFile(chosen, false, [this](bool) {
                    sessionManager.autoSaveNow();
                });
            }
        });
}

void MainComponent::handleSaveSession() {
    const auto current = sessionManager.getCurrentSessionFile();
    if (current.getFullPathName().isNotEmpty()) {
        sessionManager.saveSessionToFile(current, true);
        sessionManager.autoSaveNow();
    } else {
        handleSaveSessionAs();
    }
}

void MainComponent::handleSaveSessionAs() {
    auto defaultDir = sessionManager.getCurrentSessionFile().getFullPathName().isNotEmpty()
                          ? sessionManager.getCurrentSessionFile()
                          : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                                .getChildFile("LiveSet.plugitlive");

    activeFileChooser = std::make_unique<juce::FileChooser>(
        "Save PlugitLive Session",
        defaultDir,
        "*.plugitlive");

    activeFileChooser->launchAsync(
        juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
        [this](const juce::FileChooser& chooser) {
            juce::File target = chooser.getResult();
            activeFileChooser.reset();
            if (target != juce::File()) {
                if (!target.hasFileExtension(".plugitlive"))
                    target = target.withFileExtension(".plugitlive");
                sessionManager.saveSessionToFile(target, true);
                sessionManager.autoSaveNow();
            }
        });
}

// -----------------------------------------------------------------------------
// Child Windows
// -----------------------------------------------------------------------------

void MainComponent::openPluginEditor(uint64_t channelId,
                                     uint64_t slotId,
                                     juce::AudioPluginInstance* instance,
                                     const juce::String& title) {
    if (instance == nullptr)
        return;

    const auto key = std::make_pair(channelId, slotId);
    auto it = pluginWindows.find(key);
    if (it != pluginWindows.end()) {
        it->second->toFront(true);
        return;
    }

    auto win = std::make_unique<PluginWindow>(title, *instance, [this, key] {
        pluginWindows.erase(key);
    });
    pluginWindows.emplace(key, std::move(win));
}

void MainComponent::closePluginEditor(uint64_t channelId, uint64_t slotId) {
    pluginWindows.erase(std::make_pair(channelId, slotId));
}

void MainComponent::openSettingsDialog() {
    if (settingsDialog != nullptr) {
        settingsDialog->toFront(true);
        return;
    }

    settingsDialog = std::make_unique<SettingsDialog>(audioEngine, pluginCache, midiController, [this] {
        settingsDialog.reset();
    });
}

void MainComponent::openGroupEditor(uint64_t groupIdToEdit) {
    snapshotEditorDialog.reset();
    snapshotEditorDialog = std::make_unique<SnapshotEditorDialog>(
        audioEngine,
        sessionManager,
        midiController,
        SnapshotEditorDialog::EditorMode::SnapshotGroup,
        groupIdToEdit,
        [this] { snapshotEditorDialog.reset(); });
}

void MainComponent::openQuickGroupSnapshot(uint64_t groupId) {
    quickGroupSnapshotDialog.reset();
    quickGroupSnapshotDialog = std::make_unique<QuickGroupSnapshotDialog>(
        sessionManager,
        midiController,
        groupId,
        [this] { quickGroupSnapshotDialog.reset(); });
}

void MainComponent::openSnapshotEditor(uint64_t snapshotIdToEdit) {
    snapshotEditorDialog.reset();
    snapshotEditorDialog = std::make_unique<SnapshotEditorDialog>(
        audioEngine,
        sessionManager,
        midiController,
        SnapshotEditorDialog::EditorMode::StandaloneSnapshot,
        snapshotIdToEdit,
        [this] { snapshotEditorDialog.reset(); });
}

void MainComponent::openManageSnapshotsDialog() {
    if (manageSnapshotsDialog != nullptr) {
        manageSnapshotsDialog->toFront(true);
        return;
    }

    manageSnapshotsDialog = std::make_unique<ManageSnapshotsDialog>(
        audioEngine,
        sessionManager,
        midiController,
        [this](uint64_t grpId) { openGroupEditor(grpId); },
        [this](uint64_t grpId) { openQuickGroupSnapshot(grpId); },
        [this](uint64_t snapId) { openSnapshotEditor(snapId); },
        [this] { manageSnapshotsDialog.reset(); });
}

void MainComponent::openSetListDialog() {
    if (setListDialog != nullptr) {
        setListDialog->toFront(true);
        return;
    }

    setListDialog = std::make_unique<SetListDialog>(
        sessionManager,
        midiController,
        [this] { setListDialog.reset(); });
}

void MainComponent::paint(juce::Graphics& g) {
    g.fillAll(theme::bgMain);
}

void MainComponent::resized() {
    auto area = getLocalBounds();
    topBar.setBounds(area.removeFromTop(46));
    channelRack.setBounds(area);
}

} // namespace plugit
