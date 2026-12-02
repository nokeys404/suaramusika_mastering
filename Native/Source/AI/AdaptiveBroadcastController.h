#pragma once
#include "AIBackend.h"
#include "RuleBasedBaselineEngine.h"
#include "OnnxRuntimeEngine.h"
#include <atomic>

namespace ai_master {

// Fixed-size POD status struct (no heap std::string inside wait-free triple buffer)
struct AdaptiveControllerStatus {
    bool enabled = true;
    bool silenceGated = false;
    bool fallbackActive = true;
    bool neuralModelLoaded = false;
    float confidence = 0.0f;
    uint64_t cycleCount = 0;
    FixedText<64> backendName;
    FixedText<192> lastDecision;

    AdaptiveControllerStatus() noexcept {
        backendName.set("Rule-Based Adaptive Baseline");
        lastDecision.set("Idle");
    }
};

// Runs strictly OFF the audio thread (called from background worker thread).
// Thread-safety & ownership contract:
//  - Background AI writer updates activeSettings_ and publishes POD copies via:
//      1) settingsTripleBuffer_ -> single consumer (Control/Audio prep)
//      2) statusTripleBuffer_   -> single consumer (GUI thread)
//  - Neither reader can ever collide with the writer or each other.
//  - OnnxRuntimeEngine uses sessionMutex_ to protect load/unload vs infer strictly off-audio-thread.
class AdaptiveBroadcastController {
public:
    void reset(const MasteringChainSettings& baseline) noexcept {
        baselineSettings_ = baseline;
        activeSettings_ = baseline;
        settingsTripleBuffer_.reset(baseline);
        settingsVersion_.fetch_add(1, std::memory_order_release);

        workingStatus_ = AdaptiveControllerStatus{};
        workingStatus_.enabled = enabled_.load(std::memory_order_acquire);
        workingStatus_.neuralModelLoaded = onnxEngine_.isNeuralModelLoaded();
        workingStatus_.fallbackActive = !workingStatus_.neuralModelLoaded;
        workingStatus_.backendName.set(onnxEngine_.name());
        workingStatus_.lastDecision.set("Initialized");
        statusTripleBuffer_.reset(workingStatus_);
    }

    void setEnabled(bool enabled) noexcept {
        enabled_.store(enabled, std::memory_order_release);
        workingStatus_.enabled = enabled;
    }

    bool isEnabled() const noexcept { return enabled_.load(std::memory_order_acquire); }

    void setTargetConfig(const BroadcastTargetConfig& cfg) noexcept {
        target_ = cfg;
    }

    void setUserLockedMask(bool lockEq, bool lockDynamics, bool lockImager, bool lockLimiter) noexcept {
        lockEq_ = lockEq;
        lockDynamics_ = lockDynamics;
        lockImager_ = lockImager;
        lockLimiter_ = lockLimiter;
    }

    bool loadOnnxModel(const std::string& path) noexcept {
        const bool ok = onnxEngine_.loadModel(path);
        workingStatus_.neuralModelLoaded = ok;
        workingStatus_.fallbackActive = !ok;
        workingStatus_.backendName.set(onnxEngine_.name());
        workingStatus_.lastDecision.set(ok ? "ONNX neural model active" : onnxEngine_.getLastStatus().c_str());
        statusTripleBuffer_.write(workingStatus_);
        return ok;
    }

    void unloadOnnxModel() noexcept {
        onnxEngine_.unloadModel();
        workingStatus_.neuralModelLoaded = false;
        workingStatus_.fallbackActive = true;
        workingStatus_.backendName.set(onnxEngine_.name());
        workingStatus_.lastDecision.set("ONNX unloaded; using Rule-Based Baseline");
        statusTripleBuffer_.write(workingStatus_);
    }

