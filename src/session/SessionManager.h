#pragma once

#include "../engine/AudioEngine.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include <cstdint>
#include <functional>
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
    juce::String name;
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
 * Manages PlugitLive sessions (.plugitlive XML), periodic/on-close auto-save,
 * and scoped snapshots that can target specific plugins or individual parameters.
 */
class SessionManager final : public juce::ChangeBroadcaster,
                             private juce::ChangeListener,
                             private juce::Timer {
public:
    using PluginFactoryFn = std::function<std::shared_ptr<juce::AudioPluginInstance>(const juce::PluginDescription&)>;

    explicit SessionManager(AudioEngine& engine);
    ~SessionManager() override;

    // -------------------------------------------------------------------------
    // Parameter Inspection & Scoped Snapshots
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
    bool deleteSnapshot(uint64_t snapshotId);
    bool recallSnapshot(uint64_t snapshotId);

    std::vector<SessionSnapshot> getSnapshots() const { return snapshots; }
    const SessionSnapshot* findSnapshot(uint64_t snapshotId) const;
    uint64_t getActiveSnapshotId() const noexcept { return activeSnapshotId; }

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
                                           const juce::String& name,
                                           const SnapshotScopeSpec& scope) const;

    static juce::String modeToString(SlotSnapshotMode m);
    static SlotSnapshotMode stringToMode(const juce::String& s);

    AudioEngine& engine;
    std::vector<SessionSnapshot> snapshots;
    uint64_t nextSnapshotId = 1;
    uint64_t activeSnapshotId = 0;

    juce::File currentSessionFile;
    juce::File autoSaveFileOverride;
    bool dirty = false;
    bool suppressEngineDirty = false;
    std::shared_ptr<std::atomic<bool>> aliveFlag = std::make_shared<std::atomic<bool>>(true);
};

} // namespace plugit
