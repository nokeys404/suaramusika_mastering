import React from 'react';
import { LiveTelemetry, MasteringChainParams } from '../types/mastering';

interface DspModuleRackProps {
  params: MasteringChainParams;
  telemetry: LiveTelemetry;
  onChange: (next: MasteringChainParams) => void;
}

interface SliderRowProps {
  label: string;
  value: number;
  min: number;
  max: number;
  step: number;
  unit: string;
  format?: (v: number) => string;
  onChange: (v: number) => void;
}

const SliderRow: React.FC<SliderRowProps> = ({
  label,
  value,
  min,
  max,
  step,
  unit,
  format,
  onChange,
}) => (
  <div className="grid grid-cols-[105px_1fr_58px] items-center gap-2 text-xs">
    <span className="text-[#9AA5B4] truncate">{label}</span>
    <input
      type="range"
      min={min}
      max={max}
      step={step}
      value={value}
      onChange={(e) => onChange(Number(e.target.value))}
      className="studio-slider w-full"
    />
    <span className="text-right font-mono tabular-nums text-[#E6EAF0] whitespace-nowrap">
      {format ? format(value) : `${value}`}
      {unit ? ` ${unit}` : ''}
    </span>
  </div>
);

interface ModuleHeaderProps {
  title: string;
  subtitle: string;
  enabled: boolean;
  onToggle: () => void;
  grDb?: number;
}

const ModuleHeader: React.FC<ModuleHeaderProps> = ({
  title,
  subtitle,
  enabled,
  onToggle,
  grDb,
}) => (
  <div className="flex items-center justify-between gap-2 pb-2.5 mb-3 border-b border-[#1E2530]">
    <div className="min-w-0">
      <div className="flex items-center gap-2">
        <h3 className="text-sm font-semibold text-[#E6EAF0] truncate">{title}</h3>
        {typeof grDb === 'number' && grDb < -0.05 && (
          <span className="text-[11px] font-mono tabular-nums text-amber-400">
            {grDb.toFixed(1)} dB
          </span>
        )}
      </div>
      <p className="text-[11px] text-[#7D899B] truncate">{subtitle}</p>
    </div>
    <button
      type="button"
      onClick={onToggle}
      className={`px-2.5 py-1 rounded text-[11px] font-medium border whitespace-nowrap shrink-0 transition-colors ${
        enabled
          ? 'bg-amber-500/15 border-amber-500/50 text-amber-300'
          : 'bg-[#0E1217] border-[#232A34] text-[#64748B]'
      }`}
    >
      {enabled ? 'Active' : 'Bypass'}
    </button>
  </div>
);

