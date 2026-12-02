#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include "DSP/MasteringChain.h"
#include "Analysis/RealtimeAnalyzer.h"
#include "AI/AdaptiveBroadcastController.h"
#include <atomic>
#include <vector>

class AIMasteringAudioProcessor : public juce::AudioProcessor,
                                  private juce::Thread,
                                  private juce::AudioProcessorValueTreeState::Listener,
                                  private juce::AsyncUpdater {
public:
    AIMasteringAudioProcessor();
    ~AIMasteringAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.05; }

    int getNumPrograms() override { return 6; }
    int getCurrentProgram() override { return currentProgram_; }
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState& getApvts() noexcept { return apvts_; }

    // Wait-free UI telemetry & AI inspection
    ai_master::AnalysisSnapshot getInputAnalysisSnapshot() const noexcept { return inputAnalyzer_.getLatestSnapshot(); }
    ai_master::AnalysisSnapshot getOutputAnalysisSnapshot() const noexcept { return outputAnalyzer_.getLatestSnapshot(); }
    ai_master::ChainMeterSnapshot getChainMeters() const noexcept;
    ai_master::AdaptiveControllerStatus getAiStatus() const noexcept;
    double getCurrentSampleRate() const noexcept { return currentSampleRate_.load(std::memory_order_acquire); }
    int getCurrentBlockSize() const noexcept { return currentBlockSize_.load(std::memory_order_acquire); }
    bool loadOnnxModelFile(const juce::File& file);
    void unloadOnnxModel();
    void applyBroadcastPreset(int presetIndex);

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

private:
    void run() override; // Background Control, Analysis & AI Adaptive Thread
    void parameterChanged(const juce::String& parameterID, float newValue) override;
    void handleAsyncUpdate() override; // JUCE Message Thread host latency update
    ai_master::MasteringChainSettings readUserSettingsSnapshot() const noexcept;
    static const std::vector<juce::String>& getAllParameterIds();

    juce::AudioProcessorValueTreeState apvts_;

    ai_master::MasteringChain dspChain_;
    ai_master::RealtimeAnalyzer inputAnalyzer_;
    ai_master::RealtimeAnalyzer outputAnalyzer_;
    ai_master::AdaptiveBroadcastController aiController_;

    // Pre-bound atomic parameter pointers (looked up once in constructor; zero strings/maps during audio)
    std::atomic<float>* pGlobalBypass_ = nullptr;
    std::atomic<float>* pEmergencyLimiter_ = nullptr;
    std::atomic<float>* pInputGainDb_ = nullptr;
    std::atomic<float>* pOutputGainDb_ = nullptr;
    std::atomic<float>* pAiAdaptive_ = nullptr;
    std::atomic<float>* pBroadcastPreset_ = nullptr;

    std::atomic<float>* pEqEnabled_ = nullptr;
    std::array<std::atomic<float>*, 7> pEqGain_{};
    std::atomic<float>* pDynEqEnabled_ = nullptr;
    std::atomic<float>* pDynEqLowRange_ = nullptr;
    std::atomic<float>* pDynEqHighRange_ = nullptr;

    std::atomic<float>* pMbEnabled_ = nullptr;
    std::atomic<float>* pMbLowThresh_ = nullptr;
    std::atomic<float>* pMbMidThresh_ = nullptr;
    std::atomic<float>* pMbHighThresh_ = nullptr;

    std::atomic<float>* pBbEnabled_ = nullptr;
    std::atomic<float>* pBbThresh_ = nullptr;
    std::atomic<float>* pBbRatio_ = nullptr;

    std::atomic<float>* pGlueEnabled_ = nullptr;
    std::atomic<float>* pGlueThresh_ = nullptr;
    std::atomic<float>* pGlueMix_ = nullptr;

    std::atomic<float>* pExciterEnabled_ = nullptr;
    std::atomic<float>* pExciterDrive_ = nullptr;
    std::atomic<float>* pExciterMix_ = nullptr;

    std::atomic<float>* pImagerEnabled_ = nullptr;
    std::atomic<float>* pStereoWidth_ = nullptr;
    std::atomic<float>* pMonoMakerHz_ = nullptr;

    std::atomic<float>* pClipperEnabled_ = nullptr;
    std::atomic<float>* pClipperDrive_ = nullptr;

    std::atomic<float>* pLimiterEnabled_ = nullptr;
    std::atomic<float>* pLimiterCeiling_ = nullptr;
    std::atomic<float>* pLimiterDrive_ = nullptr;
    std::atomic<float>* pLimiterLookahead_ = nullptr;

    std::atomic<double> currentSampleRate_{ 48000.0 };
    std::atomic<int> currentBlockSize_{ 512 };
    std::atomic<bool> userParamsDirty_{ true };
    std::atomic<int> pendingHostLatency_{ 0 };

    // Control-thread bookkeeping
    uint64_t snapshotSeq_ = 1;
    uint64_t lastWorkerAiVer_ = 0;
    bool lastWorkerAiEnabled_ = true;
    int lastWorkerPresetIdx_ = 5;
    int lastPublishedLatency_ = -1;
    int currentProgram_ = 5;

    // Wait-free SPSC triple buffers:
    //  - chainTripleBuffer_: Control worker thread (writer) -> Audio thread (reader)
    //  - meterTripleBuffer_: Audio thread (writer) -> GUI thread (reader)
    ai_master::WaitFreeTripleBuffer<ai_master::PreparedChainSnapshot> chainTripleBuffer_;
    mutable ai_master::WaitFreeTripleBuffer<ai_master::ChainMeterSnapshot> meterTripleBuffer_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AIMasteringAudioProcessor)
};
