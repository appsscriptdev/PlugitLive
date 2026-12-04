#include "SessionManager.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace plugit {

SessionManager::SessionManager(AudioEngine& eng) : engine(eng) {
    engine.addChangeListener(this);
}

SessionManager::~SessionManager() {
    aliveFlag->store(false, std::memory_order_release);
    stopPeriodicAutoSave();
    engine.removeChangeListener(this);
}

void SessionManager::changeListenerCallback(juce::ChangeBroadcaster* source) {
    if (source == &engine && !suppressEngineDirty) {
        dirty = true;
        sendChangeMessage();
    }
}

void SessionManager::timerCallback() {
    autoSaveNow();
}

void SessionManager::markDirty() {
    if (!dirty) {
        dirty = true;
        sendChangeMessage();
    }
}

juce::File SessionManager::getAutoSaveFile() const {
    if (autoSaveFileOverride != juce::File())
        return autoSaveFileOverride;

    auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                   .getChildFile("Application Support")
                   .getChildFile("PlugitLive");
    dir.createDirectory();
    return dir.getChildFile("AutoSave.plugitlive");
}

void SessionManager::setAutoSaveFile(const juce::File& file) {
    autoSaveFileOverride = file;
}

bool SessionManager::hasAutoSaveFile() const {
    return getAutoSaveFile().existsAsFile();
}

juce::String SessionManager::getSessionDisplayName() const {
    if (currentSessionFile.existsAsFile() || currentSessionFile.getFullPathName().isNotEmpty())
        return currentSessionFile.getFileNameWithoutExtension();
    return "Untitled Session";
}

// -----------------------------------------------------------------------------
// Parameter Inspection & Scoped Snapshots
// -----------------------------------------------------------------------------

std::vector<SnapshotParameterEntry> SessionManager::inspectPluginParameters(juce::AudioProcessor& proc) {
    std::vector<SnapshotParameterEntry> result;
    const auto& params = proc.getParameters();
    result.reserve(static_cast<size_t>(params.size()));

    for (int i = 0; i < params.size(); ++i) {
        auto* p = params[i];
        if (p == nullptr)
            continue;

        SnapshotParameterEntry entry;
        entry.parameterIndex = i;
        if (auto* hosted = dynamic_cast<juce::HostedAudioProcessorParameter*>(p))
            entry.paramId = hosted->getParameterID();
        else if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            entry.paramId = withId->paramID;
        entry.paramName = p->getName(128);
        entry.normalizedValue = p->getValue();
        entry.displayValue = p->getCurrentValueAsText();
        result.push_back(std::move(entry));
    }

    return result;
}

SnapshotScopeSpec SessionManager::buildFullSessionScope() const {
    SnapshotScopeSpec spec;
    const auto channels = engine.getChannelsSnapshot();
    for (const auto& ch : channels) {
        spec.channelMixSpecs.push_back({ch.channelId, true, true});
        for (const auto& slot : ch.slots) {
            if (slot.hasPlugin) {
                spec.slotSpecs.push_back({ch.channelId, slot.slotId, SlotSnapshotMode::FullState, true, {}});
            }
        }
    }
    return spec;
}

SnapshotScopeSpec SessionManager::scopeFromSnapshot(uint64_t snapshotId) const {
    SnapshotScopeSpec spec;
    const auto* snap = findSnapshot(snapshotId);
    if (snap == nullptr)
        return spec;

    for (const auto& m : snap->channelMixScopes) {
        spec.channelMixSpecs.push_back({m.channelId, m.includeGain, m.includeMute});
    }
    for (const auto& s : snap->slotScopes) {
        SnapshotSlotSpec ss;
        ss.channelId = s.channelId;
        ss.slotId = s.slotId;
        ss.mode = s.mode;
        ss.includeBypass = s.includeBypass;
        for (const auto& p : s.parameters)
            ss.parameterIndices.push_back(p.parameterIndex);
        spec.slotSpecs.push_back(std::move(ss));
    }
    return spec;
}

