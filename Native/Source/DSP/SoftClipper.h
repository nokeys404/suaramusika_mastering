#pragma once
#include "DspUtils.h"

namespace ai_master {

struct SoftClipperParams {
    bool enabled = true;
    float driveDb = 0.8f;      // 0..12 dB
    float ceilingDb = -0.3f;   // -6..-0.1 dBFS
    float softness = 0.5f;     // 0 (harder) .. 1 (softer knee)
};

struct SoftClipperCoeffs {
    bool enabled = true;
    float driveGain = 1.0f;
    float ceilingGain = 0.966f;
    float shape = 1.75f;
};

class SoftClipper {
public:
    static SoftClipperCoeffs prepareCoeffs(const SoftClipperParams& p) noexcept {
        return {
            p.enabled,
            dbToGain(std::clamp(p.driveDb, 0.0f, 12.0f)),
            dbToGain(std::clamp(p.ceilingDb, -6.0f, -0.05f)),
            1.0f + std::clamp(p.softness, 0.0f, 1.0f) * 1.5f
        };
    }

    void prepare(double sampleRate) noexcept {
        smoothDriveGain_.prepare(sampleRate, 0.015f);
        smoothCeiling_.prepare(sampleRate, 0.015f);
        const auto c = prepareCoeffs(params_);
        applyPreparedCoeffs(c);
        smoothDriveGain_.reset(c.driveGain);
        smoothCeiling_.reset(c.ceilingGain);
    }

    void reset() noexcept {
        clippingActivity_ = 0.0f;
    }

    void setParameters(const SoftClipperParams& p) noexcept {
        params_ = p;
        applyPreparedCoeffs(prepareCoeffs(p));
    }

    // Real-time audio thread safe: zero pow/exp calls
    void applyPreparedCoeffs(const SoftClipperCoeffs& c) noexcept {
        coeffs_ = c;
        smoothDriveGain_.setTarget(c.driveGain);
        smoothCeiling_.setTarget(c.ceilingGain);
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !coeffs_.enabled) {
            clippingActivity_ = 0.0f;
            return;
        }

        const float shape = coeffs_.shape;
        float maxTrim = 0.0f;

        for (int i = 0; i < numSamples; ++i) {
            const float drv = smoothDriveGain_.next();
            const float ceil = smoothCeiling_.next();

            auto clipSample = [&](float x) noexcept -> float {
                const float driven = x * drv;
                const float norm = driven / std::max(1e-4f, ceil);
                const float absNorm = std::abs(norm);
                float shaped = norm;
                if (absNorm > 0.45f) {
                    const float excess = absNorm - 0.45f;
                    const float knee = 0.55f * shape;
                    const float compressed = 0.45f + knee * std::tanh(excess / knee);
                    shaped = std::copysign(std::min(1.0f, compressed), norm);
                    maxTrim = std::max(maxTrim, absNorm - std::abs(shaped));
                }
                return sanitizeSample(shaped * ceil);
            };

            chL[i] = clipSample(chL[i]);
            if (chR) chR[i] = clipSample(chR[i]);
        }

        clippingActivity_ = maxTrim;
    }

    float getClippingActivity() const noexcept { return clippingActivity_; }

private:
    SoftClipperParams params_;
    SoftClipperCoeffs coeffs_;
    SmoothParam smoothDriveGain_, smoothCeiling_;
    float clippingActivity_ = 0.0f;
};

} // namespace ai_master
