#pragma once
#include "DspUtils.h"

namespace ai_master {

struct StereoImagerParams {
    bool enabled = true;
    float stereoWidth = 1.05f;   // 0.0 (mono) .. 2.0 (wide)
    float midGainDb = 0.0f;
    float sideGainDb = 0.0f;
    bool monoMakerEnabled = true;
    float monoMakerHz = 95.0f;   // Frequencies below this are summed cleanly to mono
};

struct StereoImagerCoeffs {
    bool enabled = true;
    bool monoMakerActive = true;
    float stereoWidth = 1.05f;
    float midGain = 1.0f;
    float sideGain = 1.0f;
    BiquadCoeffs cLp{};
    BiquadCoeffs cHp{};
};

class StereoImager {
public:
    static constexpr int kCrossfadeSamples = 512;

    static StereoImagerCoeffs prepareCoeffs(const StereoImagerParams& p, double sampleRate) noexcept {
        StereoImagerCoeffs out;
        out.enabled = p.enabled;
        out.monoMakerActive = p.monoMakerEnabled && (p.monoMakerHz > 22.0f);
        out.stereoWidth = std::clamp(p.stereoWidth, 0.0f, 2.0f);
        out.midGain = dbToGain(p.midGainDb);
        out.sideGain = dbToGain(p.sideGainDb);

        constexpr float kBwQ = 0.70710678f;
        const float cross = std::clamp(p.monoMakerHz, 20.0f, 350.0f);
        out.cLp = BiquadCoeffs::calculate(BiquadType::LowPass, sampleRate, cross, kBwQ, 0.0f);
        out.cHp = BiquadCoeffs::calculate(BiquadType::HighPass, sampleRate, cross, kBwQ, 0.0f);
        return out;
    }

    void prepare(double sampleRate) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        reset();
        smoothWidth_.prepare(sampleRate_, 0.02f);
        smoothMid_.prepare(sampleRate_, 0.02f);
        smoothSide_.prepare(sampleRate_, 0.02f);
        const auto c = prepareCoeffs(params_, sampleRate_);
        applyPreparedCoeffsImmediate(c);
        smoothWidth_.reset(c.stereoWidth);
        smoothMid_.reset(c.midGain);
        smoothSide_.reset(c.sideGain);
    }

    void reset() noexcept {
        lpA_.reset(); lpB_.reset(); hpA_.reset(); hpB_.reset();
        lpTargetA_.reset(); lpTargetB_.reset(); hpTargetA_.reset(); hpTargetB_.reset();
        fadePos_ = kCrossfadeSamples;
        correlation_ = 1.0f;
    }

    void setParameters(const StereoImagerParams& p) noexcept {
        params_ = p;
        applyPreparedCoeffs(prepareCoeffs(p, sampleRate_));
    }

    void applyPreparedCoeffsImmediate(const StereoImagerCoeffs& c) noexcept {
        coeffs_ = c;
        lpA_.coeffs = lpB_.coeffs = c.cLp;
        hpA_.coeffs = hpB_.coeffs = c.cHp;
        lpTargetA_.coeffs = lpTargetB_.coeffs = c.cLp;
        hpTargetA_.coeffs = hpTargetB_.coeffs = c.cHp;
        fadePos_ = kCrossfadeSamples;
        smoothWidth_.reset(c.stereoWidth);
        smoothMid_.reset(c.midGain);
        smoothSide_.reset(c.sideGain);
    }

