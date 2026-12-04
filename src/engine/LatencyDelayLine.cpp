#include "LatencyDelayLine.h"
#include <algorithm>

namespace plugit {

LatencyDelayLine::LatencyDelayLine() {
    prepare();
}

void LatencyDelayLine::prepare() {
    if (!prepared) {
        ringBuffer.setSize(2, kMaxDelaySamples, false, true, false);
        writePos = 0;
        currentDelaySamples = 0;
        prepared = true;
    }
}

void LatencyDelayLine::reset() noexcept {
    if (prepared)
        ringBuffer.clear();
    writePos = 0;
    currentDelaySamples = 0;
}

void LatencyDelayLine::process(juce::AudioBuffer<float>& stereoBuffer, int numSamples, int targetDelaySamples) noexcept {
    if (!prepared || numSamples <= 0 || stereoBuffer.getNumChannels() <= 0)
        return;

    const int clampedTarget = std::clamp(targetDelaySamples, 0, kMaxDelaySamples - 1);
    const int numCh = std::min(2, stereoBuffer.getNumChannels());

    float* chData[2] = {
        stereoBuffer.getWritePointer(0),
        numCh > 1 ? stereoBuffer.getWritePointer(1) : nullptr
    };
    float* ringData[2] = {
        ringBuffer.getWritePointer(0),
        ringBuffer.getWritePointer(1)
    };

    if (currentDelaySamples == clampedTarget) {
        if (clampedTarget == 0) {
            // Write input into ring buffer so future delay changes have valid history
            for (int i = 0; i < numSamples; ++i) {
                const int wp = (writePos + i) & kMask;
                ringData[0][wp] = chData[0][i];
                if (chData[1] != nullptr)
                    ringData[1][wp] = chData[1][i];
                else
                    ringData[1][wp] = chData[0][i];
            }
            writePos = (writePos + numSamples) & kMask;
            return;
        }

        // Steady-state bit-exact delay
        for (int i = 0; i < numSamples; ++i) {
            const int wp = (writePos + i) & kMask;
            const int rp = (wp - clampedTarget) & kMask;

            const float inL = chData[0][i];
            ringData[0][wp] = inL;
            chData[0][i] = ringData[0][rp];

            if (chData[1] != nullptr) {
                const float inR = chData[1][i];
                ringData[1][wp] = inR;
                chData[1][i] = ringData[1][rp];
            } else {
                ringData[1][wp] = inL;
            }
        }
        writePos = (writePos + numSamples) & kMask;
        return;
    }

    // Smooth linear crossfade from old delay tap to new delay tap
    const int oldDelay = currentDelaySamples;
    const int fadeLen = std::min(numSamples, kCrossfadeSamples);

    for (int i = 0; i < numSamples; ++i) {
        const int wp = (writePos + i) & kMask;
        const int rpOld = (wp - oldDelay) & kMask;
        const int rpNew = (wp - clampedTarget) & kMask;

        const float inL = chData[0][i];
        const float inR = chData[1] != nullptr ? chData[1][i] : inL;

        ringData[0][wp] = inL;
        ringData[1][wp] = inR;

        if (i < fadeLen) {
            const float alpha = static_cast<float>(i + 1) / static_cast<float>(fadeLen);
            const float oldL = (oldDelay == 0) ? inL : ringData[0][rpOld];
            const float newL = (clampedTarget == 0) ? inL : ringData[0][rpNew];
            chData[0][i] = oldL + alpha * (newL - oldL);

            if (chData[1] != nullptr) {
                const float oldR = (oldDelay == 0) ? inR : ringData[1][rpOld];
                const float newR = (clampedTarget == 0) ? inR : ringData[1][rpNew];
                chData[1][i] = oldR + alpha * (newR - oldR);
            }
        } else {
            chData[0][i] = (clampedTarget == 0) ? inL : ringData[0][rpNew];
            if (chData[1] != nullptr)
                chData[1][i] = (clampedTarget == 0) ? inR : ringData[1][rpNew];
        }
    }

    writePos = (writePos + numSamples) & kMask;
    currentDelaySamples = clampedTarget;
}

} // namespace plugit
