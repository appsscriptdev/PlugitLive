#include "CoreAudioHalDriver.h"

#import <Foundation/Foundation.h>
#include <CoreAudio/CoreAudio.h>
#include <os/workgroup.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace plugit {

namespace {

juce::String getAudioStringProperty(AudioObjectID obj,
                                    AudioObjectPropertySelector sel,
                                    AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal,
                                    AudioObjectPropertyElement elem = kAudioObjectPropertyElementMain) {
    CFStringRef cfStr = nullptr;
    UInt32 size = sizeof(cfStr);
    AudioObjectPropertyAddress addr{sel, scope, elem};
    if (AudioObjectGetPropertyData(obj, &addr, 0, nullptr, &size, &cfStr) == noErr && cfStr != nullptr) {
        juce::String res = juce::String::fromCFString(cfStr);
        CFRelease(cfStr);
        return res;
    }
    return {};
}

template <typename T>
bool getAudioScalarProperty(AudioObjectID obj,
                            AudioObjectPropertySelector sel,
                            AudioObjectPropertyScope scope,
                            T& outVal) {
    UInt32 size = sizeof(T);
    AudioObjectPropertyAddress addr{sel, scope, kAudioObjectPropertyElementMain};
    return AudioObjectGetPropertyData(obj, &addr, 0, nullptr, &size, &outVal) == noErr;
}

template <typename T>
bool setAudioScalarProperty(AudioObjectID obj,
                            AudioObjectPropertySelector sel,
                            AudioObjectPropertyScope scope,
                            T val) {
    UInt32 size = sizeof(T);
    AudioObjectPropertyAddress addr{sel, scope, kAudioObjectPropertyElementMain};
    return AudioObjectSetPropertyData(obj, &addr, 0, nullptr, size, &val) == noErr;
}

int countDeviceScopeChannels(AudioDeviceID devId, AudioObjectPropertyScope scope) {
    AudioObjectPropertyAddress addr{
        kAudioDevicePropertyStreamConfiguration,
        scope,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(devId, &addr, 0, nullptr, &size) != noErr || size < sizeof(AudioBufferList))
        return 0;

    std::vector<uint8_t> raw(size);
    auto* abl = reinterpret_cast<AudioBufferList*>(raw.data());
    if (AudioObjectGetPropertyData(devId, &addr, 0, nullptr, &size, abl) != noErr)
        return 0;

    int total = 0;
    for (UInt32 i = 0; i < abl->mNumberBuffers; ++i)
        total += static_cast<int>(abl->mBuffers[i].mNumberChannels);
    return total;
}

UInt32 queryFirstStreamLatency(AudioDeviceID devId, AudioObjectPropertyScope scope) {
    AudioObjectPropertyAddress addr{
        kAudioDevicePropertyStreams,
        scope,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(devId, &addr, 0, nullptr, &size) != noErr || size < sizeof(AudioStreamID))
        return 0;

    std::vector<AudioStreamID> streams(size / sizeof(AudioStreamID));
    if (AudioObjectGetPropertyData(devId, &addr, 0, nullptr, &size, streams.data()) != noErr || streams.empty())
        return 0;

    UInt32 lat = 0;
    getAudioScalarProperty(streams[0], kAudioStreamPropertyLatency, kAudioObjectPropertyScopeGlobal, lat);
    return lat;
}

juce::Array<double> queryDeviceSampleRates(AudioDeviceID devId) {
    juce::Array<double> out;
    AudioObjectPropertyAddress addr{
        kAudioDevicePropertyAvailableNominalSampleRates,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(devId, &addr, 0, nullptr, &size) != noErr || size < sizeof(AudioValueRange))
        return out;

    std::vector<AudioValueRange> ranges(size / sizeof(AudioValueRange));
    if (AudioObjectGetPropertyData(devId, &addr, 0, nullptr, &size, ranges.data()) != noErr)
        return out;

    const double standardRates[] = {44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0};
    for (double r : standardRates) {
        for (const auto& range : ranges) {
            if (r >= range.mMinimum - 1.0 && r <= range.mMaximum + 1.0) {
                out.addIfNotAlreadyThere(r);
                break;
            }
        }
    }

    Float64 currentRate = 0.0;
    if (getAudioScalarProperty(devId, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, currentRate) &&
        currentRate > 0.0) {
        out.addIfNotAlreadyThere(currentRate);
    }

    out.sort();
    return out;
}

juce::Array<int> queryDeviceBufferSizes(AudioDeviceID devId) {
    juce::Array<int> out;
    AudioObjectPropertyAddress addr{
        kAudioDevicePropertyBufferFrameSizeRange,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(devId, &addr, 0, nullptr, &size) == noErr && size >= sizeof(AudioValueRange)) {
        std::vector<AudioValueRange> ranges(size / sizeof(AudioValueRange));
        if (AudioObjectGetPropertyData(devId, &addr, 0, nullptr, &size, ranges.data()) == noErr) {
            const int candidates[] = {16, 32, 48, 64, 96, 128, 256, 512, 1024};
            for (int c : candidates) {
                for (const auto& r : ranges) {
                    if (c >= static_cast<int>(std::ceil(r.mMinimum)) &&
                        c <= static_cast<int>(std::floor(r.mMaximum))) {
                        out.addIfNotAlreadyThere(c);
                        break;
                    }
                }
            }
        }
    }

    UInt32 currentBuf = 0;
    if (getAudioScalarProperty(devId, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, currentBuf) &&
        currentBuf > 0) {
        out.addIfNotAlreadyThere(static_cast<int>(currentBuf));
    }

    out.sort();
    return out;
}

} // namespace