    // Real-time audio thread safe: zero trig/exp/pow calls; crossfades LR4 crossover on cutoff changes
    void applyPreparedCoeffs(const StereoImagerCoeffs& c) noexcept {
        const bool crossoverChanged =
            (c.monoMakerActive != coeffs_.monoMakerActive) ||
            std::abs(c.cLp.b0 - lpTargetA_.coeffs.b0) > 1e-6f ||
            std::abs(c.cLp.a1 - lpTargetA_.coeffs.a1) > 1e-6f;

        coeffs_.enabled = c.enabled;
        coeffs_.monoMakerActive = c.monoMakerActive;
        coeffs_.stereoWidth = c.stereoWidth;
        coeffs_.midGain = c.midGain;
        coeffs_.sideGain = c.sideGain;

        smoothWidth_.setTarget(c.stereoWidth);
        smoothMid_.setTarget(c.midGain);
        smoothSide_.setTarget(c.sideGain);

        if (crossoverChanged) {
            if (fadePos_ < kCrossfadeSamples) {
                lpA_ = lpTargetA_; lpB_ = lpTargetB_;
                hpA_ = hpTargetA_; hpB_ = hpTargetB_;
            }
            lpTargetA_ = lpA_; lpTargetB_ = lpB_;
            hpTargetA_ = hpA_; hpTargetB_ = hpB_;
            lpTargetA_.coeffs = lpTargetB_.coeffs = c.cLp;
            hpTargetA_.coeffs = hpTargetB_.coeffs = c.cHp;
            coeffs_.cLp = c.cLp;
            coeffs_.cHp = c.cHp;
            fadePos_ = 0;
        }
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (numSamples <= 0 || !chR) {
            correlation_ = 1.0f;
            return;
        }
        if (!coeffs_.enabled) return;

        constexpr float kInvFade = 1.0f / static_cast<float>(kCrossfadeSamples);
        double sumLR = 0.0, sumL2 = 0.0, sumR2 = 0.0;

        for (int i = 0; i < numSamples; ++i) {
            const float inL = chL[i];
            const float inR = chR[i];
            const float width = smoothWidth_.next();
            const float midGain = smoothMid_.next();
            const float sideGain = smoothSide_.next();

            auto processSplit = [](float l, float r, float w, float mg, float sg,
                                   StereoBiquad& l1, StereoBiquad& l2, StereoBiquad& h1, StereoBiquad& h2,
                                   float& oL, float& oR) noexcept {
                float lowL = l, lowR = r;
                l1.processSample(lowL, lowR);
                l2.processSample(lowL, lowR);

                float highL = l, highR = r;
                h1.processSample(highL, highR);
                h2.processSample(highL, highR);

                const float lowMid = 0.5f * (lowL + lowR) * mg;
                const float hiMid = 0.5f * (highL + highR) * mg;
                const float hiSide = 0.5f * (highL - highR) * w * sg;
                oL = lowMid + (hiMid + hiSide);
                oR = lowMid + (hiMid - hiSide);
            };

            float outL = 0.0f, outR = 0.0f;
            if (coeffs_.monoMakerActive) {
                if (fadePos_ < kCrossfadeSamples) {
                    float aL = 0.0f, aR = 0.0f, bL = 0.0f, bR = 0.0f;
                    processSplit(inL, inR, width, midGain, sideGain, lpA_, lpB_, hpA_, hpB_, aL, aR);
                    processSplit(inL, inR, width, midGain, sideGain, lpTargetA_, lpTargetB_, hpTargetA_, hpTargetB_, bL, bR);
                    const float t = static_cast<float>(fadePos_) * kInvFade;
                    outL = aL * (1.0f - t) + bL * t;
                    outR = aR * (1.0f - t) + bR * t;
                    ++fadePos_;
                    if (fadePos_ >= kCrossfadeSamples) {
                        lpA_ = lpTargetA_; lpB_ = lpTargetB_;
                        hpA_ = hpTargetA_; hpB_ = hpTargetB_;
                    }
                } else {
                    processSplit(inL, inR, width, midGain, sideGain, lpA_, lpB_, hpA_, hpB_, outL, outR);
                }
            } else {
                const float mid = 0.5f * (inL + inR) * midGain;
                const float side = 0.5f * (inL - inR) * width * sideGain;
                outL = mid + side;
                outR = mid - side;
            }

            chL[i] = sanitizeSample(outL);
            chR[i] = sanitizeSample(outR);

            sumLR += static_cast<double>(outL) * static_cast<double>(outR);
            sumL2 += static_cast<double>(outL) * static_cast<double>(outL);
            sumR2 += static_cast<double>(outR) * static_cast<double>(outR);
        }

        const double denom = std::sqrt(sumL2 * sumR2);
        correlation_ = (denom > 1e-12)
            ? static_cast<float>(std::clamp(sumLR / denom, -1.0, 1.0))
            : 1.0f;
    }

    float getLastCorrelation() const noexcept { return correlation_; }

private:
    double sampleRate_ = 48000.0;
    StereoImagerParams params_;
    StereoImagerCoeffs coeffs_;
    StereoBiquad lpA_, lpB_, hpA_, hpB_;
    StereoBiquad lpTargetA_, lpTargetB_, hpTargetA_, hpTargetB_;
    int fadePos_ = kCrossfadeSamples;
    SmoothParam smoothWidth_, smoothMid_, smoothSide_;
    float correlation_ = 1.0f;
};

} // namespace ai_master
