import {
  AiMasteringResult,
  AiRecommendation,
  MasteringChainParams,
  MasteringStyleId,
  TargetProfile,
  TrackAnalysisReport,
} from '../types/mastering';
import {
  IMasteringModelBackend,
  extractModelInputTensor,
} from './onnxInterface';
import { MASTERING_PRESETS } from './presets';

function clamp(v: number, min: number, max: number): number {
  return Math.max(min, Math.min(max, v));
}

function round1(v: number): number {
  return Math.round(v * 10) / 10;
}

export class RuleBasedBaselineBackend implements IMasteringModelBackend {
  readonly id = 'rule_based_baseline_v1' as const;
  readonly displayName = 'Rule-Based Adaptive DSP Baseline v1';
  readonly isModelLoaded = true;

  async predictChain(
    analysis: TrackAnalysisReport,
    target: TargetProfile
  ): Promise<{
    params: MasteringChainParams;
    inputTensor: ReturnType<typeof extractModelInputTensor>;
    notes: string;
  }> {
    const inputTensor = extractModelInputTensor(analysis, target);
    const result = computeAdaptiveMaster(analysis, target, analysis.detectedStyle);
    return {
      params: result.recommendedParams,
      inputTensor,
      notes: result.executiveSummary,
    };
  }
}

