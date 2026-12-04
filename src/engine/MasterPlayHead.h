#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>
#include <cstdint>

namespace plugit {

/**
 * Shared transport clock provided to every loaded AU/VST3 plugin so all channels
 * operate on the exact same sample-accurate timeline and tempo.
 *
 * Audio-thread contract: beginBlock() and advance() are called once per audio
 * callback before/after parallel channel processing; getPosition() is lock-free
 * and safe for concurrent reads across worker threads.
 */
class MasterPlayHead final : public juce::AudioPlayHead {
public:
    MasterPlayHead() = default;

    void setBpm(double newBpm) noexcept;
    double getBpm() const noexcept;

    void setPlaying(bool shouldBePlaying) noexcept;
    bool isPlaying() const noexcept;

    void reset(double newSampleRate = 48000.0) noexcept;

    /** Snapshot block-start clock before dispatching channel strips. */
    void beginBlock(double currentSampleRate) noexcept;

    /** Advance timeline by processed samples at end of callback. */
    void advance(int numSamples) noexcept;

    int64_t getTimeInSamples() const noexcept { return timeInSamples; }
    double getSampleRate() const noexcept { return sampleRate; }

    juce::Optional<PositionInfo> getPosition() const override;

private:
    std::atomic<double> targetBpm{120.0};
    std::atomic<bool> playingFlag{true};

    // Updated solely by the audio callback thread outside parallel worker execution
    int64_t timeInSamples = 0;
    double sampleRate = 48000.0;
    double blockBpm = 120.0;
    bool blockPlaying = true;
};

} // namespace plugit
