#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>

#include <atomic>
#include <vector>

namespace plugit {

/**
 * Out-of-process AU/VST3 plugin scanner and persistent XML cache manager.
 * Guarantees that crashing or hanging third-party plugins cannot bring down
 * the live host process.
 */
class PluginCacheManager final : public juce::ChangeBroadcaster {
public:
    struct ScanProgress {
        bool scanning = false;
        int scannedCount = 0;
        int totalCount = 0;
        int failureCount = 0;
        juce::String currentPlugin;
    };

    PluginCacheManager();
    ~PluginCacheManager() override;

    void setAppDataDirectory(const juce::File& dir);
    juce::File getCacheFile() const;
    juce::File getFailuresFile() const;

    /** Override path to PlugitLiveScanner (used by unit tests). */
    void setScannerExecutable(const juce::File& scannerExe);
    juce::File resolveScannerExecutable() const;

    /** Loads PluginCache.xml into memory immediately on startup. */
    void loadCacheFromDisk();
    void saveCacheToDisk() const;
    void clearCache();

    /** Starts an asynchronous out-of-process scan of all AU and VST3 plugins. */
    void startScanAsync(bool clearExisting = false);
    void stopScan();

    bool isScanning() const noexcept { return scanning.load(std::memory_order_acquire); }
    ScanProgress getScanProgress() const;

    /** Thread-safe snapshot of all cached plugin descriptions (sorted by name). */
    juce::Array<juce::PluginDescription> getCachedPluginsSnapshot() const;

    /** Counts of cached AU and VST3 plugins. */
    std::pair<int, int> getCachedFormatCounts() const;

    juce::String getFailureLogText() const;

private:
    class ScanThread;

    void runScan(bool clearExisting);
    void appendFailureLog(const juce::String& line);

    mutable juce::CriticalSection listLock;
    juce::KnownPluginList knownPlugins;

    mutable juce::CriticalSection progressLock;
    ScanProgress progress;

    std::atomic<bool> scanning{false};
    std::atomic<bool> cancelRequested{false};
    std::unique_ptr<ScanThread> scanThread;

    juce::File appDataDir;
    juce::File scannerExecutableOverride;
};

} // namespace plugit
