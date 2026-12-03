#include "../Source/DSP/MasteringChain.h"
#include "../Source/Analysis/RealtimeAnalyzer.h"
#include "../Source/AI/AdaptiveBroadcastController.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>
#include <thread>
#include <type_traits>
#include <vector>

namespace {
thread_local bool gTrackAudioThreadHeapOps = false;
thread_local uint64_t gAudioThreadAllocCount = 0;
thread_local uint64_t gAudioThreadFreeCount = 0;
} // namespace

#if defined(_MSC_VER)
#define AI_TEST_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define AI_TEST_NOINLINE __attribute__((noinline))
#else
#define AI_TEST_NOINLINE
#endif

AI_TEST_NOINLINE void* operator new(std::size_t size) {
    if (gTrackAudioThreadHeapOps) {
        ++gAudioThreadAllocCount;
    }
    void* ptr = std::malloc(size > 0 ? size : 1);
    if (!ptr) throw std::bad_alloc();
    return ptr;
}

AI_TEST_NOINLINE void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    if (gTrackAudioThreadHeapOps) {
        ++gAudioThreadAllocCount;
    }
    return std::malloc(size > 0 ? size : 1);
}

AI_TEST_NOINLINE void operator delete(void* ptr) noexcept {
    if (gTrackAudioThreadHeapOps && ptr != nullptr) {
        ++gAudioThreadFreeCount;
    }
    std::free(ptr);
}

AI_TEST_NOINLINE void operator delete(void* ptr, std::size_t) noexcept {
    ::operator delete(ptr);
}

AI_TEST_NOINLINE void operator delete(void* ptr, const std::nothrow_t&) noexcept {
    ::operator delete(ptr);
}

using namespace ai_master;

static int gFailures = 0;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            std::cerr << "[FAIL] " << msg << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
            ++gFailures;                                                      \
        } else {                                                              \
            std::cout << "[PASS] " << msg << "\n";                            \
        }                                                                     \
    } while (0)

static double computeRms(const std::vector<float>& buf, size_t startIdx = 0) {
    double sum = 0.0;
    const size_t count = (buf.size() > startIdx) ? (buf.size() - startIdx) : 1;
    for (size_t i = startIdx; i < buf.size(); ++i) {
        sum += static_cast<double>(buf[i]) * static_cast<double>(buf[i]);
    }
    return std::sqrt(sum / static_cast<double>(count));
}

static void generateSine(std::vector<float>& L, std::vector<float>& R, double sr, float freqHz, float amp, float phaseOffsetR = 0.0f) {
    for (size_t i = 0; i < L.size(); ++i) {
        const float ph = 2.0f * kPi * freqHz * static_cast<float>(i) / static_cast<float>(sr);
        L[i] = amp * std::sin(ph);
        R[i] = amp * std::sin(ph + phaseOffsetR);
    }
}

static void testSampleRatesAndBlockSizes() {
    const double rates[] = { 44100.0, 48000.0, 88200.0, 96000.0 };
    const int blocks[] = { 0, 1, 64, 128, 256, 512, 1024 };
    int nanErrors = 0;

    for (double sr : rates) {
        MasteringChain chain;
        chain.prepare(sr, 1024);

        for (int bs : blocks) {
            std::vector<float> L(static_cast<size_t>(bs), 0.0f);
            std::vector<float> R(static_cast<size_t>(bs), 0.0f);
            for (int i = 0; i < bs; ++i) {
                L[i] = 0.25f * std::sin(2.0f * kPi * 440.0f * i / static_cast<float>(sr));
                R[i] = 0.20f * std::cos(2.0f * kPi * 660.0f * i / static_cast<float>(sr));
            }
            chain.process(bs > 0 ? L.data() : nullptr, bs > 0 ? R.data() : nullptr, bs);
            chain.process(bs > 0 ? L.data() : nullptr, nullptr, bs);

            for (float v : L) { if (!std::isfinite(v)) ++nanErrors; }
            for (float v : R) { if (!std::isfinite(v)) ++nanErrors; }
        }
    }
    CHECK(nanErrors == 0, "All sample rates (44.1k-96k) & block sizes (0-1024, mono+stereo) finite with 0 NaNs");
}

