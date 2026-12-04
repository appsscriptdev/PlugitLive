#include "ChannelStripComponent.h"

#include <algorithm>
#include <cmath>

namespace plugit {

void ChannelStripComponent::DragGrip::paint(juce::Graphics& g) {
    g.setColour(theme::textMuted);
    const float cx = getWidth() * 0.5f;
    const float cy = getHeight() * 0.5f;
    for (int row = -1; row <= 1; ++row) {
        for (int col = -1; col <= 1; col += 2) {
            g.fillEllipse(cx + col * 2.5f - 1.2f, cy + row * 4.0f - 1.2f, 2.4f, 2.4f);
        }
    }
}

void ChannelStripComponent::DragGrip::mouseDown(const juce::MouseEvent&) {
    dragging = false;
}

void ChannelStripComponent::DragGrip::mouseDrag(const juce::MouseEvent& e) {
    if (!dragging && e.getDistanceFromDragStart() > 4) {
        dragging = true;
        if (auto* container = juce::DragAndDropContainer::findParentDragContainerFor(this)) {
            container->startDragging("channel:" + juce::String(static_cast<juce::int64>(strip.getChannelId())),
                                     &strip);
        }
    }
}

void ChannelStripComponent::DragGrip::mouseUp(const juce::MouseEvent&) {
    dragging = false;
}

void ChannelStripComponent::StereoMeter::paint(juce::Graphics& g) {
    auto b = getLocalBounds().toFloat();
    g.setColour(theme::bgMain);
    g.fillRoundedRectangle(b, 3.0f);

    auto drawBar = [&](juce::Rectangle<float> bar, float lin) {
        g.setColour(theme::bgSlot);
        g.fillRoundedRectangle(bar, 2.0f);
        const float db = juce::Decibels::gainToDecibels(std::max(1e-5f, lin), -60.0f);
        const float norm = std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
        if (norm > 0.005f) {
            juce::Colour c = theme::green;
            if (db > -3.0f)
                c = theme::red;
            else if (db > -12.0f)
                c = theme::amber;
            g.setColour(c);
            g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * norm), 2.0f);
        }
    };

    auto inner = b.reduced(3.0f, 3.0f);
    auto topBar = inner.removeFromTop(inner.getHeight() * 0.5f - 1.0f);
    inner.removeFromTop(2.0f);
    drawBar(topBar, levelL);
    drawBar(inner, levelR);
}

ChannelStripComponent::ChannelStripComponent(AudioEngine& eng,
                                             PluginCacheManager& cacheMgr,
                                             uint64_t chId)
    : engine(eng), cache(cacheMgr), channelId(chId), dragGrip(*this) {
    addAndMakeVisible(dragGrip);

    addAndMakeVisible(nameLabel);
    nameLabel.setEditable(false, true, false);
    nameLabel.setFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));
    nameLabel.setJustificationType(juce::Justification::centredLeft);
    nameLabel.onTextChange = [this] {
        engine.renameChannel(channelId, nameLabel.getText());
    };

    addAndMakeVisible(moveLeftButton);
    addAndMakeVisible(moveRightButton);
    addAndMakeVisible(removeChannelButton);

    moveLeftButton.setTooltip("Shift channel left");
    moveLeftButton.onClick = [this] { engine.moveChannel(channelIndex, channelIndex - 1); };

    moveRightButton.setTooltip("Shift channel right");
    moveRightButton.onClick = [this] { engine.moveChannel(channelIndex, channelIndex + 1); };

    removeChannelButton.setTooltip("Remove channel");
    removeChannelButton.onClick = [this] { engine.removeChannel(channelId); };

    addAndMakeVisible(inputLabel);
    inputLabel.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
    inputLabel.setColour(juce::Label::textColourId, theme::textMuted);

    addAndMakeVisible(inputCombo);
    inputCombo.onChange = [this] {
        if (inputCombo.getSelectedId() > 0)
            engine.setChannelInputRouting(channelId, routingFromComboId(inputCombo.getSelectedId()));
    };

    addAndMakeVisible(slotsViewport);
    slotsViewport.setViewedComponent(&slotsContainer, false);
    slotsViewport.setScrollBarsShown(true, false);

    addAndMakeVisible(addSlotButton);
    addSlotButton.onClick = [this] { engine.addSlot(channelId); };

    addAndMakeVisible(meter);
    addAndMakeVisible(muteButton);
    muteButton.setClickingTogglesState(true);
    muteButton.setColour(juce::TextButton::buttonOnColourId, theme::red.withAlpha(0.65f));
    muteButton.onClick = [this] {
        engine.setChannelMuted(channelId, muteButton.getToggleState());
    };

    addAndMakeVisible(gainSlider);
    gainSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    gainSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 46, 20);
    gainSlider.setRange(-48.0, 12.0, 0.1);
    gainSlider.setValue(0.0, juce::dontSendNotification);
    gainSlider.setTextValueSuffix(" dB");
    gainSlider.onValueChange = [this] {
        const float db = static_cast<float>(gainSlider.getValue());
        const float lin = db <= -47.9f ? 0.0f : juce::Decibels::decibelsToGain(db);
        engine.setChannelGain(channelId, lin);
    };

    addAndMakeVisible(outputLabel);
    outputLabel.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
    outputLabel.setColour(juce::Label::textColourId, theme::textMuted);

    addAndMakeVisible(outputCombo);
    outputCombo.onChange = [this] {
        if (outputCombo.getSelectedId() > 0)
            engine.setChannelOutputRouting(channelId, routingFromComboId(outputCombo.getSelectedId()));
    };

    addAndMakeVisible(delayGauge);
    startTimerHz(30);
}

