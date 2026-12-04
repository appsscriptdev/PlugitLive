#pragma once

#include "ChannelStripComponent.h"
#include "../engine/AudioEngine.h"
#include "../plugins/PluginCacheManager.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <vector>

namespace plugit {

/**
 * Horizontally scrollable rack of flexible ChannelStripComponents supporting
 * drag-and-drop reordering.
 */
class ChannelRackComponent final : public juce::Component,
                                   public juce::DragAndDropContainer,
                                   public juce::DragAndDropTarget {
public:
    ChannelRackComponent(AudioEngine& engine, PluginCacheManager& cache);

    void rebuildFromEngine();
    void resized() override;
    void paintOverChildren(juce::Graphics& g) override;

    // DragAndDropTarget
    bool isInterestedInDragSource(const SourceDetails& dragSourceDetails) override;
    void itemDragEnter(const SourceDetails& dragSourceDetails) override;
    void itemDragMove(const SourceDetails& dragSourceDetails) override;
    void itemDragExit(const SourceDetails& dragSourceDetails) override;
    void itemDropped(const SourceDetails& dragSourceDetails) override;

    std::function<void(uint64_t channelId, uint64_t slotId, juce::AudioPluginInstance* instance, const juce::String& title)>
        onOpenPluginEditor;

private:
    int computeInsertIndex(juce::Point<int> localPosInRack) const;

    AudioEngine& engine;
    PluginCacheManager& cache;

    juce::Viewport viewport;
    juce::Component stripHost;
    std::vector<std::unique_ptr<ChannelStripComponent>> strips;

    int dropInsertIndex = -1;
};

} // namespace plugit
