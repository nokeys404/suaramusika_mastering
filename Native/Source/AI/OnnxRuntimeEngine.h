#pragma once
#include "AIBackend.h"
#include "RuleBasedBaselineEngine.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>

#ifdef HAS_ONNXRUNTIME
#include <onnxruntime_cxx_api.h>
#endif

namespace ai_master {

// Optional ONNX Runtime neural inference backend.
// Thread-safety contract:
//  - loadModel(), unloadModel(), and infer() synchronize access to Ort::Session via sessionMutex_.
//  - NEVER invoked from the real-time audio callback (processBlock()). Only called from UI / AI worker threads.
//  - Validates [1, 24] float32 input -> [>=14] float32 parameter deltas, falling back safely to RuleBasedBaselineEngine.
class OnnxRuntimeEngine : public IAIBackend {
public:
    const char* name() const noexcept override {
        return modelLoaded_.load(std::memory_order_acquire)
            ? "ONNX Runtime Neural Model"
            : "ONNX Unavailable (Rule-Based Fallback)";
    }

    bool isNeuralModelLoaded() const noexcept override {
        return modelLoaded_.load(std::memory_order_acquire);
    }

    bool loadModel(const std::string& filePath) noexcept {
        std::lock_guard<std::mutex> lock(sessionMutex_);
#ifdef HAS_ONNXRUNTIME
        try {
            if (filePath.empty()) {
                session_.reset();
                modelLoaded_.store(false, std::memory_order_release);
                lastStatus_ = "Empty model path";
                return false;
            }
            Ort::SessionOptions opts;
            opts.SetIntraOpNumThreads(1);
            opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
#ifdef _WIN32
            std::wstring wpath(filePath.begin(), filePath.end());
            auto nextSession = std::make_unique<Ort::Session>(env_, wpath.c_str(), opts);
#else
            auto nextSession = std::make_unique<Ort::Session>(env_, filePath.c_str(), opts);
#endif
            if (nextSession->GetInputCount() == 0 || nextSession->GetOutputCount() == 0) {
                modelLoaded_.store(false, std::memory_order_release);
                lastStatus_ = "ONNX model missing input/output tensors";
                return false;
            }
            session_ = std::move(nextSession);
            modelLoaded_.store(true, std::memory_order_release);
            modelPath_ = filePath;
            lastStatus_ = "ONNX model loaded";
            return true;
        } catch (const std::exception& e) {
            session_.reset();
            modelLoaded_.store(false, std::memory_order_release);
            lastStatus_ = std::string("ONNX load failed: ") + e.what();
            return false;
        } catch (...) {
            session_.reset();
            modelLoaded_.store(false, std::memory_order_release);
            lastStatus_ = "ONNX load failed (unknown error)";
            return false;
        }
#else
        (void)filePath;
        modelLoaded_.store(false, std::memory_order_release);
        lastStatus_ = "ONNX Runtime C++ SDK not linked; using Rule-Based fallback";
        return false;
#endif
    }

    void unloadModel() noexcept {
        std::lock_guard<std::mutex> lock(sessionMutex_);
#ifdef HAS_ONNXRUNTIME
        session_.reset();
#endif
        modelLoaded_.store(false, std::memory_order_release);
        modelPath_.clear();
        lastStatus_ = "Unloaded (Rule-Based fallback active)";
    }

    std::string getLastStatus() const {
        std::lock_guard<std::mutex> lock(sessionMutex_);
        return lastStatus_;
    }

