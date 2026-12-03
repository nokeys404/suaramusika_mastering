# Building & Validating Native VST3 & Standalone on Windows 11

This guide documents how to compile `Native/` into a native Windows 11 VST3 plugin (`AI Mastering Studio.vst3`) and Standalone application (`AI Mastering Studio.exe`), run automated CI builds, and execute physical host/hardware validation.

> **Honesty Note:** Windows MSVC / Visual Studio 2022 compilation, GitHub Actions `windows-2022` execution, and physical Windows DAW/OBS/ASIO hardware testing have **not** been executed in this cloud Linux container. Execute the automated workflow or local build steps below on Windows 11.

## 1. Automated CI Build (GitHub Actions)

The repository includes [`.github/workflows/windows-build.yml`](./.github/workflows/windows-build.yml), which runs on `windows-2022` with Visual Studio 2022 (`x64`):
- Configures CMake with `-G "Visual Studio 17 2022" -A x64 -DBUILD_JUCE_PLUGIN=ON -DCOPY_VST3_AFTER_BUILD=OFF` (fetching JUCE `8.0.4`).
- Builds `AIMasteringStudio_VST3`, `AIMasteringStudio_Standalone`, `AIMasterDspTests`, and `AIMasterStabilityTest` in `Release`.
- Executes `AIMasterDspTests.exe` and `AIMasterStabilityTest.exe --wall-clock --seconds 5`.
- Verifies all four Release binaries exist and uploads `.vst3`, `.exe`, test binaries, and `ci-logs/` as workflow artifacts (`ai-mastering-studio-windows-x64-release`).

## 2. Local Prerequisites (Windows 11)

1. **Visual Studio 2022** (Community, Professional, or Enterprise) with **Desktop development with C++** and Windows 11 SDK.
2. **CMake 3.22+** and **Git** (used by `FetchContent` to download JUCE `8.0.4`, or pass `-DJUCE_DIR=C:/path/to/JUCE`).
3. *(Optional)* **ONNX Runtime C++ SDK** (`onnxruntime-win-x64-*`) for native `.onnx` neural inference.

## 3. Local Build Commands (PowerShell)

### Standard Build (Rule-Based Adaptive Engine)

```powershell
cmake -B Native/build -S Native -G "Visual Studio 17 2022" -A x64
cmake --build Native/build --config Release --parallel
```

To copy the VST3 bundle automatically into `C:\Program Files\Common Files\VST3\` (requires an Administrator PowerShell prompt), pass `-DCOPY_VST3_AFTER_BUILD=ON`.

### Build With Optional ONNX Runtime C++ SDK

```powershell
cmake -B Native/build -S Native -G "Visual Studio 17 2022" -A x64 `
  -DENABLE_ONNXRUNTIME=ON `
  -DONNXRUNTIME_DIR="C:/sdk/onnxruntime-win-x64-1.20.1"
