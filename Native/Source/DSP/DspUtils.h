#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
#include <xmmintrin.h>
#if defined(__SSE3__) || defined(_M_X64) || defined(_MSC_VER)
#include <pmmintrin.h>
#define AI_MASTER_HAS_DAZ 1
#endif
#define AI_MASTER_HAS_FTZ 1
#endif

namespace ai_master {

// Portable FTZ/DAZ RAII guard (mirrors juce::ScopedNoDenormals for standalone & headless audio threads)
class ScopedNoDenormals {
public:
    ScopedNoDenormals() noexcept {
#ifdef AI_MASTER_HAS_FTZ
        prevFtz_ = _MM_GET_FLUSH_ZERO_MODE();
        _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
#endif
#ifdef AI_MASTER_HAS_DAZ
        prevDaz_ = _MM_GET_DENORMALS_ZERO_MODE();
        _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
#endif
    }

    ~ScopedNoDenormals() noexcept {
#ifdef AI_MASTER_HAS_FTZ
        _MM_SET_FLUSH_ZERO_MODE(prevFtz_);
#endif
#ifdef AI_MASTER_HAS_DAZ
        _MM_SET_DENORMALS_ZERO_MODE(prevDaz_);
#endif
    }

    ScopedNoDenormals(const ScopedNoDenormals&) = delete;
    ScopedNoDenormals& operator=(const ScopedNoDenormals&) = delete;

private:
#ifdef AI_MASTER_HAS_FTZ
    unsigned int prevFtz_ = 0;
#endif
#ifdef AI_MASTER_HAS_DAZ
    unsigned int prevDaz_ = 0;
#endif
};

constexpr float kPi = 3.14159265358979323846f;

inline float dbToGain(float db) noexcept {
    return std::pow(10.0f, db * 0.05f);
}

inline float gainToDb(float lin, float floorDb = -70.0f) noexcept {
    if (lin <= 1e-7f) return floorDb;
    return std::max(floorDb, 20.0f * std::log10(lin));
}

inline float sanitizeSample(float x) noexcept {
    if (!std::isfinite(x)) return 0.0f;
    return (std::abs(x) < 1e-25f) ? 0.0f : x;
}

// ============================================================================
// Zero-allocation POD Biquad Filter (safe for audio thread, no heap objects)
// ============================================================================
enum class BiquadType : int {
    HighPass = 0,
    LowShelf = 1,
    Peaking = 2,
    HighShelf = 3,
    LowPass = 4,
    BandPass = 5
};

struct BiquadCoeffs {
    float b0 = 1.0f;
    float b1 = 0.0f;
    float b2 = 0.0f;
    float a1 = 0.0f;
    float a2 = 0.0f;

