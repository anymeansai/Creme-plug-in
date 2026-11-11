#include "CremeEngine.h"

// Placeholder: passes audio through with output gain only. Replaced by the real chain.

namespace creme
{

struct Engine::Impl
{
    EngineParams params;
    juce::SmoothedValue<float> gain { 1.0f };
};

Engine::Engine() : impl (std::make_unique<Impl>()) {}
Engine::~Engine() = default;

void Engine::prepare (double sampleRate, int, int)
{
    impl->gain.reset (sampleRate, 0.02);
    reset();
}

void Engine::reset() noexcept
{
    impl->gain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (impl->params.outputDb));
}

void Engine::setParams (const EngineParams& newParams) noexcept
{
    impl->params = newParams;
    impl->gain.setTargetValue (newParams.bypassed ? 1.0f : juce::Decibels::decibelsToGain (newParams.outputDb));
}

void Engine::process (juce::AudioBuffer<float>& buffer) noexcept
{
    impl->gain.applyGain (buffer, buffer.getNumSamples());
}

int Engine::getLatencySamples() const noexcept { return 0; }

} // namespace creme
