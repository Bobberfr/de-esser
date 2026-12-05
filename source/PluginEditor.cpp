#include "PluginEditor.h"
#include <cmath>

struct KnobDef
{
    const char* id;
    const char* label;
    juce::uint32 colour;
    const char* tip;
};

static const juce::uint32 kDetectCol = 0xffb388ff;   // violet
static const juce::uint32 kReduceCol = 0xffe040fb;   // neon magenta
static const juce::uint32 kOutputCol = 0xff00e5ff;   // cyan

static const KnobDef kKnobs[13] = {
    { "det_freq",  "DETECT FREQ",   kDetectCol, "The centre of the band where sibilance lives (2-15 kHz). Split-Band mode uses this as its crossover too." },
    { "det_width", "BAND WIDTH",    kDetectCol, "How wide the detection band is, in octaves. Narrow = only the S, wide = more of the high end." },
    { "det_sens",  "SENSITIVITY",   kDetectCol, "Boosts or cuts what the detector hears, in dB. Higher = it reacts to quieter sibilance." },
    { "thresh",    "THRESHOLD",     kReduceCol, "The level, in dB, where reduction starts. Sibilance louder than this gets turned down." },
    { "amount",    "AMOUNT",        kReduceCol, "How much of the calculated reduction is applied, 0-100%." },
    { "attack",    "ATTACK",        kReduceCol, "How fast the reduction kicks in, 0.1-50 ms. Fast catches S sounds, slow lets the transient through." },
    { "release",   "RELEASE",       kReduceCol, "How fast the reduction lets go, 5-500 ms. Too fast causes pumping, too slow dulls the vocal." },
    { "ratio",     "RATIO",         kReduceCol, "How hard the reduction bites above the threshold, 1:1 to 20:1." },
    { "knee",      "KNEE",          kReduceCol, "Softens the threshold. 0 = hard corner, higher = a gentler start to the reduction." },
    { "max_red",   "MAX REDUCTION", kReduceCol, "The most the plugin is allowed to turn sibilance down, in dB. A safety limit." },
    { "in_gain",   "INPUT",         kOutputCol, "Level going into the plugin, -24 to +24 dB." },
    { "out_gain",  "OUTPUT",        kOutputCol, "Level coming out of the plugin, -24 to +24 dB." },
    { "mix",       "DRY/WET",       kOutputCol, "Blend of the original vocal (0%) and the de-essed vocal (100%)." }
};

static const char* kModeNames[3] = { "Wideband", "Split-Band", "Dynamic EQ" };

static float mapFreq (float f, juce::Rectangle<float> area)
{
    const float lo = std::log (20.0f), hi = std::log (20000.0f);
    return area.getX() + (std::log (juce::jlimit (20.0f, 20000.0f, f)) - lo) / (hi - lo) * area.getWidth();
}

static float mapDb (float db, juce::Rectangle<float> area)
{
    return area.getY() + (1.0f - (juce::jlimit (-90.0f, 0.0f, db) + 90.0f) / 90.0f) * area.getHeight();
}

