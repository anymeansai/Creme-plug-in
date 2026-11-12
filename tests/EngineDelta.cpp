// Delta: the output is only what the engine adds, without the dry signal, kept to the range.

#include "Measure.h"
#include "TestFramework.h"

namespace
{

using test::noise;

/** The largest difference between one sample and the next, from sample `from` onwards. */
double largestStep (const float* samples, int from, int numSamples)
{
    double largest = 0.0;

    for (int i = std::max (from, 1); i < numSamples; ++i)
        largest = std::max (largest, std::abs (static_cast<double> (samples[i]) - static_cast<double> (samples[i - 1])));

    return largest;
}

} // namespace

CREME_TEST (deltaIsWhatIsAddedInsideTheRange)
{
    // Delta plays what is added, kept to the range that is set. Inside the range it is the
    // difference between the output and the dry signal: the mix scales it, the output gain
    // applies to it, and the leveller works as it does without Delta. Outside the range,
    // where that difference is only the phase turn an equaliser leaves around its band and
    // not a lift, Delta is silent.
    struct Setting { float creme, lowHz, highHz, mix, outputDb; };

    const Setting settings[] = { { 1.0f, 6000.0f, 20000.0f, 1.0f, 0.0f },     // open top, full mix
                                 { 0.25f, 2000.0f, 6300.0f, 1.0f, 0.0f },     // closed band, small amount
                                 { 0.7f, 3000.0f, 6000.0f, 0.6f, -3.0f },     // closed band, partial mix, trimmed down
                                 { 0.4f, 8000.0f, 20000.0f, 0.35f, 6.0f } };  // partial mix, trimmed up

    const auto sampleRate = 48000.0;
    const auto numSamples = 24000;
    const auto input = noise (numSamples, 0.5);

    for (const auto& setting : settings)
    {
        for (const auto channels : { 1, 2 })
        {
            creme::EngineParams params;
            params.creme = setting.creme;
            params.lowHz = setting.lowHz;
            params.highHz = setting.highHz;
            params.mix = setting.mix;
            params.outputDb = setting.outputDb;

            juce::AudioBuffer<float> outputs[2];

            for (const auto delta : { false, true })
            {
                params.delta = delta;

                creme::Engine engine;
                engine.prepare (sampleRate, 512, channels);

                outputs[delta ? 1 : 0] = test::toBuffer (input, channels);
                test::processInBlocks (engine, outputs[delta ? 1 : 0], params, 512);
            }

            // The whole difference between the output and the dry signal, for comparison.
            const auto gain = static_cast<float> (test::dbToGain (static_cast<double> (setting.outputDb)));
            std::vector<float> difference (static_cast<size_t> (numSamples));

            for (int i = 0; i < numSamples; ++i)
                difference[static_cast<size_t> (i)] = outputs[0].getSample (channels - 1, i) - gain * input[static_cast<size_t> (i)];

            const auto* heard = outputs[1].getReadPointer (channels - 1);
            const auto openTop = setting.highHz >= 20000.0f;
            const auto insideFrom = 1.25 * setting.lowHz;
            const auto insideTo = openTop ? 18000.0 : 0.85 * setting.highHz;

            std::ostringstream where;
            where << "creme " << setting.creme << ", " << setting.lowHz << "-" << setting.highHz << " Hz, mix " << setting.mix
                  << ", " << setting.outputDb << " dB, " << channels << " channel(s)";

            const auto inside = test::bandPowerDb (heard, numSamples, sampleRate, insideFrom, insideTo);
            const auto insideWhole = test::bandPowerDb (difference.data(), numSamples, sampleRate, insideFrom, insideTo);
            CHECK_MSG (std::abs (inside - insideWhole) < 0.5,
                       where.str() << ": inside the range Delta is " << inside << " dB, the difference " << insideWhole << " dB");
            CHECK_MSG (inside > -70.0, where.str() << ": Delta is only " << inside << " dB inside the range");

            // Below the range: far under the level inside it, and far under the difference.
            const auto below = test::bandPowerDb (heard, numSamples, sampleRate, 100.0, 0.375 * setting.lowHz);
            const auto belowWhole = test::bandPowerDb (difference.data(), numSamples, sampleRate, 100.0, 0.375 * setting.lowHz);
            CHECK_MSG (below < inside - 30.0, where.str() << ": below the range Delta is " << below << " dB, inside " << inside << " dB");
            CHECK_MSG (below < belowWhole - 20.0, where.str() << ": below the range Delta is " << below << " dB, the difference " << belowWhole << " dB");

            // Above a closed band, the same.
            if (! openTop && 2.0 * setting.highHz < 20000.0)
            {
                const auto above = test::bandPowerDb (heard, numSamples, sampleRate, 2.0 * setting.highHz, 20000.0);
                const auto aboveWhole = test::bandPowerDb (difference.data(), numSamples, sampleRate, 2.0 * setting.highHz, 20000.0);
                CHECK_MSG (above < aboveWhole - 12.0, where.str() << ": above the range Delta is " << above << " dB, the difference " << aboveWhole << " dB");
            }
        }
    }
}