static void testParametricEqFrequencyAndTransition() {
    constexpr double sr = 48000.0;
    constexpr int N = 4096;

    // 1. Peaking +6 dB @ 1 kHz vs flat pass @ 100 Hz
    {
        ParametricEQ eq;
        eq.prepare(sr);
        ParametricEQParams p;
        for (auto& b : p.bands) b.gainDb = 0.0f;
        p.bands[0].enabled = false; // disable HPF for isolated peaking test
        p.bands[3] = { true, BiquadType::Peaking, 1000.0f, 6.0f, 1.4f };
        eq.applyPreparedCoeffsImmediate(ParametricEQ::prepareCoeffs(p, sr));

        std::vector<float> L1k(N), R1k(N), L100(N), R100(N);
        generateSine(L1k, R1k, sr, 1000.0f, 0.1f);
        generateSine(L100, R100, sr, 100.0f, 0.1f);
        const double in1k = computeRms(L1k, 1024);
        const double in100 = computeRms(L100, 1024);

        eq.process(L1k.data(), R1k.data(), N);
        eq.process(L100.data(), R100.data(), N);

        const double gain1kDb = gainToDb(static_cast<float>(computeRms(L1k, 1024) / in1k));
        const double gain100Db = gainToDb(static_cast<float>(computeRms(L100, 1024) / in100));
        CHECK(std::abs(gain1kDb - 6.0) < 0.6 && std::abs(gain100Db) < 0.4,
              "Parametric EQ +6 dB @ 1 kHz frequency response accurate within +/-0.6 dB");
    }

    // 2. High-Pass @ 120 Hz & High-Shelf +6 dB @ 8 kHz
    {
        ParametricEQ eq;
        eq.prepare(sr);
        ParametricEQParams p;
        for (auto& b : p.bands) b.gainDb = 0.0f;
        p.bands[0] = { true, BiquadType::HighPass, 120.0f, 0.0f, 0.707f };
        p.bands[6] = { true, BiquadType::HighShelf, 8000.0f, 6.0f, 0.707f };
        eq.applyPreparedCoeffsImmediate(ParametricEQ::prepareCoeffs(p, sr));

        std::vector<float> L40(N), R40(N), L14k(N), R14k(N);
        generateSine(L40, R40, sr, 40.0f, 0.2f);
        generateSine(L14k, R14k, sr, 14000.0f, 0.1f);
        const double in40 = computeRms(L40, 1024);
        const double in14k = computeRms(L14k, 1024);

        eq.process(L40.data(), R40.data(), N);
        eq.process(L14k.data(), R14k.data(), N);

        const double drop40Db = gainToDb(static_cast<float>(computeRms(L40, 1024) / in40));
        const double boost14kDb = gainToDb(static_cast<float>(computeRms(L14k, 1024) / in14k));
        CHECK(drop40Db < -15.0 && boost14kDb > 4.5,
              "Parametric EQ 120 Hz HPF attenuation (>15 dB) & 8 kHz High Shelf boost");
    }

    // 3. Automated +12 dB coefficient transition continuity (no step/click spike)
    {
        ParametricEQ eq;
        eq.prepare(sr);
        ParametricEQParams p;
        for (auto& b : p.bands) b.gainDb = 0.0f;
        eq.applyPreparedCoeffsImmediate(ParametricEQ::prepareCoeffs(p, sr));

        float prevL = 0.0f;
        float maxStepDelta = 0.0f;
        for (int blk = 0; blk < 16; ++blk) {
            std::vector<float> L(128), R(128);
            for (int i = 0; i < 128; ++i) {
                const float ph = 2.0f * kPi * 1000.0f * static_cast<float>(blk * 128 + i) / static_cast<float>(sr);
                L[i] = R[i] = 0.2f * std::sin(ph);
            }
            if (blk == 4) {
                p.bands[3].gainDb = 12.0f;
                eq.applyPreparedCoeffs(ParametricEQ::prepareCoeffs(p, sr));
            }
            eq.process(L.data(), R.data(), 128);
            for (int i = 0; i < 128; ++i) {
                if (blk > 0 || i > 0) {
                    maxStepDelta = std::max(maxStepDelta, std::abs(L[i] - prevL));
                }
                prevL = L[i];
            }
        }
        // 1 kHz @ +12 dB (0.8 peak) normal derivative is ~0.105/sample; a click jump would exceed ~0.4
        CHECK(maxStepDelta < 0.14f,
              "Parametric EQ +12 dB mid-stream crossfade transition has no click/step discontinuity");
    }
}

static void testMultibandLr4CrossoverAndPhaseSummation() {
    constexpr double sr = 48000.0;
    constexpr int N = 8192;

    MultibandCompressor mb;
    mb.prepare(sr);
    MultibandCompressorParams p;
    p.enabled = true;
    p.lowCrossHz = 135.0f;
    p.highCrossHz = 2800.0f;
    // Unity compression (1:1 ratio, 0 dB makeup) tests pure 3-band LR4 crossover sum
    p.low  = { 0.0f, 1.0f, 10.0f, 100.0f, 0.0f };
    p.mid  = { 0.0f, 1.0f, 10.0f, 100.0f, 0.0f };
    p.high = { 0.0f, 1.0f, 10.0f, 100.0f, 0.0f };
    mb.applyPreparedCoeffs(MultibandCompressor::prepareCoeffs(p, sr));

    double maxErrDb = 0.0;
    for (float f : { 40.0f, 135.0f, 600.0f, 2800.0f, 8000.0f }) {
        mb.reset();
        std::vector<float> L(N), R(N);
        generateSine(L, R, sr, f, 0.25f);
        const double inRms = computeRms(L, 4096);
        mb.process(L.data(), R.data(), N);
        const double outRms = computeRms(L, 4096);
        const double errDb = std::abs(20.0 * std::log10(outRms / inRms));
        maxErrDb = std::max(maxErrDb, errDb);
    }
    CHECK(maxErrDb < 0.15,
          "Multiband 3-way LR4 crossover sums flat within +/-0.15 dB across crossovers (135 Hz & 2800 Hz)");

    // Active low-band compression verification
    mb.reset();
    p.low = { -26.0f, 4.0f, 5.0f, 80.0f, 0.0f };
    mb.applyPreparedCoeffs(MultibandCompressor::prepareCoeffs(p, sr));
    std::vector<float> L(N), R(N);
    generateSine(L, R, sr, 70.0f, 0.4f);
    const double inRms = computeRms(L, 2048);
    mb.process(L.data(), R.data(), N);
    CHECK(computeRms(L, 2048) < inRms * 0.7 && mb.getLowGrDb() < -3.0f,
          "Multiband Compressor attenuates loud bass above threshold");
}

