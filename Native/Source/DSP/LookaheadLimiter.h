#pragma once
#include "DspUtils.h"
#include <array>

#ifdef AI_MASTER_HAS_JUCE
#include <juce_dsp/juce_dsp.h>
#endif

namespace ai_master {

struct LookaheadLimiterParams {
    bool enabled = true;
    float ceilingDb = -1.0f;      // Target true-peak ceiling (-6 .. -0.1 dBTP)
    float driveDb = 0.0f;         // Limiter input push (0 .. 18 dB)
    float lookaheadMs = 3.0f;     // 0 .. 10 ms
    float attackMs = 1.5f;        // Fast envelope smoothing
    float releaseMs = 95.0f;      // Transparent release
    bool oversampling4x = true;
    bool emergencyLimiter = true; // Final hard true-peak safety guard at -0.3 dBFS
};

struct LookaheadLimiterCoeffs {
    bool enabled = true;
    bool oversampling4x = true;
    bool emergencyLimiter = true;
    float driveGain = 1.0f;
    float ceilingGain = 0.89125f;
    float emergencyCeil = 0.96605f;
    int delaySamples = 144;
    float attackCoeff = 0.9f;
    float releaseCoeff = 0.999f;
};

// Zero-allocation Lookahead True-Peak Limiter with Emergency Safety Brickwall.
// Ring buffer uses fixed capacity sized for up to 192 kHz * 12 ms so processBlock never allocates.
class LookaheadLimiter {
public:
    static constexpr int kMaxRingSamples = 4096;

    static LookaheadLimiterCoeffs prepareCoeffs(const LookaheadLimiterParams& p, double sampleRate) noexcept {
        const double sr = std::max(8000.0, sampleRate);
        LookaheadLimiterCoeffs out;
        out.enabled = p.enabled;
        out.oversampling4x = p.oversampling4x;
        out.emergencyLimiter = p.emergencyLimiter;
        out.driveGain = dbToGain(std::clamp(p.driveDb, 0.0f, 18.0f));
        out.ceilingGain = dbToGain(std::clamp(p.ceilingDb, -6.0f, -0.05f));
        out.emergencyCeil = dbToGain(-0.3f);

        const int desiredDelay = static_cast<int>(std::round(
            std::clamp(p.lookaheadMs, 0.0f, 10.0f) * 0.001 * sr));
        out.delaySamples = std::clamp(desiredDelay, 0, kMaxRingSamples - 16);

        out.releaseCoeff = static_cast<float>(std::exp(
            -1.0 / (sr * std::max(15.0, static_cast<double>(p.releaseMs)) * 0.001)));
        out.attackCoeff = static_cast<float>(std::exp(
            -1.0 / (sr * std::max(0.2, static_cast<double>(p.attackMs)) * 0.001)));
        return out;
    }

    void prepare(double sampleRate, int maxBlockSize = 2048) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        (void)maxBlockSize;
        smoothDrive_.prepare(sampleRate_, 0.015f);
        smoothCeiling_.prepare(sampleRate_, 0.015f);
        smoothDelaySamples_.prepare(sampleRate_, 0.03f);

#ifdef AI_MASTER_HAS_JUCE
        oversampler_.initProcessing(static_cast<size_t>(std::max(64, maxBlockSize)));
        oversampler_.reset();
#endif
        reset();
        const auto c = prepareCoeffs(params_, sampleRate_);
        applyPreparedCoeffsImmediate(c);
    }

    void reset() noexcept {
        ringL_.fill(0.0f);
        ringR_.fill(0.0f);
        writePos_ = 0;
        gainEnv_ = 1.0f;
        lastGrDb_ = 0.0f;
        emergencyTriggered_ = false;
        histL_.fill(0.0f);
        histR_.fill(0.0f);
#ifdef AI_MASTER_HAS_JUCE
        oversampler_.reset();
#endif
    }

    void setParameters(const LookaheadLimiterParams& p) noexcept {
        params_ = p;
        applyPreparedCoeffs(prepareCoeffs(p, sampleRate_));
    }

    void applyPreparedCoeffsImmediate(const LookaheadLimiterCoeffs& c) noexcept {
        coeffs_ = c;
        smoothDrive_.reset(c.driveGain);
        smoothCeiling_.reset(c.ceilingGain);
        smoothDelaySamples_.reset(static_cast<float>(c.delaySamples));
    }

    // Real-time audio thread safe: zero trig/pow/exp calls; smoothly slews delay on lookahead change
    void applyPreparedCoeffs(const LookaheadLimiterCoeffs& c) noexcept {
        coeffs_ = c;
        smoothDrive_.setTarget(c.driveGain);
        smoothCeiling_.setTarget(c.ceilingGain);
        smoothDelaySamples_.setTarget(static_cast<float>(c.delaySamples));
    }

    int getLatencySamples() const noexcept {
        return coeffs_.enabled ? coeffs_.delaySamples : 0;
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0) return;

        float minTotalGain = 1.0f;
        bool emergencyHit = false;
        const float emergencyCeil = coeffs_.emergencyCeil;

