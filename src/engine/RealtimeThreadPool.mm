#include "RealtimeThreadPool.h"

#import <Foundation/Foundation.h>
#include <CoreAudio/CoreAudio.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/semaphore.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <os/workgroup.h>

#include <algorithm>

namespace plugit {

struct RealtimeThreadPool::Impl {
    semaphore_t workSemaphore = SEMAPHORE_NULL;
    semaphore_t doneSemaphore = SEMAPHORE_NULL;
    os_workgroup_t workgroup = nullptr;
    bool semaphoresCreated = false;
};

namespace {

inline void cpuYield() noexcept {
#if defined(__aarch64__)
    asm volatile("yield" ::: "memory");
#else
    std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

uint64_t microsecondsToMachTicks(uint64_t us) {
    mach_timebase_info_data_t timebase{};
    mach_timebase_info(&timebase);
    if (timebase.numer == 0)
        return us * 1000ULL;
    return (us * 1000ULL * static_cast<uint64_t>(timebase.denom)) / static_cast<uint64_t>(timebase.numer);
}

void applyRealtimeThreadPolicy(double sampleRate, int bufferSize) {
    mach_timebase_info_data_t timebase{};
    mach_timebase_info(&timebase);
    if (timebase.denom == 0)
        return;

    const double sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    const int bs = bufferSize > 0 ? bufferSize : 64;
    const double periodSec = static_cast<double>(bs) / sr;
    const double nsToTicks = static_cast<double>(timebase.denom) / static_cast<double>(timebase.numer);

    const uint32_t periodTicks = static_cast<uint32_t>(
        std::clamp(periodSec * 1e9 * nsToTicks, 1000.0, 1e9));
    const uint32_t computationTicks = static_cast<uint32_t>(
        std::max(1000.0, static_cast<double>(periodTicks) * 0.75));
    const uint32_t constraintTicks = static_cast<uint32_t>(
        std::max(computationTicks + 1u, static_cast<uint32_t>(static_cast<double>(periodTicks) * 0.92)));

    thread_time_constraint_policy_data_t policy{};
    policy.period = periodTicks;
    policy.computation = computationTicks;
    policy.constraint = constraintTicks;
    policy.preemptible = TRUE;

    thread_policy_set(
        pthread_mach_thread_np(pthread_self()),
        THREAD_TIME_CONSTRAINT_POLICY,
        reinterpret_cast<thread_policy_t>(&policy),
        THREAD_TIME_CONSTRAINT_POLICY_COUNT);
}

} // namespace

void* RealtimeThreadPool::queryCoreAudioWorkgroup(const juce::String& outputDeviceName) {
    if (outputDeviceName.isEmpty())
        return nullptr;

    AudioObjectPropertyAddress devicesAddr {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };

    UInt32 dataSize = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &devicesAddr, 0, nullptr, &dataSize) != noErr || dataSize == 0)
        return nullptr;

    const UInt32 deviceCount = dataSize / sizeof(AudioDeviceID);
    std::vector<AudioDeviceID> devices(deviceCount);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &devicesAddr, 0, nullptr, &dataSize, devices.data()) != noErr)
        return nullptr;

    for (AudioDeviceID devId : devices) {
        CFStringRef cfName = nullptr;
        UInt32 nameSize = sizeof(cfName);
        AudioObjectPropertyAddress nameAddr {
            kAudioObjectPropertyName,
            kAudioObjectPropertyScopeGlobal,
            kAudioObjectPropertyElementMain
        };
        if (AudioObjectGetPropertyData(devId, &nameAddr, 0, nullptr, &nameSize, &cfName) != noErr || cfName == nullptr)
            continue;

        juce::String devName = juce::String::fromCFString(cfName);
        CFRelease(cfName);

        if (devName == outputDeviceName) {
            os_workgroup_t workgroup = nullptr;
            UInt32 wgSize = sizeof(workgroup);
            AudioObjectPropertyAddress wgAddr {
                kAudioDevicePropertyIOThreadOSWorkgroup,
                kAudioObjectPropertyScopeOutput,
                kAudioObjectPropertyElementMain
            };
            if (AudioObjectGetPropertyData(devId, &wgAddr, 0, nullptr, &wgSize, &workgroup) == noErr && workgroup != nullptr) {
                return static_cast<void*>(workgroup);
            }
            return nullptr;
        }
    }

    return nullptr;
}

