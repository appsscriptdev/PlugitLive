#include "engine/AudioEngine.h"
#include "engine/CoreAudioHalDriver.h"
#include "plugins/PluginCacheManager.h"
#include "session/SessionManager.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>

#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <vector>

namespace {

#define REQUIRE_TRUE(cond)                                                                         \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::cerr << "FAILED at line " << __LINE__ << ": " << #cond << std::endl;             \
            return false;                                                                          \
        }                                                                                          \
    } while (false)

class MockPluginBase : public juce::AudioPluginInstance {
public:
    MockPluginBase(const juce::String& pluginName, int inCh = 2, int outCh = 2)
        : juce::AudioPluginInstance(BusesProperties()
                                        .withInput("Input", juce::AudioChannelSet::canonicalChannelSet(inCh), true)
                                        .withOutput("Output", juce::AudioChannelSet::canonicalChannelSet(outCh), true)),
          name(pluginName) {}

    const juce::String getName() const override { return name; }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}

    void fillInPluginDescription(juce::PluginDescription& desc) const override {
        desc.name = name;
        desc.pluginFormatName = "Mock";
        desc.numInputChannels = getTotalNumInputChannels();
        desc.numOutputChannels = getTotalNumOutputChannels();
    }

private:
    juce::String name;
};

class MockLatencyPlugin final : public MockPluginBase {
public:
    MockLatencyPlugin(const juce::String& pluginName, int initialLatency)
        : MockPluginBase(pluginName, 2, 2), delaySamples(initialLatency) {
        setLatencySamples(initialLatency);
        ring.assign(2, std::vector<float>(8192, 0.0f));
    }

    void setSimulatedLatency(int newLatency) {
        delaySamples = newLatency;
        std::fill(ring[0].begin(), ring[0].end(), 0.0f);
        std::fill(ring[1].begin(), ring[1].end(), 0.0f);
        writePos = 0;
        setLatencySamples(newLatency);
    }

    void prepareToPlay(double, int) override {
        std::fill(ring[0].begin(), ring[0].end(), 0.0f);
        std::fill(ring[1].begin(), ring[1].end(), 0.0f);
        writePos = 0;
    }

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        const int numSamples = buffer.getNumSamples();
        const int numCh = std::min(2, buffer.getNumChannels());
        const size_t cap = ring[0].size();

        for (int i = 0; i < numSamples; ++i) {
            for (int c = 0; c < numCh; ++c) {
                float* ptr = buffer.getWritePointer(c);
                const float in = ptr[i];
                ring[static_cast<size_t>(c)][writePos] = in;
                if (delaySamples == 0) {
                    ptr[i] = in;
                } else {
                    const size_t rp = (writePos + cap - static_cast<size_t>(delaySamples)) % cap;
                    ptr[i] = ring[static_cast<size_t>(c)][rp];
                }
            }
            writePos = (writePos + 1) % cap;
        }
    }

private:
    int delaySamples = 0;
    std::vector<std::vector<float>> ring;
    size_t writePos = 0;
};

class MockClockCapturePlugin final : public MockPluginBase {
public:
    struct CapturedBlock {
        int64_t timeInSamples = -1;
        double timeInSeconds = -1.0;
        double bpm = 0.0;
        double ppq = -1.0;
        bool playing = false;
    };

    explicit MockClockCapturePlugin(const juce::String& n) : MockPluginBase(n, 2, 2) {}

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {
        if (auto* ph = getPlayHead()) {
            if (auto pos = ph->getPosition()) {
                CapturedBlock b;
                b.timeInSamples = pos->getTimeInSamples().orFallback(-1);
                b.timeInSeconds = pos->getTimeInSeconds().orFallback(-1.0);
                b.bpm = pos->getBpm().orFallback(0.0);
                b.ppq = pos->getPpqPosition().orFallback(-1.0);
                b.playing = pos->getIsPlaying();
                captured.push_back(b);
            }
        }
    }

    std::vector<CapturedBlock> captured;
};

class MockNaNPlugin final : public MockPluginBase {
public:
    MockNaNPlugin() : MockPluginBase("NaNGen", 2, 2) {}
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        if (buffer.getNumChannels() > 0 && buffer.getNumSamples() > 0) {
            buffer.setSample(0, 0, std::numeric_limits<float>::quiet_NaN());
            if (buffer.getNumChannels() > 1)
                buffer.setSample(1, 0, std::numeric_limits<float>::infinity());
        }
    }
};

struct OfflineBuffers {
    std::vector<std::vector<float>> inData;
    std::vector<std::vector<float>> outData;
    std::vector<const float*> inPtrs;
    std::vector<float*> outPtrs;

    OfflineBuffers(int numIn, int numOut, int blockSize)
        : inData(static_cast<size_t>(numIn), std::vector<float>(static_cast<size_t>(blockSize), 0.0f)),
          outData(static_cast<size_t>(numOut), std::vector<float>(static_cast<size_t>(blockSize), 0.0f)),
          inPtrs(static_cast<size_t>(numIn)),
          outPtrs(static_cast<size_t>(numOut)) {
        for (int i = 0; i < numIn; ++i)
            inPtrs[static_cast<size_t>(i)] = inData[static_cast<size_t>(i)].data();
        for (int i = 0; i < numOut; ++i)
            outPtrs[static_cast<size_t>(i)] = outData[static_cast<size_t>(i)].data();
    }

    void clearInputs() {
        for (auto& v : inData)
            std::fill(v.begin(), v.end(), 0.0f);
    }
};

