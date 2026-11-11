// Properties every version of the engine must have, whatever the processing inside.

#include "Measure.h"
#include "TestFramework.h"

#include <limits>

namespace
{

creme::EngineParams defaults()
{
    return {};
}

using test::noise;
using test::allFinite;

/** Residual in dBFS between the output and the input delayed by the engine's latency. */
double residualAgainstDelayedInputDb (const juce::AudioBuffer<float>& output, const std::vector<float>& input,
                                      int latency, int skip)
{
    double peak = 0.0;

    for (int i = std::max (skip, latency); i < output.getNumSamples(); ++i)
        peak = std::max (peak, std::abs (static_cast<double> (output.getSample (0, i))
                                         - static_cast<double> (input[static_cast<size_t> (i - latency)])));

    return test::gainToDb (peak);
}

const double sampleRates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 };

} // namespace

CREME_TEST (latencyIsConstantAndSmall)
{
    for (const auto sampleRate : sampleRates)
    {
        creme::Engine engine;
        engine.prepare (sampleRate, 512, 2);
        const auto latency = engine.getLatencySamples();

        CHECK (latency >= 0);
        CHECK_LESS (latency, 0.004 * sampleRate);   // under 4 ms

        // Changing parameters must never change the reported latency.
        auto params = defaults();
        params.creme = 1.0f;
        params.lowHz = 1000.0f;
        params.highHz = 2000.0f;
        engine.setParams (params);

        juce::AudioBuffer<float> buffer (2, 512);
        buffer.clear();
        engine.process (buffer);

        CHECK (engine.getLatencySamples() == latency);
    }
}

CREME_TEST (zeroAmountIsTransparent)
{
    for (const auto sampleRate : sampleRates)
    {
        auto params = defaults();
        params.creme = 0.0f;

        creme::Engine engine;
        engine.prepare (sampleRate, 512, 2);
        engine.setParams (params);
        engine.reset();

        const auto input = noise (static_cast<int> (sampleRate), 0.5);
        auto buffer = test::toBuffer (input, 2);
        test::processInBlocks (engine, buffer, params, 512);

        CHECK (allFinite (buffer));
        CHECK_LESS (residualAgainstDelayedInputDb (buffer, input, engine.getLatencySamples(),
                                                   static_cast<int> (0.1 * sampleRate)),
                    -100.0);
    }
}

CREME_TEST (zeroMixIsTransparent)
{
    auto params = defaults();
    params.creme = 1.0f;
    params.mix = 0.0f;

    creme::Engine engine;
    engine.prepare (48000.0, 512, 2);
    engine.setParams (params);
    engine.reset();

    const auto input = noise (48000, 0.5);
    auto buffer = test::toBuffer (input, 2);
    test::processInBlocks (engine, buffer, params, 512);

    CHECK_LESS (residualAgainstDelayedInputDb (buffer, input, engine.getLatencySamples(), 4800), -100.0);
}

CREME_TEST (bypassPassesDelayedInput)
{
    auto params = defaults();
    params.creme = 1.0f;
    params.outputDb = 6.0f;   // bypass must ignore the output trim too
    params.bypassed = true;

    creme::Engine engine;
    engine.prepare (48000.0, 512, 2);
    engine.setParams (params);
    engine.reset();

    const auto input = noise (48000, 0.5);
    auto buffer = test::toBuffer (input, 2);
    test::processInBlocks (engine, buffer, params, 512);

    CHECK_LESS (residualAgainstDelayedInputDb (buffer, input, engine.getLatencySamples(), 4800), -100.0);
}

CREME_TEST (bypassToggleDoesNotClick)
{
    // A low sine is unaffected by the enhancement, so toggling bypass on it
    // must leave nothing but the sine: any click shows up as a jump.
    auto params = defaults();
    params.creme = 1.0f;

    creme::Engine engine;
    engine.prepare (48000.0, 256, 2);
    engine.setParams (params);
    engine.reset();

    const auto input = test::sine (100.0, 0.5, 48000.0, 48000);
    auto buffer = test::toBuffer (input, 2);

    for (int start = 0, block = 0; start < buffer.getNumSamples(); start += 256, ++block)
    {
        params.bypassed = (block / 20) % 2 == 1;   // toggle roughly every 100 ms
        juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, start, 256 <= buffer.getNumSamples() - start ? 256 : buffer.getNumSamples() - start);
        engine.setParams (params);
        engine.process (view);
    }

    // The largest step of a 100 Hz sine at 0.5 peak is about 0.0065 per sample.
    double largestStep = 0.0;

    for (int i = 4800; i < buffer.getNumSamples(); ++i)
        largestStep = std::max (largestStep, std::abs (static_cast<double> (buffer.getSample (0, i))
                                                       - static_cast<double> (buffer.getSample (0, i - 1))));

    CHECK_LESS (largestStep, 0.010);
}

CREME_TEST (outputTrimIsExact)
{
    for (const auto trim : { -24.0f, -6.0f, 6.0f, 12.0f })
    {
        auto params = defaults();
        params.creme = 0.0f;
        params.outputDb = trim;

        CHECK_NEAR (test::gainDbAt (params, 48000.0, 1000.0), trim, 0.02);
    }
}

