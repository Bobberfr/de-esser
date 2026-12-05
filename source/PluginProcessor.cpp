#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>

// Static gain computer with a soft knee. Returns the reduction in dB (positive = reduce).
static float gainComputer (float over, float knee, float ratio)
{
    const float slope = 1.0f - 1.0f / ratio;

    if (knee <= 0.001f)
        return over > 0.0f ? over * slope : 0.0f;

    if (over <= -knee * 0.5f)
        return 0.0f;

    if (over >= knee * 0.5f)
        return over * slope;

    const float t = over + knee * 0.5f;
    return slope * t * t / (2.0f * knee);
}

SibilanceProcessor::SibilanceProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createLayout())
{
}

juce::AudioProcessorValueTreeState::ParameterLayout SibilanceProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;

    auto F = [&layout] (const char* id, const char* name, float mn, float mx, float step, float skew, float def)
    {
        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { id, 1 }, name, NormalisableRange<float> (mn, mx, step, skew), def));
    };
    auto B = [&layout] (const char* id, const char* name, bool def)
    {
        layout.add (std::make_unique<AudioParameterBool> (ParameterID { id, 1 }, name, def));
    };
    auto C = [&layout] (const char* id, const char* name, StringArray items, int def)
    {
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { id, 1 }, name, items, def));
    };

    // detection
    F ("det_freq",  "Detect Frequency", 2000.0f, 15000.0f, 1.0f, 0.5f, 7000.0f);
    F ("det_width", "Band Width (oct)", 0.2f, 2.0f, 0.01f, 1.0f, 1.0f);
    F ("det_sens",  "Sensitivity (dB)", -12.0f, 12.0f, 0.1f, 1.0f, 0.0f);
    C ("det_mode",  "Detection", StringArray { "Band", "Broadband" }, 0);

    // reduction
    F ("thresh",  "Threshold (dB)", -60.0f, 0.0f, 0.1f, 1.0f, -24.0f);
    F ("amount",  "Reduction Amount", 0.0f, 100.0f, 1.0f, 1.0f, 60.0f);
    F ("attack",  "Attack (ms)", 0.1f, 50.0f, 0.01f, 0.4f, 1.0f);
    F ("release", "Release (ms)", 5.0f, 500.0f, 0.1f, 0.4f, 60.0f);
    F ("ratio",   "Ratio", 1.0f, 20.0f, 0.1f, 0.5f, 4.0f);
    F ("knee",    "Knee (dB)", 0.0f, 12.0f, 0.1f, 1.0f, 6.0f);
    F ("max_red", "Max Reduction (dB)", 0.0f, 24.0f, 0.1f, 1.0f, 12.0f);

    // processing
    C ("mode", "Mode", StringArray { "Wideband", "Split-Band", "Dynamic EQ" }, 1);

    // output
    F ("in_gain",  "Input Gain", -24.0f, 24.0f, 0.1f, 1.0f, 0.0f);
    F ("out_gain", "Output Gain", -24.0f, 24.0f, 0.1f, 1.0f, 0.0f);
    F ("mix",      "Dry/Wet", 0.0f, 100.0f, 1.0f, 1.0f, 100.0f);

    B ("listen",  "Listen to Detector", false);
    B ("agc",     "Auto Gain Compensation", false);
    B ("bypass",  "Bypass", false);

    return layout;
}

bool SibilanceProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return out == layouts.getMainInputChannelSet();
}

void SibilanceProcessor::prepareToPlay (double sr, int samplesPerBlock)
{
    sampleRate = sr;
    sampleRateNow.store ((float) sr);

    detFilter.reset();
    for (int c = 0; c < 2; ++c)
    {
        lowF[c].reset();
        peakF[c].reset();
    }

    detEnv = 0.0f;
    smoothRed = 0.0f;
    specRing.fill (0.0f);
    specPos.store (0);

    redBuf.assign ((size_t) juce::jmax (samplesPerBlock, 512), 0.0f);
    detBuf.assign ((size_t) juce::jmax (samplesPerBlock, 512), 0.0f);
    dry.setSize (2, juce::jmax (samplesPerBlock, 512));
}

// ======================= PROCESSING =======================

void SibilanceProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int n = buffer.getNumSamples();
    const int chs = juce::jmin (buffer.getNumChannels(), 2);
    if (chs == 0 || n == 0)
        return;

    auto get = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
    auto on  = [&get] (const char* id) { return get (id) > 0.5f; };

    // keep an untouched copy of the input for dry/wet and bypass
    dry.setSize (2, n, false, false, true);
    for (int c = 0; c < chs; ++c)
        dry.copyFrom (c, 0, buffer, c, 0, n);

    if (on ("bypass"))
    {
        reductionDb.store (0.0f);
        detectDb.store (-120.0f);
        outLevel.store (buffer.getMagnitude (0, 0, n));
        return;
    }

    if ((int) redBuf.size() < n)
    {
        redBuf.resize ((size_t) n, 0.0f);
        detBuf.resize ((size_t) n, 0.0f);
    }

    const float sr = (float) sampleRate;
    const float inG  = juce::Decibels::decibelsToGain (get ("in_gain"));
    const float outG = juce::Decibels::decibelsToGain (get ("out_gain"));
    const float mix  = get ("mix") / 100.0f;

    // detection band: bandpass centred on the detect frequency, with width in octaves
    const float detF = get ("det_freq");
    const float width = juce::jmax (0.05f, get ("det_width"));
    const float Q = 1.0f / (2.0f * std::sinh (std::log (2.0f) * 0.5f * width));
    const bool broadDet = get ("det_mode") > 0.5f;
    const float sensDb = get ("det_sens");

    const float thresh = get ("thresh");
    const float amount = get ("amount") / 100.0f;
    const float ratio  = juce::jmax (1.0f, get ("ratio"));
    const float knee   = get ("knee");
    const float maxRed = get ("max_red");

    // attack and release as smoothing coefficients (bigger = faster)
    const float cAtt = 1.0f - std::exp (-1.0f / (juce::jmax (0.01f, get ("attack")) * 0.001f * sr));
    const float cRel = 1.0f - std::exp (-1.0f / (juce::jmax (1.0f, get ("release")) * 0.001f * sr));

    // fixed, fast envelope for the detector itself
    const float cEnvA = 1.0f - std::exp (-1.0f / (0.0005f * sr));
    const float cEnvR = 1.0f - std::exp (-1.0f / (0.015f * sr));

    const int mode = juce::jlimit (0, 2, (int) get ("mode"));
    const bool listen = on ("listen");
    const bool agc = on ("agc");

    detFilter.setCoefficients (juce::IIRCoefficients::makeBandPass (sampleRate, detF, Q));
    for (int c = 0; c < chs; ++c)
        lowF[c].setCoefficients (juce::IIRCoefficients::makeLowPass (sampleRate, detF, 0.707));

    if (inG != 1.0f)
        buffer.applyGain (inG);

    // ---- PASS 1: detection and the gain computer (audio is not changed yet) ----
    float maxRedBlock = 0.0f;
    float lastDet = -120.0f;

    for (int i = 0; i < n; ++i)
    {
        const float xl = buffer.getSample (0, i);
        const float xr = chs > 1 ? buffer.getSample (1, i) : xl;
        const float mono = 0.5f * (xl + xr);

        // spectrum history for the analyzer
        const int pos = specPos.load();
        specRing[(size_t) pos] = mono;
        specPos.store ((pos + 1) & (kFftSize - 1));

        const float band = broadDet ? mono : detFilter.processSingleSampleRaw (mono);
        detBuf[(size_t) i] = band;

        const float a = std::abs (band);
        detEnv += (a > detEnv ? cEnvA : cEnvR) * (a - detEnv);

        const float dDb = 20.0f * std::log10 (juce::jmax (detEnv, 1.0e-6f)) + sensDb;
        const float r = gainComputer (dDb - thresh, knee, ratio);

        // stereo-linked: one reduction value for both channels, so the image stays centred
        const float target = juce::jmin (maxRed, amount * r);
        smoothRed += (target > smoothRed ? cAtt : cRel) * (target - smoothRed);

        redBuf[(size_t) i] = smoothRed;
        maxRedBlock = juce::jmax (maxRedBlock, smoothRed);
        lastDet = dDb;
    }

    // ---- PASS 2: apply the reduction in the chosen mode ----
    if (! listen)
    {
        if (mode == 0)
        {
            // WIDEBAND: the whole signal turns down when sibilance is detected
            for (int i = 0; i < n; ++i)
            {
                const float g = juce::Decibels::decibelsToGain (-redBuf[(size_t) i]);
                for (int c = 0; c < chs; ++c)
                    buffer.setSample (c, i, buffer.getSample (c, i) * g);
            }
        }
        else if (mode == 1)
        {
            // SPLIT-BAND: only the part above the detect frequency turns down
            for (int i = 0; i < n; ++i)
            {
                const float g = juce::Decibels::decibelsToGain (-redBuf[(size_t) i]);
                for (int c = 0; c < chs; ++c)
                {
                    const float x = buffer.getSample (c, i);
                    const float low = lowF[c].processSingleSampleRaw (x);
                    const float high = x - low;
                    buffer.setSample (c, i, low + high * g);
                }
            }
        }
        else
        {
            // DYNAMIC EQ: a peak cut at the detect frequency, updated every 32 samples
            for (int start = 0; start < n; start += 32)
            {
                const int len = juce::jmin (32, n - start);

                float avg = 0.0f;
                for (int k = 0; k < len; ++k)
                    avg += redBuf[(size_t) (start + k)];
                avg /= (float) len;

                const float lin = juce::Decibels::decibelsToGain (-avg);
                for (int c = 0; c < chs; ++c)
                {
                    peakF[c].setCoefficients (juce::IIRCoefficients::makePeakFilter (sampleRate, detF, Q, lin));
                    peakF[c].processSamples (buffer.getWritePointer (c) + start, len);
                }
            }
        }
    }

    // ---- FINAL: optional AGC, dry/wet, output gain, or the detector listen signal ----
    for (int i = 0; i < n; ++i)
    {
        const float makeup = agc ? juce::Decibels::decibelsToGain (0.5f * redBuf[(size_t) i]) : 1.0f;

        for (int c = 0; c < chs; ++c)
        {
            if (listen)
            {
                buffer.setSample (c, i, detBuf[(size_t) i] * 2.0f * outG);
                continue;
            }

            const float wet = buffer.getSample (c, i) * makeup;
            const float d = dry.getSample (c, i);
            buffer.setSample (c, i, (d * (1.0f - mix) + wet * mix) * outG);
        }
    }

    reductionDb.store (maxRedBlock);
    detectDb.store (lastDet);
    outLevel.store (buffer.getMagnitude (0, 0, n));
}

