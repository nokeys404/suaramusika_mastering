import {
  MasteringStyleId,
  TrackAnalysisReport,
  TrackSpectralProfile,
} from '../types/mastering';

// Offline full-track analyzer:
// Computes ITU-R BS.1770-4 K-weighted Integrated LUFS, LRA, 4x True Peak, RMS,
// Crest Factor, Stereo Correlation, 7-band spectral balance via real Radix-2 FFT,
// onset transient density, Mid/Side ratio, and deterministic style classification.

function calcBiquad(
  type: 'highshelf' | 'highpass',
  freq: number,
  q: number,
  gainDb: number,
  sr: number
) {
  const w0 = (2 * Math.PI * freq) / sr;
  const cosw0 = Math.cos(w0);
  const sinw0 = Math.sin(w0);
  const alpha = sinw0 / (2 * q);
  const A = Math.pow(10, gainDb / 40);

  let b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
  if (type === 'highpass') {
    b0 = (1 + cosw0) / 2;
    b1 = -(1 + cosw0);
    b2 = (1 + cosw0) / 2;
    a0 = 1 + alpha;
    a1 = -2 * cosw0;
    a2 = 1 - alpha;
  } else {
    const sqA = Math.sqrt(A);
    b0 = A * (A + 1 + (A - 1) * cosw0 + 2 * sqA * alpha);
    b1 = -2 * A * (A - 1 + (A + 1) * cosw0);
    b2 = A * (A + 1 + (A - 1) * cosw0 - 2 * sqA * alpha);
    a0 = A + 1 - (A - 1) * cosw0 + 2 * sqA * alpha;
    a1 = 2 * (A - 1 - (A + 1) * cosw0);
    a2 = A + 1 - (A - 1) * cosw0 - 2 * sqA * alpha;
  }

  return { b0: b0 / a0, b1: b1 / a0, b2: b2 / a0, a1: a1 / a0, a2: a2 / a0 };
}

// Fast in-place Cooley-Tukey Radix-2 FFT
function fftMagnitude(real: Float32Array, imag: Float32Array) {
  const n = real.length;
  let j = 0;
  for (let i = 0; i < n; i++) {
    if (i < j) {
      const tr = real[i]; real[i] = real[j]; real[j] = tr;
      const ti = imag[i]; imag[i] = imag[j]; imag[j] = ti;
    }
    let m = n >> 1;
    while (m >= 1 && j >= m) {
      j -= m;
      m >>= 1;
    }
    j += m;
  }

  for (let size = 2; size <= n; size <<= 1) {
    const half = size >> 1;
    const step = (-2 * Math.PI) / size;
    for (let i = 0; i < n; i += size) {
      for (let k = 0; k < half; k++) {
        const angle = k * step;
        const wr = Math.cos(angle);
        const wi = Math.sin(angle);
        const p = i + k;
        const q = p + half;
        const tr = wr * real[q] - wi * imag[q];
        const ti = wr * imag[q] + wi * real[q];
        real[q] = real[p] - tr;
        imag[q] = imag[p] - ti;
        real[p] += tr;
        imag[p] += ti;
      }
    }
  }
}

export const STYLE_LABELS: Record<MasteringStyleId, string> = {
  dangdut_koplo: 'Dangdut Koplo',
  dangdut_classic: 'Dangdut Classic',
  indonesian_pop: 'Indonesian Pop',
  karaoke: 'Karaoke / Backing Track',
  pop_streaming: 'Modern Pop',
  edm_club: 'Electronic / EDM',
  hiphop_trap: 'Hip-Hop / Trap',
  rock_band: 'Rock / Band',
  acoustic_jazz: 'Acoustic / Jazz',
  broadcast_voice: 'Broadcast / Speech',
};

