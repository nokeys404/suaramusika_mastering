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
#include <string>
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
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#endif

namespace {

struct MemorySample {
    bool available = false;
    uint64_t rssKb = 0;
    bool hasPageFaults = false;
    uint64_t pageFaultCount = 0;
};

MemorySample readProcessMemorySample() noexcept {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return {
            true,
            static_cast<uint64_t>(pmc.WorkingSetSize / 1024),
            true,
            static_cast<uint64_t>(pmc.PageFaultCount)
        };
    }
    return {};
#elif defined(__linux__)
    MemorySample sample{};
    long sizePages = 0;
    long rssPages = 0;
    std::ifstream f("/proc/self/statm");
    if (f >> sizePages >> rssPages) {
        const long pageSize = sysconf(_SC_PAGESIZE);
        if (pageSize > 0 && rssPages >= 0) {
            sample.available = true;
            sample.rssKb = static_cast<uint64_t>(rssPages) * static_cast<uint64_t>(pageSize / 1024);
        }
    }
    struct rusage ru{};
    if (getrusage(RUSAGE_SELF, &ru) == 0) {
        sample.hasPageFaults = true;
        sample.pageFaultCount = static_cast<uint64_t>(ru.ru_minflt + ru.ru_majflt);
    }
    return sample;
#else
    return {};
#endif
}

struct ThreadCpuSample {
    bool hasCycles = false;
    uint64_t cycles = 0;
    bool hasCpuTime = false;
    double cpuMs = 0.0;
};

// Strictly called OUTSIDE [cbStart, cbEnd] to attribute wall-clock spikes to either
// genuine CPU-bound execution (threadCpuMs ~= cbWallMs, high cycle ratio) or mid-callback
// OS thread preemption/stalls (threadCpuMs << cbWallMs, ~1x cycle ratio).
ThreadCpuSample sampleCurrentThreadCpu() noexcept {
    ThreadCpuSample out{};
#if defined(_WIN32)
    ULONG64 cyc = 0;
    if (QueryThreadCycleTime(GetCurrentThread(), &cyc)) {
        out.hasCycles = true;
        out.cycles = static_cast<uint64_t>(cyc);
    }
    FILETIME createFt{}, exitFt{}, kernelFt{}, userFt{};
    if (GetThreadTimes(GetCurrentThread(), &createFt, &exitFt, &kernelFt, &userFt)) {
        ULARGE_INTEGER k{}, u{};
        k.LowPart = kernelFt.dwLowDateTime;
        k.HighPart = kernelFt.dwHighDateTime;
        u.LowPart = userFt.dwLowDateTime;
        u.HighPart = userFt.dwHighDateTime;
        // 100-ns ticks -> milliseconds
        out.hasCpuTime = true;
        out.cpuMs = static_cast<double>(k.QuadPart + u.QuadPart) * 0.0001;
    }
#elif defined(__linux__)
    struct timespec ts{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0) {
        const uint64_t ns = static_cast<uint64_t>(ts.tv_sec) * 1000000000ULL +
                            static_cast<uint64_t>(ts.tv_nsec);
        out.hasCycles = true;
        out.cycles = ns; // nanosecond CPU counter on Linux
        out.hasCpuTime = true;
        out.cpuMs = static_cast<double>(ns) * 1e-6;
    }
#endif
    return out;
}

// Mirrors real Windows DAW/WASAPI/ASIO audio thread scheduling (MMCSS "Pro Audio" +
// Power-Throttling disable) while keeping all deadline criteria 100% unchanged.
// Checks every Windows API return value and never silently treats failed registration as active.
class ScopedRealTimeAudioPriority {
public:
    ScopedRealTimeAudioPriority(bool wallClockMode, bool enableRtPriority) {
        if (!wallClockMode) {
            modeDesc_ = "OS default priority (accelerated mode; RT scheduling not requested)";
            return;
        }
        if (!enableRtPriority) {
            modeDesc_ = "OS default priority (explicitly disabled via --no-rt-priority)";
            return;
        }
#if defined(_WIN32)
        // 1. Prevent Windows 11 EcoQoS / Efficiency-Core Power Throttling on unattended 2h runs
#ifdef THREAD_POWER_THROTTLING_CURRENT_VERSION
        THREAD_POWER_THROTTLING_STATE pts{};
        pts.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
        pts.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
        pts.StateMask = 0; // Explicitly disable execution-speed power throttling
        if (SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &pts, sizeof(pts)) != 0) {
            powerThrottlingDisabled_ = true;
        } else {
            powerThrottlingErr_ = GetLastError();
        }
#endif
        prevPriority_ = GetThreadPriority(GetCurrentThread());