struct CoreAudioHalDriver::Impl {
    AudioDeviceID activeDeviceId = kAudioObjectUnknown;
    AudioDeviceIOProcID ioProcId = nullptr;
    bool isPrivateAggregate = false;
    bool systemListenerAdded = false;
    bool deviceListenerAdded = false;
    uint64_t aggregateCounter = 0;
    double machTimeToSec = 0.0;

    static OSStatus systemDevicesChangedProc(AudioObjectID,
                                             UInt32,
                                             const AudioObjectPropertyAddress*,
                                             void* clientData) {
        auto* driver = static_cast<CoreAudioHalDriver*>(clientData);
        if (driver == nullptr)
            return noErr;
        auto alive = driver->aliveFlag;
        juce::MessageManager::callAsync([driver, alive]() {
            if (alive->load(std::memory_order_acquire))
                driver->handleHardwareDevicesChanged();
        });
        return noErr;
    }

    static OSStatus deviceOverloadListenerProc(AudioDeviceID,
                                               UInt32 numAddresses,
                                               const AudioObjectPropertyAddress* pa,
                                               void* clientData) {
        auto* driver = static_cast<CoreAudioHalDriver*>(clientData);
        if (driver == nullptr)
            return noErr;
        for (UInt32 i = 0; i < numAddresses; ++i) {
            if (pa[i].mSelector == kAudioDeviceProcessorOverload) {
                driver->halOverloads.fetch_add(1, std::memory_order_relaxed);
            }
        }
        return noErr;
    }

