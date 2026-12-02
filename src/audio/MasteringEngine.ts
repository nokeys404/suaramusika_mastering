import { MASTERING_WORKLET_CODE } from './workletCode';
import {
  InputChannelMode,
  LiveTelemetry,
  MasteringChainParams,
  MonitorMode,
} from '../types/mastering';

export const INITIAL_LIVE_TELEMETRY: LiveTelemetry = {
  inputPeakL: -70,
  inputPeakR: -70,
  inputLufs: -70,
  momentaryLufs: -70,
  shortTermLufs: -70,
  integratedLufs: -70,
  lraLu: 0,
  samplePeakDb: -70,
  truePeakL: -70,
  truePeakR: -70,
  rmsL: -70,
  rmsR: -70,
  correlation: 1,
  crestDb: 0,
  midEnergyDb: -70,
  sideEnergyDb: -70,
  lowEnergyDb: -70,
  midBandEnergyDb: -70,
  highEnergyDb: -70,
  clippingDetected: false,
  clippingCount: 0,
  dynEqGr1: 0,
  dynEqGr2: 0,
  mbGrLow: 0,
  mbGrMid: 0,
  mbGrHigh: 0,
  broadbandGr: 0,
  glueGr: 0,
  limiterGr: 0,
  latencySamples: 62,
  latencyMs: 1.3,
};

function dbToGain(db: number): number {
  return Math.pow(10, db / 20);
}

export class MasteringEngine {
  private ctx: AudioContext | null = null;
  private workletNode: AudioWorkletNode | null = null;
  private workletBlobUrl: string | null = null;

  private mainBuffer: AudioBuffer | null = null;
  private refBuffer: AudioBuffer | null = null;

  private mainSource: AudioBufferSourceNode | null = null;
  private refSource: AudioBufferSourceNode | null = null;
  private liveStream: MediaStream | null = null;
  private liveSource: MediaStreamAudioSourceNode | null = null;
  private liveSplitter: ChannelSplitterNode | null = null;
  private liveMerger: ChannelMergerNode | null = null;
  private liveActive = false;
  private inputChannelMode: InputChannelMode = 'stereo';
  private speakerMonitorMuted = false;

  private inputGainNode: GainNode | null = null;
  private eqNodes: BiquadFilterNode[] = [];
  private outputGainNode: GainNode | null = null;
  private monitorOutGain: GainNode | null = null;

  private preAnalyser: AnalyserNode | null = null;
  private postAnalyser: AnalyserNode | null = null;
  private refAnalyser: AnalyserNode | null = null;

  private masterBusGain: GainNode | null = null;
  private bypassBusGain: GainNode | null = null;
  private refBusGain: GainNode | null = null;

  private isPlaying = false;
  private loopEnabled = true;
  private playStartCtxTime = 0;
  private pauseOffsetSec = 0;

  private monitorMode: MonitorMode = 'master';
  private loudnessMatchAb = false;
  private bypassMatchDb = 0;
  private refMatchDb = 0;

  private currentParams: MasteringChainParams | null = null;
  private telemetry: LiveTelemetry = { ...INITIAL_LIVE_TELEMETRY };
  private telemetryListeners = new Set<(t: LiveTelemetry) => void>();

  private preFftData = new Float32Array(4096);
  private postFftData = new Float32Array(4096);
  private refFftData = new Float32Array(4096);