SibilanceEditor::SibilanceEditor (SibilanceProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    setLookAndFeel (&lnf);

    for (int i = 0; i < kKnobs; ++i)
    {
        const auto& d = kKnobs[i];
        auto& s = knobs[i];

        s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s.setRotaryParameters (juce::MathConstants<float>::pi * 1.2f, juce::MathConstants<float>::pi * 2.8f, true);
        s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 66, 18);
        s.setNumDecimalPlacesToDisplay (1);
        s.setColour (juce::Slider::rotarySliderFillColourId, juce::Colour (d.colour));
        s.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white);
        s.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        s.setTooltip (d.tip);
        addAndMakeVisible (s);

        labels[i].setText (d.label, juce::dontSendNotification);
        labels[i].setJustificationType (juce::Justification::centred);
        labels[i].setColour (juce::Label::textColourId, juce::Colour (d.colour));
        labels[i].setFont (juce::FontOptions (11.0f));
        labels[i].setTooltip (d.tip);
        addAndMakeVisible (labels[i]);

        knobAtt[i] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, d.id, s);
    }

    // a few knobs read better as whole numbers
    for (int i : { 0, 3, 4, 9, 10, 11, 12 })
        knobs[i].setNumDecimalPlacesToDisplay (0);

    presetBox.setTextWhenNothingSelected ("Presets");
    presetBox.addItemList (SibilanceProcessor::getPresetNames(), 1);
    presetBox.onChange = [this]
    {
        const int id = presetBox.getSelectedId();
        if (id > 0)
        {
            proc.applyPreset (id - 1);
            presetBox.setSelectedId (0, juce::dontSendNotification);
        }
    };
    addAndMakeVisible (presetBox);

    modeBox.addItemList (proc.apvts.getParameter ("mode")->getAllValueStrings(), 1);
    modeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "mode", modeBox);
    modeBox.setTooltip ("Wideband: whole signal turns down. Split-Band: only the high band turns down. Dynamic EQ: a notch at the detect frequency.");
    addAndMakeVisible (modeBox);

    detBox.addItemList (proc.apvts.getParameter ("det_mode")->getAllValueStrings(), 1);
    detAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "det_mode", detBox);
    detBox.setTooltip ("Band: only the detect band triggers reduction. Broadband: the whole signal triggers it.");
    addAndMakeVisible (detBox);

    listenBtn.setButtonText ("LISTEN");
    agcBtn.setButtonText ("AUTO GAIN");
    bypassBtn.setButtonText ("BYPASS");
    listenBtn.setTooltip ("Hear only what the detector responds to.");
    agcBtn.setTooltip ("Restores half of the level the reduction takes away, so the vocal stays even.");
    bypassBtn.setTooltip ("Turns the plugin off so you can compare against the original.");
    for (auto* b : { &listenBtn, &agcBtn, &bypassBtn })
    {
        b->setColour (juce::ToggleButton::textColourId, juce::Colour (0xffe0d0ff));
        b->setColour (juce::ToggleButton::tickColourId, juce::Colour (0xffe040fb));
        addAndMakeVisible (*b);
    }
    listenAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "listen", listenBtn);
    agcAtt    = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "agc", agcBtn);
    bypassAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "bypass", bypassBtn);

    specDb.fill (-120.0f);

    setSize (1120, 645);
    startTimerHz (30);
}

void SibilanceEditor::resized()
{
    presetBox.setBounds (170, 10, 180, 26);
    modeBox.setBounds (360, 10, 150, 26);
    detBox.setBounds (520, 10, 130, 26);
    listenBtn.setBounds (670, 10, 80, 26);
    agcBtn.setBounds (756, 10, 90, 26);
    bypassBtn.setBounds (852, 10, 90, 26);

    analyzer = { 16, 50, 760, 340 };
    meterArea = { 786, 50, 46, 340 };
    mascotArea = { 846, 50, 258, 340 };

    const int cellW = 155;
    for (int i = 0; i < kKnobs; ++i)
    {
        const int row = i < 7 ? 0 : 1;
        const int col = row == 0 ? i : i - 7;
        const int y = row == 0 ? 404 : 522;
        auto cell = juce::Rectangle<int> (16 + col * cellW, y, cellW - 6, 112);
        labels[i].setBounds (cell.removeFromTop (18));
        knobs[i].setBounds (cell);
    }
}

void SibilanceEditor::timerCallback()
{
    ++frame;
    computeSpectrum();

    // smoothed readouts so the meter and analyzer move like hardware
    redDisp += (proc.reductionDb.load() - redDisp) * 0.35f;
    detDisp += (proc.detectDb.load() - detDisp) * 0.4f;

    const float thresh = (float) knobs[3].getValue();
    const bool active = detDisp > thresh;
    pulseLevel += ((active ? 1.0f : 0.0f) - pulseLevel) * 0.25f;

    repaint();
}

// Turns the audio-thread history into a dB spectrum for display
void SibilanceEditor::computeSpectrum()
{
    constexpr int N = SibilanceProcessor::kFftSize;
    static juce::dsp::FFT fft (SibilanceProcessor::kFftOrder);

    std::array<float, 2 * N> data {};
    const int start = proc.specPos.load();

    for (int i = 0; i < N; ++i)
    {
        const float w = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) (N - 1));
        data[(size_t) i] = proc.specRing[(size_t) ((start + i) & (N - 1))] * w;
    }

    fft.performRealOnlyForwardTransform (data.data(), true);

    for (int k = 0; k < kBins; ++k)
    {
        const float re = data[(size_t) (2 * k)];
        const float im = data[(size_t) (2 * k + 1)];
        const float mag = std::sqrt (re * re + im * im) / (float) (N / 2);
        const float db = 20.0f * std::log10 (juce::jmax (mag, 1.0e-6f));

        // fast rise, slow fall, so peaks are readable
        specDb[(size_t) k] += (db - specDb[(size_t) k]) * (db > specDb[(size_t) k] ? 0.6f : 0.15f);
    }
}