// Test 1: PDC Impulse Time-Alignment across block sizes 64, 128, 256
bool testPdcImpulseAlignment() {
    for (int blockSize : {64, 128, 256}) {
        plugit::AudioEngine engine;
        engine.prepareForDirectProcessing(48000.0, blockSize, 2);

        const uint64_t ch1 = engine.addChannel("Ch1", 1);
        const uint64_t ch2 = engine.addChannel("Ch2", 1);
        const uint64_t ch3 = engine.addChannel("Ch3", 1);

        engine.setChannelInputRouting(ch1, {plugit::RoutingMode::Stereo, 0, 1});
        engine.setChannelOutputRouting(ch1, {plugit::RoutingMode::Stereo, 0, 1});

        engine.setChannelInputRouting(ch2, {plugit::RoutingMode::Stereo, 0, 1});
        engine.setChannelOutputRouting(ch2, {plugit::RoutingMode::Stereo, 2, 3});

        engine.setChannelInputRouting(ch3, {plugit::RoutingMode::Stereo, 0, 1});
        engine.setChannelOutputRouting(ch3, {plugit::RoutingMode::Stereo, 4, 5});

        auto snap = engine.getChannelsSnapshot();
        auto p1 = std::make_shared<MockLatencyPlugin>("L0", 0);
        auto p2 = std::make_shared<MockLatencyPlugin>("L137", 137);
        auto p3 = std::make_shared<MockLatencyPlugin>("L512", 512);

        REQUIRE_TRUE(engine.loadPluginInstance(ch1, snap[0].slots[0].slotId, p1));
        REQUIRE_TRUE(engine.loadPluginInstance(ch2, snap[1].slots[0].slotId, p2));
        REQUIRE_TRUE(engine.loadPluginInstance(ch3, snap[2].slots[0].slotId, p3));

        REQUIRE_TRUE(engine.getGlobalMaxLatencySamples() == 512);

        // Settle crossfades with 256 samples of silence first
        OfflineBuffers io(2, 6, blockSize);
        for (int s = 0; s < 512; s += blockSize) {
            io.clearInputs();
            engine.processAudioBlock(io.inPtrs.data(), 2, io.outPtrs.data(), 6, blockSize);
        }

        // Now inject an impulse at sample 0 and record 1024 samples
        std::vector<std::vector<float>> recorded(6);
        const int totalSamples = 1024;
        for (int offset = 0; offset < totalSamples; offset += blockSize) {
            io.clearInputs();
            if (offset == 0) {
                io.inData[0][0] = 1.0f;
                io.inData[1][0] = 1.0f;
            }
            engine.processAudioBlock(io.inPtrs.data(), 2, io.outPtrs.data(), 6, blockSize);
            for (int c = 0; c < 6; ++c)
                recorded[static_cast<size_t>(c)].insert(recorded[static_cast<size_t>(c)].end(),
                                                        io.outData[static_cast<size_t>(c)].begin(),
                                                        io.outData[static_cast<size_t>(c)].end());
        }

        for (int c = 0; c < 6; ++c) {
            for (int i = 0; i < totalSamples; ++i) {
                const float expected = (i == 512) ? 1.0f : 0.0f;
                if (std::abs(recorded[static_cast<size_t>(c)][static_cast<size_t>(i)] - expected) > 1e-5f) {
                    std::cerr << "BlockSize=" << blockSize << " Ch=" << c << " sample=" << i
                              << " got=" << recorded[static_cast<size_t>(c)][static_cast<size_t>(i)]
                              << " expected=" << expected << std::endl;
                    return false;
                }
            }
        }
    }
    return true;
}

// Test 2 & 3: Dynamic Latency Update + Bypass Recalculation
bool testDynamicLatencyAndBypass() {
    plugit::AudioEngine engine;
    const int blockSize = 128;
    engine.prepareForDirectProcessing(48000.0, blockSize, 2);

    const uint64_t ch1 = engine.addChannel("Ch1", 1);
    const uint64_t ch2 = engine.addChannel("Ch2", 1);
    const uint64_t ch3 = engine.addChannel("Ch3", 1);

    engine.setChannelInputRouting(ch1, {plugit::RoutingMode::Stereo, 0, 1});
    engine.setChannelOutputRouting(ch1, {plugit::RoutingMode::Stereo, 0, 1});
    engine.setChannelInputRouting(ch2, {plugit::RoutingMode::Stereo, 0, 1});
    engine.setChannelOutputRouting(ch2, {plugit::RoutingMode::Stereo, 2, 3});
    engine.setChannelInputRouting(ch3, {plugit::RoutingMode::Stereo, 0, 1});
    engine.setChannelOutputRouting(ch3, {plugit::RoutingMode::Stereo, 4, 5});

    auto snap = engine.getChannelsSnapshot();
    auto p1 = std::make_shared<MockLatencyPlugin>("L0", 0);
    auto p2 = std::make_shared<MockLatencyPlugin>("L137", 137);
    auto p3 = std::make_shared<MockLatencyPlugin>("L512", 512);

    engine.loadPluginInstance(ch1, snap[0].slots[0].slotId, p1);
    engine.loadPluginInstance(ch2, snap[1].slots[0].slotId, p2);
    engine.loadPluginInstance(ch3, snap[2].slots[0].slotId, p3);

    // Dynamic update: Ch2 jumps from 137 -> 1024
    p2->setSimulatedLatency(1024);
    engine.rebuildRenderGraph();
    REQUIRE_TRUE(engine.getGlobalMaxLatencySamples() == 1024);

    OfflineBuffers io(2, 6, blockSize);
    // Flush old buffers & crossfades
    for (int s = 0; s < 2048; s += blockSize) {
        io.clearInputs();
        engine.processAudioBlock(io.inPtrs.data(), 2, io.outPtrs.data(), 6, blockSize);
    }

    std::vector<std::vector<float>> recorded(6);
    for (int offset = 0; offset < 1536; offset += blockSize) {
        io.clearInputs();
        if (offset == 0) {
            io.inData[0][0] = 1.0f;
            io.inData[1][0] = 1.0f;
        }
        engine.processAudioBlock(io.inPtrs.data(), 2, io.outPtrs.data(), 6, blockSize);
        for (int c = 0; c < 6; ++c)
            recorded[static_cast<size_t>(c)].insert(recorded[static_cast<size_t>(c)].end(),
                                                    io.outData[static_cast<size_t>(c)].begin(),
                                                    io.outData[static_cast<size_t>(c)].end());
    }

    for (int c = 0; c < 6; ++c) {
        REQUIRE_TRUE(std::abs(recorded[static_cast<size_t>(c)][1024] - 1.0f) < 1e-5f);
    }

    // Bypass Ch2's 1024-sample plugin -> global max must drop back to 512
    engine.setSlotBypassed(ch2, snap[1].slots[0].slotId, true);
    REQUIRE_TRUE(engine.getGlobalMaxLatencySamples() == 512);

    for (int s = 0; s < 2048; s += blockSize) {
        io.clearInputs();
        engine.processAudioBlock(io.inPtrs.data(), 2, io.outPtrs.data(), 6, blockSize);
    }

    for (auto& v : recorded)
        v.clear();
    for (int offset = 0; offset < 1024; offset += blockSize) {
        io.clearInputs();
        if (offset == 0) {
            io.inData[0][0] = 1.0f;
            io.inData[1][0] = 1.0f;
        }
        engine.processAudioBlock(io.inPtrs.data(), 2, io.outPtrs.data(), 6, blockSize);
        for (int c = 0; c < 6; ++c)
            recorded[static_cast<size_t>(c)].insert(recorded[static_cast<size_t>(c)].end(),
                                                    io.outData[static_cast<size_t>(c)].begin(),
                                                    io.outData[static_cast<size_t>(c)].end());
    }

    for (int c = 0; c < 6; ++c) {
        REQUIRE_TRUE(std::abs(recorded[static_cast<size_t>(c)][512] - 1.0f) < 1e-5f);
    }
    return true;
}