SessionSnapshot SessionManager::buildSnapshotFromScope(uint64_t id,
                                                       const juce::String& name,
                                                       const SnapshotScopeSpec& scope) const {
    SessionSnapshot snap;
    snap.snapshotId = id;
    snap.name = name.trim().isNotEmpty() ? name.trim() : ("Snapshot " + juce::String(id));

    const auto channels = engine.getChannelsSnapshot();
    auto findChannelIdx = [&](uint64_t chId) -> int {
        for (size_t i = 0; i < channels.size(); ++i) {
            if (channels[i].channelId == chId)
                return static_cast<int>(i);
        }
        return -1;
    };

    for (const auto& ms : scope.channelMixSpecs) {
        if (!ms.includeGain && !ms.includeMute)
            continue;
        const int chIdx = findChannelIdx(ms.channelId);
        if (chIdx < 0)
            continue;

        const auto& ci = channels[static_cast<size_t>(chIdx)];
        SnapshotChannelMixScope m;
        m.channelId = ms.channelId;
        m.channelIndex = chIdx;
        m.includeGain = ms.includeGain;
        m.gainLinear = ci.gainLinear;
        m.includeMute = ms.includeMute;
        m.muted = ci.muted;
        snap.channelMixScopes.push_back(std::move(m));
    }

    for (const auto& ss : scope.slotSpecs) {
        if (ss.mode == SlotSnapshotMode::None && !ss.includeBypass)
            continue;

        const int chIdx = findChannelIdx(ss.channelId);
        if (chIdx < 0)
            continue;

        const auto& ci = channels[static_cast<size_t>(chIdx)];
        int slotIdx = -1;
        for (size_t si = 0; si < ci.slots.size(); ++si) {
            if (ci.slots[si].slotId == ss.slotId) {
                slotIdx = static_cast<int>(si);
                break;
            }
        }
        if (slotIdx < 0)
            continue;

        const auto& slotInfo = ci.slots[static_cast<size_t>(slotIdx)];
        auto* inst = engine.getPluginInstance(ss.channelId, ss.slotId);
        if (inst == nullptr && ss.mode != SlotSnapshotMode::None)
            continue;

        SnapshotSlotScope s;
        s.channelId = ss.channelId;
        s.channelIndex = chIdx;
        s.slotId = ss.slotId;
        s.slotIndex = slotIdx;
        s.pluginName = slotInfo.description.name.isNotEmpty()
                           ? slotInfo.description.name
                           : (inst ? inst->getName() : juce::String());
        s.pluginUid = juce::String(slotInfo.description.uniqueId);
        s.mode = ss.mode;
        s.includeBypass = ss.includeBypass;
        s.bypassed = slotInfo.bypassed;

        if (ss.mode == SlotSnapshotMode::FullState && inst != nullptr) {
            inst->getStateInformation(s.fullStateBlob);
        } else if (ss.mode == SlotSnapshotMode::SelectedParams && inst != nullptr) {
            const auto allParams = inspectPluginParameters(*inst);
            for (int targetIdx : ss.parameterIndices) {
                if (targetIdx >= 0 && targetIdx < static_cast<int>(allParams.size()))
                    s.parameters.push_back(allParams[static_cast<size_t>(targetIdx)]);
            }
            if (s.parameters.empty() && !s.includeBypass)
                continue;
        }

        snap.slotScopes.push_back(std::move(s));
    }

    return snap;
}

uint64_t SessionManager::captureSnapshot(const juce::String& name, const SnapshotScopeSpec& scope) {
    const uint64_t id = nextSnapshotId++;
    snapshots.push_back(buildSnapshotFromScope(id, name, scope));
    activeSnapshotId = id;
    dirty = true;
    sendChangeMessage();
    return id;
}