CREME_TEST (lowFrequenciesAreUntouched)
{
    // Whatever the engine does on top, the bass and low mids stay where they are.
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        auto params = defaults();
        params.creme = 1.0f;

        for (const auto frequency : { 50.0, 200.0, 800.0 })
            CHECK_NEAR (test::gainDbAt (params, sampleRate, frequency), 0.0, 0.5);
    }
}

CREME_TEST (maximumAmountLiftsTheTop)
{
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        auto params = defaults();
        params.creme = 1.0f;

        const auto lift = test::gainDbAt (params, sampleRate, 16000.0);
        CHECK_GREATER (lift, 6.0);
        CHECK_LESS (lift, 15.0);
    }
}

CREME_TEST (monoAndStereoMatch)
{
    auto params = defaults();
    params.creme = 0.8f;

    const auto input = noise (24000, 0.25);

    creme::Engine mono, stereo;
    mono.prepare (48000.0, 512, 1);
    stereo.prepare (48000.0, 512, 2);

    auto monoBuffer = test::toBuffer (input, 1);
    auto stereoBuffer = test::toBuffer (input, 2);
    test::processInBlocks (mono, monoBuffer, params, 512);
    test::processInBlocks (stereo, stereoBuffer, params, 512);

    double difference = 0.0;

    for (int i = 0; i < 24000; ++i)
    {
        difference = std::max (difference, std::abs (static_cast<double> (monoBuffer.getSample (0, i))
                                                     - static_cast<double> (stereoBuffer.getSample (0, i))));
        difference = std::max (difference, std::abs (static_cast<double> (stereoBuffer.getSample (0, i))
                                                     - static_cast<double> (stereoBuffer.getSample (1, i))));
    }

    CHECK_LESS (test::gainToDb (difference), -100.0);
}

CREME_TEST (blockSizeDoesNotChangeTheSound)
{
    auto params = defaults();
    params.creme = 0.7f;
    params.lowHz = 4000.0f;
    params.highHz = 12000.0f;

    const auto input = noise (24000, 0.25);
    juce::AudioBuffer<float> reference;

    for (const auto blockSize : { 512, 1, 7, 64, 333 })
    {
        creme::Engine engine;
        engine.prepare (48000.0, 512, 2);
        engine.setParams (params);
        engine.reset();

        auto buffer = test::toBuffer (input, 2);
        test::processInBlocks (engine, buffer, params, blockSize);

        if (reference.getNumSamples() == 0)
        {
            reference = buffer;
            continue;
        }

        double difference = 0.0;

        for (int i = 0; i < buffer.getNumSamples(); ++i)
            difference = std::max (difference, std::abs (static_cast<double> (buffer.getSample (0, i))
                                                         - static_cast<double> (reference.getSample (0, i))));

        CHECK_LESS (test::gainToDb (difference), -90.0);
    }
}

CREME_TEST (survivesHostileInput)
{
    for (const auto sampleRate : { 44100.0, 192000.0 })
    {
        creme::Engine engine;
        engine.prepare (sampleRate, 512, 2);

        auto params = defaults();
        params.creme = 1.0f;

        juce::AudioBuffer<float> buffer (2, 512);

        // Full-scale square at Nyquist/2, then silence, then denormals, then +24 dB overs.
        for (int pass = 0; pass < 40; ++pass)
        {
            for (int i = 0; i < 512; ++i)
            {
                float sample = 0.0f;

                if (pass < 10)       sample = (i / 2) % 2 == 0 ? 1.0f : -1.0f;
                else if (pass < 20)  sample = 0.0f;
                else if (pass < 30)  sample = std::numeric_limits<float>::denorm_min() * static_cast<float> (i % 7);
                else                 sample = (i % 3 == 0 ? 16.0f : -16.0f);

                buffer.setSample (0, i, sample);
                buffer.setSample (1, i, -sample);
            }

            // Wild parameter jumps every block.
            params.lowHz  = pass % 2 == 0 ? 1000.0f : 16000.0f;
            params.highHz = pass % 3 == 0 ? 2000.0f : 20000.0f;
            params.creme  = pass % 2 == 0 ? 1.0f : 0.0f;
            params.mix    = pass % 5 == 0 ? 0.3f : 1.0f;

            engine.setParams (params);
            engine.process (buffer);

            CHECK (allFinite (buffer));
            CHECK_LESS (test::peakDb (buffer.getReadPointer (0), 512), 60.0);
        }

        // After the abuse, silence in must decay to silence out.
        for (int pass = 0; pass < 200; ++pass)
        {
            buffer.clear();
            engine.setParams (params);
            engine.process (buffer);
        }

        CHECK_LESS (test::peakDb (buffer.getReadPointer (0), 512), -120.0);
    }
}

CREME_TEST (resetClearsState)
{
    auto params = defaults();
    params.creme = 1.0f;

    creme::Engine engine;
    engine.prepare (48000.0, 512, 2);

    auto loud = test::toBuffer (noise (4800, 0.9), 2);
    test::processInBlocks (engine, loud, params, 512);

    engine.reset();

    juce::AudioBuffer<float> silence (2, 512);
    silence.clear();
    engine.setParams (params);
    engine.process (silence);

    CHECK_LESS (test::peakDb (silence.getReadPointer (0), 512), -140.0);
}

CREME_TEST (zeroLengthBlockIsHarmless)
{
    creme::Engine engine;
    engine.prepare (48000.0, 512, 2);

    juce::AudioBuffer<float> empty (2, 0);
    engine.setParams (defaults());
    engine.process (empty);

    CHECK (true);
}