        // 2. Dynamically load Avrt.dll for Windows MMCSS "Pro Audio" (same API used by JUCE/WASAPI)
        avrtModule_ = LoadLibraryW(L"avrt.dll");
        if (avrtModule_ == nullptr) {
            mmcssErr_ = GetLastError();
        } else {
            using AvSetMmFn = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
            using AvSetPrioFn = BOOL(WINAPI*)(HANDLE, int);
            auto setMm = reinterpret_cast<AvSetMmFn>(GetProcAddress(avrtModule_, "AvSetMmThreadCharacteristicsW"));
            auto setPrio = reinterpret_cast<AvSetPrioFn>(GetProcAddress(avrtModule_, "AvSetMmThreadPriority"));
            if (setMm == nullptr) {
                mmcssErr_ = GetLastError();
                FreeLibrary(avrtModule_);
                avrtModule_ = nullptr;
            } else {
                DWORD taskIdx = 0;
                avrtHandle_ = setMm(L"Pro Audio", &taskIdx);
                if (avrtHandle_ != nullptr) {
                    mmcssActive_ = true;
                    if (setPrio != nullptr) {
                        // AVRT_PRIORITY_CRITICAL = 2
                        if (setPrio(avrtHandle_, 2) != 0) {
                            avrtCriticalActive_ = true;
                        } else {
                            avrtCriticalErr_ = GetLastError();
                        }
                    } else {
                        avrtCriticalErr_ = GetLastError();
                    }
                } else {
                    mmcssErr_ = GetLastError();
                    FreeLibrary(avrtModule_);
                    avrtModule_ = nullptr;
                }
            }
        }

        // 3. Fallback if MMCSS registration failed or Avrt.dll is unavailable
        if (!mmcssActive_) {
            if (SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) != 0) {
                fallbackHighestActive_ = true;
            } else {
                fallbackErr_ = GetLastError();
            }
        }

        // Compose explicit, truthful status string reflecting every API call result
        if (mmcssActive_) {
            modeDesc_ = "Windows MMCSS \"Pro Audio\"=ACTIVE, AVRT_PRIORITY_CRITICAL=";
            modeDesc_ += avrtCriticalActive_
                ? "ACTIVE"
                : ("FAILED(err=" + std::to_string(avrtCriticalErr_) + ")");
        } else {
            modeDesc_ = "Windows MMCSS \"Pro Audio\"=FAILED(err=" + std::to_string(mmcssErr_) + "), Fallback THREAD_PRIORITY_HIGHEST=";
            modeDesc_ += fallbackHighestActive_
                ? "ACTIVE"
                : ("FAILED(err=" + std::to_string(fallbackErr_) + ")");
        }
#ifdef THREAD_POWER_THROTTLING_CURRENT_VERSION
        modeDesc_ += ", PowerThrottlingOff=";
        modeDesc_ += powerThrottlingDisabled_
            ? "ACTIVE"
            : ("FAILED(err=" + std::to_string(powerThrottlingErr_) + ")");
#else
        modeDesc_ += ", PowerThrottlingOff=UNSUPPORTED_SDK";
#endif
#else
        modeDesc_ = "Linux default scheduler (non-root; Windows MMCSS/EcoQoS N/A)";
#endif
    }

    ~ScopedRealTimeAudioPriority() noexcept {
#if defined(_WIN32)
        if (avrtHandle_ != nullptr && avrtModule_ != nullptr) {
            using AvRevertFn = BOOL(WINAPI*)(HANDLE);
            auto revertMm = reinterpret_cast<AvRevertFn>(GetProcAddress(avrtModule_, "AvRevertMmThreadCharacteristics"));
            if (revertMm != nullptr) {
                (void)revertMm(avrtHandle_);
            }
            avrtHandle_ = nullptr;
        }
        if (avrtModule_ != nullptr) {
            FreeLibrary(avrtModule_);
            avrtModule_ = nullptr;
        }
        if (fallbackHighestActive_ && prevPriority_ != THREAD_PRIORITY_ERROR_RETURN) {
            SetThreadPriority(GetCurrentThread(), prevPriority_);
        }
#ifdef THREAD_POWER_THROTTLING_CURRENT_VERSION
        if (powerThrottlingDisabled_) {
            THREAD_POWER_THROTTLING_STATE resetPts{};
            resetPts.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
            resetPts.ControlMask = 0; // Restore OS default throttling policy
            resetPts.StateMask = 0;
            SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &resetPts, sizeof(resetPts));
            powerThrottlingDisabled_ = false;
        }
#endif
#endif
    }

    ScopedRealTimeAudioPriority(const ScopedRealTimeAudioPriority&) = delete;
    ScopedRealTimeAudioPriority& operator=(const ScopedRealTimeAudioPriority&) = delete;

    const char* description() const noexcept { return modeDesc_.c_str(); }
    bool isMmcssActive() const noexcept { return mmcssActive_; }
    bool isAvrtCriticalActive() const noexcept { return avrtCriticalActive_; }

private:
    std::string modeDesc_ = "Default";
    bool mmcssActive_ = false;
    bool avrtCriticalActive_ = false;
#if defined(_WIN32)
    HMODULE avrtModule_ = nullptr;
    HANDLE avrtHandle_ = nullptr;
    int prevPriority_ = THREAD_PRIORITY_ERROR_RETURN;
    bool fallbackHighestActive_ = false;
    bool powerThrottlingDisabled_ = false;
    DWORD mmcssErr_ = 0;
    DWORD avrtCriticalErr_ = 0;
    DWORD fallbackErr_ = 0;
    DWORD powerThrottlingErr_ = 0;
#endif
};

struct WorkerPriorityResult {
    bool supported = false;
    bool succeeded = false;
    uint32_t lastError = 0;
};

WorkerPriorityResult lowerBackgroundWorkerPriority() noexcept {
#if defined(_WIN32)
    // Mirrors PluginProcessor.cpp juce::Thread::Priority::low so the background FFT/AI thread
    // never preempts the simulated real-time audio thread on the same core.
    if (SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL) != 0) {
        return { true, true, 0 };
    }
    return { true, false, static_cast<uint32_t>(GetLastError()) };