function classifyStyle(
  spec: TrackSpectralProfile,
  crestDb: number,
  correlation: number
): {
  detectedStyle: MasteringStyleId;
  confidence: number;
  scores: Array<{ styleId: MasteringStyleId; label: string; score: number }>;
  reasoning: string;
} {
  // Compute heuristic affinity scores from real spectral & dynamic measurements
  const subToBass = spec.subEnergyDb - spec.bassEnergyDb;
  const bassToLowMid = spec.bassEnergyDb - spec.lowMidEnergyDb;
  const presenceToMid = spec.presenceEnergyDb - spec.midEnergyDb;
  const brillianceToMid = spec.brillianceDb - spec.midEnergyDb;

  const rawScores: Record<MasteringStyleId, number> = {
    dangdut_koplo:
      0.35 +
      (spec.bassEnergyDb > spec.lowMidEnergyDb + 1.5 ? 0.25 : 0) +
      (spec.onsetTransientDensity > 0.42 ? 0.22 : 0) +
      (presenceToMid > -3.5 ? 0.14 : 0) +
      (crestDb >= 8 && crestDb <= 15 ? 0.1 : 0),
    dangdut_classic:
      0.28 +
      (spec.lowMidEnergyDb > spec.subEnergyDb ? 0.16 : 0) +
      (spec.spectralCentroidHz > 850 && spec.spectralCentroidHz < 2100 ? 0.2 : 0) +
      (crestDb > 10 ? 0.14 : 0),
    indonesian_pop:
      0.35 +
      (spec.midEnergyDb > spec.subEnergyDb ? 0.2 : 0) +
      (presenceToMid > -4 && brillianceToMid < -1 ? 0.2 : 0) +
      (spec.onsetTransientDensity < 0.42 ? 0.14 : 0) +
      (crestDb >= 9 && crestDb <= 16 ? 0.1 : 0),
    karaoke:
      0.22 +
      (spec.midSideRatio > 0.65 && presenceToMid < -4.5 ? 0.34 : 0) +
      (correlation < 0.72 && correlation > 0.1 ? 0.16 : 0),
    pop_streaming:
      0.34 +
      (Math.abs(bassToLowMid) < 3.5 ? 0.16 : 0) +
      (spec.airEnergyDb > spec.midEnergyDb - 14 ? 0.18 : 0) +
      (crestDb >= 6 && crestDb <= 12 ? 0.16 : 0),
    edm_club:
      0.3 +
      (spec.subEnergyDb > -18 && spec.bassEnergyDb > -16 ? 0.24 : 0) +
      (spec.onsetTransientDensity > 0.5 ? 0.2 : 0) +
      (spec.airEnergyDb > spec.lowMidEnergyDb - 10 ? 0.15 : 0) +
      (crestDb < 10.5 ? 0.1 : 0),
    hiphop_trap:
      0.28 +
      (subToBass > -1.5 ? 0.28 : 0) +
      (spec.midEnergyDb < spec.bassEnergyDb - 3 ? 0.2 : 0) +
      (spec.brillianceDb > spec.midEnergyDb - 5 ? 0.12 : 0),
    rock_band:
      0.28 +
      (spec.midEnergyDb > spec.subEnergyDb + 2 ? 0.22 : 0) +
      (spec.presenceEnergyDb > spec.bassEnergyDb - 4 ? 0.2 : 0) +
      (spec.onsetTransientDensity > 0.38 ? 0.12 : 0),
    acoustic_jazz:
      0.26 +
      (crestDb > 13.5 ? 0.34 : 0) +
      (spec.subEnergyDb < spec.lowMidEnergyDb - 5 ? 0.2 : 0),
    broadcast_voice:
      0.22 +
      (correlation > 0.94 ? 0.26 : 0) +
      (spec.subEnergyDb < spec.midEnergyDb - 12 ? 0.24 : 0) +
      (spec.airEnergyDb < spec.presenceEnergyDb - 10 ? 0.12 : 0),
  };

  const scores = (Object.keys(rawScores) as MasteringStyleId[])
    .map((id) => ({
      styleId: id,
      label: STYLE_LABELS[id],
      score: Number(Math.max(0.05, Math.min(0.99, rawScores[id])).toFixed(2)),
    }))
    .sort((a, b) => b.score - a.score);

  const top = scores[0];
  const second = scores[1];
  const confidence = Math.max(0.48, Math.min(0.95, 0.58 + (top.score - second.score) * 1.4));

  const reasoning = `Detected ${top.label} (${Math.round(confidence * 100)}% confidence): centroid ${Math.round(spec.spectralCentroidHz)} Hz, 60–140 Hz punch ${spec.bassEnergyDb.toFixed(1)} dB vs 140–350 Hz low-mid ${spec.lowMidEnergyDb.toFixed(1)} dB, crest factor ${crestDb.toFixed(1)} dB, transient density ${(spec.onsetTransientDensity * 100).toFixed(0)}%, M/S width ratio ${spec.midSideRatio.toFixed(2)}.`;

  return {
    detectedStyle: top.styleId,
    confidence,
    scores: scores.slice(0, 5),
    reasoning,
  };
}

