#include "PluginEditor.h"

#if JUCE_STANDALONE_APPLICATION
#include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>
#endif

AIMasteringAudioProcessorEditor::AIMasteringAudioProcessorEditor(AIMasteringAudioProcessor& p)
    : AudioProcessorEditor(&p), processor_(p)
{
    setSize(1020, 620);

    presetBox_.addItemList({
        "Speech / Podcast", "Radio Broadcast", "Live Music",
        "Vocal + Music", "Karaoke Streaming", "General Online Streaming"
    }, 1);
    addAndMakeVisible(presetBox_);

    addAndMakeVisible(aiToggle_);
    addAndMakeVisible(bypassToggle_);
    addAndMakeVisible(emergencyToggle_);
    addAndMakeVisible(loadOnnxBtn_);
    addAndMakeVisible(unloadOnnxBtn_);
    addAndMakeVisible(deviceSettingsBtn_);

    deviceSettingsBtn_.onClick = [this] { openAudioDeviceSettings(); };
    loadOnnxBtn_.onClick = [this] { loadOnnxModelDialog(); };
    unloadOnnxBtn_.onClick = [this] { processor_.unloadOnnxModel(); };
#if !JUCE_STANDALONE_APPLICATION
    deviceSettingsBtn_.setVisible(false);
#endif

    auto setupKnob = [this](juce::Slider& s, const juce::String& suffix) {
        s.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 72, 18);
        s.setTextValueSuffix(suffix);
        addAndMakeVisible(s);
    };

    setupKnob(inputGainSlider_, " dB");
    setupKnob(limiterDriveSlider_, " dB");
    setupKnob(limiterCeilingSlider_, " dB");
    setupKnob(widthSlider_, "x");
    setupKnob(outputGainSlider_, " dB");

    auto& apvts = processor_.getApvts();
    attPreset_     = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(apvts, "broadcastPreset", presetBox_);
    attAi_         = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(apvts, "aiAdaptive", aiToggle_);
    attBypass_     = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(apvts, "globalBypass", bypassToggle_);
    attEmergency_  = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(apvts, "emergencyLimiter", emergencyToggle_);
    attInGain_     = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "inputGainDb", inputGainSlider_);
    attLimDrive_   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "limiterDrive", limiterDriveSlider_);
    attLimCeil_    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "limiterCeiling", limiterCeilingSlider_);
    attWidth_      = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "stereoWidth", widthSlider_);
    attOutGain_    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, "outputGainDb", outputGainSlider_);

    startTimerHz(30);
}

AIMasteringAudioProcessorEditor::~AIMasteringAudioProcessorEditor() {
    stopTimer();
}

void AIMasteringAudioProcessorEditor::timerCallback() {
    inSnap_ = processor_.getInputAnalysisSnapshot();
    outSnap_ = processor_.getOutputAnalysisSnapshot();
    meters_ = processor_.getChainMeters();
    aiStatus_ = processor_.getAiStatus();
    repaint();
}

void AIMasteringAudioProcessorEditor::openAudioDeviceSettings() {
#if JUCE_STANDALONE_APPLICATION
    if (auto* holder = juce::StandalonePluginHolder::getInstance()) {
        auto* selector = new juce::AudioDeviceSelectorComponent(
            holder->deviceManager, 1, 2, 2, 2, false, false, true, false);
        selector->setSize(520, 420);
        juce::DialogWindow::LaunchOptions opts;
        opts.content.setOwned(selector);
        opts.dialogTitle = "Audio Interface & Channel Routing";
        opts.dialogBackgroundColour = juce::Colour(0xff12161b);
        opts.escapeKeyTriggersCloseButton = true;
        opts.useNativeTitleBar = true;
        opts.launchAsync();
    }
#endif
}

void AIMasteringAudioProcessorEditor::loadOnnxModelDialog() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select ONNX Mastering Model", juce::File(), "*.onnx");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc) {
            const auto f = fc.getResult();
            if (f.existsAsFile()) {
                processor_.loadOnnxModelFile(f);
            }
        });
}

void AIMasteringAudioProcessorEditor::resized() {
    auto r = getLocalBounds().reduced(16);
    auto header = r.removeFromTop(38);
    presetBox_.setBounds(header.removeFromLeft(210));
    header.removeFromLeft(10);
    aiToggle_.setBounds(header.removeFromLeft(110));
    bypassToggle_.setBounds(header.removeFromLeft(85));
    emergencyToggle_.setBounds(header.removeFromLeft(155));
    loadOnnxBtn_.setBounds(header.removeFromLeft(110));
    header.removeFromLeft(6);
    unloadOnnxBtn_.setBounds(header.removeFromLeft(74));
    header.removeFromLeft(8);
    deviceSettingsBtn_.setBounds(header.removeFromLeft(110));

    auto bottom = r.removeFromBottom(145);
    const int knobW = bottom.getWidth() / 5;
    inputGainSlider_.setBounds(bottom.removeFromLeft(knobW).reduced(6));
    limiterDriveSlider_.setBounds(bottom.removeFromLeft(knobW).reduced(6));
    limiterCeilingSlider_.setBounds(bottom.removeFromLeft(knobW).reduced(6));
    widthSlider_.setBounds(bottom.removeFromLeft(knobW).reduced(6));
    outputGainSlider_.setBounds(bottom.removeFromLeft(knobW).reduced(6));
}

