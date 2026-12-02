export type EqFilterType = 'highpass' | 'lowshelf' | 'peaking' | 'highshelf';

export interface EqBandParams {
  id: string;
  label: string;
  enabled: boolean;
  type: EqFilterType;
  freq: number;
  gain: number; // dB (-12 to +12)
  q: number;    // 0.3 to 8.0
}

export interface DynamicEqBandParams {
  enabled: boolean;
  freq: number;
  q: number;
  thresholdDb: number; // -36 to 0
  rangeDb: number;     // -9 to 0 (max attenuation)
  attackMs: number;
  releaseMs: number;
}

export interface MultibandBandParams {
  thresholdDb: number;
  ratio: number;
  makeupDb: number;
}

export interface MultibandGlueParams {
  enabled: boolean;
  lowCrossHz: number;
  highCrossHz: number;
  low: MultibandBandParams;
  mid: MultibandBandParams;
  high: MultibandBandParams;
  glueEnabled: boolean;
  glueThresholdDb: number;
  glueRatio: number;
  glueAttackMs: number;
  glueReleaseMs: number;
  glueMakeupDb: number;
  glueMixPct: number; // 0 to 100
  broadbandEnabled: boolean;
  broadbandThresholdDb: number;
  broadbandRatio: number;
  broadbandAttackMs: number;
  broadbandReleaseMs: number;
  broadbandMakeupDb: number;
}

export interface ExciterParams {
  enabled: boolean;
  freqHz: number;
  drivePct: number; // 0 to 100
  mixPct: number;   // 0 to 100
  warmthEvenPct: number; // 0 to 100 (even vs odd harmonics)
}

export interface ImagerParams {
  enabled: boolean;
  monoMakerEnabled: boolean;
  monoMakerHz: number; // 20 to 250
  widthPct: number;    // 0 to 200 (100 = neutral)
}

export interface ClipperParams {
  enabled: boolean;
  driveDb: number;   // 0 to 9
  ceilingDb: number; // -6 to 0
  softnessPct: number; // 0 to 100
}

export interface LimiterParams {
  enabled: boolean;
  driveDb: number;    // 0 to 16
  ceilingDb: number;  // -3.0 to -0.1
  releaseMs: number;  // 20 to 400
  truePeak: boolean;
  lookaheadMs: number; // 0 to 3.0 ms
}

export type ProcessingQualityMode =
  | 'low_latency_live'
  | 'balanced_broadcast'
  | 'high_precision_master';

export interface MasteringChainParams {
  globalBypass: boolean;
  emergencyLimiter: boolean;
  qualityMode: ProcessingQualityMode;
  inputGainDb: number; // -12 to +12
  eqEnabled: boolean;
  eqBands: EqBandParams[];
  dynamicEqEnabled: boolean;
  dynLowMid: DynamicEqBandParams;
  dynHighMid: DynamicEqBandParams;
  dynamics: MultibandGlueParams;
  exciter: ExciterParams;
  imager: ImagerParams;
  clipper: ClipperParams;
  limiter: LimiterParams;
  outputGainDb: number; // -12 to +12
}

export interface LiveTelemetry {
  inputPeakL: number;
  inputPeakR: number;
  inputLufs: number;
  momentaryLufs: number;
  shortTermLufs: number;
  integratedLufs: number;
  lraLu: number;
  samplePeakDb: number;
  truePeakL: number;
  truePeakR: number;
  rmsL: number;
  rmsR: number;
  correlation: number;
  crestDb: number;
  midEnergyDb: number;
  sideEnergyDb: number;
  lowEnergyDb: number;
  midBandEnergyDb: number;
  highEnergyDb: number;
  clippingDetected: boolean;
  clippingCount: number;
  dynEqGr1: number;
  dynEqGr2: number;
  mbGrLow: number;
  mbGrMid: number;
  mbGrHigh: number;
  broadbandGr: number;
  glueGr: number;
  limiterGr: number;
  latencySamples: number;
  latencyMs: number;
}

