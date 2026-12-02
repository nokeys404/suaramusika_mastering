import React, { useEffect, useRef, useState } from 'react';
import { EqBandParams } from '../types/mastering';
import { MasteringEngine } from '../audio/MasteringEngine';

interface SpectrumEqCanvasProps {
  engine: MasteringEngine;
  eqBands: EqBandParams[];
  eqEnabled: boolean;
  isPlaying: boolean;
  hasReference: boolean;
  onUpdateBand: (index: number, patch: Partial<EqBandParams>) => void;
}

const MIN_FREQ = 20;
const MAX_FREQ = 20000;
const MIN_DB = -14;
const MAX_DB = 14;

function freqToX(freq: number, width: number): number {
  const logMin = Math.log10(MIN_FREQ);
  const logMax = Math.log10(MAX_FREQ);
  return ((Math.log10(Math.max(MIN_FREQ, Math.min(MAX_FREQ, freq))) - logMin) / (logMax - logMin)) * width;
}

function xToFreq(x: number, width: number): number {
  const logMin = Math.log10(MIN_FREQ);
  const logMax = Math.log10(MAX_FREQ);
  const norm = Math.max(0, Math.min(1, x / width));
  return Math.pow(10, logMin + norm * (logMax - logMin));
}

function gainToY(gainDb: number, height: number): number {
  const norm = (MAX_DB - Math.max(MIN_DB, Math.min(MAX_DB, gainDb))) / (MAX_DB - MIN_DB);
  return norm * height;
}

function yToGain(y: number, height: number): number {
  const norm = 1 - Math.max(0, Math.min(1, y / height));
  return MIN_DB + norm * (MAX_DB - MIN_DB);
}