// Test 4: Shared MasterPlayHead Synchronization
bool testSharedPlayHeadSync() {
    plugit::AudioEngine engine;
    const int blockSize = 128;
    engine.prepareForDirectProcessing(48000.0, blockSize, 3);
    engine.setBpm(128.0);

    const uint64_t ch1 = engine.addChannel("C1", 1);
    const uint64_t ch2 = engine.addChannel("C2", 1);
    const uint64_t ch3 = engine.addChannel("C3", 1);

    auto snap = engine.getChannelsSnapshot();
    auto p1 = std::make_shared<MockClockCapturePlugin>("Clk1");
    auto p2 = std::make_shared<MockClockCapturePlugin>("Clk2");
    auto p3 = std::make_shared<MockClockCapturePlugin>("Clk3");

    engine.loadPluginInstance(ch1, snap[0].slots[0].slotId, p1);
    engine.loadPluginInstance(ch2, snap[1].slots[0].slotId, p2);
    engine.loadPluginInstance(ch3, snap[2].slots[0].slotId, p3);

    OfflineBuffers io(2, 2, blockSize);
    for (int b = 0; b < 5; ++b) {
        engine.processAudioBlock(io.inPtrs.data(), 2, io.outPtrs.data(), 2, blockSize);
    }

    REQUIRE_TRUE(p1->captured.size() == 5);
    REQUIRE_TRUE(p2->captured.size() == 5);
    REQUIRE_TRUE(p3->captured.size() == 5);

    for (size_t b = 0; b < 5; ++b) {
        const int64_t expectedSamples = static_cast<int64_t>(b) * blockSize;
        REQUIRE_TRUE(p1->captured[b].timeInSamples == expectedSamples);
        REQUIRE_TRUE(p2->captured[b].timeInSamples == expectedSamples);
        REQUIRE_TRUE(p3->captured[b].timeInSamples == expectedSamples);
        REQUIRE_TRUE(std::abs(p1->captured[b].bpm - 128.0) < 1e-6);
        REQUIRE_TRUE(p1->captured[b].ppq == p2->captured[b].ppq);
        REQUIRE_TRUE(p2->captured[b].ppq == p3->captured[b].ppq);
    }
    return true;
}

// Test 5: Routing, Summing, Mono/Stereo, NaN Sanitization, Reordering
bool testRoutingSummingAndReorder() {
    plugit::AudioEngine engine;
    const int blockSize = 64;
    engine.prepareForDirectProcessing(48000.0, blockSize, 2);

    const uint64_t ch1 = engine.addChannel("Ch1", 1);
    const uint64_t ch2 = engine.addChannel("Ch2", 1);
    const uint64_t ch3 = engine.addChannel("Ch3", 1);

    // Ch1: Mono in 0 -> Stereo out 0-1, gain 0.25
    engine.setChannelInputRouting(ch1, {plugit::RoutingMode::Mono, 0, -1});
    engine.setChannelOutputRouting(ch1, {plugit::RoutingMode::Stereo, 0, 1});
    engine.setChannelGain(ch1, 0.25f);

    // Ch2: Stereo in 0-1 -> Stereo out 0-1, gain 0.50 (sums with Ch1)
    engine.setChannelInputRouting(ch2, {plugit::RoutingMode::Stereo, 0, 1});
    engine.setChannelOutputRouting(ch2, {plugit::RoutingMode::Stereo, 0, 1});
    engine.setChannelGain(ch2, 0.50f);

    // Ch3: NaN plugin -> Stereo out 2-3 (must be sanitized to 0.0f)
    engine.setChannelInputRouting(ch3, {plugit::RoutingMode::Stereo, 0, 1});
    engine.setChannelOutputRouting(ch3, {plugit::RoutingMode::Stereo, 2, 3});
    auto snap = engine.getChannelsSnapshot();
    engine.loadPluginInstance(ch3, snap[2].slots[0].slotId, std::make_shared<MockNaNPlugin>());

    OfflineBuffers io(2, 4, blockSize);
    std::fill(io.inData[0].begin(), io.inData[0].end(), 1.0f);
    std::fill(io.inData[1].begin(), io.inData[1].end(), 1.0f);

    engine.processAudioBlock(io.inPtrs.data(), 2, io.outPtrs.data(), 4, blockSize);

    for (int i = 0; i < blockSize; ++i) {
        REQUIRE_TRUE(std::abs(io.outData[0][static_cast<size_t>(i)] - 0.75f) < 1e-6f);
        REQUIRE_TRUE(std::abs(io.outData[1][static_cast<size_t>(i)] - 0.75f) < 1e-6f);
        REQUIRE_TRUE(std::isfinite(io.outData[2][static_cast<size_t>(i)]));
        REQUIRE_TRUE(std::isfinite(io.outData[3][static_cast<size_t>(i)]));
        const float expectedSanitized = (i == 0) ? 0.0f : 1.0f;
        REQUIRE_TRUE(io.outData[2][static_cast<size_t>(i)] == expectedSanitized);
        REQUIRE_TRUE(io.outData[3][static_cast<size_t>(i)] == expectedSanitized);
    }

    // Reorder channels and verify order + summing integrity remain intact
    REQUIRE_TRUE(engine.moveChannel(0, 2));
    auto reordered = engine.getChannelsSnapshot();
    REQUIRE_TRUE(reordered[0].channelId == ch2);
    REQUIRE_TRUE(reordered[1].channelId == ch3);
    REQUIRE_TRUE(reordered[2].channelId == ch1);

    engine.processAudioBlock(io.inPtrs.data(), 2, io.outPtrs.data(), 4, blockSize);
    REQUIRE_TRUE(std::abs(io.outData[0][0] - 0.75f) < 1e-6f);
    return true;
}

