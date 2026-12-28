#include <juce_audio_utils/juce_audio_utils.h>
#include "dsp.h"

using APVTS = juce::AudioProcessorValueTreeState;

static APVTS::ParameterLayout makeLayout() {
    APVTS::ParameterLayout l;
    auto knob = [&](const char* id, const char* name, float lo, float hi, float def) {
        l.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{ id, 1 }, name, juce::NormalisableRange<float>(lo, hi, 0.01f), def));
    };
    knob("fan",      "Fan Amount",    0, 1, 0.8f);
    knob("fanSpeed", "Fan Speed Hz",  4, 60, 22);
    knob("fanAir",   "Fan Air Noise", 0, 1, 0.2f);
    knob("glitch",   "Glitch Chance", 0, 1, 0);
    l.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{ "division", 1 }, "Glitch Step",
        juce::StringArray{ "1/8", "1/16", "1/4" }, 1));
    knob("crush",    "Bit Crush",     0, 1, 0);
    knob("tape",     "Cassette",      0, 1, 0);
    l.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{ "stop", 1 }, "Tape Stop", false));
    knob("out",      "Output dB",   -24, 12, 0);
    return l;
}

class BroFXProcessor : public juce::AudioProcessor {
public:
    BroFXProcessor()
        : AudioProcessor(BusesProperties()
              .withInput("Input", juce::AudioChannelSet::stereo(), true)
              .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
          state(*this, nullptr, "BroFX", makeLayout()) {}

    void prepareToPlay(double sampleRate, int) override { fx.prepare(sampleRate); }
    void releaseResources() override {}

    bool isBusesLayoutSupported(const BusesLayout& b) const override {
        return b.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
            && b.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
    }

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        juce::ScopedNoDenormals noDenormals;
        auto v = [this](const char* id) { return state.getRawParameterValue(id)->load(); };
        Params p;
        p.fan = v("fan");       p.fanSpeed = v("fanSpeed"); p.fanAir = v("fanAir");
        p.glitch = v("glitch"); p.crush = v("crush");       p.division = (int) v("division");
        p.tape = v("tape");     p.stop = v("stop") > 0.5f;  p.outDb = v("out");

        double bpm = 120, ppq = -1;
        if (auto* head = getPlayHead())
            if (auto pos = head->getPosition()) {
                if (auto b = pos->getBpm()) bpm = *b;
                if (pos->getIsPlaying())
                    if (auto q = pos->getPpqPosition()) ppq = *q;
            }
        fx.process(buffer.getWritePointer(0), buffer.getWritePointer(1),
                   buffer.getNumSamples(), p, bpm, ppq);
    }

    juce::AudioProcessorEditor* createEditor() override {
        auto* e = new juce::GenericAudioProcessorEditor(*this);
        e->setSize(460, 320);
        return e;
    }
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "BroFX"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.1; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& dest) override {
        if (auto xml = state.copyState().createXml()) copyXmlToBinary(*xml, dest);
    }
    void setStateInformation(const void* data, int size) override {
        if (auto xml = getXmlFromBinary(data, size))
            state.replaceState(juce::ValueTree::fromXml(*xml));
    }

private:
    APVTS state;
    BroFX fx;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new BroFXProcessor(); }
