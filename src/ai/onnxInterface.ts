import * as ort from 'onnxruntime-web';
import {
  LiveTelemetry,
  MasteringChainParams,
  TargetProfile,
  TrackAnalysisReport,
} from '../types/mastering';
import { createDefaultChainParams } from './presets';

// ============================================================================
// ONNX Runtime Web & C++ Shared Tensor Contract ([1, 24] -> [1, 32])
// ============================================================================
// Supports real user-supplied .onnx models via onnxruntime-web in the browser,
// while maintaining transparent Rule-Based Adaptive Baseline fallback when no
// neural weights are loaded or inference fails validation.

export const ONNX_FEATURE_VECTOR_SIZE = 24;
export const ONNX_PARAM_VECTOR_SIZE = 32;

export interface MasteringModelInputTensor {
  features: Float32Array; // length 24
  featureNames: string[];
  targetLufs: number;
  maxTruePeakDb: number;
}

export interface MasteringModelOutputTensor {
  parameters: Float32Array; // length 32
  predictedStyleLogits?: Float32Array;
}

export interface IMasteringModelBackend {
  readonly id: 'rule_based_baseline_v1' | 'onnx_runtime_future';
  readonly displayName: string;
  readonly isModelLoaded: boolean;
  readonly modelUri?: string;

  predictChain(
    analysis: TrackAnalysisReport,
    target: TargetProfile
  ): Promise<{
    params: MasteringChainParams;
    inputTensor: MasteringModelInputTensor;
    notes: string;
  }>;
}

export function extractModelInputTensor(
  analysis: TrackAnalysisReport,
  target: TargetProfile
): MasteringModelInputTensor {
  const s = analysis.spectrum;
  const featureNames = [
    'integrated_lufs_norm',
    'lra_norm',
    'true_peak_norm',
    'rms_norm',
    'crest_factor_norm',
    'stereo_correlation',
    'mid_side_ratio',
    'sub_20_60_db',
    'bass_60_140_db',
    'low_mid_140_350_db',
    'mid_350_1200_db',
    'presence_1200_4000_db',
    'brilliance_4k_10k_db',
    'air_10k_20k_db',
    'spectral_centroid_log',
    'spectral_tilt_db_oct',
    'onset_transient_density',
    'target_lufs_norm',
    'target_tp_norm',
    'lufs_delta_needed',
    'bass_to_lowmid_ratio',
    'presence_to_mid_ratio',
    'air_to_mid_ratio',
    'style_confidence',
  ];

  const features = new Float32Array([
    (analysis.integratedLufs + 36) / 36,
    analysis.lraLu / 20,
    (analysis.truePeakDb + 24) / 24,
    (analysis.rmsDb + 36) / 36,
    analysis.crestFactorDb / 24,
    analysis.stereoCorrelation,
    Math.min(2, s.midSideRatio) / 2,
    (s.subEnergyDb + 60) / 60,
    (s.bassEnergyDb + 60) / 60,
    (s.lowMidEnergyDb + 60) / 60,
    (s.midEnergyDb + 60) / 60,
    (s.presenceEnergyDb + 60) / 60,
    (s.brillianceDb + 60) / 60,
    (s.airEnergyDb + 60) / 60,
    Math.log10(Math.max(20, s.spectralCentroidHz)) / 4.3,
    (s.spectralTiltDbPerOct + 6) / 12,
    s.onsetTransientDensity,
    (target.targetLufs + 36) / 36,
    (target.maxTruePeakDb + 6) / 6,
    (target.targetLufs - analysis.integratedLufs) / 24,
    (s.bassEnergyDb - s.lowMidEnergyDb) / 12,
    (s.presenceEnergyDb - s.midEnergyDb) / 12,
    (s.airEnergyDb - s.midEnergyDb) / 18,
    analysis.styleConfidence,
  ]);

  return {
    features,
    featureNames,
    targetLufs: target.targetLufs,
    maxTruePeakDb: target.maxTruePeakDb,
  };
}

export function extractLiveBroadcastTensor(
  telemetry: LiveTelemetry,
  targetLufs: number,
  targetTpDb: number
): Float32Array {
  const outTp = Math.max(telemetry.truePeakL, telemetry.truePeakR);
  return new Float32Array([
    (telemetry.shortTermLufs + 24) / 24,
    (telemetry.integratedLufs + 24) / 24,
    telemetry.lraLu / 20,
    outTp / 20,
    telemetry.crestDb / 20,
    telemetry.correlation,
    (telemetry.midEnergyDb - telemetry.sideEnergyDb) / 24,
    (telemetry.lowEnergyDb - telemetry.midBandEnergyDb) / 24,
    (telemetry.highEnergyDb - telemetry.midBandEnergyDb) / 24,
    0,
    (telemetry.highEnergyDb - telemetry.midBandEnergyDb) / 24,
    0,
    (telemetry.highEnergyDb - telemetry.lowEnergyDb) / 24,
    (targetLufs - telemetry.shortTermLufs) / 24,
    (targetTpDb - outTp) / 12,
    (8 - telemetry.crestDb) / 12,
    ...new Array(8).fill(0),
  ]);
}

