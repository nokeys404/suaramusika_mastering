import {
  BroadcastPreset,
  MasteringChainParams,
  MasteringPreset,
  TargetProfile,
} from '../types/mastering';

export const TARGET_PROFILES: TargetProfile[] = [
  {
    id: 'spotify_streaming',
    name: 'Spotify / Streaming',
    description: 'Balanced dynamic streaming master (-14.0 LUFS, -1.0 dBTP ceiling)',
    targetLufs: -14.0,
    maxTruePeakDb: -1.0,
    targetCrestMin: 8.0,
    targetCrestMax: 12.0,
  },
  {
    id: 'apple_music',
    name: 'Apple Digital Master',
    description: 'Headroom-focused lossless streaming (-16.0 LUFS, -1.0 dBTP ceiling)',
    targetLufs: -16.0,
    maxTruePeakDb: -1.0,
    targetCrestMin: 9.0,
    targetCrestMax: 13.5,
  },
  {
    id: 'youtube_video',
    name: 'YouTube / Social Video',
    description: 'Consistent dialogue & music playback (-14.0 LUFS, -1.0 dBTP)',
    targetLufs: -14.0,
    maxTruePeakDb: -1.0,
    targetCrestMin: 7.5,
    targetCrestMax: 11.5,
  },
  {
    id: 'club_dangdut_pa',
    name: 'Club / Dangdut Sound System',
    description: 'High-impact live PA & sound system master (-9.0 LUFS, -0.3 dBTP)',
    targetLufs: -9.0,
    maxTruePeakDb: -0.3,
    targetCrestMin: 5.5,
    targetCrestMax: 8.5,
  },
  {
    id: 'karaoke_live',
    name: 'Karaoke / Backing Track',
    description: 'Open vocal pocket with clean headroom (-12.0 LUFS, -1.0 dBTP)',
    targetLufs: -12.0,
    maxTruePeakDb: -1.0,
    targetCrestMin: 7.5,
    targetCrestMax: 11.0,
  },
  {
    id: 'cd_loud',
    name: 'CD / Commercial Loud',
    description: 'Competitive commercial master (-9.5 LUFS, -0.3 dBTP)',
    targetLufs: -9.5,
    maxTruePeakDb: -0.3,
    targetCrestMin: 6.0,
    targetCrestMax: 9.0,
  },
  {
    id: 'broadcast_ebu',
    name: 'Broadcast / EBU R128',
    description: 'Strict broadcast compliance (-23.0 LUFS, -1.0 dBTP)',
    targetLufs: -23.0,
    maxTruePeakDb: -1.0,
    targetCrestMin: 10.0,
    targetCrestMax: 16.0,
  },
];

export function createDefaultChainParams(): MasteringChainParams {
  return {
    globalBypass: false,
    emergencyLimiter: true,
    qualityMode: 'balanced_broadcast',
    inputGainDb: 0,
    eqEnabled: true,
    eqBands: [
      { id: 'b1', label: 'Sub Cut', enabled: true, type: 'highpass', freq: 28, gain: 0, q: 0.7 },
      { id: 'b2', label: 'Low Punch', enabled: true, type: 'peaking', freq: 85, gain: 0.5, q: 1.0 },
      { id: 'b3', label: 'Low-Mid', enabled: true, type: 'peaking', freq: 240, gain: -0.8, q: 1.4 },
      { id: 'b4', label: 'Body', enabled: true, type: 'peaking', freq: 850, gain: 0, q: 1.0 },
      { id: 'b5', label: 'Presence', enabled: true, type: 'peaking', freq: 2600, gain: 0.6, q: 1.1 },
      { id: 'b6', label: 'Clarity', enabled: true, type: 'peaking', freq: 6400, gain: 0.5, q: 1.2 },
      { id: 'b7', label: 'Air Shelf', enabled: true, type: 'highshelf', freq: 12000, gain: 0.8, q: 0.7 },
    ],
    dynamicEqEnabled: true,
    dynLowMid: { enabled: true, freq: 235, q: 2.2, thresholdDb: -22, rangeDb: -2.5, attackMs: 12, releaseMs: 140 },
    dynHighMid: { enabled: true, freq: 3800, q: 2.5, thresholdDb: -20, rangeDb: -2.5, attackMs: 6, releaseMs: 100 },
    dynamics: {
      enabled: true,
      lowCrossHz: 135,
      highCrossHz: 2800,
      low: { thresholdDb: -20, ratio: 2.2, makeupDb: 0.5 },
      mid: { thresholdDb: -18, ratio: 1.9, makeupDb: 0.4 },
      high: { thresholdDb: -21, ratio: 2.0, makeupDb: 0.4 },
      glueEnabled: true,
      glueThresholdDb: -14,
      glueRatio: 2.0,
      glueAttackMs: 18,
      glueReleaseMs: 180,
      glueMakeupDb: 0.8,
      glueMixPct: 80,
      broadbandEnabled: true,
      broadbandThresholdDb: -19,
      broadbandRatio: 1.8,
      broadbandAttackMs: 12,
      broadbandReleaseMs: 140,
      broadbandMakeupDb: 0.6,
    },
    exciter: { enabled: true, freqHz: 3200, drivePct: 18, mixPct: 20, warmthEvenPct: 60 },
    imager: { enabled: true, monoMakerEnabled: true, monoMakerHz: 110, widthPct: 106 },
    clipper: { enabled: true, driveDb: 0.8, ceilingDb: -0.5, softnessPct: 65 },
    limiter: { enabled: true, driveDb: 2.0, ceilingDb: -1.0, releaseMs: 110, truePeak: true, lookaheadMs: 1.3 },
    outputGainDb: 0,
  };
}