// Test 6: Parallel vs Serial Bit-Exactness
bool testParallelVsSerialBitExactness() {
    auto runGraph = [](bool parallel, std::vector<float>& outFlat) {
        plugit::AudioEngine engine;
        const int blockSize = 128;
        engine.prepareForDirectProcessing(48000.0, blockSize, parallel ? 4 : 0);
        engine.setParallelProcessingEnabled(parallel);

        std::vector<int> latencies = {0, 31, 64, 128, 250, 7};
        for (size_t i = 0; i < latencies.size(); ++i) {
            const auto ch = engine.addChannel("P" + juce::String(i), 1);
            engine.setChannelInputRouting(ch, {plugit::RoutingMode::Stereo, 0, 1});
            engine.setChannelOutputRouting(ch, {plugit::RoutingMode::Stereo, 0, 1});
            engine.setChannelGain(ch, 0.1f * static_cast<float>(i + 1));
            auto snap = engine.getChannelsSnapshot();
            engine.loadPluginInstance(ch, snap[i].slots[0].slotId,
                                      std::make_shared<MockLatencyPlugin>("M", latencies[i]));
        }

        OfflineBuffers io(2, 2, blockSize);
        for (int b = 0; b < 8; ++b) {
            for (int s = 0; s < blockSize; ++s) {
                const float v = std::sin(0.05f * static_cast<float>(b * blockSize + s));
                io.inData[0][static_cast<size_t>(s)] = v;
                io.inData[1][static_cast<size_t>(s)] = v * 0.5f;
            }
            engine.processAudioBlock(io.inPtrs.data(), 2, io.outPtrs.data(), 2, blockSize);
            outFlat.insert(outFlat.end(), io.outData[0].begin(), io.outData[0].end());
            outFlat.insert(outFlat.end(), io.outData[1].begin(), io.outData[1].end());
        }
    };

    std::vector<float> parallelOut, serialOut;
    runGraph(true, parallelOut);
    runGraph(false, serialOut);

    REQUIRE_TRUE(parallelOut.size() == serialOut.size());
    float maxDiff = 0.0f;
    for (size_t i = 0; i < parallelOut.size(); ++i) {
        maxDiff = std::max(maxDiff, std::abs(parallelOut[i] - serialOut[i]));
    }
    REQUIRE_TRUE(maxDiff == 0.0f);
    return true;
}

// Test 7: Out-of-process Scanner + Cache Persistence
bool testOutOfProcessScannerAndCache() {
#ifndef PLUGITLIVE_SCANNER_PATH
    std::cerr << "PLUGITLIVE_SCANNER_PATH not defined" << std::endl;
    return false;
#else
    const juce::File scannerExe(PLUGITLIVE_SCANNER_PATH);
    REQUIRE_TRUE(scannerExe.existsAsFile());

    // Find an available non-Waves VST3 in /Library/Audio/Plug-Ins/VST3 for fast smoke test
    juce::File testVst3("/Library/Audio/Plug-Ins/VST3/DrGate.vst3");
    if (!testVst3.exists()) {
        juce::Array<juce::File> found;
        juce::File("/Library/Audio/Plug-Ins/VST3").findChildFiles(found, juce::File::findDirectories, false, "*.vst3");
        for (const auto& f : found) {
            if (!f.getFileName().containsIgnoreCase("WaveShell")) {
                testVst3 = f;
                break;
            }
        }
    }

    if (testVst3.exists()) {
        const auto outXml = juce::File::createTempFile(".testscan.xml");
        juce::ChildProcess proc;
        juce::StringArray args{scannerExe.getFullPathName(),
                               "--format", "VST3",
                               "--file", testVst3.getFullPathName(),
                               "--out", outXml.getFullPathName()};
        REQUIRE_TRUE(proc.start(args));
        REQUIRE_TRUE(proc.waitForProcessToFinish(15000));
        REQUIRE_TRUE(proc.getExitCode() == 0);
        REQUIRE_TRUE(outXml.existsAsFile());

        auto xml = juce::XmlDocument::parse(outXml);
        outXml.deleteFile();
        REQUIRE_TRUE(xml != nullptr);
        REQUIRE_TRUE(xml->getNumChildElements() >= 1);

        juce::PluginDescription desc;
        REQUIRE_TRUE(desc.loadFromXml(*xml->getFirstChildElement()));
        REQUIRE_TRUE(desc.pluginFormatName == "VST3");
    }

    // Verify cache directory write/read roundtrip
    const auto tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("PlugitLiveCacheTest");
    tempDir.deleteRecursively();
    plugit::PluginCacheManager mgr;
    mgr.setAppDataDirectory(tempDir);
    mgr.saveCacheToDisk();
    REQUIRE_TRUE(mgr.getCacheFile().existsAsFile());
    mgr.loadCacheFromDisk();
    tempDir.deleteRecursively();
    return true;
#endif
}

