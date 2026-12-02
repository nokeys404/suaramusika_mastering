#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <chrono>

const std::vector<juce::String>& AIMasteringAudioProcessor::getAllParameterIds() {
    static const std::vector<juce::String> ids = {
        "globalBypass", "emergencyLimiter", "inputGainDb", "outputGainDb",
        "aiAdaptive", "broadcastPreset",
        "eqEnabled", "eqGain0", "eqGain1", "eqGain2", "eqGain3", "eqGain4", "eqGain5", "eqGain6",
        "dynEqEnabled", "dynEqLowRange", "dynEqHighRange",
        "mbEnabled", "mbLowThresh", "mbMidThresh", "mbHighThresh",
        "bbEnabled", "bbThresh", "bbRatio",
        "glueEnabled", "glueThresh", "glueMix",
        "exciterEnabled", "exciterDrive", "exciterMix",
        "imagerEnabled", "stereoWidth", "monoMakerHz",
        "clipperEnabled", "clipperDrive",
        "limiterEnabled", "limiterCeiling", "limiterDrive", "limiterLookaheadMs"
    };
    return ids;
}

AIMasteringAudioProcessor::AIMasteringAudioProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      juce::Thread("AIMasterBackgroundAnalyzer"),
      apvts_(*this, nullptr, "AIMasterParams", createParameterLayout())
{
    pGlobalBypass_     = apvts_.getRawParameterValue("globalBypass");
    pEmergencyLimiter_ = apvts_.getRawParameterValue("emergencyLimiter");
    pInputGainDb_      = apvts_.getRawParameterValue("inputGainDb");
    pOutputGainDb_     = apvts_.getRawParameterValue("outputGainDb");
    pAiAdaptive_       = apvts_.getRawParameterValue("aiAdaptive");
    pBroadcastPreset_  = apvts_.getRawParameterValue("broadcastPreset");

    pEqEnabled_        = apvts_.getRawParameterValue("eqEnabled");
    for (size_t i = 0; i < 7; ++i) {
        pEqGain_[i]    = apvts_.getRawParameterValue("eqGain" + juce::String(static_cast<int>(i)));
    }
    pDynEqEnabled_     = apvts_.getRawParameterValue("dynEqEnabled");
    pDynEqLowRange_    = apvts_.getRawParameterValue("dynEqLowRange");
    pDynEqHighRange_   = apvts_.getRawParameterValue("dynEqHighRange");

    pMbEnabled_        = apvts_.getRawParameterValue("mbEnabled");
    pMbLowThresh_      = apvts_.getRawParameterValue("mbLowThresh");
    pMbMidThresh_      = apvts_.getRawParameterValue("mbMidThresh");
    pMbHighThresh_     = apvts_.getRawParameterValue("mbHighThresh");

    pBbEnabled_        = apvts_.getRawParameterValue("bbEnabled");
    pBbThresh_         = apvts_.getRawParameterValue("bbThresh");
    pBbRatio_          = apvts_.getRawParameterValue("bbRatio");

    pGlueEnabled_      = apvts_.getRawParameterValue("glueEnabled");
    pGlueThresh_       = apvts_.getRawParameterValue("glueThresh");
    pGlueMix_          = apvts_.getRawParameterValue("glueMix");

    pExciterEnabled_   = apvts_.getRawParameterValue("exciterEnabled");
    pExciterDrive_     = apvts_.getRawParameterValue("exciterDrive");
    pExciterMix_       = apvts_.getRawParameterValue("exciterMix");

    pImagerEnabled_    = apvts_.getRawParameterValue("imagerEnabled");
    pStereoWidth_      = apvts_.getRawParameterValue("stereoWidth");
    pMonoMakerHz_      = apvts_.getRawParameterValue("monoMakerHz");

    pClipperEnabled_   = apvts_.getRawParameterValue("clipperEnabled");
    pClipperDrive_     = apvts_.getRawParameterValue("clipperDrive");

    pLimiterEnabled_   = apvts_.getRawParameterValue("limiterEnabled");
    pLimiterCeiling_   = apvts_.getRawParameterValue("limiterCeiling");
    pLimiterDrive_     = apvts_.getRawParameterValue("limiterDrive");
    pLimiterLookahead_ = apvts_.getRawParameterValue("limiterLookaheadMs");

    for (const auto& id : getAllParameterIds()) {
        apvts_.addParameterListener(id, this);
    }

    const auto initUser = readUserSettingsSnapshot();
    const auto initSnap = ai_master::MasteringChain::prepareSnapshot(initUser, 48000.0, ++snapshotSeq_);
    chainTripleBuffer_.reset(initSnap);
    meterTripleBuffer_.reset(ai_master::ChainMeterSnapshot{});

    aiController_.reset(initUser);
    startThread(juce::Thread::Priority::low);
}

