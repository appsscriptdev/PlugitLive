#include "ChannelRackComponent.h"
#include <algorithm>

namespace plugit {

ChannelRackComponent::ChannelRackComponent(AudioEngine& eng, PluginCacheManager& cacheMgr)
    : engine(eng), cache(cacheMgr) {
    addAndMakeVisible(viewport);
    viewport.setViewedComponent(&stripHost, false);
    viewport.setScrollBarsShown(false, true);
}

void ChannelRackComponent::rebuildFromEngine() {
    const auto snapshot = engine.getChannelsSnapshot();
    const auto inputNames = engine.getInputChannelNames();
    const auto outputNames = engine.getOutputChannelNames();
    const int globalMax = engine.getGlobalMaxLatencySamples();
    const double sr = engine.getSampleRate();

    bool needsRebuild = (strips.size() != snapshot.size());
    if (!needsRebuild) {
        for (size_t i = 0; i < snapshot.size(); ++i) {
            if (strips[i]->getChannelId() != snapshot[i].channelId) {
                needsRebuild = true;
                break;
            }
        }
    }

    if (needsRebuild) {
        strips.clear();
        stripHost.removeAllChildren();
        for (const auto& info : snapshot) {
            auto strip = std::make_unique<ChannelStripComponent>(engine, cache, info.channelId);
            strip->onOpenPluginEditor = [this](uint64_t chId, uint64_t sId, juce::AudioPluginInstance* inst, const juce::String& title) {
                if (onOpenPluginEditor)
                    onOpenPluginEditor(chId, sId, inst, title);
            };
            stripHost.addAndMakeVisible(*strip);
            strips.push_back(std::move(strip));
        }
    }

    const int total = static_cast<int>(snapshot.size());
    for (int i = 0; i < total; ++i) {
        strips[static_cast<size_t>(i)]->updateFromInfo(
            snapshot[static_cast<size_t>(i)],
            i,
            total,
            inputNames,
            outputNames,
            globalMax,
            sr);
    }

    resized();
}

void ChannelRackComponent::resized() {
    viewport.setBounds(getLocalBounds());

    const int pad = 8;
    const int gap = 8;
    const int h = std::max(340, viewport.getMaximumVisibleHeight() - pad * 2);
    const int w = std::max(viewport.getWidth(),
                           pad * 2 + static_cast<int>(strips.size()) * (ChannelStripComponent::kStripWidth + gap));

    stripHost.setSize(w, std::max(viewport.getMaximumVisibleHeight(), h + pad * 2));

    int x = pad;
    for (auto& s : strips) {
        s->setBounds(x, pad, ChannelStripComponent::kStripWidth, h);
        x += ChannelStripComponent::kStripWidth + gap;
    }
}

void ChannelRackComponent::paintOverChildren(juce::Graphics& g) {
    if (dropInsertIndex < 0)
        return;

    const int pad = 8;
    const int gap = 8;
    const int scrollX = viewport.getViewPositionX();
    const int lineX = pad + dropInsertIndex * (ChannelStripComponent::kStripWidth + gap) - gap / 2 - scrollX;

    g.setColour(theme::accent);
    g.fillRect(lineX - 2, 8, 4, getHeight() - 16);
}

bool ChannelRackComponent::isInterestedInDragSource(const SourceDetails& dragSourceDetails) {
    return dragSourceDetails.description.toString().startsWith("channel:");
}

void ChannelRackComponent::itemDragEnter(const SourceDetails& dragSourceDetails) {
    itemDragMove(dragSourceDetails);
}

void ChannelRackComponent::itemDragMove(const SourceDetails& dragSourceDetails) {
    dropInsertIndex = computeInsertIndex(dragSourceDetails.localPosition);
    repaint();
}

void ChannelRackComponent::itemDragExit(const SourceDetails&) {
    dropInsertIndex = -1;
    repaint();
}

void ChannelRackComponent::itemDropped(const SourceDetails& dragSourceDetails) {
    const juce::String desc = dragSourceDetails.description.toString();
    const int insertPos = computeInsertIndex(dragSourceDetails.localPosition);
    dropInsertIndex = -1;
    repaint();

    if (!desc.startsWith("channel:"))
        return;

    const uint64_t chId = static_cast<uint64_t>(desc.fromFirstOccurrenceOf("channel:", false, false).getLargeIntValue());
    int fromIndex = -1;
    for (size_t i = 0; i < strips.size(); ++i) {
        if (strips[i]->getChannelId() == chId) {
            fromIndex = static_cast<int>(i);
            break;
        }
    }

    if (fromIndex < 0 || strips.empty())
        return;

    int toIndex = (insertPos > fromIndex) ? (insertPos - 1) : insertPos;
    toIndex = std::clamp(toIndex, 0, static_cast<int>(strips.size()) - 1);
    if (toIndex != fromIndex)
        engine.moveChannel(fromIndex, toIndex);
}

int ChannelRackComponent::computeInsertIndex(juce::Point<int> localPosInRack) const {
    const int xInHost = localPosInRack.x + viewport.getViewPositionX();
    const int pad = 8;
    const int step = ChannelStripComponent::kStripWidth + 8;
    const int idx = (xInHost - pad + ChannelStripComponent::kStripWidth / 2) / step;
    return std::clamp(idx, 0, static_cast<int>(strips.size()));
}

} // namespace plugit