export const SpectrumEqCanvas: React.FC<SpectrumEqCanvasProps> = ({
  engine,
  eqBands,
  eqEnabled,
  isPlaying,
  hasReference,
  onUpdateBand,
}) => {
  const canvasRef = useRef<HTMLCanvasElement | null>(null);
  const containerRef = useRef<HTMLDivElement | null>(null);
  const [selectedBand, setSelectedBand] = useState<number>(2);
  const [draggingBand, setDraggingBand] = useState<number | null>(null);
  const [showPre, setShowPre] = useState<boolean>(true);
  const [showRef, setShowRef] = useState<boolean>(true);
  const peakHoldRef = useRef<Float32Array>(new Float32Array(256).fill(-90));

  useEffect(() => {
    let rafId = 0;
    const numPoints = 256;
    const logMin = Math.log10(MIN_FREQ);
    const logMax = Math.log10(MAX_FREQ);
    const freqs = new Float32Array(new ArrayBuffer(numPoints * 4));
    for (let i = 0; i < numPoints; i++) {
      freqs[i] = Math.pow(10, logMin + (i / (numPoints - 1)) * (logMax - logMin));
    }

    const render = () => {
      const canvas = canvasRef.current;
      const box = containerRef.current;
      if (canvas && box) {
        const dpr = window.devicePixelRatio || 1;
        const w = box.clientWidth;
        const h = box.clientHeight;
        if (w > 0 && h > 0) {
          if (canvas.width !== Math.floor(w * dpr) || canvas.height !== Math.floor(h * dpr)) {
            canvas.width = Math.floor(w * dpr);
            canvas.height = Math.floor(h * dpr);
          }

          const ctx = canvas.getContext('2d');
          if (ctx) {
            ctx.save();
            ctx.scale(dpr, dpr);

            // Background
            ctx.fillStyle = '#0E1217';
            ctx.fillRect(0, 0, w, h);

            // Grid: Frequency lines
            const gridFreqs = [30, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000];
            ctx.lineWidth = 1;
            ctx.font = '10px "JetBrains Mono", monospace';
            ctx.textAlign = 'center';

            for (const f of gridFreqs) {
              const x = Math.round(freqToX(f, w)) + 0.5;
              ctx.strokeStyle = f === 100 || f === 1000 || f === 10000 ? '#242D39' : '#181E26';
              ctx.beginPath();
              ctx.moveTo(x, 0);
              ctx.lineTo(x, h);
              ctx.stroke();

              ctx.fillStyle = '#6B7788';
              const label = f >= 1000 ? `${f / 1000}k` : `${f}`;
              ctx.fillText(label, Math.min(w - 14, Math.max(14, x)), h - 6);
            }

            // Grid: dB lines
            const gridDbs = [-12, -6, 0, 6, 12];
            ctx.textAlign = 'left';
            for (const db of gridDbs) {
              const y = Math.round(gainToY(db, h)) + 0.5;
              ctx.strokeStyle = db === 0 ? '#2E3947' : '#181E26';
              ctx.beginPath();
              ctx.moveTo(0, y);
              ctx.lineTo(w, y);
              ctx.stroke();

              ctx.fillStyle = db === 0 ? '#9AA5B4' : '#5E6A7B';
              ctx.fillText(`${db > 0 ? '+' : ''}${db}`, 6, y - 3);
            }

            // Live FFT Spectrum (20 Hz - 20 kHz)
            const { pre, post, ref, sampleRate, fftSize } = engine.getSpectrumData();
            const mapSpecY = (dbVal: number) => {
              // Map -90 dBFS .. 0 dBFS onto canvas height
              const clamped = Math.max(-90, Math.min(0, dbVal));
              const norm = (0 - clamped) / 90;
              return norm * (h - 14);
            };

            const sampleBinDb = (arr: Float32Array, freq: number) => {
              const bin = (freq * fftSize) / sampleRate;
              const b0 = Math.max(1, Math.min(arr.length - 2, Math.floor(bin)));
              const b1 = b0 + 1;
              const frac = bin - b0;
              const val = arr[b0] * (1 - frac) + arr[b1] * frac;
              return Number.isFinite(val) ? val : -90;
            };

            // Pre-DSP Spectrum overlay
            if (showPre && isPlaying) {
              ctx.beginPath();
              for (let i = 0; i < numPoints; i++) {
                const x = (i / (numPoints - 1)) * w;
                const y = mapSpecY(sampleBinDb(pre, freqs[i]));
                if (i === 0) ctx.moveTo(x, y);
                else ctx.lineTo(x, y);
              }
              ctx.strokeStyle = 'rgba(148, 163, 184, 0.35)';
              ctx.lineWidth = 1.25;
              ctx.stroke();
            }

            // Reference Track Spectrum overlay
            if (showRef && ref && isPlaying) {
              ctx.beginPath();
              for (let i = 0; i < numPoints; i++) {
                const x = (i / (numPoints - 1)) * w;
                const y = mapSpecY(sampleBinDb(ref, freqs[i]));
                if (i === 0) ctx.moveTo(x, y);
                else ctx.lineTo(x, y);
              }
              ctx.strokeStyle = 'rgba(16, 185, 129, 0.55)';
              ctx.lineWidth = 1.4;
              ctx.setLineDash([4, 3]);
              ctx.stroke();
              ctx.setLineDash([]);
            }

            // Post-DSP Spectrum filled curve + Peak Hold
            if (isPlaying) {
              ctx.beginPath();
              ctx.moveTo(0, h);
              for (let i = 0; i < numPoints; i++) {
                const x = (i / (numPoints - 1)) * w;
                const dbVal = sampleBinDb(post, freqs[i]);
                if (dbVal > peakHoldRef.current[i]) {
                  peakHoldRef.current[i] = dbVal;
                } else {
                  peakHoldRef.current[i] = Math.max(-90, peakHoldRef.current[i] - 0.28);
                }
                const y = mapSpecY(dbVal);
                ctx.lineTo(x, y);
              }
              ctx.lineTo(w, h);
              ctx.closePath();
              const grad = ctx.createLinearGradient(0, 0, 0, h);
              grad.addColorStop(0, 'rgba(56, 189, 248, 0.24)');
              grad.addColorStop(1, 'rgba(56, 189, 248, 0.02)');
              ctx.fillStyle = grad;
              ctx.fill();

              // Peak hold trace
              ctx.beginPath();
              for (let i = 0; i < numPoints; i++) {
                const x = (i / (numPoints - 1)) * w;
                const y = mapSpecY(peakHoldRef.current[i]);
                if (i === 0) ctx.moveTo(x, y);
                else ctx.lineTo(x, y);
              }
              ctx.strokeStyle = 'rgba(56, 189, 248, 0.52)';
              ctx.lineWidth = 1.1;
              ctx.stroke();
            } else {
              peakHoldRef.current.fill(-90);
            }

            // 7-Band EQ Composite Response Curve
            const eqDb = engine.getEqMagnitudeResponse(freqs);
            ctx.beginPath();
            for (let i = 0; i < numPoints; i++) {
              const x = (i / (numPoints - 1)) * w;
              const y = gainToY(eqDb[i], h);
              if (i === 0) ctx.moveTo(x, y);
              else ctx.lineTo(x, y);
            }
            ctx.strokeStyle = eqEnabled ? '#F59E0B' : '#475569';
            ctx.lineWidth = 2.2;
            ctx.stroke();

            // Subtle fill between 0 dB and EQ curve
            const zeroY = gainToY(0, h);
            ctx.lineTo(w, zeroY);
            ctx.lineTo(0, zeroY);
            ctx.closePath();
            ctx.fillStyle = eqEnabled ? 'rgba(245, 158, 11, 0.08)' : 'rgba(71, 85, 105, 0.05)';
            ctx.fill();

            // Interactive Band Nodes
            eqBands.forEach((band, idx) => {
              const x = freqToX(band.freq, w);
              const y = gainToY(band.type === 'highpass' ? 0 : band.gain, h);
              const isSel = idx === selectedBand;

              ctx.beginPath();
              ctx.arc(x, y, isSel ? 7 : 5.5, 0, Math.PI * 2);
              ctx.fillStyle = !eqEnabled || !band.enabled ? '#334155' : isSel ? '#F59E0B' : '#38BDF8';
              ctx.fill();
              ctx.lineWidth = 1.5;
              ctx.strokeStyle = '#0B0D10';
              ctx.stroke();

              ctx.fillStyle = '#0B0D10';
              ctx.font = '600 9px "JetBrains Mono", monospace';
              ctx.textAlign = 'center';
              ctx.textBaseline = 'middle';
              ctx.fillText(String(idx + 1), x, y + 0.5);
            });

            ctx.restore();
          }
        }
      }
      rafId = requestAnimationFrame(render);
    };

    rafId = requestAnimationFrame(render);
    return () => cancelAnimationFrame(rafId);
  }, [engine, eqBands, eqEnabled, isPlaying, selectedBand, showPre, showRef]);

  const handlePointerDown = (e: React.PointerEvent<HTMLCanvasElement>) => {
    const canvas = canvasRef.current;
    if (!canvas) return;
    const rect = canvas.getBoundingClientRect();
    const px = e.clientX - rect.left;
    const py = e.clientY - rect.top;

    let closestIdx = 0;
    let closestDist = Infinity;
    eqBands.forEach((b, idx) => {
      const bx = freqToX(b.freq, rect.width);
      const by = gainToY(b.type === 'highpass' ? 0 : b.gain, rect.height);
      const dist = Math.hypot(px - bx, py - by);
      if (dist < closestDist) {
        closestDist = dist;
        closestIdx = idx;
      }
    });

    setSelectedBand(closestIdx);
    if (closestDist < 28) {
      setDraggingBand(closestIdx);
      canvas.setPointerCapture(e.pointerId);
    }
  };

  const handlePointerMove = (e: React.PointerEvent<HTMLCanvasElement>) => {
    if (draggingBand === null) return;
    const canvas = canvasRef.current;
    if (!canvas) return;
    const rect = canvas.getBoundingClientRect();
    const px = e.clientX - rect.left;
    const py = e.clientY - rect.top;

    const band = eqBands[draggingBand];
    const newFreq = Math.round(Math.max(20, Math.min(18000, xToFreq(px, rect.width))));
    const newGain =
      band.type === 'highpass'
        ? 0
        : Math.round(Math.max(-12, Math.min(12, yToGain(py, rect.height))) * 10) / 10;

    onUpdateBand(draggingBand, { freq: newFreq, gain: newGain, enabled: true });
  };

  const handlePointerUp = (e: React.PointerEvent<HTMLCanvasElement>) => {
    if (draggingBand !== null) {
      setDraggingBand(null);
      canvasRef.current?.releasePointerCapture(e.pointerId);
    }
  };

  const activeBand = eqBands[selectedBand] ?? eqBands[0];

  return (
    <div className="bg-[#12161B] border border-[#222933] rounded-lg overflow-hidden">
      <div className="flex flex-wrap items-center justify-between gap-3 px-4 py-2.5 border-b border-[#222933] bg-[#141920]">
        <div className="flex items-center gap-3">
          <h2 className="text-sm font-semibold text-[#E6EAF0] whitespace-nowrap">
            Spectrum Analyzer &amp; 7-Band AI EQ
          </h2>
          <span className="text-xs text-[#7D899B] font-mono tabular-nums whitespace-nowrap">
            20 Hz – 20 kHz · Drag nodes to shape curve
          </span>
        </div>

        <div className="flex items-center gap-2 text-xs">
          <button
            type="button"
            onClick={() => setShowPre((v) => !v)}
            className={`px-2.5 py-1 rounded border text-xs font-medium whitespace-nowrap transition-colors ${
              showPre
                ? 'bg-[#1D242E] border-[#334155] text-[#CBD5E1]'
                : 'bg-transparent border-[#222933] text-[#64748B]'
            }`}
          >
            Pre Trace
          </button>
          {hasReference && (
            <button
              type="button"
              onClick={() => setShowRef((v) => !v)}
              className={`px-2.5 py-1 rounded border text-xs font-medium whitespace-nowrap transition-colors ${
                showRef
                  ? 'bg-emerald-950/50 border-emerald-700/60 text-emerald-300'
                  : 'bg-transparent border-[#222933] text-[#64748B]'
              }`}
            >
              Ref Overlay
            </button>
          )}
        </div>
      </div>

      <div ref={containerRef} className="relative w-full h-[250px] sm:h-[280px] select-none">
        <canvas
          ref={canvasRef}
          onPointerDown={handlePointerDown}
          onPointerMove={handlePointerMove}
          onPointerUp={handlePointerUp}
          className="w-full h-full block cursor-crosshair touch-none"
        />
      </div>

      {/* Selected Band Inspector Bar */}
      <div className="flex flex-wrap items-center justify-between gap-4 px-4 py-2.5 border-t border-[#222933] bg-[#10141A]">
        <div className="flex items-center gap-1.5 overflow-x-auto">
          {eqBands.map((b, idx) => (
            <button
              key={b.id}
              type="button"
              onClick={() => setSelectedBand(idx)}
              className={`px-2.5 py-1 rounded text-xs font-mono tabular-nums whitespace-nowrap transition-colors border ${
                selectedBand === idx
                  ? 'bg-amber-500/15 border-amber-500/60 text-amber-300'
                  : b.enabled
                  ? 'bg-[#171C23] border-[#252D38] text-[#9AA5B4] hover:text-white'
                  : 'bg-[#11151B] border-[#1D232C] text-[#4E5968]'
              }`}
            >
              {idx + 1}. {b.label}
            </button>
          ))}
        </div>

        <div className="flex flex-wrap items-center gap-4 text-xs font-mono tabular-nums">
          <label className="flex items-center gap-2 text-[#9AA5B4]">
            <input
              type="checkbox"
              checked={activeBand.enabled}
              onChange={(e) => onUpdateBand(selectedBand, { enabled: e.target.checked })}
              className="accent-amber-500"
            />
            <span>Active</span>
          </label>

          <div className="flex items-center gap-2">
            <span className="text-[#7D899B]">Freq</span>
            <input
              type="range"
              min={20}
              max={18000}
              step={1}
              value={activeBand.freq}
              onChange={(e) => onUpdateBand(selectedBand, { freq: Number(e.target.value) })}
              className="studio-slider w-24"
            />
            <span className="w-16 text-right text-[#E6EAF0]">{activeBand.freq} Hz</span>
          </div>

          {activeBand.type !== 'highpass' && (
            <div className="flex items-center gap-2">
              <span className="text-[#7D899B]">Gain</span>
              <input
                type="range"
                min={-12}
                max={12}
                step={0.1}
                value={activeBand.gain}
                onChange={(e) => onUpdateBand(selectedBand, { gain: Number(e.target.value) })}
                className="studio-slider w-24"
              />
              <span className="w-14 text-right text-[#E6EAF0]">
                {activeBand.gain >= 0 ? '+' : ''}
                {activeBand.gain.toFixed(1)} dB
              </span>
            </div>
          )}

          <div className="flex items-center gap-2">
            <span className="text-[#7D899B]">Q</span>
            <input
              type="range"
              min={0.3}
              max={6.0}
              step={0.1}
              value={activeBand.q}
              onChange={(e) => onUpdateBand(selectedBand, { q: Number(e.target.value) })}
              className="studio-slider w-16"
            />
            <span className="w-8 text-right text-[#E6EAF0]">{activeBand.q.toFixed(1)}</span>
          </div>
        </div>
      </div>
    </div>
  );
};