    static OSStatus halIoProc(AudioDeviceID,
                              const AudioTimeStamp*,
                              const AudioBufferList* inInputData,
                              const AudioTimeStamp* inInputTime,
                              AudioBufferList* outOutputData,
                              const AudioTimeStamp* inOutputTime,
                              void* clientData) {
        auto* driver = static_cast<CoreAudioHalDriver*>(clientData);
        if (driver == nullptr)
            return noErr;

        juce::ScopedNoDenormals noDenormals;

        // Determine block frame count from output or input buffer list
        int frames = 0;
        if (outOutputData != nullptr) {
            for (UInt32 b = 0; b < outOutputData->mNumberBuffers; ++b) {
                const auto& buf = outOutputData->mBuffers[b];
                if (buf.mDataByteSize > 0 && buf.mNumberChannels > 0) {
                    frames = static_cast<int>(buf.mDataByteSize / (sizeof(float) * buf.mNumberChannels));
                    break;
                }
            }
        }
        if (frames == 0 && inInputData != nullptr) {
            for (UInt32 b = 0; b < inInputData->mNumberBuffers; ++b) {
                const auto& buf = inInputData->mBuffers[b];
                if (buf.mDataByteSize > 0 && buf.mNumberChannels > 0) {
                    frames = static_cast<int>(buf.mDataByteSize / (sizeof(float) * buf.mNumberChannels));
                    break;
                }
            }
        }

        if (frames <= 0)
            return noErr;

        const int processFrames = std::min(frames, driver->maxScratchFrames);

        // Live CoreAudio HAL delta (output presentation time - input capture time)
        if (inInputTime != nullptr && inOutputTime != nullptr &&
            (inInputTime->mFlags & kAudioTimeStampSampleTimeValid) != 0 &&
            (inOutputTime->mFlags & kAudioTimeStampSampleTimeValid) != 0) {
            const double delta = inOutputTime->mSampleTime - inInputTime->mSampleTime;
            if (delta > 0.0 && delta < 65536.0)
                driver->measuredHalDeltaSamples.store(static_cast<int>(std::llround(delta)), std::memory_order_relaxed);
        }

        // 1. Deinterleave input AudioBufferList -> driver->inPtrs
        const int numIn = driver->numInChannels;
        for (int c = 0; c < numIn; ++c)
            juce::FloatVectorOperations::clear(driver->inPtrs[static_cast<size_t>(c)], processFrames);

        if (inInputData != nullptr && numIn > 0) {
            int chIdx = 0;
            for (UInt32 b = 0; b < inInputData->mNumberBuffers && chIdx < numIn; ++b) {
                const auto& buf = inInputData->mBuffers[b];
                const int bufCh = static_cast<int>(buf.mNumberChannels);
                const float* src = static_cast<const float*>(buf.mData);
                if (src == nullptr || bufCh <= 0) {
                    chIdx += std::max(1, bufCh);
                    continue;
                }

                const int availFrames = static_cast<int>(buf.mDataByteSize / (sizeof(float) * static_cast<size_t>(bufCh)));
                const int copyFrames = std::min(processFrames, availFrames);

                if (bufCh == 1) {
                    juce::FloatVectorOperations::copy(driver->inPtrs[static_cast<size_t>(chIdx)], src, copyFrames);
                    ++chIdx;
                } else {
                    for (int sub = 0; sub < bufCh && chIdx < numIn; ++sub, ++chIdx) {
                        float* dst = driver->inPtrs[static_cast<size_t>(chIdx)];
                        for (int i = 0; i < copyFrames; ++i)
                            dst[i] = src[i * bufCh + sub];
                    }
                }
            }
        }

        // 2. Clear output scratch buffers and invoke engine DSP callback
        const int numOut = driver->numOutChannels;
        for (int c = 0; c < numOut; ++c)
            juce::FloatVectorOperations::clear(driver->outPtrs[static_cast<size_t>(c)], processFrames);

        if (driver->callbackFn != nullptr) {
            driver->callbackFn(driver->callbackCtx,
                               numIn > 0 ? driver->inPtrs.data() : nullptr,
                               numIn,
                               numOut > 0 ? driver->outPtrs.data() : nullptr,
                               numOut,
                               processFrames);
        }

        // 3. Interleave/copy driver->outPtrs -> outOutputData
        if (outOutputData != nullptr) {
            int chIdx = 0;
            for (UInt32 b = 0; b < outOutputData->mNumberBuffers; ++b) {
                auto& buf = outOutputData->mBuffers[b];
                const int bufCh = static_cast<int>(buf.mNumberChannels);
                float* dst = static_cast<float*>(buf.mData);
                if (dst == nullptr || bufCh <= 0) {
                    chIdx += std::max(1, bufCh);
                    continue;
                }

                const int availFrames = static_cast<int>(buf.mDataByteSize / (sizeof(float) * static_cast<size_t>(bufCh)));
                const int copyFrames = std::min(processFrames, availFrames);

                if (availFrames > copyFrames)
                    std::memset(dst, 0, static_cast<size_t>(availFrames * bufCh) * sizeof(float));

                if (bufCh == 1) {
                    if (chIdx < numOut)
                        juce::FloatVectorOperations::copy(dst, driver->outPtrs[static_cast<size_t>(chIdx)], copyFrames);
                    else
                        juce::FloatVectorOperations::clear(dst, availFrames);
                    ++chIdx;
                } else {
                    if (chIdx >= numOut) {
                        juce::FloatVectorOperations::clear(dst, availFrames * bufCh);
                        chIdx += bufCh;
                        continue;
                    }
                    for (int sub = 0; sub < bufCh; ++sub, ++chIdx) {
                        if (chIdx < numOut) {
                            const float* src = driver->outPtrs[static_cast<size_t>(chIdx)];
                            for (int i = 0; i < copyFrames; ++i)
                                dst[i * bufCh + sub] = src[i];
                        } else {
                            for (int i = 0; i < copyFrames; ++i)
                                dst[i * bufCh + sub] = 0.0f;
                        }
                    }
                }
            }
        }

        return noErr;
    }
};

