import React from 'react';
import {
  BroadcastPreset,
  EqBandParams,
  InputChannelMode,
  LiveAiStatus,
  LiveTelemetry,
  MasteringChainParams,
  ProcessingQualityMode,
} from '../types/mastering';
import { BROADCAST_PRESETS } from '../ai/presets';
import { MasteringEngine } from '../audio/MasteringEngine';
import { SpectrumEqCanvas } from './SpectrumEqCanvas';
import { Mic, MicOff, Radio, ShieldAlert, Volume2, VolumeX, Power, Upload } from 'lucide-react';

interface LiveBroadcastPanelProps {
  engine: MasteringEngine;
  params: MasteringChainParams;
  telemetry: LiveTelemetry;
  isLiveMicActive: boolean;
  isPlayingDemoStream: boolean;
  speakerMonitorMuted: boolean;
  audioDevices: MediaDeviceInfo[];
  selectedDeviceId: string;
  inputChannelMode: InputChannelMode;
  activeBroadcastPresetId: string | null;
  liveAiStatus: LiveAiStatus;
  sessionSeconds: number;
  onnxModelName: string | null;
  onSelectDevice: (id: string) => void;
  onChangeInputChannelMode: (mode: InputChannelMode) => void;
  onToggleLiveMic: () => void;
  onStartBroadcastDemo: (variant: 'indonesian_pop' | 'dangdut_koplo' | 'electronic_club') => void;
  onToggleSpeakerMute: () => void;
  onSelectBroadcastPreset: (preset: BroadcastPreset) => void;
  onToggleLiveAi: () => void;
  onUploadOnnxModel: (file: File) => void;
  onUnloadOnnxModel: () => void;
  onChangeParams: (next: MasteringChainParams) => void;
  onUpdateEqBand: (index: number, patch: Partial<EqBandParams>) => void;
  onResetMeters: () => void;
}

function normPct(db: number, minDb = -60, maxDb = 0): number {
  const clamped = Math.max(minDb, Math.min(maxDb, db));
  return ((clamped - minDb) / (maxDb - minDb)) * 100;
}

function fmtDb(v: number): string {
  if (!Number.isFinite(v) || v <= -68) return '-inf';
  return `${v >= 0 ? '+' : ''}${v.toFixed(1)}`;
}

function formatDuration(totalSec: number): string {
  const h = Math.floor(totalSec / 3600);
  const m = Math.floor((totalSec % 3600) / 60);
  const s = totalSec % 60;
  return `${String(h).padStart(2, '0')}:${String(m).padStart(2, '0')}:${String(s).padStart(2, '0')}`;
}

