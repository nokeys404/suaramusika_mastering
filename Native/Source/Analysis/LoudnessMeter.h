#pragma once
#include "../DSP/DspUtils.h"
#include <array>
#include <cmath>
#include <algorithm>

namespace ai_master {

struct LoudnessSnapshot {
    float momentaryLufs = -70.0f;
    float shortTermLufs = -70.0f;
    float integratedLufs = -70.0f;
    float lraLu = 0.0f;
    float samplePeakDb = -70.0f;
    float truePeakDb = -70.0f;
    float rmsDb = -70.0f;
    float crestFactorDb = 0.0f;
    float correlation = 1.0f;
    float midDb = -70.0f;
    float sideDb = -70.0f;
    bool clippingDetected = false;
    uint32_t clippedSamples = 0;
};

// ITU-R BS.1770-4 K-Weighting + Gated Integrated LUFS + LRA + 4x True Peak
// Zero heap allocations after construction; fixed bounded memory for long streams.
class LoudnessMeter {
public:
    // 100 ms blocks -> 30 blocks = 3.0 s short-term; 4 blocks = 0.4 s momentary
    static constexpr int kSubBlockMs = 100;
    // Histogram resolution for integrated gating & LRA: [-70.0, +6.0] LUFS in 0.1 LU bins (761 bins)
    static constexpr int kHistBins = 761;
    static constexpr float kHistMinLufs = -70.0f;
    static constexpr float kHistStep = 0.1f;

    void prepare(double sampleRate) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        samplesPerSubBlock_ = std::max(64, static_cast<int>(std::round(sampleRate_ * 0.1)));
        computeKWeightingCoeffs(sampleRate_);
        reset();
    }

    void reset() noexcept {
        kStage1_.reset();
        kStage2_.reset();
        histL_.fill(0.0f);
        histR_.fill(0.0f);
        subBlockEnergies_.fill(0.0);
        subBlockWriteIdx_ = 0;
        subBlockFilled_ = 0;

        shortTermRing_.fill(-70.0f);
        shortTermWriteIdx_ = 0;
        shortTermFilled_ = 0;

        integHistCounts_.fill(0);
        integHistEnergySum_.fill(0.0);
        lraHistCounts_.fill(0);
        totalGatedSubBlocks_ = 0;

        accEnergyK_ = 0.0;
        accEnergyRaw_ = 0.0;
        accMid2_ = 0.0;
        accSide2_ = 0.0;
        accLR_ = 0.0;
        accL2_ = 0.0;
        accR2_ = 0.0;
        accCount_ = 0;

        blockSamplePeak_ = 0.0f;
        blockTruePeak_ = 0.0f;
        subBlockTruePeak_ = 0.0f;
        clippedTotal_ = 0;
        snapshot_ = LoudnessSnapshot{};
    }

