// Synthesizes realistic, musically distinct demo mixes directly in the browser
// so users can immediately audition DSP, LUFS, style detection, and A/B mastering
// before loading their own local WAV/MP3/FLAC files.

export type DemoMixStyle = 'dangdut_koplo' | 'indonesian_pop' | 'electronic_club';

export interface DemoMixSpec {
  id: DemoMixStyle;
  title: string;
  subtitle: string;
  bpm: number;
}

export const DEMO_MIXES: DemoMixSpec[] = [
  {
    id: 'dangdut_koplo',
    title: 'Dangdut Koplo Demo Mix',
    subtitle: 'Kendang sub-punch + vocal formant + suling lead (unmastered -18.5 LUFS)',
    bpm: 136,
  },
  {
    id: 'indonesian_pop',
    title: 'Indonesian Pop Ballad Demo',
    subtitle: 'Warm piano/pad + forward vocal midrange + acoustic groove (unmastered -20 LUFS)',
    bpm: 84,
  },
  {
    id: 'electronic_club',
    title: 'Electronic / EDM Demo Mix',
    subtitle: 'Wide stereo supersaw + sub kick + crisp top percussion (unmastered -16.5 LUFS)',
    bpm: 126,
  },
];

export function generateDemoMixBuffer(ctx: BaseAudioContext, style: DemoMixStyle): AudioBuffer {
  const sr = ctx.sampleRate || 48000;
  const durationSec = 16;
  const length = sr * durationSec;
  const buffer = ctx.createBuffer(2, length, sr);
  const L = buffer.getChannelData(0);
  const R = buffer.getChannelData(1);

  if (style === 'dangdut_koplo') {
    const bpm = 136;
    const beatSec = 60 / bpm;
    const sixteenth = beatSec / 4;
    // Scale progression (minor/pelog-flavored)
    const bassNotes = [55.0, 55.0, 65.41, 73.42, 55.0, 55.0, 82.41, 73.42];
    const leadNotes = [440, 493.88, 523.25, 659.25, 587.33, 523.25, 493.88, 440];

    for (let i = 0; i < length; i++) {
      const t = i / sr;
      const step = Math.floor(t / sixteenth);
      const stepT = t - step * sixteenth;
      const barStep = step % 16;

      // Kendang "Tak-Dut" pattern: deep "Dut" on 0, 6, 10; crisp "Tak" slap on 3, 7, 12, 14
      let dut = 0;
      if (barStep === 0 || barStep === 6 || barStep === 10) {
        const pitch = 92 * Math.exp(-stepT * 28) + 52;
        dut = Math.sin(2 * Math.PI * pitch * stepT) * Math.exp(-stepT * 12) * 0.42;
      }

      let tak = 0;
      if (barStep === 3 || barStep === 7 || barStep === 12 || barStep === 14) {
        const env = Math.exp(-stepT * 42);
        const snap = Math.sin(2 * Math.PI * 390 * stepT + Math.sin(2 * Math.PI * 185 * stepT));
        const noise = (Math.sin(i * 12.9898) * 43758.5453) % 1;
        tak = (snap * 0.5 + noise * 0.25) * env * 0.24;
      }

      // Syncopated electric bass
      const bassFreq = bassNotes[Math.floor(t / (beatSec * 2)) % bassNotes.length];
      const bassEnv = Math.exp(-((t % beatSec) * 4.5));
      const bass = (Math.sin(2 * Math.PI * bassFreq * t) + 0.35 * Math.sin(4 * Math.PI * bassFreq * t)) * bassEnv * 0.24;

      // Warm low-mid mud simulation around 230 Hz (realistic unmastered mix characteristic)
      const mud = Math.sin(2 * Math.PI * 225 * t) * 0.055 * (0.6 + 0.4 * Math.sin(2 * Math.PI * 2 * t));

      // Suling / Vocal-like formant melody (stereo slightly widened)
      const leadIdx = Math.floor(t / (beatSec * 0.5)) % leadNotes.length;
      const leadF = leadNotes[leadIdx] * (1 + 0.008 * Math.sin(2 * Math.PI * 5.5 * t));
      const leadEnv = Math.min(1, ((t % (beatSec * 0.5)) * 25)) * Math.exp(-((t % (beatSec * 0.5)) * 2.8));
      const lead = (Math.sin(2 * Math.PI * leadF * t) * 0.6 + Math.sin(2 * Math.PI * leadF * 2 * t) * 0.28 + Math.sin(2 * Math.PI * leadF * 3 * t) * 0.12) * leadEnv * 0.14;

      // Guitar rhythm chord chops on offbeats
      let chop = 0;
      if (barStep % 4 === 2) {
        const cEnv = Math.exp(-stepT * 26);
        chop = (Math.sin(2 * Math.PI * 330 * t) + Math.sin(2 * Math.PI * 440 * t) + Math.sin(2 * Math.PI * 659.25 * t)) * cEnv * 0.07;
      }

      L[i] = dut + bass + mud + tak * 0.85 + lead * 1.15 + chop * 0.7;
      R[i] = dut + bass + mud + tak * 1.15 + lead * 0.85 + chop * 1.25;
    }
  } else if (style === 'indonesian_pop') {
    const bpm = 84;
    const beatSec = 60 / bpm;
    // I - V - vi - IV in C major (C3, G2, A2, F2)
    const chords = [
      [130.81, 261.63, 329.63, 392.0],
      [98.0, 246.94, 293.66, 392.0],
      [110.0, 220.0, 261.63, 329.63],
      [87.31, 174.61, 261.63, 349.23],
    ];
    for (let i = 0; i < length; i++) {
      const t = i / sr;
      const barIdx = Math.floor(t / (beatSec * 2)) % chords.length;
      const ch = chords[barIdx];
      const barT = t % (beatSec * 2);

      // Soft ballad kick on beat 1 & 3
      const beatT = t % beatSec;
      const kick = Math.sin(2 * Math.PI * (85 * Math.exp(-beatT * 24) + 46) * beatT) * Math.exp(-beatT * 10) * 0.28;

      // Warm electric piano + pad
      let padL = 0;
      let padR = 0;
      const padEnv = Math.min(1, barT * 6) * Math.exp(-barT * 0.6);
      for (let c = 0; c < ch.length; c++) {
        const f = ch[c];
        const vL = Math.sin(2 * Math.PI * (f * 1.001) * t) * 0.07;
        const vR = Math.sin(2 * Math.PI * (f * 0.999) * t) * 0.07;
        padL += vL * padEnv;
        padR += vR * padEnv;
      }

      // Expressive vocal-range melody (600Hz - 2.4kHz formants)
      const melFreq = ch[2] * (1 + 0.006 * Math.sin(2 * Math.PI * 5.0 * t));
      const mel = (Math.sin(2 * Math.PI * melFreq * t) + 0.45 * Math.sin(2 * Math.PI * melFreq * 2 * t) + 0.22 * Math.sin(2 * Math.PI * melFreq * 3 * t)) * 0.095 * (0.7 + 0.3 * Math.sin(2 * Math.PI * 1.4 * t));

      L[i] = kick + padL + mel;
      R[i] = kick + padR + mel * 0.96;
    }
  } else {
    // Electronic / EDM
    const bpm = 126;
    const beatSec = 60 / bpm;
    const roots = [55.0, 65.41, 73.42, 49.0];
    for (let i = 0; i < length; i++) {
      const t = i / sr;
      const beatT = t % beatSec;
      const barIdx = Math.floor(t / (beatSec * 4)) % roots.length;
      const root = roots[barIdx];

      // Four-on-the-floor punchy kick
      const kickPitch = 140 * Math.exp(-beatT * 36) + 48;
      const kick = Math.sin(2 * Math.PI * kickPitch * beatT) * Math.exp(-beatT * 11) * 0.44;

      // Sidechained stereo supersaw
      const sidechain = Math.min(1, beatT / (beatSec * 0.35));
      let sawL = 0;
      let sawR = 0;
      const detunes = [-0.012, -0.004, 0.004, 0.012];
      for (let d = 0; d < detunes.length; d++) {
        const f = root * 4 * (1 + detunes[d]);
        const phase = (t * f) % 1;
        const saw = (phase * 2 - 1) * 0.055;
        if (d % 2 === 0) sawL += saw;
        else sawR += saw;
      }

      // Offbeat hi-hat
      const halfT = (t + beatSec * 0.5) % beatSec;
      const hatNoise = Math.sin(i * 78.233 + Math.cos(i * 19.31) * 43758.54);
      const hat = hatNoise * Math.exp(-halfT * 55) * 0.14;

      L[i] = kick + sawL * sidechain + hat * 0.9;
      R[i] = kick + sawR * sidechain + hat * 1.1;
    }
  }

  return buffer;
}