    AIInferenceResult infer(const AnalysisSnapshot& analysis,
                            const BroadcastTargetConfig& target,
                            const MasteringChainSettings& baseline) noexcept override {
#ifdef HAS_ONNXRUNTIME
        std::lock_guard<std::mutex> lock(sessionMutex_);
        if (modelLoaded_.load(std::memory_order_acquire) && session_) {
            try {
                auto feat = FeatureVector24::extract(analysis, target);
                if (!FeatureVector24::isValidFeatureArray(feat.data)) {
                    auto fb = fallback_.infer(analysis, target, baseline);
                    fb.usedFallback = true;
                    return fb;
                }

                std::array<int64_t, 2> inShape{ 1, 24 };
                Ort::MemoryInfo memInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
                Ort::Value inputTensor = Ort::Value::CreateTensor<float>(
                    memInfo, feat.data.data(), feat.data.size(), inShape.data(), inShape.size());

                Ort::AllocatorWithDefaultOptions alloc;
                auto inName = session_->GetInputNameAllocated(0, alloc);
                auto outName = session_->GetOutputNameAllocated(0, alloc);
                const char* inputNames[] = { inName.get() };
                const char* outputNames[] = { outName.get() };

                auto outputs = session_->Run(Ort::RunOptions{ nullptr }, inputNames, &inputTensor, 1, outputNames, 1);
                if (!outputs.empty() && outputs[0].IsTensor()) {
                    const float* raw = outputs[0].GetTensorData<float>();
                    auto info = outputs[0].GetTensorTypeAndShapeInfo();
                    if (info.GetElementCount() >= 14) {
                        bool ok = true;
                        for (size_t i = 0; i < 14; ++i) {
                            if (!std::isfinite(raw[i])) { ok = false; break; }
                        }
                        if (ok) {
                            AIInferenceResult res;
                            res.success = true;
                            res.usedFallback = false;
                            res.backendName = "ONNX Runtime Neural Model";
                            res.confidence = 0.90f;
                            res.issueSummary = "ONNX neural adaptive mapping applied";
                            res.suggestedSettings = baseline;
                            res.suggestedSettings.eq.bands[1].gainDb = std::clamp(baseline.eq.bands[1].gainDb + raw[0] * 3.0f, -6.0f, 6.0f);
                            res.suggestedSettings.eq.bands[2].gainDb = std::clamp(baseline.eq.bands[2].gainDb + raw[1] * 3.0f, -6.0f, 6.0f);
                            res.suggestedSettings.eq.bands[4].gainDb = std::clamp(baseline.eq.bands[4].gainDb + raw[2] * 3.0f, -6.0f, 6.0f);
                            res.suggestedSettings.eq.bands[6].gainDb = std::clamp(baseline.eq.bands[6].gainDb + raw[3] * 3.0f, -6.0f, 6.0f);
                            res.suggestedSettings.dynamicEq.lowMid.rangeDb = std::clamp(baseline.dynamicEq.lowMid.rangeDb + raw[4] * 3.0f, -9.0f, 0.0f);
                            res.suggestedSettings.dynamicEq.highMid.rangeDb = std::clamp(baseline.dynamicEq.highMid.rangeDb + raw[5] * 3.0f, -9.0f, 0.0f);
                            res.suggestedSettings.multiband.low.thresholdDb = std::clamp(baseline.multiband.low.thresholdDb + raw[6] * 4.0f, -36.0f, -8.0f);
                            res.suggestedSettings.broadband.thresholdDb = std::clamp(baseline.broadband.thresholdDb + raw[7] * 4.0f, -36.0f, -8.0f);
                            res.suggestedSettings.glue.thresholdDb = std::clamp(baseline.glue.thresholdDb + raw[8] * 4.0f, -32.0f, -6.0f);
                            res.suggestedSettings.exciter.mix = std::clamp(baseline.exciter.mix + raw[9] * 0.25f, 0.0f, 0.6f);
                            res.suggestedSettings.imager.stereoWidth = std::clamp(baseline.imager.stereoWidth + raw[10] * 0.3f, 0.5f, 1.5f);
                            res.suggestedSettings.imager.monoMakerHz = std::clamp(baseline.imager.monoMakerHz + raw[11] * 40.0f, 40.0f, 180.0f);
                            res.suggestedSettings.limiter.driveDb = std::clamp(baseline.limiter.driveDb + raw[12] * 4.0f, 0.0f, 10.0f);
                            res.suggestedSettings.outputGainDb = std::clamp(baseline.outputGainDb + raw[13] * 3.0f, -8.0f, 4.0f);
                            return res;
                        }
                    }
                }
            } catch (...) {
                // Fall through cleanly to rule-based fallback
            }
        }
#endif
        auto fb = fallback_.infer(analysis, target, baseline);
        fb.usedFallback = true;
        return fb;
    }

private:
    mutable std::mutex sessionMutex_;
    std::atomic<bool> modelLoaded_{ false };
    std::string modelPath_;
    std::string lastStatus_ = "No ONNX model loaded (Rule-Based fallback active)";
    RuleBasedBaselineEngine fallback_;

#ifdef HAS_ONNXRUNTIME
    Ort::Env env_{ ORT_LOGGING_LEVEL_WARNING, "AIMasteringStudio" };
    std::unique_ptr<Ort::Session> session_;
#endif
};

} // namespace ai_master