void RealtimeThreadPool::releaseWorkgroup(void* workgroup) {
    if (workgroup != nullptr) {
        os_release(static_cast<os_workgroup_t>(workgroup));
    }
}

RealtimeThreadPool::~RealtimeThreadPool() {
    stop();
}

void RealtimeThreadPool::start(int numWorkers, double sampleRate, int bufferSize, void* osWorkgroup) {
    stop();

    configuredSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    configuredBufferSize = bufferSize > 0 ? bufferSize : 64;
    spinBudgetMachTicks = microsecondsToMachTicks(150);

    const int clampedWorkers = std::clamp(numWorkers, 0, 12);
    if (clampedWorkers <= 0) {
        releaseWorkgroup(osWorkgroup);
        return;
    }

    impl = new Impl();
    if (semaphore_create(mach_task_self(), &impl->workSemaphore, SYNC_POLICY_FIFO, 0) != KERN_SUCCESS ||
        semaphore_create(mach_task_self(), &impl->doneSemaphore, SYNC_POLICY_FIFO, 0) != KERN_SUCCESS) {
        if (impl->workSemaphore != SEMAPHORE_NULL)
            semaphore_destroy(mach_task_self(), impl->workSemaphore);
        if (impl->doneSemaphore != SEMAPHORE_NULL)
            semaphore_destroy(mach_task_self(), impl->doneSemaphore);
        delete impl;
        impl = nullptr;
        releaseWorkgroup(osWorkgroup);
        return;
    }

    impl->semaphoresCreated = true;
    impl->workgroup = static_cast<os_workgroup_t>(osWorkgroup);

    dispatchGeneration.store(0, std::memory_order_relaxed);
    sleepingWorkers.store(0, std::memory_order_relaxed);
    activeWorkersRemaining.store(0, std::memory_order_relaxed);
    shuttingDown.store(false, std::memory_order_release);
    running.store(true, std::memory_order_release);

    threads.reserve(static_cast<size_t>(clampedWorkers));
    for (int i = 0; i < clampedWorkers; ++i) {
        pthread_t tid = nullptr;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_set_qos_class_np(&attr, QOS_CLASS_USER_INTERACTIVE, 0);
        if (pthread_create(&tid, &attr, &RealtimeThreadPool::workerEntry, this) == 0) {
            threads.push_back(reinterpret_cast<void*>(tid));
        }
        pthread_attr_destroy(&attr);
    }
}

void RealtimeThreadPool::stop() {
    if (impl == nullptr)
        return;

    running.store(false, std::memory_order_release);
    shuttingDown.store(true, std::memory_order_seq_cst);
    dispatchGeneration.fetch_add(1, std::memory_order_seq_cst);

    // Wake every worker (including any extra signals safely ignored on exit)
    for (size_t i = 0; i < threads.size() * 2 + 2; ++i) {
        semaphore_signal(impl->workSemaphore);
    }

    for (void* rawTid : threads) {
        pthread_t tid = reinterpret_cast<pthread_t>(rawTid);
        pthread_join(tid, nullptr);
    }
    threads.clear();

    if (impl->semaphoresCreated) {
        semaphore_destroy(mach_task_self(), impl->workSemaphore);
        semaphore_destroy(mach_task_self(), impl->doneSemaphore);
    }
    if (impl->workgroup != nullptr) {
        os_release(impl->workgroup);
        impl->workgroup = nullptr;
    }

    delete impl;
    impl = nullptr;
}

void* RealtimeThreadPool::workerEntry(void* arg) {
    auto* self = static_cast<RealtimeThreadPool*>(arg);
    self->runWorkerLoop();
    return nullptr;
}

