# AI Adaptive Architecture & ONNX Integration

## 1. Execution Model (Zero Audio-Thread Blocking)

Both the native C++ plugin and the browser studio isolate AI inference, FFT/LUFS analysis, and DSP coefficient preparation completely from the real-time audio callback:

- **Native C++ (`Native/Source/AI/AdaptiveBroadcastController.h`):** Runs on the dedicated low-priority `juce::Thread` (`AIMasterBackgroundAnalyzer`). Reads telemetry from `outputAnalyzer_.getWorkingSnapshot()`, evaluates `OnnxRuntimeEngine` (if a validated `.onnx` model is loaded) or `RuleBasedBaselineEngine`, builds immutable `PreparedChainSnapshot` coefficients off the audio thread, and publishes updates via separate SPSC `WaitFreeTripleBuffer` channels:
  1. `settingsTripleBuffer_` (`MasteringChainSettings` POD): AI writer -> single control consumer.
  2. `statusTripleBuffer_` (`AdaptiveControllerStatus` with fixed-size `FixedText<N>`, zero `std::string` heap allocations): AI writer -> GUI thread reader.
  3. `chainTripleBuffer_` (`PreparedChainSnapshot` POD in `PluginProcessor`): control thread writer -> audio thread reader.
- **Browser App (`src/ai/LiveBroadcastAI.ts` & `src/ai/onnxInterface.ts`):** Runs asynchronously every `300 ms` off the AudioWorklet thread and dispatches smoothed targets via `workletNode.port.postMessage`.

## 2. Concurrency & ONNX Session Synchronization

`Native/Source/AI/OnnxRuntimeEngine.h` protects all `Ort::Session` lifecycle and inference calls with `std::mutex sessionMutex_` and atomic `modelLoaded_`:
- `loadModel()`, `unloadModel()`, and `infer()` are **never** invoked from `processBlock()`.
- Unloading or failing validation safely reverts `modelLoaded_` to `false` and automatically routes `infer()` to `RuleBasedBaselineEngine`.

## 3. Shared ONNX Tensor Contract

| Environment | Neural Engine | Fallback Engine | Status |
|---|---|---|---|
| **Browser** | `OnnxRuntimeWebBackend` (`onnxruntime-web` WASM) | `RuleBasedBaselineEngine` | Supports uploading user `.onnx` models; automatic rule-based fallback |
| **Native C++** | `OnnxRuntimeEngine` (`HAS_ONNXRUNTIME`) | `RuleBasedBaselineEngine` | Compiles cleanly with or without ONNX Runtime C++ SDK; automatic fallback |

> **Honesty Note:** No trained `.onnx` neural weights file is supplied in this repository. All default adaptive mastering and broadcast behavior runs on the deterministic `RuleBasedBaselineEngine`.

- **Input Tensor:** `float32[1, 24]` normalized acoustic/loudness/spectral features (Momentary/Short-Term/Integrated LUFS, LRA, True Peak, Crest Factor, Correlation, M/S ratio, sub/bass/low-mid/mid/presence/brilliance/air bands, spectral tilt, target LUFS delta, ceiling delta).
- **Output Tensor:** `float32[>=14]` (reserved `[1, 32]`) bounded delta offsets mapped onto Parametric EQ, Dynamic EQ, Multiband Threshold, Broadband Threshold, Glue Threshold, Exciter Mix, Stereo Width, Mono Maker Hz, Limiter Drive, and Output Gain.

## 4. Safety Guards

1. **Silence Gate (`< -54 LUFS`):** Holds current parameters so noise floors are never boosted during broadcast pauses.
2. **Telemetry Sanity Guard:** Rejects `NaN` / `Inf` frames and retains the last valid DSP state.
3. **Max-Delta Step Clamping & Rate Smoothing:** Bounds per-cycle adjustments (`0.1–0.7 dB` / `2–5%`) to avoid pumping or audible jumps.
4. **User Override Locks & Bypass Respect:** Respects manual bypass, module enable flags, limiter ceiling/lookahead, and emergency safety limiter settings.