CREME_TEST (deltaIsSilentAtZero)
{
    // Nothing is added at Creme = 0, so Delta is digital silence: not a rounding residue.
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        for (const auto channels : { 1, 2 })
        {
            creme::EngineParams params;
            params.creme = 0.0f;
            params.outputDb = 6.0f;
            params.delta = true;

            creme::Engine engine;
            engine.prepare (sampleRate, 512, channels);

            auto buffer = test::toBuffer (noise (8192, 0.9), channels);
            test::processInBlocks (engine, buffer, params, 512);

            auto silent = true;

            for (int channel = 0; channel < channels; ++channel)
                for (int i = 0; i < buffer.getNumSamples(); ++i)
                    silent = silent && juce::exactlyEqual (buffer.getSample (channel, i), 0.0f);

            CHECK_MSG (silent, sampleRate << " Hz, " << channels << " channel(s): not exactly silent");
        }
    }
}

CREME_TEST (deltaToggleDoesNotClick)
{
    // A low sine is all but unaffected by the enhancement: with Delta off the output is that
    // sine, with Delta on only the trace the shelf adds that far down. Moving between the two,
    // slowly and then faster than the transition takes, never makes a step between samples
    // larger than the sine's own.
    creme::EngineParams params;
    params.creme = 1.0f;

    creme::Engine engine;
    engine.prepare (48000.0, 256, 2);
    engine.setParams (params);
    engine.reset();

    const auto input = test::sine (100.0, 0.5, 48000.0, 48000);
    auto buffer = test::toBuffer (input, 2);
    auto levelWithDeltaDb = -300.0;

    for (int start = 0, block = 0; start < buffer.getNumSamples(); start += 256, ++block)
    {
        // Roughly every 100 ms in the first half second, every 16 ms after that.
        params.delta = block < 94 ? (block / 20) % 2 == 1 : (block / 3) % 2 == 1;

        const auto length = std::min (256, buffer.getNumSamples() - start);
        juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, start, length);
        engine.setParams (params);
        engine.process (view);

        // The last block before Delta is switched off again: the transition has finished.
        if (block == 39 || block == 79)
            levelWithDeltaDb = std::max (levelWithDeltaDb, test::peakDb (view.getReadPointer (0), length));
    }

    // Skip the start, where the filters answer the sine switching on. The 0.1 % is for the
    // trace the shelf adds to the sine itself.
    const auto sineStep = largestStep (input.data(), 4800, buffer.getNumSamples());   // about 0.0065

    for (int channel = 0; channel < 2; ++channel)
        CHECK_LESS (largestStep (buffer.getReadPointer (channel), 4800, buffer.getNumSamples()), 1.001 * sineStep);

    // Delta really did take the sine (-6 dBFS) away each time.
    CHECK_LESS (levelWithDeltaDb, -36.0);
}

