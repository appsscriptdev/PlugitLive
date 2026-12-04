#pragma once

#include "LookAndFeel.h"
#include "../engine/AudioEngine.h"
#include "../plugins/PluginCacheManager.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace plugit {

class PluginSlotComponent final : public juce::Component {
public:
    PluginSlotComponent(AudioEngine& engine,
                        PluginCacheManager& cache,
                        uint64_t channelId,
                        uint64_t slotId);

    uint64_t getSlotId() const noexcept { return slotId; }
    void updateFromInfo(const AudioEngine::SlotInfo& info, bool canRemoveSlot);
    void resized() override;
    void paint(juce::Graphics& g) override;

    std::function<void(uint64_t channelId, uint64_t slotId, juce::AudioPluginInstance* instance, const juce::String& title)>
        onOpenEditor;

private:
    AudioEngine& engine;
    PluginCacheManager& cache;
    uint64_t channelId = 0;
    uint64_t slotId = 0;
    AudioEngine::SlotInfo currentInfo;

    juce::TextButton pluginButton;
    juce::TextButton editButton{"E"};
    juce::TextButton bypassButton{"B"};
    juce::TextButton removeButton{"-"};
};

} // namespace plugit