  async init(): Promise<AudioContext> {
    if (this.ctx) {
      if (this.ctx.state === 'suspended') {
        await this.ctx.resume();
      }
      return this.ctx;
    }

    const ctx = new AudioContext({ latencyHint: 'interactive' });
    this.ctx = ctx;

    const blob = new Blob([MASTERING_WORKLET_CODE], { type: 'application/javascript' });
    this.workletBlobUrl = URL.createObjectURL(blob);
    await ctx.audioWorklet.addModule(this.workletBlobUrl);

    this.inputGainNode = ctx.createGain();
    this.outputGainNode = ctx.createGain();

    this.eqNodes = Array.from({ length: 7 }, () => ctx.createBiquadFilter());
    this.workletNode = new AudioWorkletNode(ctx, 'mastering-dsp-processor', {
      numberOfInputs: 1,
      numberOfOutputs: 1,
      outputChannelCount: [2],
    });

    this.workletNode.port.onmessage = (ev) => {
      if (ev.data?.type === 'telemetry') {
        this.telemetry = ev.data.data as LiveTelemetry;
        this.telemetryListeners.forEach((cb) => cb(this.telemetry));
      }
    };

    this.preAnalyser = ctx.createAnalyser();
    this.preAnalyser.fftSize = 8192;
    this.preAnalyser.smoothingTimeConstant = 0.78;

    this.postAnalyser = ctx.createAnalyser();
    this.postAnalyser.fftSize = 8192;
    this.postAnalyser.smoothingTimeConstant = 0.78;

    this.refAnalyser = ctx.createAnalyser();
    this.refAnalyser.fftSize = 8192;
    this.refAnalyser.smoothingTimeConstant = 0.78;

    this.preFftData = new Float32Array(this.preAnalyser.frequencyBinCount);
    this.postFftData = new Float32Array(this.postAnalyser.frequencyBinCount);
    this.refFftData = new Float32Array(this.refAnalyser.frequencyBinCount);

    this.masterBusGain = ctx.createGain();
    this.bypassBusGain = ctx.createGain();
    this.refBusGain = ctx.createGain();
    this.monitorOutGain = ctx.createGain();
    this.monitorOutGain.gain.value = this.speakerMonitorMuted ? 0 : 1;

    // Wire DSP chain:
    // source -> inputGain -> [preAnalyser] -> eq0..eq6 -> worklet -> outputGain -> [postAnalyser] -> masterBusGain -> monitorOutGain -> destination
    this.inputGainNode.connect(this.preAnalyser);
    let prev: AudioNode = this.inputGainNode;
    for (const eq of this.eqNodes) {
      prev.connect(eq);
      prev = eq;
    }
    prev.connect(this.workletNode);
    this.workletNode.connect(this.outputGainNode);
    this.outputGainNode.connect(this.postAnalyser);
    this.outputGainNode.connect(this.masterBusGain);

    this.masterBusGain.connect(this.monitorOutGain);
    this.bypassBusGain.connect(this.monitorOutGain);
    this.refBusGain.connect(this.monitorOutGain);
    this.monitorOutGain.connect(ctx.destination);

    this.applyMonitorGains();
    if (this.currentParams) {
      this.applyParams(this.currentParams);
    }

    return ctx;
  }

  subscribeTelemetry(cb: (t: LiveTelemetry) => void): () => void {
    this.telemetryListeners.add(cb);
    return () => this.telemetryListeners.delete(cb);
  }

  getLatestTelemetry(): LiveTelemetry {
    return this.telemetry;
  }

  getSampleRate(): number {
    return this.ctx?.sampleRate ?? 48000;
  }

  getEngineStats(): { sampleRate: number; baseLatencyMs: number; inputChannelMode: InputChannelMode } {
    return {
      sampleRate: this.ctx?.sampleRate ?? 48000,
      baseLatencyMs: (this.ctx?.baseLatency ?? 0.01) * 1000,
      inputChannelMode: this.inputChannelMode,
    };
  }

  setInputChannelMode(mode: InputChannelMode) {
    this.inputChannelMode = mode;
    if (this.liveActive && this.liveSource) {
      this.wireLiveChannelRouting();
    }
  }

  async decodeAudioFile(file: File): Promise<AudioBuffer> {
    const ctx = await this.init();
    const arrayBuffer = await file.arrayBuffer();
    return await ctx.decodeAudioData(arrayBuffer);
  }

  setMainBuffer(buffer: AudioBuffer) {
    const wasPlaying = this.isPlaying;
    if (wasPlaying) this.stop();
    this.mainBuffer = buffer;
    this.pauseOffsetSec = 0;
    this.resetMeters();
  }

  getMainBuffer(): AudioBuffer | null {
    return this.mainBuffer;
  }

  setReferenceBuffer(buffer: AudioBuffer | null) {
    const wasPlaying = this.isPlaying;
    const offset = this.getCurrentTime();
    this.refBuffer = buffer;
    if (wasPlaying) {
      this.stopSourcesOnly();
      this.startSourcesAt(offset);
    }
  }

