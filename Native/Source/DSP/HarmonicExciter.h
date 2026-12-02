#pragma once
#include "DspUtils.h"

namespace ai_master {

struct HarmonicExciterParams {
    bool enabled = true;
    float cutoffHz = 2800.0f;
    float drive = 0.22f;       // 0..1
    float evenMix = 0.45f;     // 0..1 asymmetric 2nd harmonic balance
    float mix = 0.20f;         // 0..1 parallel exciter blend
};

struct HarmonicExciterCoeffs {
    bool enabled = true;
    float drive = 0.22f;
    float evenMix = 0.45f;
    float mix = 0.20f;
    BiquadCoeffs hpfCoeffs{};
    BiquadCoeffs dcBlockCoeffs{};
};

// High-frequency nonlinear harmonic exciter (HPF sideband -> asymmetric tanh saturation + DC block)
class HarmonicExciter {
public:
    static HarmonicExciterCoeffs prepareCoeffs(const HarmonicExciterParams& p, double sampleRate) noexcept {
        HarmonicExciterCoeffs out;
        out.enabled = p.enabled;
        out.drive = std::clamp(p.drive, 0.0f, 1.0f);
        out.evenMix = std::clamp(p.evenMix, 0.0f, 1.0f);
        out.mix = std::clamp(p.mix, 0.0f, 1.0f);
        const float cf = std::clamp(p.cutoffHz, 600.0f, 14000.0f);
        out.hpfCoeffs = BiquadCoeffs::calculate(BiquadType::HighPass, sampleRate, cf, 0.7071f, 0.0f);
        out.dcBlockCoeffs = BiquadCoeffs::calculate(BiquadType::HighPass, sampleRate, 45.0f, 0.7071f, 0.0f);
        return out;
    }

    void prepare(double sampleRate) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        reset();
        smoothDrive_.prepare(sampleRate_, 0.02f);
        smoothMix_.prepare(sampleRate_, 0.02f);
        const auto c = prepareCoeffs(params_, sampleRate_);
        applyPreparedCoeffs(c);
        smoothDrive_.reset(c.drive);
        smoothMix_.reset(c.mix);
    }

    void reset() noexcept {
        hpf_.reset();
        dcBlock_.reset();
    }

    void setParameters(const HarmonicExciterParams& p) noexcept {
        params_ = p;
        applyPreparedCoeffs(prepareCoeffs(p, sampleRate_));
    }

    // Real-time audio thread safe: zero trig/exp/pow calls
    void applyPreparedCoeffs(const HarmonicExciterCoeffs& c) noexcept {
        coeffs_ = c;
        hpf_.coeffs = c.hpfCoeffs;
        dcBlock_.coeffs = c.dcBlockCoeffs;
        smoothDrive_.setTarget(c.drive);
        smoothMix_.setTarget(c.mix);
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !coeffs_.enabled) return;

        const float evenAmt = coeffs_.evenMix;
        float cachedDrv = -1.0f;
        float pre = 1.0f;
        float bias = 0.0f;
        float tanhBias = 0.0f;
        float norm = 1.0f;

        for (int i = 0; i < numSamples; ++i) {
            const float inL = chL[i];
            const float inR = chR ? chR[i] : inL;

            const float drv = smoothDrive_.next();
            const float mix = smoothMix_.next();
            if (mix <= 1e-4f || drv <= 1e-4f) continue;

            float hpL = inL;
            float hpR = inR;
            hpf_.processSample(hpL, hpR);

            // Asymmetric waveshaping generates both odd (3rd/5th) and even (2nd) overtones
            if (std::abs(drv - cachedDrv) > 1e-6f) {
                cachedDrv = drv;
                pre = 1.0f + drv * 6.5f;
                bias = 0.12f * evenAmt * drv;
                tanhBias = std::tanh(bias);
                norm = 1.0f / std::tanh(pre);
            }

            float satL = (std::tanh(hpL * pre + bias) - tanhBias) * norm;
            float satR = (std::tanh(hpR * pre + bias) - tanhBias) * norm;

            dcBlock_.processSample(satL, satR);

            const float harmL = satL - hpL;
            const float harmR = satR - hpR;

            chL[i] = sanitizeSample(inL + harmL * mix * 1.35f);
            if (chR) chR[i] = sanitizeSample(inR + harmR * mix * 1.35f);
        }
    }

private:
    double sampleRate_ = 48000.0;
    HarmonicExciterParams params_;
    HarmonicExciterCoeffs coeffs_;
    StereoBiquad hpf_;
    StereoBiquad dcBlock_;
    SmoothParam smoothDrive_;
    SmoothParam smoothMix_;
};

} // namespace ai_master