AIMasteringAudioProcessor::~AIMasteringAudioProcessor() {
    cancelPendingUpdate();
    for (const auto& id : getAllParameterIds()) {
        apvts_.removeParameterListener(id, this);
    }
    stopThread(1500);
}

void AIMasteringAudioProcessor::parameterChanged(const juce::String&, float) {
    userParamsDirty_.store(true, std::memory_order_release);
    notify();
}

void AIMasteringAudioProcessor::handleAsyncUpdate() {
    const int lat = pendingHostLatency_.load(std::memory_order_acquire);
    if (lat != getLatencySamples()) {
        setLatencySamples(lat);
    }
}

juce::AudioProcessorValueTreeState::ParameterLayout AIMasteringAudioProcessor::createParameterLayout() {
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> p;

    p.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "globalBypass", 1 }, "Global Bypass", false));
    p.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "emergencyLimiter", 1 }, "Emergency Safety Limiter", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "inputGainDb", 1 }, "Input Gain", -24.0f, 24.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "outputGainDb", 1 }, "Output Gain", -12.0f, 12.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "aiAdaptive", 1 }, "AI Adaptive Broadcast", true));
    p.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ "broadcastPreset", 1 }, "Broadcast Preset",
        juce::StringArray{ "Speech / Podcast", "Radio Broadcast", "Live Music", "Vocal + Music", "Karaoke Streaming", "General Online Streaming" }, 5));

    p.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "eqEnabled", 1 }, "Parametric EQ Enabled", true));
    const float defaultEq[7] = { 0.0f, 0.5f, -0.8f, 0.0f, 0.6f, 0.5f, 0.8f };
    for (int i = 0; i < 7; ++i) {
        p.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{ "eqGain" + juce::String(i), 1 }, "EQ Band " + juce::String(i + 1) + " Gain", -12.0f, 12.0f, defaultEq[i]));
    }

    p.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "dynEqEnabled", 1 }, "Dynamic EQ Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "dynEqLowRange", 1 }, "DynEQ Low-Mid Range", -9.0f, 0.0f, -2.5f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "dynEqHighRange", 1 }, "DynEQ High-Mid Range", -9.0f, 0.0f, -2.5f));

    p.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "mbEnabled", 1 }, "Multiband Comp Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "mbLowThresh", 1 }, "MB Low Thresh", -40.0f, 0.0f, -20.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "mbMidThresh", 1 }, "MB Mid Thresh", -40.0f, 0.0f, -18.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "mbHighThresh", 1 }, "MB High Thresh", -40.0f, 0.0f, -21.0f));

    p.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "bbEnabled", 1 }, "Broadband Comp Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "bbThresh", 1 }, "Broadband Thresh", -40.0f, 0.0f, -19.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "bbRatio", 1 }, "Broadband Ratio", 1.0f, 8.0f, 1.8f));

    p.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "glueEnabled", 1 }, "Glue Comp Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "glueThresh", 1 }, "Glue Thresh", -36.0f, 0.0f, -16.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "glueMix", 1 }, "Glue Mix", 0.0f, 1.0f, 0.85f));

    p.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "exciterEnabled", 1 }, "Exciter Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "exciterDrive", 1 }, "Exciter Drive", 0.0f, 1.0f, 0.22f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "exciterMix", 1 }, "Exciter Mix", 0.0f, 1.0f, 0.20f));

    p.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "imagerEnabled", 1 }, "Stereo Imager Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "stereoWidth", 1 }, "Stereo Width", 0.0f, 2.0f, 1.05f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "monoMakerHz", 1 }, "Mono Maker Hz", 20.0f, 250.0f, 95.0f));

    p.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "clipperEnabled", 1 }, "Soft Clipper Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "clipperDrive", 1 }, "Soft Clipper Drive", 0.0f, 12.0f, 0.8f));

    p.push_back(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "limiterEnabled", 1 }, "Lookahead Limiter Enabled", true));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "limiterCeiling", 1 }, "Limiter Ceiling", -6.0f, -0.1f, -1.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "limiterDrive", 1 }, "Limiter Drive", 0.0f, 18.0f, 1.5f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "limiterLookaheadMs", 1 }, "Limiter Lookahead ms", 0.0f, 10.0f, 3.0f));

    return { p.begin(), p.end() };
}

void AIMasteringAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    currentSampleRate_.store(sampleRate, std::memory_order_release);
    currentBlockSize_.store(samplesPerBlock, std::memory_order_release);

    dspChain_.prepare(sampleRate, std::max(64, samplesPerBlock));
    inputAnalyzer_.prepare(sampleRate);
    outputAnalyzer_.prepare(sampleRate);

    const auto s = readUserSettingsSnapshot();
    const auto snap = ai_master::MasteringChain::prepareSnapshot(s, sampleRate, ++snapshotSeq_);
    dspChain_.applyPreparedSnapshotImmediate(snap);
    chainTripleBuffer_.write(snap);
    meterTripleBuffer_.reset(ai_master::ChainMeterSnapshot{});

    aiController_.reset(s);
    lastWorkerAiVer_ = aiController_.getSettingsVersion();
    userParamsDirty_.store(true, std::memory_order_release);

    lastPublishedLatency_ = snap.expectedLatencySamples;
    pendingHostLatency_.store(snap.expectedLatencySamples, std::memory_order_release);
    setLatencySamples(snap.expectedLatencySamples);
    notify();
}

void AIMasteringAudioProcessor::releaseResources() {
    dspChain_.reset();
    inputAnalyzer_.reset();
    outputAnalyzer_.reset();
}

bool AIMasteringAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    const auto& inSet = layouts.getMainInputChannelSet();
    const auto& outSet = layouts.getMainOutputChannelSet();
    if (outSet != juce::AudioChannelSet::mono() && outSet != juce::AudioChannelSet::stereo()) {
        return false;
    }
    return inSet == outSet;
}

ai_master::MasteringChainSettings AIMasteringAudioProcessor::readUserSettingsSnapshot() const noexcept {
    ai_master::MasteringChainSettings s;
    s.globalBypass = pGlobalBypass_->load(std::memory_order_relaxed) >= 0.5f;
    s.inputGainDb  = pInputGainDb_->load(std::memory_order_relaxed);
    s.outputGainDb = pOutputGainDb_->load(std::memory_order_relaxed);

    s.eq.enabled = pEqEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    for (size_t i = 0; i < 7; ++i) {
        s.eq.bands[i].gainDb = pEqGain_[i]->load(std::memory_order_relaxed);
    }

    s.dynamicEq.enabled = pDynEqEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.dynamicEq.lowMid.rangeDb = pDynEqLowRange_->load(std::memory_order_relaxed);
    s.dynamicEq.highMid.rangeDb = pDynEqHighRange_->load(std::memory_order_relaxed);

    s.multiband.enabled = pMbEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.multiband.low.thresholdDb = pMbLowThresh_->load(std::memory_order_relaxed);
    s.multiband.mid.thresholdDb = pMbMidThresh_->load(std::memory_order_relaxed);
    s.multiband.high.thresholdDb = pMbHighThresh_->load(std::memory_order_relaxed);

    s.broadband.enabled = pBbEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.broadband.thresholdDb = pBbThresh_->load(std::memory_order_relaxed);
    s.broadband.ratio = pBbRatio_->load(std::memory_order_relaxed);

    s.glue.enabled = pGlueEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.glue.thresholdDb = pGlueThresh_->load(std::memory_order_relaxed);
    s.glue.mix = pGlueMix_->load(std::memory_order_relaxed);

    s.exciter.enabled = pExciterEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.exciter.drive = pExciterDrive_->load(std::memory_order_relaxed);
    s.exciter.mix = pExciterMix_->load(std::memory_order_relaxed);

    s.imager.enabled = pImagerEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.imager.stereoWidth = pStereoWidth_->load(std::memory_order_relaxed);
    s.imager.monoMakerHz = pMonoMakerHz_->load(std::memory_order_relaxed);

    s.clipper.enabled = pClipperEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.clipper.driveDb = pClipperDrive_->load(std::memory_order_relaxed);

    s.limiter.enabled = pLimiterEnabled_->load(std::memory_order_relaxed) >= 0.5f;
    s.limiter.ceilingDb = pLimiterCeiling_->load(std::memory_order_relaxed);
    s.limiter.driveDb = pLimiterDrive_->load(std::memory_order_relaxed);
    s.limiter.lookaheadMs = pLimiterLookahead_->load(std::memory_order_relaxed);
    s.limiter.emergencyLimiter = pEmergencyLimiter_->load(std::memory_order_relaxed) >= 0.5f;
    return s;
}

