import React from 'react';
import { LiveTelemetry, TargetProfile } from '../types/mastering';

interface MeterBridgeProps {
  telemetry: LiveTelemetry;
  target: TargetProfile;
  onResetMeters: () => void;
}

function formatDb(v: number): string {
  if (!Number.isFinite(v) || v <= -68) return '-inf';
  return `${v >= 0 ? '+' : ''}${v.toFixed(1)}`;
}

function normMeterPct(db: number, minDb = -60, maxDb = 0): number {
  const clamped = Math.max(minDb, Math.min(maxDb, db));
  return ((clamped - minDb) / (maxDb - minDb)) * 100;
}

export const MeterBridge: React.FC<MeterBridgeProps> = ({
  telemetry,
  target,
  onResetMeters,
}) => {
  const tpMax = Math.max(telemetry.truePeakL, telemetry.truePeakR);
  const tpOver = tpMax > target.maxTruePeakDb;
  const lufsDelta = telemetry.integratedLufs > -65 ? telemetry.integratedLufs - target.targetLufs : null;

  const corrPct = ((telemetry.correlation + 1) / 2) * 100;
  const corrWarn = telemetry.correlation < 0.15;

  return (
    <aside className="bg-[#12161B] border border-[#222933] rounded-lg p-4 flex flex-col gap-4">
      <div className="flex items-center justify-between border-b border-[#222933] pb-2.5">
        <h2 className="text-sm font-semibold text-[#E6EAF0]">Output Telemetry</h2>
        <button
          type="button"
          onClick={onResetMeters}
          className="text-xs text-[#9AA5B4] hover:text-white transition-colors px-2 py-0.5 rounded border border-[#252D38] bg-[#171C23]"
        >
          Reset
        </button>
      </div>

      {/* Stereo True Peak & RMS Bar Meters */}
      <div className="grid grid-cols-2 gap-3">
        {[
          { label: 'L Out', tp: telemetry.truePeakL, rms: telemetry.rmsL },
          { label: 'R Out', tp: telemetry.truePeakR, rms: telemetry.rmsR },
        ].map((ch) => (
          <div key={ch.label} className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5">
            <div className="flex items-center justify-between text-[11px] font-mono text-[#7D899B] mb-2">
              <span>{ch.label}</span>
              <span className={`tabular-nums ${ch.tp > target.maxTruePeakDb ? 'text-red-400 font-semibold' : 'text-[#CBD5E1]'}`}>
                {formatDb(ch.tp)}
              </span>
            </div>
            <div className="relative h-28 w-full bg-[#151B23] rounded overflow-hidden flex items-end p-0.5 gap-1">
              {/* Peak bar */}
              <div className="relative flex-1 h-full bg-[#0B0E12] rounded-sm overflow-hidden flex items-end">
                <div
                  className={`w-full transition-[height] duration-75 ${
                    ch.tp > target.maxTruePeakDb
                      ? 'bg-red-500'
                      : ch.tp > -3
                      ? 'bg-amber-400'
                      : 'bg-emerald-500'
                  }`}
                  style={{ height: `${normMeterPct(ch.tp, -60, 0)}%` }}
                />
              </div>
              {/* RMS bar */}
              <div className="relative flex-1 h-full bg-[#0B0E12] rounded-sm overflow-hidden flex items-end">
                <div
                  className="w-full bg-sky-500/80 transition-[height] duration-100"
                  style={{ height: `${normMeterPct(ch.rms, -60, 0)}%` }}
                />
              </div>
              {/* Target ceiling marker */}
              <div
                className="absolute left-0 right-0 border-t border-dashed border-amber-400/70 pointer-events-none"
                style={{ bottom: `${normMeterPct(target.maxTruePeakDb, -60, 0)}%` }}
              />
            </div>
            <div className="flex justify-between text-[10px] font-mono text-[#6B7788] mt-1.5 tabular-nums">
              <span>PK</span>
              <span>RMS {formatDb(ch.rms)}</span>
            </div>
          </div>
        ))}
      </div>

      {/* ITU-R BS.1770 Loudness Readouts */}
      <div className="bg-[#0E1217] border border-[#1E2530] rounded p-3 flex flex-col gap-2.5">
        <div className="flex items-baseline justify-between">
          <span className="text-xs text-[#9AA5B4]">Integrated LUFS</span>
          <span className="text-lg font-mono font-semibold tabular-nums text-[#E6EAF0]">
            {telemetry.integratedLufs > -65 ? telemetry.integratedLufs.toFixed(1) : '--.-'}
            <span className="text-xs text-[#7D899B] ml-1">LUFS</span>
          </span>
        </div>
        {lufsDelta !== null && (
          <div className="flex items-center justify-between text-[11px] font-mono tabular-nums text-[#7D899B]">
            <span>vs {target.name}</span>
            <span className={Math.abs(lufsDelta) <= 1.2 ? 'text-emerald-400' : 'text-amber-400'}>
              {lufsDelta >= 0 ? '+' : ''}
              {lufsDelta.toFixed(1)} LU
            </span>
          </div>
        )}

        <div className="h-px bg-[#1D242E]" />

        <div className="grid grid-cols-2 gap-y-2 gap-x-3 text-xs font-mono tabular-nums">
          <div className="flex justify-between">
            <span className="text-[#7D899B]">Short-Term</span>
            <span className="text-[#CBD5E1]">
              {telemetry.shortTermLufs > -65 ? telemetry.shortTermLufs.toFixed(1) : '--.-'}
            </span>
          </div>
          <div className="flex justify-between">
            <span className="text-[#7D899B]">Momentary</span>
            <span className="text-[#CBD5E1]">
              {telemetry.momentaryLufs > -65 ? telemetry.momentaryLufs.toFixed(1) : '--.-'}
            </span>
          </div>
          <div className="flex justify-between">
            <span className="text-[#7D899B]">LRA Range</span>
            <span className="text-[#CBD5E1]">{telemetry.lraLu.toFixed(1)} LU</span>
          </div>
          <div className="flex justify-between">
            <span className="text-[#7D899B]">Crest</span>
            <span className="text-[#CBD5E1]">{telemetry.crestDb.toFixed(1)} dB</span>
          </div>
        </div>
      </div>

      {/* True Peak Ceiling Alert Status */}
      <div
        className={`flex items-center justify-between px-3 py-2 rounded border text-xs font-mono tabular-nums ${
          tpOver
            ? 'bg-red-950/30 border-red-800/60 text-red-300'
            : 'bg-[#0E1217] border-[#1E2530] text-[#9AA5B4]'
        }`}
      >
        <span>True Peak Max</span>
        <span className="font-semibold">
          {formatDb(tpMax)} dBTP {tpOver ? 'OVER' : 'OK'}
        </span>
      </div>

      {/* Stereo Phase Correlation Meter */}
      <div className="bg-[#0E1217] border border-[#1E2530] rounded p-3">
        <div className="flex items-center justify-between text-xs mb-2">
          <span className="text-[#9AA5B4]">Stereo Correlation</span>
          <span
            className={`font-mono tabular-nums font-medium ${
              corrWarn ? 'text-amber-400' : 'text-emerald-400'
            }`}
          >
            {telemetry.correlation >= 0 ? '+' : ''}
            {telemetry.correlation.toFixed(2)}
          </span>
        </div>
        <div className="relative h-2.5 bg-[#161C24] rounded-sm overflow-hidden">
          <div className="absolute left-1/2 top-0 bottom-0 w-px bg-[#334155]" />
          <div
            className={`absolute top-0 bottom-0 w-2 -ml-1 rounded-sm transition-[left] duration-100 ${
              corrWarn ? 'bg-amber-400' : 'bg-emerald-400'
            }`}
            style={{ left: `${Math.max(2, Math.min(98, corrPct))}%` }}
          />
        </div>
        <div className="flex justify-between text-[10px] font-mono text-[#64748B] mt-1">
          <span>-1 (Out)</span>
          <span>0</span>
          <span>+1 (Mono)</span>
        </div>
      </div>

      {/* Gain Reduction Summary */}
      <div className="bg-[#0E1217] border border-[#1E2530] rounded p-3 flex flex-col gap-2">
        <div className="text-xs text-[#9AA5B4] mb-0.5">Active Gain Reduction</div>
        {[
          { label: 'Dyn EQ', val: Math.min(telemetry.dynEqGr1, telemetry.dynEqGr2), color: 'bg-sky-400' },
          { label: 'MB Low', val: telemetry.mbGrLow, color: 'bg-amber-400' },
          { label: 'MB Mid', val: telemetry.mbGrMid, color: 'bg-amber-400' },
          { label: 'MB High', val: telemetry.mbGrHigh, color: 'bg-amber-400' },
          { label: 'Bus Glue', val: telemetry.glueGr, color: 'bg-amber-500' },
          { label: 'TP Limiter', val: telemetry.limiterGr, color: 'bg-red-400' },
        ].map((gr) => {
          const widthPct = Math.min(100, (Math.abs(gr.val) / 12) * 100);
          return (
            <div key={gr.label} className="grid grid-cols-[68px_1fr_44px] items-center gap-2 text-[11px] font-mono tabular-nums">
              <span className="text-[#7D899B] truncate">{gr.label}</span>
              <div className="h-1.5 bg-[#171E27] rounded-sm overflow-hidden flex justify-end">
                <div className={`h-full ${gr.color} transition-[width] duration-75`} style={{ width: `${widthPct}%` }} />
              </div>
              <span className="text-right text-[#CBD5E1]">{gr.val.toFixed(1)}</span>
            </div>
          );
        })}
      </div>
    </aside>
  );
};