  getReferenceBuffer(): AudioBuffer | null {
    return this.refBuffer;
  }

  setLoudnessMatchOffsets(bypassGainDb: number, refGainDb: number) {
    this.bypassMatchDb = bypassGainDb;
    this.refMatchDb = refGainDb;
    this.applyMonitorGains();
  }

  setLoudnessMatchEnabled(enabled: boolean) {
    this.loudnessMatchAb = enabled;
    this.applyMonitorGains();
  }

  setMonitorMode(mode: MonitorMode) {
    this.monitorMode = mode;
    this.applyMonitorGains();
  }

  setLoop(enabled: boolean) {
    this.loopEnabled = enabled;
    if (this.mainSource) this.mainSource.loop = enabled;
    if (this.refSource) this.refSource.loop = enabled;
  }

  private applyMonitorGains() {
    if (!this.ctx || !this.masterBusGain || !this.bypassBusGain || !this.refBusGain) return;
    const now = this.ctx.currentTime;
    const ramp = 0.02;

    const masterTarget = this.monitorMode === 'master' ? 1 : 0;
    const bypassTarget =
      this.monitorMode === 'bypass'
        ? this.loudnessMatchAb
          ? dbToGain(Math.max(-12, Math.min(12, this.bypassMatchDb)))
          : 1
        : 0;
    const refTarget =
      this.monitorMode === 'reference' && this.refBuffer
        ? this.loudnessMatchAb
          ? dbToGain(Math.max(-12, Math.min(12, this.refMatchDb)))
          : 1
        : 0;

    this.masterBusGain.gain.setTargetAtTime(masterTarget, now, ramp);
    this.bypassBusGain.gain.setTargetAtTime(bypassTarget, now, ramp);
    this.refBusGain.gain.setTargetAtTime(refTarget, now, ramp);
  }

  applyParams(params: MasteringChainParams) {
    this.currentParams = params;
    if (!this.ctx || !this.inputGainNode || !this.outputGainNode || !this.workletNode) return;

    const now = this.ctx.currentTime;
    const bypassed = Boolean(params.globalBypass);
    this.inputGainNode.gain.setTargetAtTime(bypassed ? 1 : dbToGain(params.inputGainDb), now, 0.015);
    this.outputGainNode.gain.setTargetAtTime(bypassed ? 1 : dbToGain(params.outputGainDb), now, 0.015);

    for (let i = 0; i < Math.min(7, params.eqBands.length); i++) {
      const band = params.eqBands[i];
      const node = this.eqNodes[i];
      if (!node) continue;
      node.type = band.type;
      node.frequency.setTargetAtTime(Math.max(18, Math.min(20000, band.freq)), now, 0.015);
      node.Q.setTargetAtTime(Math.max(0.2, Math.min(10, band.q)), now, 0.015);
      const effectiveGain = !bypassed && params.eqEnabled && band.enabled ? band.gain : 0;
      node.gain.setTargetAtTime(effectiveGain, now, 0.015);
      if (band.type === 'highpass' && (bypassed || !params.eqEnabled || !band.enabled)) {
        node.type = 'peaking';
        node.gain.setTargetAtTime(0, now, 0.015);
      }
    }

    this.workletNode.port.postMessage({
      type: 'updateConfig',
      config: {
        globalBypass: params.globalBypass,
        emergencyLimiter: params.emergencyLimiter,
        qualityMode: params.qualityMode,
        dynamicEqEnabled: params.dynamicEqEnabled,
        dynLowMid: params.dynLowMid,
        dynHighMid: params.dynHighMid,
        dynamics: params.dynamics,
        exciter: params.exciter,
        imager: params.imager,
        clipper: params.clipper,
        limiter: params.limiter,
      },
    });
  }

  async listAudioInputDevices(): Promise<MediaDeviceInfo[]> {
    if (!navigator.mediaDevices?.enumerateDevices) return [];
    const devices = await navigator.mediaDevices.enumerateDevices();
    return devices.filter((d) => d.kind === 'audioinput');
  }