function cloneWithOverrides(
  patch: (base: MasteringChainParams) => void
): MasteringChainParams {
  const p = structuredClone(createDefaultChainParams());
  patch(p);
  return p;
}

export const MASTERING_PRESETS: MasteringPreset[] = [
  {
    id: 'modern_streaming_pop',
    name: '01. Modern Streaming Pop',
    category: 'Pop & Streaming',
    styleId: 'pop_streaming',
    targetId: 'spotify_streaming',
    summary: 'Balanced punch, clear top-end air, controlled 240 Hz mud, -14 LUFS target.',
    params: cloneWithOverrides((p) => {
      p.eqBands[0] = { ...p.eqBands[0], freq: 30, gain: 0 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 82, gain: 1.2, q: 1.0 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 245, gain: -1.4, q: 1.5 };
      p.eqBands[4] = { ...p.eqBands[4], freq: 2700, gain: 1.1, q: 1.1 };
      p.eqBands[6] = { ...p.eqBands[6], freq: 12500, gain: 1.5 };
      p.exciter = { enabled: true, freqHz: 3400, drivePct: 22, mixPct: 22, warmthEvenPct: 58 };
      p.imager = { ...p.imager, enabled: true, monoMakerHz: 115, widthPct: 112 };
      p.limiter = { ...p.limiter, enabled: true, driveDb: 3.2, ceilingDb: -1.0, releaseMs: 105, truePeak: true };
    }),
  },
  {
    id: 'indonesian_pop_ballad',
    name: '02. Indonesian Pop Ballad',
    category: 'Regional & Vocal',
    styleId: 'indonesian_pop',
    targetId: 'spotify_streaming',
    summary: 'Intimate vocal midrange presence, gentle 230 Hz warmth control, silky 10 kHz sheen.',
    params: cloneWithOverrides((p) => {
      p.eqBands[0] = { ...p.eqBands[0], freq: 32 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 78, gain: 0.8, q: 0.9 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 230, gain: -1.6, q: 1.6 };
      p.eqBands[3] = { ...p.eqBands[3], freq: 920, gain: 0.6, q: 1.0 };
      p.eqBands[4] = { ...p.eqBands[4], freq: 2400, gain: 1.5, q: 1.2 };
      p.eqBands[5] = { ...p.eqBands[5], freq: 5800, gain: 0.5, q: 1.4 };
      p.eqBands[6] = { ...p.eqBands[6], freq: 11000, gain: 1.3 };
      p.dynHighMid = { enabled: true, freq: 3600, q: 2.8, thresholdDb: -21, rangeDb: -3.2, attackMs: 5, releaseMs: 95 };
      p.dynamics.glueRatio = 1.8;
      p.dynamics.glueAttackMs = 22;
      p.exciter = { enabled: true, freqHz: 2800, drivePct: 16, mixPct: 18, warmthEvenPct: 75 };
      p.imager = { ...p.imager, enabled: true, monoMakerHz: 105, widthPct: 108 };
      p.limiter = { ...p.limiter, enabled: true, driveDb: 2.5, ceilingDb: -1.0, releaseMs: 140, truePeak: true };
    }),
  },
  {
    id: 'dangdut_koplo_punch',
    name: '03. Dangdut Koplo Punch',
    category: 'Regional & Vocal',
    styleId: 'dangdut_koplo',
    targetId: 'club_dangdut_pa',
    summary: 'Tight sub-bass mono lock, 90 Hz kendang dut punch, crisp 3.5 kHz tak & vocal cut.',
    params: cloneWithOverrides((p) => {
      p.eqBands[0] = { ...p.eqBands[0], freq: 35 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 92, gain: 2.4, q: 1.15 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 250, gain: -2.2, q: 1.6 };
      p.eqBands[3] = { ...p.eqBands[3], freq: 820, gain: -0.5, q: 1.2 };
      p.eqBands[4] = { ...p.eqBands[4], freq: 3200, gain: 1.9, q: 1.2 };
      p.eqBands[5] = { ...p.eqBands[5], freq: 6800, gain: 1.2, q: 1.1 };
      p.eqBands[6] = { ...p.eqBands[6], freq: 12000, gain: 1.6 };
      p.dynLowMid = { enabled: true, freq: 245, q: 2.0, thresholdDb: -20, rangeDb: -3.8, attackMs: 10, releaseMs: 120 };
      p.dynamics.low = { thresholdDb: -18, ratio: 2.8, makeupDb: 1.2 };
      p.dynamics.glueRatio = 2.6;
      p.dynamics.glueAttackMs = 15;
      p.exciter = { enabled: true, freqHz: 3000, drivePct: 28, mixPct: 26, warmthEvenPct: 50 };
      p.imager = { ...p.imager, enabled: true, monoMakerHz: 140, widthPct: 116 };
      p.clipper = { enabled: true, driveDb: 2.2, ceilingDb: -0.4, softnessPct: 55 };
      p.limiter = { ...p.limiter, enabled: true, driveDb: 4.8, ceilingDb: -0.3, releaseMs: 85, truePeak: true };
    }),
  },
  {
    id: 'dangdut_classic_warm',
    name: '04. Dangdut Classic Warm',
    category: 'Regional & Vocal',
    styleId: 'dangdut_classic',
    targetId: 'spotify_streaming',
    summary: 'Analog tape harmonic warmth, smooth suling/vocal mids, natural tabla/kendang dynamics.',
    params: cloneWithOverrides((p) => {
      p.eqBands[0] = { ...p.eqBands[0], freq: 30 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 88, gain: 1.4, q: 0.95 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 220, gain: -1.1, q: 1.3 };
      p.eqBands[3] = { ...p.eqBands[3], freq: 1050, gain: 0.7, q: 0.9 };
      p.eqBands[4] = { ...p.eqBands[4], freq: 2600, gain: 1.0, q: 1.0 };
      p.eqBands[6] = { ...p.eqBands[6], freq: 10500, gain: 0.8 };
      p.exciter = { enabled: true, freqHz: 2100, drivePct: 26, mixPct: 28, warmthEvenPct: 85 };
      p.imager = { ...p.imager, enabled: true, monoMakerHz: 110, widthPct: 102 };
      p.clipper = { enabled: true, driveDb: 1.0, ceilingDb: -0.6, softnessPct: 80 };
      p.limiter = { ...p.limiter, enabled: true, driveDb: 2.6, ceilingDb: -1.0, releaseMs: 150, truePeak: true };
    }),
  },
  {
    id: 'karaoke_clean_open',
    name: '05. Karaoke Clean & Open',
    category: 'Regional & Vocal',
    styleId: 'karaoke',
    targetId: 'karaoke_live',
    summary: 'Carves a clean center pocket (1.5–3 kHz) for live mic vocals while widening backing instruments.',
    params: cloneWithOverrides((p) => {
      p.eqBands[0] = { ...p.eqBands[0], freq: 36 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 80, gain: 1.3, q: 1.0 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 260, gain: -1.5, q: 1.4 };
      p.eqBands[4] = { ...p.eqBands[4], freq: 2200, gain: -1.8, q: 1.3 }; // Vocal mic pocket
      p.eqBands[5] = { ...p.eqBands[5], freq: 7200, gain: 1.4, q: 1.1 };
      p.eqBands[6] = { ...p.eqBands[6], freq: 13000, gain: 1.8 };
      p.imager = { ...p.imager, enabled: true, monoMakerHz: 125, widthPct: 128 };
      p.dynamics.mid = { thresholdDb: -19, ratio: 2.4, makeupDb: -0.3 };
      p.limiter = { ...p.limiter, enabled: true, driveDb: 3.0, ceilingDb: -1.0, releaseMs: 100, truePeak: true };
    }),
  },
  {
    id: 'edm_club_loudness',
    name: '06. EDM / Club Loudness',
    category: 'Electronic & Club',
    styleId: 'edm_club',
    targetId: 'club_dangdut_pa',
    summary: 'Maximum clean club loudness via soft clipping + 4x TP limiter, wide top stereo, mono sub.',
    params: cloneWithOverrides((p) => {
      p.eqBands[0] = { ...p.eqBands[0], freq: 32 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 65, gain: 1.8, q: 1.2 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 230, gain: -2.0, q: 1.5 };
      p.eqBands[5] = { ...p.eqBands[5], freq: 5500, gain: 1.3, q: 1.0 };
      p.eqBands[6] = { ...p.eqBands[6], freq: 11500, gain: 2.0 };
      p.dynamics.low = { thresholdDb: -16, ratio: 3.0, makeupDb: 1.4 };
      p.dynamics.glueThresholdDb = -12;
      p.dynamics.glueRatio = 2.8;
      p.exciter = { enabled: true, freqHz: 3600, drivePct: 30, mixPct: 28, warmthEvenPct: 40 };
      p.imager = { ...p.imager, enabled: true, monoMakerHz: 135, widthPct: 124 };
      p.clipper = { enabled: true, driveDb: 3.0, ceilingDb: -0.4, softnessPct: 45 };
      p.limiter = { ...p.limiter, enabled: true, driveDb: 5.8, ceilingDb: -0.3, releaseMs: 70, truePeak: true };
    }),
  },
  {
    id: 'hiphop_trap_sub',
    name: '07. Hip-Hop / Trap Sub',
    category: 'Urban & Bass',
    styleId: 'hiphop_trap',
    targetId: 'cd_loud',
    summary: 'Deep 808 sub weight, transient-preserving slow glue attack, crisp hi-hat brilliance.',
    params: cloneWithOverrides((p) => {
      p.eqBands[0] = { ...p.eqBands[0], freq: 24 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 58, gain: 2.2, q: 1.1 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 210, gain: -1.8, q: 1.5 };
      p.eqBands[4] = { ...p.eqBands[4], freq: 2900, gain: 0.9, q: 1.2 };
      p.eqBands[6] = { ...p.eqBands[6], freq: 10500, gain: 1.7 };
      p.dynamics.glueAttackMs = 28;
      p.dynamics.glueRatio = 2.4;
      p.imager = { ...p.imager, enabled: true, monoMakerHz: 120, widthPct: 115 };
      p.clipper = { enabled: true, driveDb: 2.5, ceilingDb: -0.4, softnessPct: 50 };
      p.limiter = { ...p.limiter, enabled: true, driveDb: 4.5, ceilingDb: -0.5, releaseMs: 90, truePeak: true };
    }),
  },
  {
    id: 'rock_band_glue',
    name: '08. Rock / Band Glue',
    category: 'Band & Live',
    styleId: 'rock_band',
    targetId: 'spotify_streaming',
    summary: 'Midrange guitar/snare authority, 4:1 parallel bus glue, subtle odd-harmonic grit.',
    params: cloneWithOverrides((p) => {
      p.eqBands[0] = { ...p.eqBands[0], freq: 34 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 95, gain: 1.5, q: 1.0 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 280, gain: -1.4, q: 1.4 };
      p.eqBands[3] = { ...p.eqBands[3], freq: 1100, gain: 0.9, q: 0.9 };
      p.eqBands[4] = { ...p.eqBands[4], freq: 3200, gain: 1.2, q: 1.1 };
      p.dynamics.glueRatio = 3.2;
      p.dynamics.glueMixPct = 65;
      p.exciter = { enabled: true, freqHz: 2400, drivePct: 32, mixPct: 24, warmthEvenPct: 35 };
      p.clipper = { enabled: true, driveDb: 1.8, ceilingDb: -0.5, softnessPct: 60 };
      p.limiter = { ...p.limiter, enabled: true, driveDb: 3.4, ceilingDb: -1.0, releaseMs: 95, truePeak: true };
    }),
  },
  {
    id: 'acoustic_jazz_transparent',
    name: '09. Acoustic / Jazz Transparent',
    category: 'Acoustic & Dynamic',
    styleId: 'acoustic_jazz',
    targetId: 'apple_music',
    summary: 'Preserves full natural crest factor & LRA with gentle shelf sheen and minimal limiting.',
    params: cloneWithOverrides((p) => {
      p.eqBands[0] = { ...p.eqBands[0], freq: 28 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 85, gain: 0.4, q: 0.8 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 240, gain: -0.6, q: 1.2 };
      p.eqBands[6] = { ...p.eqBands[6], freq: 13000, gain: 1.0 };
      p.dynamicEqEnabled = false;
      p.dynamics.enabled = true;
      p.dynamics.low = { thresholdDb: -24, ratio: 1.4, makeupDb: 0.2 };
      p.dynamics.mid = { thresholdDb: -22, ratio: 1.3, makeupDb: 0.2 };
      p.dynamics.high = { thresholdDb: -24, ratio: 1.3, makeupDb: 0.2 };
      p.dynamics.glueEnabled = false;
      p.exciter.enabled = false;
      p.imager = { ...p.imager, enabled: true, monoMakerHz: 80, widthPct: 102 };
      p.clipper.enabled = false;
      p.limiter = { ...p.limiter, enabled: true, driveDb: 1.0, ceilingDb: -1.0, releaseMs: 180, truePeak: true };
    }),
  },
  {
    id: 'broadcast_podcast_voice',
    name: '10. Broadcast / Podcast Voice',
    category: 'Speech & Broadcast',
    styleId: 'broadcast_voice',
    targetId: 'apple_music',
    summary: 'Tight 85 Hz rumble filter, vocal clarity boost, active de-essing dynamic EQ, -16 LUFS.',
    params: cloneWithOverrides((p) => {
      p.eqBands[0] = { ...p.eqBands[0], freq: 85 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 135, gain: 1.0, q: 1.1 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 290, gain: -1.8, q: 1.6 };
      p.eqBands[4] = { ...p.eqBands[4], freq: 2800, gain: 2.0, q: 1.0 };
      p.eqBands[6] = { ...p.eqBands[6], freq: 11000, gain: 1.0 };
      p.dynHighMid = { enabled: true, freq: 5200, q: 3.0, thresholdDb: -24, rangeDb: -4.8, attackMs: 3, releaseMs: 75 };
      p.imager = { ...p.imager, enabled: true, monoMakerHz: 180, widthPct: 85 };
      p.limiter = { ...p.limiter, enabled: true, driveDb: 2.8, ceilingDb: -1.0, releaseMs: 120, truePeak: true };
    }),
  },
  {
    id: 'vinyl_analog_warmth',
    name: '11. Vinyl / Analog Warmth',
    category: 'Analog & Mastering',
    styleId: 'dangdut_classic',
    targetId: 'spotify_streaming',
    summary: 'Rich even-order tube/tape harmonics, gentle sub-bass mono control, smooth top roll-off.',
    params: cloneWithOverrides((p) => {
      p.eqBands[0] = { ...p.eqBands[0], freq: 34 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 90, gain: 1.3, q: 0.85 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 250, gain: -0.7, q: 1.2 };
      p.eqBands[6] = { ...p.eqBands[6], freq: 14000, gain: -0.8 };
      p.exciter = { enabled: true, freqHz: 1800, drivePct: 34, mixPct: 30, warmthEvenPct: 92 };
      p.imager = { ...p.imager, enabled: true, monoMakerHz: 150, widthPct: 96 };
      p.clipper = { enabled: true, driveDb: 1.5, ceilingDb: -0.6, softnessPct: 85 };
      p.limiter = { ...p.limiter, enabled: true, driveDb: 2.4, ceilingDb: -1.0, releaseMs: 160, truePeak: true };
    }),
  },
];

