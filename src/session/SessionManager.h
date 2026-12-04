#pragma once

#include "../engine/AudioEngine.h"
#include "../midi/MidiController.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include <cstdint>
#include <functional>
#include <map>
#include <vector>

namespace plugit {

struct SnapshotParameterEntry {
    int parameterIndex = -1;
    juce::String paramId;
    juce::String paramName;
    float normalizedValue = 0.0f;
    juce::String displayValue;
};

enum class SlotSnapshotMode {
    None = 0,
    FullState,
    SelectedParams
};

struct SnapshotSlotScope {
    uint64_t channelId = 0;
    int channelIndex = -1;
    uint64_t slotId = 0;
    int slotIndex = -1;
    juce::String pluginName;
    juce::String pluginUid;
    SlotSnapshotMode mode = SlotSnapshotMode::None;
    bool includeBypass = false;
    bool bypassed = false;
    juce::MemoryBlock fullStateBlob;
    std::vector<SnapshotParameterEntry> parameters;
};

struct SnapshotChannelMixScope {
    uint64_t channelId = 0;
    int channelIndex = -1;
    bool includeGain = false;
    float gainLinear = 1.0f;
    bool includeMute = false;
    bool muted = false;
};

struct SessionSnapshot {
    uint64_t snapshotId = 0;
    uint64_t groupId = 0; // 0 = standalone / ungrouped snapshot
    juce::String name;
    MidiNoteBinding midiBinding;
    std::vector<SnapshotChannelMixScope> channelMixScopes;
    std::vector<SnapshotSlotScope> slotScopes;
};

struct SnapshotChannelMixSpec {
    uint64_t channelId = 0;
    bool includeGain = false;
    bool includeMute = false;
};

struct SnapshotSlotSpec {
    uint64_t channelId = 0;
    uint64_t slotId = 0;
    SlotSnapshotMode mode = SlotSnapshotMode::None;
    bool includeBypass = false;
    std::vector<int> parameterIndices;
};

struct SnapshotScopeSpec {
    std::vector<SnapshotChannelMixSpec> channelMixSpecs;
    std::vector<SnapshotSlotSpec> slotSpecs;
};

/**
 * A Snapshot Group defines a reusable scope (e.g. "Keys" -> Waves Tune Key/Scale)
 * and holds child snapshots ("G Major", "C Major", ...) where only one snapshot in
 * the group is active at a time, while multiple groups can stay live simultaneously.
 */
struct SnapshotGroup {
    uint64_t groupId = 0;
    juce::String name;
    SnapshotScopeSpec scope;
    uint64_t activeSnapshotId = 0;
};

/**
 * A Set List Cue recalls one selected snapshot per Snapshot Group (optional)
 * plus any selected standalone snapshots, triggered manually, via hotkey, or via MIDI.
 */
struct SetListCue {
    uint64_t cueId = 0;
    juce::String name;
    std::map<uint64_t, uint64_t> groupSnapshotChoices; // groupId -> snapshotId
    std::vector<uint64_t> standaloneSnapshotIds;
    juce::String hotkeyDescription;
    MidiNoteBinding midiBinding;
};

/**
 * Manages PlugitLive sessions (.plugitlive XML), periodic/on-close auto-save,
 * standalone scoped snapshots, and mutually-exclusive Snapshot Groups.
 */
class SessionManager final : public juce::ChangeBroadcaster,
                             private juce::ChangeListener,
                             private juce::Timer {
public:
    using PluginFactoryFn = std::function<std::shared_ptr<juce::AudioPluginInstance>(const juce::PluginDescription&)>;

    explicit SessionManager(AudioEngine& engine);
    ~SessionManager() override;

    // -------------------------------------------------------------------------
    // Parameter Inspection & Standalone Scoped Snapshots
    // -------------------------------------------------------------------------
    static std::vector<SnapshotParameterEntry> inspectPluginParameters(juce::AudioProcessor& proc);

    /** Returns a scope spec covering every loaded plugin (FullState + Bypass) and channel Gain/Mute. */
    SnapshotScopeSpec buildFullSessionScope() const;

    /** Reconstructs a SnapshotScopeSpec from an existing snapshot for editing or re-capture. */
    SnapshotScopeSpec scopeFromSnapshot(uint64_t snapshotId) const;

    uint64_t captureSnapshot(const juce::String& name, const SnapshotScopeSpec& scope);
    bool updateSnapshot(uint64_t snapshotId,
                        const SnapshotScopeSpec* newScope = nullptr,
                        const juce::String* newName = nullptr);
    bool renameSnapshot(uint64_t snapshotId, const juce::String& newName);
    bool setSnapshotMidiBinding(uint64_t snapshotId, const MidiNoteBinding& binding);
    bool deleteSnapshot(uint64_t snapshotId);
    bool recallSnapshot(uint64_t snapshotId);

    std::vector<SessionSnapshot> getSnapshots() const { return snapshots; }
    std::vector<SessionSnapshot> getSnapshotsInGroup(uint64_t groupId) const;
    const SessionSnapshot* findSnapshot(uint64_t snapshotId) const;

    /** Active standalone (ungrouped) snapshot ID, or 0 if none. */
    uint64_t getActiveSnapshotId() const noexcept { return activeSnapshotId; }
    /** Most recently recalled/captured snapshot ID across groups or standalone. */
    uint64_t getLastRecalledSnapshotId() const noexcept { return lastRecalledSnapshotId; }

    // -------------------------------------------------------------------------
    // Snapshot Groups (Mutually Exclusive Per Group, Multiple Groups Live)
    // -------------------------------------------------------------------------
    uint64_t createSnapshotGroup(const juce::String& name, const SnapshotScopeSpec& scope);
    bool updateSnapshotGroup(uint64_t groupId,
                             const SnapshotScopeSpec* newScope = nullptr,
                             const juce::String* newName = nullptr);
    bool renameSnapshotGroup(uint64_t groupId, const juce::String& newName);
    bool deleteSnapshotGroup(uint64_t groupId, bool deleteChildSnapshots = true);
    uint64_t captureSnapshotInGroup(uint64_t groupId, const juce::String& name);

    std::vector<SnapshotGroup> getSnapshotGroups() const { return snapshotGroups; }
    const SnapshotGroup* findSnapshotGroup(uint64_t groupId) const;
    uint64_t getActiveSnapshotInGroup(uint64_t groupId) const;

    // -------------------------------------------------------------------------
    // Set List Cues & Triggers (Hotkey / MIDI)
    // -------------------------------------------------------------------------
    uint64_t addCue(const SetListCue& cueSpec);
    bool updateCue(uint64_t cueId, const SetListCue& updated);
    bool deleteCue(uint64_t cueId);
    bool moveCue(int fromIndex, int toIndex);
    bool fireCue(uint64_t cueId);
    bool fireNextCue();
    bool firePreviousCue();

    std::vector<SetListCue> getSetListCues() const { return setListCues; }
    const SetListCue* findCue(uint64_t cueId) const;
    uint64_t getActiveCueId() const noexcept { return activeCueId; }

    bool handleMidiNoteOn(int channel, int noteNumber);
    bool handleHotkey(const juce::KeyPress& key);

    // -------------------------------------------------------------------------
    // Session Lifecycle (New / Save / Load / Auto-Save)
    // -------------------------------------------------------------------------
    void newSession();
    bool saveSessionToFile(const juce::File& file, bool updateCurrentFile = true);
    bool loadSessionFromFile(const juce::File& file,
                             bool isAutoSaveRestore = false,
                             std::function<void(bool success)> onComplete = nullptr);

    std::unique_ptr<juce::XmlElement> serializeSessionToXml() const;
    bool deserializeSessionFromXml(const juce::XmlElement& xml,
                                   bool isAutoSaveRestore = false,
                                   PluginFactoryFn syncFactory = nullptr,
                                   std::function<void(bool success)> onComplete = nullptr);

    void setAutoSaveFile(const juce::File& file);
    juce::File getAutoSaveFile() const;
    bool hasAutoSaveFile() const;
    bool autoSaveNow();
    bool restoreAutoSave(std::function<void(bool success)> onComplete = nullptr);

    void startPeriodicAutoSave(int intervalMs = 30000);
    void stopPeriodicAutoSave();

    juce::File getCurrentSessionFile() const { return currentSessionFile; }
    juce::String getSessionDisplayName() const;
    bool isDirty() const noexcept { return dirty; }
    void markDirty();

private:
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void timerCallback() override;

    SessionSnapshot buildSnapshotFromScope(uint64_t id,
                                           uint64_t groupId,
                                           const juce::String& name,
                                           const SnapshotScopeSpec& scope) const;

    static juce::String modeToString(SlotSnapshotMode m);
    static SlotSnapshotMode stringToMode(const juce::String& s);

    AudioEngine& engine;
    std::vector<SnapshotGroup> snapshotGroups;
    std::vector<SessionSnapshot> snapshots;
    std::vector<SetListCue> setListCues;
    uint64_t nextGroupId = 1;
    uint64_t nextSnapshotId = 1;
    uint64_t nextCueId = 1;
    uint64_t activeSnapshotId = 0;       // active standalone snapshot
    uint64_t lastRecalledSnapshotId = 0; // last recalled across all groups & standalone
    uint64_t activeCueId = 0;

    juce::File currentSessionFile;
    juce::File autoSaveFileOverride;
    bool dirty = false;
    bool suppressEngineDirty = false;
    std::shared_ptr<std::atomic<bool>> aliveFlag = std::make_shared<std::atomic<bool>>(true);
};

} // namespace plugit
