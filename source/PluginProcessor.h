#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <vector>

class SibilanceProcessor : public juce::AudioProcessor
{
public:
    static constexpr int kFftOrder = 11;
    static constexpr int kFftSize = 1 << kFftOrder;

    SibilanceProcessor();
    ~SibilanceProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "SIBILANCE"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;

    static juce::StringArray getPresetNames();
    void applyPreset (int index);

    // read by the editor (written by the audio thread)
    std::array<float, kFftSize> specRing {};
    std::atomic<int> specPos { 0 };
    std::atomic<float> reductionDb { 0.0f };
    std::atomic<float> detectDb { -120.0f };
    std::atomic<float> outLevel { 0.0f };
    std::atomic<float> sampleRateNow { 44100.0f };

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void setParam (const char* id, float value);

    juce::IIRFilter detFilter;
    juce::IIRFilter lowF[2];
    juce::IIRFilter peakF[2];

    juce::AudioBuffer<float> dry;
    std::vector<float> redBuf, detBuf;

    float detEnv = 0.0f;
    float smoothRed = 0.0f;
    double sampleRate = 44100.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SibilanceProcessor)
};