class MockBlockSizeCheckPlugin final : public MockPluginBase {
public:
    MockBlockSizeCheckPlugin() : MockPluginBase("BlockCheck", 2, 2) {}
    void prepareToPlay(double, int samplesPerBlockExpected) override {
        lastPreparedBlockSize = samplesPerBlockExpected;
    }
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
    int lastPreparedBlockSize = 0;
};

// Test 8: Exact prepareToPlay Block Size & 0-Sample Dry Engine Latency
bool testExactPrepareBlockSizeAndZeroDryLatency() {
    for (int bs : {32, 64}) {
        plugit::AudioEngine engine;
        engine.prepareForDirectProcessing(48000.0, bs, 2);

        const uint64_t ch = engine.addChannel("Dry", 1);
        engine.setChannelInputRouting(ch, {plugit::RoutingMode::Stereo, 0, 1});
        engine.setChannelOutputRouting(ch, {plugit::RoutingMode::Stereo, 0, 1});

        auto snap = engine.getChannelsSnapshot();
        auto p = std::make_shared<MockBlockSizeCheckPlugin>();
        REQUIRE_TRUE(engine.loadPluginInstance(ch, snap[0].slots[0].slotId, p));
        REQUIRE_TRUE(p->lastPreparedBlockSize == bs);
        REQUIRE_TRUE(engine.getGlobalMaxLatencySamples() == 0);

        OfflineBuffers io(2, 2, bs);
        io.inData[0][0] = 1.0f;
        io.inData[1][0] = -0.5f;
        engine.processAudioBlock(io.inPtrs.data(), 2, io.outPtrs.data(), 2, bs);
        REQUIRE_TRUE(io.outData[0][0] == 1.0f);
        REQUIRE_TRUE(io.outData[1][0] == -0.5f);
    }
    return true;
}

// Test 9: M4 Spin-Sync Parallel vs Serial Bit-Exactness at 32 & 64 samples
bool testSpinSync32And64BitExactness() {
    for (int bs : {32, 64}) {
        auto run = [bs](bool parallel, bool spin, std::vector<float>& outFlat) {
            plugit::AudioEngine engine;
            engine.prepareForDirectProcessing(48000.0, bs, parallel ? 4 : 0);
            engine.setParallelProcessingEnabled(parallel);
            engine.setLowLatencySpinEnabled(spin);

            for (int c = 0; c < 4; ++c) {
                const auto ch = engine.addChannel("S" + juce::String(c), 1);
                engine.setChannelInputRouting(ch, {plugit::RoutingMode::Stereo, 0, 1});
                engine.setChannelOutputRouting(ch, {plugit::RoutingMode::Stereo, 0, 1});
                auto snap = engine.getChannelsSnapshot();
                engine.loadPluginInstance(ch, snap[static_cast<size_t>(c)].slots[0].slotId,
                                          std::make_shared<MockLatencyPlugin>("D", c * 17));
            }

            OfflineBuffers io(2, 2, bs);
            for (int b = 0; b < 10; ++b) {
                for (int i = 0; i < bs; ++i) {
                    io.inData[0][static_cast<size_t>(i)] = std::sin(0.1f * static_cast<float>(b * bs + i));
                    io.inData[1][static_cast<size_t>(i)] = std::cos(0.1f * static_cast<float>(b * bs + i));
                }
                engine.processAudioBlock(io.inPtrs.data(), 2, io.outPtrs.data(), 2, bs);
                outFlat.insert(outFlat.end(), io.outData[0].begin(), io.outData[0].end());
                outFlat.insert(outFlat.end(), io.outData[1].begin(), io.outData[1].end());
            }
        };

        std::vector<float> spinParallelOut, serialOut;
        run(true, true, spinParallelOut);
        run(false, false, serialOut);
        REQUIRE_TRUE(spinParallelOut == serialOut);
    }
    return true;
}