CoreAudioHalDriver::CoreAudioHalDriver() : impl(new Impl()) {
    AudioObjectPropertyAddress sysAddr{
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    if (AudioObjectAddPropertyListener(kAudioObjectSystemObject, &sysAddr, &Impl::systemDevicesChangedProc, this) == noErr)
        impl->systemListenerAdded = true;

    refreshDeviceList();
}

CoreAudioHalDriver::~CoreAudioHalDriver() {
    aliveFlag->store(false, std::memory_order_release);
    close();
    if (impl != nullptr && impl->systemListenerAdded) {
        AudioObjectPropertyAddress sysAddr{
            kAudioHardwarePropertyDevices,
            kAudioObjectPropertyScopeGlobal,
            kAudioObjectPropertyElementMain
        };
        AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &sysAddr, &Impl::systemDevicesChangedProc, this);
    }
    delete impl;
    impl = nullptr;
}

void CoreAudioHalDriver::handleHardwareDevicesChanged() {
    refreshDeviceList();
    if (onDeviceListChanged)
        onDeviceListChanged();
}

void CoreAudioHalDriver::refreshDeviceList() {
    inputDevices.clear();
    outputDevices.clear();

    AudioObjectPropertyAddress addr{
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &addr, 0, nullptr, &size) != noErr || size == 0)
        return;

    std::vector<AudioDeviceID> devs(size / sizeof(AudioDeviceID));
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr, &size, devs.data()) != noErr)
        return;

    for (AudioDeviceID devId : devs) {
        const juce::String uid = getAudioStringProperty(devId, kAudioDevicePropertyDeviceUID);
        if (uid.startsWith("com.plugitlive.agg."))
            continue;

        const juce::String name = getAudioStringProperty(devId, kAudioObjectPropertyName);
        if (name.isEmpty())
            continue;

        const int inCh = countDeviceScopeChannels(devId, kAudioDevicePropertyScopeInput);
        const int outCh = countDeviceScopeChannels(devId, kAudioDevicePropertyScopeOutput);

        if (inCh > 0)
            inputDevices.push_back({devId, name, uid, inCh, outCh});
        if (outCh > 0)
            outputDevices.push_back({devId, name, uid, inCh, outCh});
    }
}

juce::StringArray CoreAudioHalDriver::getAvailableInputDevices() const {
    juce::StringArray names;
    for (const auto& d : inputDevices)
        names.add(d.name);
    return names;
}

juce::StringArray CoreAudioHalDriver::getAvailableOutputDevices() const {
    juce::StringArray names;
    for (const auto& d : outputDevices)
        names.add(d.name);
    return names;
}