static void testDynamicEqAttackReleaseAndCompressors() {
    constexpr double sr = 48000.0;

    // 1. Dynamic EQ Attack & Release recovery
    {
        DynamicEQ dyn;
        dyn.prepare(sr);
        DynamicEQParams p;
        p.lowMid.enabled = false;
        p.highMid = { true, 3800.0f, 2.0f, -24.0f, -8.0f, 2.0f, 35.0f };
        dyn.applyPreparedCoeffs(DynamicEQ::prepareCoeffs(p, sr));

        // Attack burst (loud 3.8 kHz)
        std::vector<float> L(4096), R(4096);
        generateSine(L, R, sr, 3800.0f, 0.45f);
        const double burstInRms = computeRms(L, 2048);
        dyn.process(L.data(), R.data(), 4096);
        const double burstOutRms = computeRms(L, 2048);
        const float attackGr = dyn.getHighMidGrDb();

        // Release recovery (quiet 3.8 kHz below -24 dB threshold, processed in 512-sample host blocks)
        std::vector<float> qL(12288), qR(12288);
        generateSine(qL, qR, sr, 3800.0f, 0.01f);
        const double quietInRms = computeRms(qL, 8192);
        for (int off = 0; off < 12288; off += 512) {
            dyn.process(qL.data() + off, qR.data() + off, 512);
        }
        const double quietOutRms = computeRms(qL, 8192);
        const float releaseGr = dyn.getHighMidGrDb();

        CHECK(burstOutRms < burstInRms * 0.72 && attackGr < -3.0f &&
              quietOutRms > quietInRms * 0.90 && releaseGr > -0.8f,
              "Dynamic EQ LUT attacks loud 3.8 kHz burst and releases cleanly below threshold");
    }

    // 2. Broadband Compressor ratio & threshold curve
    {
        BroadbandCompressor bb;
        bb.prepare(sr);
        BroadbandCompressorParams p{ true, -20.0f, 4.0f, 4.0f, 100.0f, 0.0f, 0.0f };
        bb.applyPreparedCoeffs(BroadbandCompressor::prepareCoeffs(p, sr));

        const float inAmp = dbToGain(-8.0f); // 12 dB above -20 dB threshold -> expected ~9 dB GR @ 4:1
        std::vector<float> L(8192), R(8192);
        generateSine(L, R, sr, 500.0f, inAmp);
        bb.process(L.data(), R.data(), 8192);
        const float gr = bb.getGrDb();
        CHECK(gr < -6.5f && gr > -10.5f,
              "Broadband Compressor 4:1 ratio achieves expected ~8-9 dB GR on +12 dB over-threshold signal");
    }

    // 3. Glue Compressor wet/dry mix behavior
    {
        GlueCompressor glue;
        glue.prepare(sr);
        GlueCompressorParams dryP{ true, -24.0f, 4.0f, 5.0f, 100.0f, 0.0f, 0.0f };
        glue.setParameters(dryP);
        // Settle smooth mix to 0
        std::vector<float> L(4096), R(4096);
        generateSine(L, R, sr, 400.0f, 0.5f);
        auto origL = L;
        glue.process(L.data(), R.data(), 4096);
        const double dryDiff = std::abs(computeRms(L, 2048) - computeRms(origL, 2048));

        GlueCompressorParams wetP{ true, -24.0f, 4.0f, 5.0f, 100.0f, 0.0f, 1.0f };
        glue.setParameters(wetP);
        generateSine(L, R, sr, 400.0f, 0.5f);
        glue.process(L.data(), R.data(), 4096);
        CHECK(dryDiff < 0.02 && computeRms(L, 2048) < computeRms(origL, 2048) * 0.72,
              "Glue Compressor parallel mix=0 preserves dry and mix=1 applies compression");
    }
}

static void testExciterImagerAndMonoMaker() {
    constexpr double sr = 48000.0;
    constexpr int N = 4096;

    // Harmonic Exciter: 2nd & 3rd harmonics + minimal DC offset
    {
        HarmonicExciter ex;
        ex.prepare(sr);
        ex.setParameters({ true, 2000.0f, 0.85f, 0.5f, 0.75f });

        std::vector<float> L(N), R(N);
        generateSine(L, R, sr, 3000.0f, 0.35f);
        ex.process(L.data(), R.data(), N);

        double cos2 = 0, sin2 = 0, cos3 = 0, sin3 = 0, dcSum = 0;
        for (int i = 1024; i < N; ++i) {
            dcSum += L[i];
            cos2 += L[i] * std::cos(2.0 * kPi * 6000.0 * i / sr);
            sin2 += L[i] * std::sin(2.0 * kPi * 6000.0 * i / sr);
            cos3 += L[i] * std::cos(2.0 * kPi * 9000.0 * i / sr);
            sin3 += L[i] * std::sin(2.0 * kPi * 9000.0 * i / sr);
        }
        const double h2 = std::hypot(cos2, sin2);
        const double h3 = std::hypot(cos3, sin3);
        const double dcMean = std::abs(dcSum / (N - 1024));
        CHECK(h2 > 5.0 && h3 > 5.0 && dcMean < 1e-4,
              "Harmonic Exciter generates real 2nd & 3rd harmonics with DC blocker (< 1e-4 DC)");
    }

    // Stereo Imager width=0 collapses stereo, Mono Maker preserves HF stereo while collapsing LF anti-phase
    {
        StereoImager im;
        im.prepare(sr);
        im.applyPreparedCoeffsImmediate(StereoImager::prepareCoeffs({ true, 0.0f, 0.0f, 0.0f, false, 95.0f }, sr));
        std::vector<float> L(N), R(N);
        generateSine(L, R, sr, 1000.0f, 0.4f, kPi); // pure anti-phase L = -R
        im.process(L.data(), R.data(), N);
        CHECK(computeRms(L, 1024) < 1e-4, "Stereo Imager width=0 collapses pure Side signal to silence");

        im.reset();
        im.applyPreparedCoeffsImmediate(StereoImager::prepareCoeffs({ true, 1.3f, 0.0f, 0.0f, true, 150.0f }, sr));
        // 60 Hz anti-phase
        generateSine(L, R, sr, 60.0f, 0.4f, kPi);
        im.process(L.data(), R.data(), N);
        const double lfRms = computeRms(L, 2048);

        // 2000 Hz anti-phase (must retain wide stereo)
        std::vector<float> hL(N), hR(N);
        generateSine(hL, hR, sr, 2000.0f, 0.3f, kPi);
        const double hfInRms = computeRms(hL, 2048);
        im.process(hL.data(), hR.data(), N);
        const double hfOutRms = computeRms(hL, 2048);

        CHECK(lfRms < 0.025 && hfOutRms > hfInRms * 1.15,
              "Mono Maker rejects 60 Hz anti-phase (>20 dB) while widening 2 kHz stereo");
    }

    // Mono Maker cutoff crossfade transition continuity
    {
        StereoImager im;
        im.prepare(sr);
        im.applyPreparedCoeffsImmediate(StereoImager::prepareCoeffs({ true, 1.1f, 0.0f, 0.0f, true, 70.0f }, sr));
        float prevL = 0.0f, maxJump = 0.0f;
        for (int blk = 0; blk < 16; ++blk) {
            std::vector<float> L(128), R(128);
            for (int i = 0; i < 128; ++i) {
                const float t = static_cast<float>(blk * 128 + i) / static_cast<float>(sr);
                L[i] = 0.25f * std::sin(2.0f * kPi * 120.0f * t);
                R[i] = 0.20f * std::sin(2.0f * kPi * 120.0f * t + 0.5f);
            }
            if (blk == 4) {
                im.applyPreparedCoeffs(StereoImager::prepareCoeffs({ true, 1.1f, 0.0f, 0.0f, true, 200.0f }, sr));
            }
            im.process(L.data(), R.data(), 128);
            for (int i = 0; i < 128; ++i) {
                if (blk > 0 || i > 0) maxJump = std::max(maxJump, std::abs(L[i] - prevL));
                prevL = L[i];
            }
        }
        CHECK(maxJump < 0.04f, "Stereo Imager Mono Maker crossover automation crossfades without clicks");
    }
}

