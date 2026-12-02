import cmakeListsRaw from '../../Native/CMakeLists.txt?raw';
import pluginProcessorHRaw from '../../Native/Source/PluginProcessor.h?raw';
import pluginProcessorCppRaw from '../../Native/Source/PluginProcessor.cpp?raw';
import pluginEditorHRaw from '../../Native/Source/PluginEditor.h?raw';
import pluginEditorCppRaw from '../../Native/Source/PluginEditor.cpp?raw';
import dspUtilsHRaw from '../../Native/Source/DSP/DspUtils.h?raw';
import masteringChainHRaw from '../../Native/Source/DSP/MasteringChain.h?raw';
import parametricEqHRaw from '../../Native/Source/DSP/ParametricEQ.h?raw';
import dynamicEqHRaw from '../../Native/Source/DSP/DynamicEQ.h?raw';
import multibandHRaw from '../../Native/Source/DSP/MultibandCompressor.h?raw';
import broadbandHRaw from '../../Native/Source/DSP/BroadbandCompressor.h?raw';
import glueHRaw from '../../Native/Source/DSP/GlueCompressor.h?raw';
import exciterHRaw from '../../Native/Source/DSP/HarmonicExciter.h?raw';
import imagerHRaw from '../../Native/Source/DSP/StereoImager.h?raw';
import clipperHRaw from '../../Native/Source/DSP/SoftClipper.h?raw';
import limiterHRaw from '../../Native/Source/DSP/LookaheadLimiter.h?raw';
import loudnessMeterHRaw from '../../Native/Source/Analysis/LoudnessMeter.h?raw';
import realtimeAnalyzerHRaw from '../../Native/Source/Analysis/RealtimeAnalyzer.h?raw';
import aiBackendHRaw from '../../Native/Source/AI/AIBackend.h?raw';
import ruleBasedEngineHRaw from '../../Native/Source/AI/RuleBasedBaselineEngine.h?raw';
import onnxEngineHRaw from '../../Native/Source/AI/OnnxRuntimeEngine.h?raw';
import adaptiveControllerHRaw from '../../Native/Source/AI/AdaptiveBroadcastController.h?raw';
import dspTestsCppRaw from '../../Native/Tests/DspUnitTests.cpp?raw';
import soakTestCppRaw from '../../Native/Tests/LongDurationStabilityTest.cpp?raw';

export interface JuceProjectFile {
  path: string;
  language: 'cmake' | 'cpp' | 'markdown';
  summary: string;
  content: string;
}