bool SessionManager::updateSnapshot(uint64_t snapshotId,
                                    const SnapshotScopeSpec* newScope,
                                    const juce::String* newName) {
    for (auto& existing : snapshots) {
        if (existing.snapshotId == snapshotId) {
            const SnapshotScopeSpec effectiveScope = newScope != nullptr ? *newScope : scopeFromSnapshot(snapshotId);
            const juce::String effectiveName = newName != nullptr ? *newName : existing.name;
            existing = buildSnapshotFromScope(snapshotId, effectiveName, effectiveScope);
            activeSnapshotId = snapshotId;
            dirty = true;
            sendChangeMessage();
            return true;
        }
    }
    return false;
}

bool SessionManager::renameSnapshot(uint64_t snapshotId, const juce::String& newName) {
    const juce::String trimmed = newName.trim();
    if (trimmed.isEmpty())
        return false;
    for (auto& s : snapshots) {
        if (s.snapshotId == snapshotId) {
            s.name = trimmed;
            dirty = true;
            sendChangeMessage();
            return true;
        }
    }
    return false;
}

bool SessionManager::deleteSnapshot(uint64_t snapshotId) {
    auto it = std::find_if(snapshots.begin(), snapshots.end(),
                           [snapshotId](const auto& s) { return s.snapshotId == snapshotId; });
    if (it == snapshots.end())
        return false;

    snapshots.erase(it);
    if (activeSnapshotId == snapshotId)
        activeSnapshotId = 0;
    dirty = true;
    sendChangeMessage();
    return true;
}

const SessionSnapshot* SessionManager::findSnapshot(uint64_t snapshotId) const {
    for (const auto& s : snapshots) {
        if (s.snapshotId == snapshotId)
            return &s;
    }
    return nullptr;
}

bool SessionManager::recallSnapshot(uint64_t snapshotId) {
    const auto* snap = findSnapshot(snapshotId);
    if (snap == nullptr)
        return false;

    const auto channels = engine.getChannelsSnapshot();

    auto resolveChannel = [&](uint64_t id, int fallbackIdx) -> const AudioEngine::ChannelInfo* {
        for (const auto& ch : channels) {
            if (ch.channelId == id)
                return &ch;
        }
        if (fallbackIdx >= 0 && fallbackIdx < static_cast<int>(channels.size()))
            return &channels[static_cast<size_t>(fallbackIdx)];
        return nullptr;
    };

    auto resolveSlot = [&](const AudioEngine::ChannelInfo& ch, uint64_t sId, int fallbackIdx) -> const AudioEngine::SlotInfo* {
        for (const auto& s : ch.slots) {
            if (s.slotId == sId)
                return &s;
        }
        if (fallbackIdx >= 0 && fallbackIdx < static_cast<int>(ch.slots.size()))
            return &ch.slots[static_cast<size_t>(fallbackIdx)];
        return nullptr;
    };

    suppressEngineDirty = true;

    for (const auto& ms : snap->channelMixScopes) {
        if (const auto* ch = resolveChannel(ms.channelId, ms.channelIndex)) {
            if (ms.includeGain)
                engine.setChannelGain(ch->channelId, ms.gainLinear);
            if (ms.includeMute)
                engine.setChannelMuted(ch->channelId, ms.muted);
        }
    }

    bool graphNeedsRebuild = false;

    for (const auto& ss : snap->slotScopes) {
        const auto* ch = resolveChannel(ss.channelId, ss.channelIndex);
        if (ch == nullptr)
            continue;
        const auto* slot = resolveSlot(*ch, ss.slotId, ss.slotIndex);
        if (slot == nullptr)
            continue;

        if (ss.includeBypass) {
            engine.setSlotBypassed(ch->channelId, slot->slotId, ss.bypassed);
        }

        auto* inst = engine.getPluginInstance(ch->channelId, slot->slotId);
        if (inst == nullptr)
            continue;

        // Verify plugin identity matches (if recorded) so we never apply state to a different plugin
        if (ss.pluginName.isNotEmpty()) {
            const juce::String liveName = slot->description.name.isNotEmpty()
                                              ? slot->description.name
                                              : inst->getName();
            const juce::String liveUid = juce::String(slot->description.uniqueId);
            const bool uidMatch = (ss.pluginUid != "0" && ss.pluginUid.isNotEmpty() && ss.pluginUid == liveUid);
            const bool nameMatch = (ss.pluginName == liveName);
            if (!uidMatch && !nameMatch)
                continue;
        }

        if (ss.mode == SlotSnapshotMode::FullState && ss.fullStateBlob.getSize() > 0) {
            inst->setStateInformation(ss.fullStateBlob.getData(), static_cast<int>(ss.fullStateBlob.getSize()));
            graphNeedsRebuild = true;
        } else if (ss.mode == SlotSnapshotMode::SelectedParams) {
            const auto& params = inst->getParameters();
            for (const auto& entry : ss.parameters) {
                juce::AudioProcessorParameter* targetParam = nullptr;

                if (entry.paramId.isNotEmpty()) {
                    for (auto* p : params) {
                        if (auto* hosted = dynamic_cast<juce::HostedAudioProcessorParameter*>(p)) {
                            if (hosted->getParameterID() == entry.paramId) {
                                targetParam = p;
                                break;
                            }
                        } else if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p)) {
                            if (withId->paramID == entry.paramId) {
                                targetParam = p;
                                break;
                            }
                        }
                    }
                }
                if (targetParam == nullptr && entry.paramName.isNotEmpty()) {
                    for (auto* p : params) {
                        if (p != nullptr && p->getName(128) == entry.paramName) {
                            targetParam = p;
                            break;
                        }
                    }
                }
                if (targetParam == nullptr &&
                    entry.parameterIndex >= 0 &&
                    entry.parameterIndex < params.size()) {
                    targetParam = params[entry.parameterIndex];
                }

                if (targetParam != nullptr) {
                    targetParam->beginChangeGesture();
                    targetParam->setValueNotifyingHost(std::clamp(entry.normalizedValue, 0.0f, 1.0f));
                    targetParam->endChangeGesture();
                }
            }
        }
    }

    if (graphNeedsRebuild)
        engine.rebuildRenderGraph();

    activeSnapshotId = snapshotId;
    suppressEngineDirty = false;
    sendChangeMessage();
    return true;
}

