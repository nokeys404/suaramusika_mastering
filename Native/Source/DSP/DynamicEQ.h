#pragma once
#include "DspUtils.h"
#include <array>

namespace ai_master {

struct DynamicEqBandParams {
    bool enabled = true;
    float freqHz = 240.0f;
    float q = 2.2f;
    float thresholdDb = -22.0f;
    float rangeDb = -3.0f; // Max attenuation (-12 to 0)
    float attackMs = 12.0f;
    float releaseMs = 140.0f;
};

struct DynamicEQParams {
    bool enabled = true;
    DynamicEqBandParams lowMid{ true, 235.0f, 2.2f, -22.0f, -2.5f, 12.0f, 140.0f };
    DynamicEqBandParams highMid{ true, 3800.0f, 2.5f, -20.0f, -2.5f, 6.0f, 100.0f };
};

struct DynamicEqBandCoeffs {
    static constexpr int kLutSize = 17;
    bool enabled = true;
    float thresholdDb = -22.0f;
    float rangeDb = -2.5f;
    EnvelopeCoeffs envCoeffs{};
    BiquadCoeffs sidechainCoeffs{};
    // Precomputed peaking filter LUT from 0 dB (index 0) to rangeDb (index 16)
    std::array<BiquadCoeffs, kLutSize> gainLut{};
};

struct DynamicEQCoeffs {
    bool enabled = true;
    std::array<DynamicEqBandCoeffs, 2> bands{};
};

class DynamicEQ {
public:
    // Control-thread only: computes sidechain bandpass, attack/release coeffs, and 17-entry dynamic EQ LUT
    static DynamicEQCoeffs prepareCoeffs(const DynamicEQParams& p, double sampleRate) noexcept {
        DynamicEQCoeffs out;
        out.enabled = p.enabled;
        const DynamicEqBandParams* src[2] = { &p.lowMid, &p.highMid };

        for (int b = 0; b < 2; ++b) {
            auto& dst = out.bands[b];
            dst.enabled = src[b]->enabled;
            dst.thresholdDb = src[b]->thresholdDb;
            dst.rangeDb = std::clamp(src[b]->rangeDb, -12.0f, 0.0f);
            dst.envCoeffs = EnvelopeCoeffs::calculate(sampleRate, src[b]->attackMs, src[b]->releaseMs);
            dst.sidechainCoeffs = BiquadCoeffs::calculate(
                BiquadType::BandPass, sampleRate, src[b]->freqHz, src[b]->q, 0.0f);

            dst.gainLut[0] = BiquadCoeffs::makeIdentity();
            for (int k = 1; k < DynamicEqBandCoeffs::kLutSize; ++k) {
                const float frac = static_cast<float>(k) / static_cast<float>(DynamicEqBandCoeffs::kLutSize - 1);
                const float cutDb = dst.rangeDb * frac;
                dst.gainLut[k] = (std::abs(cutDb) < 0.02f)
                    ? BiquadCoeffs::makeIdentity()
                    : BiquadCoeffs::calculate(BiquadType::Peaking, sampleRate, src[b]->freqHz, src[b]->q, cutDb);
            }
        }
        return out;
    }

    void prepare(double sampleRate) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        reset();
        smoothCutNorm_[0].prepare(sampleRate_, 0.01f);
        smoothCutNorm_[1].prepare(sampleRate_, 0.01f);
        smoothCutNorm_[0].reset(0.0f);
        smoothCutNorm_[1].reset(0.0f);
        applyPreparedCoeffs(prepareCoeffs(params_, sampleRate_));
    }

    void reset() noexcept {
        for (int i = 0; i < 2; ++i) {
            sidechain_[i].reset();
            dynamicPeak_[i].reset();
            env_[i].reset();
            lastGrDb_[i] = 0.0f;
            smoothCutNorm_[i].reset(0.0f);
        }
    }

    void setParameters(const DynamicEQParams& p) noexcept {
        params_ = p;
        applyPreparedCoeffs(prepareCoeffs(p, sampleRate_));
    }

    // Real-time audio thread safe: zero trig/exp/pow calls
    void applyPreparedCoeffs(const DynamicEQCoeffs& c) noexcept {
        coeffs_ = c;
        for (int b = 0; b < 2; ++b) {
            sidechain_[b].coeffs = c.bands[b].sidechainCoeffs;
            env_[b].applyCoeffs(c.bands[b].envCoeffs);
        }
    }

    // Audio thread processing: zero transcendental calls, pure LUT interpolation
    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !coeffs_.enabled) {
            lastGrDb_[0] = lastGrDb_[1] = 0.0f;
            return;
        }

        float minGr[2] = { 0.0f, 0.0f };

        for (int i = 0; i < numSamples; ++i) {
            float L = chL[i];
            float R = chR ? chR[i] : L;

            for (int b = 0; b < 2; ++b) {
                const auto& band = coeffs_.bands[b];
                if (!band.enabled || band.rangeDb >= -0.05f) {
                    smoothCutNorm_[b].setTarget(0.0f);
                    smoothCutNorm_[b].next();
                    continue;
                }

                float scL = L, scR = R;
                sidechain_[b].processSample(scL, scR);
                const float lvl = env_[b].process(scL, scR);
                const float lvlDb = gainToDb(lvl);

                float targetNorm = 0.0f;
                if (lvlDb > band.thresholdDb) {
                    targetNorm = std::min(1.0f, (lvlDb - band.thresholdDb) / 12.0f);
                }
                smoothCutNorm_[b].setTarget(targetNorm);
                const float norm = std::clamp(smoothCutNorm_[b].next(), 0.0f, 1.0f);
                const float cutDb = band.rangeDb * norm;
                if (cutDb < minGr[b]) minGr[b] = cutDb;

                // Interpolate between adjacent precomputed LUT biquads (zero sin/cos/pow!)
                const float fIdx = norm * static_cast<float>(DynamicEqBandCoeffs::kLutSize - 1);
                const int idx0 = std::clamp(static_cast<int>(fIdx), 0, DynamicEqBandCoeffs::kLutSize - 2);
                const float frac = fIdx - static_cast<float>(idx0);
                const auto& c0 = band.gainLut[idx0];
                const auto& c1 = band.gainLut[idx0 + 1];

                dynamicPeak_[b].coeffs = {
                    c0.b0 + (c1.b0 - c0.b0) * frac,
                    c0.b1 + (c1.b1 - c0.b1) * frac,
                    c0.b2 + (c1.b2 - c0.b2) * frac,
                    c0.a1 + (c1.a1 - c0.a1) * frac,
                    c0.a2 + (c1.a2 - c0.a2) * frac
                };
                dynamicPeak_[b].processSample(L, R);
            }

            chL[i] = L;
            if (chR) chR[i] = R;
        }

        lastGrDb_[0] = minGr[0];
        lastGrDb_[1] = minGr[1];
    }

    float getLowMidGrDb() const noexcept { return lastGrDb_[0]; }
    float getHighMidGrDb() const noexcept { return lastGrDb_[1]; }

private:
    double sampleRate_ = 48000.0;
    DynamicEQParams params_;
    DynamicEQCoeffs coeffs_;
    std::array<StereoBiquad, 2> sidechain_{}, dynamicPeak_{};
    std::array<StereoEnvelope, 2> env_{};
    std::array<SmoothParam, 2> smoothCutNorm_{};
    std::array<float, 2> lastGrDb_{ 0.0f, 0.0f };
};

} // namespace ai_master