// Test 10: Live CoreAudioHalDriver Verification (Scarlett Duplex + Zero-FIFO Private Aggregate)
bool testLiveCoreAudioHalDriver() {
    plugit::CoreAudioHalDriver driver;
    const auto inputs = driver.getAvailableInputDevices();
    const auto outputs = driver.getAvailableOutputDevices();
    if (inputs.isEmpty() || outputs.isEmpty())
        return true; // Headless CI without audio hardware

    auto silentCb = [](void* ctx,
                       const float* const*,
                       int,
                       float* const* out,
                       int numOut,
                       int numSamples) noexcept {
        for (int c = 0; c < numOut; ++c)
            juce::FloatVectorOperations::clear(out[c], numSamples);
        static_cast<std::atomic<int>*>(ctx)->fetch_add(1, std::memory_order_relaxed);
    };

    // 1. If Scarlett 6i6 USB is connected, test duplex 32 & 64 sample HAL callbacks
    juce::String scarlettName;
    for (const auto& name : inputs) {
        if (name.containsIgnoreCase("Scarlett") && outputs.contains(name)) {
            scarlettName = name;
            break;
        }
    }

    if (scarlettName.isNotEmpty()) {
        for (int bs : {32, 64}) {
            std::atomic<int> cbCount{0};
            plugit::CoreAudioHalDriver::Config cfg{scarlettName, scarlettName, 48000.0, bs};
            const auto err = driver.open(cfg, silentCb, &cbCount);
            REQUIRE_TRUE(err.isEmpty());
            juce::Thread::sleep(120);
            const auto metrics = driver.getLatencyMetrics();
            driver.close();

            std::cout << "    [Scarlett @ " << metrics.bufferSize << " smp] HAL="
                      << metrics.halDeltaSamples << " smp, HW="
                      << (metrics.inputDriverSamples + metrics.outputDriverSamples)
                      << " smp, TotalRTT=" << metrics.totalHardwareRttSamples << " smp ("
                      << (static_cast<double>(metrics.totalHardwareRttSamples) / metrics.sampleRate * 1000.0)
                      << " ms)" << std::endl;
            REQUIRE_TRUE(cbCount.load() >= 2);
            REQUIRE_TRUE(!metrics.isPrivateAggregate);
            REQUIRE_TRUE(metrics.totalHardwareRttSamples > 0 && metrics.totalHardwareRttSamples < 400);
        }
    }

    // 2. Test Private Aggregate Device (MacBook Air Microphone -> MacBook Air Speakers) if both exist
    if (inputs.contains("MacBook Air Microphone") && outputs.contains("MacBook Air Speakers")) {
        std::atomic<int> cbCount{0};
        plugit::CoreAudioHalDriver::Config cfg{"MacBook Air Microphone", "MacBook Air Speakers", 48000.0, 64};
        const auto err = driver.open(cfg, silentCb, &cbCount);
        REQUIRE_TRUE(err.isEmpty());
        juce::Thread::sleep(150);
        const auto metrics = driver.getLatencyMetrics();
        driver.close();

        std::cout << "    [Private Aggregate Mic->Speakers @ " << metrics.bufferSize << " smp] HAL="
                  << metrics.halDeltaSamples << " smp ("
                  << (static_cast<double>(metrics.halDeltaSamples) / metrics.sampleRate * 1000.0)
                  << " ms), TotalRTT=" << metrics.totalHardwareRttSamples << " smp" << std::endl;
        REQUIRE_TRUE(cbCount.load() >= 2);
        REQUIRE_TRUE(metrics.isPrivateAggregate);
        // Zero software FIFO: HAL delta should be ~212 smp (< 400), NOT 4029 smp!
        REQUIRE_TRUE(metrics.halDeltaSamples > 0 && metrics.halDeltaSamples < 400);
    }

    // Confirm no orphan private aggregate devices remain visible
    driver.refreshDeviceList();
    for (const auto& name : driver.getAvailableInputDevices()) {
        REQUIRE_TRUE(!name.contains("PlugitLive Low-Latency Aggregate"));
    }
    return true;
}

class MockParamPlugin final : public MockPluginBase {
public:
    MockParamPlugin(const juce::String& pluginName,
                    const juce::String& p1Id, const juce::String& p1Name, float p1Default,
                    const juce::String& p2Id, const juce::String& p2Name, float p2Default,
                    const juce::String& p3Id, const juce::String& p3Name, float p3Default)
        : MockPluginBase(pluginName, 2, 2) {
        p1 = new juce::AudioParameterFloat(juce::ParameterID{p1Id, 1}, p1Name, 0.0f, 1.0f, p1Default);
        p2 = new juce::AudioParameterFloat(juce::ParameterID{p2Id, 1}, p2Name, 0.0f, 1.0f, p2Default);
        p3 = new juce::AudioParameterFloat(juce::ParameterID{p3Id, 1}, p3Name, 0.0f, 1.0f, p3Default);
        addHostedParameter(std::unique_ptr<HostedParameter>(p1));
        addHostedParameter(std::unique_ptr<HostedParameter>(p2));
        addHostedParameter(std::unique_ptr<HostedParameter>(p3));
    }

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override {
        juce::XmlElement xml("MOCK_STATE");
        xml.setAttribute("p1", static_cast<double>(p1->get()));
        xml.setAttribute("p2", static_cast<double>(p2->get()));
        xml.setAttribute("p3", static_cast<double>(p3->get()));
        copyXmlToBinary(xml, destData);
    }

    void setStateInformation(const void* data, int sizeInBytes) override {
        if (auto xml = getXmlFromBinary(data, sizeInBytes)) {
            *p1 = static_cast<float>(xml->getDoubleAttribute("p1", p1->get()));
            *p2 = static_cast<float>(xml->getDoubleAttribute("p2", p2->get()));
            *p3 = static_cast<float>(xml->getDoubleAttribute("p3", p3->get()));
        }
    }

    void fillInPluginDescription(juce::PluginDescription& desc) const override {
        MockPluginBase::fillInPluginDescription(desc);
        desc.pluginFormatName = "Mock";
        desc.uniqueId = getName().hashCode();
    }

    juce::AudioParameterFloat* p1 = nullptr;
    juce::AudioParameterFloat* p2 = nullptr;
    juce::AudioParameterFloat* p3 = nullptr;
};

