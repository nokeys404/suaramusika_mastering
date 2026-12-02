#pragma once
#include "DspUtils.h"

namespace ai_master {

struct BroadbandCompressorParams {
    bool enabled = true;
    float thresholdDb = -19.0f;
    float ratio = 1.8f;
    float attackMs = 12.0f;
    float releaseMs = 140.0f;
    float kneeDb = 3.5f;
    float makeupDb = 0.6f;
};

struct BroadbandCoeffs {
    bool enabled = true;
    float thresholdDb = -19.0f;
    float ratio = 1.8f;
    float kneeDb = 3.5f;
    float makeupGain = 1.0f;
    EnvelopeCoeffs envCoeffs{};
};

class BroadbandCompressor {
public:
    static BroadbandCoeffs prepareCoeffs(const BroadbandCompressorParams& p, double sampleRate) noexcept {
        return {
            p.enabled,
            p.thresholdDb,
            p.ratio,
            p.kneeDb,
            dbToGain(p.makeupDb),
            EnvelopeCoeffs::calculate(sampleRate, p.attackMs, p.releaseMs)
        };
    }

    void prepare(double sampleRate) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        env_.reset();
        smoothMakeup_.prepare(sampleRate_, 0.02f);
        const auto c = prepareCoeffs(params_, sampleRate_);
        applyPreparedCoeffs(c);
        smoothMakeup_.reset(c.makeupGain);
        lastGrDb_ = 0.0f;
    }

    void reset() noexcept {
        env_.reset();
        lastGrDb_ = 0.0f;
    }

    void setParameters(const BroadbandCompressorParams& p) noexcept {
        params_ = p;
        applyPreparedCoeffs(prepareCoeffs(p, sampleRate_));
    }

    void applyPreparedCoeffs(const BroadbandCoeffs& c) noexcept {
        coeffs_ = c;
        env_.applyCoeffs(c.envCoeffs);
        smoothMakeup_.setTarget(c.makeupGain);
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !coeffs_.enabled) {
            lastGrDb_ = 0.0f;
            return;
        }

        float minGr = 0.0f;
        for (int i = 0; i < numSamples; ++i) {
            const float L = chL[i];
            const float R = chR ? chR[i] : L;
            const float det = env_.process(L, R);
            const float grDb = computeSoftKneeGainReductionDb(
                gainToDb(det), coeffs_.thresholdDb, coeffs_.ratio, coeffs_.kneeDb);
            if (grDb < minGr) minGr = grDb;

            const float g = ((grDb < -1e-5f) ? dbToGain(grDb) : 1.0f) * smoothMakeup_.next();
            chL[i] = L * g;
            if (chR) chR[i] = R * g;
        }
        lastGrDb_ = minGr;
    }

    float getGrDb() const noexcept { return lastGrDb_; }

private:
    double sampleRate_ = 48000.0;
    BroadbandCompressorParams params_;
    BroadbandCoeffs coeffs_;
    StereoEnvelope env_;
    SmoothParam smoothMakeup_;
    float lastGrDb_ = 0.0f;
};

} // namespace ai_master
