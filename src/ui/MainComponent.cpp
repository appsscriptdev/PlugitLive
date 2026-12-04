#include "MainComponent.h"

namespace plugit {

namespace {
constexpr int kMenuNewSession = 101;
constexpr int kMenuOpenSession = 102;
constexpr int kMenuSaveSession = 103;
constexpr int kMenuSaveSessionAs = 104;
constexpr int kMenuSettings = 105;

constexpr int kMenuSaveSnapshot = 201;
constexpr int kMenuUpdateSnapshot = 202;
constexpr int kMenuManageSnapshots = 203;
constexpr int kMenuSnapshotBase = 2000;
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

    audioEngine.addChangeListener(this);
    sessionManager.addChangeListener(this);

    topBar.onAddChannel = [this] {
        const auto chId = audioEngine.addChannel({}, 4);
        audioEngine.setChannelOutputRouting(chId, {RoutingMode::Stereo, 0, 1});
    };
    topBar.onOpenSettings = [this] { openSettingsDialog(); };
    topBar.onOpenSnapshotEditor = [this](uint64_t id) { openSnapshotEditor(id); };
    topBar.onManageSnapshots = [this] { openManageSnapshotsDialog(); };

    channelRack.onOpenPluginEditor = [this](uint64_t chId, uint64_t sId, juce::AudioPluginInstance* inst, const juce::String& title) {
        openPluginEditor(chId, sId, inst, title);
    };

    addAndMakeVisible(topBar);
    addAndMakeVisible(channelRack);

    // Initialize CoreAudio backend
    audioEngine.initializeAudio();

    // Restore previous auto-saved session if present, else seed default 2-channel rack
    if (sessionManager.hasAutoSaveFile()) {
        if (!sessionManager.restoreAutoSave())
            sessionManager.newSession();
    } else {
        sessionManager.newSession();
    }

    // Periodic auto-save every 30 seconds
    sessionManager.startPeriodicAutoSave(30000);

    // Load cached AU/VST3 plugins; scan out-of-process if empty
    pluginCache.loadCacheFromDisk();
    if (pluginCache.getCachedPluginsSnapshot().isEmpty()) {
        pluginCache.startScanAsync(false);
    }

    channelRack.rebuildFromEngine();
    setSize(1160, 640);

    juce::MenuBarModel::setMacMainMenu(this);
}

MainComponent::~MainComponent() {
    prepareForQuit();
    juce::MenuBarModel::setMacMainMenu(nullptr);
    audioEngine.removeChangeListener(this);
    sessionManager.removeChangeListener(this);
    pluginWindows.clear();
    snapshotEditorDialog.reset();
    manageSnapshotsDialog.reset();
    settingsDialog.reset();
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
    return {"File", "Snapshots"};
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
        const uint64_t activeId = sessionManager.getActiveSnapshotId();
        menu.addItem(kMenuSaveSnapshot, "Save Scoped Snapshot...\tCmd+K");
        menu.addItem(kMenuUpdateSnapshot, "Update Active Snapshot\tShift+Cmd+K", activeId > 0, false);
        menu.addItem(kMenuManageSnapshots, "Manage Snapshots...");

        const auto snaps = sessionManager.getSnapshots();
        if (!snaps.empty()) {
            menu.addSeparator();
            for (size_t i = 0; i < snaps.size(); ++i) {
                const bool isActive = (snaps[i].snapshotId == activeId);
                const juce::String shortcut = i < 9 ? ("\tCmd+" + juce::String(i + 1)) : juce::String();
                menu.addItem(kMenuSnapshotBase + static_cast<int>(i),
                             snaps[i].name + shortcut,
                             true,
                             isActive);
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
    } else if (menuItemID == kMenuSaveSnapshot) {
        openSnapshotEditor(0);
    } else if (menuItemID == kMenuUpdateSnapshot) {
        const auto activeId = sessionManager.getActiveSnapshotId();
        if (activeId > 0)
            sessionManager.updateSnapshot(activeId);
    } else if (menuItemID == kMenuManageSnapshots) {
        openManageSnapshotsDialog();
    } else if (menuItemID >= kMenuSnapshotBase) {
        const auto snaps = sessionManager.getSnapshots();
        const size_t idx = static_cast<size_t>(menuItemID - kMenuSnapshotBase);
        if (idx < snaps.size())
            sessionManager.recallSnapshot(snaps[idx].snapshotId);
    }
}

bool MainComponent::keyPressed(const juce::KeyPress& key) {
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
    if (ch == 'k') {
        if (mods.isShiftDown()) {
            const auto activeId = sessionManager.getActiveSnapshotId();
            if (activeId > 0)
                sessionManager.updateSnapshot(activeId);
        } else {
            openSnapshotEditor(0);
        }
        return true;
    }
    if (ch >= '1' && ch <= '9' && !mods.isShiftDown()) {
        const size_t idx = static_cast<size_t>(ch - '1');
        const auto snaps = sessionManager.getSnapshots();
        if (idx < snaps.size()) {
            sessionManager.recallSnapshot(snaps[idx].snapshotId);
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

    settingsDialog = std::make_unique<SettingsDialog>(audioEngine, pluginCache, [this] {
        settingsDialog.reset();
    });
}

void MainComponent::openSnapshotEditor(uint64_t snapshotIdToEdit) {
    snapshotEditorDialog.reset();
    snapshotEditorDialog = std::make_unique<SnapshotEditorDialog>(
        audioEngine,
        sessionManager,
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
        [this](uint64_t idToEdit) { openSnapshotEditor(idToEdit); },
        [this] { manageSnapshotsDialog.reset(); });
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