// ============================================================================
// REAL-TIME AUDIO CALLBACK:
// - Zero heap allocations
// - Zero mutex locks
// - Zero biquad/trig/exp/pow coefficient recomputation
// - Zero blocking AI or file I/O
// ============================================================================
void AIMasteringAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) {
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();
    if (numSamples <= 0 || numChannels <= 0) return;

    float* chL = buffer.getWritePointer(0);
    float* chR = (numChannels > 1) ? buffer.getWritePointer(1) : nullptr;

    // 1. Push input samples to wait-free input analyzer FIFO
    inputAnalyzer_.pushFromAudioThread(chL, chR, numSamples);

    // 2. Consume latest precomputed DSP coefficient snapshot wait-free (if updated by control thread)
    ai_master::PreparedChainSnapshot latestSnap;
    if (chainTripleBuffer_.tryReadLatest(latestSnap)) {
        dspChain_.applyPreparedSnapshot(latestSnap);
    }

    // 3. Process entire 11-stage DSP mastering pipeline in-place (zero allocation, zero trig/exp)
    dspChain_.process(chL, chR, numSamples);

    // Clear any extra auxiliary channels beyond stereo
    for (int ch = 2; ch < numChannels; ++ch) {
        buffer.clear(ch, 0, numSamples);
    }

    // 4. Push processed audio to wait-free output analyzer FIFO
    outputAnalyzer_.pushFromAudioThread(chL, chR, numSamples);

    // 5. Publish DSP GR meters wait-free to GUI
    meterTripleBuffer_.write(dspChain_.getMeters());
}

// Dedicated low-priority background thread for:
// - FFT & ITU-R BS.1770 LUFS analysis
// - AI Adaptive evaluation
// - Precomputing all DSP biquad/envelope/LUT coefficients & publishing immutable PreparedChainSnapshot
void AIMasteringAudioProcessor::run() {
    auto lastAiStep = std::chrono::steady_clock::now();

    while (!threadShouldExit()) {
        inputAnalyzer_.processPendingAnalysis();
        const bool hadOutput = outputAnalyzer_.processPendingAnalysis();

        const bool aiOn = pAiAdaptive_->load(std::memory_order_relaxed) >= 0.5f;
        const int presetIdx = std::clamp(
            static_cast<int>(std::lround(pBroadcastPreset_->load(std::memory_order_relaxed))), 0, 5);

        aiController_.setEnabled(aiOn);
        aiController_.setTargetConfig(ai_master::getBroadcastTargetForPreset(
            static_cast<ai_master::BroadcastModePreset>(presetIdx)));

        const auto userBase = readUserSettingsSnapshot();
        const auto now = std::chrono::steady_clock::now();
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastAiStep).count();

        if ((hadOutput && elapsedMs >= 75) || elapsedMs >= 150) {
            aiController_.step(outputAnalyzer_.getWorkingSnapshot(), userBase);
            lastAiStep = now;
        }

        const bool dirty = userParamsDirty_.exchange(false, std::memory_order_acq_rel);
        const uint64_t aiVer = aiController_.getSettingsVersion();
        const bool aiToggled = (aiOn != lastWorkerAiEnabled_);
        const bool presetChanged = (presetIdx != lastWorkerPresetIdx_);

        if (dirty || aiToggled || presetChanged || (aiOn && aiVer != lastWorkerAiVer_)) {
            ai_master::MasteringChainSettings active = userBase;
            if (aiOn && aiVer > 0) {
                const auto& aiSettings = aiController_.getWorkingSettings();
                active.eq.bands = aiSettings.eq.bands;
                active.dynamicEq.lowMid.rangeDb = aiSettings.dynamicEq.lowMid.rangeDb;
                active.dynamicEq.highMid.rangeDb = aiSettings.dynamicEq.highMid.rangeDb;
                active.multiband.low.thresholdDb = aiSettings.multiband.low.thresholdDb;
                active.multiband.low.ratio = aiSettings.multiband.low.ratio;
                active.multiband.high.thresholdDb = aiSettings.multiband.high.thresholdDb;
                active.broadband.thresholdDb = aiSettings.broadband.thresholdDb;
                active.broadband.ratio = aiSettings.broadband.ratio;
                active.glue.thresholdDb = aiSettings.glue.thresholdDb;
                active.glue.ratio = aiSettings.glue.ratio;
                active.exciter.drive = aiSettings.exciter.drive;
                active.exciter.mix = aiSettings.exciter.mix;
                active.imager.stereoWidth = aiSettings.imager.stereoWidth;
                active.imager.monoMakerHz = aiSettings.imager.monoMakerHz;
                active.limiter.driveDb = aiSettings.limiter.driveDb;
                active.outputGainDb = aiSettings.outputGainDb;
            }

            const double sr = currentSampleRate_.load(std::memory_order_acquire);
            const auto snap = ai_master::MasteringChain::prepareSnapshot(active, sr, ++snapshotSeq_);
            chainTripleBuffer_.write(snap);

            lastWorkerAiVer_ = aiVer;
            lastWorkerAiEnabled_ = aiOn;
            lastWorkerPresetIdx_ = presetIdx;

            if (snap.expectedLatencySamples != lastPublishedLatency_) {
                lastPublishedLatency_ = snap.expectedLatencySamples;
                pendingHostLatency_.store(snap.expectedLatencySamples, std::memory_order_release);
                triggerAsyncUpdate(); // Message thread applies setLatencySamples()
            }
        }

        wait(15);
    }
}