  async startLiveMicrophone(deviceId?: string): Promise<void> {
    this.stop();
    this.stopLiveInput();
    const ctx = await this.init();
    if (!navigator.mediaDevices?.getUserMedia) {
      throw new Error('Browser mediaDevices.getUserMedia is not available in this context.');
    }

    const constraints: MediaStreamConstraints = {
      audio: {
        deviceId: deviceId ? { exact: deviceId } : undefined,
        echoCancellation: false,
        noiseSuppression: false,
        autoGainControl: false,
        channelCount: { ideal: 2 },
      },
    };

    const stream = await navigator.mediaDevices.getUserMedia(constraints);
    const source = ctx.createMediaStreamSource(stream);
    this.liveStream = stream;
    this.liveSource = source;
    this.liveActive = true;
    this.wireLiveChannelRouting();
    this.resetMeters();
  }

  private wireLiveChannelRouting() {
    if (!this.ctx || !this.liveSource || !this.inputGainNode || !this.bypassBusGain) return;
    try {
      this.liveSource.disconnect();
      this.liveSplitter?.disconnect();
      this.liveMerger?.disconnect();
    } catch {
      // ignore
    }

    if (this.inputChannelMode === 'stereo') {
      this.liveSplitter = null;
      this.liveMerger = null;
      this.liveSource.connect(this.inputGainNode);
      this.liveSource.connect(this.bypassBusGain);
      return;
    }

    const splitter = this.ctx.createChannelSplitter(2);
    const merger = this.ctx.createChannelMerger(2);
    const chIdx = this.inputChannelMode === 'right_mono' ? 1 : 0;
    this.liveSource.connect(splitter);
    splitter.connect(merger, chIdx, 0);
    splitter.connect(merger, chIdx, 1);
    merger.connect(this.inputGainNode);
    merger.connect(this.bypassBusGain);
    this.liveSplitter = splitter;
    this.liveMerger = merger;
  }

  stopLiveInput() {
    if (this.liveSource) {
      try {
        this.liveSource.disconnect();
        this.liveSplitter?.disconnect();
        this.liveMerger?.disconnect();
      } catch {
        // ignore
      }
      this.liveSource = null;
      this.liveSplitter = null;
      this.liveMerger = null;
    }
    if (this.liveStream) {
      this.liveStream.getTracks().forEach((t) => t.stop());
      this.liveStream = null;
    }
    this.liveActive = false;
  }

  isLiveInputActive(): boolean {
    return this.liveActive;
  }

  setSpeakerMonitorMuted(muted: boolean) {
    this.speakerMonitorMuted = muted;
    if (this.ctx && this.monitorOutGain) {
      this.monitorOutGain.gain.setTargetAtTime(muted ? 0 : 1, this.ctx.currentTime, 0.015);
    }
  }

  getEqMagnitudeResponse(frequencies: Float32Array<ArrayBuffer>): Float32Array<ArrayBuffer> {
    const totalDb = new Float32Array(frequencies.length);
    if (!this.currentParams || !this.currentParams.eqEnabled) return totalDb;

    if (this.eqNodes.length === 7 && this.ctx) {
      const mag = new Float32Array(frequencies.length);
      const phase = new Float32Array(frequencies.length);
      for (let i = 0; i < 7; i++) {
        const band = this.currentParams.eqBands[i];
        if (!band.enabled) continue;
        this.eqNodes[i].getFrequencyResponse(frequencies, mag, phase);
        for (let k = 0; k < frequencies.length; k++) {
          totalDb[k] += 20 * Math.log10(Math.max(mag[k], 1e-6));
        }
      }
    }
    return totalDb;
  }

  resetMeters() {
    this.workletNode?.port.postMessage({ type: 'resetMeters' });
    this.telemetry = { ...INITIAL_LIVE_TELEMETRY };
    this.telemetryListeners.forEach((cb) => cb(this.telemetry));
  }

  async play() {
    if (!this.mainBuffer) return;
    await this.init();
    if (this.isPlaying) return;
    this.startSourcesAt(this.pauseOffsetSec);
  }