void ChannelStripComponent::updateFromInfo(const AudioEngine::ChannelInfo& info,
                                           int index,
                                           int totalChannels,
                                           const juce::StringArray& inputChannelNames,
                                           const juce::StringArray& outputChannelNames,
                                           int globalMaxLatency,
                                           double sampleRate) {
    channelIndex = index;

    if (!nameLabel.isBeingEdited())
        nameLabel.setText(info.name, juce::dontSendNotification);

    moveLeftButton.setEnabled(index > 0);
    moveRightButton.setEnabled(index < totalChannels - 1);
    removeChannelButton.setEnabled(totalChannels > 1);

    populateRoutingCombo(inputCombo, inputChannelNames, "In", info.inputRouting);
    populateRoutingCombo(outputCombo, outputChannelNames, "Out", info.outputRouting);

    muteButton.setToggleState(info.muted, juce::dontSendNotification);
    const double currentDb = info.gainLinear <= 0.0001f ? -48.0 : juce::Decibels::gainToDecibels(info.gainLinear);
    if (!gainSlider.isMouseButtonDown())
        gainSlider.setValue(currentDb, juce::dontSendNotification);

    bool slotsChanged = (slotComponents.size() != info.slots.size());
    if (!slotsChanged) {
        for (size_t i = 0; i < info.slots.size(); ++i) {
            if (slotComponents[i]->getSlotId() != info.slots[i].slotId) {
                slotsChanged = true;
                break;
            }
        }
    }

    if (slotsChanged) {
        slotComponents.clear();
        slotsContainer.removeAllChildren();
        for (const auto& s : info.slots) {
            auto comp = std::make_unique<PluginSlotComponent>(engine, cache, channelId, s.slotId);
            comp->onOpenEditor = [this](uint64_t chId, uint64_t sId, juce::AudioPluginInstance* inst, const juce::String& title) {
                if (onOpenPluginEditor)
                    onOpenPluginEditor(chId, sId, inst, title);
            };
            slotsContainer.addAndMakeVisible(*comp);
            slotComponents.push_back(std::move(comp));
        }
    }

    const bool canRemoveSlot = info.slots.size() > 1;
    for (size_t i = 0; i < info.slots.size(); ++i) {
        slotComponents[i]->updateFromInfo(info.slots[i], canRemoveSlot);
    }

    delayGauge.updateMetrics(info.chainLatencySamples,
                             info.compensationDelaySamples,
                             globalMaxLatency,
                             sampleRate);
    resized();
}

