#pragma once
#include "LoudnessMeter.h"
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstring>

#ifdef AI_MASTER_HAS_JUCE
#include <juce_core/juce_core.h>
#include <juce_dsp/juce_dsp.h>
#endif

namespace ai_master {

// Fixed-capacity telemetry published from the background Analysis Thread for UI & AI Thread.
struct AnalysisSnapshot {
    LoudnessSnapshot loudness;
    std::array<float, 64> spectrumDb{}; // 64 log-spaced bands from 20 Hz to 20 kHz
    float lowEnergyDb = -70.0f;         // 20 - 200 Hz
    float midEnergyDb = -70.0f;         // 200 - 4000 Hz
    float highEnergyDb = -70.0f;        // 4000 - 20000 Hz
    float presenceEnergyDb = -70.0f;    // 2000 - 5000 Hz (vocal/lead presence)
    float mudEnergyDb = -70.0f;         // 200 - 450 Hz
    float harshEnergyDb = -70.0f;       // 3000 - 6500 Hz
    float spectralTiltDb = 0.0f;        // High-vs-Low tilt
    uint64_t sequence = 0;
    bool valid = false;
};

// Lock-free Single-Producer Single-Consumer Stereo Ring Buffer.
// Audio thread calls pushFromAudioThread() (Wait-free, zero allocations, zero locks).
// Analysis thread calls popToAnalysis() and runs FFT + LoudnessMeter off the audio thread.
class LockFreeAudioFifo {
public:
    static constexpr size_t kCapacity = 32768; // ~680ms @ 48kHz stereo

    void reset() noexcept {
        writeIdx_.store(0, std::memory_order_relaxed);
        readIdx_.store(0, std::memory_order_relaxed);
    }

    // Audio-thread safe: never allocates, never blocks. Drops oldest excess cleanly if UI stalls.
    void push(const float* chL, const float* chR, int numSamples) noexcept {
        if (!chL || numSamples <= 0) return;

        size_t w = writeIdx_.load(std::memory_order_relaxed);
        const size_t r = readIdx_.load(std::memory_order_acquire);
        const size_t freeSpace = (kCapacity - 1) - ((w - r) & (kCapacity - 1));
        const size_t toWrite = std::min(static_cast<size_t>(numSamples), freeSpace);

        for (size_t i = 0; i < toWrite; ++i) {
            ringL_[w] = chL[i];
            ringR_[w] = chR ? chR[i] : chL[i];
            w = (w + 1) & (kCapacity - 1);
        }
        writeIdx_.store(w, std::memory_order_release);
    }

    size_t pop(float* dstL, float* dstR, size_t maxSamples) noexcept {
        size_t r = readIdx_.load(std::memory_order_relaxed);
        const size_t w = writeIdx_.load(std::memory_order_acquire);
        const size_t avail = (w - r) & (kCapacity - 1);
        const size_t toRead = std::min(maxSamples, avail);

        for (size_t i = 0; i < toRead; ++i) {
            dstL[i] = ringL_[r];
            dstR[i] = ringR_[r];
            r = (r + 1) & (kCapacity - 1);
        }
        readIdx_.store(r, std::memory_order_release);
        return toRead;
    }

    size_t available() const noexcept {
        const size_t w = writeIdx_.load(std::memory_order_acquire);
        const size_t r = readIdx_.load(std::memory_order_acquire);
        return (w - r) & (kCapacity - 1);
    }

private:
    std::array<float, kCapacity> ringL_{};
    std::array<float, kCapacity> ringR_{};
    alignas(64) std::atomic<size_t> writeIdx_{ 0 };
    alignas(64) std::atomic<size_t> readIdx_{ 0 };
};

// Portable Radix-2 Cooley-Tukey FFT (4096-point) so spectrum analysis works identically
// both inside JUCE and in standalone headless C++ unit/soak tests.
class SpectrumProcessor4096 {
public:
    static constexpr int kFftOrder = 12;
    static constexpr int kFftSize = 1 << kFftOrder; // 4096

    void prepare(double sampleRate) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        for (int i = 0; i < kFftSize; ++i) {
            hannWindow_[i] = 0.5f * (1.0f - std::cos(2.0f * kPi * static_cast<float>(i) / static_cast<float>(kFftSize - 1)));
        }
        reset();
    }

    void reset() noexcept {
        monoAccum_.fill(0.0f);
        accumPos_ = 0;
        smoothedMag_.fill(1e-5f);
    }