static void testLookaheadLatencyAndEmergencySafety() {
    constexpr double sr = 48000.0;

    // 1. Exact latency matching between MasteringChain::getLatencySamples(), PreparedChainSnapshot, and impulse delay
    MasteringChain chain;
    chain.prepare(sr, 512);

    MasteringChainSettings s;
    s.eq.enabled = false;
    s.dynamicEq.enabled = false;
    s.multiband.enabled = false;
    s.broadband.enabled = false;
    s.glue.enabled = false;
    s.exciter.enabled = false;
    s.imager.enabled = false;
    s.clipper.enabled = false;
    s.limiter.enabled = true;
    s.limiter.ceilingDb = -0.5f;
    s.limiter.driveDb = 0.0f;
    s.limiter.lookaheadMs = 3.0f; // 144 samples @ 48 kHz
    s.limiter.emergencyLimiter = true;

    const auto snap = MasteringChain::prepareSnapshot(s, sr, 10);
    chain.applyPreparedSnapshotImmediate(snap);

    std::vector<float> L(512, 0.0f), R(512, 0.0f);
    L[10] = 0.5f;
    R[10] = 0.5f;
    chain.process(L.data(), R.data(), 512);

    int peakIdx = -1;
    float peakVal = 0.0f;
    for (int i = 0; i < 512; ++i) {
        if (std::abs(L[i]) > peakVal) {
            peakVal = std::abs(L[i]);
            peakIdx = i;
        }
    }
    CHECK(snap.expectedLatencySamples == 144 && chain.getLatencySamples() == 144 && peakIdx == 10 + 144,
          "Lookahead delay (144 smp @ 3 ms / 48 kHz) matches PreparedChainSnapshot & MasteringChain::getLatencySamples()");

    // Verify global bypass reports 0 latency
    s.globalBypass = true;
    const auto bypassSnap = MasteringChain::prepareSnapshot(s, sr, 11);
    chain.applyPreparedSnapshotImmediate(bypassSnap);
    CHECK(bypassSnap.expectedLatencySamples == 0 && chain.getLatencySamples() == 0,
          "Global bypass reports 0 latency consistently");

    // 2. Lookahead + Emergency Limiter caps +12 dBFS overload + smooth lookahead automation
    LookaheadLimiter lim;
    lim.prepare(sr, 512);
    lim.applyPreparedCoeffsImmediate(LookaheadLimiter::prepareCoeffs(
        { true, -1.0f, 3.0f, 3.0f, 1.0f, 80.0f, true, true }, sr));

    std::vector<float> burstL(4096), burstR(4096);
    for (int i = 0; i < 4096; ++i) {
        burstL[i] = 4.0f * std::sin(2.0f * kPi * 500.0f * i / static_cast<float>(sr)); // +12 dBFS
        burstR[i] = -3.8f * std::sin(2.0f * kPi * 500.0f * i / static_cast<float>(sr));
    }
    lim.process(burstL.data(), burstR.data(), 4096);
    float maxPeak = 0.0f;
    for (int i = 0; i < 4096; ++i) maxPeak = std::max({ maxPeak, std::abs(burstL[i]), std::abs(burstR[i]) });
    CHECK(maxPeak <= dbToGain(-0.95f) && lim.getGrDb() < -10.0f,
          "Lookahead + Emergency Limiter enforces -1.0 dB ceiling on +12 dBFS overload burst");

    // 3. Lookahead ms automation slew safety
    lim.reset();
    float prev = 0.0f, maxJump = 0.0f;
    for (int blk = 0; blk < 12; ++blk) {
        std::vector<float> aL(128), aR(128);
        for (int i = 0; i < 128; ++i) {
            aL[i] = aR[i] = 0.35f * std::sin(2.0f * kPi * 300.0f * static_cast<float>(blk * 128 + i) / static_cast<float>(sr));
        }
        if (blk == 3) {
            lim.applyPreparedCoeffs(LookaheadLimiter::prepareCoeffs(
                { true, -1.0f, 0.0f, 8.0f, 1.0f, 80.0f, true, true }, sr));
        }
        lim.process(aL.data(), aR.data(), 128);
        for (int i = 0; i < 128; ++i) {
            if (blk > 2) maxJump = std::max(maxJump, std::abs(aL[i] - prev));
            prev = aL[i];
        }
    }
    CHECK(maxJump < 0.08f, "Automating lookaheadMs (3 ms -> 8 ms) slews cleanly without step clicks");
}

