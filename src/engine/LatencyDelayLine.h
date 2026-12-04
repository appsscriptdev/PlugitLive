#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

namespace plugit {

/**
 * Real-time safe stereo delay line used for sample-accurate Plugin Delay Compensation (PDC).
 * Power-of-two ring buffer with zero heap allocations on the audio thread.
 */
class LatencyDelayLine {
public:
    static constexpr int kMaxDelaySamples = 262144; // 2^18 (~5.46s @ 48kHz)
    static constexpr int kMask = kMaxDelaySamples - 1;
    static constexpr int kCrossfadeSamples = 64;

    LatencyDelayLine();

    /** Allocates buffers on the message thread before audio starts. */
    void prepare();

    /** Clears all delay memory without deallocating. */
    void reset() noexcept;

    /**
     * Delays `stereoBuffer` in place by `targetDelaySamples`.
     * Steady-state delay is bit-exact. Changes crossfade smoothly over kCrossfadeSamples.
     */
    void process(juce::AudioBuffer<float>& stereoBuffer, int numSamples, int targetDelaySamples) noexcept;

    int getCurrentDelaySamples() const noexcept { return currentDelaySamples; }

private:
    juce::AudioBuffer<float> ringBuffer;
    int writePos = 0;
    int currentDelaySamples = 0;
    bool prepared = false;
};

} // namespace plugit