// ======================= PRESETS =======================

void SibilanceProcessor::setParam (const char* id, float value)
{
    if (auto* p = apvts.getParameter (id))
        p->setValueNotifyingHost (p->convertTo0to1 (value));
}

juce::StringArray SibilanceProcessor::getPresetNames()
{
    return { "Gentle Vocal", "Bright Female Vocal", "Bright Male Vocal", "Aggressive S Sounds",
             "Airy Vocal", "Podcast Voice", "Heavy Sibilance", "Natural Correction" };
}

void SibilanceProcessor::applyPreset (int index)
{
    // start every control from its default so presets never inherit leftovers
    for (auto* p : getParameters())
        p->setValueNotifyingHost (p->getDefaultValue());

    switch (index)
    {
        case 0:   // Gentle Vocal
            setParam ("det_freq", 7000); setParam ("det_width", 1.2f); setParam ("thresh", -28);
            setParam ("amount", 40); setParam ("attack", 2); setParam ("release", 80);
            setParam ("ratio", 3); setParam ("knee", 8); setParam ("max_red", 8);
            setParam ("mode", 1);
            break;

        case 1:   // Bright Female Vocal
            setParam ("det_freq", 8000); setParam ("det_width", 1.0f); setParam ("thresh", -24);
            setParam ("amount", 60); setParam ("attack", 1); setParam ("release", 60);
            setParam ("ratio", 4); setParam ("knee", 6); setParam ("max_red", 12);
            setParam ("mode", 1);
            break;

        case 2:   // Bright Male Vocal
            setParam ("det_freq", 6000); setParam ("det_width", 1.0f); setParam ("thresh", -26);
            setParam ("amount", 50); setParam ("attack", 1.5f); setParam ("release", 70);
            setParam ("ratio", 3.5f); setParam ("knee", 6); setParam ("max_red", 10);
            setParam ("mode", 1);
            break;

        case 3:   // Aggressive S Sounds
            setParam ("det_freq", 9000); setParam ("det_width", 0.8f); setParam ("det_sens", 3);
            setParam ("thresh", -30); setParam ("amount", 85); setParam ("attack", 0.5f);
            setParam ("release", 40); setParam ("ratio", 8); setParam ("knee", 4); setParam ("max_red", 16);
            setParam ("mode", 1);
            break;

        case 4:   // Airy Vocal: dynamic EQ keeps the air around the sibilance
            setParam ("det_freq", 10000); setParam ("det_width", 1.4f); setParam ("det_sens", -3);
            setParam ("thresh", -30); setParam ("amount", 40); setParam ("attack", 2);
            setParam ("release", 120); setParam ("ratio", 2.5f); setParam ("knee", 10); setParam ("max_red", 6);
            setParam ("mode", 2);
            break;

        case 5:   // Podcast Voice: wideband, smooth and even
            setParam ("det_freq", 6500); setParam ("det_width", 1.0f); setParam ("thresh", -22);
            setParam ("amount", 55); setParam ("attack", 1); setParam ("release", 60);
            setParam ("ratio", 5); setParam ("knee", 6); setParam ("max_red", 12);
            setParam ("mode", 0);
            break;

        case 6:   // Heavy Sibilance: strong, for very harsh recordings
            setParam ("det_freq", 7500); setParam ("det_width", 1.0f); setParam ("det_sens", 6);
            setParam ("thresh", -36); setParam ("amount", 95); setParam ("attack", 0.5f);
            setParam ("release", 35); setParam ("ratio", 10); setParam ("knee", 3); setParam ("max_red", 20);
            setParam ("mode", 1);
            break;

        case 7:   // Natural Correction: gentle, dynamic EQ
            setParam ("det_freq", 7000); setParam ("det_width", 1.2f); setParam ("thresh", -24);
            setParam ("amount", 50); setParam ("attack", 1); setParam ("release", 80);
            setParam ("ratio", 3); setParam ("knee", 8); setParam ("max_red", 8);
            setParam ("mode", 2);
            break;

        default:
            break;
    }
}

// ======================= EDITOR + STATE =======================

juce::AudioProcessorEditor* SibilanceProcessor::createEditor()
{
    return new SibilanceEditor (*this);
}

void SibilanceProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void SibilanceProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SibilanceProcessor();
}