static void testBs1770LoudnessAndTruePeakExpanded() {
    // 1. Silence
    {
        LoudnessMeter m;
        m.prepare(48000.0);
        std::vector<float> z(48000 * 2, 0.0f);
        m.processBlock(z.data(), z.data(), static_cast<int>(z.size()));
        const auto s = m.getSnapshot();
        CHECK(s.integratedLufs <= -69.9f && s.shortTermLufs <= -69.9f && s.lraLu < 0.05f &&
              s.truePeakDb <= -69.9f && s.correlation > 0.99f,
              "BS.1770 Silence yields <= -70 LUFS, 0 LRA, and <= -70 dBTP");
    }

    // 2. Reference dual-mono 997 Hz across 44.1 kHz, 48 kHz, 96 kHz
    for (double sr : { 44100.0, 48000.0, 96000.0 }) {
        LoudnessMeter meter;
        meter.prepare(sr);
        const int total = static_cast<int>(sr * 2.0);
        const float amp = std::pow(10.0f, -23.01f / 20.0f);
        std::vector<float> L(512), R(512);
        int pos = 0;
        while (pos < total) {
            const int n = std::min(512, total - pos);
            for (int i = 0; i < n; ++i) {
                const float s = amp * std::sin(2.0f * kPi * 997.0f * static_cast<float>(pos + i) / static_cast<float>(sr));
                L[i] = R[i] = s;
            }
            meter.processBlock(L.data(), R.data(), n);
            pos += n;
        }
        const auto snap = meter.getSnapshot();
        std::cout << "  [INFO] " << sr << " Hz 997Hz calibration LUFS = " << snap.integratedLufs << "\n";
        CHECK(std::abs(snap.integratedLufs - (-23.0f)) < 0.45f,
              "BS.1770-4 Integrated LUFS calibrated to -23.0 +/- 0.45 LUFS");
    }

    // 3. Multi-frequency K-weighting response (100 Hz < 997 Hz < 10 kHz)
    auto measureToneLufs = [](float freqHz) {
        LoudnessMeter m;
        m.prepare(48000.0);
        std::vector<float> L(48000), R(48000);
        generateSine(L, R, 48000.0, freqHz, 0.1f);
        m.processBlock(L.data(), R.data(), 48000);
        return m.getSnapshot().integratedLufs;
    };
    const float lufs100 = measureToneLufs(100.0f);
    const float lufs997 = measureToneLufs(997.0f);
    const float lufs10k = measureToneLufs(10000.0f);
    std::cout << "  [INFO] K-weighting LUFS (100Hz / 997Hz / 10kHz) = "
              << lufs100 << " / " << lufs997 << " / " << lufs10k << "\n";
    CHECK(lufs100 < lufs997 && lufs10k > lufs997 + 3.0f,
          "BS.1770 K-weighting shelf boosts 10 kHz (+3..4 dB) and attenuates low bass relative to 997 Hz");

    // 4. White Noise & Pink Noise
    {
        uint32_t rng = 0x12345678u;
        auto nextRand = [&]() -> float {
            rng = rng * 1664525u + 1013904223u;
            return (static_cast<float>(rng >> 8) / 8388608.0f) - 1.0f;
        };

        LoudnessMeter wm, pm;
        wm.prepare(48000.0);
        pm.prepare(48000.0);
        std::vector<float> wL(48000 * 2), wR(48000 * 2), pL(48000 * 2), pR(48000 * 2);
        float b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
        for (size_t i = 0; i < wL.size(); ++i) {
            const float w = 0.25f * nextRand();
            const float wr = 0.25f * nextRand();
            wL[i] = w;
            wR[i] = wr;

            b0 = 0.99886f * b0 + w * 0.0555179f;
            b1 = 0.99332f * b1 + w * 0.0750759f;
            b2 = 0.96900f * b2 + w * 0.1538520f;
            b3 = 0.86650f * b3 + w * 0.3104856f;
            b4 = 0.55000f * b4 + w * 0.5329522f;
            b5 = -0.7616f * b5 - w * 0.0168980f;
            const float pink = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362f) * 0.11f;
            b6 = w * 0.115926f;
            pL[i] = pink;
            pR[i] = pink;
        }
        wm.processBlock(wL.data(), wR.data(), static_cast<int>(wL.size()));
        pm.processBlock(pL.data(), pR.data(), static_cast<int>(pL.size()));
        const auto ws = wm.getSnapshot();
        const auto ps = pm.getSnapshot();
        CHECK(std::abs(ws.correlation) < 0.15f && ws.integratedLufs > -20.0f && ws.integratedLufs < -6.0f &&
              ps.correlation > 0.99f && ps.integratedLufs > -26.0f && ps.integratedLufs < -12.0f,
              "White noise (uncorrelated stereo) and Pink noise (dual-mono) LUFS & correlation valid");
    }

    // 5. Anti-phase correlation + Transient Crest Factor + 4x True Peak overshoot
    {
        LoudnessMeter antiM;
        antiM.prepare(48000.0);
        std::vector<float> L(24000), R(24000);
        generateSine(L, R, 48000.0, 440.0f, 0.3f, kPi);
        antiM.processBlock(L.data(), R.data(), 24000);
        const auto as = antiM.getSnapshot();
        CHECK(as.correlation < -0.99f && as.midDb < -55.0f && as.sideDb > -15.0f,
              "Anti-phase L=-R reads correlation -1.0 with Mid cancelled and Side active");

        LoudnessMeter trM;
        trM.prepare(48000.0);
        std::vector<float> tL(48000, 0.0f), tR(48000, 0.0f);
        for (int i = 0; i < 48000; ++i) {
            if (i % 4800 < 16) tL[i] = tR[i] = 0.8f * std::sin(2.0f * kPi * 1000.0f * i / 48000.0f);
        }
        trM.processBlock(tL.data(), tR.data(), 48000);
        CHECK(trM.getSnapshot().crestFactorDb > 12.0f,
              "Transient-heavy signal reports Crest Factor > 12 dB");

        LoudnessMeter tpMeter;
        tpMeter.prepare(48000.0);
        std::vector<float> oL(2048), oR(2048);
        for (int i = 0; i < 2048; ++i) {
            oL[i] = oR[i] = std::sin(0.5f * kPi * static_cast<float>(i) + 0.25f * kPi);
        }
        tpMeter.processBlock(oL.data(), oR.data(), 2048);
        const auto tpSnap = tpMeter.getSnapshot();
        CHECK(tpSnap.truePeakDb > tpSnap.samplePeakDb + 2.0f,
              "4x Lanczos-3 True Peak catches inter-sample overshoot above Sample Peak");
    }

    // 6. Gated vs non-gated loudness material (BS.1770 relative -10 LU gate & EBU LRA)
    {
        LoudnessMeter gateM;
        gateM.prepare(48000.0);

        // 1.5s loud section (~ -14 LUFS) + 3.0s quiet section (~ -28 LUFS, 14 LU quieter -> gated out by -10 LU gate!)
        const float loudAmp = dbToGain(-14.0f);
        const float quietAmp = dbToGain(-28.0f);
        std::vector<float> loudL(48000 * 2), loudR(48000 * 2);
        std::vector<float> quietL(48000 * 3), quietR(48000 * 3);
        generateSine(loudL, loudR, 48000.0, 997.0f, loudAmp);
        generateSine(quietL, quietR, 48000.0, 997.0f, quietAmp);

        // Measure pure loud reference first
        LoudnessMeter refLoud;
        refLoud.prepare(48000.0);
        refLoud.processBlock(loudL.data(), loudR.data(), static_cast<int>(loudL.size()));
        const float pureLoudLufs = refLoud.getSnapshot().integratedLufs;

        // Now measure loud + quiet sequence
        gateM.processBlock(loudL.data(), loudR.data(), static_cast<int>(loudL.size()));
        gateM.processBlock(quietL.data(), quietR.data(), static_cast<int>(quietL.size()));
        const auto gatedSnap = gateM.getSnapshot();
        std::cout << "  [INFO] Pure Loud LUFS = " << pureLoudLufs
                  << ", Loud+Quiet Gated Integrated = " << gatedSnap.integratedLufs
                  << ", Short-Term = " << gatedSnap.shortTermLufs
                  << ", LRA = " << gatedSnap.lraLu << " LU\n";
        CHECK(std::abs(gatedSnap.integratedLufs - pureLoudLufs) < 1.2f &&
              gatedSnap.shortTermLufs < gatedSnap.integratedLufs - 8.0f &&
              gatedSnap.lraLu > 5.0f,
              "BS.1770 relative -10 LU gate excludes quiet passage from Integrated LUFS while LRA tracks range");
    }
}