export const DspModuleRack: React.FC<DspModuleRackProps> = ({
  params,
  telemetry,
  onChange,
}) => {
  const update = (patch: Partial<MasteringChainParams>) => {
    onChange({ ...params, ...patch });
  };

  return (
    <div className="grid grid-cols-1 md:grid-cols-2 xl:grid-cols-3 gap-4">
      {/* 1. Gain Staging & Dynamic EQ */}
      <section className="bg-[#12161B] border border-[#222933] rounded-lg p-4 flex flex-col justify-between gap-4">
        <div>
          <ModuleHeader
            title="Dynamic EQ & I/O Trim"
            subtitle="2-band adaptive resonance control"
            enabled={params.dynamicEqEnabled}
            onToggle={() => update({ dynamicEqEnabled: !params.dynamicEqEnabled })}
            grDb={Math.min(telemetry.dynEqGr1, telemetry.dynEqGr2)}
          />
          <div className="flex flex-col gap-2.5">
            <SliderRow
              label="Input Gain"
              value={params.inputGainDb}
              min={-12}
              max={12}
              step={0.1}
              unit="dB"
              format={(v) => `${v >= 0 ? '+' : ''}${v.toFixed(1)}`}
              onChange={(v) => update({ inputGainDb: v })}
            />
            <SliderRow
              label={`Low-Mid (${params.dynLowMid.freq} Hz)`}
              value={params.dynLowMid.rangeDb}
              min={-9}
              max={0}
              step={0.1}
              unit="dB"
              format={(v) => v.toFixed(1)}
              onChange={(v) =>
                update({ dynLowMid: { ...params.dynLowMid, rangeDb: v } })
              }
            />
            <SliderRow
              label="LM Thresh"
              value={params.dynLowMid.thresholdDb}
              min={-36}
              max={-4}
              step={0.5}
              unit="dB"
              format={(v) => v.toFixed(1)}
              onChange={(v) =>
                update({ dynLowMid: { ...params.dynLowMid, thresholdDb: v } })
              }
            />
            <SliderRow
              label={`High-Mid (${params.dynHighMid.freq} Hz)`}
              value={params.dynHighMid.rangeDb}
              min={-9}
              max={0}
              step={0.1}
              unit="dB"
              format={(v) => v.toFixed(1)}
              onChange={(v) =>
                update({ dynHighMid: { ...params.dynHighMid, rangeDb: v } })
              }
            />
            <SliderRow
              label="HM Thresh"
              value={params.dynHighMid.thresholdDb}
              min={-36}
              max={-4}
              step={0.5}
              unit="dB"
              format={(v) => v.toFixed(1)}
              onChange={(v) =>
                update({ dynHighMid: { ...params.dynHighMid, thresholdDb: v } })
              }
            />
          </div>
        </div>
        <div className="pt-2.5 border-t border-[#1E2530]">
          <SliderRow
            label="Output Trim"
            value={params.outputGainDb}
            min={-12}
            max={12}
            step={0.1}
            unit="dB"
            format={(v) => `${v >= 0 ? '+' : ''}${v.toFixed(1)}`}
            onChange={(v) => update({ outputGainDb: v })}
          />
        </div>
      </section>

      {/* 2. 3-Band Multiband Compressor */}
      <section className="bg-[#12161B] border border-[#222933] rounded-lg p-4">
        <ModuleHeader
          title="Multiband Dynamics"
          subtitle={`LR4 splits @ ${params.dynamics.lowCrossHz} Hz / ${params.dynamics.highCrossHz} Hz`}
          enabled={params.dynamics.enabled}
          onToggle={() =>
            update({
              dynamics: { ...params.dynamics, enabled: !params.dynamics.enabled },
            })
          }
          grDb={Math.min(telemetry.mbGrLow, telemetry.mbGrMid, telemetry.mbGrHigh)}
        />
        <div className="flex flex-col gap-3">
          <div className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5 flex flex-col gap-2">
            <div className="flex justify-between text-[11px] font-mono text-[#7D899B]">
              <span>LOW BAND (&lt;{params.dynamics.lowCrossHz} Hz)</span>
              <span className="text-amber-400 tabular-nums">{telemetry.mbGrLow.toFixed(1)} dB</span>
            </div>
            <SliderRow
              label="Threshold"
              value={params.dynamics.low.thresholdDb}
              min={-36}
              max={0}
              step={0.5}
              unit="dB"
              format={(v) => v.toFixed(1)}
              onChange={(v) =>
                update({
                  dynamics: {
                    ...params.dynamics,
                    low: { ...params.dynamics.low, thresholdDb: v },
                  },
                })
              }
            />
            <SliderRow
              label="Ratio"
              value={params.dynamics.low.ratio}
              min={1}
              max={6}
              step={0.1}
              unit=":1"
              format={(v) => v.toFixed(1)}
              onChange={(v) =>
                update({
                  dynamics: {
                    ...params.dynamics,
                    low: { ...params.dynamics.low, ratio: v },
                  },
                })
              }
            />
          </div>

          <div className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5 flex flex-col gap-2">
            <div className="flex justify-between text-[11px] font-mono text-[#7D899B]">
              <span>MID BAND</span>
              <span className="text-amber-400 tabular-nums">{telemetry.mbGrMid.toFixed(1)} dB</span>
            </div>
            <SliderRow
              label="Threshold"
              value={params.dynamics.mid.thresholdDb}
              min={-36}
              max={0}
              step={0.5}
              unit="dB"
              format={(v) => v.toFixed(1)}
              onChange={(v) =>
                update({
                  dynamics: {
                    ...params.dynamics,
                    mid: { ...params.dynamics.mid, thresholdDb: v },
                  },
                })
              }
            />
          </div>

          <div className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5 flex flex-col gap-2">
            <div className="flex justify-between text-[11px] font-mono text-[#7D899B]">
              <span>HIGH BAND (&gt;{params.dynamics.highCrossHz} Hz)</span>
              <span className="text-amber-400 tabular-nums">{telemetry.mbGrHigh.toFixed(1)} dB</span>
            </div>
            <SliderRow
              label="Threshold"
              value={params.dynamics.high.thresholdDb}
              min={-36}
              max={0}
              step={0.5}
              unit="dB"
              format={(v) => v.toFixed(1)}
              onChange={(v) =>
                update({
                  dynamics: {
                    ...params.dynamics,
                    high: { ...params.dynamics.high, thresholdDb: v },
                  },
                })
              }
            />
          </div>
        </div>
      </section>

      {/* 3. Bus Glue Compressor */}
      <section className="bg-[#12161B] border border-[#222933] rounded-lg p-4">
        <ModuleHeader
          title="Bus Glue Compressor"
          subtitle="Parallel VCA-style cohesion"
          enabled={params.dynamics.glueEnabled && params.dynamics.enabled}
          onToggle={() =>
            update({
              dynamics: {
                ...params.dynamics,
                glueEnabled: !params.dynamics.glueEnabled,
              },
            })
          }
          grDb={telemetry.glueGr}
        />
        <div className="flex flex-col gap-2.5">
          <SliderRow
            label="Threshold"
            value={params.dynamics.glueThresholdDb}
            min={-30}
            max={0}
            step={0.5}
            unit="dB"
            format={(v) => v.toFixed(1)}
            onChange={(v) =>
              update({ dynamics: { ...params.dynamics, glueThresholdDb: v } })
            }
          />
          <SliderRow
            label="Ratio"
            value={params.dynamics.glueRatio}
            min={1.2}
            max={6.0}
            step={0.1}
            unit=":1"
            format={(v) => v.toFixed(1)}
            onChange={(v) =>
              update({ dynamics: { ...params.dynamics, glueRatio: v } })
            }
          />
          <SliderRow
            label="Attack"
            value={params.dynamics.glueAttackMs}
            min={1}
            max={60}
            step={1}
            unit="ms"
            onChange={(v) =>
              update({ dynamics: { ...params.dynamics, glueAttackMs: v } })
            }
          />
          <SliderRow
            label="Release"
            value={params.dynamics.glueReleaseMs}
            min={40}
            max={400}
            step={5}
            unit="ms"
            onChange={(v) =>
              update({ dynamics: { ...params.dynamics, glueReleaseMs: v } })
            }
          />
          <SliderRow
            label="Makeup"
            value={params.dynamics.glueMakeupDb}
            min={0}
            max={6}
            step={0.1}
            unit="dB"
            format={(v) => `+${v.toFixed(1)}`}
            onChange={(v) =>
              update({ dynamics: { ...params.dynamics, glueMakeupDb: v } })
            }
          />
          <SliderRow
            label="Parallel Mix"
            value={params.dynamics.glueMixPct}
            min={0}
            max={100}
            step={1}
            unit="%"
            onChange={(v) =>
              update({ dynamics: { ...params.dynamics, glueMixPct: v } })
            }
          />
          <div className="pt-2.5 mt-1 border-t border-[#1E2530] flex flex-col gap-2">
            <div className="flex items-center justify-between text-[11px] font-mono text-[#7D899B]">
              <label className="flex items-center gap-2 text-[#CBD5E1] font-sans text-xs">
                <input
                  type="checkbox"
                  checked={params.dynamics.broadbandEnabled}
                  onChange={(e) =>
                    update({
                      dynamics: { ...params.dynamics, broadbandEnabled: e.target.checked },
                    })
                  }
                  className="accent-amber-500"
                />
                <span>Broadband Leveler</span>
              </label>
              <span className="text-amber-400 tabular-nums">{telemetry.broadbandGr.toFixed(1)} dB</span>
            </div>
            <SliderRow
              label="BB Thresh"
              value={params.dynamics.broadbandThresholdDb}
              min={-36}
              max={0}
              step={0.5}
              unit="dB"
              format={(v) => v.toFixed(1)}
              onChange={(v) =>
                update({ dynamics: { ...params.dynamics, broadbandThresholdDb: v } })
              }
            />
            <SliderRow
              label="BB Ratio"
              value={params.dynamics.broadbandRatio}
              min={1.0}
              max={6.0}
              step={0.1}
              unit=":1"
              format={(v) => v.toFixed(1)}
              onChange={(v) =>
                update({ dynamics: { ...params.dynamics, broadbandRatio: v } })
              }
            />
          </div>
        </div>
      </section>

      {/* 4. Harmonic Exciter */}
      <section className="bg-[#12161B] border border-[#222933] rounded-lg p-4">
        <ModuleHeader
          title="Harmonic Exciter"
          subtitle="Even/odd tube & tape saturation"
          enabled={params.exciter.enabled}
          onToggle={() =>
            update({ exciter: { ...params.exciter, enabled: !params.exciter.enabled } })
          }
        />
        <div className="flex flex-col gap-2.5">
          <SliderRow
            label="Focus Freq"
            value={params.exciter.freqHz}
            min={1200}
            max={8000}
            step={50}
            unit="Hz"
            onChange={(v) =>
              update({ exciter: { ...params.exciter, freqHz: v } })
            }
          />
          <SliderRow
            label="Drive"
            value={params.exciter.drivePct}
            min={0}
            max={100}
            step={1}
            unit="%"
            onChange={(v) =>
              update({ exciter: { ...params.exciter, drivePct: v } })
            }
          />
          <SliderRow
            label="Even Warmth"
            value={params.exciter.warmthEvenPct}
            min={0}
            max={100}
            step={1}
            unit="%"
            onChange={(v) =>
              update({ exciter: { ...params.exciter, warmthEvenPct: v } })
            }
          />
          <SliderRow
            label="Blend Mix"
            value={params.exciter.mixPct}
            min={0}
            max={100}
            step={1}
            unit="%"
            onChange={(v) =>
              update({ exciter: { ...params.exciter, mixPct: v } })
            }
          />
        </div>
      </section>

      {/* 5. Stereo M/S Imager */}
      <section className="bg-[#12161B] border border-[#222933] rounded-lg p-4">
        <ModuleHeader
          title="Stereo M/S Imager"
          subtitle="Sub mono-maker + side width"
          enabled={params.imager.enabled}
          onToggle={() =>
            update({ imager: { ...params.imager, enabled: !params.imager.enabled } })
          }
        />
        <div className="flex flex-col gap-2.5">
          <label className="flex items-center gap-2 text-xs text-[#9AA5B4]">
            <input
              type="checkbox"
              checked={params.imager.monoMakerEnabled}
              onChange={(e) =>
                update({ imager: { ...params.imager, monoMakerEnabled: e.target.checked } })
              }
              className="accent-amber-500"
            />
            <span>Sub-Bass Mono Maker Active</span>
          </label>
          <SliderRow
            label="Mono Maker"
            value={params.imager.monoMakerHz}
            min={20}
            max={250}
            step={5}
            unit="Hz"
            onChange={(v) =>
              update({ imager: { ...params.imager, monoMakerHz: v } })
            }
          />
          <SliderRow
            label="Stereo Width"
            value={params.imager.widthPct}
            min={0}
            max={180}
            step={1}
            unit="%"
            onChange={(v) =>
              update({ imager: { ...params.imager, widthPct: v } })
            }
          />
          <div className="mt-2 bg-[#0E1217] border border-[#1E2530] rounded p-2.5 text-[11px] font-mono text-[#7D899B] flex justify-between tabular-nums">
            <span>Mid / Side Energy</span>
            <span className="text-[#CBD5E1]">
              {telemetry.midEnergyDb.toFixed(1)} / {telemetry.sideEnergyDb.toFixed(1)} dB
            </span>
          </div>
        </div>
      </section>

      {/* 6. Soft Clipper & True-Peak Limiter */}
      <section className="bg-[#12161B] border border-[#222933] rounded-lg p-4">
        <ModuleHeader
          title="Clipper & True-Peak Limiter"
          subtitle="Soft transient shave + 4x TP lookahead"
          enabled={params.limiter.enabled}
          onToggle={() =>
            update({ limiter: { ...params.limiter, enabled: !params.limiter.enabled } })
          }
          grDb={telemetry.limiterGr}
        />
        <div className="flex flex-col gap-2.5">
          <div className="flex items-center justify-between text-xs mb-0.5">
            <label className="flex items-center gap-2 text-[#9AA5B4]">
              <input
                type="checkbox"
                checked={params.clipper.enabled}
                onChange={(e) =>
                  update({ clipper: { ...params.clipper, enabled: e.target.checked } })
                }
                className="accent-amber-500"
              />
              <span>Soft Clipper Pre-Stage</span>
            </label>
            <label className="flex items-center gap-2 text-[#9AA5B4]">
              <input
                type="checkbox"
                checked={params.limiter.truePeak}
                onChange={(e) =>
                  update({ limiter: { ...params.limiter, truePeak: e.target.checked } })
                }
                className="accent-amber-500"
              />
              <span>4x True-Peak</span>
            </label>
          </div>
          <SliderRow
            label="Clipper Drive"
            value={params.clipper.driveDb}
            min={0}
            max={6}
            step={0.1}
            unit="dB"
            format={(v) => `+${v.toFixed(1)}`}
            onChange={(v) =>
              update({ clipper: { ...params.clipper, driveDb: v } })
            }
          />
          <SliderRow
            label="Limiter Drive"
            value={params.limiter.driveDb}
            min={0}
            max={16}
            step={0.1}
            unit="dB"
            format={(v) => `+${v.toFixed(1)}`}
            onChange={(v) =>
              update({ limiter: { ...params.limiter, driveDb: v } })
            }
          />
          <SliderRow
            label="Ceiling"
            value={params.limiter.ceilingDb}
            min={-3.0}
            max={-0.1}
            step={0.1}
            unit="dBTP"
            format={(v) => v.toFixed(1)}
            onChange={(v) =>
              update({ limiter: { ...params.limiter, ceilingDb: v } })
            }
          />
          <SliderRow
            label="Release"
            value={params.limiter.releaseMs}
            min={20}
            max={350}
            step={5}
            unit="ms"
            onChange={(v) =>
              update({ limiter: { ...params.limiter, releaseMs: v } })
            }
          />
          <SliderRow
            label="Lookahead"
            value={params.limiter.lookaheadMs}
            min={0}
            max={3.0}
            step={0.1}
            unit="ms"
            format={(v) => v.toFixed(1)}
            onChange={(v) =>
              update({ limiter: { ...params.limiter, lookaheadMs: v } })
            }
          />
        </div>
      </section>
    </div>
  );
};
