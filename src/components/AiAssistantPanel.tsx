import React from 'react';
import {
  AiMasteringResult,
  MasteringStyleId,
  TargetProfile,
  TrackAnalysisReport,
} from '../types/mastering';
import { STYLE_LABELS } from '../audio/AnalyzerEngine';
import { extractModelInputTensor } from '../ai/onnxInterface';

interface AiAssistantPanelProps {
  analysis: TrackAnalysisReport | null;
  aiResult: AiMasteringResult | null;
  target: TargetProfile;
  styleOverride: MasteringStyleId | 'auto';
  isAnalyzing: boolean;
  onStyleOverrideChange: (style: MasteringStyleId | 'auto') => void;
  onRunAiAnalyze: () => void;
  onRunAiMaster: () => void;
  onToggleRecommendation: (id: string) => void;
}

export const AiAssistantPanel: React.FC<AiAssistantPanelProps> = ({
  analysis,
  aiResult,
  target,
  styleOverride,
  isAnalyzing,
  onStyleOverrideChange,
  onRunAiAnalyze,
  onRunAiMaster,
  onToggleRecommendation,
}) => {
  const tensorPreview = analysis ? extractModelInputTensor(analysis, target) : null;

  return (
    <div className="flex flex-col gap-5">
      {/* Top Action & Engine Transparency Banner */}
      <div className="bg-[#12161B] border border-[#222933] rounded-lg p-5 flex flex-wrap items-center justify-between gap-4">
        <div className="max-w-2xl">
          <h2 className="text-base font-semibold text-[#E6EAF0]">
            AI Analyze &amp; Adaptive Mastering Assistant
          </h2>
          <p className="text-sm text-[#9AA5B4] mt-1">
            Powered by <span className="text-[#E6EAF0] font-medium">Rule-Based Adaptive DSP Baseline v1</span>.
            No pre-trained ONNX weights are shipped in Phase 1; every parameter is computed deterministically from your track&apos;s measured spectrum, LUFS, crest factor, and style profile, with a ready 24-feature ONNX inference contract below.
          </p>
        </div>

        <div className="flex flex-wrap items-center gap-3">
          <select
            aria-label="Style detection mode"
            value={styleOverride}
            onChange={(e) => onStyleOverrideChange(e.target.value as MasteringStyleId | 'auto')}
            className="bg-[#0E1217] border border-[#27303D] rounded-md px-3 py-2 text-xs text-[#E6EAF0] focus:outline-none focus:border-amber-500"
          >
            <option value="auto">Style: Auto-Detect</option>
            {(Object.keys(STYLE_LABELS) as MasteringStyleId[]).map((id) => (
              <option key={id} value={id}>
                Style: {STYLE_LABELS[id]}
              </option>
            ))}
          </select>

          <button
            type="button"
            disabled={isAnalyzing}
            onClick={onRunAiAnalyze}
            className="px-4 py-2 rounded-md border border-[#334155] bg-[#171D26] hover:bg-[#1E2632] text-xs font-medium text-[#E6EAF0] whitespace-nowrap transition-colors disabled:opacity-50"
          >
            {isAnalyzing ? 'Scanning Track...' : 'AI Analyze Only'}
          </button>

          <button
            type="button"
            disabled={isAnalyzing}
            onClick={onRunAiMaster}
            className="px-4 py-2 rounded-md bg-amber-500 hover:bg-amber-400 text-[#0B0D10] text-xs font-semibold whitespace-nowrap transition-colors disabled:opacity-50"
          >
            {isAnalyzing ? 'Computing Master...' : 'AI Master Track'}
          </button>
        </div>
      </div>

      {!analysis ? (
        <div className="bg-[#12161B] border border-[#222933] rounded-lg p-8 text-center">
          <p className="text-sm text-[#9AA5B4] mb-4">
            Load a local mix or audition one of the built-in demo mixes, then run <strong className="text-[#E6EAF0]">AI Analyze</strong> or <strong className="text-[#E6EAF0]">AI Master</strong> to inspect spectral diagnostics, style classification, and parameter recommendations.
          </p>
          <button
            type="button"
            onClick={onRunAiMaster}
            className="px-4 py-2 rounded-md bg-amber-500 hover:bg-amber-400 text-[#0B0D10] text-xs font-semibold transition-colors"
          >
            Analyze &amp; Master Current Mix
          </button>
        </div>
      ) : (
        <div className="grid grid-cols-1 lg:grid-cols-12 gap-5">
          {/* Left Column: Track Audit & Style Detection */}
          <div className="lg:col-span-5 flex flex-col gap-5">
            <div className="bg-[#12161B] border border-[#222933] rounded-lg p-4">
              <div className="flex items-center justify-between border-b border-[#1E2530] pb-2.5 mb-3">
                <h3 className="text-sm font-semibold text-[#E6EAF0]">Detected Style &amp; Acoustic Audit</h3>
                <span className="text-xs font-mono text-amber-400 tabular-nums">
                  {Math.round(analysis.styleConfidence * 100)}% match
                </span>
              </div>

              <div className="mb-3">
                <div className="text-lg font-semibold text-[#E6EAF0]">{analysis.detectedStyleLabel}</div>
                <p className="text-xs text-[#9AA5B4] mt-1 leading-relaxed">{analysis.styleReasoning}</p>
              </div>

              <div className="flex flex-col gap-1.5 mt-3">
                {analysis.styleScores.map((s) => (
                  <div key={s.styleId} className="grid grid-cols-[140px_1fr_40px] items-center gap-2 text-xs font-mono tabular-nums">
                    <span className="text-[#9AA5B4] truncate font-sans">{s.label}</span>
                    <div className="h-1.5 bg-[#171E27] rounded-sm overflow-hidden">
                      <div
                        className={`h-full ${s.styleId === analysis.detectedStyle ? 'bg-amber-400' : 'bg-sky-500/60'}`}
                        style={{ width: `${Math.round(s.score * 100)}%` }}
                      />
                    </div>
                    <span className="text-right text-[#CBD5E1]">{Math.round(s.score * 100)}%</span>
                  </div>
                ))}
              </div>
            </div>

            {/* 7-Band Spectral Energy Breakdown */}
            <div className="bg-[#12161B] border border-[#222933] rounded-lg p-4">
              <h3 className="text-sm font-semibold text-[#E6EAF0] border-b border-[#1E2530] pb-2.5 mb-3">
                Measured Input Telemetry &amp; 7-Band Spectrum
              </h3>
              <div className="grid grid-cols-2 gap-2.5 text-xs font-mono tabular-nums mb-4">
                <div className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5">
                  <div className="text-[#7D899B] text-[11px]">Input Integrated</div>
                  <div className="text-[#E6EAF0] text-sm font-semibold mt-0.5">{analysis.integratedLufs.toFixed(1)} LUFS</div>
                </div>
                <div className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5">
                  <div className="text-[#7D899B] text-[11px]">Input True Peak</div>
                  <div className="text-[#E6EAF0] text-sm font-semibold mt-0.5">{analysis.truePeakDb.toFixed(1)} dBTP</div>
                </div>
                <div className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5">
                  <div className="text-[#7D899B] text-[11px]">Crest / LRA</div>
                  <div className="text-[#E6EAF0] text-sm font-semibold mt-0.5">
                    {analysis.crestFactorDb.toFixed(1)} dB · {analysis.lraLu.toFixed(1)} LU
                  </div>
                </div>
                <div className="bg-[#0E1217] border border-[#1E2530] rounded p-2.5">
                  <div className="text-[#7D899B] text-[11px]">Centroid / Correlation</div>
                  <div className="text-[#E6EAF0] text-sm font-semibold mt-0.5">
                    {Math.round(analysis.spectrum.spectralCentroidHz)} Hz · {analysis.stereoCorrelation.toFixed(2)}
                  </div>
                </div>
              </div>

              <div className="flex flex-col gap-1.5 text-xs font-mono tabular-nums">
                {[
                  { label: 'Sub (20–60 Hz)', val: analysis.spectrum.subEnergyDb },
                  { label: 'Bass (60–140 Hz)', val: analysis.spectrum.bassEnergyDb },
                  { label: 'Low-Mid (140–350 Hz)', val: analysis.spectrum.lowMidEnergyDb },
                  { label: 'Mid (350–1.2 kHz)', val: analysis.spectrum.midEnergyDb },
                  { label: 'Presence (1.2–4 kHz)', val: analysis.spectrum.presenceEnergyDb },
                  { label: 'Brilliance (4–10 kHz)', val: analysis.spectrum.brillianceDb },
                  { label: 'Air (10–20 kHz)', val: analysis.spectrum.airEnergyDb },
                ].map((band) => {
                  const pct = Math.max(4, Math.min(100, ((band.val + 55) / 50) * 100));
                  return (
                    <div key={band.label} className="grid grid-cols-[140px_1fr_54px] items-center gap-2">
                      <span className="text-[#9AA5B4] truncate font-sans">{band.label}</span>
                      <div className="h-1.5 bg-[#171E27] rounded-sm overflow-hidden">
                        <div className="h-full bg-sky-400/80" style={{ width: `${pct}%` }} />
                      </div>
                      <span className="text-right text-[#CBD5E1]">{band.val.toFixed(1)} dB</span>
                    </div>
                  );
                })}
              </div>
            </div>

            {/* ONNX Interface Contract Preview */}
            {tensorPreview && (
              <div className="bg-[#12161B] border border-[#222933] rounded-lg p-4">
                <div className="flex items-center justify-between border-b border-[#1E2530] pb-2 mb-2.5">
                  <h3 className="text-sm font-semibold text-[#E6EAF0]">ONNX Inference Interface (24-Float Tensor)</h3>
                  <span className="text-[11px] font-mono text-[#7D899B]">Phase 2 Ready</span>
                </div>
                <p className="text-xs text-[#9AA5B4] mb-2.5">
                  Exact normalized input feature vector passed to <code className="font-mono text-sky-300">IMasteringModelBackend.predictChain()</code> and C++ <code className="font-mono text-sky-300">OnnxRuntimeEngine</code>:
                </p>
                <div className="bg-[#0B0D10] border border-[#1E2530] rounded p-2.5 max-h-36 overflow-y-auto font-mono text-[11px] text-[#9AA5B4] grid grid-cols-2 gap-x-3 gap-y-1 tabular-nums">
                  {tensorPreview.featureNames.map((name, i) => (
                    <div key={name} className="flex justify-between">
                      <span className="truncate">{name}</span>
                      <span className="text-sky-300">{tensorPreview.features[i].toFixed(3)}</span>
                    </div>
                  ))}
                </div>
              </div>
            )}
          </div>

          {/* Right Column: AI Recommendations Explaining Why Each Change Is Made */}
          <div className="lg:col-span-7 bg-[#12161B] border border-[#222933] rounded-lg p-4 flex flex-col gap-3">
            <div className="flex flex-wrap items-center justify-between gap-2 border-b border-[#1E2530] pb-2.5">
              <div>
                <h3 className="text-sm font-semibold text-[#E6EAF0]">
                  Mastering Assistant Rationale
                </h3>
                <p className="text-xs text-[#7D899B] mt-0.5">
                  {aiResult ? aiResult.executiveSummary : 'Run AI Master to generate adaptive DSP chain recommendations.'}
                </p>
              </div>
            </div>

            {!aiResult ? (
              <div className="py-10 text-center text-sm text-[#9AA5B4]">
                Track analysis complete. Click <strong className="text-[#E6EAF0]">AI Master Track</strong> above to compute and explain recommended DSP adjustments.
              </div>
            ) : (
              <div className="flex flex-col gap-3">
                {aiResult.recommendations.map((rec) => (
                  <div
                    key={rec.id}
                    className="bg-[#0E1217] border border-[#1E2530] rounded-lg p-3.5 flex flex-col gap-2"
                  >
                    <div className="flex flex-wrap items-start justify-between gap-2">
                      <div>
                        <div className="text-[11px] font-mono text-amber-400">
                          {rec.module} · {rec.priority.toUpperCase()} PRIORITY
                        </div>
                        <h4 className="text-sm font-semibold text-[#E6EAF0] mt-0.5">
                          {rec.title}
                        </h4>
                      </div>
                      <button
                        type="button"
                        onClick={() => onToggleRecommendation(rec.id)}
                        className={`px-3 py-1 rounded text-xs font-medium border whitespace-nowrap transition-colors ${
                          rec.applied
                            ? 'bg-emerald-950/40 border-emerald-700/60 text-emerald-300'
                            : 'bg-[#171D26] border-[#2C3644] text-[#CBD5E1] hover:border-amber-500/60'
                        }`}
                      >
                        {rec.applied ? 'Applied' : 'Apply Change'}
                      </button>
                    </div>

                    <p className="text-xs text-[#B6C0CE] leading-relaxed">{rec.reason}</p>

                    <div className="flex flex-wrap items-center justify-between gap-2 pt-2 border-t border-[#181F29] text-[11px] font-mono tabular-nums">
                      <span className="text-[#7D899B]">{rec.measuredEvidence}</span>
                      <span className="text-sky-300 font-medium">{rec.parameterSummary}</span>
                    </div>
                  </div>
                ))}
              </div>
            )}
          </div>
        </div>
      )}
    </div>
  );
};