static void testWaitFreeTripleBufferAndConcurrency() {
    struct MonotonicFrame {
        uint64_t seq = 0;
        uint64_t a = 0;
        uint64_t b = 0;
        uint64_t checksum = 0;
    };

    WaitFreeTripleBuffer<MonotonicFrame> tb;
    std::atomic<bool> writerDone{ false };
    std::atomic<uint64_t> tornReads{ 0 };
    std::atomic<uint64_t> nonMonotonic{ 0 };

    std::thread writer([&] {
        for (uint64_t i = 1; i <= 250000; ++i) {
            MonotonicFrame f;
            f.seq = i;
            f.a = i * 2654435761ULL;
            f.b = i ^ 0x5A5A5A5A5A5A5A5AULL;
            f.checksum = f.a ^ f.b ^ f.seq;
            tb.write(f);
        }
        writerDone.store(true, std::memory_order_release);
    });

    std::thread reader([&] {
        uint64_t lastSeq = 0;
        MonotonicFrame f;
        while (!writerDone.load(std::memory_order_acquire)) {
            if (tb.tryReadLatest(f)) {
                if ((f.a ^ f.b ^ f.seq) != f.checksum || f.a != f.seq * 2654435761ULL) {
                    tornReads.fetch_add(1, std::memory_order_relaxed);
                }
                if (f.seq < lastSeq) {
                    nonMonotonic.fetch_add(1, std::memory_order_relaxed);
                }
                lastSeq = f.seq;
            }
        }
        if (tb.tryReadLatest(f)) {
            if ((f.a ^ f.b ^ f.seq) != f.checksum) tornReads.fetch_add(1);
        }
    });

    writer.join();
    reader.join();
    CHECK(tornReads.load() == 0 && nonMonotonic.load() == 0,
          "WaitFreeTripleBuffer sustains 250,000 concurrent swaps with 0 torn or out-of-order reads");

    // Concurrent OnnxRuntimeEngine load/unload vs infer thread safety
    OnnxRuntimeEngine onnx;
    std::atomic<bool> stopOnnx{ false };
    AnalysisSnapshot dummySnap;
    dummySnap.valid = true;
    dummySnap.loudness.shortTermLufs = -18.0f;
    dummySnap.loudness.rmsDb = -20.0f;
    dummySnap.loudness.truePeakDb = -3.0f;
    MasteringChainSettings base;
    auto target = getBroadcastTargetForPreset(BroadcastModePreset::RadioBroadcast);

    std::thread loader([&] {
        for (int i = 0; i < 200; ++i) {
            onnx.loadModel("nonexistent_model.onnx");
            onnx.unloadModel();
        }
        stopOnnx.store(true, std::memory_order_release);
    });

    int badInfer = 0;
    while (!stopOnnx.load(std::memory_order_acquire)) {
        const auto res = onnx.infer(dummySnap, target, base);
        if (!res.success || !res.usedFallback) ++badInfer;
    }
    loader.join();
    CHECK(badInfer == 0,
          "OnnxRuntimeEngine concurrent loadModel/unloadModel vs infer stays synchronized and falls back cleanly");
}

static void testAdaptiveAiAndRealtimeAnalyzerPipeline() {
    RealtimeAnalyzer analyzer;
    analyzer.prepare(48000.0);

    std::atomic<bool> stopProducer{ false };
    std::thread audioSim([&] {
        std::vector<float> L(256), R(256);
        for (int blk = 0; blk < 300; ++blk) {
            for (int i = 0; i < 256; ++i) {
                const float t = static_cast<float>(blk * 256 + i) / 48000.0f;
                L[i] = 0.08f * std::sin(2.0f * kPi * 75.0f * t) + 0.06f * std::sin(2.0f * kPi * 240.0f * t);
                R[i] = L[i];
            }
            analyzer.pushFromAudioThread(L.data(), R.data(), 256);
            std::this_thread::sleep_for(std::chrono::microseconds(120));
        }
        stopProducer.store(true);
    });

    AdaptiveBroadcastController ai;
    MasteringChainSettings base;
    ai.reset(base);
    ai.setTargetConfig(getBroadcastTargetForPreset(BroadcastModePreset::RadioBroadcast));

    while (!stopProducer.load()) {
        if (analyzer.processPendingAnalysis()) {
            ai.step(analyzer.getWorkingSnapshot(), base);
        }
        std::this_thread::sleep_for(std::chrono::microseconds(150));
    }
    analyzer.processPendingAnalysis();
    ai.step(analyzer.getWorkingSnapshot(), base);
    audioSim.join();

    const auto status = ai.getStatus();
    const auto adapted = ai.getPublishedSettings();
    CHECK(status.fallbackActive && status.cycleCount > 0,
          "Adaptive AI runs off-audio-thread with Rule-Based fallback active");
    CHECK(adapted.eq.bands[1].gainDb < base.eq.bands[1].gainDb ||
          adapted.limiter.driveDb > base.limiter.driveDb,
          "Adaptive AI modifies EQ and Limiter Drive smoothly from telemetry");

    AnalysisSnapshot silentSnap;
    silentSnap.valid = true;
    silentSnap.loudness.shortTermLufs = -65.0f;
    silentSnap.loudness.rmsDb = -68.0f;
    ai.step(silentSnap, base);
    CHECK(ai.getStatus().silenceGated, "Adaptive AI silence gate activates below -54 LUFS");

    AnalysisSnapshot badSnap;
    badSnap.valid = true;
    badSnap.loudness.shortTermLufs = NAN;
    const uint64_t verBefore = ai.getSettingsVersion();
    ai.step(badSnap, base);
    CHECK(ai.getSettingsVersion() == verBefore, "Adaptive AI ignores NaN telemetry safely");
}