// Test 10: Scoped Snapshot Parameter Isolation (only target param changes)
bool testScopedSnapshotParamIsolation() {
    plugit::AudioEngine engine;
    engine.prepareForDirectProcessing(48000.0, 64, 0);
    plugit::SessionManager session(engine);

    const uint64_t ch1 = engine.addChannel("Vocals", 2);
    auto snap0 = engine.getChannelsSnapshot();

    auto tune = std::make_shared<MockParamPlugin>("Waves Tune",
                                                  "key", "Key", 0.25f,
                                                  "scale", "Scale", 0.50f,
                                                  "speed", "Speed", 0.75f);
    auto eq = std::make_shared<MockParamPlugin>("Patina EQ",
                                                "freq", "Freq", 0.40f,
                                                "gain", "Gain", 0.60f,
                                                "q", "Q", 0.30f);

    juce::PluginDescription tuneDesc;
    tune->fillInPluginDescription(tuneDesc);
    juce::PluginDescription eqDesc;
    eq->fillInPluginDescription(eqDesc);

    const uint64_t slotTune = snap0[0].slots[0].slotId;
    const uint64_t slotEq = snap0[0].slots[1].slotId;
    REQUIRE_TRUE(engine.loadPluginInstance(ch1, slotTune, tune, tuneDesc));
    REQUIRE_TRUE(engine.loadPluginInstance(ch1, slotEq, eq, eqDesc));

    // Capture Snapshot A scoped ONLY to Waves Tune -> Key (param index 0), nothing else
    plugit::SnapshotScopeSpec scope;
    scope.slotSpecs.push_back({ch1, slotTune, plugit::SlotSnapshotMode::SelectedParams, false, {0}});
    const uint64_t snapKeyG = session.captureSnapshot("Key of G", scope);

    // Mutate everything in both plugins + channel gain
    *tune->p1 = 0.85f;
    *tune->p2 = 0.10f;
    *tune->p3 = 0.90f;
    *eq->p1 = 0.95f;
    *eq->p2 = 0.05f;
    engine.setChannelGain(ch1, 0.5f);

    REQUIRE_TRUE(session.recallSnapshot(snapKeyG));

    // Only Tune->Key must revert to 0.25f; everything else stays at mutated values
    REQUIRE_TRUE(std::abs(tune->p1->get() - 0.25f) < 1e-5f);
    REQUIRE_TRUE(std::abs(tune->p2->get() - 0.10f) < 1e-5f);
    REQUIRE_TRUE(std::abs(tune->p3->get() - 0.90f) < 1e-5f);
    REQUIRE_TRUE(std::abs(eq->p1->get() - 0.95f) < 1e-5f);
    REQUIRE_TRUE(std::abs(eq->p2->get() - 0.05f) < 1e-5f);
    REQUIRE_TRUE(std::abs(engine.getChannelsSnapshot()[0].gainLinear - 0.5f) < 1e-5f);
    return true;
}

// Test 11: Scoped Snapshot Full-State & Update Isolation
bool testScopedSnapshotFullStateAndUpdate() {
    plugit::AudioEngine engine;
    engine.prepareForDirectProcessing(48000.0, 64, 0);
    plugit::SessionManager session(engine);

    const uint64_t ch1 = engine.addChannel("Main", 2);
    auto snap0 = engine.getChannelsSnapshot();

    auto tune = std::make_shared<MockParamPlugin>("Waves Tune",
                                                  "key", "Key", 0.20f,
                                                  "scale", "Scale", 0.40f,
                                                  "speed", "Speed", 0.60f);
    auto eq = std::make_shared<MockParamPlugin>("Patina EQ",
                                                "freq", "Freq", 0.30f,
                                                "gain", "Gain", 0.70f,
                                                "q", "Q", 0.50f);

    juce::PluginDescription tuneDesc, eqDesc;
    tune->fillInPluginDescription(tuneDesc);
    eq->fillInPluginDescription(eqDesc);

    const uint64_t slotTune = snap0[0].slots[0].slotId;
    const uint64_t slotEq = snap0[0].slots[1].slotId;
    engine.loadPluginInstance(ch1, slotTune, tune, tuneDesc);
    engine.loadPluginInstance(ch1, slotEq, eq, eqDesc);

    // Scope Snapshot B ONLY to Patina EQ (FullState + Bypass)
    plugit::SnapshotScopeSpec eqScope;
    eqScope.slotSpecs.push_back({ch1, slotEq, plugit::SlotSnapshotMode::FullState, true, {}});
    const uint64_t snapEqId = session.captureSnapshot("EQ Verse", eqScope);

    // Mutate both plugins & bypass
    *tune->p1 = 0.99f;
    *eq->p1 = 0.88f;
    *eq->p2 = 0.11f;
    engine.setSlotBypassed(ch1, slotEq, true);

    REQUIRE_TRUE(session.recallSnapshot(snapEqId));
    REQUIRE_TRUE(std::abs(eq->p1->get() - 0.30f) < 1e-5f);
    REQUIRE_TRUE(std::abs(eq->p2->get() - 0.70f) < 1e-5f);
    REQUIRE_TRUE(!engine.getSlotBypassed(ch1, slotEq));
    REQUIRE_TRUE(std::abs(tune->p1->get() - 0.99f) < 1e-5f); // Tune untouched!

    // Modify EQ and update snapshot (preserving its scope)
    *eq->p1 = 0.55f;
    engine.setSlotBypassed(ch1, slotEq, true);
    REQUIRE_TRUE(session.updateSnapshot(snapEqId));

    *eq->p1 = 0.01f;
    engine.setSlotBypassed(ch1, slotEq, false);
    REQUIRE_TRUE(session.recallSnapshot(snapEqId));
    REQUIRE_TRUE(std::abs(eq->p1->get() - 0.55f) < 1e-5f);
    REQUIRE_TRUE(engine.getSlotBypassed(ch1, slotEq));
    return true;
}

