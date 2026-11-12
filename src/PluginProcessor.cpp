#include "PluginProcessor.h"

#include "Parameters.h"
#include "ui/Editor.h"

#include <cmath>

namespace creme
{
namespace
{
    const juce::Identifier stateType { "CremeState" };
    constexpr const char* stateVersionAttribute = "stateVersion";
    constexpr int stateVersion = 1;
}

Processor::Processor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      state (*this, nullptr, stateType, params::createLayout())
{
    cremeValue    = state.getRawParameterValue (params::id::creme);
    lowFreqValue  = state.getRawParameterValue (params::id::lowFreq);
    highFreqValue = state.getRawParameterValue (params::id::highFreq);
    mixValue      = state.getRawParameterValue (params::id::mix);
    outputValue   = state.getRawParameterValue (params::id::output);
    smoothValue   = state.getRawParameterValue (params::id::smooth);
    deltaValue    = state.getRawParameterValue (params::id::delta);
    bypassParam   = dynamic_cast<juce::AudioParameterBool*> (state.getParameter (params::id::bypass));

    jassert (cremeValue != nullptr && lowFreqValue != nullptr && highFreqValue != nullptr
             && mixValue != nullptr && outputValue != nullptr && smoothValue != nullptr && deltaValue != nullptr
             && bypassParam != nullptr);
}

Processor::~Processor() = default;

bool Processor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& in  = layouts.getMainInputChannelSet();
    const auto& out = layouts.getMainOutputChannelSet();

    return in == out && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

void Processor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    engine.prepare (sampleRate, samplesPerBlock, juce::jmax (1, getTotalNumOutputChannels()));
    setLatencySamples (engine.getLatencySamples());
}

void Processor::releaseResources() {}

void Processor::reset()
{
    engine.reset();
}

void Processor::render (juce::AudioBuffer<float>& buffer, bool forceBypass) noexcept
{
    juce::ScopedNoDenormals noDenormals;

    for (auto channel = getTotalNumInputChannels(); channel < getTotalNumOutputChannels(); ++channel)
        buffer.clear (channel, 0, buffer.getNumSamples());

    const auto range = params::constrainRange (lowFreqValue->load (std::memory_order_relaxed),
                                               highFreqValue->load (std::memory_order_relaxed));

    EngineParams p;
    p.creme    = cremeValue->load (std::memory_order_relaxed) / params::cremeMax;
    p.lowHz    = range.lowHz;
    p.highHz   = range.highHz;
    p.mix      = mixValue->load (std::memory_order_relaxed) / params::mixMax;
    p.outputDb = outputValue->load (std::memory_order_relaxed);
    p.smooth   = smoothValue->load (std::memory_order_relaxed) >= 0.5f;
    p.delta    = deltaValue->load (std::memory_order_relaxed) >= 0.5f;
    p.bypassed = forceBypass || bypassParam->get();

    engine.setParams (p);
    engine.process (buffer);
}

void Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    render (buffer, false);
}

void Processor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    // Keeps the dry signal aligned with the reported latency and the engine's state warm.
    render (buffer, true);
}

juce::AudioProcessorEditor* Processor::createEditor()
{
    return new Editor (*this, state);
}

void Processor::getStateInformation (juce::MemoryBlock& destData)
{
    if (const auto xml = state.copyState().createXml())
    {
        xml->setAttribute (stateVersionAttribute, stateVersion);
        copyXmlToBinary (*xml, destData);
    }
}

void Processor::setStateInformation (const void* data, int sizeInBytes)
{
    if (const auto xml = getXmlFromBinary (data, sizeInBytes))
    {
        if (! xml->hasTagName (state.state.getType()))
            return;

        // A damaged state must not plant a NaN in a parameter, where it would be shown to
        // the host and saved again. A parameter without a value loads at its default.
        for (auto* child : xml->getChildIterator())
            if (child->hasAttribute ("value") && ! std::isfinite (child->getDoubleAttribute ("value")))
                child->removeAttribute ("value");

        // A state saved before a parameter existed does not mention it, and a parameter that
        // is not mentioned would stay wherever it happens to be. Give it an entry without a
        // value, so that it loads at its default as well.
        for (auto* parameter : getParameters())
            if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*> (parameter))
                if (xml->getChildByAttribute ("id", withId->paramID) == nullptr)
                    xml->createNewChildElement ("PARAM")->setAttribute ("id", withId->paramID);

        state.replaceState (juce::ValueTree::fromXml (*xml));
    }
}

} // namespace creme

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new creme::Processor();
}
