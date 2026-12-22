#include "PluginProcessor.h"

struct VariVoice : public juce::SynthesiserVoice
{
    bool canPlaySound(juce::SynthesiserSound* s) override { return s != nullptr; }

    void startNote(int midiNote, float velocity, juce::SynthesiserSound*, int) override
    {
        level = velocity * 0.25f;
        freq = juce::MidiMessage::getMidiNoteInHertz(midiNote);
        phase1 = phase2 = subPhase = 0.0f;
        adsr.noteOn();
    }

    void stopNote(float, bool allowTailOff) override
    {
        adsr.noteOff();
        if (!allowTailOff || !adsr.isActive()) clearCurrentNote();
    }

    void pitchWheelMoved(int) override {}
    void controllerMoved(int, int) override {}

    void prepare(double sr)
    {
        sampleRate = sr;
        adsr.setSampleRate(sr);
    }

    void updateParams(float a, float d, float r, float detunePct, float formantPct)
    {
        adsr.setParameters({ a * 0.001f, d * 0.001f, 0.72f, r * 0.001f });
        detune = 1.0f + (detunePct * 0.01f) * 0.025f;
        subMix = 0.15f + (formantPct * 0.01f) * 0.35f;
    }

    void renderNextBlock(juce::AudioBuffer<float>& buffer, int startSample, int numSamples) override
    {
        if (!isVoiceActive()) return;
        float inc1 = (float)(freq / sampleRate);
        float inc2 = (float)((freq * detune) / sampleRate);
        float incSub = inc1 * 0.5f;

        for (int i = 0; i < numSamples; ++i)
        {
            float env = adsr.getNextSample();
            if (!adsr.isActive()) { clearCurrentNote(); break; }

            float s1 = 2.0f * phase1 - 1.0f;
            float s2 = 2.0f * phase2 - 1.0f;
            float sub = (subPhase < 0.5f ? 1.0f : -1.0f) * subMix;
            float sample = std::tanh((s1 * 0.5f + s2 * 0.5f + sub) * env * level);

            phase1 += inc1; if (phase1 >= 1.0f) phase1 -= 1.0f;
            phase2 += inc2; if (phase2 >= 1.0f) phase2 -= 1.0f;
            subPhase += incSub; if (subPhase >= 1.0f) subPhase -= 1.0f;

            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                buffer.addSample(ch, startSample + i, sample);
        }
    }

    double sampleRate = 44100.0;
    float freq = 440.0f, level = 0.0f, phase1 = 0.0f, phase2 = 0.0f, subPhase = 0.0f;
    float detune = 1.01f, subMix = 0.25f;
    juce::ADSR adsr;
};

struct VariSound : public juce::SynthesiserSound
{
    bool appliesToNote(int) override { return true; }
    bool appliesToChannel(int) override { return true; }
};

VariRackXTProcessor::VariRackXTProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "PARAMS", createParameterLayout())
{
    for (int i = 0; i < 8; ++i) synth.addVoice(new VariVoice());
    synth.addSound(new VariSound());
}

juce::AudioProcessorValueTreeState::ParameterLayout VariRackXTProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> p;
    p.push_back(std::make_unique<juce::AudioParameterFloat>("Volume", "Volume", -60.0f, 12.0f, -6.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("Formant", "Formant", 0.0f, 100.0f, 50.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("Detune", "Detune", 0.0f, 100.0f, 35.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("Cutoff", "Cutoff", juce::NormalisableRange<float>(40.0f, 18000.0f, 1.0f, 0.3f), 4200.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("Resonance", "Resonance", 0.7f, 8.0f, 1.8f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("Attack", "Attack", 1.0f, 2000.0f, 15.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("Decay", "Decay", 10.0f, 2000.0f, 240.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("Release", "Release", 10.0f, 4000.0f, 350.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>("Chorus", "Chorus", 0.0f, 100.0f, 45.0f));
    return { p.begin(), p.end() };
}

void VariRackXTProcessor::prepareToPlay(double sr, int samplesPerBlock)
{
    synth.setCurrentPlaybackSampleRate(sr);
    for (int i = 0; i < synth.getNumVoices(); ++i)
        if (auto* v = dynamic_cast<VariVoice*>(synth.getVoice(i))) v->prepare(sr);

    juce::dsp::ProcessSpec spec{ sr, (juce::uint32)samplesPerBlock, 2 };
    filter.prepare(spec);
    filter.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    chorus.prepare(spec);
    chorus.setRate(0.65f);
    chorus.setDepth(0.35f);
}

bool VariRackXTProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void VariRackXTProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    buffer.clear();
    float a = *apvts.getRawParameterValue("Attack");
    float d = *apvts.getRawParameterValue("Decay");
    float r = *apvts.getRawParameterValue("Release");
    float det = *apvts.getRawParameterValue("Detune");
    float fmt = *apvts.getRawParameterValue("Formant");

    for (int i = 0; i < synth.getNumVoices(); ++i)
        if (auto* v = dynamic_cast<VariVoice*>(synth.getVoice(i))) v->updateParams(a, d, r, det, fmt);

    synth.renderNextBlock(buffer, midi, 0, buffer.getNumSamples());

    filter.setCutoffFrequency(*apvts.getRawParameterValue("Cutoff"));
    filter.setResonance(*apvts.getRawParameterValue("Resonance"));
    chorus.setMix(*apvts.getRawParameterValue("Chorus") * 0.01f);

    juce::dsp::AudioBlock<float> block(buffer);
    juce::dsp::ProcessContextReplacing<float> ctx(block);
    filter.process(ctx);
    chorus.process(ctx);
    buffer.applyGain(juce::Decibels::decibelsToGain(apvts.getRawParameterValue("Volume")->load()));
}

void VariRackXTProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml()) copyXmlToBinary(*xml, destData);
}

void VariRackXTProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
        if (xml->hasTagName(apvts.state.getType())) apvts.replaceState(juce::ValueTree::fromXml(*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new VariRackXTProcessor(); }
