#pragma once
#include "DspUtils.h"

namespace ai_master {

struct GlueCompressorParams {
    bool enabled = true;
    float thresholdDb = -16.0f;
    float ratio = 2.0f;
    float attackMs = 30.0f;
    float releaseMs = 200.0f;
    float makeupDb = 0.5f;
    float mix = 0.85f; // 0..1 parallel wet/dry
};

struct GlueCoeffs {
    bool enabled = true;
    float thresholdDb = -16.0f;
    float ratio = 2.0f;
    float makeupGain = 1.0f;
    float mix = 0.85f;
    EnvelopeCoeffs envCoeffs{};
};

class GlueCompressor {
public:
    static GlueCoeffs prepareCoeffs(const GlueCompressorParams& p, double sampleRate) noexcept {
        return {
            p.enabled,
            p.thresholdDb,
            p.ratio,
            dbToGain(p.makeupDb),
            std::clamp(p.mix, 0.0f, 1.0f),
            EnvelopeCoeffs::calculate(sampleRate, p.attackMs, p.releaseMs)
        };
    }

    void prepare(double sampleRate) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        env_.reset();
        smoothMakeup_.prepare(sampleRate_, 0.02f);
        smoothMix_.prepare(sampleRate_, 0.02f);
        const auto c = prepareCoeffs(params_, sampleRate_);
        applyPreparedCoeffs(c);
        smoothMakeup_.reset(c.makeupGain);
        smoothMix_.reset(c.mix);
        lastGrDb_ = 0.0f;
    }

    void reset() noexcept {
        env_.reset();
        lastGrDb_ = 0.0f;
    }

    void setParameters(const GlueCompressorParams& p) noexcept {
        params_ = p;
        applyPreparedCoeffs(prepareCoeffs(p, sampleRate_));
    }

    void applyPreparedCoeffs(const GlueCoeffs& c) noexcept {
        coeffs_ = c;
        env_.applyCoeffs(c.envCoeffs);
        smoothMakeup_.setTarget(c.makeupGain);
        smoothMix_.setTarget(c.mix);
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !coeffs_.enabled) {
            lastGrDb_ = 0.0f;
            return;
        }

        float minGr = 0.0f;
        for (int i = 0; i < numSamples; ++i) {
            const float dryL = chL[i];
            const float dryR = chR ? chR[i] : dryL;

            const float det = env_.process(dryL, dryR);
            const float grDb = computeSoftKneeGainReductionDb(
                gainToDb(det), coeffs_.thresholdDb, coeffs_.ratio, 4.0f);
            if (grDb < minGr) minGr = grDb;

            const float compGain = ((grDb < -1e-5f) ? dbToGain(grDb) : 1.0f) * smoothMakeup_.next();
            const float wetL = dryL * compGain;
            const float wetR = dryR * compGain;
            const float mix = smoothMix_.next();

            chL[i] = dryL * (1.0f - mix) + wetL * mix;
            if (chR) chR[i] = dryR * (1.0f - mix) + wetR * mix;
        }
        lastGrDb_ = minGr;
    }

    float getGrDb() const noexcept { return lastGrDb_; }

private:
    double sampleRate_ = 48000.0;
    GlueCompressorParams params_;
    GlueCoeffs coeffs_;
    StereoEnvelope env_;
    SmoothParam smoothMakeup_;
    SmoothParam smoothMix_;
    float lastGrDb_ = 0.0f;
};

} // namespace ai_master