// -----------------------------------------------------------------------------
// Session XML Serialization, Save / Load & Auto-Save
// -----------------------------------------------------------------------------

juce::String SessionManager::modeToString(SlotSnapshotMode m) {
    switch (m) {
        case SlotSnapshotMode::FullState: return "FullState";
        case SlotSnapshotMode::SelectedParams: return "SelectedParams";
        case SlotSnapshotMode::None: default: return "None";
    }
}

SlotSnapshotMode SessionManager::stringToMode(const juce::String& s) {
    if (s.equalsIgnoreCase("FullState"))
        return SlotSnapshotMode::FullState;
    if (s.equalsIgnoreCase("SelectedParams"))
        return SlotSnapshotMode::SelectedParams;
    return SlotSnapshotMode::None;
}

std::unique_ptr<juce::XmlElement> SessionManager::serializeSessionToXml() const {
    auto root = std::make_unique<juce::XmlElement>("PLUGITLIVE_SESSION");
    root->setAttribute("version", 1);
    root->setAttribute("bpm", engine.getBpm());
    root->setAttribute("activeSnapshotId", juce::String(static_cast<juce::int64>(activeSnapshotId)));
    if (currentSessionFile.getFullPathName().isNotEmpty())
        root->setAttribute("sourceFile", currentSessionFile.getFullPathName());

    auto* channelsEl = root->createNewChildElement("CHANNELS");
    const auto channels = engine.getChannelsSnapshot();
    for (const auto& ch : channels) {
        auto* chEl = channelsEl->createNewChildElement("CHANNEL");
        chEl->setAttribute("id", juce::String(static_cast<juce::int64>(ch.channelId)));
        chEl->setAttribute("name", ch.name);
        chEl->setAttribute("inMode", static_cast<int>(ch.inputRouting.mode));
        chEl->setAttribute("inL", ch.inputRouting.leftChannel);
        chEl->setAttribute("inR", ch.inputRouting.rightChannel);
        chEl->setAttribute("outMode", static_cast<int>(ch.outputRouting.mode));
        chEl->setAttribute("outL", ch.outputRouting.leftChannel);
        chEl->setAttribute("outR", ch.outputRouting.rightChannel);
        chEl->setAttribute("gain", static_cast<double>(ch.gainLinear));
        chEl->setAttribute("muted", ch.muted);

        for (const auto& slot : ch.slots) {
            auto* slotEl = chEl->createNewChildElement("SLOT");
            slotEl->setAttribute("id", juce::String(static_cast<juce::int64>(slot.slotId)));
            slotEl->setAttribute("bypassed", slot.bypassed);

            if (slot.hasPlugin) {
                if (auto descXml = slot.description.createXml())
                    slotEl->addChildElement(descXml.release());

                juce::MemoryBlock stateBlob;
                if (engine.getSlotState(ch.channelId, slot.slotId, stateBlob) && stateBlob.getSize() > 0) {
                    auto* stateEl = slotEl->createNewChildElement("STATE");
                    stateEl->setAttribute("base64", stateBlob.toBase64Encoding());
                }
            }
        }
    }

    auto* snapsEl = root->createNewChildElement("SNAPSHOTS");
    for (const auto& snap : snapshots) {
        auto* sEl = snapsEl->createNewChildElement("SNAPSHOT");
        sEl->setAttribute("id", juce::String(static_cast<juce::int64>(snap.snapshotId)));
        sEl->setAttribute("name", snap.name);

        for (const auto& mix : snap.channelMixScopes) {
            auto* mEl = sEl->createNewChildElement("MIX_SCOPE");
            mEl->setAttribute("channelId", juce::String(static_cast<juce::int64>(mix.channelId)));
            mEl->setAttribute("channelIndex", mix.channelIndex);
            mEl->setAttribute("includeGain", mix.includeGain);
            mEl->setAttribute("gain", static_cast<double>(mix.gainLinear));
            mEl->setAttribute("includeMute", mix.includeMute);
            mEl->setAttribute("muted", mix.muted);
        }

        for (const auto& ss : snap.slotScopes) {
            auto* ssEl = sEl->createNewChildElement("SLOT_SCOPE");
            ssEl->setAttribute("channelId", juce::String(static_cast<juce::int64>(ss.channelId)));
            ssEl->setAttribute("channelIndex", ss.channelIndex);
            ssEl->setAttribute("slotId", juce::String(static_cast<juce::int64>(ss.slotId)));
            ssEl->setAttribute("slotIndex", ss.slotIndex);
            ssEl->setAttribute("pluginName", ss.pluginName);
            ssEl->setAttribute("pluginUid", ss.pluginUid);
            ssEl->setAttribute("mode", modeToString(ss.mode));
            ssEl->setAttribute("includeBypass", ss.includeBypass);
            ssEl->setAttribute("bypassed", ss.bypassed);

            if (ss.mode == SlotSnapshotMode::FullState && ss.fullStateBlob.getSize() > 0) {
                auto* stEl = ssEl->createNewChildElement("STATE");
                stEl->setAttribute("base64", ss.fullStateBlob.toBase64Encoding());
            } else if (ss.mode == SlotSnapshotMode::SelectedParams) {
                for (const auto& p : ss.parameters) {
                    auto* pEl = ssEl->createNewChildElement("PARAM");
                    pEl->setAttribute("index", p.parameterIndex);
                    pEl->setAttribute("paramId", p.paramId);
                    pEl->setAttribute("name", p.paramName);
                    pEl->setAttribute("value", static_cast<double>(p.normalizedValue));
                    pEl->setAttribute("display", p.displayValue);
                }
            }
        }
    }

    return root;
}

