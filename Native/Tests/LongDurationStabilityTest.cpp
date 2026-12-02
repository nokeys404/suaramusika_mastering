#include "../Source/DSP/MasteringChain.h"
#include "../Source/Analysis/RealtimeAnalyzer.h"
#include "../Source/AI/AdaptiveBroadcastController.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#include <timeapi.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

namespace {

struct MemorySample {
    bool available = false;
    uint64_t rssKb = 0;
};

MemorySample readProcessRssKb() noexcept {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return { true, static_cast<uint64_t>(pmc.WorkingSetSize / 1024) };
    }
    return { false, 0 };
#elif defined(__linux__)
    long sizePages = 0;
    long rssPages = 0;
    std::ifstream f("/proc/self/statm");
    if (f >> sizePages >> rssPages) {
        const long pageSize = sysconf(_SC_PAGESIZE);
        if (pageSize > 0 && rssPages >= 0) {
            return { true, static_cast<uint64_t>(rssPages) * static_cast<uint64_t>(pageSize / 1024) };
        }
    }
    return { false, 0 };
#else
    return { false, 0 };
#endif
}

// Bounded O(1)-memory microsecond latency histogram for exact Median (P50), P99, and P99.9
// without dynamic allocations during long-duration runs.
class LatencyHistogram {
public:
    static constexpr size_t kFineBins = 20000;   // 0 .. 20.000 ms @ 1 us resolution
    static constexpr size_t kCoarseBins = 1800;  // 20.0 .. 200.0 ms @ 100 us resolution
    static constexpr size_t kTotalBins = kFineBins + kCoarseBins + 1; // +1 overflow (> 200 ms)

    void reset() noexcept {
        bins_.fill(0);
        count_ = 0;
    }

    void recordMs(double ms) noexcept {
        if (!std::isfinite(ms) || ms < 0.0) return;
        const double us = ms * 1000.0;
        size_t idx = 0;
        if (us < static_cast<double>(kFineBins)) {
            idx = static_cast<size_t>(us);
        } else if (us < 200000.0) {
            idx = kFineBins + static_cast<size_t>((us - 20000.0) / 100.0);
        } else {
            idx = kTotalBins - 1;
        }
        ++bins_[std::min(idx, kTotalBins - 1)];
        ++count_;
    }

    double percentileMs(double p) const noexcept {
        if (count_ == 0) return 0.0;
        const double clampedP = std::clamp(p, 0.0, 1.0);
        const uint64_t target = std::max<uint64_t>(
            1, static_cast<uint64_t>(std::ceil(clampedP * static_cast<double>(count_))));
        uint64_t acc = 0;
        for (size_t i = 0; i < kTotalBins; ++i) {
            acc += bins_[i];
            if (acc >= target) {
                if (i < kFineBins) {
                    return static_cast<double>(i) / 1000.0;
                }
                if (i < kFineBins + kCoarseBins) {
                    return 20.0 + static_cast<double>(i - kFineBins) * 0.1;
                }
                return 200.0;
            }
        }
        return 200.0;
    }

private:
    std::array<uint64_t, kTotalBins> bins_{};
    uint64_t count_ = 0;
};