// ============================================================================
// 6 Live Broadcast & Streaming Presets (Section 6)
// Starting points — all DSP controls remain fully adjustable live.
// ============================================================================
export const BROADCAST_PRESETS: BroadcastPreset[] = [
  {
    id: 'bc_speech_podcast',
    name: 'Speech / Podcast',
    useCase: 'Live Mic & Talk Stream',
    targetLufs: -16.0,
    maxTruePeakDb: -1.0,
    summary: '85 Hz rumble cut, consistent broadband vocal leveling, active de-essing, mono-locked speech clarity.',
    params: cloneWithOverrides((p) => {
      p.qualityMode = 'low_latency_live';
      p.eqBands[0] = { ...p.eqBands[0], freq: 85 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 145, gain: 1.2, q: 1.1 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 280, gain: -2.0, q: 1.5 };
      p.eqBands[4] = { ...p.eqBands[4], freq: 2900, gain: 2.1, q: 1.0 };
      p.dynHighMid = { enabled: true, freq: 5200, q: 3.0, thresholdDb: -24, rangeDb: -5.0, attackMs: 3, releaseMs: 70 };
      p.dynamics.broadbandEnabled = true;
      p.dynamics.broadbandThresholdDb = -22;
      p.dynamics.broadbandRatio = 3.0;
      p.dynamics.broadbandAttackMs = 5;
      p.dynamics.broadbandReleaseMs = 110;
      p.dynamics.broadbandMakeupDb = 2.0;
      p.imager = { enabled: true, monoMakerEnabled: true, monoMakerHz: 200, widthPct: 80 };
      p.limiter = { ...p.limiter, driveDb: 3.0, ceilingDb: -1.0, releaseMs: 90, truePeak: true, lookaheadMs: 0.6 };
    }),
  },
  {
    id: 'bc_radio_broadcast',
    name: 'Radio Broadcast',
    useCase: 'FM / Web Radio On-Air Chain',
    targetLufs: -14.0,
    maxTruePeakDb: -1.0,
    summary: 'Dense 3-band leveling + bus glue + soft clipping for consistent on-air presence across speech and music.',
    params: cloneWithOverrides((p) => {
      p.qualityMode = 'balanced_broadcast';
      p.eqBands[0] = { ...p.eqBands[0], freq: 38 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 95, gain: 1.6, q: 1.0 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 250, gain: -1.5, q: 1.4 };
      p.eqBands[4] = { ...p.eqBands[4], freq: 2700, gain: 1.5, q: 1.1 };
      p.eqBands[6] = { ...p.eqBands[6], freq: 11500, gain: 1.4 };
      p.dynamics.broadbandEnabled = true;
      p.dynamics.broadbandThresholdDb = -19;
      p.dynamics.broadbandRatio = 2.5;
      p.dynamics.glueRatio = 2.8;
      p.dynamics.glueMixPct = 90;
      p.exciter = { enabled: true, freqHz: 2800, drivePct: 24, mixPct: 22, warmthEvenPct: 68 };
      p.imager = { enabled: true, monoMakerEnabled: true, monoMakerHz: 130, widthPct: 108 };
      p.clipper = { enabled: true, driveDb: 2.0, ceilingDb: -0.5, softnessPct: 60 };
      p.limiter = { ...p.limiter, driveDb: 4.0, ceilingDb: -1.0, releaseMs: 85, truePeak: true, lookaheadMs: 1.3 };
    }),
  },
  {
    id: 'bc_live_music',
    name: 'Live Music',
    useCase: 'Digital Mixer / Stage Feed',
    targetLufs: -14.0,
    maxTruePeakDb: -1.0,
    summary: 'Low-latency transient preservation with dynamic mud taming and protective lookahead limiting.',
    params: cloneWithOverrides((p) => {
      p.qualityMode = 'low_latency_live';
      p.eqBands[0] = { ...p.eqBands[0], freq: 34 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 88, gain: 1.0, q: 1.0 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 240, gain: -1.4, q: 1.4 };
      p.dynamics.broadbandEnabled = true;
      p.dynamics.broadbandThresholdDb = -18;
      p.dynamics.broadbandRatio = 1.8;
      p.dynamics.broadbandAttackMs = 20;
      p.dynamics.glueAttackMs = 24;
      p.imager = { enabled: true, monoMakerEnabled: true, monoMakerHz: 120, widthPct: 110 };
      p.limiter = { ...p.limiter, driveDb: 2.6, ceilingDb: -1.0, releaseMs: 110, truePeak: true, lookaheadMs: 0.7 };
    }),
  },
  {
    id: 'bc_vocal_music',
    name: 'Vocal + Music',
    useCase: 'DJ / Host Over Backing Bed',
    targetLufs: -14.0,
    maxTruePeakDb: -1.0,
    summary: 'Balances simultaneous vocal mic and music bed with gentle 2.6 kHz presence and 3.8 kHz harshness control.',
    params: cloneWithOverrides((p) => {
      p.qualityMode = 'balanced_broadcast';
      p.eqBands[0] = { ...p.eqBands[0], freq: 40 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 85, gain: 0.9, q: 1.0 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 245, gain: -1.8, q: 1.5 };
      p.eqBands[4] = { ...p.eqBands[4], freq: 2600, gain: 1.4, q: 1.1 };
      p.dynHighMid = { enabled: true, freq: 3900, q: 2.5, thresholdDb: -21, rangeDb: -3.5, attackMs: 5, releaseMs: 90 };
      p.dynamics.broadbandEnabled = true;
      p.dynamics.broadbandThresholdDb = -19;
      p.dynamics.broadbandRatio = 2.2;
      p.imager = { enabled: true, monoMakerEnabled: true, monoMakerHz: 130, widthPct: 105 };
      p.limiter = { ...p.limiter, driveDb: 3.2, ceilingDb: -1.0, releaseMs: 95, truePeak: true, lookaheadMs: 1.3 };
    }),
  },
  {
    id: 'bc_karaoke_streaming',
    name: 'Karaoke Streaming',
    useCase: 'Live Singing + Backing Stream',
    targetLufs: -12.0,
    maxTruePeakDb: -1.0,
    summary: 'Open midrange clarity with warm even-order saturation, mono bass lock, and anti-clipping limiter.',
    params: cloneWithOverrides((p) => {
      p.qualityMode = 'low_latency_live';
      p.eqBands[0] = { ...p.eqBands[0], freq: 36 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 85, gain: 1.4, q: 1.0 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 255, gain: -1.6, q: 1.4 };
      p.eqBands[4] = { ...p.eqBands[4], freq: 2400, gain: -0.9, q: 1.2 };
      p.eqBands[6] = { ...p.eqBands[6], freq: 12000, gain: 1.6 };
      p.exciter = { enabled: true, freqHz: 2600, drivePct: 20, mixPct: 20, warmthEvenPct: 75 };
      p.imager = { enabled: true, monoMakerEnabled: true, monoMakerHz: 125, widthPct: 120 };
      p.limiter = { ...p.limiter, driveDb: 3.2, ceilingDb: -1.0, releaseMs: 95, truePeak: true, lookaheadMs: 0.7 };
    }),
  },
  {
    id: 'bc_general_streaming',
    name: 'General Online Streaming',
    useCase: 'OBS / YouTube Live / Twitch',
    targetLufs: -14.0,
    maxTruePeakDb: -1.0,
    summary: 'Safe all-around streaming chain protecting against sudden mic screams, game peaks, and loudness jumps.',
    params: cloneWithOverrides((p) => {
      p.qualityMode = 'balanced_broadcast';
      p.eqBands[0] = { ...p.eqBands[0], freq: 32 };
      p.eqBands[1] = { ...p.eqBands[1], freq: 84, gain: 0.8, q: 1.0 };
      p.eqBands[2] = { ...p.eqBands[2], freq: 240, gain: -1.2, q: 1.4 };
      p.eqBands[4] = { ...p.eqBands[4], freq: 2700, gain: 0.9, q: 1.1 };
      p.eqBands[6] = { ...p.eqBands[6], freq: 12000, gain: 1.1 };
      p.dynamics.broadbandEnabled = true;
      p.dynamics.broadbandThresholdDb = -18;
      p.dynamics.broadbandRatio = 2.0;
      p.imager = { enabled: true, monoMakerEnabled: true, monoMakerHz: 115, widthPct: 106 };
      p.limiter = { ...p.limiter, driveDb: 2.8, ceilingDb: -1.0, releaseMs: 100, truePeak: true, lookaheadMs: 1.3 };
    }),
  },
];