function clamp(v: number, min: number, max: number): number {
  return Math.max(min, Math.min(max, v));
}

export class OnnxRuntimeWebBackend implements IMasteringModelBackend {
  readonly id = 'onnx_runtime_future' as const;
  private session: ort.InferenceSession | null = null;
  private loadedName: string | null = null;
  private lastError: string | null = null;

  get displayName(): string {
    return this.session
      ? `ONNX Runtime Web (${this.loadedName})`
      : 'ONNX Runtime Web (No .onnx Loaded · Fallback Active)';
  }

  get isModelLoaded(): boolean {
    return this.session !== null;
  }

  get modelUri(): string | undefined {
    return this.loadedName ?? undefined;
  }

  getLastError(): string | null {
    return this.lastError;
  }

  async loadModelBuffer(buffer: ArrayBuffer, fileName: string): Promise<void> {
    this.lastError = null;
    try {
      const sess = await ort.InferenceSession.create(new Uint8Array(buffer), {
        executionProviders: ['wasm'],
      });
      if (sess.inputNames.length === 0 || sess.outputNames.length === 0) {
        throw new Error('ONNX model must expose at least one input and one output tensor.');
      }
      this.session = sess;
      this.loadedName = fileName;
    } catch (err) {
      this.session = null;
      this.loadedName = null;
      this.lastError = (err as Error).message;
      throw err;
    }
  }

  unloadModel(): void {
    this.session = null;
    this.loadedName = null;
    this.lastError = null;
  }

  async runFeatureVector(features: Float32Array): Promise<Float32Array | null> {
    if (!this.session) return null;
    if (features.length !== ONNX_FEATURE_VECTOR_SIZE) return null;
    for (let i = 0; i < features.length; i++) {
      if (!Number.isFinite(features[i])) return null;
    }

    const inputName = this.session.inputNames[0];
    const outputName = this.session.outputNames[0];
    const tensor = new ort.Tensor('float32', features, [1, ONNX_FEATURE_VECTOR_SIZE]);
    const results = await this.session.run({ [inputName]: tensor });
    const out = results[outputName];
    if (!out || !(out.data instanceof Float32Array) || out.data.length < 14) {
      throw new Error('ONNX output tensor shape incompatible (expected >= 14 float32 outputs).');
    }
    for (let i = 0; i < out.data.length; i++) {
      if (!Number.isFinite(out.data[i])) {
        throw new Error('ONNX output tensor contained NaN or Infinity.');
      }
    }
    return out.data;
  }

  async predictChain(
    analysis: TrackAnalysisReport,
    target: TargetProfile
  ): Promise<{
    params: MasteringChainParams;
    inputTensor: MasteringModelInputTensor;
    notes: string;
  }> {
    if (!this.session) {
      throw new Error('No .onnx model loaded.');
    }
    const inputTensor = extractModelInputTensor(analysis, target);
    const out = await this.runFeatureVector(inputTensor.features);
    if (!out) {
      throw new Error('ONNX inference returned invalid output.');
    }

    const p = createDefaultChainParams();
    p.eqBands[1].gain = clamp(out[0] * 4, -6, 6);
    p.eqBands[2].gain = clamp(out[1] * 4, -6, 6);
    p.eqBands[4].gain = clamp(out[2] * 4, -6, 6);
    p.eqBands[6].gain = clamp(out[3] * 4, -6, 6);
    p.dynLowMid.rangeDb = clamp(-2.5 + out[4] * 3, -9, 0);
    p.dynHighMid.rangeDb = clamp(-2.5 + out[5] * 3, -9, 0);
    p.dynamics.low.thresholdDb = clamp(-20 + out[6] * 6, -34, -8);
    p.dynamics.broadbandThresholdDb = clamp(-19 + out[7] * 6, -34, -8);
    p.dynamics.glueThresholdDb = clamp(-16 + out[8] * 5, -30, -6);
    p.exciter.mixPct = Math.round(clamp(20 + out[9] * 25, 0, 60));
    p.imager.widthPct = Math.round(clamp(105 + out[10] * 30, 50, 150));
    p.imager.monoMakerHz = Math.round(clamp(95 + out[11] * 40, 40, 180));
    p.limiter.driveDb = clamp(2 + out[12] * 6, 0, 12);
    p.limiter.ceilingDb = target.maxTruePeakDb;
    p.outputGainDb = clamp(out[13] * 3, -6, 4);

    return {
      params: p,
      inputTensor,
      notes: `ONNX Runtime Web inference completed via "${this.loadedName}".`,
    };
  }
}

export const sharedOnnxBackend = new OnnxRuntimeWebBackend();
