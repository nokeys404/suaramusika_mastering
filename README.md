# AI Mastering Studio — Real-Time Broadcast & Native VST3

AI Mastering Studio is a hybrid browser mastering + continuous live broadcast DSP console paired with a native JUCE 8 / C++20 VST3 and Standalone Windows project under `Native/`.

## Repository Layout

- `src/` — Browser React + TypeScript + Web Audio AudioWorklet application
  - `src/audio/workletCode.ts` — Real-time AudioWorklet DSP chain (Dynamic EQ, 3-band LR4 Multiband, Broadband Comp, Glue Comp, Harmonic Exciter, M/S Imager + Mono Maker, Soft Clipper, Lookahead 4x True-Peak Limiter, Emergency Safety Limiter, BS.1770 LUFS + Correlation metering)
  - `src/audio/MasteringEngine.ts` — Web Audio routing, stereo/mono L/R live hardware input routing, Reference A/B loudness matching, 24-bit offline WAV export
  - `src/ai/` — `MasteringAI.ts`, `LiveBroadcastAI.ts`, `onnxInterface.ts` (`onnxruntime-web` `.onnx` model loader + rule-based baseline fallback), and presets (`presets.ts`)
  - `src/tests/mastering.test.ts` — Automated TypeScript DSP/AI test suite
- `Native/` — Native JUCE 8 / C++20 VST3 & Standalone plugin source tree
  - `Native/CMakeLists.txt` — Builds `AIMasteringStudio` (VST3 + Standalone), `AIMasterDspTests`, and `AIMasterStabilityTest`
  - `Native/Source/DSP/` — Zero-allocation POD DSP modules + off-audio-thread `PreparedChainSnapshot` builder (`MasteringChain.h`)
  - `Native/Source/Analysis/` — ITU-R BS.1770-4 `LoudnessMeter.h` & lock-free `RealtimeAnalyzer.h`
  - `Native/Source/AI/` — `AIBackend.h`, `RuleBasedBaselineEngine.h`, `OnnxRuntimeEngine.h`, `AdaptiveBroadcastController.h`
  - `Native/Source/PluginProcessor.{h,cpp}` & `PluginEditor.{h,cpp}` — Wait-free triple-buffered JUCE AudioProcessor + AsyncUpdater latency reporting + Standalone Audio I/O selector
  - `Native/Tests/` — `DspUnitTests.cpp` and `LongDurationStabilityTest.cpp` (accelerated + `--wall-clock` real-time mode)
- `.github/workflows/windows-build.yml` — Automated Windows 11 x64 VS 2022 CI workflow building VST3, Standalone, and native test executables

## Running Browser App & Automated Tests

```bash
npm install
npm run dev       # Vite / Express dev server on port 3000
npm run build     # Production build check
npx tsx src/tests/mastering.test.ts
```

## Native C++ Tests (Linux / macOS / Windows)

```bash
g++ -std=c++20 -O2 -Wall -Wextra -pthread -INative/Source Native/Tests/DspUnitTests.cpp -o DspUnitTests && ./DspUnitTests
g++ -std=c++20 -O2 -Wall -Wextra -pthread -INative/Source Native/Tests/LongDurationStabilityTest.cpp -o LongDurationStabilityTest
./LongDurationStabilityTest --wall-clock --seconds 5    # Real-time wall-clock pacing check
./LongDurationStabilityTest                             # Accelerated 2-hour sample stream soak
```

For Windows 11 VST3 & Standalone compilation, CI artifacts, hardware host testing, and the 2-hour wall-clock protocol, see [`BUILD_WINDOWS.md`](./BUILD_WINDOWS.md).
