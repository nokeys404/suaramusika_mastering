#pragma once

#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"

class AIMasteringAudioProcessorEditor : public juce::AudioProcessorEditor,
                                        private juce::Timer {
public:
    explicit AIMasteringAudioProcessorEditor(AIMasteringAudioProcessor&);
    ~AIMasteringAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void openAudioDeviceSettings();
    void loadOnnxModelDialog();

    AIMasteringAudioProcessor& processor_;

    juce::ComboBox presetBox_;
    juce::ToggleButton aiToggle_{ "AI Adaptive" };
    juce::ToggleButton bypassToggle_{ "Bypass" };
    juce::ToggleButton emergencyToggle_{ "Emergency Limiter" };
    juce::TextButton deviceSettingsBtn_{ "Audio I/O..." };
    juce::TextButton loadOnnxBtn_{ "Load .ONNX..." };
    juce::TextButton unloadOnnxBtn_{ "Unload" };

    juce::Slider inputGainSlider_, outputGainSlider_, limiterDriveSlider_, limiterCeilingSlider_, widthSlider_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attInGain_, attOutGain_, attLimDrive_, attLimCeil_, attWidth_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> attAi_, attBypass_, attEmergency_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> attPreset_;
    std::unique_ptr<juce::FileChooser> fileChooser_;

    ai_master::AnalysisSnapshot inSnap_, outSnap_;
    ai_master::ChainMeterSnapshot meters_;
    ai_master::AdaptiveControllerStatus aiStatus_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AIMasteringAudioProcessorEditor)
};