    static BiquadCoeffs makeIdentity() noexcept {
        return { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    }

    static BiquadCoeffs calculate(BiquadType type, double sampleRate, float freqHz, float q, float gainDb) noexcept {
        const double sr = std::max(8000.0, sampleRate);
        const double clampedFreq = std::clamp(static_cast<double>(freqHz), 15.0, sr * 0.45);
        const double safeQ = std::max(0.1, static_cast<double>(q));
        const double w0 = 2.0 * 3.14159265358979323846 * clampedFreq / sr;
        const double cosw0 = std::cos(w0);
        const double sinw0 = std::sin(w0);
        const double alpha = sinw0 / (2.0 * safeQ);
        const double A = std::pow(10.0, static_cast<double>(gainDb) / 40.0);

        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a0 = 1.0, a1 = 0.0, a2 = 0.0;
        switch (type) {
            case BiquadType::LowPass:
                b0 = (1.0 - cosw0) * 0.5; b1 = 1.0 - cosw0; b2 = (1.0 - cosw0) * 0.5;
                a0 = 1.0 + alpha; a1 = -2.0 * cosw0; a2 = 1.0 - alpha;
                break;
            case BiquadType::HighPass:
                b0 = (1.0 + cosw0) * 0.5; b1 = -(1.0 + cosw0); b2 = (1.0 + cosw0) * 0.5;
                a0 = 1.0 + alpha; a1 = -2.0 * cosw0; a2 = 1.0 - alpha;
                break;
            case BiquadType::BandPass:
                b0 = alpha; b1 = 0.0; b2 = -alpha;
                a0 = 1.0 + alpha; a1 = -2.0 * cosw0; a2 = 1.0 - alpha;
                break;
            case BiquadType::Peaking:
                b0 = 1.0 + alpha * A; b1 = -2.0 * cosw0; b2 = 1.0 - alpha * A;
                a0 = 1.0 + alpha / A; a1 = -2.0 * cosw0; a2 = 1.0 - alpha / A;
                break;
            case BiquadType::LowShelf: {
                const double sqA = std::sqrt(A);
                b0 = A * ((A + 1.0) - (A - 1.0) * cosw0 + 2.0 * sqA * alpha);
                b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cosw0);
                b2 = A * ((A + 1.0) - (A - 1.0) * cosw0 - 2.0 * sqA * alpha);
                a0 = (A + 1.0) + (A - 1.0) * cosw0 + 2.0 * sqA * alpha;
                a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cosw0);
                a2 = (A + 1.0) + (A - 1.0) * cosw0 - 2.0 * sqA * alpha;
                break;
            }
            case BiquadType::HighShelf: {
                const double sqA = std::sqrt(A);
                b0 = A * ((A + 1.0) + (A - 1.0) * cosw0 + 2.0 * sqA * alpha);
                b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cosw0);
                b2 = A * ((A + 1.0) + (A - 1.0) * cosw0 - 2.0 * sqA * alpha);
                a0 = (A + 1.0) - (A - 1.0) * cosw0 + 2.0 * sqA * alpha;
                a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cosw0);
                a2 = (A + 1.0) - (A - 1.0) * cosw0 - 2.0 * sqA * alpha;
                break;
            }
        }

        const double invA0 = 1.0 / a0;
        return {
            static_cast<float>(b0 * invA0),
            static_cast<float>(b1 * invA0),
            static_cast<float>(b2 * invA0),
            static_cast<float>(a1 * invA0),
            static_cast<float>(a2 * invA0)
        };
    }
};

struct StereoBiquad {
    BiquadCoeffs coeffs = BiquadCoeffs::makeIdentity();
    float x1L = 0.0f, x2L = 0.0f, y1L = 0.0f, y2L = 0.0f;
    float x1R = 0.0f, x2R = 0.0f, y1R = 0.0f, y2R = 0.0f;

    void reset() noexcept {
        x1L = x2L = y1L = y2L = 0.0f;
        x1R = x2R = y1R = y2R = 0.0f;
    }

    inline void processSample(float& L, float& R) noexcept {
        const float outL = coeffs.b0 * L + coeffs.b1 * x1L + coeffs.b2 * x2L - coeffs.a1 * y1L - coeffs.a2 * y2L;
        x2L = x1L; x1L = L; y2L = y1L; y1L = sanitizeSample(outL);
        L = y1L;

        const float outR = coeffs.b0 * R + coeffs.b1 * x1R + coeffs.b2 * x2R - coeffs.a1 * y1R - coeffs.a2 * y2R;
        x2R = x1R; x1R = R; y2R = y1R; y1R = sanitizeSample(outR);
        R = y1R;
    }
};

// ============================================================================
// Smooth Parameter Ramp (click-free parameter changes on audio thread)
// ============================================================================
struct SmoothParam {
    float current = 0.0f;
    float target = 0.0f;
    float coeff = 0.002f;

    void prepare(double sampleRate, float smoothTimeSec = 0.02f) noexcept {
        const double samples = std::max(1.0, sampleRate * static_cast<double>(smoothTimeSec));
        coeff = static_cast<float>(1.0 - std::exp(-1.0 / samples));
    }

    void reset(float initialVal) noexcept {
        current = target = initialVal;
    }

    void setTarget(float v) noexcept {
        target = v;
    }

    inline float next() noexcept {
        current += coeff * (target - current);
        return current;
    }
};