void RealtimeThreadPool::runWorkerLoop() {
    pthread_setname_np("PlugitLive.RTWorker");
    applyRealtimeThreadPolicy(configuredSampleRate, configuredBufferSize);

    os_workgroup_join_token_s joinToken{};
    bool joinedWorkgroup = false;
    if (impl != nullptr && impl->workgroup != nullptr) {
        if (os_workgroup_join(impl->workgroup, &joinToken) == 0)
            joinedWorkgroup = true;
    }

    uint64_t seenGen = dispatchGeneration.load(std::memory_order_acquire);

    while (true) {
        // Hybrid spin-wait before sleeping on Mach semaphore
        if (lowLatencySpinEnabled.load(std::memory_order_relaxed)) {
            const uint64_t deadline = mach_absolute_time() + spinBudgetMachTicks;
            while (dispatchGeneration.load(std::memory_order_acquire) == seenGen &&
                   !shuttingDown.load(std::memory_order_acquire)) {
                if (mach_absolute_time() >= deadline)
                    break;
                cpuYield();
            }
        }

        // Sleep on Mach semaphore if no batch arrived during spin window
        while (dispatchGeneration.load(std::memory_order_seq_cst) == seenGen &&
               !shuttingDown.load(std::memory_order_seq_cst)) {
            sleepingWorkers.fetch_add(1, std::memory_order_seq_cst);
            const bool shouldWait = (dispatchGeneration.load(std::memory_order_seq_cst) == seenGen &&
                                     !shuttingDown.load(std::memory_order_seq_cst));
            if (shouldWait)
                semaphore_wait(impl->workSemaphore);
            sleepingWorkers.fetch_sub(1, std::memory_order_seq_cst);
        }

        if (shuttingDown.load(std::memory_order_acquire))
            break;

        seenGen = dispatchGeneration.load(std::memory_order_acquire);

        const TaskFn fn = currentFn;
        void* const ctx = currentCtx;
        const int count = totalTasks;
        const bool spinDone = currentBatchUsesSpinDone;

        while (true) {
            const int idx = nextTaskIndex.fetch_add(1, std::memory_order_acq_rel);
            if (idx >= count)
                break;
            if (fn != nullptr)
                fn(ctx, idx);
        }

        if (activeWorkersRemaining.fetch_sub(1, std::memory_order_acq_rel) == 1 && !spinDone) {
            semaphore_signal(impl->doneSemaphore);
        }
    }

    if (joinedWorkgroup && impl != nullptr && impl->workgroup != nullptr) {
        os_workgroup_leave(impl->workgroup, &joinToken);
    }
}

void RealtimeThreadPool::dispatchAndWait(int numTasks, TaskFn fn, void* ctx) noexcept {
    if (numTasks <= 0 || fn == nullptr)
        return;

    const int workersAvailable = static_cast<int>(threads.size());
    if (!running.load(std::memory_order_acquire) || impl == nullptr || workersAvailable == 0 || numTasks == 1) {
        for (int i = 0; i < numTasks; ++i)
            fn(ctx, i);
        return;
    }

    const bool useSpin = lowLatencySpinEnabled.load(std::memory_order_relaxed);

    currentFn = fn;
    currentCtx = ctx;
    totalTasks = numTasks;
    currentBatchUsesSpinDone = useSpin;
    nextTaskIndex.store(0, std::memory_order_relaxed);
    activeWorkersRemaining.store(workersAvailable, std::memory_order_release);

    dispatchGeneration.fetch_add(1, std::memory_order_seq_cst);

    if (sleepingWorkers.load(std::memory_order_seq_cst) > 0) {
        for (int i = 0; i < workersAvailable; ++i)
            semaphore_signal(impl->workSemaphore);
    }

    // Audio callback thread executes tasks concurrently alongside workers
    while (true) {
        const int idx = nextTaskIndex.fetch_add(1, std::memory_order_acq_rel);
        if (idx >= numTasks)
            break;
        fn(ctx, idx);
    }

    if (useSpin) {
        while (activeWorkersRemaining.load(std::memory_order_acquire) > 0)
            cpuYield();
    } else {
        while (semaphore_wait(impl->doneSemaphore) == KERN_ABORTED) {
        }
    }
}

} // namespace plugit
