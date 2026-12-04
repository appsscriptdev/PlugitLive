#pragma once

#include "LookAndFeel.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>

namespace plugit {

/**
 * Bottom-of-strip gauge showing the channel's own plugin chain delay and the
 * automatic PDC compensation delay added to keep all channels time-synced with
 * the highest-latency channel.
 */
class ChannelDelayGaugeComponent final : public juce::Component {
public:
    void updateMetrics(int chainSamples, int compSamples, int globalMaxSamples, double sampleRate) {
        if (chainSamples == chainLatency &&
            compSamples == compDelay &&
            globalMaxSamples == globalMax &&
            sampleRate == sr) {
            return;
        }
        chainLatency = chainSamples;
        compDelay = compSamples;
        globalMax = globalMaxSamples;
        sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        repaint();
    }

    void paint(juce::Graphics& g) override {
        auto bounds = getLocalBounds().toFloat().reduced(2.0f);
        g.setColour(theme::bgMain);
        g.fillRoundedRectangle(bounds, 4.0f);
        g.setColour(theme::border);
        g.drawRoundedRectangle(bounds, 4.0f, 1.0f);

        auto inner = bounds.reduced(6.0f, 4.0f);
        const double chainMs = (static_cast<double>(chainLatency) / sr) * 1000.0;

        // Top row: channel plugin chain delay
        auto topRow = inner.removeFromTop(14.0f);
        g.setColour(theme::textPrimary);
        g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        g.drawText("Delay: " + juce::String(chainLatency) + " smp (" + juce::String(chainMs, 1) + " ms)",
                   topRow,
                   juce::Justification::centredLeft,
                   false);

        inner.removeFromTop(3.0f);

        // Middle row: stacked horizontal bar (cyan = own plugin latency, amber = PDC compensation)
        auto bar = inner.removeFromTop(8.0f);
        g.setColour(theme::bgSlot);
        g.fillRoundedRectangle(bar, 3.0f);

        if (globalMax > 0) {
            const float denom = static_cast<float>(globalMax);
            const float ownFrac = std::clamp(static_cast<float>(chainLatency) / denom, 0.0f, 1.0f);
            const float compFrac = std::clamp(static_cast<float>(compDelay) / denom, 0.0f, 1.0f - ownFrac);

            const float ownW = bar.getWidth() * ownFrac;
            const float compW = bar.getWidth() * compFrac;

            if (ownW > 0.5f) {
                g.setColour(theme::accent);
                g.fillRoundedRectangle(bar.withWidth(ownW), 3.0f);
            }
            if (compW > 0.5f) {
                g.setColour(theme::amber.withAlpha(0.70f));
                g.fillRect(bar.getX() + ownW, bar.getY(), compW, bar.getHeight());
            }
        }

        inner.removeFromTop(3.0f);

        // Bottom row: sync status
        auto bottomRow = inner.removeFromTop(13.0f);
        g.setFont(juce::Font(juce::FontOptions(10.5f)));
        if (globalMax == 0) {
            g.setColour(theme::textMuted);
            g.drawText(juce::String::fromUTF8("0 smp \xe2\x80\xa2 In Sync"), bottomRow, juce::Justification::centredLeft, false);
        } else if (compDelay == 0) {
            g.setColour(theme::accent);
            g.drawText(juce::String::fromUTF8("SYNC REF \xe2\x80\xa2 Highest Latency"), bottomRow, juce::Justification::centredLeft, false);
        } else {
            g.setColour(theme::amber);
            g.drawText("+" + juce::String(compDelay) + juce::String::fromUTF8(" smp PDC \xe2\x86\x92 ") + juce::String(globalMax) + " smp",
                       bottomRow,
                       juce::Justification::centredLeft,
                       false);
        }
    }

private:
    int chainLatency = 0;
    int compDelay = 0;
    int globalMax = 0;
    double sr = 48000.0;
};

} // namespace plugit
