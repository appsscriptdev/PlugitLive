#pragma once

#include "LookAndFeel.h"
#include "../engine/AudioEngine.h"
#include "../session/SessionManager.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <set>
#include <vector>

namespace plugit {

/**
 * Dialog for creating or editing a scoped snapshot: lets the user pick exact
 * channels (Gain/Mute), plugins (Full State vs Selected Parameters), and
 * individual searchable parameters (e.g. Waves Tune Key/Scale).
 */
class SnapshotEditorDialog final : public juce::DocumentWindow {
public:
    SnapshotEditorDialog(AudioEngine& engine,
                         SessionManager& session,
                         uint64_t existingSnapshotId,
                         std::function<void()> onClose);

    void closeButtonPressed() override;

private:
    class Content;
    std::function<void()> closeCallback;
};

/**
 * Snapshot organizer window for recalling, re-capturing, scoping, renaming,
 * and deleting snapshots within the active session.
 */
class ManageSnapshotsDialog final : public juce::DocumentWindow {
public:
    ManageSnapshotsDialog(AudioEngine& engine,
                          SessionManager& session,
                          std::function<void(uint64_t snapshotIdToEdit)> onEditScope,
                          std::function<void()> onClose);

    void closeButtonPressed() override;

private:
    class Content;
    std::function<void()> closeCallback;
};

} // namespace plugit