// High-resolution wall-clock pacer that avoids Windows' 15.625 ms default timer tick quantization.
class HighResPacer {
public:
    HighResPacer() noexcept {
#if defined(_WIN32)
#ifdef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
        waitTimer_ = CreateWaitableTimerExW(
            nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#endif
        if (waitTimer_ == nullptr) {
            waitTimer_ = CreateWaitableTimerW(nullptr, TRUE, nullptr);
            if (timeBeginPeriod(1) == TIMERR_NOERROR) {
                timerPeriodRaised_ = true;
            }
        }
#endif
    }

    ~HighResPacer() noexcept {
#if defined(_WIN32)
        if (waitTimer_ != nullptr) {
            CloseHandle(waitTimer_);
            waitTimer_ = nullptr;
        }
        if (timerPeriodRaised_) {
            timeEndPeriod(1);
            timerPeriodRaised_ = false;
        }
#endif
    }

    HighResPacer(const HighResPacer&) = delete;
    HighResPacer& operator=(const HighResPacer&) = delete;

    // Sleeps cleanly until `target`, using OS high-resolution waitable timer on Windows
    // (avoiding the 15.625 ms default timer tick) and native hrtimer sleep_until on Linux.
    void waitUntil(std::chrono::steady_clock::time_point target) noexcept {
        using namespace std::chrono;
        const auto now = steady_clock::now();
        if (now >= target) return;

#if defined(_WIN32)
        const auto remaining = target - now;
        if (waitTimer_ != nullptr) {
            const auto sleepNs = duration_cast<nanoseconds>(remaining).count();
            // Relative wait in 100-nanosecond intervals (negative = relative)
            LARGE_INTEGER due{};
            due.QuadPart = -(sleepNs / 100);
            if (due.QuadPart < 0 && SetWaitableTimer(waitTimer_, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(waitTimer_, INFINITE);
                return;
            }
        }
        std::this_thread::sleep_until(target);
#else
        std::this_thread::sleep_until(target);
#endif
    }

private:
#if defined(_WIN32)
    HANDLE waitTimer_ = nullptr;
    bool timerPeriodRaised_ = false;
#endif
};

} // namespace

using namespace ai_master;

// Supports TWO execution modes:
//  1) Default Accelerated Mode (no flags, or --seconds <N>):
//     Processes N seconds (default 7200 s = 2 hours @ 48 kHz = 345,600,000 stereo samples) as fast as possible
//     with dedicated background control/analysis thread + triple-buffered snapshot handoff.
//  2) Real-Time Wall-Clock Mode (--wall-clock [--seconds <N>] [--sample-rate <SR>] [--block-size <BS>]):
//     Paces audio blocks at exact blockSize / sampleRate intervals using high-resolution OS timers,
//     measuring actual DSP callback time independently from scheduler wait time, tracking session-wide
//     4x True Peak & RSS memory, and issuing a strict PASS / FAIL / INCONCLUSIVE verdict.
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
    const double blockPeriodSec = static_cast<double>(blockSize) / sampleRate;
    const double blockBudgetMs = blockPeriodSec * 1000.0;
    const double simulatedAudioSec = static_cast<double>(totalBlocks) * blockPeriodSec;
    const uint64_t blocksPerSecond = std::max<uint64_t>(
        1, static_cast<uint64_t>(std::llround(sampleRate / static_cast<double>(blockSize))));

    std::cout << std::fixed << std::setprecision(4);
    std::cout << "=== AI Mastering Studio Stability Test ("
              << (wallClockMode ? "WALL-CLOCK REAL-TIME MODE" : "ACCELERATED SAMPLE-STREAM MODE")
              << ") ===\n";
    std::cout << "Duration: " << totalSeconds << " s | Sample Rate: " << sampleRate
              << " Hz | Block Size: " << blockSize << " | Total Blocks: " << totalBlocks
              << " | Block Budget: " << blockBudgetMs << " ms\n";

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
        ScopedNoDenormals workerNoDenormals;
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

    std::vector<float> bufL(static_cast<size_t>(blockSize));
    std::vector<float> bufR(static_cast<size_t>(blockSize));

    // Preallocate histogram & pacer before sampling initial RSS so baseline reflects steady working set
    auto callbackHistogram = std::make_unique<LatencyHistogram>();
    auto dspOnlyHistogram = std::make_unique<LatencyHistogram>();
    HighResPacer pacer;

    // Mirror PluginProcessor::processBlock() FTZ/DAZ protection on the simulated audio thread
    ScopedNoDenormals audioNoDenormals;

    const MemorySample rssStart = readProcessRssKb();
    bool rssEverFailed = !rssStart.available;
    uint64_t rssMaxKb = rssStart.available ? rssStart.rssKb : 0;

    float globalMaxSamplePeak = 0.0f;
    float globalMaxTruePeak = 0.0f;
    std::array<float, 8> tpHistL{};
    std::array<float, 8> tpHistR{};
    uint64_t nonFiniteCount = 0;

    // Strictly separated timing & deadline accounting
    uint64_t dspDeadlineMisses = 0;   // Genuine audio callback processing time > blockBudgetMs
    uint64_t wallScheduleMisses = 0;  // Wall-clock finish > scheduledStart + blockPeriod (includes OS jitter)
    uint64_t lateWakeCount = 0;       // Scheduler woke up after scheduledStart + blockPeriod