juce::String CoreAudioHalDriver::getDefaultInputDeviceName() const {
    AudioDeviceID defId = kAudioObjectUnknown;
    if (getAudioScalarProperty(kAudioObjectSystemObject,
                               kAudioHardwarePropertyDefaultInputDevice,
                               kAudioObjectPropertyScopeGlobal,
                               defId)) {
        for (const auto& d : inputDevices) {
            if (d.deviceId == defId)
                return d.name;
        }
    }
    return inputDevices.empty() ? juce::String() : inputDevices.front().name;
}

juce::String CoreAudioHalDriver::getDefaultOutputDeviceName() const {
    AudioDeviceID defId = kAudioObjectUnknown;
    if (getAudioScalarProperty(kAudioObjectSystemObject,
                               kAudioHardwarePropertyDefaultOutputDevice,
                               kAudioObjectPropertyScopeGlobal,
                               defId)) {
        for (const auto& d : outputDevices) {
            if (d.deviceId == defId)
                return d.name;
        }
    }
    return outputDevices.empty() ? juce::String() : outputDevices.front().name;
}

juce::Array<double> CoreAudioHalDriver::getAvailableSampleRates() const {
    if (!supportedSampleRates.isEmpty())
        return supportedSampleRates;
    return {44100.0, 48000.0, 88200.0, 96000.0};
}

juce::Array<int> CoreAudioHalDriver::getAvailableBufferSizes() const {
    if (!supportedBufferSizes.isEmpty())
        return supportedBufferSizes;
    return {32, 48, 64, 96, 128, 256, 512};
}

juce::StringArray CoreAudioHalDriver::getInputChannelNames() const {
    return inputChannelNames;
}

juce::StringArray CoreAudioHalDriver::getOutputChannelNames() const {
    return outputChannelNames;
}

CoreAudioHalDriver::Config CoreAudioHalDriver::getActiveConfig() const {
    return activeConfig;
}

CoreAudioHalDriver::LatencyMetrics CoreAudioHalDriver::getLatencyMetrics() const noexcept {
    LatencyMetrics m;
    m.sampleRate = activeConfig.sampleRate;
    m.bufferSize = activeConfig.bufferSize;
    m.halDeltaSamples = measuredHalDeltaSamples.load(std::memory_order_relaxed);
    m.inputDriverSamples = inputDriverLatencySamples.load(std::memory_order_relaxed);
    m.outputDriverSamples = outputDriverLatencySamples.load(std::memory_order_relaxed);
    m.totalHardwareRttSamples = m.halDeltaSamples + m.inputDriverSamples + m.outputDriverSamples;
    m.isPrivateAggregate = activeIsAggregate.load(std::memory_order_relaxed);
    return m;
}

void* CoreAudioHalDriver::copyActiveWorkgroup() const {
    if (impl == nullptr || impl->activeDeviceId == kAudioObjectUnknown)
        return nullptr;

    os_workgroup_t wg = nullptr;
    UInt32 size = sizeof(wg);
    AudioObjectPropertyAddress addr{
        kAudioDevicePropertyIOThreadOSWorkgroup,
        kAudioObjectPropertyScopeOutput,
        kAudioObjectPropertyElementMain
    };
    if (AudioObjectGetPropertyData(impl->activeDeviceId, &addr, 0, nullptr, &size, &wg) == noErr && wg != nullptr)
        return static_cast<void*>(wg);

    // Fallback to global scope if output scope failed (e.g. input-only device)
    addr.mScope = kAudioObjectPropertyScopeGlobal;
    if (AudioObjectGetPropertyData(impl->activeDeviceId, &addr, 0, nullptr, &size, &wg) == noErr && wg != nullptr)
        return static_cast<void*>(wg);

    return nullptr;
}

