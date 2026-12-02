import React, { useCallback, useEffect, useRef, useState } from 'react';
import {
  Play,
  Pause,
  Square,
  Upload,
  Sparkles,
  Download,
  Repeat,
  RotateCcw,
} from 'lucide-react';
import { INITIAL_LIVE_TELEMETRY, MasteringEngine } from './audio/MasteringEngine';
import { analyzeAudioBuffer } from './audio/AnalyzerEngine';
import {
  DEMO_MIXES,
  DemoMixStyle,
  generateDemoMixBuffer,
} from './audio/testMixGenerator';
import {
  BROADCAST_PRESETS,
  createDefaultChainParams,
  MASTERING_PRESETS,
  TARGET_PROFILES,
} from './ai/presets';
import { computeAdaptiveMaster } from './ai/MasteringAI';
import { stepLiveBroadcastAi } from './ai/LiveBroadcastAI';
import { extractLiveBroadcastTensor, sharedOnnxBackend } from './ai/onnxInterface';
import {
  AiMasteringResult,
  BroadcastPreset,
  EqBandParams,
  InputChannelMode,
  LiveAiStatus,
  LiveTelemetry,
  MasteringChainParams,
  MasteringPreset,
  MasteringStyleId,
  MonitorMode,
  TargetProfile,
  TrackAnalysisReport,
  WorkspaceTab,
} from './types/mastering';
import { SpectrumEqCanvas } from './components/SpectrumEqCanvas';
import { MeterBridge } from './components/MeterBridge';
import { DspModuleRack } from './components/DspModuleRack';
import { AiAssistantPanel } from './components/AiAssistantPanel';
import { PresetsTargetsPanel } from './components/PresetsTargetsPanel';
import { JuceVst3Panel } from './components/JuceVst3Panel';
import { LiveBroadcastPanel } from './components/LiveBroadcastPanel';

const INITIAL_LIVE_AI_STATUS: LiveAiStatus = {
  enabled: true,
  state: 'idle',
  lastUpdateTimestamp: 0,
  adaptationCount: 0,
  issues: {
    excessiveBass: false,
    harshFrequencies: false,
    weakVocalPresence: false,
    excessiveDynamics: false,
    stereoImbalance: false,
  },
  activeAdjustmentSummary: 'Ready — start Live Mic or Continuous Broadcast Feed to begin adaptive control.',
  usingFallback: false,
};

function formatTime(sec: number): string {
  if (!Number.isFinite(sec) || sec < 0) return '00:00';
  const m = Math.floor(sec / 60);
  const s = Math.floor(sec % 60);
  return `${String(m).padStart(2, '0')}:${String(s).padStart(2, '0')}`;
}