bool SessionManager::deserializeSessionFromXml(const juce::XmlElement& xml,
                                               bool isAutoSaveRestore,
                                               PluginFactoryFn syncFactory,
                                               std::function<void(bool)> onComplete) {
    if (!xml.hasTagName("PLUGITLIVE_SESSION")) {
        if (onComplete)
            onComplete(false);
        return false;
    }

    suppressEngineDirty = true;
    engine.clearAllChannels();
    snapshots.clear();
    nextSnapshotId = 1;
    activeSnapshotId = 0;

    if (xml.hasAttribute("bpm"))
        engine.setBpm(xml.getDoubleAttribute("bpm", 120.0));

    if (isAutoSaveRestore) {
        const juce::String srcPath = xml.getStringAttribute("sourceFile");
        if (srcPath.isNotEmpty() && juce::File(srcPath).existsAsFile())
            currentSessionFile = juce::File(srcPath);
        else
            currentSessionFile = juce::File();
    }

    struct PendingPluginLoad {
        uint64_t channelId = 0;
        uint64_t slotId = 0;
        juce::PluginDescription desc;
        juce::MemoryBlock state;
        bool bypassed = false;
    };
    std::vector<PendingPluginLoad> pendingLoads;

    if (auto* channelsEl = xml.getChildByName("CHANNELS")) {
        for (auto* chEl : channelsEl->getChildIterator()) {
            if (!chEl->hasTagName("CHANNEL"))
                continue;

            const uint64_t chId = static_cast<uint64_t>(chEl->getIntAttribute("id", 0));
            const juce::String name = chEl->getStringAttribute("name", "Ch");

            std::vector<uint64_t> slotIds;
            for (auto* slotEl : chEl->getChildIterator()) {
                if (slotEl->hasTagName("SLOT"))
                    slotIds.push_back(static_cast<uint64_t>(slotEl->getIntAttribute("id", 0)));
            }
            if (slotIds.empty())
                slotIds.push_back(0);

            const uint64_t actualChId = engine.addChannelWithId(chId, name, slotIds);

            ChannelRouting inR{
                static_cast<RoutingMode>(chEl->getIntAttribute("inMode", 0)),
                chEl->getIntAttribute("inL", -1),
                chEl->getIntAttribute("inR", -1)
            };
            ChannelRouting outR{
                static_cast<RoutingMode>(chEl->getIntAttribute("outMode", 0)),
                chEl->getIntAttribute("outL", -1),
                chEl->getIntAttribute("outR", -1)
            };
            engine.setChannelInputRouting(actualChId, inR);
            engine.setChannelOutputRouting(actualChId, outR);
            engine.setChannelGain(actualChId, static_cast<float>(chEl->getDoubleAttribute("gain", 1.0)));
            engine.setChannelMuted(actualChId, chEl->getBoolAttribute("muted", false));

            const auto snapCh = engine.getChannelsSnapshot();
            std::vector<uint64_t> resolvedSlotIds;
            for (const auto& sci : snapCh) {
                if (sci.channelId == actualChId) {
                    for (const auto& ssi : sci.slots)
                        resolvedSlotIds.push_back(ssi.slotId);
                    break;
                }
            }

            int slotCounter = 0;
            for (auto* slotEl : chEl->getChildIterator()) {
                if (!slotEl->hasTagName("SLOT"))
                    continue;
                if (slotCounter >= static_cast<int>(resolvedSlotIds.size()))
                    break;

                const uint64_t actualSlotId = resolvedSlotIds[static_cast<size_t>(slotCounter++)];
                const bool bypassed = slotEl->getBoolAttribute("bypassed", false);

                if (auto* pluginEl = slotEl->getChildByName("PLUGIN")) {
                    juce::PluginDescription desc;
                    if (desc.loadFromXml(*pluginEl)) {
                        juce::MemoryBlock stateBlob;
                        if (auto* stateEl = slotEl->getChildByName("STATE"))
                            stateBlob.fromBase64Encoding(stateEl->getStringAttribute("base64"));

                        pendingLoads.push_back({actualChId, actualSlotId, desc, std::move(stateBlob), bypassed});
                    }
                }
            }
        }
    }

    if (auto* snapsEl = xml.getChildByName("SNAPSHOTS")) {
        for (auto* sEl : snapsEl->getChildIterator()) {
            if (!sEl->hasTagName("SNAPSHOT"))
                continue;

            SessionSnapshot snap;
            snap.snapshotId = static_cast<uint64_t>(sEl->getIntAttribute("id", 0));
            if (snap.snapshotId == 0)
                snap.snapshotId = nextSnapshotId++;
            else
                nextSnapshotId = std::max(nextSnapshotId, snap.snapshotId + 1);
            snap.name = sEl->getStringAttribute("name", "Snapshot");

            for (auto* child : sEl->getChildIterator()) {
                if (child->hasTagName("MIX_SCOPE")) {
                    SnapshotChannelMixScope mix;
                    mix.channelId = static_cast<uint64_t>(child->getIntAttribute("channelId", 0));
                    mix.channelIndex = child->getIntAttribute("channelIndex", -1);
                    mix.includeGain = child->getBoolAttribute("includeGain", false);
                    mix.gainLinear = static_cast<float>(child->getDoubleAttribute("gain", 1.0));
                    mix.includeMute = child->getBoolAttribute("includeMute", false);
                    mix.muted = child->getBoolAttribute("muted", false);
                    snap.channelMixScopes.push_back(std::move(mix));
                } else if (child->hasTagName("SLOT_SCOPE")) {
                    SnapshotSlotScope ss;
                    ss.channelId = static_cast<uint64_t>(child->getIntAttribute("channelId", 0));
                    ss.channelIndex = child->getIntAttribute("channelIndex", -1);
                    ss.slotId = static_cast<uint64_t>(child->getIntAttribute("slotId", 0));
                    ss.slotIndex = child->getIntAttribute("slotIndex", -1);
                    ss.pluginName = child->getStringAttribute("pluginName");
                    ss.pluginUid = child->getStringAttribute("pluginUid");
                    ss.mode = stringToMode(child->getStringAttribute("mode", "None"));
                    ss.includeBypass = child->getBoolAttribute("includeBypass", false);
                    ss.bypassed = child->getBoolAttribute("bypassed", false);

                    if (auto* stEl = child->getChildByName("STATE"))
                        ss.fullStateBlob.fromBase64Encoding(stEl->getStringAttribute("base64"));

                    for (auto* pEl : child->getChildIterator()) {
                        if (!pEl->hasTagName("PARAM"))
                            continue;
                        SnapshotParameterEntry pe;
                        pe.parameterIndex = pEl->getIntAttribute("index", -1);
                        pe.paramId = pEl->getStringAttribute("paramId");
                        pe.paramName = pEl->getStringAttribute("name");
                        pe.normalizedValue = static_cast<float>(pEl->getDoubleAttribute("value", 0.0));
                        pe.displayValue = pEl->getStringAttribute("display");
                        ss.parameters.push_back(std::move(pe));
                    }

                    snap.slotScopes.push_back(std::move(ss));
                }
            }

            snapshots.push_back(std::move(snap));
        }
    }

    activeSnapshotId = static_cast<uint64_t>(xml.getIntAttribute("activeSnapshotId", 0));

    if (pendingLoads.empty()) {
        dirty = isAutoSaveRestore && currentSessionFile.getFullPathName().isEmpty();
        suppressEngineDirty = false;
        sendChangeMessage();
        if (onComplete)
            onComplete(true);
        return true;
    }

    if (syncFactory != nullptr) {
        for (const auto& p : pendingLoads) {
            if (auto inst = syncFactory(p.desc)) {
                const juce::MemoryBlock* statePtr = p.state.getSize() > 0 ? &p.state : nullptr;
                engine.loadPluginInstance(p.channelId, p.slotId, std::move(inst), p.desc, statePtr, p.bypassed);
            }
        }
        dirty = isAutoSaveRestore && currentSessionFile.getFullPathName().isEmpty();
        suppressEngineDirty = false;
        sendChangeMessage();
        if (onComplete)
            onComplete(true);
        return true;
    }

    auto alive = aliveFlag;
    auto remaining = std::make_shared<std::atomic<int>>(static_cast<int>(pendingLoads.size()));
    for (auto& p : pendingLoads) {
        engine.loadPluginAsyncWithState(
            p.channelId,
            p.slotId,
            p.desc,
            std::move(p.state),
            p.bypassed,
            [this, alive, remaining, isAutoSaveRestore, onComplete](bool, const juce::String&) {
                if (!alive->load(std::memory_order_acquire))
                    return;
                if (remaining->fetch_sub(1, std::memory_order_acq_rel) == 1) {
                    dirty = isAutoSaveRestore && currentSessionFile.getFullPathName().isEmpty();
                    suppressEngineDirty = false;
                    sendChangeMessage();
                    if (onComplete)
                        onComplete(true);
                }
            });
    }

    return true;
}

