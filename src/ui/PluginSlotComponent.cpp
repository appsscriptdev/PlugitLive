#include "PluginSlotComponent.h"
#include "PluginPickerPopup.h"

namespace plugit {

PluginSlotComponent::PluginSlotComponent(AudioEngine& eng,
                                         PluginCacheManager& cacheMgr,
                                         uint64_t chId,
                                         uint64_t sId)
    : engine(eng), cache(cacheMgr), channelId(chId), slotId(sId) {
    addAndMakeVisible(pluginButton);
    addAndMakeVisible(editButton);
    addAndMakeVisible(bypassButton);
    addAndMakeVisible(removeButton);

    pluginButton.setButtonText("- Empty -");
    pluginButton.setTooltip("Select AU or VST3 plugin");
    pluginButton.onClick = [this] {
        PluginPickerPopup::show(
            &pluginButton,
            cache,
            currentInfo.hasPlugin,
            [this](const juce::PluginDescription* chosen) {
                if (chosen == nullptr) {
                    engine.unloadPlugin(channelId, slotId);
                } else {
                    pluginButton.setButtonText("Loading...");
                    engine.loadPluginAsync(channelId, slotId, *chosen, nullptr);
                }
            });
    };

    editButton.setTooltip("Open Plugin Editor");
    editButton.onClick = [this] {
        if (currentInfo.hasPlugin && currentInfo.instancePtr != nullptr && onOpenEditor) {
            onOpenEditor(channelId, slotId, currentInfo.instancePtr, currentInfo.description.name);
        }
    };

    bypassButton.setClickingTogglesState(true);
    bypassButton.setTooltip("Bypass Plugin");
    bypassButton.onClick = [this] {
        engine.setSlotBypassed(channelId, slotId, bypassButton.getToggleState());
    };

    removeButton.setTooltip("Remove Slot");
    removeButton.onClick = [this] {
        engine.removeSlot(channelId, slotId);
    };
}

void PluginSlotComponent::updateFromInfo(const AudioEngine::SlotInfo& info, bool canRemoveSlot) {
    currentInfo = info;

    if (info.hasPlugin) {
        const juce::String fmt = info.description.pluginFormatName.containsIgnoreCase("AudioUnit") ? "AU" : "VST3";
        pluginButton.setButtonText(info.description.name + " [" + fmt + "]");
        pluginButton.setColour(juce::TextButton::buttonColourId,
                               info.bypassed ? theme::bgSlot : theme::accent.withAlpha(0.18f));
    } else {
        pluginButton.setButtonText("- Empty -");
        pluginButton.setColour(juce::TextButton::buttonColourId, theme::bgControl);
    }

    editButton.setEnabled(info.hasPlugin);
    bypassButton.setEnabled(info.hasPlugin);
    bypassButton.setToggleState(info.bypassed, juce::dontSendNotification);
    bypassButton.setColour(juce::TextButton::buttonOnColourId, theme::amber.withAlpha(0.45f));

    removeButton.setEnabled(canRemoveSlot);
}

void PluginSlotComponent::paint(juce::Graphics& g) {
    g.setColour(theme::bgSlot);
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 4.0f);
}

void PluginSlotComponent::resized() {
    auto area = getLocalBounds().reduced(2);
    removeButton.setBounds(area.removeFromRight(20));
    area.removeFromRight(2);
    bypassButton.setBounds(area.removeFromRight(22));
    area.removeFromRight(2);
    editButton.setBounds(area.removeFromRight(22));
    area.removeFromRight(3);
    pluginButton.setBounds(area);
}

} // namespace plugit
