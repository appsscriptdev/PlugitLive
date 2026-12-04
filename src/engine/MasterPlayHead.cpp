#include "MasterPlayHead.h"
#include <algorithm>
#include <cmath>

namespace plugit {

void MasterPlayHead::setBpm(double newBpm) noexcept {
    targetBpm.store(std::clamp(newBpm, 20.0, 300.0), std::memory_order_relaxed);
}

double MasterPlayHead::getBpm() const noexcept {
    return targetBpm.load(std::memory_order_relaxed);
}

void MasterPlayHead::setPlaying(bool shouldBePlaying) noexcept {
    playingFlag.store(shouldBePlaying, std::memory_order_relaxed);
}

bool MasterPlayHead::isPlaying() const noexcept {
    return playingFlag.load(std::memory_order_relaxed);
}

void MasterPlayHead::reset(double newSampleRate) noexcept {
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
    timeInSamples = 0;
}

void MasterPlayHead::beginBlock(double currentSampleRate) noexcept {
    if (currentSampleRate > 0.0)
        sampleRate = currentSampleRate;
    blockBpm = targetBpm.load(std::memory_order_relaxed);
    blockPlaying = playingFlag.load(std::memory_order_relaxed);
}

void MasterPlayHead::advance(int numSamples) noexcept {
    if (blockPlaying && numSamples > 0)
        timeInSamples += numSamples;
}

juce::Optional<juce::AudioPlayHead::PositionInfo> MasterPlayHead::getPosition() const {
    PositionInfo info;
    const double sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    const double timeSec = static_cast<double>(timeInSamples) / sr;
    const double ppq = timeSec * (blockBpm / 60.0);
    const double barStartPpq = std::floor(ppq / 4.0) * 4.0;

    info.setTimeInSamples(timeInSamples);
    info.setTimeInSeconds(timeSec);
    info.setBpm(blockBpm);
    info.setPpqPosition(ppq);
    info.setPpqPositionOfLastBarStart(barStartPpq);
    info.setTimeSignature(TimeSignature{4, 4});
    info.setIsPlaying(blockPlaying);
    info.setIsRecording(false);
    info.setIsLooping(false);

    return info;
}

} // namespace plugit
