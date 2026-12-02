# Live Broadcast Processing Guide

## 1. Browser Live Broadcast Mode

Open the **Live Broadcast** tab in the top navigation bar:

1. **Select Hardware Input & Channel Routing:**
   - Choose your microphone or audio interface from the device selector.
   - Choose channel routing: `Ch 1+2 (Stereo)`, `Ch 1 (Mono L)` (common for single-mic interfaces on input 1), or `Ch 2 (Mono R)`.
   - Click **Start Live Mic / Interface**. Note that **Monitor Muted (No Feedback)** defaults to muted when using a live mic so speakers do not feed back into your microphone.
2. **Optional Offline Testing Stream:**
   - Click **Broadcast Demo Feed (Loop)** to test continuous broadcast metering, presets, and AI adaptation using generated program audio without a microphone.
3. **Broadcast Presets (Starting Points):**
   - **Speech / Podcast** (`-16.0 LUFS / -1.5 dBTP`)
   - **Radio Broadcast** (`-13.0 LUFS / -1.0 dBTP`)
   - **Live Music** (`-14.0 LUFS / -1.0 dBTP`)
   - **Vocal + Music** (`-15.0 LUFS / -1.0 dBTP`)
   - **Karaoke Streaming** (`-14.0 LUFS / -1.0 dBTP`)
   - **General Online Streaming** (`-16.0 LUFS / -1.0 dBTP`)
4. **Adaptive AI & ONNX Model Loading:**
   - Toggle **AI Adaptive: ON/OFF** for hands-free loudness and tonal balancing.
   - Optionally click **Load .onnx** to run a custom `[1, 24]` ONNX model via `onnxruntime-web`; otherwise the badge clearly reports `Engine: Rule-Based Fallback`.
5. **Safety & Latency Controls:**
   - **Emergency Limiter: ARMED** enforces a final `-0.3 dBFS` ceiling safeguard even if limiter drive or input gain spikes unexpectedly.
   - **Processing Active / BYPASSED** toggles full chain bypass cleanly.
   - **Quality & Lookahead:** Choose `Low Latency Live (< 0.6 ms)` for zero-feel monitoring or `Balanced Broadcast (1.3 ms TP)` / `High Precision Mastering (2.2 ms TP)` for true-peak broadcast compliance.

## 2. Native VST3 & Standalone Broadcast Routing (Windows 11)

- **OBS Studio / Reaper / DAW:** Insert `AI Mastering Studio.vst3` on your Master / Broadcast bus.
- **Standalone (`AI Mastering Studio.exe`):** Click **Audio I/O...** in the top bar to choose your ASIO/WASAPI input interface, active input channels, sample rate (`44.1 / 48 / 88.2 / 96 kHz`), and buffer size.
