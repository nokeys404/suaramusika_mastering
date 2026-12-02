# DSP Signal Chain & Real-Time Thread Architecture

## 1. 11-Stage Mastering & Broadcast Pipeline

Both the native C++ `ai_master::MasteringChain` (`Native/Source/DSP/MasteringChain.h`) and the browser `AudioWorkletProcessor` (`src/audio/workletCode.ts`) execute the same signal chain:

1. **Input Gain** (`SmoothParam` ramp, `-24 dB` to `+24 dB`)
2. **7-Band Parametric EQ** (`ParametricEQ.h` — HPF, Low Punch, Low-Mid Cut, Mid, Presence, High-Mid, Air Shelf; 512-sample dual-biquad output crossfade when coefficients update)
3. **2-Band Dynamic EQ** (`DynamicEQ.h` — Bandpass sidechain detectors at `235 Hz` and `3.8 kHz` interpolating a precomputed 17-entry peaking filter LUT; zero transcendental math on the audio thread)
4. **3-Band Multiband Compressor** (`MultibandCompressor.h` — 4th-order Linkwitz-Riley LR4 crossovers at `135 Hz` & `2.8 kHz` summing flat within `+/-0.15 dB`, independent band envelopes & GR metering)
5. **Broadband Compressor** (`BroadbandCompressor.h` — Soft-knee stereo-linked leveling compressor)
6. **Glue Compressor** (`GlueCompressor.h` — Smooth bus compressor with parallel wet/dry mix)
7. **Harmonic Exciter** (`HarmonicExciter.h` — High-pass crossover feeding asymmetric `tanh` waveshaping + DC blocker to synthesize 2nd & 3rd upper harmonics)
8. **Stereo Imager & Mono Maker** (`StereoImager.h` — Mid/Side width matrix plus LR4 low-frequency Mono Maker with 512-sample crossover crossfading on `monoMakerHz` automation)
9. **Soft Clipper** (`SoftClipper.h` — Smooth knee saturation shaving fast transients ahead of the limiter)
10. **Lookahead True-Peak Limiter + Emergency Safety Limiter** (`LookaheadLimiter.h` — Preallocated circular lookahead delay buffer with smoothed fractional delay pointer, 4x Lanczos-3 windowed-sinc True Peak detector, brickwall ceiling enforcement, plus independent `-0.3 dBFS` Emergency Safety Limiter)
11. **Output Gain + Final Safety Trim** (`SmoothParam` ramp, `-12 dB` to `+12 dB`)

## 2. Phase 3 Real-Time Audio Thread Guarantees

`AIMasteringAudioProcessor::processBlock()` (`Native/Source/PluginProcessor.cpp`) enforces strict real-time safety:

- **Zero coefficient/transcendental math in `processBlock()`:**
  All biquad coefficients (`std::sin`, `std::cos`, `std::pow`), envelope time constants (`std::exp`), Dynamic EQ 17-entry LUTs, and gain factors are precomputed strictly on the background control thread inside `MasteringChain::prepareSnapshot()`.
- **Immutable `PreparedChainSnapshot` + `WaitFreeTripleBuffer<T>`:**
  `APVTS::Listener::parameterChanged()` sets `userParamsDirty_` and wakes the control thread via `notify()`. The control thread merges user settings + AI adaptations, builds an immutable `PreparedChainSnapshot`, and commits it into `chainTripleBuffer_` (`WaitFreeTripleBuffer`, strict single-writer / single-reader ownership). `processBlock()` calls `chainTripleBuffer_.tryReadLatest()` and `dspChain_.applyPreparedSnapshot()`, which only updates POD targets and triggers click-free crossfades.
- **Zero heap allocations or mutex locks in `processBlock()`:**
  All ring buffers, LUTs, meters, and `FixedText` strings are fixed-size POD structs. Meter telemetry (`meterTripleBuffer_`) and audio FIFO (`LockFreeAudioFifo`) are wait-free SPSC structures.
- **Message-Thread Latency Reporting:**
  When `snap.expectedLatencySamples` changes, the control thread stores `pendingHostLatency_` and calls `triggerAsyncUpdate()` (`juce::AsyncUpdater`), so `setLatencySamples()` is always invoked cleanly on the JUCE Message Thread (`handleAsyncUpdate()`).

## 3. Metering & Loudness Calibration (`LoudnessMeter.h`)

- **K-Weighting:** Sample-rate-invariant bilinear transform for ITU-R BS.1770-4 Stage 1 (`+4 dB` high shelf) and Stage 2 (`38.1 Hz` RLB high-pass).
- **Momentary & Short-Term LUFS:** `400 ms` (`4 x 100 ms`) and `3.0 s` (`30 x 100 ms`) sliding energy windows.
- **Integrated LUFS:** Bounded 761-bin histogram implementing absolute `-70 LUFS` and relative `-10 LU` gating in O(1) memory across arbitrarily long streams.
- **Loudness Range (LRA):** EBU Tech 3342 10th-to-95th percentile with `-20 LU` relative gating.
- **True Peak (`dBTP`) & Crest Factor:** 8-tap Lanczos-3 4x polyphase FIR True Peak detection; per-100ms sub-block `subBlockTruePeak_ - rmsDb` ensures accurate Crest Factor independent of host block size.
