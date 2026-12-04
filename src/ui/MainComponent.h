#pragma once

#include "ChannelRackComponent.h"
#include "LookAndFeel.h"
#include "PluginWindow.h"
#include "SetListDialog.h"
#include "SettingsDialog.h"
#include "SnapshotDialog.h"
#include "TopBarComponent.h"
#include "../engine/AudioEngine.h"
#include "../midi/MidiController.h"
#include "../plugins/PluginCacheManager.h"
#include "../session/SessionManager.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <map>
#include <memory>

namespace plugit {

class MainComponent final : public juce::Component,
                            public juce::MenuBarModel,
                            private juce::ChangeListener {
public:
    MainComponent();
    ~MainComponent() override;

    void prepareForQuit();

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

    // MenuBarModel (macOS main menu bar)
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex(int topLevelMenuIndex, const juce::String& menuName) override;
    void menuItemSelected(int menuItemID, int topLevelMenuIndex) override;

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void parentHierarchyChanged() override;

    void openPluginEditor(uint64_t channelId,
                          uint64_t slotId,
                          juce::AudioPluginInstance* instance,
                          const juce::String& title);
    void closePluginEditor(uint64_t channelId, uint64_t slotId);
    void openSettingsDialog();
    void openGroupEditor(uint64_t groupIdToEdit);
    void openQuickGroupSnapshot(uint64_t groupId);
    void openSnapshotEditor(uint64_t snapshotIdToEdit);
    void openManageSnapshotsDialog();
    void openSetListDialog();

    void handleNewSession();
    void handleOpenSession();
    void handleSaveSession();
    void handleSaveSessionAs();
    void updateWindowTitle();

    StudioLookAndFeel lookAndFeel;
    AudioEngine audioEngine;
    PluginCacheManager pluginCache;
    MidiController midiController;
    SessionManager sessionManager;

    TopBarComponent topBar;
    ChannelRackComponent channelRack;

    std::unique_ptr<SettingsDialog> settingsDialog;
    std::unique_ptr<SnapshotEditorDialog> snapshotEditorDialog;
    std::unique_ptr<QuickGroupSnapshotDialog> quickGroupSnapshotDialog;
    std::unique_ptr<ManageSnapshotsDialog> manageSnapshotsDialog;
    std::unique_ptr<SetListDialog> setListDialog;
    std::unique_ptr<juce::FileChooser> activeFileChooser;
    std::map<std::pair<uint64_t, uint64_t>, std::unique_ptr<PluginWindow>> pluginWindows;

    bool preparedForQuit = false;
};

} // namespace plugit