export type MasteringStyleId =
  | 'dangdut_koplo'
  | 'dangdut_classic'
  | 'indonesian_pop'
  | 'karaoke'
  | 'pop_streaming'
  | 'edm_club'
  | 'hiphop_trap'
  | 'rock_band'
  | 'acoustic_jazz'
  | 'broadcast_voice';

export interface TargetProfile {
  id: string;
  name: string;
  description: string;
  targetLufs: number;
  maxTruePeakDb: number;
  targetCrestMin: number;
  targetCrestMax: number;
}

export interface MasteringPreset {
  id: string;
  name: string;
  category: string;
  styleId: MasteringStyleId;
  targetId: string;
  summary: string;
  params: MasteringChainParams;
}

export interface BroadcastPreset {
  id: string;
  name: string;
  useCase: string;
  targetLufs: number;
  maxTruePeakDb: number;
  summary: string;
  params: MasteringChainParams;
}

export type InputChannelMode = 'stereo' | 'left_mono' | 'right_mono';

export type LiveInputSourceType =
  | 'microphone'
  | 'broadcast_demo_voice_music'
  | 'broadcast_demo_radio'
  | 'loaded_mix_loop';

export interface LiveAiIssueDetection {
  excessiveBass: boolean;
  harshFrequencies: boolean;
  weakVocalPresence: boolean;
  excessiveDynamics: boolean;
  stereoImbalance: boolean;
}

export interface LiveAiStatus {
  enabled: boolean;
  state: 'idle' | 'monitoring' | 'adapting' | 'fallback_safe';
  lastUpdateTimestamp: number;
  adaptationCount: number;
  issues: LiveAiIssueDetection;
  activeAdjustmentSummary: string;
  usingFallback: boolean;
  backendName?: string;
  neuralModelLoaded?: boolean;
  silenceGated?: boolean;
}

export interface TrackSpectralProfile {
  subEnergyDb: number;      // 20-60 Hz
  bassEnergyDb: number;     // 60-140 Hz
  lowMidEnergyDb: number;   // 140-350 Hz
  midEnergyDb: number;      // 350-1200 Hz
  presenceEnergyDb: number; // 1200-4000 Hz
  brillianceDb: number;     // 4000-10000 Hz
  airEnergyDb: number;      // 10000-20000 Hz
  spectralCentroidHz: number;
  spectralTiltDbPerOct: number;
  onsetTransientDensity: number; // 0..1
  midSideRatio: number; // >1 = wide stereo, <0.2 = mostly mono
}

export interface TrackAnalysisReport {
  durationSec: number;
  sampleRate: number;
  integratedLufs: number;
  shortTermMaxLufs: number;
  lraLu: number;
  truePeakDb: number;
  rmsDb: number;
  crestFactorDb: number;
  stereoCorrelation: number;
  spectrum: TrackSpectralProfile;
  detectedStyle: MasteringStyleId;
  detectedStyleLabel: string;
  styleConfidence: number; // 0..1
  styleScores: Array<{ styleId: MasteringStyleId; label: string; score: number }>;
  styleReasoning: string;
}

export interface AiRecommendation {
  id: string;
  module: string;
  title: string;
  reason: string;
  measuredEvidence: string;
  parameterSummary: string;
  priority: 'high' | 'medium' | 'low';
  applied: boolean;
  applyPatch: (current: MasteringChainParams) => MasteringChainParams;
}

export interface AiMasteringResult {
  engineName: string;
  modelBackendId: 'rule_based_baseline_v1' | 'onnx_runtime_future';
  analysis: TrackAnalysisReport;
  target: TargetProfile;
  recommendedParams: MasteringChainParams;
  recommendations: AiRecommendation[];
  executiveSummary: string;
}

export type MonitorMode = 'master' | 'bypass' | 'reference';
export type WorkspaceTab = 'console' | 'broadcast' | 'assistant' | 'presets' | 'vst3';