juce::String CoreAudioHalDriver::open(const Config& cfg, AudioCallbackFn cb, void* cbCtx) {
    close();
    refreshDeviceList();

    const DeviceInfo* inDev = nullptr;
    const DeviceInfo* outDev = nullptr;

    if (cfg.inputDeviceName.isNotEmpty()) {
        for (const auto& d : inputDevices) {
            if (d.name == cfg.inputDeviceName) {
                inDev = &d;
                break;
            }
        }
        if (inDev == nullptr)
            return "Input audio interface not found: " + cfg.inputDeviceName;
    }

    if (cfg.outputDeviceName.isNotEmpty()) {
        for (const auto& d : outputDevices) {
            if (d.name == cfg.outputDeviceName) {
                outDev = &d;
                break;
            }
        }
        if (outDev == nullptr)
            return "Output audio interface not found: " + cfg.outputDeviceName;
    }

    if (inDev == nullptr && outDev == nullptr)
        return "No input or output audio interface selected.";

    AudioDeviceID targetId = kAudioObjectUnknown;
    bool isAgg = false;

    if (inDev != nullptr && outDev != nullptr && inDev->deviceId == outDev->deviceId) {
        // Duplex single device: zero-FIFO direct HAL
        targetId = inDev->deviceId;
        isAgg = false;
    } else if (inDev != nullptr && outDev != nullptr) {
        // Mixed devices: create a zero-FIFO CoreAudio Private Aggregate Device
        // Pre-align sub-device sample rates where possible
        const Float64 reqSr = cfg.sampleRate > 0.0 ? cfg.sampleRate : 48000.0;
        setAudioScalarProperty(outDev->deviceId, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, reqSr);
        setAudioScalarProperty(inDev->deviceId, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, reqSr);

        NSString* aggUid = [NSString stringWithFormat:@"com.plugitlive.agg.%d.%llu",
                                                      getpid(),
                                                      ++impl->aggregateCounter];
        NSString* outUidNs = [NSString stringWithUTF8String:outDev->uid.toRawUTF8()];
        NSString* inUidNs = [NSString stringWithUTF8String:inDev->uid.toRawUTF8()];

        NSDictionary* desc = @{
            @(kAudioAggregateDeviceUIDKey) : aggUid,
            @(kAudioAggregateDeviceNameKey) : @"PlugitLive Low-Latency Aggregate",
            @(kAudioAggregateDeviceIsPrivateKey) : @YES,
            @(kAudioAggregateDeviceIsStackedKey) : @NO,
            @(kAudioAggregateDeviceClockDeviceKey) : outUidNs,
            @(kAudioAggregateDeviceSubDeviceListKey) : @[
                @{
                    @(kAudioSubDeviceUIDKey) : outUidNs,
                    @(kAudioSubDeviceDriftCompensationKey) : @NO
                },
                @{
                    @(kAudioSubDeviceUIDKey) : inUidNs,
                    @(kAudioSubDeviceDriftCompensationKey) : @YES,
                    @(kAudioSubDeviceDriftCompensationQualityKey) : @(kAudioAggregateDriftCompensationHighQuality)
                }
            ]
        };

        AudioDeviceID aggId = kAudioObjectUnknown;
        const OSStatus aggErr = AudioHardwareCreateAggregateDevice((__bridge CFDictionaryRef)desc, &aggId);
        if (aggErr != noErr || aggId == kAudioObjectUnknown) {
            return "Failed to create CoreAudio Aggregate Device (OSStatus " + juce::String(static_cast<int>(aggErr)) + ")";
        }
        targetId = aggId;
        isAgg = true;
    } else {
        targetId = (inDev != nullptr) ? inDev->deviceId : outDev->deviceId;
        isAgg = false;
    }

    impl->activeDeviceId = targetId;
    impl->isPrivateAggregate = isAgg;
    activeIsAggregate.store(isAgg, std::memory_order_relaxed);

    // Apply nominal sample rate
    supportedSampleRates = queryDeviceSampleRates(targetId);
    double chosenRate = cfg.sampleRate > 0.0 ? cfg.sampleRate : 48000.0;
    if (!supportedSampleRates.isEmpty() && !supportedSampleRates.contains(chosenRate)) {
        chosenRate = supportedSampleRates.contains(48000.0) ? 48000.0 : supportedSampleRates[0];
    }
    setAudioScalarProperty(targetId, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, static_cast<Float64>(chosenRate));

    Float64 actualRate = chosenRate;
    getAudioScalarProperty(targetId, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, actualRate);

    // Apply low-latency buffer frame size
    supportedBufferSizes = queryDeviceBufferSizes(targetId);
    int chosenBuf = cfg.bufferSize > 0 ? cfg.bufferSize : 64;
    if (!supportedBufferSizes.isEmpty() && !supportedBufferSizes.contains(chosenBuf)) {
        // Pick nearest supported size
        int best = supportedBufferSizes[0];
        int bestDist = std::abs(best - chosenBuf);
        for (int candidate : supportedBufferSizes) {
            const int d = std::abs(candidate - chosenBuf);
            if (d < bestDist) {
                best = candidate;
                bestDist = d;
            }
        }
        chosenBuf = best;
    }
    setAudioScalarProperty(targetId, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, static_cast<UInt32>(chosenBuf));

    UInt32 actualBuf = static_cast<UInt32>(chosenBuf);
    getAudioScalarProperty(targetId, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, actualBuf);

    // Request high IO cycle usage budget on Apple Silicon (helps keep callback on M4 P-cores)
    const Float32 highCycleBudget = 0.85f;
    setAudioScalarProperty(targetId, kAudioDevicePropertyIOCycleUsage, kAudioObjectPropertyScopeGlobal, highCycleBudget);

    // Query channels & channel names
    numInChannels = (inDev != nullptr) ? countDeviceScopeChannels(targetId, kAudioDevicePropertyScopeInput) : 0;
    numOutChannels = (outDev != nullptr) ? countDeviceScopeChannels(targetId, kAudioDevicePropertyScopeOutput) : 0;

    inputChannelNames.clear();
    for (int i = 0; i < numInChannels; ++i) {
        juce::String chName = getAudioStringProperty(targetId,
                                                     kAudioObjectPropertyElementName,
                                                     kAudioDevicePropertyScopeInput,
                                                     static_cast<AudioObjectPropertyElement>(i + 1));
        inputChannelNames.add(chName.isNotEmpty() ? chName : ("In " + juce::String(i + 1)));
    }

    outputChannelNames.clear();
    for (int i = 0; i < numOutChannels; ++i) {
        juce::String chName = getAudioStringProperty(targetId,
                                                     kAudioObjectPropertyElementName,
                                                     kAudioDevicePropertyScopeOutput,
                                                     static_cast<AudioObjectPropertyElement>(i + 1));
        outputChannelNames.add(chName.isNotEmpty() ? chName : ("Out " + juce::String(i + 1)));
    }

    // Allocate deinterleaved scratch buffers before starting IOProc
    maxScratchFrames = std::max(4096, static_cast<int>(actualBuf) * 4);
    inStorage.assign(static_cast<size_t>(std::max(1, numInChannels) * maxScratchFrames), 0.0f);
    outStorage.assign(static_cast<size_t>(std::max(1, numOutChannels) * maxScratchFrames), 0.0f);

    inPtrs.resize(static_cast<size_t>(numInChannels));
    for (int c = 0; c < numInChannels; ++c)
        inPtrs[static_cast<size_t>(c)] = inStorage.data() + static_cast<size_t>(c * maxScratchFrames);

    outPtrs.resize(static_cast<size_t>(numOutChannels));
    for (int c = 0; c < numOutChannels; ++c)
        outPtrs[static_cast<size_t>(c)] = outStorage.data() + static_cast<size_t>(c * maxScratchFrames);

    // Query hardware driver latencies & initial HAL delta estimate
    UInt32 inDevLat = 0, inSafe = 0, outDevLat = 0, outSafe = 0;
    UInt32 inStreamLat = 0, outStreamLat = 0;
    if (numInChannels > 0) {
        getAudioScalarProperty(targetId, kAudioDevicePropertyLatency, kAudioDevicePropertyScopeInput, inDevLat);
        getAudioScalarProperty(targetId, kAudioDevicePropertySafetyOffset, kAudioDevicePropertyScopeInput, inSafe);
        inStreamLat = queryFirstStreamLatency(targetId, kAudioDevicePropertyScopeInput);
    }
    if (numOutChannels > 0) {
        getAudioScalarProperty(targetId, kAudioDevicePropertyLatency, kAudioDevicePropertyScopeOutput, outDevLat);
        getAudioScalarProperty(targetId, kAudioDevicePropertySafetyOffset, kAudioDevicePropertyScopeOutput, outSafe);
        outStreamLat = queryFirstStreamLatency(targetId, kAudioDevicePropertyScopeOutput);
    }

    inputDriverLatencySamples.store(static_cast<int>(inDevLat + inStreamLat), std::memory_order_relaxed);
    outputDriverLatencySamples.store(static_cast<int>(outDevLat + outStreamLat), std::memory_order_relaxed);
    measuredHalDeltaSamples.store(static_cast<int>(actualBuf + inSafe + outSafe), std::memory_order_relaxed);

    activeConfig.inputDeviceName = inDev != nullptr ? inDev->name : juce::String();
    activeConfig.outputDeviceName = outDev != nullptr ? outDev->name : juce::String();
    activeConfig.sampleRate = static_cast<double>(actualRate);
    activeConfig.bufferSize = static_cast<int>(actualBuf);

    callbackFn = cb;
    callbackCtx = cbCtx;
    halOverloads.store(0, std::memory_order_relaxed);

    AudioObjectPropertyAddress overloadAddr{
        kAudioDeviceProcessorOverload,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    if (AudioObjectAddPropertyListener(targetId, &overloadAddr, &Impl::deviceOverloadListenerProc, this) == noErr)
        impl->deviceListenerAdded = true;

    const OSStatus createErr = AudioDeviceCreateIOProcID(targetId, &Impl::halIoProc, this, &impl->ioProcId);
    if (createErr != noErr || impl->ioProcId == nullptr) {
        close();
        return "CoreAudio failed to create IOProc (OSStatus " + juce::String(static_cast<int>(createErr)) + ")";
    }

    const OSStatus startErr = AudioDeviceStart(targetId, impl->ioProcId);
    if (startErr != noErr) {
        close();
        return "CoreAudio failed to start device (OSStatus " + juce::String(static_cast<int>(startErr)) + ")";
    }

    running.store(true, std::memory_order_release);
    return {};
}

void CoreAudioHalDriver::close() {
    running.store(false, std::memory_order_release);

    if (impl != nullptr && impl->activeDeviceId != kAudioObjectUnknown) {
        if (impl->ioProcId != nullptr) {
            AudioDeviceStop(impl->activeDeviceId, impl->ioProcId);
            AudioDeviceDestroyIOProcID(impl->activeDeviceId, impl->ioProcId);
            impl->ioProcId = nullptr;
        }
        if (impl->deviceListenerAdded) {
            AudioObjectPropertyAddress overloadAddr{
                kAudioDeviceProcessorOverload,
                kAudioObjectPropertyScopeGlobal,
                kAudioObjectPropertyElementMain
            };
            AudioObjectRemovePropertyListener(impl->activeDeviceId, &overloadAddr, &Impl::deviceOverloadListenerProc, this);
            impl->deviceListenerAdded = false;
        }
        if (impl->isPrivateAggregate) {
            AudioHardwareDestroyAggregateDevice(impl->activeDeviceId);
            impl->isPrivateAggregate = false;
        }
        impl->activeDeviceId = kAudioObjectUnknown;
    }

    callbackFn = nullptr;
    callbackCtx = nullptr;
}

} // namespace plugit
