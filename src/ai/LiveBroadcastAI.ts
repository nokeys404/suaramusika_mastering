import {
  LiveAiIssueDetection,
  LiveAiStatus,
  LiveTelemetry,
  MasteringChainParams,
} from '../types/mastering';
import { sharedOnnxBackend } from './onnxInterface';

function clamp(v: number, min: number, max: number): number {
  return Math.max(min, Math.min(max, v));
}

function moveToward(current: number, target: number, maxStep: number): number {
  const diff = target - current;
  if (Math.abs(diff) <= maxStep) return target;
  return current + Math.sign(diff) * maxStep;
}

// Non-blocking background AI adaptive control thread:
// Reads continuous real-time telemetry (never blocking audio callbacks),
// detects spectral/dynamic/stereo anomalies, and adjusts Parametric EQ,
// Dynamic EQ, Multiband Comp, Broadband Comp, Glue Comp, Harmonic Exciter,
// Stereo Imager + Mono Maker, Lookahead Limiter Drive, and Output Gain.
export function stepLiveBroadcastAi(
  currentParams: MasteringChainParams,
  telemetry: LiveTelemetry,
  targetLufs: number,
  targetTpDb: number,
  prevStatus: LiveAiStatus,
  onnxOutDelta: Float32Array | null = null
): { nextParams: MasteringChainParams; status: LiveAiStatus } {
  // Guard 1: invalid / dead telemetry -> hold last valid parameters
  if (
    !Number.isFinite(telemetry.momentaryLufs) ||
    !Number.isFinite(telemetry.lowEnergyDb) ||
    !Number.isFinite(telemetry.correlation) ||
    !Number.isFinite(telemetry.crestDb)
  ) {
    return {
      nextParams: currentParams,
      status: {
        ...prevStatus,
        state: 'fallback_safe',
        usingFallback: true,
        backendName: 'Rule-Based Fallback (Invalid Telemetry)',
        neuralModelLoaded: sharedOnnxBackend.isModelLoaded,
        silenceGated: false,
        activeAdjustmentSummary: 'Invalid telemetry frame — holding last valid DSP parameters safely.',
      },
    };
  }

  // Guard 2: Silence gate (-54 LUFS) -> never chase room noise
  if (telemetry.shortTermLufs < -54 && telemetry.momentaryLufs < -54) {
    return {
      nextParams: currentParams,
      status: {
        ...prevStatus,
        state: 'monitoring',
        usingFallback: !sharedOnnxBackend.isModelLoaded,
        backendName: sharedOnnxBackend.displayName,
        neuralModelLoaded: sharedOnnxBackend.isModelLoaded,
        silenceGated: true,
        issues: {
          excessiveBass: false,
          harshFrequencies: false,
          weakVocalPresence: false,
          excessiveDynamics: false,
          stereoImbalance: false,
        },
        activeAdjustmentSummary: 'Silence gated (<-54 LUFS) — holding current DSP parameters.',
      },
    };
  }

  const next = structuredClone(currentParams);
  const actions: string[] = [];

  // Optional ONNX delta path when a valid neural output vector was computed asynchronously
  if (onnxOutDelta && onnxOutDelta.length >= 14) {
    next.eqBands[1].gain = Number(moveToward(next.eqBands[1].gain, clamp(onnxOutDelta[0] * 4, -5, 5), 0.3).toFixed(2));
    next.eqBands[2].gain = Number(moveToward(next.eqBands[2].gain, clamp(onnxOutDelta[1] * 4, -5, 5), 0.3).toFixed(2));
    next.eqBands[4].gain = Number(moveToward(next.eqBands[4].gain, clamp(onnxOutDelta[2] * 4, -5, 5), 0.3).toFixed(2));
    next.eqBands[6].gain = Number(moveToward(next.eqBands[6].gain, clamp(onnxOutDelta[3] * 4, -5, 5), 0.3).toFixed(2));
    next.dynLowMid.rangeDb = Number(moveToward(next.dynLowMid.rangeDb, clamp(-2.5 + onnxOutDelta[4] * 3, -7, -0.5), 0.35).toFixed(2));
    next.dynHighMid.rangeDb = Number(moveToward(next.dynHighMid.rangeDb, clamp(-2.5 + onnxOutDelta[5] * 3, -7, -0.5), 0.35).toFixed(2));
    next.dynamics.low.thresholdDb = Number(moveToward(next.dynamics.low.thresholdDb, clamp(-20 + onnxOutDelta[6] * 6, -32, -10), 0.5).toFixed(1));
    next.dynamics.broadbandThresholdDb = Number(moveToward(next.dynamics.broadbandThresholdDb, clamp(-19 + onnxOutDelta[7] * 6, -32, -10), 0.5).toFixed(1));
    next.dynamics.glueThresholdDb = Number(moveToward(next.dynamics.glueThresholdDb, clamp(-16 + onnxOutDelta[8] * 5, -28, -8), 0.5).toFixed(1));
    next.exciter.mixPct = Math.round(moveToward(next.exciter.mixPct, clamp(20 + onnxOutDelta[9] * 25, 4, 50), 2));
    next.imager.widthPct = Math.round(moveToward(next.imager.widthPct, clamp(105 + onnxOutDelta[10] * 25, 65, 140), 2));
    next.imager.monoMakerHz = Math.round(moveToward(next.imager.monoMakerHz, clamp(95 + onnxOutDelta[11] * 35, 50, 160), 4));
    next.limiter.driveDb = Number(moveToward(next.limiter.driveDb, clamp(2 + onnxOutDelta[12] * 5, 0.2, 11), 0.35).toFixed(2));
    next.outputGainDb = Number(moveToward(next.outputGainDb, clamp(onnxOutDelta[13] * 2.5, -5, 3), 0.25).toFixed(2));
    next.limiter.ceilingDb = targetTpDb;

    return {
      nextParams: next,
      status: {
        enabled: true,
        state: 'adapting',
        lastUpdateTimestamp: Date.now(),
        adaptationCount: prevStatus.adaptationCount + 1,
        issues: prevStatus.issues,
        activeAdjustmentSummary: `ONNX neural model adapting full chain toward ${targetLufs.toFixed(1)} LUFS`,
        usingFallback: false,
        backendName: sharedOnnxBackend.displayName,
        neuralModelLoaded: true,
        silenceGated: false,
      },
    };
  }

  // 1. Detect spectral, dynamic, and stereo anomalies (Rule-Based Fallback / Baseline)
  const lowVsMid = telemetry.lowEnergyDb - telemetry.midBandEnergyDb;
  const highVsMid = telemetry.highEnergyDb - telemetry.midBandEnergyDb;
  const activeLufs = telemetry.shortTermLufs > -55 ? telemetry.shortTermLufs : telemetry.momentaryLufs;
  const lufsError = targetLufs - activeLufs;
  const msDelta = telemetry.sideEnergyDb - telemetry.midEnergyDb;

  const issues: LiveAiIssueDetection = {
    excessiveBass: lowVsMid > 4.5,
    harshFrequencies: highVsMid > 2.5,
    weakVocalPresence: highVsMid < -7.5 && telemetry.midBandEnergyDb < telemetry.lowEnergyDb - 2.0,
    excessiveDynamics: telemetry.crestDb > 14.0 || telemetry.lraLu > 9.0,
    stereoImbalance: telemetry.correlation < 0.2 || msDelta > 1.5,
  };

  // 2. Parametric EQ + Dynamic EQ + Multiband Low Band
  if (issues.excessiveBass) {
    next.eqBands[1].gain = Number(moveToward(next.eqBands[1].gain, -1.8, 0.25).toFixed(2));
    next.eqBands[2].gain = Number(moveToward(next.eqBands[2].gain, -3.0, 0.25).toFixed(2));
    next.dynLowMid.rangeDb = Number(moveToward(next.dynLowMid.rangeDb, -4.5, 0.25).toFixed(2));
    next.dynamics.low.thresholdDb = Number(moveToward(next.dynamics.low.thresholdDb, -25.0, 0.6).toFixed(1));
    next.dynamics.low.ratio = Number(moveToward(next.dynamics.low.ratio, 3.0, 0.15).toFixed(2));
    actions.push('Taming low-end & multiband bass');
  } else {
    next.eqBands[1].gain = Number(moveToward(next.eqBands[1].gain, 0.4, 0.1).toFixed(2));
    next.eqBands[2].gain = Number(moveToward(next.eqBands[2].gain, -1.0, 0.1).toFixed(2));
  }

  // 3. Harshness + Vocal Presence + Harmonic Exciter + Multiband High
  if (issues.harshFrequencies) {
    next.dynHighMid.rangeDb = Number(moveToward(next.dynHighMid.rangeDb, -4.8, 0.25).toFixed(2));
    next.eqBands[5].gain = Number(moveToward(next.eqBands[5].gain, -1.2, 0.15).toFixed(2));
    next.dynamics.high.thresholdDb = Number(moveToward(next.dynamics.high.thresholdDb, -24.5, 0.5).toFixed(1));
    next.exciter.mixPct = Math.round(moveToward(next.exciter.mixPct, 8, 2));
    actions.push('De-harshing high-mids & easing exciter');
  } else if (issues.weakVocalPresence) {
    next.eqBands[4].gain = Number(moveToward(next.eqBands[4].gain, 2.2, 0.2).toFixed(2));
    next.eqBands[6].gain = Number(moveToward(next.eqBands[6].gain, 1.8, 0.15).toFixed(2));
    next.exciter.drivePct = Math.round(moveToward(next.exciter.drivePct, 32, 2));
    next.exciter.mixPct = Math.round(moveToward(next.exciter.mixPct, 26, 2));
    actions.push('Lifting vocal presence & air exciter');
  }

  // 4. Broadband & Glue Compressors (excessive dynamics leveling)
  if (issues.excessiveDynamics) {
    next.dynamics.broadbandEnabled = true;
    next.dynamics.broadbandRatio = Number(moveToward(next.dynamics.broadbandRatio, 3.0, 0.15).toFixed(2));
    next.dynamics.broadbandThresholdDb = Number(moveToward(next.dynamics.broadbandThresholdDb, -23.0, 0.5).toFixed(1));
    next.dynamics.glueEnabled = true;
    next.dynamics.glueThresholdDb = Number(moveToward(next.dynamics.glueThresholdDb, -19.5, 0.5).toFixed(1));
    next.dynamics.glueRatio = Number(moveToward(next.dynamics.glueRatio, 2.8, 0.15).toFixed(2));
    actions.push('Tightening broadband & glue dynamics');
  }

  // 5. Stereo Imager + Mono Maker
  if (issues.stereoImbalance) {
    next.imager.widthPct = Math.round(moveToward(next.imager.widthPct, 90, 2));
    next.imager.monoMakerEnabled = true;
    next.imager.monoMakerHz = Math.round(moveToward(next.imager.monoMakerHz, 130, 5));
    actions.push('Tightening stereo width & mono sub lock');
  } else if (telemetry.correlation > 0.94 && targetLufs >= -15) {
    next.imager.widthPct = Math.round(moveToward(next.imager.widthPct, 110, 2));
  }

  // 6. Lookahead Limiter Drive + Output Gain AGC toward target LUFS
  if (Math.abs(lufsError) > 0.9) {
    const desiredLimDrive = clamp(next.limiter.driveDb + clamp(lufsError * 0.25, -0.4, 0.4), 0.3, 11.5);
    next.limiter.driveDb = Number(desiredLimDrive.toFixed(2));
    const desiredOutTrim = clamp(next.outputGainDb + clamp(lufsError * 0.1, -0.25, 0.25), -4.5, 2.5);
    next.outputGainDb = Number(desiredOutTrim.toFixed(2));
    actions.push(`Leveling output toward ${targetLufs.toFixed(1)} LUFS`);
  }
  next.limiter.ceilingDb = targetTpDb;

  const isAdapting = actions.length > 0;
  return {
    nextParams: next,
    status: {
      enabled: true,
      state: isAdapting ? 'adapting' : 'monitoring',
      lastUpdateTimestamp: Date.now(),
      adaptationCount: prevStatus.adaptationCount + (isAdapting ? 1 : 0),
      issues,
      activeAdjustmentSummary: isAdapting
        ? actions.join(' · ')
        : `Balanced on target (${activeLufs.toFixed(1)} LUFS, Corr ${telemetry.correlation.toFixed(2)})`,
      usingFallback: true,
      backendName: 'Rule-Based Adaptive Baseline (Fallback)',
      neuralModelLoaded: sharedOnnxBackend.isModelLoaded,
      silenceGated: false,
    },
  };
}
