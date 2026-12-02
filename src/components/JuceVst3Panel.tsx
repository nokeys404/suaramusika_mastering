import React, { useState } from 'react';
import { JUCE_PROJECT_FILES, JuceProjectFile } from '../data/juceProject';
import { Copy, Check, Download, FileCode2, Terminal } from 'lucide-react';

export const JuceVst3Panel: React.FC = () => {
  const [selectedFile, setSelectedFile] = useState<JuceProjectFile>(JUCE_PROJECT_FILES[0]);
  const [copiedPath, setCopiedPath] = useState<string | null>(null);

  const handleCopy = async (file: JuceProjectFile) => {
    await navigator.clipboard.writeText(file.content);
    setCopiedPath(file.path);
    setTimeout(() => setCopiedPath(null), 1800);
  };

  const handleDownloadFile = (file: JuceProjectFile) => {
    const blob = new Blob([file.content], { type: 'text/plain;charset=utf-8' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = file.path.split('/').pop() || 'file.txt';
    a.click();
    URL.revokeObjectURL(url);
  };

  const handleDownloadBundleManifest = () => {
    const bundle = JUCE_PROJECT_FILES.map(
      (f) => `// ============================================================================\n// FILE: ${f.path}\n// ============================================================================\n${f.content}`
    ).join('\n\n');
    const blob = new Blob([bundle], { type: 'text/plain;charset=utf-8' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = 'AI_Mastering_Studio_JUCE8_VST3_Files.txt';
    a.click();
    URL.revokeObjectURL(url);
  };

  return (
    <div className="flex flex-col gap-5">
      {/* Architecture Summary */}
      <div className="bg-[#12161B] border border-[#222933] rounded-lg p-5 flex flex-wrap items-center justify-between gap-4">
        <div className="max-w-3xl">
          <h2 className="text-base font-semibold text-[#E6EAF0]">
            Native JUCE 8 / C++20 VST3 &amp; Standalone Project (<code className="font-mono text-amber-400">Native/</code>)
          </h2>
          <p className="text-sm text-[#9AA5B4] mt-1">
            All native C++20 DSP, BS.1770 analysis, lock-free AI controller, and JUCE plugin sources live directly in the <code className="font-mono text-sky-300">/Native/</code> repository directory below and are verified with headless C++ unit &amp; soak tests. Windows <code className="font-mono text-sky-300">.vst3</code> / <code className="font-mono text-sky-300">.exe</code> compilation requires CMake + Visual Studio 2022 on Windows 11 (see <code className="font-mono text-emerald-300">BUILD_WINDOWS.md</code>).
          </p>
        </div>

        <button
          type="button"
          onClick={handleDownloadBundleManifest}
          className="inline-flex items-center gap-2 px-4 py-2 rounded-md bg-[#171D26] hover:bg-[#1E2632] border border-[#334155] text-xs font-medium text-[#E6EAF0] whitespace-nowrap transition-colors"
        >
          <Download className="w-3.5 h-3.5" />
          <span>Download All C++ Source Files</span>
        </button>
      </div>

      {/* File Tree + Code Viewer */}
      <div className="grid grid-cols-1 lg:grid-cols-12 gap-5">
        <aside className="lg:col-span-4 bg-[#12161B] border border-[#222933] rounded-lg p-3 flex flex-col gap-1.5">
          <div className="px-2 py-1.5 text-xs font-semibold text-[#9AA5B4] border-b border-[#1E2530] mb-1">
            VST3 Project Structure
          </div>
          {JUCE_PROJECT_FILES.map((file) => {
            const active = file.path === selectedFile.path;
            return (
              <button
                key={file.path}
                type="button"
                onClick={() => setSelectedFile(file)}
                className={`w-full text-left px-3 py-2.5 rounded-md border transition-colors flex items-start gap-2.5 ${
                  active
                    ? 'bg-amber-500/10 border-amber-500/50 text-[#E6EAF0]'
                    : 'bg-[#0E1217] border-transparent hover:border-[#252D38] text-[#9AA5B4]'
                }`}
              >
                {file.language === 'markdown' ? (
                  <Terminal className="w-4 h-4 mt-0.5 text-emerald-400 shrink-0" />
                ) : (
                  <FileCode2 className="w-4 h-4 mt-0.5 text-sky-400 shrink-0" />
                )}
                <div className="min-w-0">
                  <div className="text-xs font-mono font-medium truncate">{file.path}</div>
                  <div className="text-[11px] text-[#7D899B] mt-0.5 line-clamp-2">{file.summary}</div>
                </div>
              </button>
            );
          })}
        </aside>

        <div className="lg:col-span-8 bg-[#12161B] border border-[#222933] rounded-lg overflow-hidden flex flex-col">
          <div className="flex flex-wrap items-center justify-between gap-2 px-4 py-2.5 border-b border-[#222933] bg-[#141920]">
            <div>
              <div className="text-xs font-mono font-semibold text-[#E6EAF0]">{selectedFile.path}</div>
              <div className="text-[11px] text-[#7D899B]">{selectedFile.summary}</div>
            </div>
            <div className="flex items-center gap-2">
              <button
                type="button"
                onClick={() => handleCopy(selectedFile)}
                className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded border border-[#2C3644] bg-[#171D26] hover:bg-[#1E2632] text-xs text-[#E6EAF0] transition-colors"
              >
                {copiedPath === selectedFile.path ? (
                  <>
                    <Check className="w-3.5 h-3.5 text-emerald-400" />
                    <span>Copied</span>
                  </>
                ) : (
                  <>
                    <Copy className="w-3.5 h-3.5" />
                    <span>Copy</span>
                  </>
                )}
              </button>
              <button
                type="button"
                onClick={() => handleDownloadFile(selectedFile)}
                className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded border border-[#2C3644] bg-[#171D26] hover:bg-[#1E2632] text-xs text-[#E6EAF0] transition-colors"
              >
                <Download className="w-3.5 h-3.5" />
                <span>Save File</span>
              </button>
            </div>
          </div>

          <pre className="p-4 bg-[#0B0D10] text-xs font-mono text-[#CBD5E1] overflow-x-auto max-h-[580px] leading-relaxed">
            <code>{selectedFile.content}</code>
          </pre>
        </div>
      </div>
    </div>
  );
};