export const LiveBroadcastPanel: React.FC<LiveBroadcastPanelProps> = ({
  engine,
  params,
  telemetry,
  isLiveMicActive,
  isPlayingDemoStream,
  speakerMonitorMuted,
  audioDevices,
  selectedDeviceId,
  inputChannelMode,
  activeBroadcastPresetId,
  liveAiStatus,
  sessionSeconds,
  onnxModelName,
  onSelectDevice,
  onChangeInputChannelMode,
  onToggleLiveMic,
  onStartBroadcastDemo,
  onToggleSpeakerMute,
  onSelectBroadcastPreset,
  onToggleLiveAi,
  onUploadOnnxModel,
  onUnloadOnnxModel,
  onChangeParams,
  onUpdateEqBand,
  onResetMeters,
}) => {
  const engineStats = engine.getEngineStats();
  const isStreamRunning = isLiveMicActive || isPlayingDemoStream;
  const activePreset =
    BROADCAST_PRESETS.find((p) => p.id === activeBroadcastPresetId) ?? BROADCAST_PRESETS[5];

  const outTpMax = Math.max(telemetry.truePeakL, telemetry.truePeakR);
  const inPeakMax = Math.max(telemetry.inputPeakL, telemetry.inputPeakR);

  const dspModules = [
    { name: 'Parametric EQ', active: !params.globalBypass && params.eqEnabled },
    { name: 'Dynamic EQ', active: !params.globalBypass && params.dynamicEqEnabled },
    { name: 'Multiband Comp', active: !params.globalBypass && params.dynamics.enabled },
    { name: 'Broadband Comp', active: !params.globalBypass && params.dynamics.broadbandEnabled },
    { name: 'Glue Comp', active: !params.globalBypass && params.dynamics.glueEnabled },
    { name: 'Exciter', active: !params.globalBypass && params.exciter.enabled },
    { name: 'Stereo Imager', active: !params.globalBypass && params.imager.enabled },
    { name: 'Mono Maker', active: !params.globalBypass && params.imager.enabled && params.imager.monoMakerEnabled },
    { name: 'Soft Clipper', active: !params.globalBypass && params.clipper.enabled },
    { name: 'Lookahead TP Lim', active: !params.globalBypass && params.limiter.enabled },
    { name: 'Emergency Limiter', active: params.emergencyLimiter },
  ];

  const corrPct = ((telemetry.correlation + 1) / 2) * 100;

  return (
    <div className="flex flex-col gap-5">
      {/* Broadcast Control Header */}
      <section className="bg-[#12161B] border border-[#222933] rounded-lg p-4 flex flex-col gap-4">
        <div className="flex flex-wrap items-center justify-between gap-4">
          <div className="flex flex-wrap items-center gap-3">
            <button
              type="button"
              onClick={onToggleLiveMic}
              className={`inline-flex items-center gap-2 px-4 py-2 rounded-md text-xs font-semibold whitespace-nowrap transition-colors ${
                isLiveMicActive
                  ? 'bg-red-500 hover:bg-red-400 text-white'
                  : 'bg-emerald-500 hover:bg-emerald-400 text-[#0B0D10]'
              }`}
            >
              {isLiveMicActive ? <MicOff className="w-3.5 h-3.5" /> : <Mic className="w-3.5 h-3.5" />}
              <span>{isLiveMicActive ? 'Stop Live Input' : 'Start Live Mic / Interface'}</span>
            </button>

            <select
              aria-label="Audio input device"
              value={selectedDeviceId}
              onChange={(e) => onSelectDevice(e.target.value)}
              className="bg-[#0E1217] border border-[#27303D] rounded-md px-3 py-2 text-xs text-[#CBD5E1] max-w-[230px] truncate focus:outline-none focus:border-amber-500"
            >
              <option value="">Default System Audio Input</option>
              {audioDevices.map((d, i) => (
                <option key={d.deviceId || i} value={d.deviceId}>
                  {d.label || `Audio Input ${i + 1}`}
                </option>
              ))}
            </select>

            <select
              aria-label="Audio input channel routing"
              value={inputChannelMode}
              onChange={(e) => onChangeInputChannelMode(e.target.value as InputChannelMode)}
              className="bg-[#0E1217] border border-[#27303D] rounded-md px-2.5 py-2 text-xs text-[#CBD5E1] focus:outline-none focus:border-amber-500"
            >
              <option value="stereo">Ch 1+2 (Stereo)</option>
              <option value="left_mono">Ch 1 (Mono L)</option>
              <option value="right_mono">Ch 2 (Mono R)</option>
            </select>

            <button
              type="button"
              onClick={() => onStartBroadcastDemo('indonesian_pop')}
              className="inline-flex items-center gap-1.5 px-3 py-2 rounded-md border border-[#334155] bg-[#171D26] hover:bg-[#1E2632] text-xs font-medium text-[#E6EAF0] whitespace-nowrap transition-colors"
            >
              <Radio className="w-3.5 h-3.5 text-sky-400" />
              <span>Broadcast Demo Feed (Loop)</span>
            </button>

            <button
              type="button"
              onClick={onToggleSpeakerMute}
              className={`inline-flex items-center gap-1.5 px-3 py-2 rounded-md border text-xs font-medium whitespace-nowrap transition-colors ${
                speakerMonitorMuted
                  ? 'bg-amber-500/15 border-amber-500/60 text-amber-300'
                  : 'bg-[#0E1217] border-[#27303D] text-[#9AA5B4] hover:text-white'
              }`}
            >
              {speakerMonitorMuted ? <VolumeX className="w-3.5 h-3.5" /> : <Volume2 className="w-3.5 h-3.5" />}
              <span>{speakerMonitorMuted ? 'Monitor Muted (No Feedback)' : 'Monitor Live Out'}</span>
            </button>
          </div>

          {/* Safety Switches: Bypass, Emergency Limiter, AI Thread */}
          <div className="flex flex-wrap items-center gap-2.5">
            <button
              type="button"
              onClick={onToggleLiveAi}
              className={`px-3 py-2 rounded-md border text-xs font-semibold whitespace-nowrap transition-colors ${
                liveAiStatus.enabled
                  ? 'bg-sky-950/60 border-sky-600/60 text-sky-300'
                  : 'bg-[#0E1217] border-[#27303D] text-[#7D899B]'
              }`}
            >
              AI Adaptive: {liveAiStatus.enabled ? 'ON' : 'OFF'}
            </button>

            <button
              type="button"
              onClick={() =>
                onChangeParams({ ...params, emergencyLimiter: !params.emergencyLimiter })
              }
              className={`inline-flex items-center gap-1.5 px-3 py-2 rounded-md border text-xs font-semibold whitespace-nowrap transition-colors ${
                params.emergencyLimiter
                  ? 'bg-emerald-950/50 border-emerald-600/60 text-emerald-300'
                  : 'bg-red-950/40 border-red-700/60 text-red-300'
              }`}
            >
              <ShieldAlert className="w-3.5 h-3.5" />
              <span>Emergency Limiter: {params.emergencyLimiter ? 'ARMED' : 'OFF'}</span>
            </button>

            <button
              type="button"
              onClick={() => onChangeParams({ ...params, globalBypass: !params.globalBypass })}
              className={`inline-flex items-center gap-1.5 px-3 py-2 rounded-md border text-xs font-semibold whitespace-nowrap transition-colors ${
                params.globalBypass
                  ? 'bg-amber-500 text-[#0B0D10] border-amber-400'
                  : 'bg-[#171D26] border-[#334155] text-[#CBD5E1]'
              }`}
            >
              <Power className="w-3.5 h-3.5" />
              <span>{params.globalBypass ? 'BYPASSED' : 'Processing Active'}</span>
            </button>
          </div>
        </div>

        {/* Unboxed Status & Latency Strip */}
        <div className="flex flex-wrap items-center justify-between gap-3 pt-3 border-t border-[#1E2530] text-xs text-[#9AA5B4]">
          <div className="flex flex-wrap items-center gap-2 font-mono tabular-nums">
            <span className={isStreamRunning ? 'text-emerald-400 font-semibold' : 'text-[#7D899B]'}>
              {isLiveMicActive ? 'LIVE HARDWARE INPUT STREAMING' : isPlayingDemoStream ? 'BROADCAST DEMO FEED ACTIVE' : 'STANDBY'}
            </span>
            <span aria-hidden="true">·</span>
            <span>{(engineStats.sampleRate / 1000).toFixed(1)} kHz</span>
            <span aria-hidden="true">·</span>
            <span>Uptime {formatDuration(sessionSeconds)}</span>
            <span aria-hidden="true">·</span>
            <span>
              Latency {telemetry.latencySamples} smp ({(telemetry.latencyMs + engineStats.baseLatencyMs).toFixed(2)} ms)
            </span>
            <span aria-hidden="true">·</span>
            <span className={telemetry.clippingDetected || telemetry.clippingCount > 0 ? 'text-red-400' : 'text-[#9AA5B4]'}>
              Clips: {telemetry.clippingCount}
            </span>
          </div>

          <div className="flex items-center gap-2">
            <span className="text-xs text-[#7D899B]">Quality &amp; Lookahead:</span>
            <select
              aria-label="Processing Quality Mode"
              value={params.qualityMode}
              onChange={(e) => {
                const mode = e.target.value as ProcessingQualityMode;
                const la = mode === 'low_latency_live' ? 0.5 : mode === 'balanced_broadcast' ? 1.3 : 2.2;
                onChangeParams({
                  ...params,
                  qualityMode: mode,
                  limiter: { ...params.limiter, lookaheadMs: la, truePeak: mode !== 'low_latency_live' },
                });
              }}
              className="bg-[#0E1217] border border-[#27303D] rounded px-2.5 py-1 text-xs text-[#E6EAF0] focus:outline-none focus:border-amber-500"
            >
              <option value="low_latency_live">Low Latency Live (&lt; 0.6 ms)</option>
              <option value="balanced_broadcast">Balanced Broadcast (1.3 ms TP)</option>
              <option value="high_precision_master">High Precision Mastering (2.2 ms TP)</option>
            </select>
          </div>
        </div>
      </section>

      {/* Broadcast Presets + Quick I/O Gain */}
      <section className="grid grid-cols-1 lg:grid-cols-12 gap-5">
        <div className="lg:col-span-8 bg-[#12161B] border border-[#222933] rounded-lg p-4">
          <div className="flex items-center justify-between border-b border-[#1E2530] pb-2 mb-3">
            <h2 className="text-sm font-semibold text-[#E6EAF0]">Broadcast Presets (Starting Points)</h2>
            <span className="text-xs font-mono text-amber-400 tabular-nums">
              Target: {activePreset.targetLufs.toFixed(1)} LUFS / {activePreset.maxTruePeakDb.toFixed(1)} dBTP
            </span>
          </div>
          <div className="grid grid-cols-2 sm:grid-cols-3 gap-2">
            {BROADCAST_PRESETS.map((bp) => {
              const selected = bp.id === activeBroadcastPresetId;
              return (
                <button
                  key={bp.id}
                  type="button"
                  onClick={() => onSelectBroadcastPreset(bp)}
                  className={`text-left p-2.5 rounded border transition-colors ${
                    selected
                      ? 'bg-amber-500/15 border-amber-500/60'
                      : 'bg-[#0E1217] border-[#1E2530] hover:border-[#334155]'
                  }`}
                >
                  <div className="text-xs font-semibold text-[#E6EAF0] truncate">{bp.name}</div>
                  <div className="text-[11px] text-[#7D899B] truncate mt-0.5">{bp.useCase}</div>
                </button>
              );
            })}
          </div>
        </div>

        {/* Input / Output Gain & AI Activity Card */}
        <div className="lg:col-span-4 bg-[#12161B] border border-[#222933] rounded-lg p-4 flex flex-col justify-between gap-3">
          <div>
            <div className="flex items-center justify-between border-b border-[#1E2530] pb-2 mb-3">
              <h2 className="text-sm font-semibold text-[#E6EAF0]">Broadcast Gain &amp; AI Activity</h2>
              <span
                className={`text-[11px] font-mono ${
                  liveAiStatus.usingFallback
                    ? 'text-amber-400'
                    : liveAiStatus.state === 'adapting'
                    ? 'text-sky-300'
                    : 'text-emerald-400'
                }`}
              >
                {liveAiStatus.enabled ? liveAiStatus.state.toUpperCase() : 'MANUAL'}
              </span>
            </div>

            <div className="flex flex-col gap-2.5 text-xs">
              <div className="grid grid-cols-[90px_1fr_54px] items-center gap-2">
                <span className="text-[#9AA5B4]">Input Gain</span>
                <input
                  type="range"
                  min={-12}
                  max={12}
                  step={0.1}
                  value={params.inputGainDb}
                  onChange={(e) => onChangeParams({ ...params, inputGainDb: Number(e.target.value) })}
                  className="studio-slider w-full"
                />
                <span className="text-right font-mono tabular-nums text-[#E6EAF0]">
                  {params.inputGainDb >= 0 ? '+' : ''}
                  {params.inputGainDb.toFixed(1)} dB
                </span>
              </div>

              <div className="grid grid-cols-[90px_1fr_54px] items-center gap-2">
                <span className="text-[#9AA5B4]">Output Gain</span>
                <input
                  type="range"
                  min={-12}
                  max={12}
                  step={0.1}
                  value={params.outputGainDb}
                  onChange={(e) => onChangeParams({ ...params, outputGainDb: Number(e.target.value) })}
                  className="studio-slider w-full"
                />
                <span className="text-right font-mono tabular-nums text-[#E6EAF0]">
                  {params.outputGainDb >= 0 ? '+' : ''}
                  {params.outputGainDb.toFixed(1)} dB
                </span>
              </div>
            </div>
          </div>

          <div className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5 text-xs">
            <div className="flex flex-wrap items-center justify-between gap-2 text-[11px] font-mono text-[#7D899B] mb-1">
              <span>{onnxModelName ? `ONNX: ${onnxModelName}` : 'Engine: Rule-Based Fallback'}</span>
              <div className="flex items-center gap-2">
                <label className="inline-flex items-center gap-1 px-2 py-0.5 rounded border border-[#2C3644] bg-[#161C24] hover:text-white cursor-pointer text-[10px]">
                  <Upload className="w-3 h-3 text-sky-400" />
                  <span>{onnxModelName ? 'Replace .onnx' : 'Load .onnx'}</span>
                  <input
                    type="file"
                    accept=".onnx"
                    className="hidden"
                    onChange={(e) => {
                      const f = e.target.files?.[0];
                      if (f) onUploadOnnxModel(f);
                      e.target.value = '';
                    }}
                  />
                </label>
                {onnxModelName && (
                  <button
                    type="button"
                    onClick={onUnloadOnnxModel}
                    className="px-1.5 py-0.5 rounded border border-[#2C3644] text-[10px] text-[#9AA5B4] hover:text-white"
                  >
                    Unload
                  </button>
                )}
                <span>Updates: {liveAiStatus.adaptationCount}</span>
              </div>
            </div>
            <p className="text-[11px] text-[#CBD5E1] leading-snug">{liveAiStatus.activeAdjustmentSummary}</p>
            <div className="flex flex-wrap gap-x-3 gap-y-1 mt-2 text-[10px] font-mono">
              <span className={liveAiStatus.issues.excessiveBass ? 'text-amber-400' : 'text-[#525E6E]'}>
                Bass: {liveAiStatus.issues.excessiveBass ? 'HIGH' : 'OK'}
              </span>
              <span className={liveAiStatus.issues.harshFrequencies ? 'text-amber-400' : 'text-[#525E6E]'}>
                Harsh: {liveAiStatus.issues.harshFrequencies ? 'HIGH' : 'OK'}
              </span>
              <span className={liveAiStatus.issues.weakVocalPresence ? 'text-amber-400' : 'text-[#525E6E]'}>
                Vocal: {liveAiStatus.issues.weakVocalPresence ? 'LOW' : 'OK'}
              </span>
              <span className={liveAiStatus.issues.excessiveDynamics ? 'text-amber-400' : 'text-[#525E6E]'}>
                Dyn: {liveAiStatus.issues.excessiveDynamics ? 'WIDE' : 'OK'}
              </span>
              <span className={liveAiStatus.issues.stereoImbalance ? 'text-amber-400' : 'text-[#525E6E]'}>
                Phase: {liveAiStatus.issues.stereoImbalance ? 'WARN' : 'OK'}
              </span>
            </div>
          </div>
        </div>
      </section>

      {/* Main Live Meters + Real-Time Spectrum Analyzer */}
      <div className="grid grid-cols-1 xl:grid-cols-[240px_1fr_270px] gap-5 items-start">
        {/* Live Input & Band Energy Panel */}
        <section className="bg-[#12161B] border border-[#222933] rounded-lg p-4 flex flex-col gap-3">
          <div className="flex items-center justify-between border-b border-[#1E2530] pb-2">
            <h3 className="text-sm font-semibold text-[#E6EAF0]">Live Input Meter</h3>
            <span className="text-xs font-mono tabular-nums text-[#9AA5B4]">
              {telemetry.inputLufs > -65 ? telemetry.inputLufs.toFixed(1) : '--.-'} LUFS
            </span>
          </div>

          <div className="grid grid-cols-2 gap-3">
            {[
              { label: 'In L', val: telemetry.inputPeakL },
              { label: 'In R', val: telemetry.inputPeakR },
            ].map((ch) => (
              <div key={ch.label} className="bg-[#0E1217] border border-[#1E2530] rounded p-2">
                <div className="flex justify-between text-[11px] font-mono text-[#7D899B] mb-1.5 tabular-nums">
                  <span>{ch.label}</span>
                  <span className={ch.val > -0.5 ? 'text-red-400' : 'text-[#CBD5E1]'}>{fmtDb(ch.val)}</span>
                </div>
                <div className="h-28 bg-[#151B23] rounded-sm overflow-hidden flex items-end p-0.5">
                  <div
                    className={`w-full transition-[height] duration-75 ${
                      ch.val > -1 ? 'bg-red-500' : ch.val > -6 ? 'bg-amber-400' : 'bg-sky-400'
                    }`}
                    style={{ height: `${normPct(ch.val, -60, 0)}%` }}
                  />
                </div>
              </div>
            ))}
          </div>

          <div className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5 flex flex-col gap-1.5 text-[11px] font-mono tabular-nums">
            <div className="text-[#7D899B] mb-0.5">Continuous Band Energy</div>
            <div className="flex justify-between">
              <span className="text-[#9AA5B4]">Low (&lt;250 Hz)</span>
              <span className="text-[#E6EAF0]">{fmtDb(telemetry.lowEnergyDb)} dB</span>
            </div>
            <div className="flex justify-between">
              <span className="text-[#9AA5B4]">Mid (250–4k Hz)</span>
              <span className="text-[#E6EAF0]">{fmtDb(telemetry.midBandEnergyDb)} dB</span>
            </div>
            <div className="flex justify-between">
              <span className="text-[#9AA5B4]">High (&gt;4k Hz)</span>
              <span className="text-[#E6EAF0]">{fmtDb(telemetry.highEnergyDb)} dB</span>
            </div>
            <div className="h-px bg-[#1D242E] my-0.5" />
            <div className="flex justify-between">
              <span className="text-[#9AA5B4]">Mid / Side</span>
              <span className="text-[#E6EAF0]">
                {fmtDb(telemetry.midEnergyDb)} / {fmtDb(telemetry.sideEnergyDb)}
              </span>
            </div>
          </div>

          {/* DSP Module Status Grid */}
          <div className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5">
            <div className="text-[11px] font-mono text-[#7D899B] mb-2">DSP Module Status</div>
            <div className="grid grid-cols-2 gap-1 text-[10px] font-mono">
              {dspModules.map((m) => (
                <div key={m.name} className="flex items-center justify-between px-1.5 py-1 rounded bg-[#141921]">
                  <span className="truncate text-[#9AA5B4]">{m.name}</span>
                  <span className={m.active ? 'text-emerald-400' : 'text-[#525E6E]'}>
                    {m.active ? 'ON' : 'OFF'}
                  </span>
                </div>
              ))}
            </div>
          </div>
        </section>

        {/* Center Real-Time Spectrum Analyzer & EQ */}
        <div className="min-w-0">
          <SpectrumEqCanvas
            engine={engine}
            eqBands={params.eqBands}
            eqEnabled={!params.globalBypass && params.eqEnabled}
            isPlaying={isStreamRunning}
            hasReference={false}
            onUpdateBand={onUpdateEqBand}
          />
        </div>

        {/* Live Output Meter & Broadcast Compliance */}
        <section className="bg-[#12161B] border border-[#222933] rounded-lg p-4 flex flex-col gap-3">
          <div className="flex items-center justify-between border-b border-[#1E2530] pb-2">
            <h3 className="text-sm font-semibold text-[#E6EAF0]">Live Output Meter</h3>
            <button
              type="button"
              onClick={onResetMeters}
              className="text-[11px] text-[#9AA5B4] hover:text-white px-2 py-0.5 rounded border border-[#262E3A] bg-[#161C24]"
            >
              Reset
            </button>
          </div>

          <div className="grid grid-cols-2 gap-3">
            {[
              { label: 'Out L', tp: telemetry.truePeakL, rms: telemetry.rmsL },
              { label: 'Out R', tp: telemetry.truePeakR, rms: telemetry.rmsR },
            ].map((ch) => (
              <div key={ch.label} className="bg-[#0E1217] border border-[#1E2530] rounded p-2">
                <div className="flex justify-between text-[11px] font-mono text-[#7D899B] mb-1.5 tabular-nums">
                  <span>{ch.label}</span>
                  <span className={ch.tp > activePreset.maxTruePeakDb ? 'text-red-400' : 'text-emerald-400'}>
                    {fmtDb(ch.tp)}
                  </span>
                </div>
                <div className="h-28 bg-[#151B23] rounded-sm overflow-hidden flex items-end p-0.5 gap-1">
                  <div className="flex-1 h-full bg-[#0B0E12] rounded-sm overflow-hidden flex items-end">
                    <div
                      className={`w-full transition-[height] duration-75 ${
                        ch.tp > activePreset.maxTruePeakDb ? 'bg-red-500' : ch.tp > -3 ? 'bg-amber-400' : 'bg-emerald-500'
                      }`}
                      style={{ height: `${normPct(ch.tp, -60, 0)}%` }}
                    />
                  </div>
                  <div className="flex-1 h-full bg-[#0B0E12] rounded-sm overflow-hidden flex items-end">
                    <div
                      className="w-full bg-sky-500/80 transition-[height] duration-100"
                      style={{ height: `${normPct(ch.rms, -60, 0)}%` }}
                    />
                  </div>
                </div>
              </div>
            ))}
          </div>

          <div className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5 flex flex-col gap-1.5 text-xs font-mono tabular-nums">
            <div className="flex justify-between">
              <span className="text-[#7D899B]">Momentary</span>
              <span className="text-[#E6EAF0]">{telemetry.momentaryLufs > -65 ? telemetry.momentaryLufs.toFixed(1) : '--.-'} LUFS</span>
            </div>
            <div className="flex justify-between">
              <span className="text-[#7D899B]">Short-Term</span>
              <span className="text-[#E6EAF0]">{telemetry.shortTermLufs > -65 ? telemetry.shortTermLufs.toFixed(1) : '--.-'} LUFS</span>
            </div>
            <div className="flex justify-between">
              <span className="text-[#7D899B]">Integrated</span>
              <span className="text-amber-400 font-semibold">{telemetry.integratedLufs > -65 ? telemetry.integratedLufs.toFixed(1) : '--.-'} LUFS</span>
            </div>
            <div className="flex justify-between">
              <span className="text-[#7D899B]">LRA / Crest</span>
              <span className="text-[#CBD5E1]">{telemetry.lraLu.toFixed(1)} LU · {telemetry.crestDb.toFixed(1)} dB</span>
            </div>
            <div className="flex justify-between">
              <span className="text-[#7D899B]">Sample / True Pk</span>
              <span className="text-[#CBD5E1]">{fmtDb(telemetry.samplePeakDb)} / {fmtDb(outTpMax)} dBTP</span>
            </div>
            <div className="flex justify-between">
              <span className="text-[#7D899B]">In→Out Gain Δ</span>
              <span className="text-sky-300">
                {inPeakMax > -65 && outTpMax > -65 ? `${(outTpMax - inPeakMax) >= 0 ? '+' : ''}${(outTpMax - inPeakMax).toFixed(1)} dB` : '--'}
              </span>
            </div>
          </div>

          {/* Stereo Correlation */}
          <div className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5">
            <div className="flex justify-between text-xs mb-1.5">
              <span className="text-[#9AA5B4]">Correlation</span>
              <span className={`font-mono tabular-nums ${telemetry.correlation < 0.15 ? 'text-amber-400' : 'text-emerald-400'}`}>
                {telemetry.correlation >= 0 ? '+' : ''}
                {telemetry.correlation.toFixed(2)}
              </span>
            </div>
            <div className="relative h-2 bg-[#161C24] rounded-sm overflow-hidden">
              <div className="absolute left-1/2 top-0 bottom-0 w-px bg-[#334155]" />
              <div
                className={`absolute top-0 bottom-0 w-2 -ml-1 rounded-sm ${telemetry.correlation < 0.15 ? 'bg-amber-400' : 'bg-emerald-400'}`}
                style={{ left: `${Math.max(2, Math.min(98, corrPct))}%` }}
              />
            </div>
          </div>

          {/* Live Gain Reduction Meters */}
          <div className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5 flex flex-col gap-1.5 text-[11px] font-mono tabular-nums">
            <div className="text-[#7D899B] mb-0.5">Active Gain Reduction</div>
            {[
              { label: 'DynEQ (L / H)', val: Math.min(telemetry.dynEqGr1, telemetry.dynEqGr2) },
              { label: 'MB Low', val: telemetry.mbGrLow },
              { label: 'MB Mid / High', val: Math.min(telemetry.mbGrMid, telemetry.mbGrHigh) },
              { label: 'Broadband / Glue', val: Math.min(telemetry.broadbandGr, telemetry.glueGr) },
              { label: 'TP Limiter', val: telemetry.limiterGr },
            ].map((gr) => (
              <div key={gr.label} className="flex justify-between items-center">
                <span className="text-[#9AA5B4]">{gr.label}</span>
                <span className={gr.val < -0.5 ? 'text-amber-400' : 'text-[#CBD5E1]'}>
                  {gr.val.toFixed(1)} dB
                </span>
              </div>
            ))}
          </div>
        </section>
      </div>
    </div>
  );
};