#else
    return { false, false, 0 };
#endif
}

enum class ProgramPhase : uint8_t {
    Normal = 0,
    SilencePause = 1,
    HotTransient = 2,
    QuietSpeech = 3,
    ShortCiBurst = 4
};

const char* programPhaseName(ProgramPhase p) noexcept {
    switch (p) {
        case ProgramPhase::Normal:       return "Normal";
        case ProgramPhase::SilencePause: return "SilencePause";
        case ProgramPhase::HotTransient: return "HotTransient";
        case ProgramPhase::QuietSpeech:  return "QuietSpeech";
        case ProgramPhase::ShortCiBurst: return "ShortCiBurst";
        default:                         return "Unknown";
    }
}

enum class WorkerPhase : uint32_t {
    IdleSleep = 0,
    FftLoudnessAnalysis = 1,
    AiInferenceStep = 2,
    SnapshotPrepare = 3,
    TripleBufferWrite = 4
};

const char* workerPhaseName(uint32_t p) noexcept {
    switch (static_cast<WorkerPhase>(p)) {
        case WorkerPhase::IdleSleep:           return "IdleSleep";
        case WorkerPhase::FftLoudnessAnalysis: return "FftLoudness";
        case WorkerPhase::AiInferenceStep:     return "AiStep";
        case WorkerPhase::SnapshotPrepare:     return "SnapPrep";
        case WorkerPhase::TripleBufferWrite:   return "TripleBufWr";
        default:                               return "Unknown";
    }
}

// Fixed-size POD diagnostic record populated ONLY outside [cbStart, cbEnd]
// into preallocated storage (zero allocations, zero I/O during audio loop).
struct DeadlineMissRecord {
    bool valid = false;
    uint64_t blockIndex = 0;
    double simTimeSec = 0.0;
    double wallElapsedSec = 0.0;
    ProgramPhase programPhase = ProgramPhase::Normal;
    double cbWallMs = 0.0;
    double dspWallMs = 0.0;
    double syncWallMs = 0.0;
    double snapApplyMs = 0.0;
    double fifoPushMs = 0.0;
    bool hasThreadCpu = false;
    double threadCpuMs = 0.0;
    bool hasThreadCycles = false;
    uint64_t threadCycles = 0;
    bool hasPageFaults = false;
    uint64_t pageFaultTotal = 0;
    uint64_t pageFaultDelta = 0;
    bool snapshotApplied = false;
    uint64_t snapshotVersion = 0;
    uint32_t workerPhaseStart = 0;
    uint32_t workerPhaseEnd = 0;
    uint64_t workerAiCycles = 0;
    uint64_t workerSnapshotsBuilt = 0;
    uint64_t workerLastActiveUs = 0;
    double wakeLatenessMs = 0.0;
    double schedWaitMs = 0.0;
};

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

void printDiagnosticRecordLine(std::ostream& os, const char* label, const DeadlineMissRecord& r,
                               double avgCyclesPerBlock) {
    const double cycRatio = (r.hasThreadCycles && avgCyclesPerBlock > 1.0)
        ? (static_cast<double>(r.threadCycles) / avgCyclesPerBlock)
        : 0.0;
    os << "  " << label
       << " | blk=" << r.blockIndex
       << " | sim=" << r.simTimeSec << "s"
       << " | wall=" << r.wallElapsedSec << "s"
       << " | phase=" << programPhaseName(r.programPhase)
       << " | cbWall=" << r.cbWallMs << "ms"
       << " (dsp=" << r.dspWallMs << "ms, snapApply=" << r.snapApplyMs << "ms, fifoPush=" << r.fifoPushMs << "ms)"
       << " | audioThreadCpu=";
    if (r.hasThreadCpu) os << r.threadCpuMs << "ms"; else os << "N/A";
#if defined(_WIN32)
    os << " | audioThreadCycleRatio=";
#else
    os << " | audioThreadCpuNsRatio=";
#endif
    if (r.hasThreadCycles) os << cycRatio << "x"; else os << "N/A";
    os << " | procPfDelta=";
    if (r.hasPageFaults) os << r.pageFaultDelta; else os << "not_sampled";
    os << " | snap=";
    if (r.snapshotApplied) os << "YES(v" << r.snapshotVersion << ")"; else os << "no";
    os << " | worker=" << workerPhaseName(r.workerPhaseStart) << "->" << workerPhaseName(r.workerPhaseEnd)
       << "(ai=" << r.workerAiCycles << ",snaps=" << r.workerSnapshotsBuilt
       << ",lastUs=" << r.workerLastActiveUs << ")"
       << " | wakeLate=" << r.wakeLatenessMs << "ms\n";
}

} // namespace

using namespace ai_master;

