#include "PluginCacheManager.h"

#include <algorithm>
#include <memory>

namespace plugit {

class PluginCacheManager::ScanThread final : public juce::Thread {
public:
    ScanThread(PluginCacheManager& ownerMgr, bool clearFirst)
        : juce::Thread("PlugitLive.PluginScanner"), owner(ownerMgr), shouldClear(clearFirst) {}

    void run() override {
        owner.runScan(shouldClear);
    }

private:
    PluginCacheManager& owner;
    bool shouldClear = false;
};

PluginCacheManager::PluginCacheManager() {
    appDataDir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                     .getChildFile("Application Support")
                     .getChildFile("PlugitLive");
    appDataDir.createDirectory();
}

PluginCacheManager::~PluginCacheManager() {
    stopScan();
}

void PluginCacheManager::setAppDataDirectory(const juce::File& dir) {
    appDataDir = dir;
    appDataDir.createDirectory();
}

juce::File PluginCacheManager::getCacheFile() const {
    return appDataDir.getChildFile("PluginCache.xml");
}

juce::File PluginCacheManager::getFailuresFile() const {
    return appDataDir.getChildFile("PluginScanFailures.txt");
}

void PluginCacheManager::setScannerExecutable(const juce::File& scannerExe) {
    scannerExecutableOverride = scannerExe;
}

juce::File PluginCacheManager::resolveScannerExecutable() const {
    if (scannerExecutableOverride.existsAsFile())
        return scannerExecutableOverride;

    const auto selfExe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    const auto sibling = selfExe.getSiblingFile("PlugitLiveScanner");
    if (sibling.existsAsFile())
        return sibling;

    const auto bundleRelative = selfExe.getParentDirectory().getChildFile("PlugitLiveScanner");
    if (bundleRelative.existsAsFile())
        return bundleRelative;

    return sibling;
}

void PluginCacheManager::loadCacheFromDisk() {
    const auto cacheFile = getCacheFile();
    if (!cacheFile.existsAsFile())
        return;

    if (auto xml = juce::XmlDocument::parse(cacheFile)) {
        const juce::ScopedLock sl(listLock);
        knownPlugins.recreateFromXml(*xml);
    }
    sendChangeMessage();
}

void PluginCacheManager::saveCacheToDisk() const {
    appDataDir.createDirectory();
    std::unique_ptr<juce::XmlElement> xml;
    {
        const juce::ScopedLock sl(listLock);
        xml = knownPlugins.createXml();
    }
    if (xml != nullptr) {
        const auto cacheFile = getCacheFile();
        const auto tmpFile = appDataDir.getChildFile("PluginCache.xml.tmp");
        if (xml->writeTo(tmpFile))
            tmpFile.moveFileTo(cacheFile);
    }
}

void PluginCacheManager::clearCache() {
    {
        const juce::ScopedLock sl(listLock);
        knownPlugins.clear();
    }
    getCacheFile().deleteFile();
    getFailuresFile().deleteFile();
    sendChangeMessage();
}

void PluginCacheManager::startScanAsync(bool clearExisting) {
    if (scanning.load(std::memory_order_acquire))
        return;

    stopScan();
    cancelRequested.store(false, std::memory_order_release);
    scanning.store(true, std::memory_order_release);

    {
        const juce::ScopedLock sl(progressLock);
        progress = {};
        progress.scanning = true;
        progress.currentPlugin = "Discovering plugins...";
    }
    sendChangeMessage();

    scanThread = std::make_unique<ScanThread>(*this, clearExisting);
    scanThread->startThread();
}

void PluginCacheManager::stopScan() {
    cancelRequested.store(true, std::memory_order_release);
    if (scanThread != nullptr) {
        scanThread->signalThreadShouldExit();
        scanThread->stopThread(5000);
        scanThread.reset();
    }
    scanning.store(false, std::memory_order_release);
}

PluginCacheManager::ScanProgress PluginCacheManager::getScanProgress() const {
    const juce::ScopedLock sl(progressLock);
    return progress;
}

juce::Array<juce::PluginDescription> PluginCacheManager::getCachedPluginsSnapshot() const {
    const juce::ScopedLock sl(listLock);
    auto types = knownPlugins.getTypes();
    std::sort(types.begin(), types.end(), [](const juce::PluginDescription& a, const juce::PluginDescription& b) {
        const int cmp = a.name.compareIgnoreCase(b.name);
        if (cmp != 0)
            return cmp < 0;
        return a.pluginFormatName.compareIgnoreCase(b.pluginFormatName) < 0;
    });
    return types;
}

std::pair<int, int> PluginCacheManager::getCachedFormatCounts() const {
    const juce::ScopedLock sl(listLock);
    int auCount = 0;
    int vst3Count = 0;
    for (const auto& d : knownPlugins.getTypes()) {
        if (d.pluginFormatName.containsIgnoreCase("AudioUnit"))
            ++auCount;
        else if (d.pluginFormatName.containsIgnoreCase("VST3"))
            ++vst3Count;
    }
    return {auCount, vst3Count};
}

juce::String PluginCacheManager::getFailureLogText() const {
    const auto f = getFailuresFile();
    if (f.existsAsFile())
        return f.loadFileAsString();
    return {};
}

void PluginCacheManager::appendFailureLog(const juce::String& line) {
    appDataDir.createDirectory();
    const auto timestamp = juce::Time::getCurrentTime().toISO8601(true);
    getFailuresFile().appendText("[" + timestamp + "] " + line + "\n");
}

void PluginCacheManager::runScan(bool clearExisting) {
    struct ScanJob {
        juce::String formatArg;  // "AU" or "VST3"
        juce::String fileOrId;
        juce::String displayName;
    };

    if (clearExisting) {
        {
            const juce::ScopedLock sl(listLock);
            knownPlugins.clear();
        }
        getFailuresFile().deleteFile();
    }

    std::vector<ScanJob> jobs;

    {
        juce::AudioUnitPluginFormat auFormat;
        const auto auIds = auFormat.searchPathsForPlugins(auFormat.getDefaultLocationsToSearch(), true, true);
        for (const auto& id : auIds) {
            jobs.push_back({"AU", id, id});
        }
    }

    {
        juce::VST3PluginFormat vst3Format;
        const auto vst3Files = vst3Format.searchPathsForPlugins(vst3Format.getDefaultLocationsToSearch(), true, true);
        for (const auto& file : vst3Files) {
            jobs.push_back({"VST3", file, juce::File(file).getFileNameWithoutExtension()});
        }
    }

    // If rescanning incrementally, skip files already represented in KnownPluginList
    if (!clearExisting) {
        const juce::ScopedLock sl(listLock);
        const auto existing = knownPlugins.getTypes();
        jobs.erase(
            std::remove_if(jobs.begin(), jobs.end(), [&](const ScanJob& job) {
                for (const auto& desc : existing) {
                    if (desc.fileOrIdentifier == job.fileOrId)
                        return true;
                }
                return false;
            }),
            jobs.end());
    }

    const int total = static_cast<int>(jobs.size());
    {
        const juce::ScopedLock sl(progressLock);
        progress.scanning = true;
        progress.scannedCount = 0;
        progress.totalCount = total;
        progress.failureCount = 0;
        progress.currentPlugin = total > 0 ? jobs[0].displayName : "Up to date";
    }
    sendChangeMessage();

    const juce::File scannerExe = resolveScannerExecutable();
    if (total > 0 && !scannerExe.existsAsFile()) {
        appendFailureLog("Scanner executable missing: " + scannerExe.getFullPathName());
        const juce::ScopedLock sl(progressLock);
        progress.scanning = false;
        progress.failureCount = 1;
        progress.currentPlugin = "Scanner missing";
        scanning.store(false, std::memory_order_release);
        sendChangeMessage();
        return;
    }

    struct ActiveWorker {
        std::unique_ptr<juce::ChildProcess> process;
        ScanJob job;
        juce::File tempOutFile;
        juce::int64 startMs = 0;
        int timeoutMs = 20000;
    };

    constexpr int kMaxWorkers = 4;
    std::vector<ActiveWorker> activeWorkers;
    size_t nextJobIdx = 0;
    int completedCount = 0;
    int failuresCount = 0;
    int savesCounter = 0;

    while ((nextJobIdx < jobs.size() || !activeWorkers.empty()) &&
           !cancelRequested.load(std::memory_order_acquire)) {

        // Launch new workers up to concurrency limit
        while (activeWorkers.size() < kMaxWorkers && nextJobIdx < jobs.size()) {
            const ScanJob& job = jobs[nextJobIdx++];
            ActiveWorker worker;
            worker.job = job;
            worker.tempOutFile = juce::File::createTempFile(".plugitscan.xml");
            worker.startMs = juce::Time::currentTimeMillis();
            worker.timeoutMs = job.fileOrId.containsIgnoreCase("WaveShell") ? 60000 : 20000;
            worker.process = std::make_unique<juce::ChildProcess>();

            juce::StringArray cmd;
            cmd.add(scannerExe.getFullPathName());
            cmd.add("--format");
            cmd.add(job.formatArg);
            cmd.add("--file");
            cmd.add(job.fileOrId);
            cmd.add("--out");
            cmd.add(worker.tempOutFile.getFullPathName());

            {
                const juce::ScopedLock sl(progressLock);
                progress.currentPlugin = job.displayName;
            }

            if (worker.process->start(cmd)) {
                activeWorkers.push_back(std::move(worker));
            } else {
                worker.tempOutFile.deleteFile();
                ++completedCount;
                ++failuresCount;
                appendFailureLog("Failed to launch scanner for " + job.formatArg + ": " + job.fileOrId);
            }
        }

        // Poll active workers
        const juce::int64 nowMs = juce::Time::currentTimeMillis();
        for (size_t i = 0; i < activeWorkers.size();) {
            auto& w = activeWorkers[i];
            const bool stillRunning = w.process->isRunning();
            const bool timedOut = stillRunning && ((nowMs - w.startMs) > w.timeoutMs);

            if (!stillRunning || timedOut) {
                if (timedOut) {
                    w.process->kill();
                    ++failuresCount;
                    appendFailureLog("TIMEOUT (" + juce::String(w.timeoutMs / 1000) + "s) " +
                                     w.job.formatArg + ": " + w.job.fileOrId);
                } else {
                    const uint32_t exitCode = w.process->getExitCode();
                    if (exitCode == 0 && w.tempOutFile.existsAsFile()) {
                        if (auto xml = juce::XmlDocument::parse(w.tempOutFile)) {
                            int addedForFile = 0;
                            for (auto* child : xml->getChildIterator()) {
                                juce::PluginDescription desc;
                                if (desc.loadFromXml(*child)) {
                                    const juce::ScopedLock sl(listLock);
                                    knownPlugins.addType(desc);
                                    ++addedForFile;
                                }
                            }
                            juce::ignoreUnused(addedForFile);
                        }
                    } else {
                        ++failuresCount;
                        appendFailureLog("CRASH/ERROR (exit " + juce::String(static_cast<int>(exitCode)) + ") " +
                                         w.job.formatArg + ": " + w.job.fileOrId);
                    }
                }

                w.tempOutFile.deleteFile();
                activeWorkers.erase(activeWorkers.begin() + static_cast<ptrdiff_t>(i));

                ++completedCount;
                ++savesCounter;

                {
                    const juce::ScopedLock sl(progressLock);
                    progress.scannedCount = completedCount;
                    progress.failureCount = failuresCount;
                }

                if (savesCounter >= 5) {
                    savesCounter = 0;
                    saveCacheToDisk();
                    sendChangeMessage();
                }
            } else {
                ++i;
            }
        }

        juce::Thread::sleep(20);
    }

    // Clean up any leftover workers if cancelled
    if (cancelRequested.load(std::memory_order_acquire)) {
        for (auto& w : activeWorkers) {
            if (w.process->isRunning())
                w.process->kill();
            w.tempOutFile.deleteFile();
        }
        activeWorkers.clear();
    }

    saveCacheToDisk();

    {
        const juce::ScopedLock sl(progressLock);
        progress.scanning = false;
        progress.scannedCount = completedCount;
        progress.failureCount = failuresCount;
        progress.currentPlugin = "Ready";
    }
    scanning.store(false, std::memory_order_release);
    sendChangeMessage();
}

} // namespace plugit
