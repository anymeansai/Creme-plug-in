#pragma once

#include "../Metering.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <memory>

namespace creme
{

/** Everything the engine needs to know for one block, in plain units. */
struct EngineParams
{
    float creme    = 0.4f;      // main amount, 0..1
    float lowHz    = 6000.0f;   // lower edge of the enhanced band
    float highHz   = 20000.0f;  // upper edge; at or above 20 kHz the top is open
    float mix      = 1.0f;      // dry/wet, 0..1
    float outputDb = 0.0f;      // output trim
    bool  smooth   = false;     // keep the lift from taking the top past a pink balance, and off what is harsh
    bool  delta    = false;     // output only what is added, without the dry signal, kept to the range
    bool  bypassed = false;     // click-free, latency-compensated bypass; wins over delta
};

/** The Crème signal chain. No UI and no parameter objects: plain numbers in, audio out.

    Threading: prepare() and reset() are called while audio is stopped;
    setParams() and process() are called from the audio thread and never
    allocate, lock or block. setMeteringEnabled() and getMetering() may be
    called from any thread at any time.
*/
class Engine
{
public:
    Engine();
    ~Engine();

    /** Allocates everything for the given configuration. Call before process(). */
    void prepare (double sampleRate, int maxBlockSize, int numChannels);

    /** Clears all filter and detector state. The parameters then take effect at once,
        without smoothing: the current ones now, and those of the next setParams() call. */
    void reset() noexcept;

    /** Sets the targets for the next block. Changes are smoothed internally, except for
        the first call after prepare() or reset(). */
    void setParams (const EngineParams& newParams) noexcept;

    /** Processes the buffer in place. Handles 1 or 2 channels and any block
        size from 0 up to the prepared maximum. */
    void process (juce::AudioBuffer<float>& buffer) noexcept;

    /** Constant latency in samples at the prepared sample rate. The design has none. */
    int getLatencySamples() const noexcept;

    /** The cream stage (density and sheen) is part of the chain unless this turns it off.
        Off, the engine is exactly what it was before the stage, for comparisons in the tests;
        the plug-in never turns it off. Takes effect at the next prepare() or reset(). */
    void setCreamStage (bool enabled) noexcept;

    /** Turns the measurement behind getMetering() on or off. Any thread (an atomic flag);
        it takes effect within one control period of process(). While it is off the
        measurement costs nothing, and on or off it never changes the audio. */
    void setMeteringEnabled (bool enabled) noexcept;

    /** How the lifted range of the output sits against a pink-noise balance, and how much less
        Smooth lets Creme add there. Any thread, lock-free: the values are written by the audio
        thread about 1500 times a second. */
    Metering getMetering() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Engine)
};

} // namespace creme