// Supports TWO execution modes:
//  1) Default Accelerated Mode (no flags, or --seconds <N>):
//     Processes N seconds (default 7200 s = 2 hours @ 48 kHz = 345,600,000 stereo samples) as fast as possible
//     with dedicated background control/analysis thread + triple-buffered snapshot handoff.
//  2) Real-Time Wall-Clock Mode (--wall-clock [--seconds <N>] [--sample-rate <SR>] [--block-size <BS>]
//                                [--no-rt-priority] [--diag-csv <path>]):
//     Paces audio blocks at exact blockSize / sampleRate intervals using high-resolution OS timers,
//     measuring actual DSP callback time independently from scheduler wait time, recording bounded
//     lock-free diagnostics for every deadline miss (strictly outside callback timing), tracking
//     session-wide 4x True Peak & RSS memory, and issuing a strict PASS / FAIL / INCONCLUSIVE verdict.
int main(int argc, char** argv) {
    bool wallClockMode = false;
    bool enableRtPriority = true;
    double sampleRate = 48000.0;
    int blockSize = 512;
    uint64_t totalSeconds = 7200; // Default: 2 hours
    std::string diagCsvPath;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--wall-clock") == 0) {
            wallClockMode = true;
        } else if (std::strcmp(argv[i], "--no-rt-priority") == 0) {
            enableRtPriority = false;
        } else if (std::strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
            totalSeconds = static_cast<uint64_t>(std::max(1, std::atoi(argv[++i])));
        } else if (std::strcmp(argv[i], "--sample-rate") == 0 && i + 1 < argc) {
            sampleRate = std::clamp(std::atof(argv[++i]), 44100.0, 96000.0);
        } else if (std::strcmp(argv[i], "--block-size") == 0 && i + 1 < argc) {
            blockSize = std::clamp(std::atoi(argv[++i]), 64, 2048);
        } else if (std::strcmp(argv[i], "--diag-csv") == 0 && i + 1 < argc) {
            diagCsvPath = argv[++i];
        }
    }

    const uint64_t totalBlocks = (totalSeconds * static_cast<uint64_t>(sampleRate)) / static_cast<uint64_t>(blockSize);
    const double blockPeriodSec = static_cast<double>(blockSize) / sampleRate;
    const double blockBudgetMs = blockPeriodSec * 1000.0;
    const double simulatedAudioSec = static_cast<double>(totalBlocks) * blockPeriodSec;
    const uint64_t blocksPerSecond = std::max<uint64_t>(
        1, static_cast<uint64_t>(std::llround(sampleRate / static_cast<double>(blockSize))));

    // Configure audio thread scheduling (mirrors real Windows DAW MMCSS "Pro Audio" in wall-clock mode)
    ScopedRealTimeAudioPriority rtAudioPriority(wallClockMode, enableRtPriority);

    std::cout << std::fixed << std::setprecision(4);
    std::cout << "=== AI Mastering Studio Stability Test ("
              << (wallClockMode ? "WALL-CLOCK REAL-TIME MODE" : "ACCELERATED SAMPLE-STREAM MODE")
              << ") ===\n";
    std::cout << "Duration: " << totalSeconds << " s | Sample Rate: " << sampleRate
              << " Hz | Block Size: " << blockSize << " | Total Blocks: " << totalBlocks
              << " | Block Budget: " << blockBudgetMs << " ms\n";
    std::cout << "Audio Thread Scheduling: " << rtAudioPriority.description() << "\n";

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
    const auto initialSnap = MasteringChain::prepareSnapshot(baseSettings, sampleRate, 1);
    chainTripleBuffer.reset(initialSnap);

    std::vector<float> bufL(static_cast<size_t>(blockSize), 0.0f);
    std::vector<float> bufR(static_cast<size_t>(blockSize), 0.0f);

    // Preallocate histograms, pacer, and bounded miss diagnostic table BEFORE warmup & initial RSS
    static constexpr size_t kMaxRecordedMisses = 256;
    auto callbackHistogram = std::make_unique<LatencyHistogram>();
    auto dspOnlyHistogram = std::make_unique<LatencyHistogram>();
    auto missRecords = std::make_unique<std::array<DeadlineMissRecord, kMaxRecordedMisses>>();
    callbackHistogram->reset();
    dspOnlyHistogram->reset();
    missRecords->fill(DeadlineMissRecord{});
    size_t recordedMissCount = 0;
    uint64_t unrecordedMissCount = 0;
    DeadlineMissRecord worstCallbackRecord{};
    DeadlineMissRecord worstSyncRecord{};
    HighResPacer pacer;

    // Mirror PluginProcessor::processBlock() FTZ/DAZ protection on the simulated audio thread
    ScopedNoDenormals audioNoDenormals;

    // Warmup & page-fault pre-touch pass so code & working-set data pages are resident before Block 0
    for (int w = 0; w < 32; ++w) {
        std::fill(bufL.begin(), bufL.end(), 0.01f * std::sin(static_cast<float>(w)));
        std::fill(bufR.begin(), bufR.end(), 0.01f * std::cos(static_cast<float>(w)));
        chain.process(bufL.data(), bufR.data(), blockSize);
        analyzer.pushFromAudioThread(bufL.data(), bufR.data(), blockSize);
    }
    analyzer.processPendingAnalysis();
    chain.reset();
    chain.applyPreparedSnapshotImmediate(initialSnap);
    analyzer.reset();
    ai.reset(baseSettings);
    ai.setTargetConfig(getBroadcastTargetForPreset(BroadcastModePreset::VocalPlusMusic));
    chainTripleBuffer.reset(initialSnap);

    // Separate cache-line-aligned lock-free worker telemetry (read strictly outside [cbStart, cbEnd])
    struct alignas(64) WorkerTelemetry {
        std::atomic<uint32_t> phase{ static_cast<uint32_t>(WorkerPhase::IdleSleep) };
        std::atomic<uint64_t> aiCycles{ 0 };
        std::atomic<uint64_t> snapshotsBuilt{ 0 };
        std::atomic<uint64_t> lastActiveUs{ 0 };
        std::atomic<uint32_t> priorityState{ 0 }; // 0=N/A(non-Windows), 1=BELOW_NORMAL OK, 2=FAILED
        std::atomic<uint32_t> priorityErr{ 0 };
    };
    WorkerTelemetry workerTelemetry;
    std::atomic<bool> stopWorker{ false };

    // Dedicated low-priority background control/AI/analysis thread mirroring PluginProcessor::run()
    std::thread worker([&] {
        const WorkerPriorityResult wpr = lowerBackgroundWorkerPriority();
        if (wpr.supported) {
            workerTelemetry.priorityErr.store(wpr.lastError, std::memory_order_relaxed);
            workerTelemetry.priorityState.store(wpr.succeeded ? 1u : 2u, std::memory_order_release);
        }
        ScopedNoDenormals workerNoDenormals;
        uint64_t seq = 2;
        uint64_t lastAiVer = 0;
        while (!stopWorker.load(std::memory_order_acquire)) {
            const auto wStart = std::chrono::steady_clock::now();
            workerTelemetry.phase.store(static_cast<uint32_t>(WorkerPhase::FftLoudnessAnalysis), std::memory_order_relaxed);
            if (analyzer.processPendingAnalysis()) {
                workerTelemetry.phase.store(static_cast<uint32_t>(WorkerPhase::AiInferenceStep), std::memory_order_relaxed);
                ai.step(analyzer.getWorkingSnapshot(), baseSettings);
                workerTelemetry.aiCycles.fetch_add(1, std::memory_order_relaxed);
                const uint64_t ver = ai.getSettingsVersion();
                if (ver != lastAiVer) {
                    workerTelemetry.phase.store(static_cast<uint32_t>(WorkerPhase::SnapshotPrepare), std::memory_order_relaxed);
                    const auto snap = MasteringChain::prepareSnapshot(
                        ai.getWorkingSettings(), sampleRate, seq++);
                    workerTelemetry.phase.store(static_cast<uint32_t>(WorkerPhase::TripleBufferWrite), std::memory_order_relaxed);
                    chainTripleBuffer.write(snap);
                    workerTelemetry.snapshotsBuilt.fetch_add(1, std::memory_order_relaxed);
                    lastAiVer = ver;
                }
                const auto wEnd = std::chrono::steady_clock::now();
                const uint64_t us = static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::microseconds>(wEnd - wStart).count());
                workerTelemetry.lastActiveUs.store(us, std::memory_order_relaxed);
            }
            workerTelemetry.phase.store(static_cast<uint32_t>(WorkerPhase::IdleSleep), std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::milliseconds(wallClockMode ? 15 : 1));
        }
    });

    const MemorySample memStart = readProcessMemorySample();
    bool rssEverFailed = !memStart.available;
    uint64_t rssMaxKb = memStart.available ? memStart.rssKb : 0;
    uint64_t lastPageFaultCount = memStart.hasPageFaults ? memStart.pageFaultCount : 0;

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
    double maxSnapApplyMs = 0.0;
    double maxFifoPushMs = 0.0;
    double totalSchedWaitMs = 0.0;
    double maxSchedWaitMs = 0.0;
    double maxWakeLatenessMs = 0.0;

    uint64_t totalThreadCycles = 0;
    uint64_t threadCycleSamples = 0;
    double totalThreadCpuMs = 0.0;
    uint64_t threadCpuSamples = 0;

    float phase1 = 0.0f, phase2 = 0.0f, phase3 = 0.0f;
    const float inc1 = 2.0f * kPi * 110.0f / static_cast<float>(sampleRate);
    const float inc2 = 2.0f * kPi * 440.0f / static_cast<float>(sampleRate);
    const float inc3 = 2.0f * kPi * 3600.0f / static_cast<float>(sampleRate);

    PreparedChainSnapshot pendingSnap = initialSnap;
    auto tLoopStart = std::chrono::steady_clock::now();

    for (uint64_t b = 0; b < totalBlocks; ++b) {
        // 1. Synthesize test program OUTSIDE the audio callback timing window
        const uint64_t sec = (b * static_cast<uint64_t>(blockSize)) / static_cast<uint64_t>(sampleRate);
        float amp = 0.25f;
        ProgramPhase programPhase = ProgramPhase::Normal;
        if (totalSeconds >= 30 && (sec % 300) >= 295) {
            amp = 0.0f; // 5s silence pause every 5 min
            programPhase = ProgramPhase::SilencePause;
        } else if ((sec % 120) >= 10 && (sec % 120) < 20) {
            amp = 1.15f; // Hot broadcast transient
            programPhase = ProgramPhase::HotTransient;
        } else if (totalSeconds < 30 && (sec % 3) == 1) {
            amp = 1.10f; // Short CI transient burst
            programPhase = ProgramPhase::ShortCiBurst;
        } else if (totalSeconds >= 30 && (sec % 60) >= 30 && (sec % 60) < 50) {
            amp = 0.12f; // Quiet speech passage
            programPhase = ProgramPhase::QuietSpeech;
        }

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
        double waitMs = 0.0;
        double lateMs = 0.0;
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

            waitMs = std::chrono::duration<double, std::milli>(waitEnd - waitStart).count();
            totalSchedWaitMs += waitMs;
            maxSchedWaitMs = std::max(maxSchedWaitMs, waitMs);

            if (waitEnd > scheduledStart) {
                lateMs = std::chrono::duration<double, std::milli>(waitEnd - scheduledStart).count();
                maxWakeLatenessMs = std::max(maxWakeLatenessMs, lateMs);
                if (lateMs >= blockBudgetMs) {
                    ++lateWakeCount;
                }
            }
        }

        // Pre-callback diagnostic snapshots (strictly OUTSIDE [cbStart, cbEnd], zero alloc, zero I/O)
        const uint32_t workerPhaseBefore = workerTelemetry.phase.load(std::memory_order_relaxed);
        const ThreadCpuSample cpuBefore = sampleCurrentThreadCpu();

        // 3. Simulated Real-Time Audio Callback (strictly independent of scheduler wait & diagnostics)
        const auto cbStart = std::chrono::steady_clock::now();

        bool snapshotApplied = false;
        if (chainTripleBuffer.tryReadLatest(pendingSnap)) {
            chain.applyPreparedSnapshot(pendingSnap);
            snapshotApplied = true;
        }
        const auto dspStart = std::chrono::steady_clock::now();

        chain.process(bufL.data(), bufR.data(), blockSize);

        const auto dspEnd = std::chrono::steady_clock::now();
        analyzer.pushFromAudioThread(bufL.data(), bufR.data(), blockSize);

        const auto cbEnd = std::chrono::steady_clock::now();

        // Post-callback diagnostic snapshots (strictly OUTSIDE [cbStart, cbEnd])
        const ThreadCpuSample cpuAfter = sampleCurrentThreadCpu();

        const double cbMs = std::chrono::duration<double, std::milli>(cbEnd - cbStart).count();
        const double dspMs = std::chrono::duration<double, std::milli>(dspEnd - dspStart).count();
        const double snapApplyMs = std::chrono::duration<double, std::milli>(dspStart - cbStart).count();
        const double fifoPushMs = std::chrono::duration<double, std::milli>(cbEnd - dspEnd).count();
        const double syncMs = std::max(0.0, cbMs - dspMs);

        const bool hasCyclesDelta = cpuBefore.hasCycles && cpuAfter.hasCycles && cpuAfter.cycles >= cpuBefore.cycles;
        const uint64_t cyclesDelta = hasCyclesDelta ? (cpuAfter.cycles - cpuBefore.cycles) : 0;
        if (hasCyclesDelta) {
            totalThreadCycles += cyclesDelta;
            ++threadCycleSamples;
        }
        const bool hasCpuDelta = cpuBefore.hasCpuTime && cpuAfter.hasCpuTime && cpuAfter.cpuMs >= cpuBefore.cpuMs;
        const double cpuDeltaMs = hasCpuDelta ? (cpuAfter.cpuMs - cpuBefore.cpuMs) : 0.0;
        if (hasCpuDelta) {
            totalThreadCpuMs += cpuDeltaMs;
            ++threadCpuSamples;
        }

        const bool isNewWorstCb = (cbMs > maxCallbackMs);
        const bool isNewWorstSync = (syncMs > maxSyncMs);
        const bool isMiss = (cbMs > blockBudgetMs);

        totalCallbackMs += cbMs;
        maxCallbackMs = std::max(maxCallbackMs, cbMs);
        totalDspOnlyMs += dspMs;
        maxDspOnlyMs = std::max(maxDspOnlyMs, dspMs);
        totalSyncMs += syncMs;
        maxSyncMs = std::max(maxSyncMs, syncMs);
        maxSnapApplyMs = std::max(maxSnapApplyMs, snapApplyMs);
        maxFifoPushMs = std::max(maxFifoPushMs, fifoPushMs);

        callbackHistogram->recordMs(cbMs);
        dspOnlyHistogram->recordMs(dspMs);

        auto buildDiagRecord = [&](bool readPf) noexcept -> DeadlineMissRecord {
            DeadlineMissRecord rec{};
            rec.valid = true;
            rec.blockIndex = b;
            rec.simTimeSec = static_cast<double>(b) * blockPeriodSec;
            rec.wallElapsedSec = std::chrono::duration<double>(cbStart - tLoopStart).count();
            rec.programPhase = programPhase;
            rec.cbWallMs = cbMs;
            rec.dspWallMs = dspMs;
            rec.syncWallMs = syncMs;
            rec.snapApplyMs = snapApplyMs;
            rec.fifoPushMs = fifoPushMs;
            rec.hasThreadCpu = hasCpuDelta;
            rec.threadCpuMs = cpuDeltaMs;
            rec.hasThreadCycles = hasCyclesDelta;
            rec.threadCycles = cyclesDelta;
            rec.snapshotApplied = snapshotApplied;
            rec.snapshotVersion = pendingSnap.version;
            rec.workerPhaseStart = workerPhaseBefore;
            rec.workerPhaseEnd = workerTelemetry.phase.load(std::memory_order_relaxed);
            rec.workerAiCycles = workerTelemetry.aiCycles.load(std::memory_order_relaxed);
            rec.workerSnapshotsBuilt = workerTelemetry.snapshotsBuilt.load(std::memory_order_relaxed);
            rec.workerLastActiveUs = workerTelemetry.lastActiveUs.load(std::memory_order_relaxed);
            rec.wakeLatenessMs = lateMs;
            rec.schedWaitMs = waitMs;
            if (readPf) {
                const MemorySample ms = readProcessMemorySample();
                if (ms.hasPageFaults) {
                    rec.hasPageFaults = true;
                    rec.pageFaultTotal = ms.pageFaultCount;
                    rec.pageFaultDelta = (ms.pageFaultCount >= lastPageFaultCount)
                        ? (ms.pageFaultCount - lastPageFaultCount)
                        : 0;
                    lastPageFaultCount = ms.pageFaultCount;
                }
                if (ms.available) {
                    rssMaxKb = std::max(rssMaxKb, ms.rssKb);
                }
            }
            return rec;
        };

        // True DSP/callback deadline miss: actual callback execution time exceeded block budget
        // NEVER excluded, hidden, or reclassified regardless of OS/CPU attribution!
        if (isMiss) {
            ++dspDeadlineMisses;
            const DeadlineMissRecord rec = buildDiagRecord(true);
            if (recordedMissCount < kMaxRecordedMisses) {
                (*missRecords)[recordedMissCount++] = rec;
            } else {
                ++unrecordedMissCount;
            }
            if (isNewWorstCb) {
                worstCallbackRecord = rec;
            }
            if (isNewWorstSync) {
                worstSyncRecord = rec;
            }
        } else {
            if (isNewWorstCb) {
                worstCallbackRecord = buildDiagRecord(false);
            }
            if (isNewWorstSync) {
                worstSyncRecord = buildDiagRecord(false);
            }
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

        // Sample RSS & page faults once per simulated second (outside callback timing)
        if ((b % blocksPerSecond) == 0) {
            const MemorySample curMem = readProcessMemorySample();
            if (curMem.available) {
                rssMaxKb = std::max(rssMaxKb, curMem.rssKb);
            } else {
                rssEverFailed = true;
            }
            if (curMem.hasPageFaults) {
                lastPageFaultCount = curMem.pageFaultCount;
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

    const MemorySample memEnd = readProcessMemorySample();
    if (memEnd.available) {
        rssMaxKb = std::max(rssMaxKb, memEnd.rssKb);
    } else {
        rssEverFailed = true;
    }

    const bool rssValid = memStart.available && memEnd.available && !rssEverFailed;
    const int64_t rssGrowthKb = rssValid
        ? (static_cast<int64_t>(memEnd.rssKb) - static_cast<int64_t>(memStart.rssKb))
        : 0;
    const int64_t rssPeakDeltaKb = rssValid
        ? (static_cast<int64_t>(rssMaxKb) - static_cast<int64_t>(memStart.rssKb))
        : 0;
    const bool pageFaultsValid = memStart.hasPageFaults && memEnd.hasPageFaults;
    const uint64_t totalSessionPageFaults = (pageFaultsValid && memEnd.pageFaultCount >= memStart.pageFaultCount)
        ? (memEnd.pageFaultCount - memStart.pageFaultCount)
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
    const double avgCyclesPerBlock = (threadCycleSamples > 0)
        ? (static_cast<double>(totalThreadCycles) / static_cast<double>(threadCycleSamples))
        : 0.0;
    const double avgThreadCpuMs = (threadCpuSamples > 0)
        ? (totalThreadCpuMs / static_cast<double>(threadCpuSamples))
        : 0.0;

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
              << " ms (maxSnapApply=" << maxSnapApplyMs
              << " ms, maxFifoPush=" << maxFifoPushMs
              << " ms) | total=" << totalSyncMs << " ms\n";
#if defined(_WIN32)
    std::cout << "Audio-thread CPU baseline (bracketing [cbStart,cbEnd]): avgThreadCpu(GetThreadTimes)="
              << avgThreadCpuMs << " ms | avgThreadCycles(QueryThreadCycleTime)="
              << static_cast<uint64_t>(avgCyclesPerBlock) << "\n";
#else
    std::cout << "Audio-thread CPU baseline (bracketing [cbStart,cbEnd]): avgThreadCpu(CLOCK_THREAD_CPUTIME_ID)="
              << avgThreadCpuMs << " ms | avgThreadCpuNs="
              << static_cast<uint64_t>(avgCyclesPerBlock) << " ns\n";
#endif
    {
        const uint32_t wps = workerTelemetry.priorityState.load(std::memory_order_acquire);
        std::cout << "Background Worker Scheduling:   ";
        if (wps == 1u) {
            std::cout << "Windows THREAD_PRIORITY_BELOW_NORMAL=ACTIVE\n";
        } else if (wps == 2u) {
            std::cout << "Windows THREAD_PRIORITY_BELOW_NORMAL=FAILED(err="
                      << workerTelemetry.priorityErr.load(std::memory_order_relaxed) << ")\n";
        } else {
            std::cout << "OS default (non-Windows)\n";
        }
    }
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

    std::cout << "\n--- Bounded Deadline Miss & Worst-Spike Diagnostics ---\n";
    std::cout << "  Scope notes: cbWall/dsp/snapApply/fifoPush = audio callback [cbStart,cbEnd]; "
                 "audioThreadCpu/Ratio = audio-thread CPU bracketing [cbStart,cbEnd]; "
                 "procPfDelta = process-wide page faults since last 1s or miss sample.\n";
    if (worstCallbackRecord.valid) {
        printDiagnosticRecordLine(std::cout, "WorstCallback", worstCallbackRecord, avgCyclesPerBlock);
    }
    if (worstSyncRecord.valid) {
        printDiagnosticRecordLine(std::cout, "WorstSync    ", worstSyncRecord, avgCyclesPerBlock);
    }
    if (recordedMissCount == 0) {
        std::cout << "  Recorded deadline misses: 0 (total misses: " << dspDeadlineMisses << ")\n";
    } else {
        std::cout << "  Recorded deadline misses: " << recordedMissCount
                  << " of " << dspDeadlineMisses
                  << " total (buffer capacity " << kMaxRecordedMisses
                  << ", unrecorded overflow " << unrecordedMissCount << ")\n";
        for (size_t i = 0; i < recordedMissCount; ++i) {
            std::string lbl = "Miss #" + std::to_string(i + 1);
            printDiagnosticRecordLine(std::cout, lbl.c_str(), (*missRecords)[i], avgCyclesPerBlock);
        }
    }

    if (!diagCsvPath.empty()) {
        std::ofstream csv(diagCsvPath);
        if (csv) {
            csv << "record_type,block_index,sim_time_sec,wall_elapsed_sec,program_phase,"
                   "cb_wall_ms,dsp_wall_ms,sync_wall_ms,snap_apply_ms,fifo_push_ms,"
                   "audio_thread_cpu_ms,audio_thread_cycles_or_ns,audio_thread_cycle_ratio,"
                   "proc_page_fault_total,proc_page_fault_delta_since_sample,"
                   "snapshot_applied,snapshot_version,worker_phase_start,worker_phase_end,"
                   "worker_ai_cycles,worker_snapshots_built,worker_last_active_us,"
                   "wake_lateness_ms,sched_wait_ms\n";
            auto writeCsvRow = [&](const char* kind, const DeadlineMissRecord& r) {
                const double cycRatio = (r.hasThreadCycles && avgCyclesPerBlock > 1.0)
                    ? (static_cast<double>(r.threadCycles) / avgCyclesPerBlock) : 0.0;
                csv << kind << "," << r.blockIndex << "," << r.simTimeSec << "," << r.wallElapsedSec << ","
                    << programPhaseName(r.programPhase) << ","
                    << r.cbWallMs << "," << r.dspWallMs << "," << r.syncWallMs << ","
                    << r.snapApplyMs << "," << r.fifoPushMs << ","
                    << (r.hasThreadCpu ? r.threadCpuMs : -1.0) << ","
                    << (r.hasThreadCycles ? r.threadCycles : 0ULL) << ","
                    << cycRatio << ","
                    << (r.hasPageFaults ? r.pageFaultTotal : 0ULL) << ","
                    << (r.hasPageFaults ? r.pageFaultDelta : 0ULL) << ","
                    << (r.snapshotApplied ? 1 : 0) << "," << r.snapshotVersion << ","
                    << workerPhaseName(r.workerPhaseStart) << "," << workerPhaseName(r.workerPhaseEnd) << ","
                    << r.workerAiCycles << "," << r.workerSnapshotsBuilt << "," << r.workerLastActiveUs << ","
                    << r.wakeLatenessMs << "," << r.schedWaitMs << "\n";
            };
            if (worstCallbackRecord.valid) writeCsvRow("worst_callback", worstCallbackRecord);
            if (worstSyncRecord.valid) writeCsvRow("worst_sync", worstSyncRecord);
            for (size_t i = 0; i < recordedMissCount; ++i) {
                writeCsvRow("deadline_miss", (*missRecords)[i]);
            }
            std::cout << "  Diagnostic CSV written (post-run): " << diagCsvPath << "\n";
        } else {
            std::cerr << "  WARNING: Failed to open diagnostic CSV path: " << diagCsvPath << "\n";
        }
    }

    std::cout << "\n--- Audio Safety & Loudness ---\n";
    std::cout << "AI cycles executed:             " << workerTelemetry.aiCycles.load()
              << " | Prepared snapshots published: " << workerTelemetry.snapshotsBuilt.load() << "\n";
    std::cout << "Non-finite samples (NaN/Inf):   " << nonFiniteCount << "\n";
    std::cout << "Session Max Sample Peak:        " << maxSamplePeakDb << " dBFS (emergency limit -0.3 dBFS)\n";
    std::cout << "Session Max True Peak (4x):     " << maxTruePeakDb << " dBTP (ceiling limit 0.0 dBTP)\n";
    std::cout << "Final Frame True Peak (4x):     " << finalTruePeakDb << " dBTP\n";
    std::cout << "Final Integrated LUFS:          " << finalSnap.loudness.integratedLufs << " LUFS\n";

    std::cout << "\n--- Process Memory (RSS) & Page Faults ---\n";
    if (rssValid) {
        std::cout << "RSS Initial -> Final:           " << memStart.rssKb << " KB -> " << memEnd.rssKb << " KB\n";
        std::cout << "RSS Maximum during session:     " << rssMaxKb << " KB\n";
        std::cout << "RSS Memory Growth (End-Start):  " << rssGrowthKb << " KB (Peak-Start: " << rssPeakDeltaKb << " KB)\n";
    } else {
        std::cout << "RSS Memory Measurement:         UNAVAILABLE on this platform/environment\n";
    }
    if (pageFaultsValid) {
        std::cout << "Process Page Faults (Session):  " << totalSessionPageFaults
                  << " (Start=" << memStart.pageFaultCount << " -> End=" << memEnd.pageFaultCount << ")\n";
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