// ======================= PAINT =======================

void SibilanceEditor::paint (juce::Graphics& g)
{
    const double t = juce::Time::getMillisecondCounterHiRes() * 0.001;

    // background: charcoal with a deep violet wash
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff1c0a2e), 0.0f, 0.0f,
                                             juce::Colour (0xff0b0b10), (float) getWidth(), (float) getHeight(), false));
    g.fillAll();

    g.setColour (juce::Colour (0xffe0aaff));
    g.setFont (juce::FontOptions (22.0f));
    g.drawText ("SIBILANCE", 16, 8, 150, 30, juce::Justification::centredLeft);

    const float thresh = (float) knobs[3].getValue();
    const float detVal = detDisp;

    // panels
    auto panel = [&g] (juce::Rectangle<int> r, juce::uint32 border)
    {
        g.setColour (juce::Colour (0xff08080e));
        g.fillRoundedRectangle (r.toFloat(), 12.0f);
        g.setColour (juce::Colour (border));
        g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 12.0f, 1.2f);
    };
    panel (analyzer, 0xff4a1a6e);
    panel (meterArea, 0xff4a1a6e);
    panel (mascotArea, 0xff4a1a6e);
    panel ({ 16, 392, 1088, 112 }, 0xff2a1440);
    panel ({ 16, 510, 932, 124 }, 0xff2a1440);

    drawAnalyzer (g, analyzer.toFloat(), thresh, detVal, pulseLevel);
    drawMeter (g, meterArea.toFloat(), redDisp);
    drawMascot (g, { (float) mascotArea.getCentreX(), (float) mascotArea.getCentreY() - 8.0f },
                1.0f, t, redDisp, detVal, thresh);

    // status line under the mascot
    g.setColour (juce::Colour (0xffe040fb).withAlpha (0.4f + 0.6f * pulseLevel));
    g.setFont (juce::FontOptions (13.0f));
    g.drawText (detVal > thresh ? "SIBILANCE DETECTED" : "listening...",
                mascotArea.getX(), mascotArea.getBottom() - 30, mascotArea.getWidth(), 20,
                juce::Justification::centred);
}