export default function App() {
  const engineRef = useRef<MasteringEngine | null>(null);
  if (!engineRef.current) {
    engineRef.current = new MasteringEngine();
  }
  const engine = engineRef.current;

  const [activeTab, setActiveTab] = useState<WorkspaceTab>('console');
  const [params, setParams] = useState<MasteringChainParams>(() => createDefaultChainParams());
  const [activeTarget, setActiveTarget] = useState<TargetProfile>(TARGET_PROFILES[0]);
  const [activePresetId, setActivePresetId] = useState<string | null>(MASTERING_PRESETS[0].id);

  const [trackName, setTrackName] = useState<string>('Dangdut Koplo Demo Mix (16s)');
  const [trackDuration, setTrackDuration] = useState<number>(16);
  const [currentTime, setCurrentTime] = useState<number>(0);
  const [isPlaying, setIsPlaying] = useState<boolean>(false);
  const [loopEnabled, setLoopEnabled] = useState<boolean>(true);
  const [monitorMode, setMonitorMode] = useState<MonitorMode>('master');
  const [loudnessMatchAb, setLoudnessMatchAb] = useState<boolean>(true);

  const [referenceName, setReferenceName] = useState<string | null>(null);
  const [referenceAnalysis, setReferenceAnalysis] = useState<TrackAnalysisReport | null>(null);

  const [telemetry, setTelemetry] = useState<LiveTelemetry>(INITIAL_LIVE_TELEMETRY);
  const [mainAnalysis, setMainAnalysis] = useState<TrackAnalysisReport | null>(null);
  const [aiResult, setAiResult] = useState<AiMasteringResult | null>(null);
  const [styleOverride, setStyleOverride] = useState<MasteringStyleId | 'auto'>('auto');

  const [isLiveMicActive, setIsLiveMicActive] = useState<boolean>(false);
  const [speakerMonitorMuted, setSpeakerMonitorMuted] = useState<boolean>(true);
  const [audioDevices, setAudioDevices] = useState<MediaDeviceInfo[]>([]);
  const [selectedDeviceId, setSelectedDeviceId] = useState<string>('');
  const [inputChannelMode, setInputChannelMode] = useState<InputChannelMode>('stereo');
  const [activeBroadcastPresetId, setActiveBroadcastPresetId] = useState<string | null>(BROADCAST_PRESETS[5].id);
  const [liveAiStatus, setLiveAiStatus] = useState<LiveAiStatus>(INITIAL_LIVE_AI_STATUS);
  const [sessionSeconds, setSessionSeconds] = useState<number>(0);
  const [onnxModelName, setOnnxModelName] = useState<string | null>(null);

  const [isAnalyzing, setIsAnalyzing] = useState<boolean>(false);
  const [isExporting, setIsExporting] = useState<boolean>(false);
  const [notice, setNotice] = useState<{ kind: 'info' | 'error'; text: string } | null>(null);
  const [isDragOver, setIsDragOver] = useState<boolean>(false);

  const telemetryRef = useRef<LiveTelemetry>(INITIAL_LIVE_TELEMETRY);
  const paramsRef = useRef<MasteringChainParams>(params);
  paramsRef.current = params;

  // Preload built-in demo mix buffer on mount using OfflineAudioContext (no autoplay needed)
  useEffect(() => {
    const tempCtx = new OfflineAudioContext(2, 48000, 48000);
    const demoBuf = generateDemoMixBuffer(tempCtx, 'dangdut_koplo');
    engine.setMainBuffer(demoBuf);
    setTrackDuration(demoBuf.duration);
    const report = analyzeAudioBuffer(demoBuf);
    setMainAnalysis(report);
    const bypassOffset = activeTarget.targetLufs - report.integratedLufs;
    engine.setLoudnessMatchOffsets(bypassOffset, 0);
    engine.listAudioInputDevices().then(setAudioDevices).catch(() => {});
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  // Subscribe to real-time AudioWorklet telemetry
  useEffect(() => {
    return engine.subscribeTelemetry((t) => {
      telemetryRef.current = t;
      setTelemetry(t);
    });
  }, [engine]);

  // Sync params to Web Audio engine
  useEffect(() => {
    engine.applyParams(params);
  }, [engine, params]);

  // Keep transport clock updated while playing
  useEffect(() => {
    if (!isPlaying) return;
    const timer = window.setInterval(() => {
      setCurrentTime(engine.getCurrentTime());
      setIsPlaying(engine.getIsPlaying());
    }, 60);
    return () => window.clearInterval(timer);
  }, [engine, isPlaying]);

  // Broadcast session uptime timer
  useEffect(() => {
    if (!isLiveMicActive && !isPlaying) return;
    const timer = window.setInterval(() => {
      setSessionSeconds((s) => s + 1);
    }, 1000);
    return () => window.clearInterval(timer);
  }, [isLiveMicActive, isPlaying]);

  // Separate non-blocking AI Adaptive Control Loop (runs every 300ms when active in Broadcast Mode)
  useEffect(() => {
    if (activeTab !== 'broadcast' || !liveAiStatus.enabled || (!isLiveMicActive && !isPlaying)) {
      return;
    }
    const preset = BROADCAST_PRESETS.find((p) => p.id === activeBroadcastPresetId) ?? BROADCAST_PRESETS[5];
    let cancelled = false;
    const aiTimer = window.setInterval(async () => {
      let onnxDelta: Float32Array | null = null;
      if (sharedOnnxBackend.isModelLoaded) {
        try {
          const features = extractLiveBroadcastTensor(
            telemetryRef.current,
            preset.targetLufs,
            preset.maxTruePeakDb
          );
          onnxDelta = await sharedOnnxBackend.runFeatureVector(features);
        } catch {
          onnxDelta = null;
        }
      }
      if (cancelled) return;
      setLiveAiStatus((prev) => {
        const res = stepLiveBroadcastAi(
          paramsRef.current,
          telemetryRef.current,
          preset.targetLufs,
          preset.maxTruePeakDb,
          prev,
          onnxDelta
        );
        if (res.nextParams !== paramsRef.current) {
          setParams(res.nextParams);
        }
        return res.status;
      });
    }, 300);
    return () => {
      cancelled = true;
      window.clearInterval(aiTimer);
    };
  }, [activeTab, activeBroadcastPresetId, liveAiStatus.enabled, isLiveMicActive, isPlaying]);

  const showNotice = useCallback((kind: 'info' | 'error', text: string) => {
    setNotice({ kind, text });
    window.setTimeout(() => {
      setNotice((prev) => (prev?.text === text ? null : prev));
    }, 4500);
  }, []);

  const updateLoudnessMatchOffsets = useCallback(
    (mainRep: TrackAnalysisReport | null, refRep: TrackAnalysisReport | null, target: TargetProfile) => {
      const bypassOffset = mainRep ? target.targetLufs - mainRep.integratedLufs : 0;
      const refOffset = refRep ? target.targetLufs - refRep.integratedLufs : 0;
      engine.setLoudnessMatchOffsets(bypassOffset, refOffset);
    },
    [engine]
  );

  const handleLoadMainFile = async (file: File) => {
    try {
      setIsAnalyzing(true);
      const buffer = await engine.decodeAudioFile(file);
      engine.setMainBuffer(buffer);
      setIsPlaying(false);
      setCurrentTime(0);
      setTrackName(file.name);
      setTrackDuration(buffer.duration);

      const report = analyzeAudioBuffer(buffer);
      setMainAnalysis(report);
      setAiResult(null);
      updateLoudnessMatchOffsets(report, referenceAnalysis, activeTarget);
      showNotice('info', `Loaded "${file.name}" (${report.integratedLufs.toFixed(1)} LUFS, detected ${report.detectedStyleLabel}).`);
    } catch (err) {
      showNotice('error', `Could not decode audio file: ${(err as Error).message}`);
    } finally {
      setIsAnalyzing(false);
    }
  };

  const handleLoadDemoMix = (demoId: DemoMixStyle) => {
    const spec = DEMO_MIXES.find((d) => d.id === demoId);
    const tempCtx = new OfflineAudioContext(2, 48000, engine.getSampleRate());
    const buf = generateDemoMixBuffer(tempCtx, demoId);
    engine.setMainBuffer(buf);
    setIsPlaying(false);
    setCurrentTime(0);
    setTrackName(spec ? `${spec.title} (16s)` : 'Demo Mix');
    setTrackDuration(buf.duration);

    const report = analyzeAudioBuffer(buf);
    setMainAnalysis(report);
    setAiResult(null);
    updateLoudnessMatchOffsets(report, referenceAnalysis, activeTarget);
    showNotice('info', `Loaded ${spec?.title ?? 'Demo Mix'} — press Play or AI Master to test.`);
  };

  const handleUploadReference = async (file: File) => {
    try {
      const buffer = await engine.decodeAudioFile(file);
      engine.setReferenceBuffer(buffer);
      setReferenceName(file.name);
      const report = analyzeAudioBuffer(buffer);
      setReferenceAnalysis(report);
      updateLoudnessMatchOffsets(mainAnalysis, report, activeTarget);
      showNotice('info', `Reference loaded: "${file.name}" (${report.integratedLufs.toFixed(1)} LUFS).`);
    } catch (err) {
      showNotice('error', `Could not decode reference file: ${(err as Error).message}`);
    }
  };

  const handleClearReference = () => {
    engine.setReferenceBuffer(null);
    setReferenceName(null);
    setReferenceAnalysis(null);
    if (monitorMode === 'reference') {
      setMonitorMode('master');
      engine.setMonitorMode('master');
    }
  };

  const handlePlayPause = async () => {
    if (isPlaying) {
      engine.pause();
      setIsPlaying(false);
    } else {
      await engine.play();
      setIsPlaying(true);
    }
  };

  const handleStop = () => {
    engine.stop();
    setIsPlaying(false);
    setCurrentTime(0);
  };

  const handleSeek = (sec: number) => {
    engine.seek(sec);
    setCurrentTime(sec);
  };

  const handleMonitorChange = (mode: MonitorMode) => {
    if (mode === 'reference' && !referenceName) return;
    setMonitorMode(mode);
    engine.setMonitorMode(mode);
  };

  const handleToggleLoudnessMatch = () => {
    const next = !loudnessMatchAb;
    setLoudnessMatchAb(next);
    engine.setLoudnessMatchEnabled(next);
  };

  const handleRunAiAnalyze = () => {
    const buf = engine.getMainBuffer();
    if (!buf) return;
    setIsAnalyzing(true);
    window.setTimeout(() => {
      const report = analyzeAudioBuffer(buf);
      setMainAnalysis(report);
      updateLoudnessMatchOffsets(report, referenceAnalysis, activeTarget);
      setIsAnalyzing(false);
      showNotice('info', `Analysis complete: ${report.detectedStyleLabel} (${Math.round(report.styleConfidence * 100)}%), ${report.integratedLufs.toFixed(1)} LUFS.`);
    }, 20);
  };

  const handleRunAiMaster = () => {
    const buf = engine.getMainBuffer();
    if (!buf) return;
    setIsAnalyzing(true);
    window.setTimeout(() => {
      const report = analyzeAudioBuffer(buf);
      setMainAnalysis(report);
      const override = styleOverride === 'auto' ? undefined : styleOverride;
      const result = computeAdaptiveMaster(report, activeTarget, override);
      setAiResult(result);
      setParams(result.recommendedParams);
      setActivePresetId(null);
      updateLoudnessMatchOffsets(report, referenceAnalysis, activeTarget);
      setIsAnalyzing(false);
      showNotice('info', `AI Master applied for ${activeTarget.name} (${result.recommendations.length} adaptive changes).`);
    }, 20);
  };

  const handleToggleRecommendation = (recId: string) => {
    if (!aiResult) return;
    const rec = aiResult.recommendations.find((r) => r.id === recId);
    if (!rec) return;
    if (!rec.applied) {
      setParams((cur) => rec.applyPatch(cur));
      setAiResult({
        ...aiResult,
        recommendations: aiResult.recommendations.map((r) =>
          r.id === recId ? { ...r, applied: true } : r
        ),
      });
    } else {
      // Revert single change back to default baseline for that module if desired or mark unapplied
      setAiResult({
        ...aiResult,
        recommendations: aiResult.recommendations.map((r) =>
          r.id === recId ? { ...r, applied: false } : r
        ),
      });
    }
  };

  const handleSelectPreset = (preset: MasteringPreset) => {
    setParams(structuredClone(preset.params));
    setActivePresetId(preset.id);
    const matchingTarget = TARGET_PROFILES.find((t) => t.id === preset.targetId);
    if (matchingTarget) {
      setActiveTarget(matchingTarget);
      updateLoudnessMatchOffsets(mainAnalysis, referenceAnalysis, matchingTarget);
    }
    showNotice('info', `Preset loaded: ${preset.name}`);
  };

  const handleSelectTarget = (target: TargetProfile) => {
    setActiveTarget(target);
    setParams((cur) => ({
      ...cur,
      limiter: { ...cur.limiter, ceilingDb: target.maxTruePeakDb },
    }));
    updateLoudnessMatchOffsets(mainAnalysis, referenceAnalysis, target);
  };

  const handleUpdateEqBand = (index: number, patch: Partial<EqBandParams>) => {
    setActivePresetId(null);
    setParams((cur) => {
      const nextBands = cur.eqBands.map((b, i) => (i === index ? { ...b, ...patch } : b));
      return { ...cur, eqBands: nextBands };
    });
  };

  const handleResetChain = () => {
    setParams(createDefaultChainParams());
    setActivePresetId(null);
    setAiResult(null);
    showNotice('info', 'DSP chain reset to neutral mastering baseline.');
  };

  const handleToggleLiveMic = async () => {
    if (isLiveMicActive) {
      engine.stopLiveInput();
      setIsLiveMicActive(false);
      setLiveAiStatus((s) => ({ ...s, state: 'idle' }));
      showNotice('info', 'Live audio input stopped.');
      return;
    }
    try {
      engine.setSpeakerMonitorMuted(speakerMonitorMuted);
      await engine.startLiveMicrophone(selectedDeviceId || undefined);
      setIsPlaying(false);
      setIsLiveMicActive(true);
      setSessionSeconds(0);
      const devices = await engine.listAudioInputDevices();
      setAudioDevices(devices);
      showNotice('info', 'Live microphone / audio interface streaming continuously into DSP chain.');
    } catch (err) {
      showNotice('error', `Could not open audio input: ${(err as Error).message}`);
    }
  };

  const handleStartBroadcastDemo = async (variant: 'indonesian_pop' | 'dangdut_koplo' | 'electronic_club') => {
    if (isLiveMicActive) {
      engine.stopLiveInput();
      setIsLiveMicActive(false);
    }
    engine.setSpeakerMonitorMuted(false);
    setSpeakerMonitorMuted(false);
    const tempCtx = new OfflineAudioContext(2, 48000, engine.getSampleRate());
    const buf = generateDemoMixBuffer(tempCtx, variant);
    engine.setMainBuffer(buf);
    engine.setLoop(true);
    setLoopEnabled(true);
    setTrackName('Continuous Broadcast Stream Feed');
    setTrackDuration(buf.duration);
    await engine.play();
    setIsPlaying(true);
    setSessionSeconds(0);
    showNotice('info', 'Continuous broadcast stream active — adaptive AI and real-time meters running.');
  };

  const handleToggleSpeakerMute = () => {
    const next = !speakerMonitorMuted;
    setSpeakerMonitorMuted(next);
    engine.setSpeakerMonitorMuted(next);
  };

  const handleSelectBroadcastPreset = (preset: BroadcastPreset) => {
    setParams(structuredClone(preset.params));
    setActiveBroadcastPresetId(preset.id);
    setActivePresetId(null);
    showNotice('info', `Broadcast preset loaded: ${preset.name} (${preset.targetLufs.toFixed(1)} LUFS).`);
  };

  const handleChangeInputChannelMode = (mode: InputChannelMode) => {
    setInputChannelMode(mode);
    engine.setInputChannelMode(mode);
  };

  const handleUploadOnnxModel = async (file: File) => {
    try {
      const buf = await file.arrayBuffer();
      await sharedOnnxBackend.loadModelBuffer(buf, file.name);
      setOnnxModelName(file.name);
      showNotice('info', `Loaded ONNX model "${file.name}" for live adaptive inference.`);
    } catch (err) {
      setOnnxModelName(null);
      showNotice('error', `ONNX load failed (using Rule-Based fallback): ${(err as Error).message}`);
    }
  };

  const handleUnloadOnnxModel = () => {
    sharedOnnxBackend.unloadModel();
    setOnnxModelName(null);
    showNotice('info', 'Unloaded ONNX model — reverted to Rule-Based Adaptive Baseline.');
  };

  const handleToggleLiveAi = () => {
    setLiveAiStatus((prev) => ({
      ...prev,
      enabled: !prev.enabled,
      state: !prev.enabled ? 'monitoring' : 'idle',
      activeAdjustmentSummary: !prev.enabled
        ? 'AI Adaptive Thread monitoring continuous audio telemetry.'
        : 'AI Adaptive Thread paused — full manual DSP control active.',
    }));
  };

  const handleExportWav = async () => {
    try {
      setIsExporting(true);
      const wavBlob = await engine.renderMasterWav(params);
      const url = URL.createObjectURL(wavBlob);
      const baseName = trackName.replace(/\.[^/.]+$/, '').replace(/\s+/g, '_');
      const a = document.createElement('a');
      a.href = url;
      a.download = `${baseName}_MASTER_24bit.wav`;
      a.click();
      URL.revokeObjectURL(url);
      showNotice('info', `Exported 24-bit stereo master WAV (${(wavBlob.size / (1024 * 1024)).toFixed(1)} MB).`);
    } catch (err) {
      showNotice('error', `Export failed: ${(err as Error).message}`);
    } finally {
      setIsExporting(false);
    }
  };

  return (
    <div
      className="min-h-screen bg-[#0B0D10] text-[#E6EAF0] flex flex-col"
      onDragOver={(e) => {
        e.preventDefault();
        setIsDragOver(true);
      }}
      onDragLeave={() => setIsDragOver(false)}
      onDrop={(e) => {
        e.preventDefault();
        setIsDragOver(false);
        const f = e.dataTransfer.files?.[0];
        if (f) handleLoadMainFile(f);
      }}
    >
      {/* Top Bar Contract: 3 zones separated by gap-8 */}
      <header className="border-b border-[#202731] bg-[#0E1116] px-4 lg:px-6 h-14 flex items-center justify-between gap-8 sticky top-0 z-30">
        {/* Zone 1: Single-element brand wordmark */}
        <a
          href="#top"
          onClick={(e) => {
            e.preventDefault();
            setActiveTab('console');
          }}
          className="text-base font-bold tracking-tight text-[#E6EAF0] whitespace-nowrap shrink-0"
        >
          AI Mastering Studio
        </a>

        {/* Zone 2: Clean single-line navigation links */}
        <nav className="flex items-center gap-6 overflow-x-auto">
          {(
            [
              { id: 'console', label: 'Console' },
              { id: 'broadcast', label: 'Live Broadcast' },
              { id: 'assistant', label: 'AI Assistant' },
              { id: 'presets', label: 'Presets & Targets' },
              { id: 'vst3', label: 'VST3 C++ / ONNX' },
            ] as Array<{ id: WorkspaceTab; label: string }>
          ).map((tab) => {
            const active = activeTab === tab.id;
            return (
              <button
                key={tab.id}
                type="button"
                onClick={() => setActiveTab(tab.id)}
                className={`text-sm font-medium whitespace-nowrap shrink-0 py-1 border-b-2 transition-colors ${
                  active
                    ? 'text-[#E6EAF0] border-amber-500'
                    : 'text-[#8A96A8] border-transparent hover:text-[#E6EAF0]'
                }`}
              >
                {tab.label}
              </button>
            );
          })}
        </nav>

        {/* Zone 3: Primary Action */}
        <div className="shrink-0">
          <button
            type="button"
            disabled={isExporting}
            onClick={handleExportWav}
            className="inline-flex items-center gap-2 px-4 py-2 rounded-md bg-amber-500 hover:bg-amber-400 text-[#0B0D10] text-xs font-semibold whitespace-nowrap transition-colors disabled:opacity-50"
          >
            <Download className="w-3.5 h-3.5" />
            <span>{isExporting ? 'Rendering WAV...' : 'Export Master WAV'}</span>
          </button>
        </div>
      </header>

      {/* Workspace Transport & Session Toolbar */}
      <div className="border-b border-[#1E242E] bg-[#11151B] px-4 lg:px-6 py-2.5">
        <div className="max-w-[1440px] mx-auto flex flex-wrap items-center justify-between gap-3">
          {/* File & Demo Mix Loader + Transport */}
          <div className="flex flex-wrap items-center gap-2.5">
            <label className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded border border-[#2C3644] bg-[#171D26] hover:bg-[#1E2632] text-xs font-medium text-[#E6EAF0] cursor-pointer whitespace-nowrap transition-colors">
              <Upload className="w-3.5 h-3.5 text-amber-400" />
              <span>Load Mix</span>
              <input
                type="file"
                accept="audio/*"
                className="hidden"
                onChange={(e) => {
                  const f = e.target.files?.[0];
                  if (f) handleLoadMainFile(f);
                  e.target.value = '';
                }}
              />
            </label>

            <select
              aria-label="Load demo mix"
              defaultValue="dangdut_koplo"
              onChange={(e) => handleLoadDemoMix(e.target.value as DemoMixStyle)}
              className="bg-[#0E1217] border border-[#252D38] rounded px-2.5 py-1.5 text-xs text-[#CBD5E1] focus:outline-none focus:border-amber-500"
            >
              {DEMO_MIXES.map((d) => (
                <option key={d.id} value={d.id}>
                  Demo: {d.title}
                </option>
              ))}
            </select>

            <div className="h-5 w-px bg-[#222933] hidden sm:block" />

            <div className="flex items-center gap-1.5">
              <button
                type="button"
                onClick={handlePlayPause}
                aria-label={isPlaying ? 'Pause' : 'Play'}
                className="inline-flex items-center justify-center w-8 h-8 rounded bg-emerald-500 hover:bg-emerald-400 text-[#0B0D10] transition-colors"
              >
                {isPlaying ? <Pause className="w-4 h-4" /> : <Play className="w-4 h-4 ml-0.5" />}
              </button>
              <button
                type="button"
                onClick={handleStop}
                aria-label="Stop"
                className="inline-flex items-center justify-center w-8 h-8 rounded border border-[#262E3A] bg-[#161B22] hover:text-white text-[#9AA5B4] transition-colors"
              >
                <Square className="w-3.5 h-3.5" />
              </button>
              <button
                type="button"
                onClick={() => {
                  const next = !loopEnabled;
                  setLoopEnabled(next);
                  engine.setLoop(next);
                }}
                aria-label="Toggle Loop"
                className={`inline-flex items-center justify-center w-8 h-8 rounded border transition-colors ${
                  loopEnabled
                    ? 'border-amber-500/50 bg-amber-500/15 text-amber-300'
                    : 'border-[#262E3A] bg-[#161B22] text-[#64748B]'
                }`}
              >
                <Repeat className="w-3.5 h-3.5" />
              </button>
            </div>

            <div className="flex items-center gap-2 ml-1">
              <input
                type="range"
                aria-label="Playback position"
                min={0}
                max={Math.max(0.1, trackDuration)}
                step={0.05}
                value={currentTime}
                onChange={(e) => handleSeek(Number(e.target.value))}
                className="studio-slider w-24 sm:w-32"
              />
              <span className="text-xs font-mono tabular-nums text-[#9AA5B4] whitespace-nowrap">
                {formatTime(currentTime)} / {formatTime(trackDuration)}
              </span>
            </div>
          </div>

          {/* Monitor A/B/Ref + Preset/Target + AI Master */}
          <div className="flex flex-wrap items-center gap-2.5">
            <div className="flex items-center bg-[#0B0D10] border border-[#222933] rounded p-0.5 text-xs">
              {(
                [
                  { id: 'master', label: 'Master' },
                  { id: 'bypass', label: 'Bypass' },
                  { id: 'reference', label: 'Ref' },
                ] as Array<{ id: MonitorMode; label: string }>
              ).map((m) => {
                const disabled = m.id === 'reference' && !referenceName;
                const active = monitorMode === m.id;
                return (
                  <button
                    key={m.id}
                    type="button"
                    disabled={disabled}
                    onClick={() => handleMonitorChange(m.id)}
                    className={`px-2.5 py-1 rounded text-xs font-medium whitespace-nowrap transition-colors ${
                      active
                        ? m.id === 'master'
                          ? 'bg-amber-500 text-[#0B0D10]'
                          : m.id === 'reference'
                          ? 'bg-emerald-500 text-[#0B0D10]'
                          : 'bg-[#262F3B] text-white'
                        : 'text-[#8A96A8] hover:text-white disabled:opacity-35'
                    }`}
                  >
                    {m.label}
                  </button>
                );
              })}
            </div>

            <button
              type="button"
              onClick={handleToggleLoudnessMatch}
              className={`px-2.5 py-1.5 rounded border text-xs font-medium whitespace-nowrap transition-colors ${
                loudnessMatchAb
                  ? 'bg-sky-950/50 border-sky-700/60 text-sky-300'
                  : 'bg-[#161B22] border-[#262E3A] text-[#8A96A8]'
              }`}
            >
              Match LUFS
            </button>

            <select
              aria-label="Active Mastering Preset"
              value={activePresetId ?? ''}
              onChange={(e) => {
                const found = MASTERING_PRESETS.find((p) => p.id === e.target.value);
                if (found) handleSelectPreset(found);
              }}
              className="bg-[#0E1217] border border-[#252D38] rounded px-2.5 py-1.5 text-xs text-[#CBD5E1] max-w-[190px] truncate focus:outline-none focus:border-amber-500"
            >
              <option value="" disabled>
                Custom / AI Adaptive Chain
              </option>
              {MASTERING_PRESETS.map((p) => (
                <option key={p.id} value={p.id}>
                  {p.name}
                </option>
              ))}
            </select>

            <button
              type="button"
              disabled={isAnalyzing}
              onClick={handleRunAiMaster}
              className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded bg-amber-500/15 hover:bg-amber-500/25 border border-amber-500/60 text-xs font-semibold text-amber-300 whitespace-nowrap transition-colors disabled:opacity-50"
            >
              <Sparkles className="w-3.5 h-3.5" />
              <span>{isAnalyzing ? 'Analyzing...' : 'AI Master'}</span>
            </button>

            <button
              type="button"
              onClick={handleResetChain}
              title="Reset DSP Chain"
              aria-label="Reset DSP Chain"
              className="inline-flex items-center justify-center w-8 h-8 rounded border border-[#262E3A] bg-[#161B22] text-[#9AA5B4] hover:text-white transition-colors"
            >
              <RotateCcw className="w-3.5 h-3.5" />
            </button>
          </div>
        </div>

        {/* Session Info Strip (clean unboxed metadata with typographic separators) */}
        <div className="max-w-[1440px] mx-auto mt-2 pt-2 border-t border-[#1A2029] flex flex-wrap items-center justify-between gap-2 text-xs text-[#7D899B]">
          <div className="flex flex-wrap items-center gap-2 min-w-0">
            <span className="text-[#CBD5E1] font-medium truncate max-w-[260px]">{trackName}</span>
            {mainAnalysis && (
              <>
                <span aria-hidden="true">·</span>
                <span>Style: {mainAnalysis.detectedStyleLabel}</span>
                <span aria-hidden="true">·</span>
                <span className="font-mono tabular-nums">
                  Raw {mainAnalysis.integratedLufs.toFixed(1)} LUFS / {mainAnalysis.truePeakDb.toFixed(1)} dBTP
                </span>
              </>
            )}
          </div>
          <div className="flex items-center gap-2 font-mono tabular-nums">
            <span>Target: {activeTarget.name} ({activeTarget.targetLufs.toFixed(1)} LUFS)</span>
            {referenceName && (
              <>
                <span aria-hidden="true">·</span>
                <span className="text-emerald-400 truncate max-w-[180px]">Ref: {referenceName}</span>
              </>
            )}
          </div>
        </div>
      </div>

      {/* Notice / Toast Bar */}
      {notice && (
        <div className="max-w-[1440px] w-full mx-auto px-4 lg:px-6 pt-3">
          <div
            className={`px-4 py-2 rounded-md border text-xs flex items-center justify-between ${
              notice.kind === 'error'
                ? 'bg-red-950/40 border-red-800/60 text-red-200'
                : 'bg-[#141A22] border-[#283240] text-[#CBD5E1]'
            }`}
          >
            <span>{notice.text}</span>
            <button
              type="button"
              onClick={() => setNotice(null)}
              className="text-[#7D899B] hover:text-white ml-4"
            >
              Dismiss
            </button>
          </div>
        </div>
      )}

      {/* Drag & Drop File Overlay */}
      {isDragOver && (
        <div className="fixed inset-0 z-50 bg-[#0B0D10]/85 border-2 border-dashed border-amber-500 flex items-center justify-center pointer-events-none">
          <div className="text-center">
            <p className="text-lg font-semibold text-amber-300">Drop Audio Mix to Master</p>
            <p className="text-xs text-[#9AA5B4] mt-1">Supports WAV, MP3, FLAC, OGG, M4A decoded in-browser</p>
          </div>
        </div>
      )}

      {/* Main Viewport Content */}
      <main className="flex-1 max-w-[1440px] w-full mx-auto p-4 lg:p-6">
        {activeTab === 'console' && (
          <div className="grid grid-cols-1 xl:grid-cols-[1fr_290px] gap-5 items-start">
            <div className="flex flex-col gap-5 min-w-0">
              <SpectrumEqCanvas
                engine={engine}
                eqBands={params.eqBands}
                eqEnabled={!params.globalBypass && params.eqEnabled}
                isPlaying={isPlaying || isLiveMicActive}
                hasReference={Boolean(referenceName)}
                onUpdateBand={handleUpdateEqBand}
              />

              {/* Quick AI Assistant Summary Strip when AI Master ran */}
              {aiResult && (
                <div className="bg-[#12161B] border border-[#222933] rounded-lg px-4 py-3 flex flex-wrap items-center justify-between gap-3">
                  <div className="min-w-0">
                    <div className="text-xs font-semibold text-amber-400">
                      {aiResult.engineName}
                    </div>
                    <p className="text-xs text-[#CBD5E1] mt-0.5">{aiResult.executiveSummary}</p>
                  </div>
                  <button
                    type="button"
                    onClick={() => setActiveTab('assistant')}
                    className="px-3 py-1.5 rounded border border-[#2E3846] bg-[#171D26] hover:bg-[#1E2632] text-xs font-medium text-[#E6EAF0] whitespace-nowrap transition-colors"
                  >
                    Inspect {aiResult.recommendations.length} Explanations
                  </button>
                </div>
              )}

              <DspModuleRack
                params={params}
                telemetry={telemetry}
                onChange={(next) => {
                  setActivePresetId(null);
                  setParams(next);
                }}
              />
            </div>

            <MeterBridge
              telemetry={telemetry}
              target={activeTarget}
              onResetMeters={() => engine.resetMeters()}
            />
          </div>
        )}

        {activeTab === 'broadcast' && (
          <LiveBroadcastPanel
            engine={engine}
            params={params}
            telemetry={telemetry}
            isLiveMicActive={isLiveMicActive}
            isPlayingDemoStream={isPlaying && !isLiveMicActive}
            speakerMonitorMuted={speakerMonitorMuted}
            audioDevices={audioDevices}
            selectedDeviceId={selectedDeviceId}
            inputChannelMode={inputChannelMode}
            activeBroadcastPresetId={activeBroadcastPresetId}
            liveAiStatus={liveAiStatus}
            sessionSeconds={sessionSeconds}
            onnxModelName={onnxModelName}
            onSelectDevice={setSelectedDeviceId}
            onChangeInputChannelMode={handleChangeInputChannelMode}
            onToggleLiveMic={handleToggleLiveMic}
            onStartBroadcastDemo={handleStartBroadcastDemo}
            onToggleSpeakerMute={handleToggleSpeakerMute}
            onSelectBroadcastPreset={handleSelectBroadcastPreset}
            onToggleLiveAi={handleToggleLiveAi}
            onUploadOnnxModel={handleUploadOnnxModel}
            onUnloadOnnxModel={handleUnloadOnnxModel}
            onChangeParams={(next) => {
              setActivePresetId(null);
              setParams(next);
            }}
            onUpdateEqBand={handleUpdateEqBand}
            onResetMeters={() => engine.resetMeters()}
          />
        )}

        {activeTab === 'assistant' && (
          <AiAssistantPanel
            analysis={mainAnalysis}
            aiResult={aiResult}
            target={activeTarget}
            styleOverride={styleOverride}
            isAnalyzing={isAnalyzing}
            onStyleOverrideChange={setStyleOverride}
            onRunAiAnalyze={handleRunAiAnalyze}
            onRunAiMaster={handleRunAiMaster}
            onToggleRecommendation={handleToggleRecommendation}
          />
        )}

        {activeTab === 'presets' && (
          <PresetsTargetsPanel
            activePresetId={activePresetId}
            activeTarget={activeTarget}
            referenceName={referenceName}
            referenceAnalysis={referenceAnalysis}
            mainAnalysis={mainAnalysis}
            onSelectPreset={handleSelectPreset}
            onSelectTarget={handleSelectTarget}
            onUploadReference={handleUploadReference}
            onClearReference={handleClearReference}
          />
        )}

        {activeTab === 'vst3' && <JuceVst3Panel />}
      </main>
    </div>
  );
}