cmake --build Native/build --config Release --parallel
```

*(Copy `onnxruntime.dll` from `ONNXRUNTIME_DIR/lib/` alongside `AI Mastering Studio.exe` and into `AI Mastering Studio.vst3/Contents/x86_64-win/`).*

### Output Artifacts

- **VST3 Plugin:** `Native/build/AIMasteringStudio_artefacts/Release/VST3/AI Mastering Studio.vst3`
- **Standalone App:** `Native/build/AIMasteringStudio_artefacts/Release/Standalone/AI Mastering Studio.exe`
- **C++ Unit Tests:** `Native/build/Release/AIMasterDspTests.exe`
- **C++ Stability Test:** `Native/build/Release/AIMasterStabilityTest.exe`

---

## 4. Real Host & Hardware Validation Plan (Windows 11 Manual Checklist)

Run `AIMasterDspTests.exe` first, then complete and log each physical host test below before production deployment:

| # | Test Case | Procedure | Pass Criteria |
|---|---|---|---|
| **H1** | **Reaper VST3** | Load `AI Mastering Studio.vst3` on master/live track; feed stereo mix + live monitor input | Zero dropouts, clean bypass toggle, meters match Reaper master, latency compensation (`PDC`) aligns with `limiterLookaheadMs` |
| **H2** | **2nd VST3 Host (Cubase / Studio One / FL Studio)** | Insert `AI Mastering Studio.vst3` on main bus; automate EQ, Limiter Ceiling, Mono Maker, and Lookahead | Zero clicks/zipper noise during automation; host latency updates cleanly on lookahead toggle |
| **H3** | **OBS Studio VST3** | Route OBS Audio Input Capture -> VST 2/3 host bridge or Reaper/Standalone loopback -> OBS output | Continuous broadcast leveling without clipping (`<= -1.0 dBTP`) and consistent Speech/Broadcast loudness |
| **H4** | **WASAPI & ASIO Drivers** | Launch `AI Mastering Studio.exe` -> **Audio I/O...**; test WASAPI Exclusive/Shared and native ASIO driver | Clean audio throughput with 0 buffer underruns |
| **H5** | **USB Interface & Live Mic** | Connect USB audio interface; test live condenser/dynamic mic (mono ch 1) + line music input (ch 1–2) | Smooth vocal + music mastering with zero self-oscillation or feedback |
| **H6** | **Sample Rate & Buffer Switches** | Switch live between `44.1 kHz`, `48 kHz`, `96 kHz` and buffers `64`, `128`, `256`, `512`, `1024` | Audio recovers immediately; K-weighting, crossovers, and lookahead delay rescale without glitches |
| **H7** | **Audio Device Hotplug** | Disconnect and reconnect USB interface while Standalone is running; re-open **Audio I/O...** | Zero crash or deadlock; analyzer FIFO recovers cleanly |
| **H8** | **Preset, AI Adaptive & State Save/Restore** | Switch all 6 broadcast presets, toggle AI Adaptive + Bypass, save DAW project, close & reopen | Exact APVTS parameter state, preset selection, and meter behavior restored identically |

## 5. Wall-Clock Continuous 2-Hour Stream Verification Protocol

Accelerated sample-stream testing does **not** replace wall-clock streaming tests. Run both:

1. **Headless C++ Real-Time Wall-Clock Run (2 hours) with Bounded Miss Diagnostics:**
   ```powershell
   .\Native\build\Release\AIMasterStabilityTest.exe --wall-clock --seconds 7200 --diag-csv wallclock_2h_diag.csv > wallclock_2h.log
   ```
   - On Windows 11, `--wall-clock` requests MMCSS `"Pro Audio"` (`Avrt.dll` + `AVRT_PRIORITY_CRITICAL`, falling back to `THREAD_PRIORITY_HIGHEST`), disables `ThreadPowerThrottling` (EcoQoS) on the audio thread, lowers the background FFT/AI thread to `THREAD_PRIORITY_BELOW_NORMAL`, and prints the explicit `ACTIVE`/`FAILED(err=...)` result for each API call.
   - To A/B compare against Windows default normal priority, pass `--no-rt-priority`.
   - Every deadline miss (`cbMs > blockBudgetMs`) is counted unconditionally (`dspDeadlineMisses`, never capped) and up to 256 diagnostic records (plus overflow count, `WorstCallback`, and `WorstSync`) are captured into preallocated memory strictly outside `[cbStart, cbEnd]` with explicit measurement scopes (`cb_wall_ms`/`dsp_wall_ms`/`snap_apply_ms`/`fifo_push_ms` inside callback; `audio_thread_cpu_ms`/`audio_thread_cycles_or_ns` bracketing callback on the audio thread; `proc_page_fault_delta_since_sample` process-wide since last 1s or miss sample), then printed and written to `--diag-csv` only after `worker.join()`.
   - Verify exit code `0` (`Final Verdict: PASS`): `DSP/Callback deadline misses: 0`, `Non-finite samples: 0`, `Session Max Sample Peak <= -0.28 dBFS`, `Session Max True Peak <= 0.0 dBTP`, valid non-zero Windows RSS (`growth <= 16384 KB`), and `OS-only schedule overruns <= 1.0%`.
2. **Live Standalone / Host 2-Hour Stream:**
   Stream continuous live interface/program audio through `AI Mastering Studio.exe` or Reaper + `AI Mastering Studio.vst3` for 120 minutes at `48 kHz / 256 samples`. Monitor Task Manager private working set memory at `t = 0, 30, 60, 90, 120 min`, Windows audio dropouts/glitches, True Peak ceiling, and Integrated LUFS stability.