    void processBlock(const float* chL, const float* chR, int numSamples) noexcept {
        if (!chL || numSamples <= 0) return;

        float localSamplePeak = 0.0f;
        float localTruePeak = 0.0f;
        bool localClip = false;

        for (int i = 0; i < numSamples; ++i) {
            const float L = sanitizeSample(chL[i]);
            const float R = chR ? sanitizeSample(chR[i]) : L;

            const float absL = std::abs(L);
            const float absR = std::abs(R);
            const float sp = std::max(absL, absR);
            if (sp > localSamplePeak) localSamplePeak = sp;
            if (sp >= 0.9999f) {
                localClip = true;
                ++clippedTotal_;
            }

            // 4x windowed-sinc inter-sample True Peak
            for (int k = 0; k < 7; ++k) {
                histL_[k] = histL_[k + 1];
                histR_[k] = histR_[k + 1];
            }
            histL_[7] = L;
            histR_[7] = R;
            const float tp = std::max(sincTruePeak4x(histL_), sincTruePeak4x(histR_));
            if (tp > localTruePeak) localTruePeak = tp;
            if (tp > subBlockTruePeak_) subBlockTruePeak_ = tp;

            // K-weighting stage 1 & 2
            float kL = L, kR = R;
            kStage1_.processSample(kL, kR);
            kStage2_.processSample(kL, kR);

            // BS.1770 stereo channel sum (G_L = G_R = 1.0)
            accEnergyK_ += static_cast<double>(kL) * static_cast<double>(kL)
                         + static_cast<double>(kR) * static_cast<double>(kR);
            accEnergyRaw_ += 0.5 * (static_cast<double>(L) * L + static_cast<double>(R) * R);

            const double mid = 0.5 * (static_cast<double>(L) + static_cast<double>(R));
            const double side = 0.5 * (static_cast<double>(L) - static_cast<double>(R));
            accMid2_ += mid * mid;
            accSide2_ += side * side;
            accLR_ += static_cast<double>(L) * static_cast<double>(R);
            accL2_ += static_cast<double>(L) * static_cast<double>(L);
            accR2_ += static_cast<double>(R) * static_cast<double>(R);

            ++accCount_;
            if (accCount_ >= samplesPerSubBlock_) {
                finalizeSubBlock();
            }
        }

        // Smooth decay on display sample/true peaks
        blockSamplePeak_ = std::max(localSamplePeak, blockSamplePeak_ * 0.92f);
        blockTruePeak_ = std::max(localTruePeak, blockTruePeak_ * 0.92f);

        snapshot_.samplePeakDb = gainToDb(blockSamplePeak_, -70.0f);
        snapshot_.truePeakDb = gainToDb(blockTruePeak_, -70.0f);
        snapshot_.clippingDetected = localClip;
        snapshot_.clippedSamples = clippedTotal_;
    }

    const LoudnessSnapshot& getSnapshot() const noexcept { return snapshot_; }

private:
    static int lufsToBin(float lufs) noexcept {
        const int idx = static_cast<int>(std::round((lufs - kHistMinLufs) / kHistStep));
        return std::clamp(idx, 0, kHistBins - 1);
    }