// ============================================================================
// Stereo Envelope Follower & Soft-Knee Gain Computer
// ============================================================================
struct EnvelopeCoeffs {
    float attCoeff = 0.99f;
    float relCoeff = 0.999f;

    static EnvelopeCoeffs calculate(double sampleRate, float attackMs, float releaseMs) noexcept {
        const double sr = std::max(8000.0, sampleRate);
        return {
            static_cast<float>(std::exp(-1.0 / (sr * std::max(0.2, static_cast<double>(attackMs)) * 0.001))),
            static_cast<float>(std::exp(-1.0 / (sr * std::max(5.0, static_cast<double>(releaseMs)) * 0.001)))
        };
    }
};

struct StereoEnvelope {
    float env = 0.0f;
    float attCoeff = 0.99f;
    float relCoeff = 0.999f;

    void prepare(double sampleRate, float attackMs, float releaseMs) noexcept {
        applyCoeffs(EnvelopeCoeffs::calculate(sampleRate, attackMs, releaseMs));
    }

    void applyCoeffs(const EnvelopeCoeffs& c) noexcept {
        attCoeff = c.attCoeff;
        relCoeff = c.relCoeff;
    }

    void reset() noexcept { env = 0.0f; }

    inline float process(float L, float R) noexcept {
        const float det = std::max(std::abs(L), std::abs(R));
        const float c = (det > env) ? attCoeff : relCoeff;
        env = c * env + (1.0f - c) * det;
        if (env < 1e-25f) env = 0.0f;
        return env;
    }
};

inline float computeSoftKneeGainReductionDb(float envDb, float threshDb, float ratio, float kneeDb) noexcept {
    if (ratio <= 1.001f) return 0.0f;
    const float slope = 1.0f - 1.0f / ratio;
    if (kneeDb <= 0.01f) {
        return (envDb > threshDb) ? (threshDb - envDb) * slope : 0.0f;
    }
    const float halfKnee = kneeDb * 0.5f;
    const float over = envDb - threshDb;
    if (over <= -halfKnee) return 0.0f;
    if (over >= halfKnee) return -over * slope;
    const float x = over + halfKnee;
    return -slope * (x * x) / (2.0f * kneeDb);
}

// 4x Catmull-Rom cubic inter-sample True Peak estimator
inline float cubicTruePeak4x(float y0, float y1, float y2, float y3) noexcept {
    float m = std::max(std::abs(y1), std::abs(y2));
    for (int k = 1; k <= 3; ++k) {
        const float t = 0.25f * static_cast<float>(k);
        const float t2 = t * t;
        const float t3 = t2 * t;
        const float a0 = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
        const float a1 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float a2 = -0.5f * y0 + 0.5f * y2;
        const float a3 = y1;
        const float v = std::abs(a0 * t3 + a1 * t2 + a2 * t + a3);
        if (v > m) m = v;
    }
    return m;
}

// 4x Lanczos-3 windowed-sinc polyphase True Peak estimator (8 taps: h[0..7], center between h[3] and h[4])
inline float sincTruePeak4x(const std::array<float, 8>& h) noexcept {
    // Precomputed Lanczos-3 sinc weights for fractional offsets +0.25, +0.50, +0.75 from tap index 3
    static constexpr float kPhase1[8] = {
        -0.008515f,  0.036378f, -0.109536f,  0.892055f,
         0.264021f, -0.092004f,  0.023003f, -0.005402f
    };
    static constexpr float kPhase2[8] = {
        -0.011056f,  0.044625f, -0.138070f,  0.604501f,
         0.604501f, -0.138070f,  0.044625f, -0.011056f
    };
    static constexpr float kPhase3[8] = {
        -0.005402f,  0.023003f, -0.092004f,  0.264021f,
         0.892055f, -0.109536f,  0.036378f, -0.008515f
    };

    float m = std::max(std::abs(h[3]), std::abs(h[4]));
    float p1 = 0.0f, p2 = 0.0f, p3 = 0.0f;
    for (int i = 0; i < 8; ++i) {
        p1 += h[i] * kPhase1[i];
        p2 += h[i] * kPhase2[i];
        p3 += h[i] * kPhase3[i];
    }
    m = std::max(m, std::abs(p1));
    m = std::max(m, std::abs(p2));
    m = std::max(m, std::abs(p3));
    return m;
}

