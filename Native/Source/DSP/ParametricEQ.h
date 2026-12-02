#pragma once
#include "DspUtils.h"
#include <array>
#include <cstring>

namespace ai_master {

struct EqBandSettings {
    bool enabled = true;
    BiquadType type = BiquadType::Peaking;
    float freqHz = 1000.0f;
    float gainDb = 0.0f;
    float q = 1.0f;
};

struct ParametricEQParams {
    bool enabled = true;
    std::array<EqBandSettings, 7> bands{{
        { true, BiquadType::HighPass,  28.0f,    0.0f, 0.7f },
        { true, BiquadType::Peaking,   85.0f,    0.5f, 1.0f },
        { true, BiquadType::Peaking,   240.0f,  -0.8f, 1.4f },
        { true, BiquadType::Peaking,   850.0f,   0.0f, 1.0f },
        { true, BiquadType::Peaking,   2600.0f,  0.6f, 1.1f },
        { true, BiquadType::Peaking,   6400.0f,  0.5f, 1.2f },
        { true, BiquadType::HighShelf, 12000.0f, 0.8f, 0.7f }
    }};
};

struct ParametricEQCoeffs {
    bool enabled = true;
    std::array<bool, 7> bandEnabled{ true, true, true, true, true, true, true };
    std::array<BiquadCoeffs, 7> coeffs{};
};

class ParametricEQ {
public:
    static constexpr int kCrossfadeSamples = 512; // ~10.7 ms @ 48 kHz

    // Control-thread only: computes all 7 biquad coefficient sets off the audio thread
    static ParametricEQCoeffs prepareCoeffs(const ParametricEQParams& p, double sampleRate) noexcept {
        ParametricEQCoeffs out;
        out.enabled = p.enabled;
        for (size_t i = 0; i < 7; ++i) {
            const auto& b = p.bands[i];
            out.bandEnabled[i] = b.enabled;
            if (!p.enabled || !b.enabled) {
                out.coeffs[i] = BiquadCoeffs::makeIdentity();
            } else {
                out.coeffs[i] = BiquadCoeffs::calculate(
                    b.type,
                    sampleRate,
                    std::clamp(b.freqHz, 18.0f, 20000.0f),
                    std::clamp(b.q, 0.2f, 10.0f),
                    std::clamp(b.gainDb, -15.0f, 15.0f)
                );
            }
        }
        return out;
    }

    void prepare(double sampleRate) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        reset();
        const auto c = prepareCoeffs(params_, sampleRate_);
        applyPreparedCoeffsImmediate(c);
    }

    void reset() noexcept {
        for (size_t i = 0; i < 7; ++i) {
            filterActive_[i].reset();
            filterTarget_[i].reset();
            fadePos_[i] = kCrossfadeSamples;
        }
    }

    // Convenience helper for single-threaded unit tests
    void setParameters(const ParametricEQParams& p) noexcept {
        params_ = p;
        applyPreparedCoeffs(prepareCoeffs(p, sampleRate_));
    }

    void applyImmediate(const ParametricEQParams& p) noexcept {
        params_ = p;
        applyPreparedCoeffsImmediate(prepareCoeffs(p, sampleRate_));
    }

    // Real-time audio thread safe: zero trig, zero allocation; smooth output crossfade when coefficients change
    void applyPreparedCoeffs(const ParametricEQCoeffs& c) noexcept {
        activeCoeffs_.enabled = c.enabled;
        for (size_t i = 0; i < 7; ++i) {
            activeCoeffs_.bandEnabled[i] = c.bandEnabled[i];
            const BiquadCoeffs& nextC = c.coeffs[i];
            const BiquadCoeffs& curTarget = filterTarget_[i].coeffs;
            if (!coeffsNearEqual(nextC, curTarget)) {
                // If already mid-fade, promote target state to active before starting next smooth ramp
                if (fadePos_[i] < kCrossfadeSamples) {
                    filterActive_[i] = filterTarget_[i];
                }
                filterTarget_[i] = filterActive_[i];
                filterTarget_[i].coeffs = nextC;
                activeCoeffs_.coeffs[i] = nextC;
                fadePos_[i] = 0;
            }
        }
    }

    void applyPreparedCoeffsImmediate(const ParametricEQCoeffs& c) noexcept {
        activeCoeffs_ = c;
        for (size_t i = 0; i < 7; ++i) {
            filterActive_[i].coeffs = c.coeffs[i];
            filterTarget_[i].coeffs = c.coeffs[i];
            fadePos_[i] = kCrossfadeSamples;
        }
    }

    // Audio thread processing: purely POD biquad MACs + linear crossfade (zero trig, zero heap ops)
    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !activeCoeffs_.enabled) return;

        constexpr float kInvFade = 1.0f / static_cast<float>(kCrossfadeSamples);

        for (int n = 0; n < numSamples; ++n) {
            float L = chL[n];
            float R = chR ? chR[n] : L;

            for (size_t i = 0; i < 7; ++i) {
                if (!activeCoeffs_.bandEnabled[i] && fadePos_[i] >= kCrossfadeSamples) {
                    continue;
                }

                if (fadePos_[i] < kCrossfadeSamples) {
                    float aL = L, aR = R;
                    float bL = L, bR = R;
                    filterActive_[i].processSample(aL, aR);
                    filterTarget_[i].processSample(bL, bR);

                    const float t = static_cast<float>(fadePos_[i]) * kInvFade;
                    L = aL * (1.0f - t) + bL * t;
                    R = aR * (1.0f - t) + bR * t;

                    ++fadePos_[i];
                    if (fadePos_[i] >= kCrossfadeSamples) {
                        filterActive_[i] = filterTarget_[i];
                    }
                } else {
                    filterActive_[i].processSample(L, R);
                }
            }

            chL[n] = L;
            if (chR) chR[n] = R;
        }
    }

private:
    static bool coeffsNearEqual(const BiquadCoeffs& a, const BiquadCoeffs& b) noexcept {
        return std::abs(a.b0 - b.b0) < 1e-6f &&
               std::abs(a.b1 - b.b1) < 1e-6f &&
               std::abs(a.b2 - b.b2) < 1e-6f &&
               std::abs(a.a1 - b.a1) < 1e-6f &&
               std::abs(a.a2 - b.a2) < 1e-6f;
    }

    double sampleRate_ = 48000.0;
    ParametricEQParams params_;
    ParametricEQCoeffs activeCoeffs_;
    std::array<StereoBiquad, 7> filterActive_{};
    std::array<StereoBiquad, 7> filterTarget_{};
    std::array<int, 7> fadePos_{ kCrossfadeSamples, kCrossfadeSamples, kCrossfadeSamples, kCrossfadeSamples,
                                 kCrossfadeSamples, kCrossfadeSamples, kCrossfadeSamples };
};

} // namespace ai_master
