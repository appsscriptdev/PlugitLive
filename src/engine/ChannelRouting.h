#pragma once

#include <juce_core/juce_core.h>

namespace plugit {

enum class RoutingMode {
    None = 0,
    Mono,
    Stereo
};

struct ChannelRouting {
    RoutingMode mode = RoutingMode::None;
    int leftChannel = -1;
    int rightChannel = -1;

    bool operator==(const ChannelRouting& other) const noexcept {
        return mode == other.mode && leftChannel == other.leftChannel && rightChannel == other.rightChannel;
    }

    bool operator!=(const ChannelRouting& other) const noexcept {
        return !(*this == other);
    }

    juce::String toDisplayString(const juce::StringArray& deviceChannelNames, const juce::String& prefix) const {
        if (mode == RoutingMode::None || leftChannel < 0)
            return "None";

        auto nameFor = [&](int idx) -> juce::String {
            if (idx >= 0 && idx < deviceChannelNames.size() && deviceChannelNames[idx].isNotEmpty())
                return juce::String(idx + 1) + " (" + deviceChannelNames[idx] + ")";
            return juce::String(idx + 1);
        };

        if (mode == RoutingMode::Mono)
            return prefix + " " + nameFor(leftChannel) + " (Mono)";

        const int r = rightChannel >= 0 ? rightChannel : leftChannel + 1;
        return prefix + " " + juce::String(leftChannel + 1) + "-" + juce::String(r + 1) + " (Stereo)";
    }
};

} // namespace plugit