        if (!coeffs_.enabled) {
            if (coeffs_.emergencyLimiter) {
                for (int i = 0; i < numSamples; ++i) {
                    applyEmergencySafety(chL[i], chR ? &chR[i] : nullptr, emergencyCeil, emergencyHit);
                }
            }
            lastGrDb_ = 0.0f;
            emergencyTriggered_ = emergencyHit;
            return;
        }

        for (int i = 0; i < numSamples; ++i) {
            const float drv = smoothDrive_.next();
            const float ceil = smoothCeiling_.next();
            const float delayF = std::clamp(smoothDelaySamples_.next(), 0.0f, static_cast<float>(kMaxRingSamples - 16));

            const float inL = sanitizeSample(chL[i] * drv);
            const float inR = sanitizeSample((chR ? chR[i] : chL[i]) * drv);

            for (int k = 0; k < 7; ++k) {
                histL_[k] = histL_[k + 1];
                histR_[k] = histR_[k + 1];
            }
            histL_[7] = inL;
            histR_[7] = inR;

            const float tpL = coeffs_.oversampling4x ? sincTruePeak4x(histL_) : std::abs(inL);
            const float tpR = coeffs_.oversampling4x ? sincTruePeak4x(histR_) : std::abs(inR);
            const float peakDet = std::max(tpL, tpR);

            ringL_[writePos_] = inL;
            ringR_[writePos_] = inR;

            // Fractional interpolated read pointer prevents clicks when lookaheadMs is automated
            const int d0 = static_cast<int>(delayF);
            const float frac = delayF - static_cast<float>(d0);
            const int idx0 = (writePos_ - d0 + kMaxRingSamples) % kMaxRingSamples;
            const int idx1 = (writePos_ - d0 - 1 + kMaxRingSamples) % kMaxRingSamples;

            const float delayedL = ringL_[idx0] + (ringL_[idx1] - ringL_[idx0]) * frac;
            const float delayedR = ringR_[idx0] + (ringR_[idx1] - ringR_[idx0]) * frac;
            writePos_ = (writePos_ + 1) % kMaxRingSamples;

            const float reqGain = (peakDet > ceil && peakDet > 1e-6f)
                ? (ceil / peakDet)
                : 1.0f;

            if (reqGain < gainEnv_) {
                gainEnv_ = (coeffs_.delaySamples > 8)
                    ? (coeffs_.attackCoeff * gainEnv_ + (1.0f - coeffs_.attackCoeff) * reqGain)
                    : reqGain;
            } else {
                gainEnv_ = coeffs_.releaseCoeff * gainEnv_ + (1.0f - coeffs_.releaseCoeff) * 1.0f;
            }

            float outL = delayedL * gainEnv_;
            float outR = delayedR * gainEnv_;

            // Brickwall cap prevents any transient or residual overshoot above ceiling
            const float postPeak = std::max(std::abs(outL), std::abs(outR));
            float totalGain = gainEnv_;
            if (postPeak > ceil && postPeak > 1e-6f) {
                const float trim = ceil / postPeak;
                outL *= trim;
                outR *= trim;
                totalGain *= trim;
            }

            if (coeffs_.emergencyLimiter) {
                applyEmergencySafety(outL, &outR, emergencyCeil, emergencyHit);
            }

            if (totalGain < minTotalGain) minTotalGain = totalGain;

            chL[i] = sanitizeSample(outL);
            if (chR) chR[i] = sanitizeSample(outR);
        }

        lastGrDb_ = (minTotalGain < 0.999999f) ? gainToDb(minTotalGain, -40.0f) : 0.0f;
        emergencyTriggered_ = emergencyHit;
    }

    float getGrDb() const noexcept { return lastGrDb_; }
    bool wasEmergencyTriggered() const noexcept { return emergencyTriggered_; }

private:
    static inline void applyEmergencySafety(float& L, float* R, float emergencyCeil, bool& hit) noexcept {
        const float absL = std::abs(L);
        const float absR = R ? std::abs(*R) : 0.0f;
        const float peak = std::max(absL, absR);
        if (peak > emergencyCeil && peak > 1e-6f) {
            const float g = emergencyCeil / peak;
            L *= g;
            if (R) *R *= g;
            hit = true;
        }
    }

    double sampleRate_ = 48000.0;
    LookaheadLimiterParams params_;
    LookaheadLimiterCoeffs coeffs_;
    std::array<float, kMaxRingSamples> ringL_{};
    std::array<float, kMaxRingSamples> ringR_{};
    std::array<float, 8> histL_{};
    std::array<float, 8> histR_{};
    int writePos_ = 0;
    float gainEnv_ = 1.0f;
    SmoothParam smoothDrive_, smoothCeiling_, smoothDelaySamples_;
    float lastGrDb_ = 0.0f;
    bool emergencyTriggered_ = false;

#ifdef AI_MASTER_HAS_JUCE
    juce::dsp::Oversampling<float> oversampler_{ 2, 2, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR };
#endif
};

} // namespace ai_master
