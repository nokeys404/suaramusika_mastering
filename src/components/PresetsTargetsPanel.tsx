import React from 'react';
import {
  MasteringPreset,
  TargetProfile,
  TrackAnalysisReport,
} from '../types/mastering';
import { MASTERING_PRESETS, TARGET_PROFILES } from '../ai/presets';
import { Upload, Check } from 'lucide-react';

interface PresetsTargetsPanelProps {
  activePresetId: string | null;
  activeTarget: TargetProfile;
  referenceName: string | null;
  referenceAnalysis: TrackAnalysisReport | null;
  mainAnalysis: TrackAnalysisReport | null;
  onSelectPreset: (preset: MasteringPreset) => void;
  onSelectTarget: (target: TargetProfile) => void;
  onUploadReference: (file: File) => void;
  onClearReference: () => void;
}

export const PresetsTargetsPanel: React.FC<PresetsTargetsPanelProps> = ({
  activePresetId,
  activeTarget,
  referenceName,
  referenceAnalysis,
  mainAnalysis,
  onSelectPreset,
  onSelectTarget,
  onUploadReference,
  onClearReference,
}) => {
  return (
    <div className="flex flex-col gap-6">
      {/* Top Split: Targets + Reference A/B Track */}
      <div className="grid grid-cols-1 lg:grid-cols-12 gap-5">
        {/* Loudness & Delivery Targets */}
        <section className="lg:col-span-7 bg-[#12161B] border border-[#222933] rounded-lg p-4">
          <div className="border-b border-[#1E2530] pb-2.5 mb-3">
            <h2 className="text-sm font-semibold text-[#E6EAF0]">Delivery Loudness Targets</h2>
            <p className="text-xs text-[#7D899B] mt-0.5">
              Select the target LUFS &amp; true-peak ceiling used by AI Master and Meter Alerts.
            </p>
          </div>
          <div className="grid grid-cols-1 sm:grid-cols-2 gap-2.5">
            {TARGET_PROFILES.map((t) => {
              const isSelected = t.id === activeTarget.id;
              return (
                <button
                  key={t.id}
                  type="button"
                  onClick={() => onSelectTarget(t)}
                  className={`text-left p-3 rounded-md border transition-colors ${
                    isSelected
                      ? 'bg-amber-500/10 border-amber-500/60'
                      : 'bg-[#0E1217] border-[#1E2530] hover:border-[#334155]'
                  }`}
                >
                  <div className="flex items-center justify-between gap-2">
                    <span className="text-xs font-semibold text-[#E6EAF0] truncate">
                      {t.name}
                    </span>
                    <span className="text-xs font-mono tabular-nums text-amber-400 whitespace-nowrap">
                      {t.targetLufs.toFixed(1)} LUFS / {t.maxTruePeakDb.toFixed(1)} dBTP
                    </span>
                  </div>
                  <p className="text-[11px] text-[#8A96A8] mt-1 line-clamp-2">{t.description}</p>
                </button>
              );
            })}
          </div>
        </section>

        {/* Reference Track A/B */}
        <section className="lg:col-span-5 bg-[#12161B] border border-[#222933] rounded-lg p-4 flex flex-col justify-between gap-4">
          <div>
            <div className="border-b border-[#1E2530] pb-2.5 mb-3">
              <h2 className="text-sm font-semibold text-[#E6EAF0]">Reference Track (A/B Comparison)</h2>
              <p className="text-xs text-[#7D899B] mt-0.5">
                Load a commercial reference WAV/MP3 to compare spectrum overlay and loudness-matched A/B playback in the transport bar.
              </p>
            </div>

            <div className="flex flex-wrap items-center gap-2.5">
              <label className="inline-flex items-center gap-2 px-3.5 py-2 rounded-md border border-[#334155] bg-[#171D26] hover:bg-[#1E2632] text-xs font-medium text-[#E6EAF0] cursor-pointer transition-colors">
                <Upload className="w-3.5 h-3.5" />
                <span>{referenceName ? 'Replace Reference Audio' : 'Load Reference Track'}</span>
                <input
                  type="file"
                  accept="audio/*"
                  className="hidden"
                  onChange={(e) => {
                    const f = e.target.files?.[0];
                    if (f) onUploadReference(f);
                    e.target.value = '';
                  }}
                />
              </label>
              {referenceName && (
                <button
                  type="button"
                  onClick={onClearReference}
                  className="px-3 py-2 rounded-md border border-[#262E3A] text-xs text-[#9AA5B4] hover:text-white transition-colors"
                >
                  Clear Reference
                </button>
              )}
            </div>

            {referenceName ? (
              <div className="mt-4 bg-[#0E1217] border border-[#1E2530] rounded p-3 text-xs">
                <div className="font-medium text-emerald-300 truncate">{referenceName}</div>
                {referenceAnalysis && (
                  <div className="grid grid-cols-2 gap-2 mt-2.5 font-mono tabular-nums text-[11px]">
                    <div className="text-[#7D899B]">
                      Ref LUFS: <span className="text-[#E6EAF0]">{referenceAnalysis.integratedLufs.toFixed(1)}</span>
                    </div>
                    <div className="text-[#7D899B]">
                      Ref True Peak: <span className="text-[#E6EAF0]">{referenceAnalysis.truePeakDb.toFixed(1)} dBTP</span>
                    </div>
                    <div className="text-[#7D899B]">
                      Ref Crest: <span className="text-[#E6EAF0]">{referenceAnalysis.crestFactorDb.toFixed(1)} dB</span>
                    </div>
                    <div className="text-[#7D899B]">
                      Ref Corr: <span className="text-[#E6EAF0]">{referenceAnalysis.stereoCorrelation.toFixed(2)}</span>
                    </div>
                    {mainAnalysis && (
                      <div className="col-span-2 pt-2 border-t border-[#1D242E] text-[#9AA5B4]">
                        Loudness gap vs raw mix:{' '}
                        <span className="text-amber-400">
                          {(referenceAnalysis.integratedLufs - mainAnalysis.integratedLufs).toFixed(1)} LU
                        </span>
                      </div>
                    )}
                  </div>
                )}
              </div>
            ) : (
              <div className="mt-4 bg-[#0E1217] border border-[#1E2530] rounded p-4 text-xs text-[#7D899B]">
                No reference track loaded yet. Once loaded, switch between <strong className="text-[#CBD5E1]">Master</strong>, <strong className="text-[#CBD5E1]">Bypass</strong>, and <strong className="text-[#CBD5E1]">Reference</strong> in the top transport bar, and enable <strong className="text-[#CBD5E1]">Match LUFS</strong> for fair tonal comparison.
              </div>
            )}
          </div>
        </section>
      </div>

      {/* 11 Curated Mastering Presets */}
      <section className="bg-[#12161B] border border-[#222933] rounded-lg p-4">
        <div className="flex flex-wrap items-center justify-between gap-2 border-b border-[#1E2530] pb-2.5 mb-4">
          <div>
            <h2 className="text-sm font-semibold text-[#E6EAF0]">11 Factory Mastering Presets</h2>
            <p className="text-xs text-[#7D899B] mt-0.5">
              Includes dedicated regional chains for Dangdut Koplo, Dangdut Classic, Indonesian Pop, and Karaoke alongside international streaming &amp; club profiles.
            </p>
          </div>
          <span className="text-xs font-mono text-[#7D899B] tabular-nums">11 / 11 Loaded</span>
        </div>

        <div className="grid grid-cols-1 md:grid-cols-2 xl:grid-cols-3 gap-3">
          {MASTERING_PRESETS.map((preset) => {
            const isActive = preset.id === activePresetId;
            return (
              <button
                key={preset.id}
                type="button"
                onClick={() => onSelectPreset(preset)}
                className={`text-left p-3.5 rounded-md border transition-colors flex flex-col justify-between gap-2.5 ${
                  isActive
                    ? 'bg-amber-500/10 border-amber-500/60'
                    : 'bg-[#0E1217] border-[#1E2530] hover:border-[#334155]'
                }`}
              >
                <div>
                  <div className="flex items-center justify-between gap-2">
                    <span className="text-sm font-semibold text-[#E6EAF0] truncate">
                      {preset.name}
                    </span>
                    {isActive && <Check className="w-4 h-4 text-amber-400 shrink-0" />}
                  </div>
                  <div className="text-[11px] font-mono text-[#7D899B] mt-0.5">
                    {preset.category}
                  </div>
                  <p className="text-xs text-[#A7B2C2] mt-2 leading-relaxed">{preset.summary}</p>
                </div>

                <div className="flex flex-wrap items-center gap-2 pt-2 border-t border-[#181F29] text-[11px] font-mono tabular-nums text-[#7D899B]">
                  <span>HPF {preset.params.eqBands[0].freq} Hz</span>
                  <span>·</span>
                  <span>Width {preset.params.imager.widthPct}%</span>
                  <span>·</span>
                  <span>Ceil {preset.params.limiter.ceilingDb.toFixed(1)} dBTP</span>
                </div>
              </button>
            );
          })}
        </div>
      </section>
    </div>
  );
};