  private startSourcesAt(offsetSec: number) {
    if (!this.ctx || !this.mainBuffer || !this.inputGainNode || !this.bypassBusGain || !this.refBusGain || !this.refAnalyser) return;

    const dur = this.mainBuffer.duration;
    const safeOffset = dur > 0 ? offsetSec % dur : 0;

    const src = this.ctx.createBufferSource();
    src.buffer = this.mainBuffer;
    src.loop = this.loopEnabled;
    src.connect(this.inputGainNode);
    src.connect(this.bypassBusGain);
    src.onended = () => {
      if (!this.loopEnabled && this.mainSource === src) {
        this.isPlaying = false;
        this.pauseOffsetSec = 0;
      }
    };
    src.start(0, safeOffset);
    this.mainSource = src;

    if (this.refBuffer) {
      const rSrc = this.ctx.createBufferSource();
      rSrc.buffer = this.refBuffer;
      rSrc.loop = this.loopEnabled;
      const refOffset = this.refBuffer.duration > 0 ? safeOffset % this.refBuffer.duration : 0;
      rSrc.connect(this.refAnalyser);
      rSrc.connect(this.refBusGain);
      rSrc.start(0, refOffset);
      this.refSource = rSrc;
    }

    this.playStartCtxTime = this.ctx.currentTime - safeOffset;
    this.isPlaying = true;
  }

  private stopSourcesOnly() {
    if (this.mainSource) {
      try {
        this.mainSource.onended = null;
        this.mainSource.stop();
        this.mainSource.disconnect();
      } catch {
        // already stopped
      }
      this.mainSource = null;
    }
    if (this.refSource) {
      try {
        this.refSource.stop();
        this.refSource.disconnect();
      } catch {
        // already stopped
      }
      this.refSource = null;
    }
  }

  pause() {
    if (!this.isPlaying || !this.ctx || !this.mainBuffer) return;
    this.pauseOffsetSec = (this.ctx.currentTime - this.playStartCtxTime) % Math.max(0.01, this.mainBuffer.duration);
    this.stopSourcesOnly();
    this.isPlaying = false;
  }

  stop() {
    this.stopSourcesOnly();
    this.isPlaying = false;
    this.pauseOffsetSec = 0;
  }

  seek(timeSec: number) {
    if (!this.mainBuffer) return;
    const clamped = Math.max(0, Math.min(this.mainBuffer.duration, timeSec));
    this.pauseOffsetSec = clamped;
    if (this.isPlaying) {
      this.stopSourcesOnly();
      this.startSourcesAt(clamped);
    }
  }

  getIsPlaying(): boolean {
    return this.isPlaying;
  }

  getCurrentTime(): number {
    if (!this.mainBuffer) return 0;
    if (!this.isPlaying || !this.ctx) return this.pauseOffsetSec;
    const elapsed = this.ctx.currentTime - this.playStartCtxTime;
    return this.loopEnabled
      ? elapsed % Math.max(0.01, this.mainBuffer.duration)
      : Math.min(this.mainBuffer.duration, elapsed);
  }

  getDuration(): number {
    return this.mainBuffer?.duration ?? 0;
  }

  getSpectrumData(): {
    pre: Float32Array;
    post: Float32Array;
    ref: Float32Array | null;
    sampleRate: number;
    fftSize: number;
  } {
    if (this.preAnalyser && this.postAnalyser) {
      this.preAnalyser.getFloatFrequencyData(this.preFftData);
      this.postAnalyser.getFloatFrequencyData(this.postFftData);
      if (this.refBuffer && this.refAnalyser) {
        this.refAnalyser.getFloatFrequencyData(this.refFftData);
      }
    }
    return {
      pre: this.preFftData,
      post: this.postFftData,
      ref: this.refBuffer ? this.refFftData : null,
      sampleRate: this.getSampleRate(),
      fftSize: this.postAnalyser?.fftSize ?? 8192,
    };
  }