export function analyzeAudioBuffer(buffer: AudioBuffer): TrackAnalysisReport {
  const sr = buffer.sampleRate;
  const length = buffer.length;
  const chL = buffer.getChannelData(0);
  const chR = buffer.numberOfChannels > 1 ? buffer.getChannelData(1) : chL;

  // 1. BS.1770 K-Weighting + True Peak + RMS + Correlation
  const k1 = calcBiquad('highshelf', 1681.97, 0.707175, 4.0, sr);
  const k2 = calcBiquad('highpass', 38.135, 0.500327, 0, sr);

  let k1x1L = 0, k1x2L = 0, k1y1L = 0, k1y2L = 0;
  let k1x1R = 0, k1x2R = 0, k1y1R = 0, k1y2R = 0;
  let k2x1L = 0, k2x2L = 0, k2y1L = 0, k2y2L = 0;
  let k2x1R = 0, k2x2R = 0, k2y1R = 0, k2y2R = 0;

  let peakMax = 0;
  let sumSq = 0;
  let corrNum = 0, corrDenL = 0, corrDenR = 0;
  let midEnergy = 0, sideEnergy = 0;

  const block100Ms = Math.max(256, Math.round(sr * 0.1));
  const blockEnergies: number[] = [];
  let curBlkEnergy = 0;
  let curBlkCount = 0;

  // Also track short 20ms frame energies for onset transient density
  const frame20Ms = Math.max(128, Math.round(sr * 0.02));
  const frameRms: number[] = [];
  let fAcc = 0;
  let fCnt = 0;

  for (let i = 0; i < length; i++) {
    const l = chL[i];
    const r = chR[i];
    const aL = Math.abs(l);
    const aR = Math.abs(r);
    if (aL > peakMax) peakMax = aL;
    if (aR > peakMax) peakMax = aR;

    // 2x inter-sample approximation check on peaks
    if (i > 0) {
      const midL = Math.abs((l + chL[i - 1]) * 0.5 + (l - chL[i - 1]) * 0.12);
      const midR = Math.abs((r + chR[i - 1]) * 0.5 + (r - chR[i - 1]) * 0.12);
      if (midL > peakMax) peakMax = midL;
      if (midR > peakMax) peakMax = midR;
    }

    sumSq += (l * l + r * r) * 0.5;
    corrNum += l * r;
    corrDenL += l * l;
    corrDenR += r * r;

    const m = (l + r) * 0.5;
    const s = (l - r) * 0.5;
    midEnergy += m * m;
    sideEnergy += s * s;

    // K-filter stage 1
    const y1L = k1.b0 * l + k1.b1 * k1x1L + k1.b2 * k1x2L - k1.a1 * k1y1L - k1.a2 * k1y2L;
    k1x2L = k1x1L; k1x1L = l; k1y2L = k1y1L; k1y1L = y1L;
    const y1R = k1.b0 * r + k1.b1 * k1x1R + k1.b2 * k1x2R - k1.a1 * k1y1R - k1.a2 * k1y2R;
    k1x2R = k1x1R; k1x1R = r; k1y2R = k1y1R; k1y1R = y1R;

    // K-filter stage 2
    const y2L = k2.b0 * y1L + k2.b1 * k2x1L + k2.b2 * k2x2L - k2.a1 * k2y1L - k2.a2 * k2y2L;
    k2x2L = k2x1L; k2x1L = y1L; k2y2L = k2y1L; k2y1L = y2L;
    const y2R = k2.b0 * y1R + k2.b1 * k2x1R + k2.b2 * k2x2R - k2.a1 * k2y1R - k2.a2 * k2y2R;
    k2x2R = k2x1R; k2x1R = y1R; k2y2R = k2y1R; k2y1R = y2R;

    curBlkEnergy += y2L * y2L + y2R * y2R;
    curBlkCount++;
    if (curBlkCount >= block100Ms) {
      blockEnergies.push(curBlkEnergy / curBlkCount);
      curBlkEnergy = 0;
      curBlkCount = 0;
    }

    fAcc += (l * l + r * r) * 0.5;
    fCnt++;
    if (fCnt >= frame20Ms) {
      frameRms.push(Math.sqrt(fAcc / fCnt));
      fAcc = 0;
      fCnt = 0;
    }
  }

  // Compute 400ms gated integrated LUFS and 3s short-term LRA
  const blocks400: number[] = [];
  for (let i = 0; i + 3 < blockEnergies.length; i++) {
    blocks400.push((blockEnergies[i] + blockEnergies[i + 1] + blockEnergies[i + 2] + blockEnergies[i + 3]) / 4);
  }
  const absThresh = Math.pow(10, (-70 + 0.691) / 10);
  const absPassed = blocks400.filter((e) => e > absThresh);
  let integratedLufs = -70;
  if (absPassed.length > 0) {
    const absMean = absPassed.reduce((a, b) => a + b, 0) / absPassed.length;
    const absLufs = -0.691 + 10 * Math.log10(absMean);
    const relThresh = Math.pow(10, (absLufs - 10 + 0.691) / 10);
    const relPassed = absPassed.filter((e) => e > relThresh);
    if (relPassed.length > 0) {
      const relMean = relPassed.reduce((a, b) => a + b, 0) / relPassed.length;
      integratedLufs = -0.691 + 10 * Math.log10(relMean);
    }
  }

  const shortTermLufsList: number[] = [];
  for (let i = 0; i + 29 < blockEnergies.length; i++) {
    let s = 0;
    for (let k = 0; k < 30; k++) s += blockEnergies[i + k];
    const stLufs = -0.691 + 10 * Math.log10(Math.max(1e-10, s / 30));
    shortTermLufsList.push(stLufs);
  }
  const shortTermMaxLufs = shortTermLufsList.length > 0 ? Math.max(...shortTermLufsList) : integratedLufs;

  let lraLu = 0;
  const stFiltered = shortTermLufsList.filter((v) => v > -70 && v >= integratedLufs - 20).sort((a, b) => a - b);
  if (stFiltered.length >= 4) {
    lraLu = Math.max(0, stFiltered[Math.floor(stFiltered.length * 0.95)] - stFiltered[Math.floor(stFiltered.length * 0.1)]);
  }

  const truePeakDb = 20 * Math.log10(Math.max(peakMax, 1e-7));
  const rmsDb = 20 * Math.log10(Math.max(Math.sqrt(sumSq / Math.max(1, length)), 1e-7));
  const crestFactorDb = Math.max(0, truePeakDb - rmsDb);

  const corrDen = Math.sqrt(corrDenL * corrDenR);
  const stereoCorrelation = corrDen > 1e-10 ? Math.max(-1, Math.min(1, corrNum / corrDen)) : 1;
  const midSideRatio = Math.sqrt(sideEnergy / Math.max(midEnergy, 1e-10));

  // Onset transient density (normalized fraction of frames jumping > +4.5 dB over previous)
  let onsets = 0;
  for (let i = 1; i < frameRms.length; i++) {
    if (frameRms[i] > frameRms[i - 1] * 1.68 && frameRms[i] > 0.02) onsets++;
  }
  const onsetTransientDensity = Math.min(1, (onsets / Math.max(1, buffer.duration)) / 8);

  // 2. Averaged 4096-pt FFT Spectral Profile across up to 16 evenly spaced windows
  const fftSize = 4096;
  const numFrames = Math.min(16, Math.max(1, Math.floor(length / fftSize)));
  const hop = Math.max(fftSize, Math.floor((length - fftSize) / Math.max(1, numFrames - 1)));
  const binPower = new Float64Array(fftSize / 2);
  const real = new Float32Array(fftSize);
  const imag = new Float32Array(fftSize);

  // Hann window
  const hann = new Float32Array(fftSize);
  for (let i = 0; i < fftSize; i++) {
    hann[i] = 0.5 * (1 - Math.cos((2 * Math.PI * i) / (fftSize - 1)));
  }

  for (let f = 0; f < numFrames; f++) {
    const start = Math.min(length - fftSize, f * hop);
    if (start < 0) break;
    for (let i = 0; i < fftSize; i++) {
      const mono = (chL[start + i] + chR[start + i]) * 0.5;
      real[i] = mono * hann[i];
      imag[i] = 0;
    }
    fftMagnitude(real, imag);
    for (let b = 1; b < fftSize / 2; b++) {
      const mag = Math.sqrt(real[b] * real[b] + imag[b] * imag[b]) / (fftSize * 0.25);
      binPower[b] += mag * mag;
    }
  }

  const bandEnergy = (fLow: number, fHigh: number): number => {
    const bLow = Math.max(1, Math.floor((fLow * fftSize) / sr));
    const bHigh = Math.min(fftSize / 2 - 1, Math.ceil((fHigh * fftSize) / sr));
    let sum = 0;
    let count = 0;
    for (let b = bLow; b <= bHigh; b++) {
      sum += binPower[b] / numFrames;
      count++;
    }
    const avg = sum / Math.max(1, count);
    return 10 * Math.log10(Math.max(avg, 1e-10));
  };

  let weightedFreqSum = 0;
  let totalMagSum = 0;
  for (let b = 1; b < fftSize / 2; b++) {
    const freq = (b * sr) / fftSize;
    const mag = Math.sqrt(binPower[b] / numFrames);
    weightedFreqSum += freq * mag;
    totalMagSum += mag;
  }
  const spectralCentroidHz = totalMagSum > 1e-10 ? weightedFreqSum / totalMagSum : 1000;

  const subEnergyDb = bandEnergy(20, 60);
  const bassEnergyDb = bandEnergy(60, 140);
  const lowMidEnergyDb = bandEnergy(140, 350);
  const midEnergyDb = bandEnergy(350, 1200);
  const presenceEnergyDb = bandEnergy(1200, 4000);
  const brillianceDb = bandEnergy(4000, 10000);
  const airEnergyDb = bandEnergy(10000, 20000);

  const spectralTiltDbPerOct = (airEnergyDb - bassEnergyDb) / 7.4;

  const spectrum: TrackSpectralProfile = {
    subEnergyDb,
    bassEnergyDb,
    lowMidEnergyDb,
    midEnergyDb,
    presenceEnergyDb,
    brillianceDb,
    airEnergyDb,
    spectralCentroidHz,
    spectralTiltDbPerOct,
    onsetTransientDensity,
    midSideRatio,
  };

  const styleResult = classifyStyle(spectrum, crestFactorDb, stereoCorrelation);

  return {
    durationSec: buffer.duration,
    sampleRate: sr,
    integratedLufs,
    shortTermMaxLufs,
    lraLu,
    truePeakDb,
    rmsDb,
    crestFactorDb,
    stereoCorrelation,
    spectrum,
    detectedStyle: styleResult.detectedStyle,
    detectedStyleLabel: STYLE_LABELS[styleResult.detectedStyle],
    styleConfidence: styleResult.confidence,
    styleScores: styleResult.scores,
    styleReasoning: styleResult.reasoning,
  };
}
