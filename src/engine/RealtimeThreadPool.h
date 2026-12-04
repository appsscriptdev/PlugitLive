#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#include <cstdint>
#include <vector>

namespace plugit {

/**
 * Lock-free Mach real-time worker pool tuned for Apple Silicon (M4).
 * Uses sub-microsecond hybrid spin-before-sleep dispatch to eliminate kernel
 * semaphore wake jitter at 16/32/64-sample buffer sizes, plus CoreAudio
 * os_workgroup_join for synchronized P-core scheduling.
 */
class RealtimeThreadPool {
public:
    using TaskFn = void (*)(void* ctx, int taskIndex);

    RealtimeThreadPool() = default;
    ~RealtimeThreadPool();

    RealtimeThreadPool(const RealtimeThreadPool&) = delete;
    RealtimeThreadPool& operator=(const RealtimeThreadPool&) = delete;

    static void* queryCoreAudioWorkgroup(const juce::String& outputDeviceName);
    static void releaseWorkgroup(void* workgroup);

    void start(int numWorkers, double sampleRate, int bufferSize, void* osWorkgroup = nullptr);
    void stop();

    bool isRunning() const noexcept { return running.load(std::memory_order_acquire); }
    int getWorkerCount() const noexcept { return static_cast<int>(threads.size()); }

    void setLowLatencySpinEnabled(bool enabled) noexcept {
        lowLatencySpinEnabled.store(enabled, std::memory_order_relaxed);
    }
    bool isLowLatencySpinEnabled() const noexcept {
        return lowLatencySpinEnabled.load(std::memory_order_relaxed);
    }

    /**
     * Real-time safe parallel dispatch. Zero heap allocation, zero mutexes.
     * The calling audio thread also executes tasks alongside the worker threads.
     */
    void dispatchAndWait(int numTasks, TaskFn fn, void* ctx) noexcept;

private:
    struct Impl;
    Impl* impl = nullptr;

    std::vector<void*> threads;
    std::atomic<bool> running{false};
    std::atomic<bool> shuttingDown{false};
    std::atomic<bool> lowLatencySpinEnabled{true};

    // Per-dispatch state
    TaskFn currentFn = nullptr;
    void* currentCtx = nullptr;
    int totalTasks = 0;
    bool currentBatchUsesSpinDone = true;

    std::atomic<uint64_t> dispatchGeneration{0};
    std::atomic<int> nextTaskIndex{0};
    std::atomic<int> activeWorkersRemaining{0};
    std::atomic<int> sleepingWorkers{0};

    double configuredSampleRate = 48000.0;
    int configuredBufferSize = 64;
    uint64_t spinBudgetMachTicks = 0;

    static void* workerEntry(void* arg);
    void runWorkerLoop();
};

} // namespace plugit