// Fixed-capacity null-terminated string buffer (POD, zero heap allocations)
template <size_t N>
struct FixedText {
    std::array<char, N> buf{};

    FixedText() noexcept { buf[0] = '\0'; }

    void set(const char* src) noexcept {
        if (!src) { buf[0] = '\0'; return; }
        size_t i = 0;
        for (; i + 1 < N && src[i] != '\0'; ++i) {
            buf[i] = src[i];
        }
        buf[i] = '\0';
    }

    const char* c_str() const noexcept { return buf.data(); }
};

// ============================================================================
// Wait-Free Single-Producer / Single-Consumer Triple Buffer
// Ownership rules:
//  - Slot 0 initially owned by reader (readerIdx_ = 0)
//  - Slot 1 initially spare in atomic state (spareIdx = 1, dirty = false)
//  - Slot 2 initially owned by writer (writerIdx_ = 2)
//  - Writer writes ONLY to slots_[writerIdx_], then atomically swaps writerIdx_
//    with spareIdx (setting kDirtyBit). Writer NEVER touches readerIdx_.
//  - Reader checks kDirtyBit; if set, atomically swaps readerIdx_ with spareIdx
//    (clearing kDirtyBit) and reads ONLY slots_[readerIdx_].
//  - Reader can safely be preempted mid-read without writer overwriting it.
// ============================================================================
template <typename T>
class WaitFreeTripleBuffer {
public:
    WaitFreeTripleBuffer() noexcept {
        reset(T{});
    }

    void reset(const T& initial) noexcept {
        slots_[0] = initial;
        slots_[1] = initial;
        slots_[2] = initial;
        readerIdx_ = 0;
        writerIdx_ = 2;
        state_.store(1u, std::memory_order_release); // spare = 1, dirty = 0
        writeCount_.store(0, std::memory_order_release);
    }

    // Called ONLY by the single producer thread
    void write(const T& value) noexcept {
        slots_[writerIdx_] = value;
        const uint8_t prev = state_.exchange(static_cast<uint8_t>(writerIdx_ | kDirtyBit), std::memory_order_acq_rel);
        writerIdx_ = prev & kIndexMask;
        writeCount_.fetch_add(1, std::memory_order_release);
    }

    // Called ONLY by the single consumer thread; returns true if a fresh snapshot was acquired
    bool tryReadLatest(T& out) noexcept {
        const uint8_t cur = state_.load(std::memory_order_acquire);
        if ((cur & kDirtyBit) != 0) {
            const uint8_t prev = state_.exchange(static_cast<uint8_t>(readerIdx_), std::memory_order_acq_rel);
            readerIdx_ = prev & kIndexMask;
            out = slots_[readerIdx_];
            return true;
        }
        return false;
    }

    // Always provides the latest committed snapshot owned by the reader
    const T& read() noexcept {
        const uint8_t cur = state_.load(std::memory_order_acquire);
        if ((cur & kDirtyBit) != 0) {
            const uint8_t prev = state_.exchange(static_cast<uint8_t>(readerIdx_), std::memory_order_acq_rel);
            readerIdx_ = prev & kIndexMask;
        }
        return slots_[readerIdx_];
    }

    uint64_t getWriteCount() const noexcept {
        return writeCount_.load(std::memory_order_acquire);
    }

private:
    static constexpr uint8_t kIndexMask = 0x03u;
    static constexpr uint8_t kDirtyBit  = 0x04u;

    std::array<T, 3> slots_{};
    alignas(64) std::atomic<uint8_t> state_{ 1u };
    alignas(64) uint8_t writerIdx_ = 2;
    std::atomic<uint64_t> writeCount_{ 0 };
    alignas(64) uint8_t readerIdx_ = 0;
};

} // namespace ai_master
