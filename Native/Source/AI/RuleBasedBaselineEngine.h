#pragma once
#include "AIBackend.h"

namespace ai_master {

// Documented rule-based adaptive mastering & broadcast DSP inference engine.
// Controls: Parametric EQ, Dynamic EQ, Multiband Comp, Broadband Comp, Glue Comp,
// Harmonic Exciter, Stereo Imager (Width + Mono Maker), Limiter Drive, and Output Gain.
class RuleBasedBaselineEngine : public IAIBackend {
public:
    const char* name() const noexcept override { return "Rule-Based Adaptive Baseline"; }
    bool isNeuralModelLoaded() const noexcept override { return false; }

    AIInferenceResult infer(const AnalysisSnapshot& analysis,
                            const BroadcastTargetConfig& target,
                            const MasteringChainSettings& baseline) noexcept override {
        AIInferenceResult res;
        res.success = true;
        res.usedFallback = false;
        res.backendName = name();
        res.suggestedSettings = baseline;

        const auto& l = analysis.loudness;
        if (!analysis.valid || !std::isfinite(l.shortTermLufs) || !std::isfinite(l.crestFactorDb)) {
            res.success = false;
            res.confidence = 0.0f;
            res.issueSummary = "Invalid telemetry rejected";
            return res;
        }

        // Feature detections
        const float lowVsMid = analysis.lowEnergyDb - analysis.midEnergyDb;
        const float mudExcess = analysis.mudEnergyDb - analysis.midEnergyDb;
        const float harshExcess = analysis.harshEnergyDb - analysis.midEnergyDb;
        const float presenceDeficit = analysis.midEnergyDb - analysis.presenceEnergyDb;
        const float highDeficit = analysis.midEnergyDb - analysis.highEnergyDb;
        const float loudnessErrDb = std::clamp(target.targetLufs - l.shortTermLufs, -10.0f, 10.0f);
        const float dynamicsExcess = l.crestFactorDb - target.targetDynamicDb;

        auto& out = res.suggestedSettings;
        std::string summary;

        // 1. Parametric EQ (sub/bass, mud, vocal presence, air)
        if (lowVsMid > 4.5f) {
            out.eq.bands[1].gainDb = std::clamp(baseline.eq.bands[1].gainDb - (lowVsMid - 4.0f) * 0.45f, -4.5f, 3.0f);
            summary += "Tamed excessive sub-bass; ";
        } else if (lowVsMid < -4.0f) {
            out.eq.bands[1].gainDb = std::clamp(baseline.eq.bands[1].gainDb + (-4.0f - lowVsMid) * 0.35f, -2.0f, 3.5f);
            summary += "Added low-end weight; ";
        }

        if (mudExcess > -1.0f) {
            out.eq.bands[2].gainDb = std::clamp(baseline.eq.bands[2].gainDb - 1.2f, -4.5f, 1.5f);
            summary += "Reduced 240Hz mud; ";
        }

        if (presenceDeficit > 6.5f) {
            out.eq.bands[4].gainDb = std::clamp(baseline.eq.bands[4].gainDb + 1.4f, -2.0f, 4.0f);
            summary += "Boosted vocal/lead presence; ";
        }

        if (highDeficit > 10.0f) {
            out.eq.bands[6].gainDb = std::clamp(baseline.eq.bands[6].gainDb + 1.5f, -2.0f, 4.5f);
        }

        // 2. Dynamic EQ (mud control & harsh 3.8kHz de-harsh)
        if (mudExcess > -0.5f) {
            out.dynamicEq.lowMid.enabled = true;
            out.dynamicEq.lowMid.rangeDb = std::clamp(baseline.dynamicEq.lowMid.rangeDb - 1.4f, -6.5f, -0.5f);
        }
        if (harshExcess > -2.0f) {
            out.dynamicEq.highMid.enabled = true;
            out.dynamicEq.highMid.rangeDb = std::clamp(baseline.dynamicEq.highMid.rangeDb - 1.8f, -7.0f, -0.5f);
            summary += "Applied high-mid dynamic de-harshing; ";
        }

        // 3. Multiband Compressor (tighten low rumble & tame bright transients)
        if (lowVsMid > 3.5f) {
            out.multiband.low.thresholdDb = std::clamp(baseline.multiband.low.thresholdDb - 2.5f, -34.0f, -10.0f);
            out.multiband.low.ratio = std::clamp(baseline.multiband.low.ratio + 0.4f, 1.4f, 4.5f);
        }
        if (harshExcess > -2.0f) {
            out.multiband.high.thresholdDb = std::clamp(baseline.multiband.high.thresholdDb - 2.0f, -34.0f, -10.0f);
        }

        // 4. Broadband & Glue Compressors (control excessive dynamics / crest factor)
        if (dynamicsExcess > 1.5f || l.lraLu > 9.0f) {
            const float squeeze = std::clamp(dynamicsExcess * 0.65f, 0.5f, 5.0f);
            out.broadband.thresholdDb = std::clamp(baseline.broadband.thresholdDb - squeeze, -32.0f, -8.0f);
            out.broadband.ratio = std::clamp(baseline.broadband.ratio + squeeze * 0.25f, 1.4f, 4.0f);
            out.glue.thresholdDb = std::clamp(baseline.glue.thresholdDb - squeeze * 0.5f, -28.0f, -6.0f);
            out.glue.ratio = std::clamp(baseline.glue.ratio + 0.35f, 1.5f, 4.0f);
            summary += "Smoothed excessive dynamics; ";
        }

        // 5. Harmonic Exciter (enrich dull top end without harsh boosts)
        if (highDeficit > 9.0f) {
            out.exciter.enabled = true;
            out.exciter.drive = std::clamp(baseline.exciter.drive + 0.14f, 0.05f, 0.65f);
            out.exciter.mix = std::clamp(baseline.exciter.mix + 0.10f, 0.05f, 0.45f);
            summary += "Increased air harmonic sheen; ";
        } else if (harshExcess > -1.0f) {
            out.exciter.mix = std::max(0.05f, baseline.exciter.mix - 0.10f);
        }

        // 6. Stereo Imager & Mono Maker (protect correlation & anchor low end)
        if (l.correlation < 0.25f) {
            out.imager.stereoWidth = std::clamp(target.targetStereoWidth - 0.25f, 0.55f, 1.15f);
            out.imager.monoMakerEnabled = true;
            out.imager.monoMakerHz = std::max(target.monoMakerHz, 130.0f);
            summary += "Narrowed phase-risk stereo image; ";
        } else if (l.correlation > 0.92f && target.preset != BroadcastModePreset::SpeechPodcast) {
            out.imager.stereoWidth = std::clamp(target.targetStereoWidth + 0.12f, 0.7f, 1.35f);
        } else {
            out.imager.stereoWidth = target.targetStereoWidth;
            out.imager.monoMakerHz = target.monoMakerHz;
        }

        // 7. Lookahead Limiter Drive & Output Gain (level toward target LUFS safely)
        if (loudnessErrDb > 0.8f) {
            const float push = std::min(5.5f, loudnessErrDb * 0.55f);
            out.limiter.driveDb = std::clamp(baseline.limiter.driveDb + push, 0.0f, 9.0f);
            out.outputGainDb = std::clamp(baseline.outputGainDb + std::min(2.0f, loudnessErrDb * 0.20f), -6.0f, 3.0f);
            summary += "Raised loudness toward target; ";
        } else if (loudnessErrDb < -0.8f) {
            const float pull = std::min(5.0f, -loudnessErrDb * 0.65f);
            out.limiter.driveDb = std::max(0.0f, baseline.limiter.driveDb - pull * 0.5f);
            out.outputGainDb = std::clamp(baseline.outputGainDb - pull * 0.55f, -9.0f, 3.0f);
            summary += "Reduced hot output level; ";
        }

        out.limiter.ceilingDb = target.targetCeilingDb;
        out.limiter.emergencyLimiter = true;

        if (summary.empty()) {
            summary = "Program balanced; maintaining target loudness & headroom";
        }
        res.issueSummary = summary;
        res.confidence = 0.84f;
        return res;
    }
};

} // namespace ai_master
