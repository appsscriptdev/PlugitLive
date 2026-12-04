#include "AudioEngine.h"

#include <mach/mach_time.h>
#include <algorithm>
#include <cmath>
#include <thread>

namespace plugit {

struct AudioEngine::PluginSlotModel::Listener final : public juce::AudioProcessorListener {
    explicit Listener(AudioEngine& ownerEngine, PluginSlotModel& ownerSlot)
        : engine(ownerEngine), slot(ownerSlot) {}

    void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override {}

    void audioProcessorChanged(juce::AudioProcessor* processor, const ChangeDetails& details) override {
        if (details.latencyChanged && processor != nullptr) {
            const int newLat = processor->getLatencySamples();
            if (newLat != slot.reportedLatencySamples) {
                engine.latencyDirty.store(true, std::memory_order_release);
                engine.triggerAsyncUpdate();
            }
        }
    }

    AudioEngine& engine;
    PluginSlotModel& slot;
};

AudioEngine::AudioEngine() {
    formatManager.addFormat(std::make_unique<juce::AudioUnitPluginFormat>());
    formatManager.addFormat(std::make_unique<juce::VST3PluginFormat>());

    mach_timebase_info_data_t info{};
    mach_timebase_info(&info);
    if (info.denom != 0)
        machTimeToSeconds = (static_cast<double>(info.numer) / static_cast<double>(info.denom)) * 1e-9;

    halDriver.onDeviceListChanged = [this] {
        sendChangeMessage();
    };

    startTimer(200);
}

AudioEngine::~AudioEngine() {
    aliveFlag->store(false, std::memory_order_release);
    stopTimer();
    cancelPendingUpdate();
    shutdownAudio();

    if (RenderGraph* g = activeGraph.exchange(nullptr, std::memory_order_seq_cst))
        delete g;

    reclaimRetiredGraphs(true);
    channels.clear();
}

juce::File AudioEngine::getAudioSettingsFile() {
    auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                   .getChildFile("Application Support")
                   .getChildFile("PlugitLive");
    dir.createDirectory();
    return dir.getChildFile("AudioSettings.xml");
}

void AudioEngine::saveAudioSettingsToDisk(const AudioDeviceSettings& settings) const {
    if (!settingsPersistenceEnabled)
        return;

    juce::XmlElement xml("AUDIO_SETTINGS");
    xml.setAttribute("inputDevice", settings.inputDeviceName);
    xml.setAttribute("outputDevice", settings.outputDeviceName);
    xml.setAttribute("sampleRate", settings.sampleRate);
    xml.setAttribute("bufferSize", settings.bufferSize);
    xml.setAttribute("bpm", getBpm());
    xml.setAttribute("parallel", isParallelProcessingEnabled());
    xml.setAttribute("lowLatencySpin", isLowLatencySpinEnabled());
    xml.writeTo(getAudioSettingsFile());
}

AudioEngine::AudioDeviceSettings AudioEngine::loadAudioSettingsFromDisk() const {
    AudioDeviceSettings settings;
    const auto file = getAudioSettingsFile();
    if (!file.existsAsFile())
        return settings;

    if (auto xml = juce::XmlDocument::parse(file)) {
        settings.inputDeviceName = xml->getStringAttribute("inputDevice");
        settings.outputDeviceName = xml->getStringAttribute("outputDevice");
        const double sr = xml->getDoubleAttribute("sampleRate", 48000.0);
        const int bs = xml->getIntAttribute("bufferSize", 64);
        if (sr > 0.0)
            settings.sampleRate = sr;
        if (bs > 0)
            settings.bufferSize = bs;

        if (xml->hasAttribute("bpm"))
            const_cast<AudioEngine*>(this)->masterPlayHead.setBpm(xml->getDoubleAttribute("bpm", 120.0));
        if (xml->hasAttribute("parallel"))
            const_cast<AudioEngine*>(this)->parallelProcessingEnabled.store(
                xml->getBoolAttribute("parallel", true), std::memory_order_relaxed);
        if (xml->hasAttribute("lowLatencySpin"))
            const_cast<AudioEngine*>(this)->threadPool.setLowLatencySpinEnabled(
                xml->getBoolAttribute("lowLatencySpin", true));
    }
    return settings;
}

juce::String AudioEngine::initializeAudio() {
    desiredSettings = loadAudioSettingsFromDisk();
    settingsPersistenceEnabled = true;

    halDriver.refreshDeviceList();

    if (desiredSettings.inputDeviceName.isEmpty() && desiredSettings.outputDeviceName.isEmpty()) {
        desiredSettings.inputDeviceName = halDriver.getDefaultInputDeviceName();
        desiredSettings.outputDeviceName = halDriver.getDefaultOutputDeviceName();
        desiredSettings.sampleRate = 48000.0;
        desiredSettings.bufferSize = 64;
    }

    auto err = applyAudioSettings(desiredSettings);
    if (err.isNotEmpty()) {
        // Fallback to system default interfaces if previously saved device is unplugged
        AudioDeviceSettings fallback;
        fallback.inputDeviceName = halDriver.getDefaultInputDeviceName();
        fallback.outputDeviceName = halDriver.getDefaultOutputDeviceName();
        fallback.sampleRate = 48000.0;
        fallback.bufferSize = 64;
        err = applyAudioSettings(fallback);
    }

    return err;
}

void AudioEngine::shutdownAudio() {
    audioRunning.store(false, std::memory_order_release);
    halDriver.close();
    threadPool.stop();
    reclaimRetiredGraphs(true);
}

juce::String AudioEngine::applyAudioSettings(const AudioDeviceSettings& settings) {
    audioRunning.store(false, std::memory_order_release);
    halDriver.close();
    threadPool.stop();

    CoreAudioHalDriver::Config halCfg;
    halCfg.inputDeviceName = settings.inputDeviceName;
    halCfg.outputDeviceName = settings.outputDeviceName;
    halCfg.sampleRate = settings.sampleRate > 0.0 ? settings.sampleRate : 48000.0;
    halCfg.bufferSize = settings.bufferSize > 0 ? settings.bufferSize : 64;

    const juce::String err = halDriver.open(halCfg, &AudioEngine::halCallbackThunk, this);
    if (err.isNotEmpty()) {
        lastAudioError = err;
        sendChangeMessage();
        return err;
    }

    lastAudioError.clear();
    const auto active = halDriver.getActiveConfig();
    const double sr = active.sampleRate > 0.0 ? active.sampleRate : 48000.0;
    const int bs = active.bufferSize > 0 ? active.bufferSize : 64;

    currentSampleRate.store(sr, std::memory_order_relaxed);
    currentBufferSize.store(bs, std::memory_order_relaxed);
    masterPlayHead.reset(sr);

    for (auto& ch : channels)
        prepareChannelResources(*ch, sr, bs);

    void* workgroup = halDriver.copyActiveWorkgroup();
    const int hwCores = static_cast<int>(std::thread::hardware_concurrency());
    const int workerCount = std::clamp(hwCores - 1, 1, 6);
    threadPool.start(workerCount, sr, bs, workgroup);

    audioRunning.store(true, std::memory_order_release);

    desiredSettings = getCurrentAudioSettings();
    saveAudioSettingsToDisk(desiredSettings);

    rebuildRenderGraph();
    return {};
}

AudioEngine::AudioDeviceSettings AudioEngine::getCurrentAudioSettings() const {
    if (halDriver.isRunning()) {
        const auto active = halDriver.getActiveConfig();
        return {active.inputDeviceName, active.outputDeviceName, active.sampleRate, active.bufferSize};
    }
    return desiredSettings;
}

juce::StringArray AudioEngine::getAvailableInputDevices() const {
    return halDriver.getAvailableInputDevices();
}

juce::StringArray AudioEngine::getAvailableOutputDevices() const {
    return halDriver.getAvailableOutputDevices();
}

juce::Array<double> AudioEngine::getAvailableSampleRates() const {
    return halDriver.getAvailableSampleRates();
}

juce::Array<int> AudioEngine::getAvailableBufferSizes() const {
    return halDriver.getAvailableBufferSizes();
}

juce::StringArray AudioEngine::getInputChannelNames() const {
    auto names = halDriver.getInputChannelNames();
    return names.isEmpty() ? juce::StringArray{"In 1", "In 2"} : names;
}

juce::StringArray AudioEngine::getOutputChannelNames() const {
    auto names = halDriver.getOutputChannelNames();
    return names.isEmpty() ? juce::StringArray{"Out 1", "Out 2"} : names;
}

// -----------------------------------------------------------------------------
// Channel & Slot Management
// -----------------------------------------------------------------------------

uint64_t AudioEngine::addChannel(const juce::String& name, int initialSlots) {
    std::vector<uint64_t> slotIds(static_cast<size_t>(std::max(1, initialSlots)), 0);
    return addChannelWithId(0, name, slotIds);
}

uint64_t AudioEngine::addChannelWithId(uint64_t forcedChannelId,
                                       const juce::String& name,
                                       const std::vector<uint64_t>& forcedSlotIds) {
    auto ch = std::make_shared<ChannelModel>();
    if (forcedChannelId > 0) {
        ch->channelId = forcedChannelId;
        nextId = std::max(nextId, forcedChannelId + 1);
    } else {
        ch->channelId = nextId++;
    }
    ch->name = name.isNotEmpty() ? name : ("Ch " + juce::String(channels.size() + 1));

    const int bs = std::max(16, currentBufferSize.load(std::memory_order_relaxed));
    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    prepareChannelResources(*ch, sr, bs);

    const int scratchCap = std::max(1024, bs * 4);
    const std::vector<uint64_t> slotIds = forcedSlotIds.empty() ? std::vector<uint64_t>{0} : forcedSlotIds;
    for (uint64_t sid : slotIds) {
        auto slot = std::make_shared<PluginSlotModel>();
        if (sid > 0) {
            slot->slotId = sid;
            nextId = std::max(nextId, sid + 1);
        } else {
            slot->slotId = nextId++;
        }
        slot->scratchBuffer.setSize(2, scratchCap, false, true, false);
        ch->slots.push_back(std::move(slot));
    }

    channels.push_back(ch);
    rebuildRenderGraph();
    return ch->channelId;
}

void AudioEngine::clearAllChannels() {
    if (onBeforeUnloadSlot) {
        for (const auto& ch : channels) {
            for (const auto& slot : ch->slots)
                onBeforeUnloadSlot(ch->channelId, slot->slotId);
        }
    }
    channels.clear();
    rebuildRenderGraph();
}

bool AudioEngine::removeChannel(uint64_t channelId) {
    auto it = std::find_if(channels.begin(), channels.end(),
                           [channelId](const auto& c) { return c->channelId == channelId; });
    if (it == channels.end())
        return false;

    if (onBeforeUnloadSlot) {
        for (const auto& slot : (*it)->slots)
            onBeforeUnloadSlot(channelId, slot->slotId);
    }

    channels.erase(it);
    rebuildRenderGraph();
    return true;
}

bool AudioEngine::moveChannel(int fromIndex, int toIndex) {
    const int n = static_cast<int>(channels.size());
    if (fromIndex < 0 || fromIndex >= n || toIndex < 0 || toIndex >= n || fromIndex == toIndex)
        return false;

    auto item = std::move(channels[static_cast<size_t>(fromIndex)]);
    channels.erase(channels.begin() + fromIndex);
    channels.insert(channels.begin() + toIndex, std::move(item));

    rebuildRenderGraph();
    return true;
}

void AudioEngine::renameChannel(uint64_t channelId, const juce::String& newName) {
    if (auto* ch = findChannel(channelId)) {
        ch->name = newName.trim();
        if (ch->name.isEmpty())
            ch->name = "Channel";
        sendChangeMessage();
    }
}

void AudioEngine::setChannelInputRouting(uint64_t channelId, const ChannelRouting& routing) {
    if (auto* ch = findChannel(channelId)) {
        if (ch->inputRouting != routing) {
            ch->inputRouting = routing;
            rebuildRenderGraph();
        }
    }
}

void AudioEngine::setChannelOutputRouting(uint64_t channelId, const ChannelRouting& routing) {
    if (auto* ch = findChannel(channelId)) {
        if (ch->outputRouting != routing) {
            ch->outputRouting = routing;
            rebuildRenderGraph();
        }
    }
}

void AudioEngine::setChannelGain(uint64_t channelId, float gainLinear) {
    if (auto* ch = findChannel(channelId))
        ch->gainLinear.store(std::clamp(gainLinear, 0.0f, 4.0f), std::memory_order_relaxed);
}

void AudioEngine::setChannelMuted(uint64_t channelId, bool muted) {
    if (auto* ch = findChannel(channelId))
        ch->muted.store(muted, std::memory_order_relaxed);
}

uint64_t AudioEngine::addSlot(uint64_t channelId) {
    auto* ch = findChannel(channelId);
    if (ch == nullptr)
        return 0;

    auto slot = std::make_shared<PluginSlotModel>();
    slot->slotId = nextId++;
    const int scratchCap = std::max(1024, currentBufferSize.load(std::memory_order_relaxed) * 4);
    slot->scratchBuffer.setSize(2, scratchCap, false, true, false);
    ch->slots.push_back(slot);

    rebuildRenderGraph();
    return slot->slotId;
}

bool AudioEngine::removeSlot(uint64_t channelId, uint64_t slotId) {
    auto* ch = findChannel(channelId);
    if (ch == nullptr || ch->slots.size() <= 1)
        return false;

    auto it = std::find_if(ch->slots.begin(), ch->slots.end(),
                           [slotId](const auto& s) { return s->slotId == slotId; });
    if (it == ch->slots.end())
        return false;

    if (onBeforeUnloadSlot)
        onBeforeUnloadSlot(channelId, slotId);

    ch->slots.erase(it);
    rebuildRenderGraph();
    return true;
}

void AudioEngine::loadPluginAsync(uint64_t channelId,
                                  uint64_t slotId,
                                  const juce::PluginDescription& description,
                                  std::function<void(bool, const juce::String&)> completion) {
    loadPluginAsyncWithState(channelId, slotId, description, {}, false, std::move(completion));
}

void AudioEngine::loadPluginAsyncWithState(uint64_t channelId,
                                           uint64_t slotId,
                                           const juce::PluginDescription& description,
                                           juce::MemoryBlock stateBlob,
                                           bool bypassed,
                                           std::function<void(bool, const juce::String&)> completion) {
    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    const int exactBlock = std::max(16, currentBufferSize.load(std::memory_order_relaxed));
    auto alive = aliveFlag;

    formatManager.createPluginInstanceAsync(
        description,
        sr > 0.0 ? sr : 48000.0,
        exactBlock,
        [this, alive, channelId, slotId, description, state = std::move(stateBlob), bypassed, completion](
            std::unique_ptr<juce::AudioPluginInstance> instance, const juce::String& error) {
            if (!alive->load(std::memory_order_acquire))
                return;

            if (instance == nullptr) {
                if (completion)
                    completion(false, error.isNotEmpty() ? error : "Failed to instantiate plugin.");
                return;
            }

            std::shared_ptr<juce::AudioPluginInstance> sharedInst(std::move(instance));
            const juce::MemoryBlock* statePtr = state.getSize() > 0 ? &state : nullptr;
            const bool ok = loadPluginInstance(channelId, slotId, std::move(sharedInst), description, statePtr, bypassed);
            if (completion)
                completion(ok, ok ? juce::String() : "Target slot no longer exists.");
        });
}

bool AudioEngine::loadPluginInstance(uint64_t channelId,
                                     uint64_t slotId,
                                     std::shared_ptr<juce::AudioPluginInstance> instance,
                                     const juce::PluginDescription& description,
                                     const juce::MemoryBlock* initialState,
                                     bool initialBypassed) {
    auto* ch = findChannel(channelId);
    if (ch == nullptr)
        return false;
    auto* slot = findSlot(*ch, slotId);
    if (slot == nullptr || instance == nullptr)
        return false;

    if (onBeforeUnloadSlot)
        onBeforeUnloadSlot(channelId, slotId);

    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    const int exactBlock = std::max(16, currentBufferSize.load(std::memory_order_relaxed));

    juce::AudioProcessor::BusesLayout stereoLayout;
    stereoLayout.inputBuses.add(juce::AudioChannelSet::stereo());
    stereoLayout.outputBuses.add(juce::AudioChannelSet::stereo());
    if (instance->checkBusesLayoutSupported(stereoLayout)) {
        instance->setBusesLayout(stereoLayout);
    }

    instance->setPlayHead(&masterPlayHead);

    slot->instance = std::move(instance);
    slot->description = description;
    if (slot->description.name.isEmpty())
        slot->description.name = slot->instance->getName();

    prepareSlotResources(*slot, sr > 0.0 ? sr : 48000.0, exactBlock);

    if (initialState != nullptr && initialState->getSize() > 0) {
        slot->instance->setStateInformation(initialState->getData(), static_cast<int>(initialState->getSize()));
    }
    slot->bypassed.store(initialBypassed, std::memory_order_relaxed);

    slot->listener = std::make_unique<PluginSlotModel::Listener>(*this, *slot);
    slot->instance->addListener(slot->listener.get());

    rebuildRenderGraph();
    return true;
}

void AudioEngine::unloadPlugin(uint64_t channelId, uint64_t slotId) {
    auto* ch = findChannel(channelId);
    if (ch == nullptr)
        return;
    auto* slot = findSlot(*ch, slotId);
    if (slot == nullptr)
        return;

    if (onBeforeUnloadSlot)
        onBeforeUnloadSlot(channelId, slotId);

    std::shared_ptr<juce::AudioPluginInstance> oldInstance = slot->instance;
    if (oldInstance && slot->listener)
        oldInstance->removeListener(slot->listener.get());

    slot->listener.reset();
    slot->instance.reset();
    slot->description = {};
    slot->reportedLatencySamples = 0;

    rebuildRenderGraph();
}

void AudioEngine::setSlotBypassed(uint64_t channelId, uint64_t slotId, bool bypassed) {
    auto* ch = findChannel(channelId);
    if (ch == nullptr)
        return;
    auto* slot = findSlot(*ch, slotId);
    if (slot == nullptr)
        return;

    if (slot->bypassed.load(std::memory_order_relaxed) != bypassed) {
        slot->bypassed.store(bypassed, std::memory_order_relaxed);
        rebuildRenderGraph();
    }
}

juce::AudioPluginInstance* AudioEngine::getPluginInstance(uint64_t channelId, uint64_t slotId) const {
    if (auto* ch = findChannel(channelId)) {
        if (auto* slot = findSlot(*ch, slotId))
            return slot->instance.get();
    }
    return nullptr;
}

bool AudioEngine::getSlotState(uint64_t channelId, uint64_t slotId, juce::MemoryBlock& outBlob) const {
    if (auto* inst = getPluginInstance(channelId, slotId)) {
        outBlob.reset();
        inst->getStateInformation(outBlob);
        return true;
    }
    return false;
}

bool AudioEngine::getSlotBypassed(uint64_t channelId, uint64_t slotId) const {
    if (auto* ch = findChannel(channelId)) {
        if (auto* slot = findSlot(*ch, slotId))
            return slot->bypassed.load(std::memory_order_relaxed);
    }
    return false;
}

std::vector<AudioEngine::ChannelInfo> AudioEngine::getChannelsSnapshot() const {
    std::vector<ChannelInfo> result;
    result.reserve(channels.size());

    for (const auto& ch : channels) {
        ChannelInfo ci;
        ci.channelId = ch->channelId;
        ci.name = ch->name;
        ci.inputRouting = ch->inputRouting;
        ci.outputRouting = ch->outputRouting;
        ci.gainLinear = ch->gainLinear.load(std::memory_order_relaxed);
        ci.muted = ch->muted.load(std::memory_order_relaxed);
        ci.chainLatencySamples = ch->chainLatencySamples.load(std::memory_order_relaxed);
        ci.compensationDelaySamples = ch->compensationDelaySamples.load(std::memory_order_relaxed);

        ci.slots.reserve(ch->slots.size());
        for (const auto& slot : ch->slots) {
            SlotInfo si;
            si.slotId = slot->slotId;
            si.hasPlugin = (slot->instance != nullptr);
            si.description = slot->description;
            si.bypassed = slot->bypassed.load(std::memory_order_relaxed);
            si.latencySamples = slot->instance ? slot->instance->getLatencySamples() : 0;
            si.instancePtr = slot->instance.get();
            ci.slots.push_back(std::move(si));
        }

        result.push_back(std::move(ci));
    }

    return result;
}

std::pair<float, float> AudioEngine::consumeChannelPeaks(uint64_t channelId) const noexcept {
    if (auto* ch = findChannel(channelId)) {
        const float l = ch->peakL.exchange(0.0f, std::memory_order_relaxed);
        const float r = ch->peakR.exchange(0.0f, std::memory_order_relaxed);
        return {l, r};
    }
    return {0.0f, 0.0f};
}

std::pair<int, int> AudioEngine::getChannelLatencyPair(uint64_t channelId) const noexcept {
    if (auto* ch = findChannel(channelId)) {
        return {
            ch->chainLatencySamples.load(std::memory_order_relaxed),
            ch->compensationDelaySamples.load(std::memory_order_relaxed)
        };
    }
    return {0, 0};
}

void AudioEngine::rebuildRenderGraph() {
    int maxLatency = 0;
    for (const auto& ch : channels) {
        int sumLat = 0;
        for (const auto& slot : ch->slots) {
            if (slot->instance != nullptr) {
                slot->reportedLatencySamples = std::max(0, slot->instance->getLatencySamples());
                if (!slot->bypassed.load(std::memory_order_relaxed))
                    sumLat += slot->reportedLatencySamples;
            } else {
                slot->reportedLatencySamples = 0;
            }
        }
        ch->chainLatencySamples.store(sumLat, std::memory_order_relaxed);
        maxLatency = std::max(maxLatency, sumLat);
    }

    globalMaxLatencySamples.store(maxLatency, std::memory_order_relaxed);

    auto* newGraph = new RenderGraph();
    newGraph->channels.reserve(channels.size());
    newGraph->keepAliveChannels = channels;

    for (const auto& ch : channels) {
        const int chainLat = ch->chainLatencySamples.load(std::memory_order_relaxed);
        const int compDelay = std::clamp(maxLatency - chainLat, 0, LatencyDelayLine::kMaxDelaySamples - 1);
        ch->compensationDelaySamples.store(compDelay, std::memory_order_relaxed);

        CompiledChannel cc;
        cc.model = ch.get();
        cc.inputRouting = ch->inputRouting;
        cc.outputRouting = ch->outputRouting;
        cc.gainLinear = &ch->gainLinear;
        cc.muted = &ch->muted;
        cc.peakL = &ch->peakL;
        cc.peakR = &ch->peakR;
        cc.delayLine = &ch->delayLine;
        cc.workBuffer = &ch->workBuffer;
        cc.compensationDelaySamples = compDelay;

        cc.slots.reserve(ch->slots.size());
        for (const auto& slot : ch->slots) {
            newGraph->keepAliveSlots.push_back(slot);
            if (slot->instance != nullptr) {
                CompiledSlot cs;
                cs.model = slot.get();
                cs.instance = slot->instance.get();
                cs.bypassed = &slot->bypassed;
                cs.scratchBuffer = &slot->scratchBuffer;
                cs.emptyMidi = &slot->emptyMidi;
                cs.scratchChannels = slot->scratchBuffer.getNumChannels();
                cs.totalIn = slot->instance->getTotalNumInputChannels();
                cs.totalOut = slot->instance->getTotalNumOutputChannels();
                cc.slots.push_back(cs);
            }
        }

        newGraph->channels.push_back(std::move(cc));
    }

    const uint64_t retireEpoch = audioEpoch.load(std::memory_order_seq_cst);
    RenderGraph* oldGraph = activeGraph.exchange(newGraph, std::memory_order_seq_cst);
    if (oldGraph != nullptr)
        retiredGraphs.push_back({oldGraph, retireEpoch});

    reclaimRetiredGraphs(false);
    sendChangeMessage();
}

void AudioEngine::reclaimRetiredGraphs(bool forceAll) {
    if (retiredGraphs.empty())
        return;

    if (forceAll || !audioRunning.load(std::memory_order_acquire)) {
        for (auto& rg : retiredGraphs)
            delete rg.graph;
        retiredGraphs.clear();
        return;
    }

    const uint64_t currentEpoch = audioEpoch.load(std::memory_order_seq_cst);
    auto it = retiredGraphs.begin();
    while (it != retiredGraphs.end()) {
        const bool safeToFree = ((currentEpoch & 1ULL) == 0 && currentEpoch >= it->retiredAtEpoch) ||
                                (currentEpoch >= it->retiredAtEpoch + 2);
        if (safeToFree) {
            delete it->graph;
            it = retiredGraphs.erase(it);
        } else {
            ++it;
        }
    }
}

void AudioEngine::prepareChannelResources(ChannelModel& ch, double sampleRate, int exactBlockSize) {
    ch.delayLine.prepare();
    const int safeCap = std::max(1024, exactBlockSize * 4);
    ch.workBuffer.setSize(2, safeCap, false, true, false);
    for (auto& slot : ch.slots) {
        if (slot->instance != nullptr)
            prepareSlotResources(*slot, sampleRate, exactBlockSize);
        else
            slot->scratchBuffer.setSize(2, safeCap, false, true, false);
    }
}

void AudioEngine::prepareSlotResources(PluginSlotModel& slot, double sampleRate, int exactBlockSize) {
    const int safeBlock = std::max(16, exactBlockSize);
    const int safeCap = std::max(1024, safeBlock * 4);
    if (slot.instance == nullptr) {
        slot.scratchBuffer.setSize(2, safeCap, false, true, false);
        return;
    }

    const int reqCh = std::max({2, slot.instance->getTotalNumInputChannels(), slot.instance->getTotalNumOutputChannels()});
    slot.scratchBuffer.setSize(reqCh, safeCap, false, true, false);
    // Pass exact hardware buffer size so plugins do not allocate excessive internal lookahead buffers
    slot.instance->setRateAndBufferSizeDetails(sampleRate, safeBlock);
    slot.instance->prepareToPlay(sampleRate, safeBlock);
    slot.reportedLatencySamples = std::max(0, slot.instance->getLatencySamples());
}

// -----------------------------------------------------------------------------
// Metrics & Options
// -----------------------------------------------------------------------------

void AudioEngine::resetXRunCount() noexcept {
    xrunCount.store(0, std::memory_order_relaxed);
    cpuLoadPeak.store(0.0f, std::memory_order_relaxed);
}

AudioEngine::LatencyMetrics AudioEngine::getLatencyMetrics() const noexcept {
    const auto hal = halDriver.getLatencyMetrics();
    LatencyMetrics m;
    m.sampleRate = hal.sampleRate > 0.0 ? hal.sampleRate : currentSampleRate.load(std::memory_order_relaxed);
    m.bufferSize = hal.bufferSize > 0 ? hal.bufferSize : currentBufferSize.load(std::memory_order_relaxed);
    m.halDeltaSamples = hal.halDeltaSamples;
    m.hardwareDriverSamples = hal.inputDriverSamples + hal.outputDriverSamples;
    m.pdcSamples = globalMaxLatencySamples.load(std::memory_order_relaxed);
    m.totalRoundTripSamples = hal.totalHardwareRttSamples + m.pdcSamples;
    m.isPrivateAggregate = hal.isPrivateAggregate;
    return m;
}

void AudioEngine::setParallelProcessingEnabled(bool enabled) noexcept {
    parallelProcessingEnabled.store(enabled, std::memory_order_relaxed);
    saveAudioSettingsToDisk(getCurrentAudioSettings());
}

void AudioEngine::setLowLatencySpinEnabled(bool enabled) noexcept {
    threadPool.setLowLatencySpinEnabled(enabled);
    saveAudioSettingsToDisk(getCurrentAudioSettings());
}

void AudioEngine::setBpm(double bpm) noexcept {
    masterPlayHead.setBpm(bpm);
    saveAudioSettingsToDisk(getCurrentAudioSettings());
}

double AudioEngine::getBpm() const noexcept {
    return masterPlayHead.getBpm();
}

// -----------------------------------------------------------------------------
// Real-Time Audio Processing
// -----------------------------------------------------------------------------

void AudioEngine::prepareForDirectProcessing(double sampleRate, int blockSize, int workerCount) {
    currentSampleRate.store(sampleRate, std::memory_order_relaxed);
    currentBufferSize.store(blockSize, std::memory_order_relaxed);
    masterPlayHead.reset(sampleRate);

    for (auto& ch : channels)
        prepareChannelResources(*ch, sampleRate, blockSize);

    threadPool.start(workerCount, sampleRate, blockSize, nullptr);
    rebuildRenderGraph();
}

void AudioEngine::halCallbackThunk(void* ctx,
                                 const float* const* inputChannelData,
                                 int numInputChannels,
                                 float* const* outputChannelData,
                                 int numOutputChannels,
                                 int numSamples) noexcept {
    if (auto* engine = static_cast<AudioEngine*>(ctx)) {
        engine->handleHalAudioCallback(inputChannelData,
                                       numInputChannels,
                                       outputChannelData,
                                       numOutputChannels,
                                       numSamples);
    }
}

void AudioEngine::handleHalAudioCallback(const float* const* inputChannelData,
                                         int numInputChannels,
                                         float* const* outputChannelData,
                                         int numOutputChannels,
                                         int numSamples) noexcept {
    const uint64_t tStart = mach_absolute_time();
    juce::ScopedNoDenormals noDenormals;

    processAudioBlock(inputChannelData, numInputChannels, outputChannelData, numOutputChannels, numSamples);

    const uint64_t tEnd = mach_absolute_time();
    const double elapsedSec = static_cast<double>(tEnd - tStart) * machTimeToSeconds;
    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    const double budgetSec = (sr > 0.0 && numSamples > 0) ? (static_cast<double>(numSamples) / sr) : 0.00133;
    const float load = static_cast<float>(std::clamp(elapsedSec / budgetSec, 0.0, 2.0));

    const float prev = cpuLoadSmoothed.load(std::memory_order_relaxed);
    cpuLoadSmoothed.store(prev * 0.85f + load * 0.15f, std::memory_order_relaxed);

    const float prevPeak = cpuLoadPeak.load(std::memory_order_relaxed);
    if (load > prevPeak)
        cpuLoadPeak.store(load, std::memory_order_relaxed);
    else
        cpuLoadPeak.store(prevPeak * 0.995f, std::memory_order_relaxed);

    const uint32_t halOv = halDriver.consumeHalOverloads();
    if (load >= 0.98f || halOv > 0)
        xrunCount.fetch_add(std::max(1u, halOv), std::memory_order_relaxed);
}

void AudioEngine::processAudioBlock(const float* const* inputChannelData,
                                    int numInputChannels,
                                    float* const* outputChannelData,
                                    int numOutputChannels,
                                    int numSamples) noexcept {
    if (numSamples <= 0)
        return;

    audioEpoch.fetch_add(1, std::memory_order_seq_cst);

    for (int ch = 0; ch < numOutputChannels; ++ch) {
        if (outputChannelData != nullptr && outputChannelData[ch] != nullptr)
            juce::FloatVectorOperations::clear(outputChannelData[ch], numSamples);
    }

    RenderGraph* graph = activeGraph.load(std::memory_order_seq_cst);
    if (graph != nullptr && !graph->channels.empty()) {
        const double sr = currentSampleRate.load(std::memory_order_relaxed);
        masterPlayHead.beginBlock(sr);

        const int numChannels = static_cast<int>(graph->channels.size());
        if (parallelProcessingEnabled.load(std::memory_order_relaxed) &&
            numChannels >= 2 &&
            threadPool.isRunning()) {
            ParallelDispatchContext ctx{graph, inputChannelData, numInputChannels, numSamples};
            threadPool.dispatchAndWait(numChannels, &AudioEngine::processChannelTask, &ctx);
        } else {
            for (int i = 0; i < numChannels; ++i) {
                processSingleChannel(graph->channels[static_cast<size_t>(i)],
                                     inputChannelData,
                                     numInputChannels,
                                     numSamples);
            }
        }

        if (outputChannelData != nullptr && numOutputChannels > 0) {
            for (const auto& cc : graph->channels) {
                if (cc.outputRouting.mode == RoutingMode::None || cc.outputRouting.leftChannel < 0)
                    continue;

                const float* srcL = cc.workBuffer->getReadPointer(0);
                const float* srcR = cc.workBuffer->getReadPointer(1);

                if (cc.outputRouting.mode == RoutingMode::Mono) {
                    const int outIdx = cc.outputRouting.leftChannel;
                    if (outIdx >= 0 && outIdx < numOutputChannels && outputChannelData[outIdx] != nullptr) {
                        float* dst = outputChannelData[outIdx];
                        for (int i = 0; i < numSamples; ++i)
                            dst[i] += 0.5f * (srcL[i] + srcR[i]);
                    }
                } else if (cc.outputRouting.mode == RoutingMode::Stereo) {
                    const int outL = cc.outputRouting.leftChannel;
                    const int outR = cc.outputRouting.rightChannel >= 0 ? cc.outputRouting.rightChannel : outL + 1;
                    if (outL >= 0 && outL < numOutputChannels && outputChannelData[outL] != nullptr)
                        juce::FloatVectorOperations::add(outputChannelData[outL], srcL, numSamples);
                    if (outR >= 0 && outR < numOutputChannels && outputChannelData[outR] != nullptr)
                        juce::FloatVectorOperations::add(outputChannelData[outR], srcR, numSamples);
                }
            }

            for (int ch = 0; ch < numOutputChannels; ++ch) {
                float* dst = outputChannelData[ch];
                if (dst == nullptr)
                    continue;
                for (int i = 0; i < numSamples; ++i) {
                    if (!std::isfinite(dst[i]))
                        dst[i] = 0.0f;
                }
            }
        }

        masterPlayHead.advance(numSamples);
    }

    audioEpoch.fetch_add(1, std::memory_order_seq_cst);
}

void AudioEngine::processChannelTask(void* rawCtx, int channelIndex) noexcept {
    auto* ctx = static_cast<ParallelDispatchContext*>(rawCtx);
    processSingleChannel(ctx->graph->channels[static_cast<size_t>(channelIndex)],
                         ctx->inputChannelData,
                         ctx->numInputChannels,
                         ctx->numSamples);
}

void AudioEngine::processSingleChannel(CompiledChannel& ch,
                                       const float* const* inputChannelData,
                                       int numInputChannels,
                                       int numSamples) noexcept {
    if (ch.workBuffer == nullptr || ch.workBuffer->getNumSamples() < numSamples)
        return;

    float* workL = ch.workBuffer->getWritePointer(0);
    float* workR = ch.workBuffer->getWritePointer(1);

    if (inputChannelData != nullptr && ch.inputRouting.mode != RoutingMode::None && ch.inputRouting.leftChannel >= 0) {
        if (ch.inputRouting.mode == RoutingMode::Mono) {
            const int inIdx = ch.inputRouting.leftChannel;
            if (inIdx >= 0 && inIdx < numInputChannels && inputChannelData[inIdx] != nullptr) {
                juce::FloatVectorOperations::copy(workL, inputChannelData[inIdx], numSamples);
                juce::FloatVectorOperations::copy(workR, inputChannelData[inIdx], numSamples);
            } else {
                juce::FloatVectorOperations::clear(workL, numSamples);
                juce::FloatVectorOperations::clear(workR, numSamples);
            }
        } else {
            const int inL = ch.inputRouting.leftChannel;
            const int inR = ch.inputRouting.rightChannel >= 0 ? ch.inputRouting.rightChannel : inL + 1;

            if (inL >= 0 && inL < numInputChannels && inputChannelData[inL] != nullptr)
                juce::FloatVectorOperations::copy(workL, inputChannelData[inL], numSamples);
            else
                juce::FloatVectorOperations::clear(workL, numSamples);

            if (inR >= 0 && inR < numInputChannels && inputChannelData[inR] != nullptr)
                juce::FloatVectorOperations::copy(workR, inputChannelData[inR], numSamples);
            else
                juce::FloatVectorOperations::copy(workR, workL, numSamples);
        }
    } else {
        juce::FloatVectorOperations::clear(workL, numSamples);
        juce::FloatVectorOperations::clear(workR, numSamples);
    }

    for (auto& slot : ch.slots) {
        if (slot.instance == nullptr || slot.bypassed == nullptr || slot.scratchBuffer == nullptr)
            continue;
        if (slot.bypassed->load(std::memory_order_relaxed))
            continue;
        if (slot.scratchBuffer->getNumSamples() < numSamples)
            continue;

        const int totalCh = slot.scratchBuffer->getNumChannels();
        if (totalCh <= 0)
            continue;

        juce::FloatVectorOperations::copy(slot.scratchBuffer->getWritePointer(0), workL, numSamples);
        if (totalCh >= 2)
            juce::FloatVectorOperations::copy(slot.scratchBuffer->getWritePointer(1), workR, numSamples);

        for (int extra = 2; extra < totalCh; ++extra)
            juce::FloatVectorOperations::clear(slot.scratchBuffer->getWritePointer(extra), numSamples);

        slot.emptyMidi->clear();

        if (slot.totalIn == 1 && slot.totalOut == 1) {
            float* ptrs[1] = {slot.scratchBuffer->getWritePointer(0)};
            juce::AudioBuffer<float> monoProxy(ptrs, 1, numSamples);
            slot.instance->processBlock(monoProxy, *slot.emptyMidi);
            juce::FloatVectorOperations::copy(workL, ptrs[0], numSamples);
            juce::FloatVectorOperations::copy(workR, ptrs[0], numSamples);
        } else {
            const int activeCount = std::min(totalCh, std::max({2, slot.totalIn, slot.totalOut}));
            float* ptrs[32]{};
            const int clampedCount = std::min(activeCount, 32);
            for (int c = 0; c < clampedCount; ++c)
                ptrs[c] = slot.scratchBuffer->getWritePointer(c);

            juce::AudioBuffer<float> procProxy(ptrs, clampedCount, numSamples);
            slot.instance->processBlock(procProxy, *slot.emptyMidi);

            juce::FloatVectorOperations::copy(workL, ptrs[0], numSamples);
            if (clampedCount >= 2 && slot.totalOut >= 2)
                juce::FloatVectorOperations::copy(workR, ptrs[1], numSamples);
            else
                juce::FloatVectorOperations::copy(workR, ptrs[0], numSamples);
        }
    }

    const bool isMuted = ch.muted->load(std::memory_order_relaxed);
    const float gain = isMuted ? 0.0f : ch.gainLinear->load(std::memory_order_relaxed);
    if (gain == 0.0f) {
        juce::FloatVectorOperations::clear(workL, numSamples);
        juce::FloatVectorOperations::clear(workR, numSamples);
    } else if (gain != 1.0f) {
        juce::FloatVectorOperations::multiply(workL, gain, numSamples);
        juce::FloatVectorOperations::multiply(workR, gain, numSamples);
    }

    if (ch.delayLine != nullptr)
        ch.delayLine->process(*ch.workBuffer, numSamples, ch.compensationDelaySamples);

    const auto rangeL = juce::FloatVectorOperations::findMinAndMax(workL, numSamples);
    const auto rangeR = juce::FloatVectorOperations::findMinAndMax(workR, numSamples);
    const float pL = std::max(std::abs(rangeL.getStart()), std::abs(rangeL.getEnd()));
    const float pR = std::max(std::abs(rangeR.getStart()), std::abs(rangeR.getEnd()));

    if (std::isfinite(pL) && pL > ch.peakL->load(std::memory_order_relaxed))
        ch.peakL->store(pL, std::memory_order_relaxed);
    if (std::isfinite(pR) && pR > ch.peakR->load(std::memory_order_relaxed))
        ch.peakR->store(pR, std::memory_order_relaxed);
}

// -----------------------------------------------------------------------------
// Message-Thread Maintenance
// -----------------------------------------------------------------------------

void AudioEngine::handleAsyncUpdate() {
    if (latencyDirty.exchange(false, std::memory_order_acq_rel)) {
        rebuildRenderGraph();
    }
}

void AudioEngine::timerCallback() {
    reclaimRetiredGraphs(false);

    bool changed = false;
    for (const auto& ch : channels) {
        for (const auto& slot : ch->slots) {
            if (slot->instance != nullptr) {
                const int lat = std::max(0, slot->instance->getLatencySamples());
                if (lat != slot->reportedLatencySamples) {
                    changed = true;
                    break;
                }
            }
        }
        if (changed)
            break;
    }

    if (changed)
        rebuildRenderGraph();
}

AudioEngine::ChannelModel* AudioEngine::findChannel(uint64_t channelId) const {
    for (const auto& ch : channels) {
        if (ch->channelId == channelId)
            return ch.get();
    }
    return nullptr;
}

AudioEngine::PluginSlotModel* AudioEngine::findSlot(ChannelModel& ch, uint64_t slotId) const {
    for (const auto& slot : ch.slots) {
        if (slot->slotId == slotId)
            return slot.get();
    }
    return nullptr;
}

} // namespace plugit