void SibilanceEditor::drawAnalyzer (juce::Graphics& g, juce::Rectangle<float> area, float thresh, float detVal, float pulse)
{
    const float sr = proc.sampleRateNow.load();
    const float detF = (float) knobs[0].getValue();
    const float width = (float) knobs[1].getValue();

    // frequency grid
    g.setColour (juce::Colour (0x18ffffff));
    for (float f : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
        g.drawLine (mapFreq (f, area), area.getY(), mapFreq (f, area), area.getBottom(), 1.0f);

    // dB grid
    for (float db : { -18.0f, -36.0f, -54.0f, -72.0f })
        g.drawLine (area.getX(), mapDb (db, area), area.getRight(), mapDb (db, area), 1.0f);

    // detection band highlight (pulses when sibilance is detected)
    const float f1 = detF / std::pow (2.0f, width * 0.5f);
    const float f2 = detF * std::pow (2.0f, width * 0.5f);
    const float bx1 = mapFreq (f1, area), bx2 = mapFreq (f2, area);
    g.setColour (juce::Colour (0xffe040fb).withAlpha (0.10f + 0.20f * pulse));
    g.fillRect (bx1, area.getY(), bx2 - bx1, area.getHeight());
    g.setColour (juce::Colour (0xffe040fb).withAlpha (0.35f + 0.4f * pulse));
    g.drawLine (bx1, area.getY(), bx1, area.getBottom(), 1.0f);
    g.drawLine (bx2, area.getY(), bx2, area.getBottom(), 1.0f);

    // live spectrum
    juce::Path spec;
    bool first = true;
    for (int k = 1; k < SibilanceProcessor::kFftSize / 2; ++k)
    {
        const float f = (float) k * sr / (float) SibilanceProcessor::kFftSize;
        if (f < 20.0f || f > 20000.0f)
            continue;

        const float x = mapFreq (f, area);
        const float y = mapDb (specDb[(size_t) k], area);
        if (first) { spec.startNewSubPath (x, y); first = false; }
        else       { spec.lineTo (x, y); }
    }

    g.setGradientFill (juce::ColourGradient (juce::Colour (0xffa64dff), area.getX(), area.getY(),
                                             juce::Colour (0xffff4fa0), area.getRight(), area.getY(), false));
    g.strokePath (spec, juce::PathStrokeType (1.6f));

    // detection threshold line
    const float ty = mapDb (thresh, area);
    g.setColour (juce::Colour (0xffff4fa0).withAlpha (0.8f));
    for (float x = area.getX(); x < area.getRight(); x += 10.0f)
        g.drawLine (x, ty, x + 5.0f, ty, 1.5f);

    // detector level marker at the detect frequency
    const float mx = mapFreq (detF, area);
    const float my = mapDb (detVal, area);
    g.setColour (detVal > thresh ? juce::Colour (0xffff4fa0) : juce::Colour (0xffb388ff));
    g.fillEllipse (mx - 5.0f, my - 5.0f, 10.0f, 10.0f);

    g.setColour (juce::Colour (0xffe0aaff).withAlpha (0.7f));
    g.setFont (juce::FontOptions (10.0f));
    g.drawText ("2k", (int) mapFreq (2000.0f, area) - 10, (int) area.getBottom() - 16, 24, 14, juce::Justification::centred);
    g.drawText ("10k", (int) mapFreq (10000.0f, area) - 12, (int) area.getBottom() - 16, 30, 14, juce::Justification::centred);
    g.drawText ("LIVE SPECTRUM", (int) area.getX() + 8, (int) area.getY() + 6, 140, 14, juce::Justification::left);
}

void SibilanceEditor::drawMeter (juce::Graphics& g, juce::Rectangle<float> area, float reductionDbValue)
{
    const juce::Rectangle<float> bar (area.getCentreX() - 8.0f, area.getY() + 28.0f, 16.0f, area.getHeight() - 56.0f);
    g.setColour (juce::Colour (0xff120820));
    g.fillRoundedRectangle (bar, 4.0f);

    const float frac = juce::jlimit (0.0f, 1.0f, reductionDbValue / 24.0f);
    const float h = bar.getHeight() * frac;
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xffe040fb), bar.getX(), bar.getY(),
                                             juce::Colour (0xffff4fa0), bar.getX(), bar.getBottom(), false));
    g.fillRoundedRectangle (bar.getX(), bar.getY(), bar.getWidth(), h, 4.0f);

    g.setColour (juce::Colour (0xffe0aaff));
    g.setFont (juce::FontOptions (10.0f));
    g.drawText ("GR", (int) area.getX(), (int) area.getY() + 6, (int) area.getWidth(), 14, juce::Justification::centred);
    g.drawText (juce::String (reductionDbValue, 1) + "dB", (int) area.getX() - 4, (int) area.getBottom() - 22,
                (int) area.getWidth() + 8, 14, juce::Justification::centred);
}

// ======================= MASCOT =======================

