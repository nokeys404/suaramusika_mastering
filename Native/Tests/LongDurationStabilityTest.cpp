#include "../Source/DSP/MasteringChain.h"
#include "../Source/Analysis/RealtimeAnalyzer.h"
#include "../Source/AI/AdaptiveBroadcastController.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>

#ifdef __linux__
#include <unistd.h>
static long readProcessRssKb() {
    long rssPages = 0;
    std::ifstream f("/proc/self/statm");
    long sizePages = 0;
    if (f >> sizePages >> rssPages) {
        return rssPages * (sysconf(_SC_PAGESIZE) / 1024);
    }
    return 0;
}
#else
static long readProcessRssKb() { return 0; }
#endif

using namespace ai_master;

// Supports TWO execution modes:
//  1) Default Accelerated Mode (no flags, or --seconds <N>):
//     Processes N seconds (default 7200 s = 2 hours @ 48 kHz = 345,600,000 stereo samples) as fast as possible
//     with dedicated background control/analysis thread + triple-buffered snapshot handoff.
//  2) Real-Time Wall-Clock Mode (--wall-clock [--seconds <N>] [--sample-rate <SR>] [--block-size <BS>]):
//     Paces audio blocks against std::chrono::steady_clock to measure real-time CPU load, buffer deadline
//     underruns, RSS memory stability, peak/True Peak limits, and zero NaN/Inf across real wall-clock duration
//     (e.g. --wall-clock --seconds 7200 for a full 2-hour continuous stream verification).
int main(int argc, char** argv) {
    bool wallClockMode = false;
    double sampleRate = 48000.0;
    int blockSize = 512;
    uint64_t totalSeconds = 7200; // Default: 2 hours

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--wall-clock") == 0) {
            wallClockMode = true;
        } else if (std::strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
            totalSeconds = static_cast<uint64_t>(std::max(1, std::atoi(argv[++i])));
        } else if (std::strcmp(argv[i], "--sample-rate") == 0 && i + 1 < argc) {
            sampleRate = std::clamp(std::atof(argv[++i]), 44100.0, 96000.0);
        } else if (std::strcmp(argv[i], "--block-size") == 0 && i + 1 < argc) {
            blockSize = std::clamp(std::atoi(argv[++i]), 64, 2048);
        }
    }

    const uint64_t totalBlocks = (totalSeconds * static_cast<uint64_t>(sampleRate)) / static_cast<uint64_t>(blockSize);

    std::cout << "=== AI Mastering Studio Stability Test ("
              << (wallClockMode ? "WALL-CLOCK REAL-TIME MODE" : "ACCELERATED SAMPLE-STREAM MODE")
              << ") ===\n";
    std::cout << "Duration: " << totalSeconds << " s | Sample Rate: " << sampleRate
              << " Hz | Block Size: " << blockSize << " | Total Blocks: " << totalBlocks << "\n";

    MasteringChain chain;
    chain.prepare(sampleRate, blockSize);

    RealtimeAnalyzer analyzer;
    analyzer.prepare(sampleRate);

    AdaptiveBroadcastController ai;
    MasteringChainSettings baseSettings;
    baseSettings.limiter.ceilingDb = -1.0f;
    baseSettings.limiter.emergencyLimiter = true;
    ai.reset(baseSettings);
    ai.setTargetConfig(getBroadcastTargetForPreset(BroadcastModePreset::VocalPlusMusic));

    WaitFreeTripleBuffer<PreparedChainSnapshot> chainTripleBuffer;
    chainTripleBuffer.reset(MasteringChain::prepareSnapshot(baseSettings, sampleRate, 1));

    std::atomic<bool> stopWorker{ false };
    std::atomic<uint64_t> aiCycles{ 0 };
    std::atomic<uint64_t> snapshotsBuilt{ 0 };

    // Dedicated background control/AI/analysis thread mirroring PluginProcessor::run()
    std::thread worker([&] {
        uint64_t seq = 2;
        uint64_t lastAiVer = 0;
        while (!stopWorker.load(std::memory_order_acquire)) {
            if (analyzer.processPendingAnalysis()) {
                ai.step(analyzer.getWorkingSnapshot(), baseSettings);
                aiCycles.fetch_add(1, std::memory_order_relaxed);
                const uint64_t ver = ai.getSettingsVersion();
                if (ver != lastAiVer) {
                    const auto snap = MasteringChain::prepareSnapshot(
                        ai.getWorkingSettings(), sampleRate, seq++);
                    chainTripleBuffer.write(snap);
                    snapshotsBuilt.fetch_add(1, std::memory_order_relaxed);
                    lastAiVer = ver;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(wallClockMode ? 15 : 1));
        }
    });

    std::vector<float> bufL(static_cast<size_t>(blockSize)), bufR(static_cast<size_t>(blockSize));

    const long rssStartKb = readProcessRssKb();
    const auto tStart = std::chrono::steady_clock::now();
    const double blockPeriodSec = static_cast<double>(blockSize) / sampleRate;
    const auto blockPeriodNs = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(blockPeriodSec));

    float globalMaxAbs = 0.0f;
    uint64_t nonFiniteCount = 0;
    uint64_t deadlineUnderruns = 0;
    double totalAudioCpuSec = 0.0;
    double maxBlockCpuMs = 0.0;

    float phase1 = 0.0f, phase2 = 0.0f, phase3 = 0.0f;
    const float inc1 = 2.0f * kPi * 110.0f / static_cast<float>(sampleRate);
    const float inc2 = 2.0f * kPi * 440.0f / static_cast<float>(sampleRate);
    const float inc3 = 2.0f * kPi * 3600.0f / static_cast<float>(sampleRate);

    auto nextDeadline = tStart + blockPeriodNs;
    PreparedChainSnapshot pendingSnap;

    for (uint64_t b = 0; b < totalBlocks; ++b) {
        const uint64_t sec = (b * static_cast<uint64_t>(blockSize)) / static_cast<uint64_t>(sampleRate);
        float amp = 0.25f;
        if (totalSeconds >= 30 && (sec % 300) >= 295) amp = 0.0f; // 5s silence pause every 5 min
        else if ((sec % 120) >= 10 && (sec % 120) < 20) amp = 1.15f; // Hot broadcast transient
        else if (totalSeconds < 30 && (sec % 3) == 1) amp = 1.10f;  // Short CI transient burst
        else if (totalSeconds >= 30 && (sec % 60) >= 30 && (sec % 60) < 50) amp = 0.12f; // Quiet speech passage

        for (int i = 0; i < blockSize; ++i) {
            const float bass = 0.55f * std::sin(phase1);
            const float mid  = 0.35f * std::sin(phase2);
            const float high = 0.20f * std::sin(phase3);
            bufL[i] = amp * (bass + mid + high);
            bufR[i] = amp * (bass + 0.85f * mid - 0.7f * high);
            phase1 += inc1; if (phase1 > 2.0f * kPi) phase1 -= 2.0f * kPi;
            phase2 += inc2; if (phase2 > 2.0f * kPi) phase2 -= 2.0f * kPi;
            phase3 += inc3; if (phase3 > 2.0f * kPi) phase3 -= 2.0f * kPi;
        }

        const auto blkStart = std::chrono::steady_clock::now();

        if (chainTripleBuffer.tryReadLatest(pendingSnap)) {
            chain.applyPreparedSnapshot(pendingSnap);
        }
        chain.process(bufL.data(), bufR.data(), blockSize);
        analyzer.pushFromAudioThread(bufL.data(), bufR.data(), blockSize);

        const auto blkEnd = std::chrono::steady_clock::now();
        const double blkSec = std::chrono::duration<double>(blkEnd - blkStart).count();
        totalAudioCpuSec += blkSec;
        maxBlockCpuMs = std::max(maxBlockCpuMs, blkSec * 1000.0);

        for (int i = 0; i < blockSize; ++i) {
            if (!std::isfinite(bufL[i]) || !std::isfinite(bufR[i])) {
                ++nonFiniteCount;
            }
            globalMaxAbs = std::max({ globalMaxAbs, std::abs(bufL[i]), std::abs(bufR[i]) });
        }

        if (wallClockMode) {
            if (blkEnd > nextDeadline) {
                ++deadlineUnderruns;
            } else {
                std::this_thread::sleep_until(nextDeadline);
            }
            nextDeadline += blockPeriodNs;
        }
    }

    stopWorker.store(true, std::memory_order_release);
    worker.join();
    analyzer.processPendingAnalysis();

    const auto tEnd = std::chrono::steady_clock::now();
    const long rssEndKb = readProcessRssKb();
    const double elapsedSec = std::chrono::duration<double>(tEnd - tStart).count();
    const double realtimeRatio = static_cast<double>(totalSeconds) / std::max(0.001, elapsedSec);
    const double audioCpuPercent = (totalAudioCpuSec / static_cast<double>(totalSeconds)) * 100.0;
    const auto finalSnap = analyzer.getLatestSnapshot();

    std::cout << "Wall-clock duration: " << elapsedSec << " s (" << realtimeRatio << "x real-time speed)\n";
    std::cout << "Audio callback CPU load: " << audioCpuPercent << "% (max block " << maxBlockCpuMs
              << " ms vs budget " << (blockPeriodSec * 1000.0) << " ms)\n";
    std::cout << "Deadline underruns: " << deadlineUnderruns << "\n";
    std::cout << "AI cycles executed: " << aiCycles.load()
              << " | Prepared snapshots published: " << snapshotsBuilt.load() << "\n";
    std::cout << "Non-finite samples: " << nonFiniteCount << "\n";
    std::cout << "Global max output peak: " << gainToDb(globalMaxAbs) << " dBFS (emergency limit -0.3 dBFS)\n";
    std::cout << "Output True Peak (last frame): " << finalSnap.loudness.truePeakDb << " dBTP\n";
    std::cout << "Final Integrated LUFS: " << finalSnap.loudness.integratedLufs << " LUFS\n";
    std::cout << "RSS Memory Start -> End: " << rssStartKb << " KB -> " << rssEndKb
              << " KB (delta " << (rssEndKb - rssStartKb) << " KB)\n";

    if (nonFiniteCount > 0 || globalMaxAbs > dbToGain(-0.28f)) {
        std::cerr << "[FAIL] Stability soak check failed safety thresholds!\n";
        return 1;
    }
    std::cout << "[PASS] Stability test passed cleanly with 0 NaNs & bounded peaks.\n";
    return 0;
}