  async renderMasterWav(params: MasteringChainParams): Promise<Blob> {
    if (!this.mainBuffer) {
      throw new Error('No audio track loaded.');
    }

    const sr = this.mainBuffer.sampleRate;
    const offline = new OfflineAudioContext(2, this.mainBuffer.length, sr);
    const blob = new Blob([MASTERING_WORKLET_CODE], { type: 'application/javascript' });
    const url = URL.createObjectURL(blob);

    try {
      await offline.audioWorklet.addModule(url);

      const src = offline.createBufferSource();
      src.buffer = this.mainBuffer;

      const inGain = offline.createGain();
      inGain.gain.value = params.globalBypass ? 1 : dbToGain(params.inputGainDb);

      const eqs = params.eqBands.map((b) => {
        const node = offline.createBiquadFilter();
        node.type = b.type === 'highpass' && (params.globalBypass || !params.eqEnabled || !b.enabled) ? 'peaking' : b.type;
        node.frequency.value = Math.max(18, Math.min(20000, b.freq));
        node.Q.value = Math.max(0.2, Math.min(10, b.q));
        node.gain.value = !params.globalBypass && params.eqEnabled && b.enabled ? b.gain : 0;
        return node;
      });

      const worklet = new AudioWorkletNode(offline, 'mastering-dsp-processor', {
        numberOfInputs: 1,
        numberOfOutputs: 1,
        outputChannelCount: [2],
      });
      worklet.port.postMessage({
        type: 'updateConfig',
        config: {
          globalBypass: params.globalBypass,
          emergencyLimiter: params.emergencyLimiter,
          qualityMode: params.qualityMode,
          dynamicEqEnabled: params.dynamicEqEnabled,
          dynLowMid: params.dynLowMid,
          dynHighMid: params.dynHighMid,
          dynamics: params.dynamics,
          exciter: params.exciter,
          imager: params.imager,
          clipper: params.clipper,
          limiter: params.limiter,
        },
      });

      const outGain = offline.createGain();
      outGain.gain.value = params.globalBypass ? 1 : dbToGain(params.outputGainDb);

      src.connect(inGain);
      let prev: AudioNode = inGain;
      for (const eq of eqs) {
        prev.connect(eq);
        prev = eq;
      }
      prev.connect(worklet);
      worklet.connect(outGain);
      outGain.connect(offline.destination);

      src.start(0);
      const rendered = await offline.startRendering();
      return encodeWav24Bit(rendered);
    } finally {
      URL.revokeObjectURL(url);
    }
  }
}

function encodeWav24Bit(buffer: AudioBuffer): Blob {
  const numChannels = Math.min(2, buffer.numberOfChannels);
  const sampleRate = buffer.sampleRate;
  const numSamples = buffer.length;
  const bytesPerSample = 3; // 24-bit PCM mastering export
  const blockAlign = numChannels * bytesPerSample;
  const dataSize = numSamples * blockAlign;
  const arrayBuffer = new ArrayBuffer(44 + dataSize);
  const view = new DataView(arrayBuffer);

  const writeStr = (offset: number, str: string) => {
    for (let i = 0; i < str.length; i++) {
      view.setUint8(offset + i, str.charCodeAt(i));
    }
  };

  writeStr(0, 'RIFF');
  view.setUint32(4, 36 + dataSize, true);
  writeStr(8, 'WAVE');
  writeStr(12, 'fmt ');
  view.setUint32(16, 16, true);
  view.setUint16(20, 1, true); // PCM
  view.setUint16(22, numChannels, true);
  view.setUint32(24, sampleRate, true);
  view.setUint32(28, sampleRate * blockAlign, true);
  view.setUint16(32, blockAlign, true);
  view.setUint16(34, 24, true);
  writeStr(36, 'data');
  view.setUint32(40, dataSize, true);

  const ch0 = buffer.getChannelData(0);
  const ch1 = numChannels > 1 ? buffer.getChannelData(1) : ch0;

  let offset = 44;
  for (let i = 0; i < numSamples; i++) {
    for (let ch = 0; ch < numChannels; ch++) {
      const sample = Math.max(-1, Math.min(1, ch === 0 ? ch0[i] : ch1[i]));
      const intVal = Math.round(sample < 0 ? sample * 8388608 : sample * 8388607);
      const clamped = Math.max(-8388608, Math.min(8388607, intVal));
      view.setUint8(offset, clamped & 0xff);
      view.setUint8(offset + 1, (clamped >> 8) & 0xff);
      view.setUint8(offset + 2, (clamped >> 16) & 0xff);
      offset += 3;
    }
  }

  return new Blob([arrayBuffer], { type: 'audio/wav' });
}