void ChannelStripComponent::populateRoutingCombo(juce::ComboBox& box,
                                                 const juce::StringArray& names,
                                                 const juce::String& prefix,
                                                 const ChannelRouting& current) {
    box.clear(juce::dontSendNotification);
    box.addItem("None", 1);

    const int count = std::max(2, names.size());
    if (count >= 2) {
        box.addSeparator();
        for (int i = 0; i + 1 < count; i += 2) {
            box.addItem(prefix + " " + juce::String(i + 1) + "-" + juce::String(i + 2) + " (Stereo)",
                        1000 + i);
        }
    }

    box.addSeparator();
    for (int i = 0; i < count; ++i) {
        const juce::String chName = (i < names.size() && names[i].isNotEmpty())
                                        ? (" (" + names[i] + ")")
                                        : juce::String();
        box.addItem(prefix + " " + juce::String(i + 1) + chName + " (Mono)", 2000 + i);
    }

    int targetId = 1;
    if (current.mode == RoutingMode::Stereo && current.leftChannel >= 0)
        targetId = 1000 + current.leftChannel;
    else if (current.mode == RoutingMode::Mono && current.leftChannel >= 0)
        targetId = 2000 + current.leftChannel;

    if (box.indexOfItemId(targetId) < 0)
        targetId = 1;

    box.setSelectedId(targetId, juce::dontSendNotification);
}

ChannelRouting ChannelStripComponent::routingFromComboId(int id) {
    if (id >= 2000)
        return {RoutingMode::Mono, id - 2000, -1};
    if (id >= 1000) {
        const int left = id - 1000;
        return {RoutingMode::Stereo, left, left + 1};
    }
    return {RoutingMode::None, -1, -1};
}

void ChannelStripComponent::timerCallback() {
    const auto [pL, pR] = engine.consumeChannelPeaks(channelId);
    smoothedPeakL = std::max(pL, smoothedPeakL * 0.80f);
    smoothedPeakR = std::max(pR, smoothedPeakR * 0.80f);
    meter.setLevels(smoothedPeakL, smoothedPeakR);

    const auto [chainLat, compLat] = engine.getChannelLatencyPair(channelId);
    delayGauge.updateMetrics(chainLat, compLat, engine.getGlobalMaxLatencySamples(), engine.getSampleRate());
}

void ChannelStripComponent::paint(juce::Graphics& g) {
    auto b = getLocalBounds().toFloat().reduced(1.0f);
    g.setColour(theme::bgStrip);
    g.fillRoundedRectangle(b, 6.0f);
    g.setColour(theme::border);
    g.drawRoundedRectangle(b, 6.0f, 1.0f);
}

void ChannelStripComponent::resized() {
    auto area = getLocalBounds().reduced(8);

    // Header
    auto header = area.removeFromTop(26);
    dragGrip.setBounds(header.removeFromLeft(16));
    header.removeFromLeft(4);
    removeChannelButton.setBounds(header.removeFromRight(22));
    header.removeFromRight(3);
    moveRightButton.setBounds(header.removeFromRight(22));
    header.removeFromRight(2);
    moveLeftButton.setBounds(header.removeFromRight(22));
    header.removeFromRight(4);
    nameLabel.setBounds(header);

    area.removeFromTop(8);

    // Input routing dropdown
    auto inRow = area.removeFromTop(24);
    inputLabel.setBounds(inRow.removeFromLeft(28));
    inputCombo.setBounds(inRow);

    area.removeFromTop(8);

    // Bottom section (anchored bottom-up)
    delayGauge.setBounds(area.removeFromBottom(52));
    area.removeFromBottom(6);

    auto outRow = area.removeFromBottom(24);
    outputLabel.setBounds(outRow.removeFromLeft(28));
    outputCombo.setBounds(outRow);
    area.removeFromBottom(6);

    auto gainRow = area.removeFromBottom(24);
    muteButton.setBounds(gainRow.removeFromLeft(26));
    gainRow.removeFromLeft(4);
    gainSlider.setBounds(gainRow);
    area.removeFromBottom(4);

    meter.setBounds(area.removeFromBottom(16));
    area.removeFromBottom(6);

    addSlotButton.setBounds(area.removeFromBottom(24));
    area.removeFromBottom(6);

    // Flexible slots viewport fills remaining middle space
    slotsViewport.setBounds(area);
    const int slotHeight = 30;
    const int gap = 4;
    const int contentW = std::max(100, slotsViewport.getMaximumVisibleWidth());
    const int contentH = static_cast<int>(slotComponents.size()) * (slotHeight + gap);
    slotsContainer.setSize(contentW, std::max(contentH, area.getHeight()));

    int y = 0;
    for (auto& comp : slotComponents) {
        comp->setBounds(0, y, contentW, slotHeight);
        y += slotHeight + gap;
    }
}

} // namespace plugit