void AIMasteringAudioProcessorEditor::paint(juce::Graphics& g) {
    g.fillAll(juce::Colour(0xff0b0d10));

    auto area = getLocalBounds().reduced(16);
    area.removeFromTop(48);
    area.removeFromBottom(155);

    auto meterRow = area.removeFromLeft(290);
    area.removeFromLeft(12);
    auto spectrumBox = area;

    // Telemetry card
    g.setColour(juce::Colour(0xff12161b));
    g.fillRoundedRectangle(meterRow.toFloat(), 6.0f);
    g.setColour(juce::Colour(0xff232a35));
    g.drawRoundedRectangle(meterRow.toFloat(), 6.0f, 1.0f);

    g.setColour(juce::Colour(0xfff59e0b));
    g.setFont(juce::Font(juce::FontOptions(13.0f)));
    auto textArea = meterRow.reduced(14);
    g.drawText("BROADCAST TELEMETRY", textArea.removeFromTop(20), juce::Justification::left);

    g.setColour(juce::Colours::white);
    g.setFont(juce::Font(juce::FontOptions(13.0f)));
    auto drawLine = [&](const juce::String& label, const juce::String& val) {
        auto row = textArea.removeFromTop(22);
        g.setColour(juce::Colour(0xff94a3b8));
        g.drawText(label, row.removeFromLeft(150), juce::Justification::left);
        g.setColour(juce::Colour(0xffe2e8f0));
        g.drawText(val, row, juce::Justification::right);
    };

    const auto& l = outSnap_.loudness;
    drawLine("Short-Term LUFS", juce::String(l.shortTermLufs, 1) + " LUFS");
    drawLine("Integrated LUFS", juce::String(l.integratedLufs, 1) + " LUFS");
    drawLine("Momentary LUFS", juce::String(l.momentaryLufs, 1) + " LUFS");
    drawLine("LRA", juce::String(l.lraLu, 1) + " LU");
    drawLine("True Peak (4x)", juce::String(l.truePeakDb, 2) + " dBTP");
    drawLine("Sample Peak", juce::String(l.samplePeakDb, 2) + " dBFS");
    drawLine("Input Peak", juce::String(inSnap_.loudness.truePeakDb, 1) + " dBTP");
    drawLine("Stereo Correlation", juce::String(l.correlation, 2));
    drawLine("Crest Factor", juce::String(l.crestFactorDb, 1) + " dB");
    drawLine("Limiter GR", juce::String(meters_.limiterGrDb, 2) + " dB");
    drawLine("Multiband GR (L/M/H)",
             juce::String(meters_.mbLowGrDb, 1) + " / " +
             juce::String(meters_.mbMidGrDb, 1) + " / " +
             juce::String(meters_.mbHighGrDb, 1) + " dB");
    drawLine("Sample Rate / Latency",
             juce::String(processor_.getCurrentSampleRate() / 1000.0, 1) + "k / " +
             juce::String(processor_.getLatencySamples()) + " smp");

    // Spectrum & AI status card
    g.setColour(juce::Colour(0xff12161b));
    g.fillRoundedRectangle(spectrumBox.toFloat(), 6.0f);
    g.setColour(juce::Colour(0xff232a35));
    g.drawRoundedRectangle(spectrumBox.toFloat(), 6.0f, 1.0f);

    auto specInner = spectrumBox.reduced(14);
    auto aiHeader = specInner.removeFromTop(26);
    g.setColour(aiStatus_.fallbackActive ? juce::Colour(0xff38bdf8) : juce::Colour(0xff10b981));
    g.drawText("AI: " + juce::String(aiStatus_.backendName.c_str()) + " - " + juce::String(aiStatus_.lastDecision.c_str()),
               aiHeader, juce::Justification::left);

    // Draw 64-band live FFT spectrum bars
    if (outSnap_.valid) {
        const float w = static_cast<float>(specInner.getWidth()) / 64.0f;
        for (int i = 0; i < 64; ++i) {
            const float norm = juce::jlimit(0.0f, 1.0f, (outSnap_.spectrumDb[i] + 70.0f) / 70.0f);
            const float barH = norm * static_cast<float>(specInner.getHeight() - 10);
            const float x = static_cast<float>(specInner.getX()) + static_cast<float>(i) * w;
            const float y = static_cast<float>(specInner.getBottom()) - barH;
            g.setColour(juce::Colour(0xfff59e0b).withAlpha(0.75f));
            g.fillRect(x + 1.0f, y, juce::jmax(1.0f, w - 2.0f), barH);
        }
    }
}