    bool pushAndCompute(const float* chL, const float* chR, int numSamples,
                        std::array<float, 64>& outBandsDb,
                        float& outLowDb, float& outMidDb, float& outHighDb,
                        float& outPresenceDb, float& outMudDb, float& outHarshDb,
                        float& outTiltDb) noexcept {
        bool updated = false;
        for (int i = 0; i < numSamples; ++i) {
            const float m = 0.5f * (chL[i] + (chR ? chR[i] : chL[i]));
            monoAccum_[accumPos_++] = m;
            if (accumPos_ >= kFftSize) {
                computeFftFrame(outBandsDb, outLowDb, outMidDb, outHighDb,
                                outPresenceDb, outMudDb, outHarshDb, outTiltDb);
                // 50% overlap hop
                std::memmove(monoAccum_.data(), monoAccum_.data() + (kFftSize / 2),
                             sizeof(float) * (kFftSize / 2));
                accumPos_ = kFftSize / 2;
                updated = true;
            }
        }
        return updated;
    }

private:
    void computeFftFrame(std::array<float, 64>& outBandsDb,
                         float& outLowDb, float& outMidDb, float& outHighDb,
                         float& outPresenceDb, float& outMudDb, float& outHarshDb,
                         float& outTiltDb) noexcept {
#ifdef AI_MASTER_HAS_JUCE
        juceFftBuffer_.fill(0.0f);
        for (int i = 0; i < kFftSize; ++i) {
            juceFftBuffer_[i] = monoAccum_[i] * hannWindow_[i];
        }
        juceFft_.performFrequencyOnlyForwardTransform(juceFftBuffer_.data());
        constexpr float invScale = 2.0f / static_cast<float>(kFftSize);
        for (int b = 0; b <= kFftSize / 2; ++b) {
            const float mag = juceFftBuffer_[b] * invScale;
            smoothedMag_[b] = 0.65f * smoothedMag_[b] + 0.35f * mag;
        }
#else
        for (int i = 0; i < kFftSize; ++i) {
            fftWork_[i] = std::complex<float>(monoAccum_[i] * hannWindow_[i], 0.0f);
        }
        // Bit-reversal permutation
        for (int i = 1, j = 0; i < kFftSize; ++i) {
            int bit = kFftSize >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(fftWork_[i], fftWork_[j]);
        }
        // Cooley-Tukey butterfly stages
        for (int len = 2; len <= kFftSize; len <<= 1) {
            const float ang = -2.0f * kPi / static_cast<float>(len);
            const std::complex<float> wlen(std::cos(ang), std::sin(ang));
            for (int i = 0; i < kFftSize; i += len) {
                std::complex<float> w(1.0f, 0.0f);
                for (int j = 0; j < len / 2; ++j) {
                    const auto u = fftWork_[i + j];
                    const auto v = fftWork_[i + j + len / 2] * w;
                    fftWork_[i + j] = u + v;
                    fftWork_[i + j + len / 2] = u - v;
                    w *= wlen;
                }
            }
        }
        constexpr float invScale = 2.0f / static_cast<float>(kFftSize);
        for (int b = 0; b <= kFftSize / 2; ++b) {
            const float mag = std::abs(fftWork_[b]) * invScale;
            smoothedMag_[b] = 0.65f * smoothedMag_[b] + 0.35f * mag;
        }
#endif

        const float binHz = static_cast<float>(sampleRate_) / static_cast<float>(kFftSize);

        // Map to 64 log-spaced visual spectrum bands (20 Hz .. 20 kHz)
        for (int k = 0; k < 64; ++k) {
            const float f0 = 20.0f * std::pow(1000.0f, static_cast<float>(k) / 64.0f);
            const float f1 = 20.0f * std::pow(1000.0f, static_cast<float>(k + 1) / 64.0f);
            const int b0 = std::clamp(static_cast<int>(std::floor(f0 / binHz)), 1, kFftSize / 2);
            const int b1 = std::clamp(static_cast<int>(std::ceil(f1 / binHz)), b0, kFftSize / 2);
            double sumSq = 0.0;
            for (int b = b0; b <= b1; ++b) {
                sumSq += static_cast<double>(smoothedMag_[b]) * smoothedMag_[b];
            }
            const float rms = static_cast<float>(std::sqrt(sumSq / static_cast<double>(b1 - b0 + 1)));
            outBandsDb[k] = gainToDb(rms, -75.0f);
        }

        auto bandEnergyDb = [&](float fLow, float fHigh) -> float {
            const int b0 = std::clamp(static_cast<int>(std::floor(fLow / binHz)), 1, kFftSize / 2);
            const int b1 = std::clamp(static_cast<int>(std::ceil(fHigh / binHz)), b0, kFftSize / 2);
            double e = 0.0;
            for (int b = b0; b <= b1; ++b) {
                e += static_cast<double>(smoothedMag_[b]) * smoothedMag_[b];
            }
            return (e > 1e-12) ? static_cast<float>(std::max(-70.0, 10.0 * std::log10(e))) : -70.0f;
        };

        outLowDb = bandEnergyDb(20.0f, 200.0f);
        outMidDb = bandEnergyDb(200.0f, 4000.0f);
        outHighDb = bandEnergyDb(4000.0f, 20000.0f);
        outPresenceDb = bandEnergyDb(2000.0f, 5000.0f);
        outMudDb = bandEnergyDb(200.0f, 450.0f);
        outHarshDb = bandEnergyDb(3000.0f, 6500.0f);
        outTiltDb = outHighDb - outLowDb;
    }