    void finalizeSubBlock() noexcept {
        const double invN = 1.0 / static_cast<double>(std::max(1, accCount_));
        const double meanSqK = accEnergyK_ * invN;
        const double meanSqRaw = accEnergyRaw_ * invN;
        const double midMean = accMid2_ * invN;
        const double sideMean = accSide2_ * invN;

        // Store 100 ms sub-block mean-square K energy in 30-entry (3.0 s) circular buffer
        subBlockEnergies_[subBlockWriteIdx_] = meanSqK;
        subBlockWriteIdx_ = (subBlockWriteIdx_ + 1) % 30;
        if (subBlockFilled_ < 30) ++subBlockFilled_;

        // Momentary LUFS (400 ms = 4 x 100 ms blocks)
        const int momCount = std::min(4, subBlockFilled_);
        double momSum = 0.0;
        for (int i = 0; i < momCount; ++i) {
            const int idx = (subBlockWriteIdx_ - 1 - i + 30) % 30;
            momSum += subBlockEnergies_[idx];
        }
        const double momMean = momSum / static_cast<double>(std::max(1, momCount));
        const float momentaryLufs = (momMean > 1e-12)
            ? static_cast<float>(-0.691 + 10.0 * std::log10(momMean))
            : -70.0f;

        // Short-Term LUFS (3.0 s = 30 x 100 ms blocks)
        double stSum = 0.0;
        for (int i = 0; i < subBlockFilled_; ++i) {
            const int idx = (subBlockWriteIdx_ - 1 - i + 30) % 30;
            stSum += subBlockEnergies_[idx];
        }
        const double stMean = stSum / static_cast<double>(std::max(1, subBlockFilled_));
        const float shortTermLufs = (stMean > 1e-12)
            ? static_cast<float>(-0.691 + 10.0 * std::log10(stMean))
            : -70.0f;

        // Gate 1: Absolute threshold > -70 LUFS on 400 ms block (per BS.1770-4)
        if (momMean > 1e-12 && momentaryLufs > -70.0f) {
            const int bin = lufsToBin(momentaryLufs);
            ++integHistCounts_[bin];
            integHistEnergySum_[bin] += momMean;
            ++totalGatedSubBlocks_;
        }

        // LRA histogram uses 3s Short-Term blocks above -70 LUFS
        if (subBlockFilled_ >= 10 && shortTermLufs > -70.0f) {
            const int lraBin = lufsToBin(shortTermLufs);
            ++lraHistCounts_[lraBin];
        }

        // Compute Integrated LUFS with -10 LU relative gate over histogram
        float integratedLufs = -70.0f;
        if (totalGatedSubBlocks_ > 0) {
            double totalAbsEnergy = 0.0;
            uint64_t totalAbsCount = 0;
            for (int b = 0; b < kHistBins; ++b) {
                if (integHistCounts_[b] > 0) {
                    totalAbsEnergy += integHistEnergySum_[b];
                    totalAbsCount += integHistCounts_[b];
                }
            }
            const double avgAbsEnergy = totalAbsEnergy / static_cast<double>(std::max<uint64_t>(1, totalAbsCount));
            const float absUngatedLufs = (avgAbsEnergy > 1e-12)
                ? static_cast<float>(-0.691 + 10.0 * std::log10(avgAbsEnergy))
                : -70.0f;
            const int relMinBin = lufsToBin(absUngatedLufs - 10.0f);

            double relEnergy = 0.0;
            uint64_t relCount = 0;
            for (int b = relMinBin; b < kHistBins; ++b) {
                if (integHistCounts_[b] > 0) {
                    relEnergy += integHistEnergySum_[b];
                    relCount += integHistCounts_[b];
                }
            }
            if (relCount > 0) {
                const double z = relEnergy / static_cast<double>(relCount);
                integratedLufs = (z > 1e-12)
                    ? static_cast<float>(-0.691 + 10.0 * std::log10(z))
                    : -70.0f;
            }
        }

        // Compute LRA (EBU Tech 3342: -20 LU relative gate -> 10th to 95th percentile)
        float lraLu = 0.0f;
        {
            const float lraRelThresh = (integratedLufs > -70.0f) ? (integratedLufs - 20.0f) : -70.0f;
            const int startBin = lufsToBin(lraRelThresh);
            uint64_t totalLraCount = 0;
            for (int b = startBin; b < kHistBins; ++b) totalLraCount += lraHistCounts_[b];
            if (totalLraCount >= 4) {
                const uint64_t p10Target = static_cast<uint64_t>(std::floor(totalLraCount * 0.10));
                const uint64_t p95Target = static_cast<uint64_t>(std::floor(totalLraCount * 0.95));
                uint64_t cum = 0;
                float p10 = 0.0f, p95 = 0.0f;
                bool found10 = false, found95 = false;
                for (int b = startBin; b < kHistBins; ++b) {
                    cum += lraHistCounts_[b];
                    const float val = kHistMinLufs + static_cast<float>(b) * kHistStep;
                    if (!found10 && cum >= p10Target) { p10 = val; found10 = true; }
                    if (!found95 && cum >= p95Target) { p95 = val; found95 = true; break; }
                }
                lraLu = std::max(0.0f, p95 - p10);
            }
        }

        const float rmsDb = (meanSqRaw > 1e-12)
            ? static_cast<float>(std::max(-70.0, 10.0 * std::log10(meanSqRaw)))
            : -70.0f;
        const float midDb = (midMean > 1e-12)
            ? static_cast<float>(std::max(-70.0, 10.0 * std::log10(midMean)))
            : -70.0f;
        const float sideDb = (sideMean > 1e-12)
            ? static_cast<float>(std::max(-70.0, 10.0 * std::log10(sideMean)))
            : -70.0f;

        const double denom = std::sqrt(accL2_ * accR2_);
        const float corr = (denom > 1e-12)
            ? static_cast<float>(std::clamp(accLR_ / denom, -1.0, 1.0))
            : 1.0f;

        const float subTpDb = gainToDb(subBlockTruePeak_, -70.0f);
        snapshot_.momentaryLufs = std::max(-70.0f, momentaryLufs);
        snapshot_.shortTermLufs = std::max(-70.0f, shortTermLufs);
        snapshot_.integratedLufs = std::max(-70.0f, integratedLufs);
        snapshot_.lraLu = lraLu;
        snapshot_.rmsDb = rmsDb;
        snapshot_.crestFactorDb = (rmsDb > -69.5f) ? std::max(0.0f, subTpDb - rmsDb) : 0.0f;
        snapshot_.correlation = corr;
        snapshot_.midDb = midDb;
        snapshot_.sideDb = sideDb;

        // Reset sub-block accumulators
        accEnergyK_ = 0.0;
        accEnergyRaw_ = 0.0;
        accMid2_ = 0.0;
        accSide2_ = 0.0;
        accLR_ = 0.0;
        accL2_ = 0.0;
        accR2_ = 0.0;
        accCount_ = 0;
        subBlockTruePeak_ = 0.0f;
    }

