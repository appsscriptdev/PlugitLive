#pragma once

#include "ChannelRouting.h"
#include "CoreAudioHalDriver.h"
#include "LatencyDelayLine.h"
#include "MasterPlayHead.h"
#include "RealtimeThreadPool.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace plugit {

class AudioEngine final : public juce::ChangeBroadcaster,
                          private juce::AsyncUpdater,
                          private juce::Timer {
public:
    struct PluginSlotModel {
        uint64_t slotId = 0;
        juce::PluginDescription description;
        std::shared_ptr<juce::AudioPluginInstance> instance;
        std::atomic<bool> bypassed{false};
        int reportedLatencySamples = 0;
        juce::AudioBuffer<float> scratchBuffer;
        juce::MidiBuffer emptyMidi;

        struct Listener;
        std::unique_ptr<Listener> listener;
    };

    struct ChannelModel {
        uint64_t channelId = 0;
        juce::String name;
        ChannelRouting inputRouting;
        ChannelRouting outputRouting;
        std::atomic<float> gainLinear{1.0f};
        std::atomic<bool> muted{false};
        std::atomic<float> peakL{0.0f};
        std::atomic<float> peakR{0.0f};
        std::atomic<int> chainLatencySamples{0};
        std::atomic<int> compensationDelaySamples{0};
        std::vector<std::shared_ptr<PluginSlotModel>> slots;
        LatencyDelayLine delayLine;
        juce::AudioBuffer<float> workBuffer;
    };

    struct SlotInfo {
        uint64_t slotId = 0;
        bool hasPlugin = false;
        juce::PluginDescription description;
        bool bypassed = false;
        int latencySamples = 0;
        juce::AudioPluginInstance* instancePtr = nullptr;
    };

    struct ChannelInfo {
        uint64_t channelId = 0;
        juce::String name;
        ChannelRouting inputRouting;
        ChannelRouting outputRouting;
        float gainLinear = 1.0f;
        bool muted = false;
        int chainLatencySamples = 0;
        int compensationDelaySamples = 0;
        std::vector<SlotInfo> slots;
    };

    struct AudioDeviceSettings {
        juce::String inputDeviceName;
        juce::String outputDeviceName;
        double sampleRate = 48000.0;
        int bufferSize = 64;
    };

    struct LatencyMetrics {
        double sampleRate = 48000.0;
        int bufferSize = 64;
        int halDeltaSamples = 0;
        int hardwareDriverSamples = 0;
        int pdcSamples = 0;
        int totalRoundTripSamples = 0;
        bool isPrivateAggregate = false;
    };

    AudioEngine();
    ~AudioEngine() override;

    // -------------------------------------------------------------------------
    // Audio Device Management (Message Thread)
    // -------------------------------------------------------------------------
    juce::String initializeAudio();
    void shutdownAudio();

    juce::String applyAudioSettings(const AudioDeviceSettings& settings);
    AudioDeviceSettings getCurrentAudioSettings() const;

    juce::StringArray getAvailableInputDevices() const;
    juce::StringArray getAvailableOutputDevices() const;
    juce::Array<double> getAvailableSampleRates() const;
    juce::Array<int> getAvailableBufferSizes() const;
    juce::StringArray getInputChannelNames() const;
    juce::StringArray getOutputChannelNames() const;

    bool isAudioRunning() const noexcept { return audioRunning.load(std::memory_order_acquire); }
    juce::String getLastAudioError() const { return lastAudioError; }

    juce::AudioPluginFormatManager& getFormatManager() { return formatManager; }
    MasterPlayHead& getPlayHead() { return masterPlayHead; }

    // -------------------------------------------------------------------------
    // Channel & Slot Management (Message Thread)
    // -------------------------------------------------------------------------
    uint64_t addChannel(const juce::String& name = {}, int initialSlots = 4);
    uint64_t addChannelWithId(uint64_t forcedChannelId,
                              const juce::String& name,
                              const std::vector<uint64_t>& forcedSlotIds);
    void clearAllChannels();
    bool removeChannel(uint64_t channelId);
    bool moveChannel(int fromIndex, int toIndex);
    void renameChannel(uint64_t channelId, const juce::String& newName);

    void setChannelInputRouting(uint64_t channelId, const ChannelRouting& routing);
    void setChannelOutputRouting(uint64_t channelId, const ChannelRouting& routing);
    void setChannelGain(uint64_t channelId, float gainLinear);
    void setChannelMuted(uint64_t channelId, bool muted);

    uint64_t addSlot(uint64_t channelId);
    bool removeSlot(uint64_t channelId, uint64_t slotId);

    void loadPluginAsync(uint64_t channelId,
                         uint64_t slotId,
                         const juce::PluginDescription& description,
                         std::function<void(bool success, const juce::String& error)> completion = nullptr);

    void loadPluginAsyncWithState(uint64_t channelId,
                                  uint64_t slotId,
                                  const juce::PluginDescription& description,
                                  juce::MemoryBlock stateBlob,
                                  bool bypassed,
                                  std::function<void(bool success, const juce::String& error)> completion = nullptr);

    bool loadPluginInstance(uint64_t channelId,
                            uint64_t slotId,
                            std::shared_ptr<juce::AudioPluginInstance> instance,
                            const juce::PluginDescription& description = {},
                            const juce::MemoryBlock* initialState = nullptr,
                            bool initialBypassed = false);

    void unloadPlugin(uint64_t channelId, uint64_t slotId);
    void setSlotBypassed(uint64_t channelId, uint64_t slotId, bool bypassed);

    juce::AudioPluginInstance* getPluginInstance(uint64_t channelId, uint64_t slotId) const;
    bool getSlotState(uint64_t channelId, uint64_t slotId, juce::MemoryBlock& outBlob) const;
    bool getSlotBypassed(uint64_t channelId, uint64_t slotId) const;

    std::function<void(uint64_t channelId, uint64_t slotId)> onBeforeUnloadSlot;

    std::vector<ChannelInfo> getChannelsSnapshot() const;
    int getChannelCount() const noexcept { return static_cast<int>(channels.size()); }

    std::pair<float, float> consumeChannelPeaks(uint64_t channelId) const noexcept;
    std::pair<int, int> getChannelLatencyPair(uint64_t channelId) const noexcept;

    void rebuildRenderGraph();

    // -------------------------------------------------------------------------
    // Real-Time Metrics & Engine Options
    // -------------------------------------------------------------------------
    float getCpuLoad() const noexcept { return cpuLoadSmoothed.load(std::memory_order_relaxed); }
    float getCpuLoadPeak() const noexcept { return cpuLoadPeak.load(std::memory_order_relaxed); }
    uint32_t getXRunCount() const noexcept { return xrunCount.load(std::memory_order_relaxed); }
    void resetXRunCount() noexcept;

    int getGlobalMaxLatencySamples() const noexcept {
        return globalMaxLatencySamples.load(std::memory_order_relaxed);
    }

    LatencyMetrics getLatencyMetrics() const noexcept;

    double getSampleRate() const noexcept { return currentSampleRate.load(std::memory_order_relaxed); }
    int getBufferSize() const noexcept { return currentBufferSize.load(std::memory_order_relaxed); }

    void setParallelProcessingEnabled(bool enabled) noexcept;
    bool isParallelProcessingEnabled() const noexcept {
        return parallelProcessingEnabled.load(std::memory_order_relaxed);
    }

    void setLowLatencySpinEnabled(bool enabled) noexcept;
    bool isLowLatencySpinEnabled() const noexcept {
        return threadPool.isLowLatencySpinEnabled();
    }

    void setBpm(double bpm) noexcept;
    double getBpm() const noexcept;

    // -------------------------------------------------------------------------
    // Offline / Deterministic Processing Entrypoint (used by unit tests)
    // -------------------------------------------------------------------------
    void prepareForDirectProcessing(double sampleRate, int blockSize, int workerCount = 2);
    void processAudioBlock(const float* const* inputChannelData,
                           int numInputChannels,
                           float* const* outputChannelData,
                           int numOutputChannels,
                           int numSamples) noexcept;

private:
    struct CompiledSlot {
        PluginSlotModel* model = nullptr;
        juce::AudioPluginInstance* instance = nullptr;
        std::atomic<bool>* bypassed = nullptr;
        juce::AudioBuffer<float>* scratchBuffer = nullptr;
        juce::MidiBuffer* emptyMidi = nullptr;
        int scratchChannels = 2;
        int totalIn = 2;
        int totalOut = 2;
    };

    struct CompiledChannel {
        ChannelModel* model = nullptr;
        ChannelRouting inputRouting;
        ChannelRouting outputRouting;
        std::atomic<float>* gainLinear = nullptr;
        std::atomic<bool>* muted = nullptr;
        std::atomic<float>* peakL = nullptr;
        std::atomic<float>* peakR = nullptr;
        LatencyDelayLine* delayLine = nullptr;
        juce::AudioBuffer<float>* workBuffer = nullptr;
        int compensationDelaySamples = 0;
        std::vector<CompiledSlot> slots;
    };

    struct RenderGraph {
        std::vector<CompiledChannel> channels;
        std::vector<std::shared_ptr<ChannelModel>> keepAliveChannels;
        std::vector<std::shared_ptr<PluginSlotModel>> keepAliveSlots;
    };

    struct RetiredGraph {
        RenderGraph* graph = nullptr;
        uint64_t retiredAtEpoch = 0;
    };

    struct ParallelDispatchContext {
        RenderGraph* graph = nullptr;
        const float* const* inputChannelData = nullptr;
        int numInputChannels = 0;
        int numSamples = 0;
    };

    static void halCallbackThunk(void* ctx,
                                 const float* const* inputChannelData,
                                 int numInputChannels,
                                 float* const* outputChannelData,
                                 int numOutputChannels,
                                 int numSamples) noexcept;
    void handleHalAudioCallback(const float* const* inputChannelData,
                                int numInputChannels,
                                float* const* outputChannelData,
                                int numOutputChannels,
                                int numSamples) noexcept;

    static void processChannelTask(void* rawCtx, int channelIndex) noexcept;
    static void processSingleChannel(CompiledChannel& ch,
                                     const float* const* inputChannelData,
                                     int numInputChannels,
                                     int numSamples) noexcept;

    void handleAsyncUpdate() override;
    void timerCallback() override;

    void prepareChannelResources(ChannelModel& ch, double sampleRate, int exactBlockSize);
    void prepareSlotResources(PluginSlotModel& slot, double sampleRate, int exactBlockSize);
    void reclaimRetiredGraphs(bool forceAll);
    ChannelModel* findChannel(uint64_t channelId) const;
    PluginSlotModel* findSlot(ChannelModel& ch, uint64_t slotId) const;

    static juce::File getAudioSettingsFile();
    void saveAudioSettingsToDisk(const AudioDeviceSettings& settings) const;
    AudioDeviceSettings loadAudioSettingsFromDisk() const;

    CoreAudioHalDriver halDriver;
    juce::AudioPluginFormatManager formatManager;
    MasterPlayHead masterPlayHead;
    RealtimeThreadPool threadPool;

    std::vector<std::shared_ptr<ChannelModel>> channels;
    uint64_t nextId = 1;

    std::atomic<RenderGraph*> activeGraph{nullptr};
    std::atomic<uint64_t> audioEpoch{0};
    std::vector<RetiredGraph> retiredGraphs;

    std::atomic<double> currentSampleRate{48000.0};
    std::atomic<int> currentBufferSize{64};
    std::atomic<bool> audioRunning{false};
    std::atomic<bool> latencyDirty{false};
    std::atomic<bool> parallelProcessingEnabled{true};

    std::atomic<float> cpuLoadSmoothed{0.0f};
    std::atomic<float> cpuLoadPeak{0.0f};
    std::atomic<uint32_t> xrunCount{0};
    std::atomic<int> globalMaxLatencySamples{0};

    double machTimeToSeconds = 0.0;
    juce::String lastAudioError;
    AudioDeviceSettings desiredSettings;
    bool settingsPersistenceEnabled = false;

    std::shared_ptr<std::atomic<bool>> aliveFlag = std::make_shared<std::atomic<bool>>(true);
};

} // namespace plugit
