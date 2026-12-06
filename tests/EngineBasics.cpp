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

        // (The knob's law reaches 18 dB at 100 %: 11 dB before the top of the knob was made stronger. Measured 17.4 dB
        // here, at 16 kHz with the low edge at 6 kHz.)
        const auto lift = test::gainDbAt (params, sampleRate, 16000.0);
        CHECK_GREATER (lift, 15.0);
        CHECK_LESS (lift, 19.0);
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

            // Never more than the lift (11 dB) and some transient headroom above the input:
            // the square and the quiet passes peak at 0 dBFS or less, the overs at +24 dBFS.
            CHECK (allFinite (buffer));
            CHECK_LESS (test::peakDb (buffer.getReadPointer (0), 512), pass < 30 ? 15.0 : 39.0);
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

CREME_TEST (bypassBecomesExactMidStream)
{
    // Switched in while audio runs, bypass must end up as the input bit for bit, at every
    // sample rate and block size, and stay that way.
    for (const auto sampleRate : sampleRates)
    {
        for (const auto blockSize : { 512, 64, 441 })
        {
            auto params = defaults();
            params.creme = 1.0f;
            params.outputDb = 12.0f;

            creme::Engine engine;
            engine.prepare (sampleRate, 512, 2);

            const auto total = static_cast<int> (sampleRate);
            const auto switchAt = (total / 4 / blockSize) * blockSize;
            const auto input = noise (total, 0.25);
            auto buffer = test::toBuffer (input, 2);

            for (int start = 0; start < total; start += blockSize)
            {
                params.bypassed = start >= switchAt;
                juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, start, std::min (blockSize, total - start));
                engine.setParams (params);
                engine.process (view);
            }

            // The fade lasts 15 ms; allow 20.
            int different = 0;

            for (int i = switchAt + static_cast<int> (0.02 * sampleRate); i < total; ++i)
                if (! juce::exactlyEqual (buffer.getSample (0, i), input[static_cast<size_t> (i)])
                    || ! juce::exactlyEqual (buffer.getSample (1, i), input[static_cast<size_t> (i)]))
                    ++different;

            CHECK_MSG (different == 0, sampleRate << " Hz, blocks of " << blockSize << ": " << different
                                                  << " samples differ from the input while bypassed");
        }
    }
}

CREME_TEST (channelsAreSeparateButCrushedTogether)
{
    auto params = defaults();
    params.creme = 1.0f;

    const auto prepareAndRun = [&] (juce::AudioBuffer<float>& buffer)
    {
        creme::Engine engine;
        engine.prepare (48000.0, 512, buffer.getNumChannels());
        test::processInBlocks (engine, buffer, params, 512);
    };

    // 1. The same signal on both sides is exactly what a mono engine makes of it.
    {
        const auto signal = noise (9600, 0.2, 3);
        auto stereo = test::toStereo (signal, signal);
        auto mono = test::toBuffer (signal, 1);
        prepareAndRun (stereo);
        prepareAndRun (mono);
        CHECK_LESS (test::largestDifference (stereo, 0, mono, 0), 1.0e-6);
        CHECK_LESS (test::largestDifference (stereo, 1, mono, 0), 1.0e-6);
    }

    // 2. A loud left and a silent right: the right stays silent (the link moves gains, it never
    //    moves a signal across).
    const auto loud = noise (9600, 0.9, 5);
    const std::vector<float> silent (9600, 0.0f);
    auto leftOnly = test::toStereo (loud, silent);
    prepareAndRun (leftOnly);
    CHECK_LESS (test::peakDb (leftOnly.getReadPointer (1), 9600), -199.0);   // exact zeros read as -200

    // 3. The crush listens to both sides alike: the same bursts on the right only are treated exactly
    //    as they were on the left only.
    std::vector<float> bursts (19200, 0.0f);
    {
        const auto source = noise (19200, 0.9, 7);

        for (int i = 0; i < 19200; ++i)
            if (i % 4800 >= 2400 && i % 4800 < 2400 + 480)
                bursts[static_cast<size_t> (i)] = source[static_cast<size_t> (i)];
    }

    const std::vector<float> quiet (bursts.size(), 0.0f);
    auto burstsLeft = test::toStereo (bursts, quiet), burstsRight = test::toStereo (quiet, bursts);
    prepareAndRun (burstsLeft);
    prepareAndRun (burstsRight);
    CHECK_LESS (test::largestDifference (burstsLeft, 0, burstsRight, 1), 1.0e-9);

    // 4. And it is one gain for both sides: a burst on the left crushes what is added on the right too,
    //    which a mono engine on the right alone would not do.
    {
        const auto steady = noise (19200, 0.05, 6);

        auto both = test::toStereo (bursts, steady);
        auto rightAlone = test::toBuffer (steady, 1);
        prepareAndRun (both);
        prepareAndRun (rightAlone);
        CHECK_GREATER (test::largestDifference (both, 1, rightAlone, 0, 2400), 1.0e-4);
        double before = 0.0;   // before the first burst, the same

        for (int i = 0; i < 2400; ++i)
            before = std::max (before, std::abs (static_cast<double> (both.getSample (1, i)) - static_cast<double> (rightAlone.getSample (0, i))));

        CHECK_LESS (before, 1.0e-6);
    }
}

CREME_TEST (resetGivesAFreshEngine)
{
    auto first = defaults();
    first.creme = 1.0f;
    first.lowHz = 2000.0f;
    first.highHz = 9000.0f;
    first.outputDb = 6.0f;

    auto second = defaults();
    second.creme = 0.6f;
    second.mix = 0.5f;

    const auto input = noise (9600, 0.9, 9);

    // A used engine after reset() behaves exactly like a new one: no leftover filter or
    // crush state, and the new settings apply from the first sample without a glide.
    {
        creme::Engine used;
        used.prepare (48000.0, 512, 2);
        auto warmUp = test::toBuffer (noise (9600, 0.9), 2);
        test::processInBlocks (used, warmUp, first, 512);
        used.reset();

        creme::Engine fresh;
        fresh.prepare (48000.0, 512, 2);

        auto a = test::toBuffer (input, 2), b = test::toBuffer (input, 2);
        test::processInBlocks (used, a, second, 512);
        test::processInBlocks (fresh, b, second, 512);
        CHECK_LESS (test::largestDifference (a, 0, b, 0), 1.0e-12);
    }

    // The same after prepare() with another sample rate and channel count.
    {
        creme::Engine used;
        used.prepare (48000.0, 512, 2);
        auto warmUp = test::toBuffer (noise (9600, 0.9), 2);
        test::processInBlocks (used, warmUp, first, 512);
        used.prepare (96000.0, 256, 1);

        creme::Engine fresh;
        fresh.prepare (96000.0, 256, 1);

        auto a = test::toBuffer (input, 1), b = test::toBuffer (input, 1);
        test::processInBlocks (used, a, second, 256);
        test::processInBlocks (fresh, b, second, 256);
        CHECK_LESS (test::largestDifference (a, 0, b, 0), 1.0e-12);
    }
}