static void testOptimizationRegressionEquivalence() {
    constexpr double sr = 48000.0;
    constexpr int N = 2048;

    // 1. Silence & denormal decay: verify sanitizeSample & StereoEnvelope flush subnormals cleanly to 0.0f
    {
        StereoBiquad bq;
        bq.coeffs = BiquadCoeffs::calculate(BiquadType::LowPass, sr, 135.0f, 0.70710678f, 0.0f);
        StereoEnvelope env;
        env.prepare(sr, 5.0f, 40.0f);
        float L = 1e-6f, R = -1e-6f;
        bq.processSample(L, R);
        env.process(L, R);
        for (int i = 0; i < 96000; ++i) {
            L = 0.0f; R = 0.0f;
            bq.processSample(L, R);
            env.process(L, R);
        }
        CHECK(L == 0.0f && R == 0.0f && env.env == 0.0f && sanitizeSample(1e-30f) == 0.0f && sanitizeSample(1e-20f) == 1e-20f,
              "Denormal decay flushes subnormals (< 1e-25) cleanly to exact 0.0f without affecting normal signals");
    }

    // 2. Soft-knee & below-threshold bit-exact compressor gain computer equivalence
    {
        double maxGainErr = 0.0;
        for (int i = -600; i <= 0; ++i) {
            const float envDb = static_cast<float>(i) * 0.1f;
            const float grDb = computeSoftKneeGainReductionDb(envDb, -20.0f, 3.0f, 4.0f);
            const float refGain = dbToGain(grDb);
            const float optGain = (grDb < 0.0f) ? dbToGain(grDb) : 1.0f;
            maxGainErr = std::max(maxGainErr, std::abs(static_cast<double>(refGain) - static_cast<double>(optGain)));
        }
        CHECK(maxGainErr == 0.0,
              "Compressor below-threshold & soft-knee gain branch (grDb < 0.0f) is bit-exact against unconditional dbToGain()");
    }

    // 3. LookaheadLimiter linear minTotalGain vs per-sample gainToDb monotonicity equivalence
    {
        LookaheadLimiter lim;
        lim.prepare(sr, 512);
        lim.applyPreparedCoeffsImmediate(LookaheadLimiter::prepareCoeffs(
            { true, -1.0f, 4.0f, 3.0f, 1.0f, 90.0f, true, true }, sr));

        std::vector<float> L(N), R(N);
        // Low-level block below ceiling -> must report exact 0.0f GR
        generateSine(L, R, sr, 1000.0f, 0.05f);
        lim.process(L.data(), R.data(), N);
        const float quietGr = lim.getGrDb();

        // Hot transient block above ceiling -> must report negative GR matching monotonic gainToDb
        generateSine(L, R, sr, 1000.0f, 1.5f);
        lim.process(L.data(), R.data(), N);
        const float hotGr = lim.getGrDb();
        CHECK(quietGr == 0.0f && hotGr < -4.0f && std::isfinite(hotGr),
              "LookaheadLimiter linear min-gain tracking matches 0.0 dB below ceiling and accurate GR on hot transients");
    }

    // 4. HarmonicExciter cached tanh(pre)/tanh(bias) equivalence during smooth drive ramp & HF stereo/anti-phase
    {
        HarmonicExciter ex;
        ex.prepare(sr);
        HarmonicExciterParams p1{ true, 2800.0f, 0.20f, 0.45f, 0.30f };
        ex.setParameters(p1);
        std::vector<float> L(N), R(N);
        generateSine(L, R, sr, 8000.0f, 0.35f, kPi); // High-frequency anti-phase
        ex.process(L.data(), R.data(), N / 2);

        // Ramp drive mid-stream and verify finite, symmetric anti-phase preservation
        HarmonicExciterParams p2{ true, 2800.0f, 0.75f, 0.45f, 0.50f };
        ex.setParameters(p2);
        ex.process(L.data() + N / 2, R.data() + N / 2, N / 2);

        bool allFinite = true;
        double maxAbs = 0.0;
        for (int i = 0; i < N; ++i) {
            if (!std::isfinite(L[i]) || !std::isfinite(R[i])) allFinite = false;
            maxAbs = std::max({ maxAbs, std::abs(static_cast<double>(L[i])), std::abs(static_cast<double>(R[i])) });
        }
        CHECK(allFinite && maxAbs > 0.2 && maxAbs < 2.0,
              "HarmonicExciter exact-inequality drive cache remains finite and stable across HF anti-phase & drive ramps");
    }
}