    // Exact sample-rate-invariant ITU-R BS.1770-4 K-Weighting bilinear transform
    void computeKWeightingCoeffs(double sr) noexcept {
        // Stage 1: High shelf (+4 dB @ ~1681.97 Hz, Q = 0.7071752369554196)
        {
            const double db = 3.999843853973347;
            const double f0 = 1681.974450955533;
            const double Q = 0.7071752369554196;
            const double K = std::tan(3.14159265358979323846 * f0 / sr);
            const double Vh = std::pow(10.0, db / 20.0);
            const double Vb = std::pow(Vh, 0.4996667741545416);
            const double a0 = 1.0 + K / Q + K * K;
            kStage1_.coeffs = {
                static_cast<float>((Vh + Vb * K / Q + K * K) / a0),
                static_cast<float>((2.0 * (K * K - Vh)) / a0),
                static_cast<float>((Vh - Vb * K / Q + K * K) / a0),
                static_cast<float>((2.0 * (K * K - 1.0)) / a0),
                static_cast<float>((1.0 - K / Q + K * K) / a0)
            };
        }
        // Stage 2: RLB High-pass (f0 = 38.13547087602444 Hz, Q = 0.5003270373238773)
        {
            const double f0 = 38.13547087602444;
            const double Q = 0.5003270373238773;
            const double K = std::tan(3.14159265358979323846 * f0 / sr);
            const double a0 = 1.0 + K / Q + K * K;
            kStage2_.coeffs = {
                static_cast<float>(1.0 / a0),
                static_cast<float>(-2.0 / a0),
                static_cast<float>(1.0 / a0),
                static_cast<float>((2.0 * (K * K - 1.0)) / a0),
                static_cast<float>((1.0 - K / Q + K * K) / a0)
            };
        }
    }

    double sampleRate_ = 48000.0;
    int samplesPerSubBlock_ = 4800;

    StereoBiquad kStage1_, kStage2_;
    std::array<float, 8> histL_{}, histR_{};

    std::array<double, 30> subBlockEnergies_{};
    int subBlockWriteIdx_ = 0;
    int subBlockFilled_ = 0;

    std::array<float, 30> shortTermRing_{};
    int shortTermWriteIdx_ = 0;
    int shortTermFilled_ = 0;

    std::array<uint64_t, kHistBins> integHistCounts_{};
    std::array<double, kHistBins> integHistEnergySum_{};
    std::array<uint64_t, kHistBins> lraHistCounts_{};
    uint64_t totalGatedSubBlocks_ = 0;

    double accEnergyK_ = 0.0;
    double accEnergyRaw_ = 0.0;
    double accMid2_ = 0.0;
    double accSide2_ = 0.0;
    double accLR_ = 0.0;
    double accL2_ = 0.0;
    double accR2_ = 0.0;
    int accCount_ = 0;

    float blockSamplePeak_ = 0.0f;
    float blockTruePeak_ = 0.0f;
    float subBlockTruePeak_ = 0.0f;
    uint32_t clippedTotal_ = 0;

    LoudnessSnapshot snapshot_;
};

} // namespace ai_master
