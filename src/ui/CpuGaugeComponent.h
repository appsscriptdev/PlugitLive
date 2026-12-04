#pragma once

#include "LookAndFeel.h"
#include "../engine/AudioEngine.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>

namespace plugit {

/**
 * Real-time DSP CPU load bar with peak-hold indicator and clickable XRUN reset badge.
 */
class CpuGaugeComponent final : public juce::Component, private juce::Timer {
public:
    explicit CpuGaugeComponent(AudioEngine& eng) : engine(eng) {
        startTimerHz(30);
    }

    void paint(juce::Graphics& g) override {
        auto area = getLocalBounds().toFloat();

        const bool hasXruns = xruns > 0;
        juce::Rectangle<float> xrunArea;
        if (hasXruns) {
            xrunArea = area.removeFromRight(66.0f).reduced(2.0f, 5.0f);
            area.removeFromRight(4.0f);
        }

        // Label + bar layout
        g.setColour(theme::bgMain);
        g.fillRoundedRectangle(area.reduced(0.0f, 3.0f), 4.0f);
        g.setColour(theme::border);
        g.drawRoundedRectangle(area.reduced(0.0f, 3.0f), 4.0f, 1.0f);

        auto inner = area.reduced(8.0f, 5.0f);
        auto textArea = inner.removeFromLeft(74.0f);

        const float pct = std::clamp(cpuLoad * 100.0f, 0.0f, 999.0f);
        g.setColour(theme::textPrimary);
        g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        g.drawText("CPU " + juce::String(pct, 1) + "%", textArea, juce::Justification::centredLeft, false);

        auto barBg = inner.reduced(2.0f, 4.0f);
        g.setColour(theme::bgSlot);
        g.fillRoundedRectangle(barBg, 3.0f);

        const float norm = std::clamp(cpuLoad, 0.0f, 1.0f);
        const float peakNorm = std::clamp(cpuPeak, 0.0f, 1.0f);

        juce::Colour barColour = theme::green;
        if (cpuLoad >= 0.85f)
            barColour = theme::red;
        else if (cpuLoad >= 0.60f)
            barColour = theme::amber;

        if (norm > 0.0f) {
            auto fill = barBg.withWidth(barBg.getWidth() * norm);
            g.setColour(barColour);
            g.fillRoundedRectangle(fill, 3.0f);
        }

        if (peakNorm > 0.02f) {
            const float px = barBg.getX() + barBg.getWidth() * peakNorm;
            g.setColour(theme::textPrimary.withAlpha(0.85f));
            g.fillRect(px - 1.0f, barBg.getY(), 2.0f, barBg.getHeight());
        }

        if (hasXruns) {
            g.setColour(theme::red.withAlpha(0.9f));
            g.fillRoundedRectangle(xrunArea, 4.0f);
            g.setColour(juce::Colours::white);
            g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
            g.drawText("XRUN " + juce::String(xruns), xrunArea, juce::Justification::centred, false);
        }
    }

    void mouseUp(const juce::MouseEvent& e) override {
        if (xruns > 0 && e.x >= getWidth() - 68) {
            engine.resetXRunCount();
            xruns = 0;
            repaint();
        }
    }

private:
    void timerCallback() override {
        cpuLoad = engine.getCpuLoad();
        cpuPeak = engine.getCpuLoadPeak();
        xruns = engine.getXRunCount();
        repaint();
    }

    AudioEngine& engine;
    float cpuLoad = 0.0f;
    float cpuPeak = 0.0f;
    uint32_t xruns = 0;
};

} // namespace plugit