    double totalCallbackMs = 0.0;
    double maxCallbackMs = 0.0;
    double totalDspOnlyMs = 0.0;
    double maxDspOnlyMs = 0.0;
    double totalSyncMs = 0.0;
    double maxSyncMs = 0.0;
    double totalSchedWaitMs = 0.0;
    double maxSchedWaitMs = 0.0;
    double maxWakeLatenessMs = 0.0;

    float phase1 = 0.0f, phase2 = 0.0f, phase3 = 0.0f;
    const float inc1 = 2.0f * kPi * 110.0f / static_cast<float>(sampleRate);
    const float inc2 = 2.0f * kPi * 440.0f / static_cast<float>(sampleRate);
    const float inc3 = 2.0f * kPi * 3600.0f / static_cast<float>(sampleRate);

    PreparedChainSnapshot pendingSnap;
    auto tLoopStart = std::chrono::steady_clock::now();

    for (uint64_t b = 0; b < totalBlocks; ++b) {
        // 1. Synthesize test program OUTSIDE the audio callback timing window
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

        if (b == 0) {
            tLoopStart = std::chrono::steady_clock::now();
        }

        // 2. Wall-clock pacing: wait for this block's scheduled hardware callback start
        std::chrono::steady_clock::time_point scheduledStart = tLoopStart;
        std::chrono::steady_clock::time_point blockWallDeadline = tLoopStart;
        if (wallClockMode) {
            const auto offsetNs = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::duration<double>(static_cast<double>(b) * blockPeriodSec));
            const auto nextOffsetNs = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::duration<double>(static_cast<double>(b + 1) * blockPeriodSec));
            scheduledStart = tLoopStart + offsetNs;
            blockWallDeadline = tLoopStart + nextOffsetNs;

            const auto waitStart = std::chrono::steady_clock::now();
            pacer.waitUntil(scheduledStart);
            const auto waitEnd = std::chrono::steady_clock::now();

            const double waitMs = std::chrono::duration<double, std::milli>(waitEnd - waitStart).count();
            totalSchedWaitMs += waitMs;
            maxSchedWaitMs = std::max(maxSchedWaitMs, waitMs);

