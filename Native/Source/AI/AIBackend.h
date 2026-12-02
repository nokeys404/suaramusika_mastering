#pragma once
#include "../DSP/MasteringChain.h"
#include "../Analysis/RealtimeAnalyzer.h"
#include <array>
#include <cmath>
#include <string>

namespace ai_master {

enum class BroadcastModePreset : int {
    SpeechPodcast = 0,
    RadioBroadcast = 1,
    LiveMusic = 2,
    VocalPlusMusic = 3,
    KaraokeStreaming = 4,
    GeneralOnlineStreaming = 5
};

struct BroadcastTargetConfig {
    BroadcastModePreset preset = BroadcastModePreset::GeneralOnlineStreaming;
    float targetLufs = -16.0f;
    float targetCeilingDb = -1.0f;
    float targetDynamicDb = 8.0f; // Crest factor target
    float targetStereoWidth = 1.05f;
    float monoMakerHz = 95.0f;
    float adaptationSpeed = 0.35f; // 0.05..1.0
};

inline BroadcastTargetConfig getBroadcastTargetForPreset(BroadcastModePreset p) noexcept {
    switch (p) {
        case BroadcastModePreset::SpeechPodcast:
            return { p, -16.0f, -1.5f, 6.5f, 0.88f, 130.0f, 0.40f };
        case BroadcastModePreset::RadioBroadcast:
            return { p, -13.0f, -1.0f, 5.5f, 1.04f, 110.0f, 0.45f };
        case BroadcastModePreset::LiveMusic:
            return { p, -14.0f, -1.0f, 9.0f, 1.10f, 85.0f, 0.30f };
        case BroadcastModePreset::VocalPlusMusic:
            return { p, -15.0f, -1.0f, 7.5f, 1.05f, 95.0f, 0.35f };
        case BroadcastModePreset::KaraokeStreaming:
            return { p, -14.0f, -1.0f, 7.0f, 1.08f, 100.0f, 0.40f };
        case BroadcastModePreset::GeneralOnlineStreaming:
        default:
            return { p, -16.0f, -1.0f, 8.0f, 1.04f, 95.0f, 0.35f };
    }
}

struct FeatureVector24 {
    std::array<float, 24> data{};

    static bool isValidFeatureArray(const std::array<float, 24>& arr) noexcept {
        for (float v : arr) {
            if (!std::isfinite(v)) return false;
        }
        return true;
    }

    static FeatureVector24 extract(const AnalysisSnapshot& snap, const BroadcastTargetConfig& target) noexcept {
        FeatureVector24 f{};
        const auto& l = snap.loudness;
        // Normalized around typical mastering/broadcast ranges
        f.data[0] = (l.shortTermLufs + 24.0f) / 24.0f;
        f.data[1] = (l.integratedLufs + 24.0f) / 24.0f;
        f.data[2] = l.lraLu / 20.0f;
        f.data[3] = l.truePeakDb / 20.0f;
        f.data[4] = l.crestFactorDb / 20.0f;
        f.data[5] = l.correlation;
        f.data[6] = (l.midDb - l.sideDb) / 24.0f;
        f.data[7] = (snap.lowEnergyDb - snap.midEnergyDb) / 24.0f;
        f.data[8] = (snap.highEnergyDb - snap.midEnergyDb) / 24.0f;
        f.data[9] = (snap.mudEnergyDb - snap.midEnergyDb) / 24.0f;
        f.data[10] = (snap.harshEnergyDb - snap.midEnergyDb) / 24.0f;
        f.data[11] = (snap.presenceEnergyDb - snap.midEnergyDb) / 24.0f;
        f.data[12] = snap.spectralTiltDb / 24.0f;
        f.data[13] = (target.targetLufs - l.shortTermLufs) / 24.0f;
        f.data[14] = (target.targetCeilingDb - l.truePeakDb) / 12.0f;
        f.data[15] = (target.targetDynamicDb - l.crestFactorDb) / 12.0f;

        // 8 broad octave spectral anchors from 64-band spectrum
        for (int b = 0; b < 8; ++b) {
            const int idx = std::clamp(b * 8 + 4, 0, 63);
            f.data[16 + b] = (snap.spectrumDb[idx] + 40.0f) / 40.0f;
        }
        return f;
    }
};

struct AIInferenceResult {
    bool success = false;
    bool usedFallback = true;
    float confidence = 0.0f; // 0..1
    std::string backendName = "Rule-Based Baseline";
    std::string issueSummary = "Monitoring live program...";
    MasteringChainSettings suggestedSettings{};
};

class IAIBackend {
public:
    virtual ~IAIBackend() = default;
    virtual const char* name() const noexcept = 0;
    virtual bool isNeuralModelLoaded() const noexcept = 0;
    virtual AIInferenceResult infer(const AnalysisSnapshot& analysis,
                                    const BroadcastTargetConfig& target,
                                    const MasteringChainSettings& baseline) noexcept = 0;
};

} // namespace ai_master
