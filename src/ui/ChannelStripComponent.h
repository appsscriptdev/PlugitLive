#pragma once

#include "ChannelDelayGaugeComponent.h"
#include "LookAndFeel.h"
#include "PluginSlotComponent.h"
#include "../engine/AudioEngine.h"
#include "../plugins/PluginCacheManager.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <vector>

namespace plugit {

class ChannelStripComponent final : public juce::Component, private juce::Timer {
public:
    static constexpr int kStripWidth = 224;

    ChannelStripComponent(AudioEngine& engine, PluginCacheManager& cache, uint64_t channelId);

    uint64_t getChannelId() const noexcept { return channelId; }

    void updateFromInfo(const AudioEngine::ChannelInfo& info,
                        int index,
                        int totalChannels,
                        const juce::StringArray& inputChannelNames,
                        const juce::StringArray& outputChannelNames,
                        int globalMaxLatency,
                        double sampleRate);

    void paint(juce::Graphics& g) override;
    void resized() override;

    std::function<void(uint64_t channelId, uint64_t slotId, juce::AudioPluginInstance* instance, const juce::String& title)>
        onOpenPluginEditor;

private:
    class DragGrip final : public juce::Component,
                           public juce::SettableTooltipClient {
    public:
        explicit DragGrip(ChannelStripComponent& ownerStrip) : strip(ownerStrip) {
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);
            setTooltip("Drag to reorder channel");
        }
        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseDrag(const juce::MouseEvent& e) override;
        void mouseUp(const juce::MouseEvent&) override;

    private:
        ChannelStripComponent& strip;
        bool dragging = false;
    };

    class StereoMeter final : public juce::Component {
    public:
        void setLevels(float l, float r) noexcept {
            levelL = l;
            levelR = r;
            repaint();
        }
        void paint(juce::Graphics& g) override;

    private:
        float levelL = 0.0f;
        float levelR = 0.0f;
    };

    void timerCallback() override;
    void populateRoutingCombo(juce::ComboBox& box,
                              const juce::StringArray& names,
                              const juce::String& prefix,
                              const ChannelRouting& current);
    static ChannelRouting routingFromComboId(int id);

    AudioEngine& engine;
    PluginCacheManager& cache;
    uint64_t channelId = 0;
    int channelIndex = 0;

    DragGrip dragGrip;
    juce::Label nameLabel;
    juce::TextButton moveLeftButton{"<"};
    juce::TextButton moveRightButton{">"};
    juce::TextButton removeChannelButton{"x"};

    juce::Label inputLabel{"", "IN"};
    juce::ComboBox inputCombo;

    juce::Viewport slotsViewport;
    juce::Component slotsContainer;
    std::vector<std::unique_ptr<PluginSlotComponent>> slotComponents;
    juce::TextButton addSlotButton{"+ Add Slot"};

    StereoMeter meter;
    juce::TextButton muteButton{"M"};
    juce::Slider gainSlider;

    juce::Label outputLabel{"", "OUT"};
    juce::ComboBox outputCombo;

    ChannelDelayGaugeComponent delayGauge;

    float smoothedPeakL = 0.0f;
    float smoothedPeakR = 0.0f;
};

} // namespace plugit