ai_master::ChainMeterSnapshot AIMasteringAudioProcessor::getChainMeters() const noexcept {
    return meterTripleBuffer_.read();
}

ai_master::AdaptiveControllerStatus AIMasteringAudioProcessor::getAiStatus() const noexcept {
    return aiController_.getStatus();
}

bool AIMasteringAudioProcessor::loadOnnxModelFile(const juce::File& file) {
    return aiController_.loadOnnxModel(file.getFullPathName().toStdString());
}

void AIMasteringAudioProcessor::unloadOnnxModel() {
    aiController_.unloadOnnxModel();
}

void AIMasteringAudioProcessor::applyBroadcastPreset(int presetIndex) {
    currentProgram_ = std::clamp(presetIndex, 0, 5);
    if (auto* p = apvts_.getParameter("broadcastPreset")) {
        p->setValueNotifyingHost(static_cast<float>(currentProgram_) / 5.0f);
    }
    const auto target = ai_master::getBroadcastTargetForPreset(
        static_cast<ai_master::BroadcastModePreset>(currentProgram_));

    auto setParam = [&](const char* id, float plainVal) {
        if (auto* param = apvts_.getParameter(id)) {
            param->setValueNotifyingHost(param->convertTo0to1(plainVal));
        }
    };

    setParam("limiterCeiling", target.targetCeilingDb);
    setParam("stereoWidth", target.targetStereoWidth);
    setParam("monoMakerHz", target.monoMakerHz);
}

void AIMasteringAudioProcessor::setCurrentProgram(int index) {
    applyBroadcastPreset(index);
}

const juce::String AIMasteringAudioProcessor::getProgramName(int index) {
    static const char* kNames[6] = {
        "Speech / Podcast", "Radio Broadcast", "Live Music",
        "Vocal + Music", "Karaoke Streaming", "General Online Streaming"
    };
    return kNames[std::clamp(index, 0, 5)];
}

void AIMasteringAudioProcessor::getStateInformation(juce::MemoryBlock& destData) {
    auto state = apvts_.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    copyXmlToBinary(*xml, destData);
}

void AIMasteringAudioProcessor::setStateInformation(const void* data, int sizeInBytes) {
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState && xmlState->hasTagName(apvts_.state.getType())) {
        apvts_.replaceState(juce::ValueTree::fromXml(*xmlState));
        userParamsDirty_.store(true, std::memory_order_release);
        notify();
    }
}

juce::AudioProcessorEditor* AIMasteringAudioProcessor::createEditor() {
    return new AIMasteringAudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new AIMasteringAudioProcessor();
}