void SessionManager::newSession() {
    suppressEngineDirty = true;
    engine.clearAllChannels();
    snapshots.clear();
    nextSnapshotId = 1;
    activeSnapshotId = 0;
    currentSessionFile = juce::File();

    const auto ch1 = engine.addChannel("Ch 1", 4);
    engine.setChannelInputRouting(ch1, {RoutingMode::Stereo, 0, 1});
    engine.setChannelOutputRouting(ch1, {RoutingMode::Stereo, 0, 1});

    const auto ch2 = engine.addChannel("Ch 2", 4);
    engine.setChannelInputRouting(ch2, {RoutingMode::None, -1, -1});
    engine.setChannelOutputRouting(ch2, {RoutingMode::Stereo, 0, 1});

    dirty = false;
    suppressEngineDirty = false;
    sendChangeMessage();
}

bool SessionManager::saveSessionToFile(const juce::File& file, bool updateCurrentFile) {
    if (file == juce::File())
        return false;

    file.getParentDirectory().createDirectory();

    const juce::File previousFile = currentSessionFile;
    if (updateCurrentFile)
        currentSessionFile = file;

    auto xml = serializeSessionToXml();
    if (xml == nullptr) {
        currentSessionFile = previousFile;
        return false;
    }

    const juce::File tmp = file.getSiblingFile(file.getFileName() + ".tmp");
    const bool ok = xml->writeTo(tmp) && tmp.moveFileTo(file);
    if (!ok) {
        tmp.deleteFile();
        currentSessionFile = previousFile;
        return false;
    }

    if (updateCurrentFile) {
        dirty = false;
        sendChangeMessage();
    }
    return true;
}

bool SessionManager::loadSessionFromFile(const juce::File& file,
                                         bool isAutoSaveRestore,
                                         std::function<void(bool)> onComplete) {
    if (!file.existsAsFile()) {
        if (onComplete)
            onComplete(false);
        return false;
    }

    auto xml = juce::XmlDocument::parse(file);
    if (xml == nullptr) {
        if (onComplete)
            onComplete(false);
        return false;
    }

    if (!isAutoSaveRestore)
        currentSessionFile = file;

    return deserializeSessionFromXml(*xml, isAutoSaveRestore, nullptr, std::move(onComplete));
}

bool SessionManager::autoSaveNow() {
    return saveSessionToFile(getAutoSaveFile(), false);
}

bool SessionManager::restoreAutoSave(std::function<void(bool)> onComplete) {
    return loadSessionFromFile(getAutoSaveFile(), true, std::move(onComplete));
}

void SessionManager::startPeriodicAutoSave(int intervalMs) {
    startTimer(std::max(5000, intervalMs));
}

void SessionManager::stopPeriodicAutoSave() {
    stopTimer();
}

} // namespace plugit