CREME_TEST (deltaOffLeavesNoTrace)
{
    // Delta only decides how much of the dry signal reaches the output. Once it has been
    // switched off again and the dry signal is back (well within 200 ms), the output is, bit
    // for bit, that of an engine on which Delta was never used.
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto blockSize = 256;
        const auto numSamples = blockSize * static_cast<int> (sampleRate / blockSize);   // about a second
        const auto offAt = blockSize * (numSamples / (2 * blockSize));
        const auto input = noise (numSamples, 0.5);

        creme::EngineParams params;
        params.creme = 0.8f;
        params.mix = 0.7f;
        params.outputDb = -2.0f;

        creme::Engine plainEngine, usedEngine;
        plainEngine.prepare (sampleRate, blockSize, 2);
        usedEngine.prepare (sampleRate, blockSize, 2);

        auto plain = test::toBuffer (input, 2);
        auto used = test::toBuffer (input, 2);

        for (int start = 0, block = 0; start < numSamples; start += blockSize, ++block)
        {
            // On for a quarter of a second, then switched with every block, then off for good.
            auto withDelta = params;
            withDelta.delta = start < offAt && (start < offAt / 2 || block % 2 == 0);

            juce::AudioBuffer<float> plainView (plain.getArrayOfWritePointers(), 2, start, blockSize);
            plainEngine.setParams (params);
            plainEngine.process (plainView);

            juce::AudioBuffer<float> usedView (used.getArrayOfWritePointers(), 2, start, blockSize);
            usedEngine.setParams (withDelta);
            usedEngine.process (usedView);
        }

        const auto differingSamples = [&] (int from, int to)
        {
            int count = 0;

            for (int channel = 0; channel < 2; ++channel)
                for (int i = from; i < to; ++i)
                    if (! juce::exactlyEqual (plain.getSample (channel, i), used.getSample (channel, i)))
                        ++count;

            return count;
        };

        const auto settled = offAt + static_cast<int> (0.2 * sampleRate);

        CHECK_MSG (differingSamples (settled, numSamples) == 0,
                   sampleRate << " Hz: " << differingSamples (settled, numSamples) << " samples still differ 200 ms after Delta was switched off");

        // While Delta was on, the two were nothing alike.
        CHECK_GREATER (differingSamples (offAt / 4, offAt / 2), (offAt / 4) * 2 * 9 / 10);
    }
}

CREME_TEST (bypassWinsOverDelta)
{
    creme::EngineParams params;
    params.creme = 1.0f;
    params.outputDb = 6.0f;
    params.delta = true;
    params.bypassed = true;

    const auto input = noise (24000, 0.25);

    /** Largest difference between the output and the input, in dBFS. */
    const auto residualDb = [&input] (const juce::AudioBuffer<float>& output, int from, int to)
    {
        double peak = 0.0;

        for (int channel = 0; channel < output.getNumChannels(); ++channel)
            for (int i = from; i < to; ++i)
                peak = std::max (peak, std::abs (static_cast<double> (output.getSample (channel, i))
                                                 - static_cast<double> (input[static_cast<size_t> (i)])));

        return test::gainToDb (peak);
    };

    /** How many samples of the output are not the input, bit for bit. */
    const auto samplesThatAreNotTheInput = [&input] (const juce::AudioBuffer<float>& output, int from, int to)
    {
        int count = 0;

        for (int channel = 0; channel < output.getNumChannels(); ++channel)
            for (int i = from; i < to; ++i)
                if (! juce::exactlyEqual (output.getSample (channel, i), input[static_cast<size_t> (i)]))
                    ++count;

        return count;
    };

    // Bypassed from the start with Delta on: the input comes back, not the added signal.
    {
        creme::Engine engine;
        engine.prepare (48000.0, 512, 2);

        auto buffer = test::toBuffer (input, 2);
        test::processInBlocks (engine, buffer, params, 512);

        CHECK (samplesThatAreNotTheInput (buffer, 0, buffer.getNumSamples()) == 0);
    }

    // Bypass switched in while Delta is on: the crossfade ends on the input, not on silence,
    // and switching Delta off while bypassed changes nothing.
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        creme::Engine engine;
        engine.prepare (sampleRate, 480, 2);

        auto buffer = test::toBuffer (input, 2);

        for (int start = 0; start < buffer.getNumSamples(); start += 480)
        {
            params.bypassed = start >= 4800;
            params.delta = start < 14400;

            juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, start, 480);
            engine.setParams (params);
            engine.process (view);
        }

        // Before the switch only the added signal is heard: nothing like the input.
        CHECK_GREATER (residualDb (buffer, 2400, 4800), -20.0);

        // The crossfade takes 15 ms; 20 ms after the switch the output is the input exactly.
        const auto faded = 4800 + static_cast<int> (0.02 * sampleRate);

        CHECK_MSG (samplesThatAreNotTheInput (buffer, faded, buffer.getNumSamples()) == 0,
                   sampleRate << " Hz: " << samplesThatAreNotTheInput (buffer, faded, buffer.getNumSamples())
                              << " samples are not the input after bypass was switched in, off by up to "
                              << residualDb (buffer, faded, buffer.getNumSamples()) << " dBFS");
    }
}
