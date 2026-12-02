import assert from 'node:assert/strict';
import {
  BROADCAST_PRESETS,
  MASTERING_PRESETS,
  TARGET_PROFILES,
  createDefaultChainParams,
} from '../ai/presets.ts';
import { computeAdaptiveMaster } from '../ai/MasteringAI.ts';
import { stepLiveBroadcastAi } from '../ai/LiveBroadcastAI.ts';
import {
  ONNX_FEATURE_VECTOR_SIZE,
  extractModelInputTensor,
} from '../ai/onnxInterface.ts';
import { INITIAL_LIVE_TELEMETRY } from '../audio/MasteringEngine.ts';
import { analyzeAudioBuffer } from '../audio/AnalyzerEngine.ts';
import type { LiveAiStatus, LiveTelemetry } from '../types/mastering.ts';

function createSyntheticAudioBuffer(
  sampleRate: number,
  durationSec: number,
  freqHz: number,
  amp: number
): AudioBuffer {
  const length = Math.round(sampleRate * durationSec);
  const chL = new Float32Array(length);
  const chR = new Float32Array(length);
  for (let i = 0; i < length; i++) {
    const s = amp * Math.sin((2 * Math.PI * freqHz * i) / sampleRate);
    chL[i] = s;
    chR[i] = s;
  }
  return {
    sampleRate,
    length,
    duration: durationSec,
    numberOfChannels: 2,
    getChannelData(channel: number) {
      return channel === 0 ? chL : chR;
    },
    copyFromChannel() {},
    copyToChannel() {},
  } as unknown as AudioBuffer;
}

console.log('=== AI Mastering Studio TypeScript Unit Tests ===');

// 1. Preset & Target completeness
assert.equal(MASTERING_PRESETS.length, 11, 'Expected 11 mastering presets');
assert.equal(BROADCAST_PRESETS.length, 6, 'Expected 6 broadcast presets');
assert.ok(TARGET_PROFILES.length >= 6, 'Expected >= 6 loudness targets');
console.log('[PASS] Presets (11 mastering + 6 broadcast) and Targets verified');

// 2. AnalyzerEngine BS.1770 LUFS calibration (-23.0 LUFS dual-mono 997 Hz tone)
{
  const amp = Math.pow(10, -23.01 / 20);
  const buf = createSyntheticAudioBuffer(48000, 2.5, 997, amp);
  const report = analyzeAudioBuffer(buf);
  console.log(`  [INFO] TS Analyzer 997Hz LUFS = ${report.integratedLufs.toFixed(3)}`);
  assert.ok(
    Math.abs(report.integratedLufs - -23.0) < 0.6,
    `Expected ~ -23.0 LUFS, got ${report.integratedLufs}`
  );
  assert.ok(report.stereoCorrelation > 0.99, 'Dual-mono correlation should be ~1.0');
  console.log('[PASS] AnalyzerEngine BS.1770 LUFS & correlation calibrated');

  // 3. Adaptive Mastering + ONNX Feature Tensor extraction
  const tensor = extractModelInputTensor(report, TARGET_PROFILES[0]);
  assert.equal(tensor.features.length, ONNX_FEATURE_VECTOR_SIZE, 'Expected 24-float feature vector');
  assert.ok(Array.from(tensor.features).every((v) => Number.isFinite(v)), 'All features finite');

  const master = computeAdaptiveMaster(report, TARGET_PROFILES[0]);
  assert.ok(master.recommendations.length >= 4, 'Expected multi-module AI recommendations');
  assert.ok(master.recommendedParams.limiter.driveDb > 0, 'Expected limiter drive boost for -23 LUFS mix');
  console.log('[PASS] computeAdaptiveMaster & 24-feature tensor extraction verified');
}

// 4. LiveBroadcastAI full-chain adaptation, silence gate & invalid telemetry fallback
{
  const base = createDefaultChainParams();
  const baseStatus: LiveAiStatus = {
    enabled: true,
    state: 'monitoring',
    lastUpdateTimestamp: 0,
    adaptationCount: 0,
    issues: {
      excessiveBass: false,
      harshFrequencies: false,
      weakVocalPresence: false,
      excessiveDynamics: false,
      stereoImbalance: false,
    },
    activeAdjustmentSummary: 'Init',
    usingFallback: true,
  };

  // Excessive bass + dynamics + out-of-phase telemetry
  const problemTelemetry: LiveTelemetry = {
    ...INITIAL_LIVE_TELEMETRY,
    momentaryLufs: -22,
    shortTermLufs: -22,
    integratedLufs: -22,
    lowEnergyDb: -10,
    midBandEnergyDb: -18,
    highEnergyDb: -22,
    crestDb: 16.5,
    lraLu: 11,
    correlation: 0.05,
  };

  const adapted = stepLiveBroadcastAi(base, problemTelemetry, -14, -1.0, baseStatus);
  assert.equal(adapted.status.state, 'adapting');
  assert.equal(adapted.status.issues.excessiveBass, true);
  assert.equal(adapted.status.issues.excessiveDynamics, true);
  assert.equal(adapted.status.issues.stereoImbalance, true);
  assert.ok(adapted.nextParams.eqBands[1].gain < base.eqBands[1].gain);
  assert.ok(adapted.nextParams.dynamics.broadbandRatio > base.dynamics.broadbandRatio);
  assert.ok(adapted.nextParams.imager.widthPct < base.imager.widthPct);
  assert.ok(adapted.nextParams.limiter.driveDb > base.limiter.driveDb);
  console.log('[PASS] LiveBroadcastAI adapts EQ, Broadband, Imager, and Limiter across anomalies');

  // Silence gate
  const silentTelemetry: LiveTelemetry = {
    ...INITIAL_LIVE_TELEMETRY,
    momentaryLufs: -64,
    shortTermLufs: -64,
  };
  const silentRes = stepLiveBroadcastAi(adapted.nextParams, silentTelemetry, -14, -1.0, adapted.status);
  assert.equal(silentRes.status.silenceGated, true);
  assert.equal(silentRes.nextParams, adapted.nextParams);
  console.log('[PASS] LiveBroadcastAI silence gate holds parameters below -54 LUFS');

  // NaN telemetry guard
  const nanTelemetry: LiveTelemetry = {
    ...INITIAL_LIVE_TELEMETRY,
    momentaryLufs: Number.NaN,
  };
  const nanRes = stepLiveBroadcastAi(adapted.nextParams, nanTelemetry, -14, -1.0, adapted.status);
  assert.equal(nanRes.status.state, 'fallback_safe');
  assert.equal(nanRes.status.usingFallback, true);
  console.log('[PASS] LiveBroadcastAI NaN telemetry fallback guard verified');
}

console.log('All TypeScript tests passed!');
