// Self-contained AudioWorkletProcessor script executed in live AudioContext
// (both file playback & continuous live mic/interface streaming) and OfflineAudioContext.
// Implements: Dynamic EQ (2 bands), 3-band LR4 Multiband, Broadband Compressor,
// Bus Glue Compressor, Harmonic Exciter, Stereo M/S Imager + Mono Maker, Soft Clipper,
// Configurable Lookahead 4x Oversampled True-Peak Limiter + Emergency Limiter,
// Smoothed parameter transitions, and continuous BS.1770 LUFS + Mid/Side + Low/Mid/High metering.

export const MASTERING_WORKLET_CODE = `
class MasteringDspProcessor extends AudioWorkletProcessor {
  static get parameterDescriptors() {
    return [];
  }

  constructor() {
    super();
    this.sr = sampleRate || 48000;

    this.cfg = {
      globalBypass: false,
      emergencyLimiter: true,
      qualityMode: 'balanced_broadcast',
      dynamicEqEnabled: true,
      dynLowMid: { enabled: true, freq: 240, q: 2.2, thresholdDb: -22, rangeDb: -3.5, attackMs: 12, releaseMs: 140 },
      dynHighMid: { enabled: true, freq: 3800, q: 2.4, thresholdDb: -20, rangeDb: -3.5, attackMs: 6, releaseMs: 110 },
      dynamics: {
        enabled: true,
        lowCrossHz: 140,
        highCrossHz: 2800,
        low: { thresholdDb: -20, ratio: 2.4, makeupDb: 0.8 },
        mid: { thresholdDb: -18, ratio: 2.0, makeupDb: 0.5 },
        high: { thresholdDb: -21, ratio: 2.2, makeupDb: 0.6 },
        glueEnabled: true,
        glueThresholdDb: -14,
        glueRatio: 2.0,
        glueAttackMs: 18,
        glueReleaseMs: 180,
        glueMakeupDb: 1.0,
        glueMixPct: 85,
        broadbandEnabled: true,
        broadbandThresholdDb: -19,
        broadbandRatio: 1.8,
        broadbandAttackMs: 12,
        broadbandReleaseMs: 140,
        broadbandMakeupDb: 0.6
      },
      exciter: { enabled: true, freqHz: 3200, drivePct: 22, mixPct: 24, warmthEvenPct: 60 },
      imager: { enabled: true, monoMakerEnabled: true, monoMakerHz: 115, widthPct: 108 },
      clipper: { enabled: true, driveDb: 1.2, ceilingDb: -0.5, softnessPct: 65 },
      limiter: { enabled: true, driveDb: 2.5, ceilingDb: -1.0, releaseMs: 110, truePeak: true, lookaheadMs: 1.3 }
    };

    // Smoothed scalar targets to prevent clicks/pops when AI or user moves sliders
    this.smooth = {
      imgWidth: 1.08,
      excMix: 0.15,
      clipDrive: 1.15,
      limDrive: 1.33,
      limCeil: 0.891,
      bbMakeup: 1.07,
      glueMakeup: 1.12
    };

    this._initFilters();
    this._initDynamics();
    this._initMetering();
    this._blockCounter = 0;

    this.port.onmessage = (e) => {
      if (e.data && e.data.type === 'updateConfig') {
        this.cfg = e.data.config;
        this._updateFilterCoeffs();
      } else if (e.data && e.data.type === 'resetMeters') {
        this._resetIntegratedMeters();
      }
    };
  }

  _dbToLin(db) {
    return Math.pow(10, db / 20);
  }

  _linToDb(lin) {
    return 20 * Math.log10(Math.max(lin, 1e-7));
  }

  _calcBiquad(type, freq, q, gainDb) {
    const w0 = 2 * Math.PI * Math.min(Math.max(freq, 15), this.sr * 0.45) / this.sr;
    const cosw0 = Math.cos(w0);
    const sinw0 = Math.sin(w0);
    const alpha = sinw0 / (2 * Math.max(q, 0.1));
    const A = Math.pow(10, gainDb / 40);

    let b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    if (type === 'lowpass') {
      b0 = (1 - cosw0) / 2; b1 = 1 - cosw0; b2 = (1 - cosw0) / 2;
      a0 = 1 + alpha; a1 = -2 * cosw0; a2 = 1 - alpha;
    } else if (type === 'highpass') {
      b0 = (1 + cosw0) / 2; b1 = -(1 + cosw0); b2 = (1 + cosw0) / 2;
      a0 = 1 + alpha; a1 = -2 * cosw0; a2 = 1 - alpha;
    } else if (type === 'bandpass') {
      b0 = alpha; b1 = 0; b2 = -alpha;
      a0 = 1 + alpha; a1 = -2 * cosw0; a2 = 1 - alpha;
    } else if (type === 'peaking') {
      b0 = 1 + alpha * A; b1 = -2 * cosw0; b2 = 1 - alpha * A;
      a0 = 1 + alpha / A; a1 = -2 * cosw0; a2 = 1 - alpha / A;
    } else if (type === 'highshelf') {
      const sqA = Math.sqrt(A);
      b0 = A * ((A + 1) + (A - 1) * cosw0 + 2 * sqA * alpha);
      b1 = -2 * A * ((A - 1) + (A + 1) * cosw0);
      b2 = A * ((A + 1) + (A - 1) * cosw0 - 2 * sqA * alpha);
      a0 = (A + 1) - (A - 1) * cosw0 + 2 * sqA * alpha;
      a1 = 2 * ((A - 1) - (A + 1) * cosw0);
      a2 = (A + 1) - (A - 1) * cosw0 - 2 * sqA * alpha;
    }
    return {
      b0: b0 / a0, b1: b1 / a0, b2: b2 / a0,
      a1: a1 / a0, a2: a2 / a0
    };
  }

  _makeFilterState() {
    return { x1L: 0, x2L: 0, y1L: 0, y2L: 0, x1R: 0, x2R: 0, y1R: 0, y2R: 0 };
  }

  _runBiquad(c, s, xL, xR) {
    const yL = c.b0 * xL + c.b1 * s.x1L + c.b2 * s.x2L - c.a1 * s.y1L - c.a2 * s.y2L;
    s.x2L = s.x1L; s.x1L = xL; s.y2L = s.y1L; s.y1L = yL;
    const yR = c.b0 * xR + c.b1 * s.x1R + c.b2 * s.x2R - c.a1 * s.y1R - c.a2 * s.y2R;
    s.x2R = s.x1R; s.x1R = xR; s.y2R = s.y1R; s.y1R = yR;
    return [yL, yR];
  }

  _initFilters() {
    this.dynSc1 = this._makeFilterState();
    this.dynCut1 = this._makeFilterState();
    this.dynSc2 = this._makeFilterState();
    this.dynCut2 = this._makeFilterState();

    this.mbLp1A = this._makeFilterState();
    this.mbLp1B = this._makeFilterState();
    this.mbHp1A = this._makeFilterState();
    this.mbHp1B = this._makeFilterState();

    this.mbLp2A = this._makeFilterState();
    this.mbLp2B = this._makeFilterState();
    this.mbHp2A = this._makeFilterState();
    this.mbHp2B = this._makeFilterState();

    this.excHp = this._makeFilterState();
    this.excDcL = { x1: 0, y1: 0 };
    this.excDcR = { x1: 0, y1: 0 };

    this.imgLpA = this._makeFilterState();
    this.imgLpB = this._makeFilterState();
    this.imgHpA = this._makeFilterState();
    this.imgHpB = this._makeFilterState();

    // K-weighting for Output and Input LUFS
    this.kStage1 = this._makeFilterState();
    this.kStage2 = this._makeFilterState();
    this.kInStage1 = this._makeFilterState();
    this.kInStage2 = this._makeFilterState();

    // Continuous 3-band spectral energy detectors (Low <250 Hz, Mid 250-4000 Hz, High >4000 Hz)
    this.anLow = this._makeFilterState();
    this.anMid = this._makeFilterState();
    this.anHigh = this._makeFilterState();

    this._updateFilterCoeffs();
  }

  _updateFilterCoeffs() {
    this.cDynSc1 = this._calcBiquad('bandpass', this.cfg.dynLowMid.freq, this.cfg.dynLowMid.q, 0);
    this.cDynSc2 = this._calcBiquad('bandpass', this.cfg.dynHighMid.freq, this.cfg.dynHighMid.q, 0);

    const bwQ = 0.70710678;
    this.cMbLp1 = this._calcBiquad('lowpass', this.cfg.dynamics.lowCrossHz, bwQ, 0);
    this.cMbHp1 = this._calcBiquad('highpass', this.cfg.dynamics.lowCrossHz, bwQ, 0);
    this.cMbLp2 = this._calcBiquad('lowpass', this.cfg.dynamics.highCrossHz, bwQ, 0);
    this.cMbHp2 = this._calcBiquad('highpass', this.cfg.dynamics.highCrossHz, bwQ, 0);

    this.cExcHp = this._calcBiquad('highpass', this.cfg.exciter.freqHz, 0.707, 0);
    this.cImgLp = this._calcBiquad('lowpass', this.cfg.imager.monoMakerHz, bwQ, 0);
    this.cImgHp = this._calcBiquad('highpass', this.cfg.imager.monoMakerHz, bwQ, 0);

    this.cK1 = this._calcBiquad('highshelf', 1681.97, 0.707175, 4.0);
    this.cK2 = this._calcBiquad('highpass', 38.135, 0.500327, 0);

    this.cAnLow = this._calcBiquad('lowpass', 250, bwQ, 0);
    this.cAnMid = this._calcBiquad('bandpass', 1100, 0.65, 0);
    this.cAnHigh = this._calcBiquad('highpass', 4000, bwQ, 0);
  }

  _initDynamics() {
    this.dynEnv1 = 0;
    this.dynEnv2 = 0;
    this.dynGr1 = 0;
    this.dynGr2 = 0;

    this.mbEnvLow = 0; this.mbEnvMid = 0; this.mbEnvHigh = 0;
    this.mbGrLow = 0; this.mbGrMid = 0; this.mbGrHigh = 0;

    this.bbEnv = 0;
    this.bbGr = 0;

    this.glueEnv = 0;
    this.glueGr = 0;

    // Preallocated maximum lookahead buffer (up to 4ms @ 96kHz = 384 samples) -> zero runtime allocation
    this.maxLookahead = 384;
    this.laBufL = new Float32Array(this.maxLookahead);
    this.laBufR = new Float32Array(this.maxLookahead);
    this.laWriteIdx = 0;
    this.limGain = 1.0;
    this.emergGain = 1.0;
    this.limPrevL = [0, 0, 0, 0];
    this.limPrevR = [0, 0, 0, 0];
    this.limiterGr = 0;
  }

  _initMetering() {
    this.blockSamples = Math.max(128, Math.round(this.sr * 0.1));
    this.curBlockEnergy = 0;
    this.curInBlockEnergy = 0;
    this.curBlockCount = 0;
    this.energyRing = new Float32Array(30);
    this.energyRingIdx = 0;
    this.energyRingFilled = 0;

    this.integratedBlocks = [];
    this.shortTermBlocks = [];

    this.inPeakL = 0;
    this.inPeakR = 0;
    this.samplePeak = 0;
    this.peakL = 0;
    this.peakR = 0;
    this.rmsAccL = 0;
    this.rmsAccR = 0;
    this.corrNum = 0;
    this.corrDenL = 0;
    this.corrDenR = 0;
    this.midAcc = 0;
    this.sideAcc = 0;
    this.lowAcc = 0;
    this.midBandAcc = 0;
    this.highAcc = 0;
    this.clipCount = 0;
    this.clipFlag = false;
    this.meterCount = 0;

    this.lastInputLufs = -70;
    this.lastMomentaryLufs = -70;
    this.lastShortTermLufs = -70;
    this.lastIntegratedLufs = -70;
    this.lastLra = 0;
  }

  _resetIntegratedMeters() {
    this.integratedBlocks = [];
    this.shortTermBlocks = [];
    this.lastIntegratedLufs = -70;
    this.lastLra = 0;
    this.clipCount = 0;
    this.clipFlag = false;
  }

  _cubicMax4(y0, y1, y2, y3) {
    let m = Math.max(Math.abs(y1), Math.abs(y2));
    for (let t = 0.25; t < 1.0; t += 0.25) {
      const t2 = t * t;
      const t3 = t2 * t;
      const a0 = -0.5 * y0 + 1.5 * y1 - 1.5 * y2 + 0.5 * y3;
      const a1 = y0 - 2.5 * y1 + 2.0 * y2 - 0.5 * y3;
      const a2 = -0.5 * y0 + 0.5 * y2;
      const a3 = y1;
      const val = Math.abs(a0 * t3 + a1 * t2 + a2 * t + a3);
      if (val > m) m = val;
    }
    return m;
  }

  _computeBandCompressor(xL, xR, env, thresholdDb, ratio, attMs, relMs) {
    const det = Math.max(Math.abs(xL), Math.abs(xR));
    const attCoeff = Math.exp(-1 / (this.sr * Math.max(attMs, 0.5) * 0.001));
    const relCoeff = Math.exp(-1 / (this.sr * Math.max(relMs, 5) * 0.001));
    const newEnv = det > env
      ? attCoeff * env + (1 - attCoeff) * det
      : relCoeff * env + (1 - relCoeff) * det;

    const envDb = this._linToDb(newEnv);
    let grDb = 0;
    if (envDb > thresholdDb) {
      grDb = (thresholdDb - envDb) * (1 - 1 / Math.max(ratio, 1));
    }
    const g = this._dbToLin(grDb);
    return [xL * g, xR * g, newEnv, grDb];
  }

  _computeIntegratedAndLra() {
    const blocks = this.integratedBlocks;
    if (blocks.length === 0) return;

    const absThresh = Math.pow(10, (-70 + 0.691) / 10);
    let sumAbs = 0;
    let cntAbs = 0;
    for (let i = 0; i < blocks.length; i++) {
      if (blocks[i] > absThresh) {
        sumAbs += blocks[i];
        cntAbs++;
      }
    }
    if (cntAbs === 0) {
      this.lastIntegratedLufs = -70;
      return;
    }
    const avgAbsLufs = -0.691 + 10 * Math.log10(sumAbs / cntAbs);
    const relThresh = Math.pow(10, (avgAbsLufs - 10 + 0.691) / 10);

    let sumRel = 0;
    let cntRel = 0;
    for (let i = 0; i < blocks.length; i++) {
      if (blocks[i] > relThresh) {
        sumRel += blocks[i];
        cntRel++;
      }
    }
    if (cntRel > 0) {
      this.lastIntegratedLufs = -0.691 + 10 * Math.log10(sumRel / cntRel);
    }

    const st = this.shortTermBlocks;
    if (st.length >= 4) {
      const sorted = [];
      const stRelThresh = this.lastIntegratedLufs - 20;
      for (let i = 0; i < st.length; i++) {
        if (st[i] > -70 && st[i] >= stRelThresh) sorted.push(st[i]);
      }
      if (sorted.length >= 4) {
        sorted.sort((a, b) => a - b);
        const low = sorted[Math.floor(sorted.length * 0.1)];
        const high = sorted[Math.floor(sorted.length * 0.95)];
        this.lastLra = Math.max(0, high - low);
      }
    }
  }

  process(inputs, outputs) {
    const input = inputs[0];
    const output = outputs[0];
    if (!input || input.length === 0 || !output || output.length === 0) return true;

    const inL = input[0];
    const inR = input[1] || input[0];
    const outL = output[0];
    const outR = output[1] || output[0];
    const n = inL.length;
    if (n === 0) return true;

    const cfg = this.cfg;
    const bypassed = Boolean(cfg.globalBypass);
    const dynOn = !bypassed && cfg.dynamicEqEnabled;
    const d1 = cfg.dynLowMid;
    const d2 = cfg.dynHighMid;
    const dynAtt1 = Math.exp(-1 / (this.sr * Math.max(d1.attackMs, 1) * 0.001));
    const dynRel1 = Math.exp(-1 / (this.sr * Math.max(d1.releaseMs, 10) * 0.001));
    const dynAtt2 = Math.exp(-1 / (this.sr * Math.max(d2.attackMs, 1) * 0.001));
    const dynRel2 = Math.exp(-1 / (this.sr * Math.max(d2.releaseMs, 10) * 0.001));

    const mb = cfg.dynamics;
    const lowMakeup = this._dbToLin(mb.low.makeupDb);
    const midMakeup = this._dbToLin(mb.mid.makeupDb);
    const highMakeup = this._dbToLin(mb.high.makeupDb);
    const targetBbMakeup = this._dbToLin(mb.broadbandMakeupDb ?? 0);
    const targetGlueMakeup = this._dbToLin(mb.glueMakeupDb);
    const glueMix = mb.glueMixPct / 100;

    const excOn = !bypassed && cfg.exciter.enabled && cfg.exciter.mixPct > 0;
    const excDrive = 1 + (cfg.exciter.drivePct / 100) * 4.5;
    const targetExcMix = (cfg.exciter.mixPct / 100) * 0.65;
    const excEven = cfg.exciter.warmthEvenPct / 100;

    const imgOn = !bypassed && cfg.imager.enabled;
    const monoMakerOn = cfg.imager.monoMakerEnabled !== false;
    const targetImgWidth = cfg.imager.widthPct / 100;

    const clipOn = !bypassed && cfg.clipper.enabled;
    const targetClipDrive = this._dbToLin(cfg.clipper.driveDb);
    const clipCeil = this._dbToLin(cfg.clipper.ceilingDb);
    const clipSoft = 0.25 + (cfg.clipper.softnessPct / 100) * 0.75;

    const limOn = !bypassed && cfg.limiter.enabled;
    const targetLimDrive = this._dbToLin(cfg.limiter.driveDb);
    const targetLimCeil = this._dbToLin(cfg.limiter.ceilingDb);
    const limRelCoeff = Math.exp(-1 / (this.sr * Math.max(cfg.limiter.releaseMs, 15) * 0.001));
    const useTruePeak = cfg.limiter.truePeak && cfg.qualityMode !== 'low_latency_live';

    const laMs = cfg.qualityMode === 'low_latency_live'
      ? Math.min(0.6, cfg.limiter.lookaheadMs ?? 0.5)
      : cfg.qualityMode === 'high_precision_master'
      ? Math.max(1.5, cfg.limiter.lookaheadMs ?? 2.0)
      : (cfg.limiter.lookaheadMs ?? 1.3);
    const lookaheadSamples = limOn
      ? Math.min(this.maxLookahead - 1, Math.max(0, Math.round((laMs / 1000) * this.sr)))
      : 0;

    let blkDynGr1 = 0, blkDynGr2 = 0;
    let blkMbLow = 0, blkMbMid = 0, blkMbHigh = 0, blkBbGr = 0, blkGlueGr = 0, blkLimGr = 0;

    for (let i = 0; i < n; i++) {
      // Smooth parameter changes per sample (~20ms time constant)
      this.smooth.imgWidth += 0.002 * (targetImgWidth - this.smooth.imgWidth);
      this.smooth.excMix += 0.002 * (targetExcMix - this.smooth.excMix);
      this.smooth.clipDrive += 0.002 * (targetClipDrive - this.smooth.clipDrive);
      this.smooth.limDrive += 0.002 * (targetLimDrive - this.smooth.limDrive);
      this.smooth.limCeil += 0.002 * (targetLimCeil - this.smooth.limCeil);
      this.smooth.bbMakeup += 0.002 * (targetBbMakeup - this.smooth.bbMakeup);
      this.smooth.glueMakeup += 0.002 * (targetGlueMakeup - this.smooth.glueMakeup);

      const rawL = inL[i];
      const rawR = inR[i];
      const absInL = Math.abs(rawL);
      const absInR = Math.abs(rawR);
      if (absInL > this.inPeakL) this.inPeakL = absInL;
      if (absInR > this.inPeakR) this.inPeakR = absInR;

      // Measure Input LUFS
      const [ki1L, ki1R] = this._runBiquad(this.cK1, this.kInStage1, rawL, rawR);
      const [ki2L, ki2R] = this._runBiquad(this.cK2, this.kInStage2, ki1L, ki1R);
      this.curInBlockEnergy += ki2L * ki2L + ki2R * ki2R;

      let L = rawL;
      let R = rawR;

      if (!bypassed) {
        // 1. Dynamic EQ
        if (dynOn) {
          if (d1.enabled && d1.rangeDb < -0.05) {
            const [scL, scR] = this._runBiquad(this.cDynSc1, this.dynSc1, L, R);
            const scLvl = Math.max(Math.abs(scL), Math.abs(scR));
            this.dynEnv1 = scLvl > this.dynEnv1
              ? dynAtt1 * this.dynEnv1 + (1 - dynAtt1) * scLvl
              : dynRel1 * this.dynEnv1 + (1 - dynRel1) * scLvl;
            const scDb = this._linToDb(this.dynEnv1);
            let cutDb = 0;
            if (scDb > d1.thresholdDb) {
              cutDb = d1.rangeDb * Math.min(1, (scDb - d1.thresholdDb) / 12);
            }
            blkDynGr1 = Math.min(blkDynGr1, cutDb);
            if (cutDb < -0.05) {
              const cCut = this._calcBiquad('peaking', d1.freq, d1.q, cutDb);
              [L, R] = this._runBiquad(cCut, this.dynCut1, L, R);
            } else {
              const cFlat = this._calcBiquad('peaking', d1.freq, d1.q, 0);
              this._runBiquad(cFlat, this.dynCut1, L, R);
            }
          }

          if (d2.enabled && d2.rangeDb < -0.05) {
            const [scL2, scR2] = this._runBiquad(this.cDynSc2, this.dynSc2, L, R);
            const scLvl2 = Math.max(Math.abs(scL2), Math.abs(scR2));
            this.dynEnv2 = scLvl2 > this.dynEnv2
              ? dynAtt2 * this.dynEnv2 + (1 - dynAtt2) * scLvl2
              : dynRel2 * this.dynEnv2 + (1 - dynRel2) * scLvl2;
            const scDb2 = this._linToDb(this.dynEnv2);
            let cutDb2 = 0;
            if (scDb2 > d2.thresholdDb) {
              cutDb2 = d2.rangeDb * Math.min(1, (scDb2 - d2.thresholdDb) / 12);
            }
            blkDynGr2 = Math.min(blkDynGr2, cutDb2);
            if (cutDb2 < -0.05) {
              const cCut2 = this._calcBiquad('peaking', d2.freq, d2.q, cutDb2);
              [L, R] = this._runBiquad(cCut2, this.dynCut2, L, R);
            } else {
              const cFlat2 = this._calcBiquad('peaking', d2.freq, d2.q, 0);
              this._runBiquad(cFlat2, this.dynCut2, L, R);
            }
          }
        }

        // 2. Multiband 3-Band LR4 Compressor + Broadband + Bus Glue Compressor
        if (mb.enabled) {
          let [lowL, lowR] = this._runBiquad(this.cMbLp1, this.mbLp1A, L, R);
          [lowL, lowR] = this._runBiquad(this.cMbLp1, this.mbLp1B, lowL, lowR);
          let [restL, restR] = this._runBiquad(this.cMbHp1, this.mbHp1A, L, R);
          [restL, restR] = this._runBiquad(this.cMbHp1, this.mbHp1B, restL, restR);

          let [midL, midR] = this._runBiquad(this.cMbLp2, this.mbLp2A, restL, restR);
          [midL, midR] = this._runBiquad(this.cMbLp2, this.mbLp2B, midL, midR);
          let [highL, highR] = this._runBiquad(this.cMbHp2, this.mbHp2A, restL, restR);
          [highL, highR] = this._runBiquad(this.cMbHp2, this.mbHp2B, highL, highR);

          let grL, grM, grH;
          [lowL, lowR, this.mbEnvLow, grL] = this._computeBandCompressor(lowL, lowR, this.mbEnvLow, mb.low.thresholdDb, mb.low.ratio, 18, 160);
          [midL, midR, this.mbEnvMid, grM] = this._computeBandCompressor(midL, midR, this.mbEnvMid, mb.mid.thresholdDb, mb.mid.ratio, 10, 120);
          [highL, highR, this.mbEnvHigh, grH] = this._computeBandCompressor(highL, highR, this.mbEnvHigh, mb.high.thresholdDb, mb.high.ratio, 4, 80);

          blkMbLow = Math.min(blkMbLow, grL);
          blkMbMid = Math.min(blkMbMid, grM);
          blkMbHigh = Math.min(blkMbHigh, grH);

          L = lowL * lowMakeup + midL * midMakeup + highL * highMakeup;
          R = lowR * lowMakeup + midR * midMakeup + highR * highMakeup;
        }

        // Broadband Leveling Compressor
        if (mb.broadbandEnabled) {
          let [bL, bR, newBbEnv, grBb] = this._computeBandCompressor(
            L, R, this.bbEnv,
            mb.broadbandThresholdDb ?? -19,
            mb.broadbandRatio ?? 1.8,
            mb.broadbandAttackMs ?? 12,
            mb.broadbandReleaseMs ?? 140
          );
          this.bbEnv = newBbEnv;
          blkBbGr = Math.min(blkBbGr, grBb);
          L = bL * this.smooth.bbMakeup;
          R = bR * this.smooth.bbMakeup;
        }

        // Bus Glue Compressor
        if (mb.glueEnabled) {
          let [gL, gR, newGEnv, grG] = this._computeBandCompressor(
            L, R, this.glueEnv,
            mb.glueThresholdDb, mb.glueRatio, mb.glueAttackMs, mb.glueReleaseMs
          );
          this.glueEnv = newGEnv;
          blkGlueGr = Math.min(blkGlueGr, grG);
          gL *= this.smooth.glueMakeup;
          gR *= this.smooth.glueMakeup;
          L = L * (1 - glueMix) + gL * glueMix;
          R = R * (1 - glueMix) + gR * glueMix;
        }

        // 3. Harmonic Exciter
        if (excOn) {
          const [hpL, hpR] = this._runBiquad(this.cExcHp, this.excHp, L, R);
          const satL = Math.tanh(hpL * excDrive) + excEven * 0.14 * hpL * hpL * excDrive;
          const satR = Math.tanh(hpR * excDrive) + excEven * 0.14 * hpR * hpR * excDrive;
          const dcL = satL - this.excDcL.x1 + 0.995 * this.excDcL.y1;
          this.excDcL.x1 = satL; this.excDcL.y1 = dcL;
          const dcR = satR - this.excDcR.x1 + 0.995 * this.excDcR.y1;
          this.excDcR.x1 = satR; this.excDcR.y1 = dcR;

          L += (dcL - hpL) * this.smooth.excMix;
          R += (dcR - hpR) * this.smooth.excMix;
        }

        // 4. Stereo Imager + Independent Mono Maker
        if (imgOn) {
          if (monoMakerOn) {
            let [subL, subR] = this._runBiquad(this.cImgLp, this.imgLpA, L, R);
            [subL, subR] = this._runBiquad(this.cImgLp, this.imgLpB, subL, subR);
            const subMono = (subL + subR) * 0.5;

            let [topL, topR] = this._runBiquad(this.cImgHp, this.imgHpA, L, R);
            [topL, topR] = this._runBiquad(this.cImgHp, this.imgHpB, topL, topR);

            const mid = (topL + topR) * 0.5;
            const side = (topL - topR) * 0.5 * this.smooth.imgWidth;
            L = subMono + mid + side;
            R = subMono + mid - side;
          } else {
            const mid = (L + R) * 0.5;
            const side = (L - R) * 0.5 * this.smooth.imgWidth;
            L = mid + side;
            R = mid - side;
          }
        }

        // 5. Soft Clipper
        if (clipOn && (cfg.clipper.driveDb > 0.05 || cfg.clipper.ceilingDb < -0.05)) {
          const inCL = (L * this.smooth.clipDrive) / clipCeil;
          const inCR = (R * this.smooth.clipDrive) / clipCeil;
          const s = clipSoft;
          const shapedL = Math.abs(inCL) <= 1 - s ? inCL : Math.tanh(inCL * (1 + s)) / Math.tanh(1 + s);
          const shapedR = Math.abs(inCR) <= 1 - s ? inCR : Math.tanh(inCR * (1 + s)) / Math.tanh(1 + s);
          L = shapedL * clipCeil;
          R = shapedR * clipCeil;
        }

        // 6. Configurable Lookahead True-Peak Limiter
        if (limOn) {
          const drvL = L * this.smooth.limDrive;
          const drvR = R * this.smooth.limDrive;
          const limCeil = this.smooth.limCeil;

          let peakDet = Math.max(Math.abs(drvL), Math.abs(drvR));
          if (useTruePeak) {
            this.limPrevL[0] = this.limPrevL[1]; this.limPrevL[1] = this.limPrevL[2]; this.limPrevL[2] = this.limPrevL[3]; this.limPrevL[3] = drvL;
            this.limPrevR[0] = this.limPrevR[1]; this.limPrevR[1] = this.limPrevR[2]; this.limPrevR[2] = this.limPrevR[3]; this.limPrevR[3] = drvR;
            const tpL = this._cubicMax4(this.limPrevL[0], this.limPrevL[1], this.limPrevL[2], this.limPrevL[3]);
            const tpR = this._cubicMax4(this.limPrevR[0], this.limPrevR[1], this.limPrevR[2], this.limPrevR[3]);
            peakDet = Math.max(peakDet, tpL, tpR);
          }

          const targetGain = peakDet > limCeil ? limCeil / peakDet : 1.0;
          if (targetGain < this.limGain) {
            this.limGain = lookaheadSamples > 0
              ? 0.25 * this.limGain + 0.75 * targetGain
              : targetGain;
          } else {
            this.limGain = limRelCoeff * this.limGain + (1 - limRelCoeff) * targetGain;
          }

          let srcL = drvL;
          let srcR = drvR;
          if (lookaheadSamples > 0) {
            this.laBufL[this.laWriteIdx] = drvL;
            this.laBufR[this.laWriteIdx] = drvR;
            const readIdx = (this.laWriteIdx - lookaheadSamples + this.maxLookahead) % this.maxLookahead;
            srcL = this.laBufL[readIdx];
            srcR = this.laBufR[readIdx];
            this.laWriteIdx = (this.laWriteIdx + 1) % this.maxLookahead;
          }

          L = Math.max(-limCeil, Math.min(limCeil, srcL * this.limGain));
          R = Math.max(-limCeil, Math.min(limCeil, srcR * this.limGain));
          blkLimGr = Math.min(blkLimGr, this._linToDb(this.limGain));
        }
      }

      // 7. Emergency Broadcast Limiter (always active when enabled, even if main limiter off, prevents > -0.3 dBFS overs)
      if (cfg.emergencyLimiter) {
        const emergCeil = 0.966; // -0.3 dBFS safety brickwall
        const ePeak = Math.max(Math.abs(L), Math.abs(R));
        const eTarget = ePeak > emergCeil ? emergCeil / ePeak : 1.0;
        this.emergGain = eTarget < this.emergGain
          ? eTarget
          : 0.995 * this.emergGain + 0.005 * eTarget;
        L = Math.max(-emergCeil, Math.min(emergCeil, L * this.emergGain));
        R = Math.max(-emergCeil, Math.min(emergCeil, R * this.emergGain));
      }

      outL[i] = L;
      outR[i] = R;

      // 8. Continuous Analysis & BS.1770 K-Weighted Metering
      const absL = Math.abs(L);
      const absR = Math.abs(R);
      if (absL > this.samplePeak) this.samplePeak = absL;
      if (absR > this.samplePeak) this.samplePeak = absR;
      if (absL > this.peakL) this.peakL = absL;
      if (absR > this.peakR) this.peakR = absR;
      if (absL >= 0.999 || absR >= 0.999) {
        this.clipFlag = true;
        this.clipCount++;
      }

      const [k1L, k1R] = this._runBiquad(this.cK1, this.kStage1, L, R);
      const [k2L, k2R] = this._runBiquad(this.cK2, this.kStage2, k1L, k1R);
      this.curBlockEnergy += k2L * k2L + k2R * k2R;
      this.curBlockCount++;

      // Low / Mid / High continuous band energies + M/S energy
      const [bLowL, bLowR] = this._runBiquad(this.cAnLow, this.anLow, L, R);
      const [bMidL, bMidR] = this._runBiquad(this.cAnMid, this.anMid, L, R);
      const [bHighL, bHighR] = this._runBiquad(this.cAnHigh, this.anHigh, L, R);
      this.lowAcc += 0.5 * (bLowL * bLowL + bLowR * bLowR);
      this.midBandAcc += 0.5 * (bMidL * bMidL + bMidR * bMidR);
      this.highAcc += 0.5 * (bHighL * bHighL + bHighR * bHighR);

      const mSamp = 0.5 * (L + R);
      const sSamp = 0.5 * (L - R);
      this.midAcc += mSamp * mSamp;
      this.sideAcc += sSamp * sSamp;

      if (this.curBlockCount >= this.blockSamples) {
        const meanSq = this.curBlockEnergy / this.curBlockCount;
        const inMeanSq = this.curInBlockEnergy / this.curBlockCount;
        this.lastInputLufs = inMeanSq > 1e-10 ? -0.691 + 10 * Math.log10(inMeanSq) : -70;

        this.energyRing[this.energyRingIdx] = meanSq;
        this.energyRingIdx = (this.energyRingIdx + 1) % 30;
        if (this.energyRingFilled < 30) this.energyRingFilled++;

        let mSum = 0;
        const mCnt = Math.min(4, this.energyRingFilled);
        for (let k = 0; k < mCnt; k++) {
          const idx = (this.energyRingIdx - 1 - k + 30) % 30;
          mSum += this.energyRing[idx];
        }
        const mMean = mCnt > 0 ? mSum / mCnt : 0;
        this.lastMomentaryLufs = mMean > 1e-10 ? -0.691 + 10 * Math.log10(mMean) : -70;

        if (this.energyRingFilled >= 4) {
          this.integratedBlocks.push(mMean);
          if (this.integratedBlocks.length > 3600) this.integratedBlocks.shift();
        }

        if (this.energyRingFilled >= 10) {
          let sSum = 0;
          for (let k = 0; k < this.energyRingFilled; k++) sSum += this.energyRing[k];
          const sMean = sSum / this.energyRingFilled;
          this.lastShortTermLufs = sMean > 1e-10 ? -0.691 + 10 * Math.log10(sMean) : -70;
          this.shortTermBlocks.push(this.lastShortTermLufs);
          if (this.shortTermBlocks.length > 600) this.shortTermBlocks.shift();
        }

        this._computeIntegratedAndLra();
        this.curBlockEnergy = 0;
        this.curInBlockEnergy = 0;
        this.curBlockCount = 0;
      }

      this.rmsAccL += L * L;
      this.rmsAccR += R * R;
      this.corrNum += L * R;
      this.corrDenL += L * L;
      this.corrDenR += R * R;
      this.meterCount++;
    }

    this.dynGr1 = blkDynGr1;
    this.dynGr2 = blkDynGr2;
    this.mbGrLow = blkMbLow;
    this.mbGrMid = blkMbMid;
    this.mbGrHigh = blkMbHigh;
    this.bbGr = blkBbGr;
    this.glueGr = blkGlueGr;
    this.limiterGr = blkLimGr;

    this._blockCounter++;
    if (this._blockCounter >= 16) {
      const cnt = Math.max(1, this.meterCount);
      const rmsL = Math.sqrt(this.rmsAccL / cnt);
      const rmsR = Math.sqrt(this.rmsAccR / cnt);
      const den = Math.sqrt(this.corrDenL * this.corrDenR);
      const corr = den > 1e-10 ? Math.max(-1, Math.min(1, this.corrNum / den)) : 1.0;

      const tpDbL = this._linToDb(this.peakL);
      const tpDbR = this._linToDb(this.peakR);
      const rmsDbAvg = this._linToDb((rmsL + rmsR) * 0.5);
      const crest = Math.max(0, Math.max(tpDbL, tpDbR) - rmsDbAvg);

      this.port.postMessage({
        type: 'telemetry',
        data: {
          inputPeakL: this._linToDb(this.inPeakL),
          inputPeakR: this._linToDb(this.inPeakR),
          inputLufs: this.lastInputLufs,
          momentaryLufs: this.lastMomentaryLufs,
          shortTermLufs: this.lastShortTermLufs,
          integratedLufs: this.lastIntegratedLufs,
          lraLu: this.lastLra,
          samplePeakDb: this._linToDb(this.samplePeak),
          truePeakL: tpDbL,
          truePeakR: tpDbR,
          rmsL: this._linToDb(rmsL),
          rmsR: this._linToDb(rmsR),
          correlation: corr,
          crestDb: crest,
          midEnergyDb: this._linToDb(Math.sqrt(this.midAcc / cnt)),
          sideEnergyDb: this._linToDb(Math.sqrt(this.sideAcc / cnt)),
          lowEnergyDb: this._linToDb(Math.sqrt(this.lowAcc / cnt)),
          midBandEnergyDb: this._linToDb(Math.sqrt(this.midBandAcc / cnt)),
          highEnergyDb: this._linToDb(Math.sqrt(this.highAcc / cnt)),
          clippingDetected: this.clipFlag,
          clippingCount: this.clipCount,
          dynEqGr1: this.dynGr1,
          dynEqGr2: this.dynGr2,
          mbGrLow: this.mbGrLow,
          mbGrMid: this.mbGrMid,
          mbGrHigh: this.mbGrHigh,
          broadbandGr: this.bbGr,
          glueGr: this.glueGr,
          limiterGr: this.limiterGr,
          latencySamples: lookaheadSamples,
          latencyMs: (lookaheadSamples / this.sr) * 1000
        }
      });

      this.inPeakL = 0;
      this.inPeakR = 0;
      this.samplePeak = 0;
      this.peakL = 0;
      this.peakR = 0;
      this.rmsAccL = 0;
      this.rmsAccR = 0;
      this.corrNum = 0;
      this.corrDenL = 0;
      this.corrDenR = 0;
      this.midAcc = 0;
      this.sideAcc = 0;
      this.lowAcc = 0;
      this.midBandAcc = 0;
      this.highAcc = 0;
      this.clipFlag = false;
      this.meterCount = 0;
      this._blockCounter = 0;
    }

    return true;
  }
}

registerProcessor('mastering-dsp-processor', MasteringDspProcessor);
`;
