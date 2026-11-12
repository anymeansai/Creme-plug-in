#pragma once

#include "Metering.h"
#include "dsp/CremeEngine.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>

namespace creme
{

class Processor final : public juce::AudioProcessor,
                        public MeterSource
{
public:
    Processor();
    ~Processor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;
    using juce::AudioProcessor::processBlockBypassed;

    juce::AudioParameterBool* getBypassParameter() const override { return bypassParam; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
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

    juce::AudioProcessorValueTreeState& getState() noexcept { return state; }

    // MeterSource: the engine measures only while at least one editor is showing the meter,
    // and there is a reading only while the host is running the plug-in.
    Metering getMetering() const noexcept override;
    void setMeteringWanted (bool wanted) noexcept override;

private:
    void render (juce::AudioBuffer<float>&, bool forceBypass) noexcept;

    juce::AudioProcessorValueTreeState state;

    std::atomic<float>* cremeValue    = nullptr;
    std::atomic<float>* lowFreqValue  = nullptr;
    std::atomic<float>* highFreqValue = nullptr;
    std::atomic<float>* mixValue      = nullptr;
    std::atomic<float>* outputValue   = nullptr;
    std::atomic<float>* smoothValue   = nullptr;
    std::atomic<float>* deltaValue    = nullptr;
    juce::AudioParameterBool* bypassParam = nullptr;

    Engine engine;
    int metersShown = 0;                            // editors that have asked for the meter; message thread only
    std::atomic<bool> meterShown { false };         // whether there are any, for the audio thread
    std::atomic<juce::uint32> lastRendered { 0 };   // the millisecond counter when audio last ran with the meter shown

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Processor)
};

} // namespace creme