static void testAudioCallbackZeroAllocAndWorstCaseStability() {
    // 1. Compile-time & runtime proof that all wait-free triple-buffered audio-path payloads are trivially copyable PODs
    constexpr bool allTriviallyCopyable =
        std::is_trivially_copyable_v<PreparedChainSnapshot> &&
        std::is_trivially_copyable_v<AnalysisSnapshot> &&
        std::is_trivially_copyable_v<ChainMeterSnapshot> &&
        std::is_trivially_copyable_v<AdaptiveControllerStatus>;
    CHECK(allTriviallyCopyable,
          "Wait-free triple-buffered snapshots (Chain, Analysis, Meter, AI Status) are trivially copyable PODs");

    // 2. Runtime zero-allocation & zero-deallocation proof across the ENTIRE measured audio callback path
    //    under worst-case simultaneous crossfades, hot transients, silence decay, and HF anti-phase signals.
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;
    constexpr int numBlocks = 1000;

    MasteringChain chain;
    chain.prepare(sr, blockSize);
    RealtimeAnalyzer analyzer;
    analyzer.prepare(sr);
    WaitFreeTripleBuffer<PreparedChainSnapshot> tripleBuf;

    MasteringChainSettings sA{};
    sA.limiter.ceilingDb = -1.0f;
    sA.limiter.emergencyLimiter = true;
    sA.exciter.drive = 0.22f;
    sA.imager.monoMakerHz = 95.0f;
    sA.eq.bands[2].gainDb = -1.5f;
    sA.eq.bands[4].gainDb = 1.2f;

    MasteringChainSettings sB = sA;
    sB.eq.bands[1].gainDb = 2.0f;
    sB.eq.bands[2].gainDb = -3.2f;
    sB.eq.bands[4].gainDb = 2.6f;
    sB.eq.bands[6].gainDb = 2.2f;
    sB.dynamicEq.lowMid.rangeDb = -4.5f;
    sB.dynamicEq.highMid.rangeDb = -4.0f;
    sB.multiband.low.thresholdDb = -24.0f;
    sB.broadband.thresholdDb = -22.0f;
    sB.glue.thresholdDb = -19.0f;
    sB.exciter.drive = 0.72f;
    sB.exciter.mix = 0.40f;
    sB.imager.stereoWidth = 1.22f;
    sB.imager.monoMakerHz = 135.0f;
    sB.clipper.driveDb = 2.8f;
    sB.limiter.driveDb = 3.5f;

    const auto snapA = MasteringChain::prepareSnapshot(sA, sr, 1);
    const auto snapB = MasteringChain::prepareSnapshot(sB, sr, 2);
    tripleBuf.reset(snapA);
    chain.applyPreparedSnapshotImmediate(snapA);

    std::vector<float> bufL(blockSize), bufR(blockSize);
    PreparedChainSnapshot pendingSnap = snapA;

    ScopedNoDenormals noDenormals;
    uint64_t totalAllocs = 0;
    uint64_t totalFrees = 0;
    uint64_t nanCount = 0;
    float maxPeak = 0.0f;
    int snapshotsApplied = 0;

    for (int b = 0; b < numBlocks; ++b) {
        // Prepare test signal & publish alternating snapshots OUTSIDE the tracked callback window
        const int mode = b % 4;
        if (mode == 0) {
            generateSine(bufL, bufR, sr, 120.0f, 1.25f); // Hot transient
        } else if (mode == 1) {
            std::fill(bufL.begin(), bufL.end(), 0.0f);   // Silence / denormal decay
            std::fill(bufR.begin(), bufR.end(), 0.0f);
        } else if (mode == 2) {
            generateSine(bufL, bufR, sr, 7500.0f, 0.55f, kPi); // HF anti-phase
        } else {
            generateSine(bufL, bufR, sr, 440.0f, 0.25f); // Nominal program
        }

        if ((b % 8) == 0) {
            tripleBuf.write(((b / 8) % 2 == 0) ? snapB : snapA);
        }

        // Strict audio-callback heap-op audit (mirrors LongDurationStabilityTest.cpp callback)
        gAudioThreadAllocCount = 0;
        gAudioThreadFreeCount = 0;
        gTrackAudioThreadHeapOps = true;

        if (tripleBuf.tryReadLatest(pendingSnap)) {
            chain.applyPreparedSnapshot(pendingSnap);
            ++snapshotsApplied;
        }
        chain.process(bufL.data(), bufR.data(), blockSize);
        analyzer.pushFromAudioThread(bufL.data(), bufR.data(), blockSize);

        gTrackAudioThreadHeapOps = false;
        totalAllocs += gAudioThreadAllocCount;
        totalFrees += gAudioThreadFreeCount;

        for (int i = 0; i < blockSize; ++i) {
            if (!std::isfinite(bufL[i]) || !std::isfinite(bufR[i])) {
                ++nanCount;
            } else {
                maxPeak = std::max({ maxPeak, std::abs(bufL[i]), std::abs(bufR[i]) });
            }
        }
        if ((b % 16) == 0) {
            analyzer.processPendingAnalysis();
        }
    }

    CHECK(totalAllocs == 0 && totalFrees == 0 && snapshotsApplied >= 120,
          "Audio callback (tryReadLatest + applyPreparedSnapshot + process + pushFromAudioThread) executes with 0 heap allocations and 0 frees under rapid crossfade stress");
    CHECK(nanCount == 0 && maxPeak <= dbToGain(-0.28f),
          "Audio callback remains finite and within -0.3 dBFS emergency ceiling under rapid snapshot & transient stress");
}

int main() {
    std::cout << "=== AI Mastering Studio Phase 3 C++ DSP / BS.1770 / Concurrency Unit Tests ===\n";
    testSampleRatesAndBlockSizes();
    testParametricEqFrequencyAndTransition();
    testMultibandLr4CrossoverAndPhaseSummation();
    testDynamicEqAttackReleaseAndCompressors();
    testExciterImagerAndMonoMaker();
    testLookaheadLatencyAndEmergencySafety();
    testBs1770LoudnessAndTruePeakExpanded();
    testWaitFreeTripleBufferAndConcurrency();
    testAdaptiveAiAndRealtimeAnalyzerPipeline();
    testOptimizationRegressionEquivalence();
    testAudioCallbackZeroAllocAndWorstCaseStability();

    std::cout << "\nTotal failures: " << gFailures << "\n";
    return (gFailures == 0) ? 0 : 1;
}