export function computeAdaptiveMaster(
  analysis: TrackAnalysisReport,
  target: TargetProfile,
  styleOverride?: MasteringStyleId
): AiMasteringResult {
  const activeStyle = styleOverride ?? analysis.detectedStyle;

  // Start from the closest curated style preset as structural anchor
  const basePreset =
    MASTERING_PRESETS.find((p) => p.styleId === activeStyle) ?? MASTERING_PRESETS[0];
  const params: MasteringChainParams = structuredClone(basePreset.params);
  const recs: AiRecommendation[] = [];

  const spec = analysis.spectrum;

  // 1. Input Headroom Normalization
  // Ensure clean headroom before EQ/Dynamics if the unmastered mix peaks too hot (> -1.5 dBTP)
  // or is excessively quiet (< -8 dBTP)
  let inputTrim = 0;
  if (analysis.truePeakDb > -1.2) {
    inputTrim = round1(clamp(-2.5 - analysis.truePeakDb, -9, -0.5));
  } else if (analysis.truePeakDb < -9.0 && analysis.integratedLufs < -22) {
    inputTrim = round1(clamp((-4.0 - analysis.truePeakDb) * 0.5, 0, 5.0));
  }
  params.inputGainDb = inputTrim;
  if (Math.abs(inputTrim) >= 0.4) {
    recs.push({
      id: 'rec_input_trim',
      module: 'Input Trim',
      title: inputTrim < 0 ? 'Restore Pre-Chain Headroom' : 'Optimize Input Gain Staging',
      reason:
        inputTrim < 0
          ? 'Your mix enters close to 0 dBFS, leaving little headroom for additive EQ and harmonic excitation.'
          : 'Your raw mix has conservative peak levels; raising input gain puts the multiband & dynamic EQ detectors in their sweet spot.',
      measuredEvidence: `Measured True Peak: ${analysis.truePeakDb.toFixed(1)} dBTP · Integrated: ${analysis.integratedLufs.toFixed(1)} LUFS`,
      parameterSummary: `Input Gain → ${inputTrim > 0 ? '+' : ''}${inputTrim.toFixed(1)} dB`,
      priority: 'high',
      applied: true,
      applyPatch: (cur) => ({ ...cur, inputGainDb: inputTrim }),
    });
  }

  // 2. Sub-Rumble HPF & Low-End Punch Adaptation
  const subExcess = spec.subEnergyDb - spec.bassEnergyDb;
  const hpfFreq = activeStyle === 'hiphop_trap' ? 24 : activeStyle === 'dangdut_koplo' ? 35 : 30;
  params.eqBands[0].freq = hpfFreq;

  const bassVsMid = spec.bassEnergyDb - spec.midEnergyDb;
  let lowPunchGain = 0;
  if (activeStyle === 'dangdut_koplo') {
    lowPunchGain = round1(clamp(2.8 - bassVsMid * 0.25, -1.5, 3.8));
  } else if (activeStyle === 'edm_club' || activeStyle === 'hiphop_trap') {
    lowPunchGain = round1(clamp(2.4 - bassVsMid * 0.25, -2.0, 3.5));
  } else {
    lowPunchGain = round1(clamp(1.2 - bassVsMid * 0.22, -2.0, 2.5));
  }
  params.eqBands[1].gain = lowPunchGain;

  if (Math.abs(lowPunchGain) >= 0.5 || subExcess > 1.5) {
    recs.push({
      id: 'rec_low_end',
      module: '7-Band AI EQ · Sub & Low Punch',
      title:
        lowPunchGain >= 0
          ? 'Shape Sub-Rumble & Reinforce Fundamental Punch'
          : 'Tame Excess Low-End Weight',
      reason:
        activeStyle === 'dangdut_koplo'
          ? 'Sets a steep 35 Hz high-pass to clear wasted sub-rumble while tuning ~90 Hz for tight kendang "dut" and bass definition.'
          : 'Aligns low-frequency weight (60–140 Hz) against midrange density so the master translates on both club subs and small speakers.',
      measuredEvidence: `Sub (20–60 Hz): ${spec.subEnergyDb.toFixed(1)} dB · Punch (60–140 Hz): ${spec.bassEnergyDb.toFixed(1)} dB`,
      parameterSummary: `HPF ${hpfFreq} Hz · ${params.eqBands[1].freq} Hz ${lowPunchGain >= 0 ? '+' : ''}${lowPunchGain.toFixed(1)} dB`,
      priority: 'high',
      applied: true,
      applyPatch: (cur) => {
        const next = structuredClone(cur);
        next.eqBands[0].freq = hpfFreq;
        next.eqBands[1].gain = lowPunchGain;
        return next;
      },
    });
  }

  // 3. Low-Mid Mud Control (140-350 Hz) + Dynamic EQ Band 1
  const mudDelta = spec.lowMidEnergyDb - spec.midEnergyDb;
  const mudCut = round1(clamp(-0.9 - mudDelta * 0.35, -3.8, 0.5));
  const dynMudRange = round1(clamp(-1.8 - Math.max(0, mudDelta) * 0.45, -5.5, -1.0));
  params.eqBands[2].gain = mudCut;
  params.dynLowMid.rangeDb = dynMudRange;

  if (mudCut <= -0.6) {
    recs.push({
      id: 'rec_mud_control',
      module: 'AI EQ + Dynamic EQ · 240 Hz Mud',
      title: 'Clear Boxy Low-Mid Buildup Dynamically',
      reason:
        'Excess energy between 140–350 Hz masks vocal intelligibility and steals limiter headroom. Combining a static carve with dynamic attenuation keeps warmth on quiet sections while tightening dense choruses.',
      measuredEvidence: `140–350 Hz vs Mid delta: ${mudDelta >= 0 ? '+' : ''}${mudDelta.toFixed(1)} dB`,
      parameterSummary: `EQ 240 Hz ${mudCut.toFixed(1)} dB · DynEQ max dip ${dynMudRange.toFixed(1)} dB`,
      priority: 'high',
      applied: true,
      applyPatch: (cur) => {
        const next = structuredClone(cur);
        next.eqBands[2].gain = mudCut;
        next.dynLowMid.rangeDb = dynMudRange;
        return next;
      },
    });
  }

  // 4. Vocal Presence / Karaoke Pocket (1.2–4 kHz) & Harshness De-Ess
  const presDelta = spec.presenceEnergyDb - spec.midEnergyDb;
  let presenceGain = 0;
  if (activeStyle === 'karaoke') {
    presenceGain = round1(clamp(-1.8 - presDelta * 0.15, -3.2, -0.8));
  } else if (activeStyle === 'indonesian_pop' || activeStyle === 'dangdut_koplo') {
    presenceGain = round1(clamp(-0.5 - presDelta * 0.35, -1.5, 2.8));
  } else {
    presenceGain = round1(clamp(-1.0 - presDelta * 0.3, -2.0, 2.4));
  }
  params.eqBands[4].gain = presenceGain;

  const harshnessExcess = spec.brillianceDb - spec.presenceEnergyDb;
  const dynHarshRange = round1(clamp(-2.2 - Math.max(0, harshnessExcess + 2) * 0.4, -5.5, -1.2));
  params.dynHighMid.rangeDb = dynHarshRange;

  recs.push({
    id: 'rec_presence_clarity',
    module: 'AI EQ + Dynamic EQ · Presence & Harshness',
    title:
      activeStyle === 'karaoke'
        ? 'Carve Live Microphone Pocket in Center Midrange'
        : 'Balance Vocal Presence & Smooth Sibilance Peaks',
    reason:
      activeStyle === 'karaoke'
        ? 'Reduces dense 2.2 kHz backing-track energy so a live singer sits effortlessly on top without fighting the instrumental.'
        : 'Brings lead vocal and melody articulation forward while Dynamic EQ at 3.8 kHz catches harsh vocal/cymbal spikes only when triggered.',
    measuredEvidence: `1.2–4 kHz Presence: ${spec.presenceEnergyDb.toFixed(1)} dB · 4–10 kHz Brilliance: ${spec.brillianceDb.toFixed(1)} dB`,
    parameterSummary: `EQ ${params.eqBands[4].freq} Hz ${presenceGain >= 0 ? '+' : ''}${presenceGain.toFixed(1)} dB · DynEQ 3.8 kHz ${dynHarshRange.toFixed(1)} dB`,
    priority: 'medium',
    applied: true,
    applyPatch: (cur) => {
      const next = structuredClone(cur);
      next.eqBands[4].gain = presenceGain;
      next.dynHighMid.rangeDb = dynHarshRange;
      return next;
    },
  });

  // 5. High Air Shelf + Harmonic Exciter
  const airDeficit = spec.midEnergyDb - 13 - spec.airEnergyDb;
  const airGain = round1(clamp(1.0 + airDeficit * 0.25, -1.0, 3.0));
  const excMix = Math.round(clamp(18 + Math.max(0, airDeficit) * 3, 10, 36));
  params.eqBands[6].gain = airGain;
  params.exciter.mixPct = excMix;

  recs.push({
    id: 'rec_air_exciter',
    module: 'Air Shelf + Harmonic Exciter',
    title: 'Restore Open Top-End Sheen & Harmonic Density',
    reason:
      airDeficit > 0
        ? 'Upper frequencies above 10 kHz roll off faster than commercial references; adding gentle air EQ plus harmonic excitation brings sparkle without brittle boosting.'
        : 'Top-end extension is already bright; light harmonic saturation glues highs smoothly without ear fatigue.',
    measuredEvidence: `10–20 kHz Air: ${spec.airEnergyDb.toFixed(1)} dB · Spectral Tilt: ${spec.spectralTiltDbPerOct.toFixed(2)} dB/oct`,
    parameterSummary: `Air Shelf ${airGain >= 0 ? '+' : ''}${airGain.toFixed(1)} dB · Exciter Mix ${excMix}%`,
    priority: 'low',
    applied: true,
    applyPatch: (cur) => {
      const next = structuredClone(cur);
      next.eqBands[6].gain = airGain;
      next.exciter.mixPct = excMix;
      return next;
    },
  });

  // 6. Stereo Imager & Sub Mono Lock
  let targetWidth = 108;
  if (spec.midSideRatio < 0.32) {
    targetWidth = 122; // Narrow mix -> widen tastefully
  } else if (spec.midSideRatio > 0.78 || analysis.stereoCorrelation < 0.35) {
    targetWidth = 96; // Over-wide / phase risk -> tighten
  } else if (activeStyle === 'karaoke') {
    targetWidth = 126;
  }
  const monoHz = activeStyle === 'dangdut_koplo' || activeStyle === 'edm_club' ? 135 : 110;
  params.imager.widthPct = targetWidth;
  params.imager.monoMakerHz = monoHz;

  recs.push({
    id: 'rec_stereo_imager',
    module: 'M/S Stereo Imager',
    title:
      targetWidth > 110
        ? 'Expand Mid/High Stereo Field with Mono Sub Lock'
        : 'Stabilize Phase Correlation & Sub Focus',
    reason:
      targetWidth > 110
        ? `Your mix has a conservative stereo spread (M/S ratio ${spec.midSideRatio.toFixed(2)}). Widening above ${monoHz} Hz adds depth while locking bass mono.`
        : `Protects mono compatibility on club/PA systems and phones by keeping frequencies below ${monoHz} Hz strictly centered.`,
    measuredEvidence: `Correlation: ${analysis.stereoCorrelation.toFixed(2)} · M/S Ratio: ${spec.midSideRatio.toFixed(2)}`,
    parameterSummary: `Mono Maker ${monoHz} Hz · Stereo Width ${targetWidth}%`,
    priority: 'medium',
    applied: true,
    applyPatch: (cur) => {
      const next = structuredClone(cur);
      next.imager.widthPct = targetWidth;
      next.imager.monoMakerHz = monoHz;
      return next;
    },
  });

  // 7. Dynamics, Soft Clipper & True-Peak Limiter Calibration for Target LUFS
  // Estimate post-input & post-EQ loudness, then allocate gain between Clipper + Limiter
  const effectiveInputLufs = analysis.integratedLufs + inputTrim;
  const neededGainDb = clamp(target.targetLufs - effectiveInputLufs, -4, 14);

  const highCrest = analysis.crestFactorDb > target.targetCrestMax + 1.5;
  const clipperDrive = round1(
    clamp(neededGainDb > 4 ? (highCrest ? 2.4 : 1.5) : 0.8, 0, 4.5)
  );
  const limiterDrive = round1(
    clamp(neededGainDb - clipperDrive * 0.75 - 0.8, 0.5, 13.5)
  );
  const ceilingDb = target.maxTruePeakDb;

  params.clipper.driveDb = clipperDrive;
  params.clipper.ceilingDb = Math.min(-0.2, ceilingDb + 0.4);
  params.limiter.driveDb = limiterDrive;
  params.limiter.ceilingDb = ceilingDb;
  params.limiter.truePeak = true;

  recs.push({
    id: 'rec_loudness_limiter',
    module: 'Soft Clipper + True-Peak Limiter',
    title: `Calibrate Loudness Toward ${target.targetLufs.toFixed(1)} LUFS (${target.name})`,
    reason:
      highCrest
        ? `Track crest factor is ${analysis.crestFactorDb.toFixed(1)} dB. Using ${clipperDrive.toFixed(1)} dB of soft clipping shaves transient spikes before the lookahead limiter, achieving ${target.targetLufs.toFixed(1)} LUFS with less pumping.`
        : `Applies clean lookahead limiting with a ${ceilingDb.toFixed(1)} dBTP brickwall ceiling to hit ${target.targetLufs.toFixed(1)} LUFS while preventing inter-sample codec distortion.`,
    measuredEvidence: `Measured: ${analysis.integratedLufs.toFixed(1)} LUFS · Crest: ${analysis.crestFactorDb.toFixed(1)} dB · Needed Gain: ${neededGainDb >= 0 ? '+' : ''}${neededGainDb.toFixed(1)} dB`,
    parameterSummary: `Clipper +${clipperDrive.toFixed(1)} dB · Limiter +${limiterDrive.toFixed(1)} dB @ ${ceilingDb.toFixed(1)} dBTP`,
    priority: 'high',
    applied: true,
    applyPatch: (cur) => {
      const next = structuredClone(cur);
      next.clipper.driveDb = clipperDrive;
      next.clipper.ceilingDb = Math.min(-0.2, ceilingDb + 0.4);
      next.limiter.driveDb = limiterDrive;
      next.limiter.ceilingDb = ceilingDb;
      next.limiter.truePeak = true;
      return next;
    },
  });

  const executiveSummary = `Analyzed ${analysis.durationSec.toFixed(1)}s track (${analysis.integratedLufs.toFixed(1)} LUFS, ${analysis.crestFactorDb.toFixed(1)} dB crest, ${analysis.detectedStyleLabel}). Configured 7-module mastering chain toward ${target.name} (${target.targetLufs.toFixed(1)} LUFS, ${target.maxTruePeakDb.toFixed(1)} dBTP) using Rule-Based Adaptive Baseline v1.`;

  return {
    engineName: 'Rule-Based Adaptive DSP Baseline v1',
    modelBackendId: 'rule_based_baseline_v1',
    analysis,
    target,
    recommendedParams: params,
    recommendations: recs,
    executiveSummary,
  };
}