// HUSH: a soft violet teardrop spirit on a fader. Its eyes squint and it ducks down when
// the sibilance is loud, it throws ripples when reduction kicks in, and it puffs sparkles
// when the detector is above the threshold.
void SibilanceEditor::drawMascot (juce::Graphics& g, juce::Point<float> c, float scale, double t,
                                  float reductionDbValue, float detVal, float thresh)
{
    const float tt = (float) t;
    const float wince = juce::jlimit (0.0f, 1.0f, reductionDbValue / 12.0f);
    const float over = juce::jlimit (0.0f, 1.0f, (detVal - thresh) / 12.0f);

    const juce::Colour violet (0xffb388ff), magenta (0xffff4fa0), glow (0xffe040fb), deep (0xff2a1440);

    // the fader it sits on
    g.setColour (juce::Colour (0xff1a1a24));
    g.fillRoundedRectangle (c.x - 70.0f * scale, c.y + 92.0f * scale, 140.0f * scale, 14.0f * scale, 6.0f * scale);
    g.setColour (glow.withAlpha (0.5f));
    g.fillRect (c.x - 2.0f, c.y + 96.0f * scale, 4.0f, 6.0f * scale);

    // reduction ripples spread out from its base
    if (wince > 0.05f)
    {
        for (int k = 0; k < 3; ++k)
        {
            const float ph = (float) std::fmod (tt * 1.2f + (float) k / 3.0f, 1.0f);
            const float rad = (20.0f + 70.0f * ph) * scale;
            g.setColour (magenta.withAlpha ((1.0f - ph) * wince * 0.8f));
            g.drawEllipse (c.x - rad, c.y + 100.0f * scale - rad * 0.25f, rad * 2.0f, rad * 0.5f, 2.0f);
        }
    }

    // the body squashes slightly when reduction is working
    const float bodyR = (40.0f - 6.0f * wince) * scale;
    const float cy = c.y + 30.0f * scale + 4.0f * wince * scale;
    const float bob = std::sin (tt * 2.0f) * 2.0f * scale;

    // teardrop: a point at the top and a round base
    juce::Path body;
    const float topY = cy - bodyR * 2.0f + bob;
    body.startNewSubPath (c.x, topY);
    body.quadraticTo (c.x + bodyR * 0.9f, topY + bodyR * 0.9f, c.x + bodyR, cy + bob);
    body.addCentredArc (c.x, cy + bob, bodyR, bodyR, 0.0f,
                        juce::MathConstants<float>::pi * 0.5f, juce::MathConstants<float>::pi * 1.5f, true);
    body.quadraticTo (c.x - bodyR * 0.9f, topY + bodyR * 0.9f, c.x, topY);
    body.closeSubPath();

    g.setGradientFill (juce::ColourGradient (violet.brighter (0.4f), c.x, topY, deep, c.x, cy + bodyR, false));
    g.fillPath (body);
    g.setColour (glow.withAlpha (0.7f));
    g.strokePath (body, juce::PathStrokeType (2.5f));

    // a soft highlight so it reads as glossy
    g.setColour (juce::Colours::white.withAlpha (0.25f));
    g.fillEllipse (c.x - bodyR * 0.6f, cy - bodyR * 0.5f + bob, bodyR * 0.45f, bodyR * 0.3f);

    // eyes: tall when relaxed, squinted when wincing, with a quick blink
    const float blink = std::fmod (tt, 3.6f) < 0.1f ? 0.2f : 1.0f;
    const float eyeH = (8.0f - 5.0f * wince) * blink * scale;
    for (int side = -1; side <= 1; side += 2)
    {
        const float ex = c.x + (float) side * bodyR * 0.38f;
        const float ey = cy + bob - bodyR * 0.05f;
        g.setColour (juce::Colour (0xff120820));
        g.fillEllipse (ex - 5.0f * scale, ey - eyeH / 2.0f, 10.0f * scale, eyeH);
        g.setColour (juce::Colours::white.withAlpha (0.9f));
        g.fillEllipse (ex - 2.0f * scale, ey - eyeH / 2.0f + 1.0f, 3.0f * scale, 3.0f * scale);
    }

    // a small mouth: a hushed "shh" dot that grows with the sibilance
    g.setColour (juce::Colour (0xff120820));
    g.fillEllipse (c.x - 3.0f * scale, cy + bob + bodyR * 0.35f, 6.0f * scale, (2.0f + 4.0f * over) * scale);

    // sparkle puffs when the detector is above the threshold
    if (over > 0.05f)
    {
        for (int k = 0; k < 8; ++k)
        {
            const float ph = (float) std::fmod (tt * 1.5f + (float) std::fmod ((double) k * 0.6180339, 1.0), 1.0f);
            const float a = (float) k * 0.785f + tt * 0.5f;
            const float r = (bodyR + 8.0f + 36.0f * ph) * scale;
            g.setColour (glow.withAlpha ((1.0f - ph) * over));
            g.fillEllipse (c.x + std::cos (a) * r - 2.0f, cy + std::sin (a) * r * 0.8f - 2.0f, 4.0f, 4.0f);
        }
    }
}
