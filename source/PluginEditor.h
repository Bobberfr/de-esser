#pragma once
#include "PluginProcessor.h"
#include <juce_dsp/juce_dsp.h>
#include <array>

// Rotary knobs in the SIBILANCE violet
class SibLook : public juce::LookAndFeel_V4
{
public:
    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float pos,
                           float startAngle, float endAngle, juce::Slider& slider) override
    {
        auto bounds = juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height).reduced (4.0f);
        const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) / 2.0f;
        const auto c = bounds.getCentre();
        const auto accent = slider.findColour (juce::Slider::rotarySliderFillColourId);
        const float angle = startAngle + pos * (endAngle - startAngle);
        const float arcR = radius - 3.0f;

        juce::Path track;
        track.addCentredArc (c.x, c.y, arcR, arcR, 0.0f, startAngle, endAngle, true);
        g.setColour (juce::Colour (0xff1c1826));
        g.strokePath (track, juce::PathStrokeType (5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        juce::Path val;
        val.addCentredArc (c.x, c.y, arcR, arcR, 0.0f, startAngle, angle, true);
        g.setColour (accent.withAlpha (0.25f));
        g.strokePath (val, juce::PathStrokeType (10.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (accent);
        g.strokePath (val, juce::PathStrokeType (4.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        const float bodyR = radius - 11.0f;
        g.setColour (juce::Colour (0xff0a0812));
        g.fillEllipse (c.x - bodyR, c.y - bodyR, bodyR * 2.0f, bodyR * 2.0f);
        g.setColour (accent.withAlpha (0.5f));
        g.drawEllipse (c.x - bodyR, c.y - bodyR, bodyR * 2.0f, bodyR * 2.0f, 1.5f);

        juce::Path pointer;
        pointer.addRoundedRectangle (-1.5f, -bodyR + 3.0f, 3.0f, bodyR * 0.5f, 1.5f);
        pointer.applyTransform (juce::AffineTransform::rotation (angle).translated (c.x, c.y));
        g.setColour (juce::Colours::white);
        g.fillPath (pointer);
    }
};

class SibilanceEditor : public juce::AudioProcessorEditor,
                        private juce::Timer
{
public:
    explicit SibilanceEditor (SibilanceProcessor&);
    ~SibilanceEditor() override { setLookAndFeel (nullptr); }

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void computeSpectrum();
    void drawAnalyzer (juce::Graphics& g, juce::Rectangle<float> area, float thresh, float detVal, float pulse);
    void drawMeter (juce::Graphics& g, juce::Rectangle<float> area, float reductionDbValue);
    void drawMascot (juce::Graphics& g, juce::Point<float> centre, float scale, double t,
                     float reductionDbValue, float detVal, float thresh);

    static constexpr int kKnobs = 13;
    static constexpr int kBins = SibilanceProcessor::kFftSize / 2;

    SibLook lnf;
    juce::TooltipWindow tip { this, 400 };

    SibilanceProcessor& proc;

    juce::Slider knobs[kKnobs];
    juce::Label labels[kKnobs];
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> knobAtt[kKnobs];

    juce::ComboBox presetBox, modeBox, detBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeAtt, detAtt;

    juce::ToggleButton listenBtn, agcBtn, bypassBtn;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> listenAtt, agcAtt, bypassAtt;

    std::array<float, kBins> specDb {};
    float redDisp = 0.0f;
    float detDisp = -120.0f;
    float pulseLevel = 0.0f;
    int frame = 0;

    juce::Rectangle<int> analyzer, meterArea, mascotArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SibilanceEditor)
};
