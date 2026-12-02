#pragma once
#include "DspUtils.h"
#include <array>

namespace ai_master {

struct MultibandBandParams {
    float thresholdDb = -20.0f;
    float ratio = 2.2f;
    float attackMs = 12.0f;
    float releaseMs = 140.0f;
    float makeupDb = 0.5f;
};

struct MultibandCompressorParams {
    bool enabled = true;
    float lowCrossHz = 135.0f;
    float highCrossHz = 2800.0f;
    MultibandBandParams low{ -20.0f, 2.2f, 18.0f, 160.0f, 0.5f };
    MultibandBandParams mid{ -18.0f, 1.9f, 10.0f, 120.0f, 0.4f };
    MultibandBandParams high{ -21.0f, 2.0f, 4.0f, 80.0f, 0.4f };
};

struct MultibandCoeffs {
    bool enabled = true;
    BiquadCoeffs cLp1{}, cHp1{}, cLp2{}, cHp2{};
    std::array<EnvelopeCoeffs, 3> envCoeffs{};
    std::array<float, 3> thresholdDb{ -20.0f, -18.0f, -21.0f };
    std::array<float, 3> ratio{ 2.2f, 1.9f, 2.0f };
    std::array<float, 3> makeupGain{ 1.0f, 1.0f, 1.0f };
};

class MultibandCompressor {
public:
    static MultibandCoeffs prepareCoeffs(const MultibandCompressorParams& p, double sampleRate) noexcept {
        MultibandCoeffs out;
        out.enabled = p.enabled;
        constexpr float kBwQ = 0.70710678f;
        const float lowF = std::clamp(p.lowCrossHz, 40.0f, 500.0f);
        const float highF = std::clamp(p.highCrossHz, 800.0f, 10000.0f);

        out.cLp1 = BiquadCoeffs::calculate(BiquadType::LowPass, sampleRate, lowF, kBwQ, 0.0f);
        out.cHp1 = BiquadCoeffs::calculate(BiquadType::HighPass, sampleRate, lowF, kBwQ, 0.0f);
        out.cLp2 = BiquadCoeffs::calculate(BiquadType::LowPass, sampleRate, highF, kBwQ, 0.0f);
        out.cHp2 = BiquadCoeffs::calculate(BiquadType::HighPass, sampleRate, highF, kBwQ, 0.0f);

        const MultibandBandParams* b[3] = { &p.low, &p.mid, &p.high };
        for (int i = 0; i < 3; ++i) {
            out.envCoeffs[i] = EnvelopeCoeffs::calculate(sampleRate, b[i]->attackMs, b[i]->releaseMs);
            out.thresholdDb[i] = b[i]->thresholdDb;
            out.ratio[i] = b[i]->ratio;
            out.makeupGain[i] = dbToGain(b[i]->makeupDb);
        }
        return out;
    }

    void prepare(double sampleRate) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        reset();
        for (int i = 0; i < 3; ++i) smoothMakeup_[i].prepare(sampleRate_, 0.02f);
        const auto c = prepareCoeffs(params_, sampleRate_);
        applyPreparedCoeffs(c);
        for (int i = 0; i < 3; ++i) smoothMakeup_[i].reset(c.makeupGain[i]);
    }

    void reset() noexcept {
        lp1A_.reset(); lp1B_.reset(); hp1A_.reset(); hp1B_.reset();
        lp2A_.reset(); lp2B_.reset(); hp2A_.reset(); hp2B_.reset();
        for (int i = 0; i < 3; ++i) {
            env_[i].reset();
            lastGrDb_[i] = 0.0f;
        }
    }

    void setParameters(const MultibandCompressorParams& p) noexcept {
        params_ = p;
        applyPreparedCoeffs(prepareCoeffs(p, sampleRate_));
    }

    // Real-time audio thread safe: zero trig/exp/pow calls
    void applyPreparedCoeffs(const MultibandCoeffs& c) noexcept {
        coeffs_ = c;
        lp1A_.coeffs = lp1B_.coeffs = c.cLp1;
        hp1A_.coeffs = hp1B_.coeffs = c.cHp1;
        lp2A_.coeffs = lp2B_.coeffs = c.cLp2;
        hp2A_.coeffs = hp2B_.coeffs = c.cHp2;

        for (int i = 0; i < 3; ++i) {
            env_[i].applyCoeffs(c.envCoeffs[i]);
            smoothMakeup_[i].setTarget(c.makeupGain[i]);
        }
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !coeffs_.enabled) {
            lastGrDb_ = { 0.0f, 0.0f, 0.0f };
            return;
        }

        std::array<float, 3> minGr{ 0.0f, 0.0f, 0.0f };

        for (int i = 0; i < numSamples; ++i) {
            const float inL = chL[i];
            const float inR = chR ? chR[i] : inL;

            float lowL = inL, lowR = inR;
            lp1A_.processSample(lowL, lowR);
            lp1B_.processSample(lowL, lowR);

            float restL = inL, restR = inR;
            hp1A_.processSample(restL, restR);
            hp1B_.processSample(restL, restR);

            float midL = restL, midR = restR;
            lp2A_.processSample(midL, midR);
            lp2B_.processSample(midL, midR);

            float highL = restL, highR = restR;
            hp2A_.processSample(highL, highR);
            hp2B_.processSample(highL, highR);

            float* bandL[3] = { &lowL, &midL, &highL };
            float* bandR[3] = { &lowR, &midR, &highR };

            for (int k = 0; k < 3; ++k) {
                const float det = env_[k].process(*bandL[k], *bandR[k]);
                const float grDb = computeSoftKneeGainReductionDb(
                    gainToDb(det), coeffs_.thresholdDb[k], coeffs_.ratio[k], 2.5f);
                if (grDb < minGr[k]) minGr[k] = grDb;
                const float gain = ((grDb < -1e-5f) ? dbToGain(grDb) : 1.0f) * smoothMakeup_[k].next();
                *bandL[k] *= gain;
                *bandR[k] *= gain;
            }

            chL[i] = lowL + midL + highL;
            if (chR) chR[i] = lowR + midR + highR;
        }

        lastGrDb_ = minGr;
    }

    float getLowGrDb() const noexcept { return lastGrDb_[0]; }
    float getMidGrDb() const noexcept { return lastGrDb_[1]; }
    float getHighGrDb() const noexcept { return lastGrDb_[2]; }

private:
    double sampleRate_ = 48000.0;
    MultibandCompressorParams params_;
    MultibandCoeffs coeffs_;
    StereoBiquad lp1A_, lp1B_, hp1A_, hp1B_;
    StereoBiquad lp2A_, lp2B_, hp2A_, hp2B_;
    std::array<StereoEnvelope, 3> env_{};
    std::array<SmoothParam, 3> smoothMakeup_{};
    std::array<float, 3> lastGrDb_{ 0.0f, 0.0f, 0.0f };
};

} // namespace ai_master
