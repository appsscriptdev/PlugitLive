#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

namespace plugit {

/**
 * Direct CoreAudio HAL driver with zero-FIFO Private Aggregate Device support
 * and live HAL + ADC/DAC round-trip latency telemetry for Apple Silicon.
 */
class CoreAudioHalDriver {
public:
    using AudioCallbackFn = void (*)(void* ctx,
                                     const float* const* inputChannelData,
                                     int numInputChannels,
                                     float* const* outputChannelData,
                                     int numOutputChannels,
                                     int numSamples) noexcept;

    struct DeviceInfo {
        uint32_t deviceId = 0;
        juce::String name;
        juce::String uid;
        int numInputChannels = 0;
        int numOutputChannels = 0;
    };

    struct Config {
        juce::String inputDeviceName;
        juce::String outputDeviceName;
        double sampleRate = 48000.0;
        int bufferSize = 64;
    };

    struct LatencyMetrics {
        double sampleRate = 48000.0;
        int bufferSize = 64;
        int halDeltaSamples = 0;
        int inputDriverSamples = 0;
        int outputDriverSamples = 0;
        int totalHardwareRttSamples = 0;
        bool isPrivateAggregate = false;
    };

    CoreAudioHalDriver();
    ~CoreAudioHalDriver();

    CoreAudioHalDriver(const CoreAudioHalDriver&) = delete;
    CoreAudioHalDriver& operator=(const CoreAudioHalDriver&) = delete;

    void refreshDeviceList();

    juce::StringArray getAvailableInputDevices() const;
    juce::StringArray getAvailableOutputDevices() const;
    juce::String getDefaultInputDeviceName() const;
    juce::String getDefaultOutputDeviceName() const;

    juce::Array<double> getAvailableSampleRates() const;
    juce::Array<int> getAvailableBufferSizes() const;
    juce::StringArray getInputChannelNames() const;
    juce::StringArray getOutputChannelNames() const;

    juce::String open(const Config& cfg, AudioCallbackFn cb, void* cbCtx);
    void close();

    bool isRunning() const noexcept { return running.load(std::memory_order_acquire); }
    Config getActiveConfig() const;
    LatencyMetrics getLatencyMetrics() const noexcept;
    uint32_t consumeHalOverloads() noexcept { return halOverloads.exchange(0, std::memory_order_relaxed); }

    /** Returns retained os_workgroup_t (as void*) for active HAL device, or nullptr. */
    void* copyActiveWorkgroup() const;

    std::function<void()> onDeviceListChanged;

private:
    struct Impl;
    Impl* impl = nullptr;
    std::shared_ptr<std::atomic<bool>> aliveFlag = std::make_shared<std::atomic<bool>>(true);

    std::vector<DeviceInfo> inputDevices;
    std::vector<DeviceInfo> outputDevices;

    Config activeConfig;
    juce::Array<double> supportedSampleRates;
    juce::Array<int> supportedBufferSizes;
    juce::StringArray inputChannelNames;
    juce::StringArray outputChannelNames;

    int numInChannels = 0;
    int numOutChannels = 0;
    int maxScratchFrames = 4096;

    std::vector<float> inStorage;
    std::vector<float> outStorage;
    std::vector<float*> inPtrs;
    std::vector<float*> outPtrs;

    AudioCallbackFn callbackFn = nullptr;
    void* callbackCtx = nullptr;

    std::atomic<bool> running{false};
    std::atomic<int> measuredHalDeltaSamples{0};
    std::atomic<int> inputDriverLatencySamples{0};
    std::atomic<int> outputDriverLatencySamples{0};
    std::atomic<bool> activeIsAggregate{false};
    std::atomic<uint32_t> halOverloads{0};

    void handleHardwareDevicesChanged();
};

} // namespace plugit