    // Background thread evaluation step: evaluates telemetry, applies hysteresis & smooth convergence,
    // guards against silence or NaN/Inf telemetry, and publishes lock-free triple-buffered snapshots.
    void step(const AnalysisSnapshot& snap, const MasteringChainSettings& userBaseline) noexcept {
        baselineSettings_ = userBaseline;
        const bool isEn = enabled_.load(std::memory_order_acquire);
        workingStatus_.enabled = isEn;

        if (!isEn) {
            workingStatus_.lastDecision.set("AI Adaptive paused (manual control)");
            statusTripleBuffer_.write(workingStatus_);
            return;
        }

        if (!snap.valid || !std::isfinite(snap.loudness.shortTermLufs) ||
            !std::isfinite(snap.loudness.truePeakDb) || !std::isfinite(snap.loudness.rmsDb)) {
            workingStatus_.lastDecision.set("Invalid telemetry; holding last valid parameters");
            statusTripleBuffer_.write(workingStatus_);
            return;
        }

        if (snap.loudness.shortTermLufs < -54.0f && snap.loudness.rmsDb < -56.0f) {
            workingStatus_.silenceGated = true;
            workingStatus_.lastDecision.set("Silence gated (<-54 LUFS); holding current settings");
            statusTripleBuffer_.write(workingStatus_);
            return;
        }
        workingStatus_.silenceGated = false;

        AIInferenceResult result = onnxEngine_.isNeuralModelLoaded()
            ? onnxEngine_.infer(snap, target_, userBaseline)
            : baselineEngine_.infer(snap, target_, userBaseline);

        if (!result.success) {
            workingStatus_.fallbackActive = true;
            workingStatus_.lastDecision.set("Inference fallback: holding last valid DSP state");
            statusTripleBuffer_.write(workingStatus_);
            return;
        }

        workingStatus_.neuralModelLoaded = onnxEngine_.isNeuralModelLoaded();
        workingStatus_.fallbackActive = result.usedFallback || !workingStatus_.neuralModelLoaded;
        workingStatus_.backendName.set(result.backendName.c_str());
        workingStatus_.confidence = result.confidence;

        if (result.confidence < 0.35f) {
            workingStatus_.lastDecision.set("Low confidence; holding");
            statusTripleBuffer_.write(workingStatus_);
            return;
        }

        const float rate = std::clamp(target_.adaptationSpeed, 0.05f, 0.65f);
        auto approach = [rate](float cur, float tgt, float maxStep) noexcept -> float {
            const float delta = std::clamp((tgt - cur) * rate, -maxStep, maxStep);
            return cur + delta;
        };

        auto& cur = activeSettings_;
        const auto& sug = result.suggestedSettings;

        if (!lockEq_) {
            for (size_t i = 0; i < 7; ++i) {
                cur.eq.bands[i].gainDb = approach(cur.eq.bands[i].gainDb, sug.eq.bands[i].gainDb, 0.45f);
            }
            cur.dynamicEq.lowMid.rangeDb = approach(cur.dynamicEq.lowMid.rangeDb, sug.dynamicEq.lowMid.rangeDb, 0.5f);
            cur.dynamicEq.highMid.rangeDb = approach(cur.dynamicEq.highMid.rangeDb, sug.dynamicEq.highMid.rangeDb, 0.5f);
        }

        if (!lockDynamics_) {
            cur.multiband.low.thresholdDb = approach(cur.multiband.low.thresholdDb, sug.multiband.low.thresholdDb, 0.7f);
            cur.multiband.low.ratio = approach(cur.multiband.low.ratio, sug.multiband.low.ratio, 0.15f);
            cur.multiband.high.thresholdDb = approach(cur.multiband.high.thresholdDb, sug.multiband.high.thresholdDb, 0.7f);
            cur.broadband.thresholdDb = approach(cur.broadband.thresholdDb, sug.broadband.thresholdDb, 0.7f);
            cur.broadband.ratio = approach(cur.broadband.ratio, sug.broadband.ratio, 0.15f);
            cur.glue.thresholdDb = approach(cur.glue.thresholdDb, sug.glue.thresholdDb, 0.6f);
            cur.glue.ratio = approach(cur.glue.ratio, sug.glue.ratio, 0.15f);
            cur.exciter.drive = approach(cur.exciter.drive, sug.exciter.drive, 0.04f);
            cur.exciter.mix = approach(cur.exciter.mix, sug.exciter.mix, 0.03f);
        }

        if (!lockImager_) {
            cur.imager.stereoWidth = approach(cur.imager.stereoWidth, sug.imager.stereoWidth, 0.05f);
            cur.imager.monoMakerHz = approach(cur.imager.monoMakerHz, sug.imager.monoMakerHz, 5.0f);
        }

        if (!lockLimiter_) {
            cur.limiter.driveDb = approach(cur.limiter.driveDb, sug.limiter.driveDb, 0.5f);
            cur.limiter.ceilingDb = sug.limiter.ceilingDb;
            cur.limiter.emergencyLimiter = true;
            cur.outputGainDb = approach(cur.outputGainDb, sug.outputGainDb, 0.35f);
        }

        settingsTripleBuffer_.write(cur);
        settingsVersion_.fetch_add(1, std::memory_order_release);

        ++workingStatus_.cycleCount;
        workingStatus_.lastDecision.set(result.issueSummary.c_str());
        statusTripleBuffer_.write(workingStatus_);
    }

    uint64_t getSettingsVersion() const noexcept {
        return settingsVersion_.load(std::memory_order_acquire);
    }

    // Single consumer read for settings (Wait-free triple buffer)
    MasteringChainSettings getPublishedSettings() const noexcept {
        return settingsTripleBuffer_.read();
    }

    // Direct worker-thread access when the control loop runs on the same thread as step()
    const MasteringChainSettings& getWorkingSettings() const noexcept {
        return activeSettings_;
    }

    // Single GUI reader for status (Wait-free triple buffer)
    AdaptiveControllerStatus getStatus() const noexcept {
        return statusTripleBuffer_.read();
    }

private:
    std::atomic<bool> enabled_{ true };
    bool lockEq_ = false;
    bool lockDynamics_ = false;
    bool lockImager_ = false;
    bool lockLimiter_ = false;

    BroadcastTargetConfig target_;
    MasteringChainSettings baselineSettings_;
    MasteringChainSettings activeSettings_;

    mutable WaitFreeTripleBuffer<MasteringChainSettings> settingsTripleBuffer_;
    mutable WaitFreeTripleBuffer<AdaptiveControllerStatus> statusTripleBuffer_;
    std::atomic<uint64_t> settingsVersion_{ 0 };

    RuleBasedBaselineEngine baselineEngine_;
    OnnxRuntimeEngine onnxEngine_;
    AdaptiveControllerStatus workingStatus_;
};

} // namespace ai_master