    double sampleRate_ = 48000.0;
    std::array<float, kFftSize> hannWindow_{};
    std::array<float, kFftSize> monoAccum_{};
    std::array<float, (kFftSize / 2) + 1> smoothedMag_{};
    int accumPos_ = 0;

#ifdef AI_MASTER_HAS_JUCE
    juce::dsp::FFT juceFft_{ kFftOrder };
    std::array<float, kFftSize * 2> juceFftBuffer_{};
#else
    std::array<std::complex<float>, kFftSize> fftWork_{};
#endif
};

// Lock-free double-buffered snapshot publisher + dedicated background analysis worker.
class RealtimeAnalyzer {
public:
    void prepare(double sampleRate) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        fifo_.reset();
        loudness_.prepare(sampleRate_);
        spectrum_.prepare(sampleRate_);
        working_ = AnalysisSnapshot{};
        guiTripleBuffer_.reset(AnalysisSnapshot{});
    }

    void reset() noexcept {
        fifo_.reset();
        loudness_.reset();
        spectrum_.reset();
        working_ = AnalysisSnapshot{};
        guiTripleBuffer_.reset(AnalysisSnapshot{});
    }

    // Real-time audio thread entry point: wait-free, allocation-free, fast copy.
    void pushFromAudioThread(const float* chL, const float* chR, int numSamples) noexcept {
        fifo_.push(chL, chR, numSamples);
    }

    // Drains lock-free FIFO on background worker thread and publishes new snapshot to GUI triple buffer.
    bool processPendingAnalysis() noexcept {
        bool processedAny = false;
        while (fifo_.available() > 0) {
            const size_t n = fifo_.pop(scratchL_.data(), scratchR_.data(), scratchL_.size());
            if (n == 0) break;
            processedAny = true;

            loudness_.processBlock(scratchL_.data(), scratchR_.data(), static_cast<int>(n));
            spectrum_.pushAndCompute(
                scratchL_.data(), scratchR_.data(), static_cast<int>(n),
                working_.spectrumDb,
                working_.lowEnergyDb, working_.midEnergyDb, working_.highEnergyDb,
                working_.presenceEnergyDb, working_.mudEnergyDb, working_.harshEnergyDb,
                working_.spectralTiltDb
            );
            working_.loudness = loudness_.getSnapshot();
            working_.valid = true;
            ++working_.sequence;
        }

        if (processedAny) {
            guiTripleBuffer_.write(working_);
        }
        return processedAny;
    }

    // Background worker thread only (same thread that runs processPendingAnalysis)
    const AnalysisSnapshot& getWorkingSnapshot() const noexcept {
        return working_;
    }

    // Single GUI reader (wait-free triple buffer swap)
    AnalysisSnapshot getLatestSnapshot() const noexcept {
        return guiTripleBuffer_.read();
    }

private:
    double sampleRate_ = 48000.0;
    LockFreeAudioFifo fifo_;
    LoudnessMeter loudness_;
    SpectrumProcessor4096 spectrum_;

    std::array<float, 1024> scratchL_{};
    std::array<float, 1024> scratchR_{};
    AnalysisSnapshot working_{};
    mutable WaitFreeTripleBuffer<AnalysisSnapshot> guiTripleBuffer_;
};

} // namespace ai_master
