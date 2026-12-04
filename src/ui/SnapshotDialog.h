#pragma once

#include "LookAndFeel.h"
#include "../engine/AudioEngine.h"
#include "../midi/MidiController.h"
#include "../session/SessionManager.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <set>
#include <vector>

namespace plugit {

/**
 * Dialog for creating or editing either a Standalone Scoped Snapshot or a
 * Snapshot Group's reusable scope. When MIDI is enabled in Settings, standalone
 * snapshots can also learn/assign a MIDI note trigger.
 */
class SnapshotEditorDialog final : public juce::DocumentWindow {
public:
    enum class EditorMode {
        StandaloneSnapshot = 0,
        SnapshotGroup
    };

    SnapshotEditorDialog(AudioEngine& engine,
                         SessionManager& session,
                         MidiController& midi,
                         EditorMode mode,
                         uint64_t existingId,
                         std::function<void()> onClose);

    void closeButtonPressed() override;

private:
    class Content;
    std::function<void()> closeCallback;
};

/**
 * Lightweight dialog to quickly capture a named snapshot under an existing
 * Snapshot Group, with optional "Assign MIDI Note" when MIDI is enabled.
 */
class QuickGroupSnapshotDialog final : public juce::DocumentWindow {
public:
    QuickGroupSnapshotDialog(SessionManager& session,
                             MidiController& midi,
                             uint64_t groupId,
                             std::function<void()> onClose);

    void closeButtonPressed() override;

private:
    class Content;
    std::function<void()> closeCallback;
};

/**
 * Hierarchical organizer window for Snapshot Groups, grouped snapshots, and
 * standalone snapshots.
 */
class ManageSnapshotsDialog final : public juce::DocumentWindow {
public:
    ManageSnapshotsDialog(AudioEngine& engine,
                          SessionManager& session,
                          MidiController& midi,
                          std::function<void(uint64_t groupIdToEdit)> onEditGroup,
                          std::function<void(uint64_t groupIdForCapture)> onQuickCaptureInGroup,
                          std::function<void(uint64_t snapshotIdToEdit)> onEditStandaloneSnapshot,
                          std::function<void()> onClose);

    void closeButtonPressed() override;

private:
    class Content;
    std::function<void()> closeCallback;
};

} // namespace plugit