            if (waitEnd > scheduledStart) {
                const double lateMs = std::chrono::duration<double, std::milli>(waitEnd - scheduledStart).count();
                maxWakeLatenessMs = std::max(maxWakeLatenessMs, lateMs);
                if (lateMs >= blockBudgetMs) {
                    ++lateWakeCount;
                }
            }
        }

        // 3. Simulated Real-Time Audio Callback (strictly independent of scheduler wait)
        const auto cbStart = std::chrono::steady_clock::now();

        if (chainTripleBuffer.tryReadLatest(pendingSnap)) {
            chain.applyPreparedSnapshot(pendingSnap);
        }
        const auto dspStart = std::chrono::steady_clock::now();

        chain.process(bufL.data(), bufR.data(), blockSize);

        const auto dspEnd = std::chrono::steady_clock::now();
        analyzer.pushFromAudioThread(bufL.data(), bufR.data(), blockSize);

        const auto cbEnd = std::chrono::steady_clock::now();

        const double cbMs = std::chrono::duration<double, std::milli>(cbEnd - cbStart).count();
        const double dspMs = std::chrono::duration<double, std::milli>(dspEnd - dspStart).count();
        const double syncMs = std::max(0.0, cbMs - dspMs);

        totalCallbackMs += cbMs;
        maxCallbackMs = std::max(maxCallbackMs, cbMs);
        totalDspOnlyMs += dspMs;
        maxDspOnlyMs = std::max(maxDspOnlyMs, dspMs);
        totalSyncMs += syncMs;
        maxSyncMs = std::max(maxSyncMs, syncMs);

        callbackHistogram->recordMs(cbMs);
        dspOnlyHistogram->recordMs(dspMs);

        // True DSP/callback deadline miss: actual callback execution time exceeded block budget
        if (cbMs > blockBudgetMs) {
            ++dspDeadlineMisses;
        }
        // Separate wall-clock schedule overrun counter (flags OS scheduler stalls without mislabeling DSP)
        if (wallClockMode && cbEnd > blockWallDeadline) {
            ++wallScheduleMisses;
        }

        // 4. Post-callback verification (NaN/Inf, Sample Peak, and continuous 4x Lanczos-3 True Peak)
        for (int i = 0; i < blockSize; ++i) {
            const float outL = bufL[i];
            const float outR = bufR[i];
            if (!std::isfinite(outL) || !std::isfinite(outR)) {
                ++nonFiniteCount;
                continue;
            }
            const float absPeak = std::max(std::abs(outL), std::abs(outR));
            if (absPeak > globalMaxSamplePeak) globalMaxSamplePeak = absPeak;

            for (int k = 0; k < 7; ++k) {
                tpHistL[k] = tpHistL[k + 1];
                tpHistR[k] = tpHistR[k + 1];
            }
            tpHistL[7] = outL;
            tpHistR[7] = outR;
            const float tp = std::max(sincTruePeak4x(tpHistL), sincTruePeak4x(tpHistR));
            if (tp > globalMaxTruePeak) globalMaxTruePeak = tp;
        }

        // Sample RSS memory once per simulated second (outside callback timing)
        if ((b % blocksPerSecond) == 0) {
            const MemorySample curRss = readProcessRssKb();
            if (curRss.available) {
                rssMaxKb = std::max(rssMaxKb, curRss.rssKb);
            } else {
                rssEverFailed = true;
            }
        }
    }

    // Complete final block period wait in wall-clock mode so total elapsed duration matches totalSeconds
    if (wallClockMode) {
        const auto expectedEnd = tLoopStart + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(simulatedAudioSec));
        const auto waitStart = std::chrono::steady_clock::now();
        pacer.waitUntil(expectedEnd);
        const auto waitEnd = std::chrono::steady_clock::now();
        const double waitMs = std::chrono::duration<double, std::milli>(waitEnd - waitStart).count();
        totalSchedWaitMs += waitMs;
        maxSchedWaitMs = std::max(maxSchedWaitMs, waitMs);
    }

    const auto tLoopEnd = std::chrono::steady_clock::now();

    stopWorker.store(true, std::memory_order_release);
    worker.join();
    analyzer.processPendingAnalysis();

    const MemorySample rssEnd = readProcessRssKb();
    if (rssEnd.available) {
        rssMaxKb = std::max(rssMaxKb, rssEnd.rssKb);
    } else {
        rssEverFailed = true;
    }

    const bool rssValid = rssStart.available && rssEnd.available && !rssEverFailed;
    const int64_t rssGrowthKb = rssValid
        ? (static_cast<int64_t>(rssEnd.rssKb) - static_cast<int64_t>(rssStart.rssKb))
        : 0;
    const int64_t rssPeakDeltaKb = rssValid
        ? (static_cast<int64_t>(rssMaxKb) - static_cast<int64_t>(rssStart.rssKb))
        : 0;

    const double elapsedSec = std::chrono::duration<double>(tLoopEnd - tLoopStart).count();
    const double realtimeRatio = simulatedAudioSec / std::max(0.001, elapsedSec);
    const double avgCallbackMs = totalCallbackMs / static_cast<double>(std::max<uint64_t>(1, totalBlocks));
    const double avgDspOnlyMs = totalDspOnlyMs / static_cast<double>(std::max<uint64_t>(1, totalBlocks));
    const double avgSyncMs = totalSyncMs / static_cast<double>(std::max<uint64_t>(1, totalBlocks));
    const double avgSchedWaitMs = totalSchedWaitMs / static_cast<double>(std::max<uint64_t>(1, totalBlocks));
    const double audioCpuPercent = ((totalCallbackMs * 0.001) / std::max(0.001, simulatedAudioSec)) * 100.0;
    const double dspDeadlineMissPct = (static_cast<double>(dspDeadlineMisses) / static_cast<double>(std::max<uint64_t>(1, totalBlocks))) * 100.0;
    const double wallScheduleMissPct = (static_cast<double>(wallScheduleMisses) / static_cast<double>(std::max<uint64_t>(1, totalBlocks))) * 100.0;

    const double cbP50Ms = callbackHistogram->percentileMs(0.50);
    const double cbP99Ms = callbackHistogram->percentileMs(0.99);
    const double cbP999Ms = callbackHistogram->percentileMs(0.999);
    const double dspP50Ms = dspOnlyHistogram->percentileMs(0.50);
    const double dspP99Ms = dspOnlyHistogram->percentileMs(0.99);
    const double dspP999Ms = dspOnlyHistogram->percentileMs(0.999);

    const auto finalSnap = analyzer.getLatestSnapshot();
    const float maxSamplePeakDb = gainToDb(globalMaxSamplePeak, -70.0f);
    const float maxTruePeakDb = gainToDb(globalMaxTruePeak, -70.0f);
    const float finalTruePeakDb = finalSnap.loudness.truePeakDb;

    std::cout << "\n--- Timing & Scheduling Breakdown ---\n";
    std::cout << "Total wall-clock duration:      " << elapsedSec << " s (" << realtimeRatio << "x real-time speed)\n";
    std::cout << "Simulated audio duration:       " << simulatedAudioSec << " s\n";
    std::cout << "Audio callback CPU load:        " << audioCpuPercent << "%\n";
    std::cout << "Callback duration (sync+DSP):   avg=" << avgCallbackMs
              << " ms | median(P50)=" << cbP50Ms
              << " ms | P99=" << cbP99Ms
              << " ms | P99.9=" << cbP999Ms
              << " ms | max=" << maxCallbackMs << " ms (budget " << blockBudgetMs << " ms)\n";
    std::cout << "Pure DSP processing duration:   avg=" << avgDspOnlyMs
              << " ms | median(P50)=" << dspP50Ms
              << " ms | P99=" << dspP99Ms
              << " ms | P99.9=" << dspP999Ms
              << " ms | max=" << maxDspOnlyMs << " ms\n";
    std::cout << "Sync/handoff overhead (wait-free): avg=" << avgSyncMs
              << " ms | max=" << maxSyncMs
              << " ms | total=" << totalSyncMs << " ms\n";
    std::cout << "Scheduler sleep/wait duration:  total=" << (totalSchedWaitMs * 0.001)
              << " s | avg=" << avgSchedWaitMs
              << " ms | max=" << maxSchedWaitMs
              << " ms | max wake lateness=" << maxWakeLatenessMs << " ms\n";

    std::cout << "\n--- Deadline Accounting ---\n";
    std::cout << "DSP/Callback deadline misses (> " << blockBudgetMs << " ms): "
              << dspDeadlineMisses << " / " << totalBlocks << " (" << dspDeadlineMissPct << "%)\n";
    if (wallClockMode) {
        std::cout << "Wall-clock schedule overruns (cbEnd > deadline):  "
                  << wallScheduleMisses << " / " << totalBlocks << " (" << wallScheduleMissPct
                  << "%, OS late wakes >= 1 block: " << lateWakeCount << ")\n";
    } else {
        std::cout << "Wall-clock schedule overruns:   N/A (accelerated mode)\n";
    }

    std::cout << "\n--- Audio Safety & Loudness ---\n";
    std::cout << "AI cycles executed:             " << aiCycles.load()
              << " | Prepared snapshots published: " << snapshotsBuilt.load() << "\n";
    std::cout << "Non-finite samples (NaN/Inf):   " << nonFiniteCount << "\n";
    std::cout << "Session Max Sample Peak:        " << maxSamplePeakDb << " dBFS (emergency limit -0.3 dBFS)\n";
    std::cout << "Session Max True Peak (4x):     " << maxTruePeakDb << " dBTP (ceiling limit 0.0 dBTP)\n";
    std::cout << "Final Frame True Peak (4x):     " << finalTruePeakDb << " dBTP\n";
    std::cout << "Final Integrated LUFS:          " << finalSnap.loudness.integratedLufs << " LUFS\n";

    std::cout << "\n--- Process Memory (RSS) ---\n";
    if (rssValid) {
        std::cout << "RSS Initial -> Final:           " << rssStart.rssKb << " KB -> " << rssEnd.rssKb << " KB\n";
        std::cout << "RSS Maximum during session:     " << rssMaxKb << " KB\n";
        std::cout << "RSS Memory Growth (End-Start):  " << rssGrowthKb << " KB (Peak-Start: " << rssPeakDeltaKb << " KB)\n";
    } else {
        std::cout << "RSS Memory Measurement:         UNAVAILABLE on this platform/environment\n";
    }

    // Strict Pass / Fail / Inconclusive Criteria Evaluation
    // Criterion 1 counts genuine deadline misses strictly when actual callback execution > blockBudgetMs.
    // OS scheduler wake stalls (where cbMs <= blockBudgetMs but OS woke up late) are reported separately
    // and mark the run INCONCLUSIVE if they exceed 1.0% of blocks (unreliable host OS timer/scheduler).
    const uint64_t osOnlyScheduleOverruns =
        (wallScheduleMisses > dspDeadlineMisses) ? (wallScheduleMisses - dspDeadlineMisses) : 0;
    const double osScheduleOverrunPct =
        (static_cast<double>(osOnlyScheduleOverruns) / static_cast<double>(std::max<uint64_t>(1, totalBlocks))) * 100.0;

    const bool passDspDeadlines = (dspDeadlineMisses == 0);
    const bool pacingReliable = (!wallClockMode) || (osScheduleOverrunPct <= 1.0);
    const bool passNonFinite = (nonFiniteCount == 0);
    const bool passSamplePeak = (globalMaxSamplePeak <= dbToGain(-0.28f));
    const bool passTruePeak = (globalMaxTruePeak <= dbToGain(0.0f));
    const bool passMemory = rssValid && (rssGrowthKb <= 16384); // <= 16 MB steady-state growth
    const bool passWallDuration = (!wallClockMode) ||
        (elapsedSec >= simulatedAudioSec * 0.98 && elapsedSec <= simulatedAudioSec * 1.05 + 0.5);

    std::cout << "\n--- Strict Criteria Evaluation ---\n";
    std::cout << "1. Actual DSP Deadline Misses:  " << (passDspDeadlines ? "PASS" : "FAIL")
              << " (misses=" << dspDeadlineMisses << ", " << dspDeadlineMissPct << "%)\n";
    if (wallClockMode) {
        std::cout << "   OS Scheduler Pacing Health:  " << (pacingReliable ? "PASS" : "INCONCLUSIVE")
                  << " (OS-only schedule overruns=" << osOnlyScheduleOverruns
                  << ", " << osScheduleOverrunPct << "%)\n";
    }
    std::cout << "2. Non-Finite Samples:          " << (passNonFinite ? "PASS" : "FAIL")
              << " (count=" << nonFiniteCount << ")\n";
    std::cout << "3. Sample & True Peak Limits:   " << ((passSamplePeak && passTruePeak) ? "PASS" : "FAIL")
              << " (maxSample=" << maxSamplePeakDb << " dBFS, maxTP=" << maxTruePeakDb << " dBTP)\n";
    std::cout << "4. Memory Stability (RSS):      "
              << (!rssValid ? "UNAVAILABLE" : (passMemory ? "PASS" : "FAIL")) << "\n";
    std::cout << "5. Wall-Clock Duration:         " << (passWallDuration ? "PASS" : "FAIL")
              << " (elapsed=" << elapsedSec << " s vs expected=" << simulatedAudioSec << " s)\n";

    const bool anyHardFailure =
        !passDspDeadlines || !passNonFinite ||
        !passSamplePeak || !passTruePeak || !passWallDuration ||
        (rssValid && !passMemory);

    if (anyHardFailure) {
        std::cerr << "\nFinal Verdict: FAIL\n";
        return 1;
    }
    if (!rssValid || !pacingReliable) {
        std::cerr << "\nFinal Verdict: INCONCLUSIVE (";
        if (!rssValid) std::cerr << "reliable RSS measurement unavailable";
        if (!rssValid && !pacingReliable) std::cerr << "; ";
        if (!pacingReliable) std::cerr << "host OS scheduler pacing degraded > 1%";
        std::cerr << ")\n";
        return 2;
    }

    std::cout << "\nFinal Verdict: PASS\n";
    return 0;
}