// Test 12: Session Save/Load & Auto-Save Round-Trip
bool testSessionSaveLoadAndAutoSaveRoundTrip() {
    const auto tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("PlugitLiveSessionTest");
    tempDir.deleteRecursively();
    tempDir.createDirectory();

    const juce::File sessionFile = tempDir.getChildFile("Show.plugitlive");
    const juce::File autoSaveFile = tempDir.getChildFile("AutoSave.plugitlive");

    uint64_t savedSnapshotId = 0;

    {
        plugit::AudioEngine engine1;
        engine1.prepareForDirectProcessing(48000.0, 64, 0);
        engine1.setBpm(134.0);
        plugit::SessionManager session1(engine1);
        session1.setAutoSaveFile(autoSaveFile);

        const uint64_t ch1 = engine1.addChannel("Lead Vox", 2);
        engine1.setChannelInputRouting(ch1, {plugit::RoutingMode::Mono, 1, -1});
        engine1.setChannelOutputRouting(ch1, {plugit::RoutingMode::Stereo, 0, 1});
        engine1.setChannelGain(ch1, 0.8f);

        auto snap0 = engine1.getChannelsSnapshot();
        auto tune = std::make_shared<MockParamPlugin>("Waves Tune",
                                                      "key", "Key", 0.25f,
                                                      "scale", "Scale", 0.50f,
                                                      "speed", "Speed", 0.75f);
        juce::PluginDescription tuneDesc;
        tune->fillInPluginDescription(tuneDesc);
        const uint64_t slotTune = snap0[0].slots[0].slotId;
        engine1.loadPluginInstance(ch1, slotTune, tune, tuneDesc);

        plugit::SnapshotScopeSpec scope;
        scope.slotSpecs.push_back({ch1, slotTune, plugit::SlotSnapshotMode::SelectedParams, false, {0}});
        savedSnapshotId = session1.captureSnapshot("Chorus Key", scope);

        // Mutate Key before saving session so live state differs from snapshot
        *tune->p1 = 0.90f;
        *tune->p2 = 0.15f;

        REQUIRE_TRUE(session1.saveSessionToFile(sessionFile, true));
        REQUIRE_TRUE(session1.autoSaveNow());
        REQUIRE_TRUE(sessionFile.existsAsFile());
        REQUIRE_TRUE(autoSaveFile.existsAsFile());
    }

    // Reload into a fresh engine & session manager
    {
        plugit::AudioEngine engine2;
        engine2.prepareForDirectProcessing(48000.0, 64, 0);
        plugit::SessionManager session2(engine2);
        session2.setAutoSaveFile(autoSaveFile);

        auto xml = juce::XmlDocument::parse(autoSaveFile);
        REQUIRE_TRUE(xml != nullptr);

        auto factory = [](const juce::PluginDescription& desc) -> std::shared_ptr<juce::AudioPluginInstance> {
            return std::make_shared<MockParamPlugin>(desc.name,
                                                     "key", "Key", 0.0f,
                                                     "scale", "Scale", 0.0f,
                                                     "speed", "Speed", 0.0f);
        };

        REQUIRE_TRUE(session2.deserializeSessionFromXml(*xml, true, factory));
        REQUIRE_TRUE(std::abs(engine2.getBpm() - 134.0) < 1e-5);
        REQUIRE_TRUE(session2.getCurrentSessionFile() == sessionFile);

        const auto reloadedCh = engine2.getChannelsSnapshot();
        REQUIRE_TRUE(reloadedCh.size() == 1);
        REQUIRE_TRUE(reloadedCh[0].name == "Lead Vox");
        REQUIRE_TRUE(reloadedCh[0].inputRouting.mode == plugit::RoutingMode::Mono);
        REQUIRE_TRUE(reloadedCh[0].inputRouting.leftChannel == 1);
        REQUIRE_TRUE(std::abs(reloadedCh[0].gainLinear - 0.8f) < 1e-5f);
        REQUIRE_TRUE(reloadedCh[0].slots[0].hasPlugin);

        auto* inst = dynamic_cast<MockParamPlugin*>(reloadedCh[0].slots[0].instancePtr);
        REQUIRE_TRUE(inst != nullptr);
        REQUIRE_TRUE(std::abs(inst->p1->get() - 0.90f) < 1e-5f);
        REQUIRE_TRUE(std::abs(inst->p2->get() - 0.15f) < 1e-5f);

        // Recall saved scoped snapshot -> ONLY Key reverts to 0.25f, Scale stays 0.15f
        REQUIRE_TRUE(session2.recallSnapshot(savedSnapshotId));
        REQUIRE_TRUE(std::abs(inst->p1->get() - 0.25f) < 1e-5f);
        REQUIRE_TRUE(std::abs(inst->p2->get() - 0.15f) < 1e-5f);
    }

    tempDir.deleteRecursively();
    return true;
}

} // namespace

int main() {
    juce::ScopedJuceInitialiser_GUI juceInit;

    struct TestCase {
        const char* name;
        bool (*fn)();
    };

    const TestCase cases[] = {
        {"PDC Impulse Time-Alignment (64/128/256)", testPdcImpulseAlignment},
        {"Dynamic Latency Update & Bypass PDC", testDynamicLatencyAndBypass},
        {"Shared MasterPlayHead Sync", testSharedPlayHeadSync},
        {"Routing, Summing, NaN Sanitization & Reorder", testRoutingSummingAndReorder},
        {"Parallel vs Serial Bit-Exactness", testParallelVsSerialBitExactness},
        {"Out-of-Process Scanner & Cache", testOutOfProcessScannerAndCache},
        {"Exact prepareToPlay Block Size & 0-Sample Dry", testExactPrepareBlockSizeAndZeroDryLatency},
        {"M4 Spin-Sync 32 & 64 Bit-Exactness", testSpinSync32And64BitExactness},
        {"Live CoreAudio HAL Driver (Scarlett & Aggregate)", testLiveCoreAudioHalDriver},
        {"Scoped Snapshot Parameter Isolation", testScopedSnapshotParamIsolation},
        {"Scoped Snapshot Full-State & Update Isolation", testScopedSnapshotFullStateAndUpdate},
        {"Session Save/Load & Auto-Save Round-Trip", testSessionSaveLoadAndAutoSaveRoundTrip},
    };

    int passed = 0;
    const int total = static_cast<int>(std::size(cases));
    for (const auto& tc : cases) {
        std::cout << "[RUN ] " << tc.name << std::endl;
        if (tc.fn()) {
            std::cout << "[PASS] " << tc.name << std::endl;
            ++passed;
        } else {
            std::cout << "[FAIL] " << tc.name << std::endl;
        }
    }

    std::cout << "\nResult: " << passed << "/" << total << " passed." << std::endl;
    return (passed == total) ? 0 : 1;
}