export const JUCE_PROJECT_FILES: JuceProjectFile[] = [
  {
    path: 'Native/CMakeLists.txt',
    language: 'cmake',
    summary: 'CMake configuration for JUCE 8 VST3 + Standalone Windows targets, optional ONNX Runtime C++, and headless C++ tests.',
    content: cmakeListsRaw,
  },
  {
    path: 'Native/Source/PluginProcessor.h',
    language: 'cpp',
    summary: 'Real-time safe JUCE AudioProcessor with APVTS listener, wait-free triple-buffered snapshots, and AsyncUpdater latency sync.',
    content: pluginProcessorHRaw,
  },
  {
    path: 'Native/Source/PluginProcessor.cpp',
    language: 'cpp',
    summary: 'Zero-allocation, zero-trig processBlock() consuming control-thread PreparedChainSnapshots and reporting latency on Message Thread.',
    content: pluginProcessorCppRaw,
  },
  {
    path: 'Native/Source/PluginEditor.h',
    language: 'cpp',
    summary: 'Native JUCE UI header supporting Live Broadcast Mode, rotary DSP controls, ONNX load/unload, and Standalone Audio I/O dialog.',
    content: pluginEditorHRaw,
  },
  {
    path: 'Native/Source/PluginEditor.cpp',
    language: 'cpp',
    summary: 'Live Broadcast telemetry meters, 64-band FFT spectrum analyzer, .onnx loader/unloader, and Standalone AudioDeviceSelector.',
    content: pluginEditorCppRaw,
  },
  {
    path: 'Native/Source/DSP/MasteringChain.h',
    language: 'cpp',
    summary: '11-stage mastering chain with off-audio-thread prepareSnapshot() coefficient builder and wait-free POD applyPreparedSnapshot().',
    content: masteringChainHRaw,
  },
  {
    path: 'Native/Source/DSP/DspUtils.h',
    language: 'cpp',
    summary: 'Zero-allocation POD biquads, WaitFreeTripleBuffer<T>, FixedText<N>, smooth ramps, envelopes, and 4x Lanczos-3 True Peak.',
    content: dspUtilsHRaw,
  },
  {
    path: 'Native/Source/DSP/ParametricEQ.h',
    language: 'cpp',
    summary: '7-band stereo parametric EQ with control-thread prepareCoeffs() and 512-sample click-free output crossfade.',
    content: parametricEqHRaw,
  },
  {
    path: 'Native/Source/DSP/DynamicEQ.h',
    language: 'cpp',
    summary: '2-band Dynamic EQ with bandpass sidechain detection and dynamic attenuation.',
    content: dynamicEqHRaw,
  },
  {
    path: 'Native/Source/DSP/MultibandCompressor.h',
    language: 'cpp',
    summary: '3-band 4th-order Linkwitz-Riley (LR4) crossover compressor with independent GR metering.',
    content: multibandHRaw,
  },
  {
    path: 'Native/Source/DSP/BroadbandCompressor.h',
    language: 'cpp',
    summary: 'Full-band RMS/peak soft-knee broadcast leveling compressor.',
    content: broadbandHRaw,
  },
  {
    path: 'Native/Source/DSP/GlueCompressor.h',
    language: 'cpp',
    summary: 'Bus glue compressor with smoothed parallel wet/dry blend.',
    content: glueHRaw,
  },
  {
    path: 'Native/Source/DSP/HarmonicExciter.h',
    language: 'cpp',
    summary: 'Nonlinear asymmetric waveshaping exciter generating real 2nd & 3rd upper harmonics with DC blocking.',
    content: exciterHRaw,
  },
  {
    path: 'Native/Source/DSP/StereoImager.h',
    language: 'cpp',
    summary: 'Mid/Side stereo imager with independent LR4 low-frequency Mono Maker.',
    content: imagerHRaw,
  },
  {
    path: 'Native/Source/DSP/SoftClipper.h',
    language: 'cpp',
    summary: 'Algebraic soft clipper shaving transient spikes ahead of the lookahead limiter.',
    content: clipperHRaw,
  },
  {
    path: 'Native/Source/DSP/LookaheadLimiter.h',
    language: 'cpp',
    summary: 'Preallocated lookahead ring-buffer limiter with 4x True Peak detection and Emergency Safety brickwall.',
    content: limiterHRaw,
  },
  {
    path: 'Native/Source/Analysis/LoudnessMeter.h',
    language: 'cpp',
    summary: 'Sample-rate-invariant ITU-R BS.1770-4 K-weighted LUFS, gated Integrated LUFS, EBU LRA, and 4x True Peak.',
    content: loudnessMeterHRaw,
  },
  {
    path: 'Native/Source/Analysis/RealtimeAnalyzer.h',
    language: 'cpp',
    summary: 'Lock-free SPSC audio FIFO + 4096-pt FFT spectrum analyzer + wait-free triple-buffered telemetry snapshot.',
    content: realtimeAnalyzerHRaw,
  },
  {
    path: 'Native/Source/AI/AIBackend.h',
    language: 'cpp',
    summary: 'Shared [1, 24] feature tensor contract, broadcast preset targets, and IAIBackend interface.',
    content: aiBackendHRaw,
  },
  {
    path: 'Native/Source/AI/RuleBasedBaselineEngine.h',
    language: 'cpp',
    summary: 'Adaptive rule-based engine targeting EQ, DynEQ, Multiband, Broadband, Glue, Exciter, Imager, Limiter, and Gain.',
    content: ruleBasedEngineHRaw,
  },
  {
    path: 'Native/Source/AI/OnnxRuntimeEngine.h',
    language: 'cpp',
    summary: 'Optional ONNX Runtime C++ session loader guarded by sessionMutex_ with automatic Rule-Based fallback.',
    content: onnxEngineHRaw,
  },
  {
    path: 'Native/Source/AI/AdaptiveBroadcastController.h',
    language: 'cpp',
    summary: 'Off-audio-thread adaptive loop with silence gate, NaN guard, POD FixedText status, and wait-free triple-buffered snapshots.',
    content: adaptiveControllerHRaw,
  },
  {
    path: 'Native/Tests/DspUnitTests.cpp',
    language: 'cpp',
    summary: 'Headless C++ unit tests verifying all DSP modules, LR4 summation, automation transitions, BS.1770 gating, and triple-buffer swaps.',
    content: dspTestsCppRaw,
  },
  {
    path: 'Native/Tests/LongDurationStabilityTest.cpp',
    language: 'cpp',
    summary: 'Long-duration stream stability test supporting both accelerated 2-hour mode and --wall-clock real-time CPU/underrun profiling.',
    content: soakTestCppRaw,
  },
];
