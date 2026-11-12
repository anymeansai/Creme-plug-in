// The engine against the reference implementation (reference/creme_reference.py), and
// the properties that follow from this particular design.
//
// tests/data/golden.json is written by reference/make_golden.py.

#include "Measure.h"
#include "TestFramework.h"

#include <limits>

namespace
{

using test::allFinite;
using test::noise;

juce::var loadGolden()
{
    const juce::File file (juce::String (CREME_TEST_DATA_DIR) + "/golden.json");
    return juce::JSON::parse (file);
}

creme::EngineParams paramsFrom (const juce::var& v)
{
    creme::EngineParams p;
    p.creme    = static_cast<float> (static_cast<double> (v["creme"]));
    p.lowHz    = static_cast<float> (static_cast<double> (v["lowHz"]));
    p.highHz   = static_cast<float> (static_cast<double> (v["highHz"]));
    p.mix      = v.hasProperty ("mix") ? static_cast<float> (static_cast<double> (v["mix"])) : 1.0f;
    p.outputDb = v.hasProperty ("outputDb") ? static_cast<float> (static_cast<double> (v["outputDb"])) : 0.0f;
    p.smooth   = v.hasProperty ("smooth") && static_cast<bool> (v["smooth"]);
    p.delta    = v.hasProperty ("delta") && static_cast<bool> (v["delta"]);
    p.bypassed = v.hasProperty ("bypass") && static_cast<bool> (v["bypass"]);
    return p;
}

std::string describe (const juce::var& c)
{
    std::ostringstream s;
    s << static_cast<double> (c["sampleRate"]) << " Hz, creme " << static_cast<double> (c["creme"])
      << ", " << static_cast<double> (c["lowHz"]) << "-" << static_cast<double> (c["highHz"]) << " Hz";
    return s.str();
}

/** Peak of the output in dBFS after the engine has been fed silence for a while. */
double tailDb (creme::Engine& engine, const creme::EngineParams& params, double sampleRate, double seconds)
{
    juce::AudioBuffer<float> silence (2, 512);
    const auto blocks = static_cast<int> (seconds * sampleRate / 512.0) + 1;

    for (int i = 0; i < blocks; ++i)
    {
        silence.clear();
        engine.setParams (params);
        engine.process (silence);
    }

    return test::peakDb (silence.getReadPointer (0), 512);
}

} // namespace

CREME_TEST (latencyIsZero)
{
    for (const auto sampleRate : { 44100.0, 96000.0, 192000.0 })
    {
        creme::Engine engine;
        engine.prepare (sampleRate, 512, 2);
        CHECK (engine.getLatencySamples() == 0);
    }
}

CREME_TEST (responseMatchesTheReference)
{
    // The lift itself, measured with sines on the engine before the cream stage: the stage
    // judges every band against the body of the signal, so a lone sine is not the curve with it
    // (curveOnPinkMatchesTheReference measures the engine as it is, with a pink probe).
    const auto golden = loadGolden();
    const auto* cases = golden["response"].getArray();
    CHECK_MSG (cases != nullptr && cases->size() > 0, "tests/data/golden.json is missing or empty");

    if (cases == nullptr)
        return;

    for (const auto& c : *cases)
    {
        const auto sampleRate = static_cast<double> (c["sampleRate"]);
        const auto params = paramsFrom (c);
        const auto& frequencies = *c["frequencies"].getArray();
        const auto& digital = *c["digitalDb"].getArray();
        const auto& analog = *c["analogDb"].getArray();

        for (int i = 0; i < frequencies.size(); ++i)
        {
            const auto frequency = static_cast<double> (frequencies[i]);

            // Small signal, well under the leveller's knee.
            const auto measured = test::gainDbAt (params, sampleRate, frequency, -60.0, 2, 512, false);

            // The reference's own digital response: the implementation must be the same filter.
            CHECK_MSG (std::abs (measured - static_cast<double> (digital[i])) < 0.03,
                       describe (c) << " at " << frequency << " Hz: " << measured << " dB, reference "
                                    << static_cast<double> (digital[i]) << " dB");

            // The analog curve: the same at every sample rate, right up the top octave.
            CHECK_MSG (std::abs (measured - static_cast<double> (analog[i])) < 0.25,
                       describe (c) << " at " << frequency << " Hz: " << measured << " dB, analog "
                                    << static_cast<double> (analog[i]) << " dB");
        }
    }
}

CREME_TEST (curveOnPinkMatchesTheReference)
{
    // The engine as it is, cream stage and all, with a pink-balanced probe at -40 dBFS: the
    // curve a pink balance gets is the lift's own (the stage's density reads 0 dB on every
    // comparison there), within 0.15 dB of the reference's digital response and 0.3 dB of the
    // analog one, at every sample rate and frequency in the golden data (K2 allows 0.3 dB to
    // 18 kHz). The phase is the same as before the stage: no latency, no look-ahead.
    const auto golden = loadGolden();
    const auto* cases = golden["response"].getArray();
    CHECK_MSG (cases != nullptr && cases->size() > 0, "tests/data/golden.json is missing or empty");

    if (cases == nullptr)
        return;

    double worstDigital = 0.0, worstPhase = 0.0;

    for (const auto& c : *cases)
    {
        const auto sampleRate = static_cast<double> (c["sampleRate"]);
        const auto params = paramsFrom (c);
        const auto& digital = *c["digitalDb"].getArray();
        const auto& analog = *c["analogDb"].getArray();
        std::vector<double> frequencies;

        for (const auto& f : *c["frequencies"].getArray())
            frequencies.push_back (static_cast<double> (f));

        const auto withStage = test::probeResponse (params, sampleRate, frequencies, -40.0, true);
        const auto before = test::probeResponse (params, sampleRate, frequencies, -40.0, false);

        for (size_t i = 0; i < frequencies.size(); ++i)
        {
            const auto measured = test::gainToDb (std::abs (withStage[i]));
            const auto expected = static_cast<double> (digital[static_cast<int> (i)]);
            const auto phase = std::abs (std::arg (withStage[i] / before[i])) * 180.0 / test::pi;
            worstDigital = std::max (worstDigital, std::abs (measured - expected));
            worstPhase = std::max (worstPhase, phase);

            CHECK_MSG (std::abs (measured - expected) < 0.15,
                       describe (c) << " at " << frequencies[i] << " Hz on pink: " << measured << " dB, reference " << expected << " dB");
            CHECK_MSG (std::abs (measured - static_cast<double> (analog[static_cast<int> (i)])) < 0.3,
                       describe (c) << " at " << frequencies[i] << " Hz on pink: " << measured << " dB, analog "
                                    << static_cast<double> (analog[static_cast<int> (i)]) << " dB");
            CHECK_MSG (phase < 1.0, describe (c) << " at " << frequencies[i] << " Hz: the phase moved by " << phase << " degrees");
        }
    }

    CHECK_LESS (worstDigital, 0.15);
    CHECK_LESS (worstPhase, 1.0);
}

CREME_TEST (waveformMatchesTheReference)
{
    const auto golden = loadGolden();
    const auto* cases = golden["waveform"].getArray();
    CHECK_MSG (cases != nullptr && cases->size() > 0, "tests/data/golden.json is missing or empty");

    if (cases == nullptr)
        return;

    for (const auto& c : *cases)
    {
        const auto sampleRate = static_cast<double> (c["sampleRate"]);
        const auto channels = static_cast<int> (c["channels"]);
        const auto numSamples = static_cast<int> (c["numSamples"]);
        const auto switchAt = static_cast<int> (c["switchAt"]);
        const auto start = static_cast<int> (c["start"]);
        const auto stride = static_cast<int> (c["stride"]);
        const auto first = paramsFrom (c["first"]);
        const auto second = switchAt >= 0 ? paramsFrom (c["second"]) : first;
        const auto& expected = *c["samples"].getArray();
        const auto name = c["name"].toString().toStdString();

        // The reference changes parameters on a sample; the block size here divides switchAt.
        // Cases marked "cream": false are the engine as it was before the cream stage.
        const auto withCream = ! (c.hasProperty ("cream") && ! static_cast<bool> (c["cream"]));

        for (const auto blockSize : { 64, 480 })
        {
            creme::Engine engine;
            engine.setCreamStage (withCream);
            engine.prepare (sampleRate, 512, channels);
            engine.setParams (first);
            engine.reset();

            auto input = noise (numSamples, static_cast<double> (c["noiseAmplitude"]));

            if (c.hasProperty ("toneHz"))   // a narrow component sticking out of the noise, for Smooth to find
            {
                const auto tone = test::sine (static_cast<double> (c["toneHz"]), static_cast<double> (c["toneAmplitude"]),
                                              sampleRate, numSamples);

                for (size_t i = 0; i < input.size(); ++i)
                    input[i] += tone[i];
            }

            auto buffer = test::toBuffer (input, channels);

            for (int position = 0; position < numSamples; position += blockSize)
            {
                const auto length = std::min (blockSize, numSamples - position);
                juce::AudioBuffer<float> block (buffer.getArrayOfWritePointers(), channels, position, length);
                engine.setParams (switchAt >= 0 && position >= switchAt ? second : first);
                engine.process (block);
            }

            double worst = 0.0;
            int count = 0;

            for (int i = start; i < numSamples; i += stride, ++count)
                worst = std::max (worst, std::abs (static_cast<double> (buffer.getSample (0, i))
                                                   - static_cast<double> (expected[count])));

            CHECK_MSG (count == expected.size(), name << ": expected " << expected.size() << " samples, compared " << count);
            CHECK_MSG (worst < 1.0e-4, name << " (blocks of " << blockSize << "): differs from the reference by " << worst);
        }
    }
}

CREME_TEST (amountIsEvenInDecibels)
{
    // The plateau lift is 11 dB x Creme: each quarter turn adds the same number of dB. With
    // the cream stage, for a pink balance: the curve of the knob itself.
    for (const auto amount : { 0.25f, 0.5f, 0.75f, 1.0f })
    {
        creme::EngineParams params;
        params.creme = amount;
        params.lowHz = 3000.0f;

        CHECK_NEAR (test::pinkResponseDb (params, 96000.0, { 20000.0 }, -60.0)[0], 11.0 * amount, 0.25);
        CHECK_NEAR (test::gainDbAt (params, 96000.0, 20000.0, -60.0, 2, 512, false), 11.0 * amount, 0.25);
    }
}

CREME_TEST (edgesAreTheHalfLiftPoints)
{
    // Open top: half the lift (in dB) on the low handle. With the cream stage, for a pink
    // balance (a lone sine is judged against the body it lacks), and before the stage with
    // sines, which is the lift itself.
    creme::EngineParams open;
    open.creme = 1.0f;
    open.lowHz = 5000.0f;
    CHECK_NEAR (test::pinkResponseDb (open, 48000.0, { 5000.0 }, -60.0)[0], 5.5, 0.1);
    CHECK_NEAR (test::gainDbAt (open, 48000.0, 5000.0, -60.0, 2, 512, false), 5.5, 0.1);

    // Closed band: half the lift on both handles, the full lift in between, nothing far above.
    creme::EngineParams band;
    band.creme = 1.0f;
    band.lowHz = 2000.0f;
    band.highHz = 10000.0f;
    const auto onPink = test::pinkResponseDb (band, 96000.0, { 2000.0, 10000.0, 4472.0, 40000.0 }, -60.0);
    CHECK_NEAR (onPink[0], 5.5, 0.1);
    CHECK_NEAR (onPink[1], 5.5, 0.1);
    CHECK_NEAR (onPink[2], 11.0, 0.3);
    CHECK_NEAR (test::gainDbAt (band, 96000.0, 2000.0, -60.0, 2, 512, false), 5.5, 0.1);
    CHECK_NEAR (test::gainDbAt (band, 96000.0, 10000.0, -60.0, 2, 512, false), 5.5, 0.1);
    CHECK_NEAR (test::gainDbAt (band, 96000.0, 4472.0, -60.0, 2, 512, false), 11.0, 0.3);
    CHECK_NEAR (test::gainDbAt (band, 96000.0, 40000.0, -60.0), 0.0, 0.5);       // above the probe: a sine, with the stage
}

CREME_TEST (closingTheTopIsGradual)
{
    // Between 20 kHz and 18 kHz the high handle turns the open shelf into a closed band
    // without a step: each small move changes the response only a little.
    auto previous = 0.0;
    auto first = true;

    for (auto high = 20000.0f; high >= 17900.0f; high -= 100.0f)
    {
        creme::EngineParams params;
        params.creme = 1.0f;
        params.highHz = high;

        const auto gain = test::gainDbAt (params, 96000.0, 30000.0, -60.0);

        if (! first)
            CHECK_MSG (std::abs (gain - previous) < 1.6, "step of " << gain - previous << " dB at " << high << " Hz");

        previous = gain;
        first = false;
    }

    CHECK_LESS (previous, 2.5);   // closed: little left at 30 kHz
}

CREME_TEST (smallSignalsAreLevelIndependent)
{
    creme::EngineParams params;
    params.creme = 1.0f;

    // The lift and the leveller under its knee: before the cream stage, with sines.
    for (const auto frequency : { 6000.0, 12000.0 })
    {
        const auto quiet = test::gainDbAt (params, 48000.0, frequency, -80.0, 2, 512, false);
        CHECK_NEAR (test::gainDbAt (params, 48000.0, frequency, -60.0, 2, 512, false), quiet, 0.02);
        CHECK_NEAR (test::gainDbAt (params, 48000.0, frequency, -45.0, 2, 512, false), quiet, 0.02);
    }

    // With the stage, for a pink balance from -70 dBFS (near the stage's noise-floor guard) to
    // -40 dBFS: every comparison the stage makes is a ratio.
    const std::vector<double> frequencies { 6000.0, 8000.0, 12000.0, 16000.0 };
    const auto quiet = test::pinkResponseDb (params, 48000.0, frequencies, -70.0);

    for (const auto level : { -55.0, -40.0 })
    {
        const auto louder = test::pinkResponseDb (params, 48000.0, frequencies, level);

        for (size_t i = 0; i < frequencies.size(); ++i)
            CHECK_NEAR (louder[i], quiet[i], 0.05);
    }
}

CREME_TEST (levellerEasesLoudBrightSignals)
{
    creme::EngineParams params;
    params.creme = 1.0f;

    const auto quiet = test::gainDbAt (params, 48000.0, 8000.0, -60.0);
    const auto loud  = test::gainDbAt (params, 48000.0, 8000.0, 0.0);

    // Less lift on a full-scale 8 kHz tone, but never a cut and never more than 6 dB taken
    // off the added signal.
    CHECK_LESS (loud, quiet - 1.5);
    CHECK_GREATER (loud, 2.0);

    // The dry signal is never touched: with the low edge far above the tone, even a
    // full-scale tone passes at unity.
    params.lowHz = 16000.0f;
    CHECK_NEAR (test::gainDbAt (params, 48000.0, 500.0, 0.0), 0.0, 0.05);
}

CREME_TEST (addsNoHarmonicsOrAliases)
{
    // The design is linear apart from slow gains and the sheen: a steady tone in the octave
    // below the range comes out as itself and its second harmonic inside the range (at the
    // sheen's level, 40 to 52 dB under it at full amount), and nothing else: no third
    // harmonic, no alias, nothing below the range. Before the cream stage, a single tone.
    for (const auto cream : { true, false })
    {
        for (const auto sampleRate : { 44100.0, 96000.0 })
        {
            for (const auto level : { 0.05, 0.9 })
            {
                creme::EngineParams params;
                params.creme = 1.0f;
                params.lowHz = 6000.0f;

                // A tone on the centre of an FFT bin, so the window does not smear it.
                const auto order = 15;
                const auto frequency = std::round (5000.0 * (1 << order) / sampleRate) * sampleRate / (1 << order);
                const auto settle = static_cast<int> (0.5 * sampleRate);
                const auto input = test::sine (frequency, level, sampleRate, settle + (1 << order));

                creme::Engine engine;
                engine.setCreamStage (cream);
                engine.prepare (sampleRate, 512, 2);
                engine.setParams (params);
                engine.reset();

                auto buffer = test::toBuffer (input, 2);
                test::processInBlocks (engine, buffer, params, 512);

                const auto spectrum = test::spectrumDb (buffer.getReadPointer (0) + settle, order);
                const auto toneDb = test::loudestOtherBinDb (spectrum, sampleRate, {}, 0);

                if (cream)
                {
                    const auto binHz = sampleRate / (1 << order);
                    const auto second = spectrum[static_cast<size_t> (std::lround (2.0 * frequency / binHz))] - toneDb;
                    CHECK_MSG (second < -40.0 && second > -52.0, sampleRate << " Hz, level " << level << ": second harmonic " << second << " dB");
                    CHECK_LESS (test::loudestOtherBinDb (spectrum, sampleRate, { frequency, 2.0 * frequency }, 12), -100.0);
                }
                else
                {
                    CHECK_LESS (test::loudestOtherBinDb (spectrum, sampleRate, { frequency }, 12), -100.0);
                }
            }
        }
    }
}

CREME_TEST (parameterJumpsDoNotClick)
{
    // A 100 Hz sine is far below the enhanced band, so whatever the amount and range do,
    // the output stays that sine: any discontinuity would show as a jump between samples.
    creme::Engine engine;
    engine.prepare (48000.0, 128, 2);

    const auto input = test::sine (100.0, 0.5, 48000.0, 48000);
    auto buffer = test::toBuffer (input, 2);
    creme::EngineParams params;

    for (int start = 0, block = 0; start < buffer.getNumSamples(); start += 128, ++block)
    {
        params.creme  = block % 3 == 0 ? 1.0f : 0.0f;
        params.lowHz  = block % 2 == 0 ? 1000.0f : 16000.0f;
        params.highHz = block % 5 == 0 ? 2000.0f : 20000.0f;

        juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, start, std::min (128, buffer.getNumSamples() - start));
        engine.setParams (params);
        engine.process (view);
    }

    // Skip the start, where the filters answer the sine switching on.
    double largestStep = 0.0;

    for (int i = 4800; i < buffer.getNumSamples(); ++i)
        largestStep = std::max (largestStep, std::abs (static_cast<double> (buffer.getSample (0, i))
                                                       - static_cast<double> (buffer.getSample (0, i - 1))));

    CHECK_LESS (largestStep, 0.008);   // the sine's own largest step is 0.0065
}

CREME_TEST (firstBlockAfterResetUsesTheNewSettings)
{
    // After prepare() or reset() the first parameters take effect at once rather than
    // gliding from the previous ones, so an offline render starts in the right place.
    creme::EngineParams params;
    params.creme = 0.0f;
    params.outputDb = -12.0f;

    creme::Engine engine;
    engine.prepare (48000.0, 512, 2);

    const auto input = noise (512, 0.5);
    auto buffer = test::toBuffer (input, 2);
    engine.setParams (params);
    engine.process (buffer);

    const auto gain = static_cast<float> (test::dbToGain (-12.0));
    double worst = 0.0;

    for (int i = 0; i < 512; ++i)
        worst = std::max (worst, std::abs (static_cast<double> (buffer.getSample (0, i) - gain * input[static_cast<size_t> (i)])));

    CHECK_LESS (worst, 1.0e-6);
}

CREME_TEST (everySettingIsStable)
{
    // Every corner of the control ranges, at the usual sample rates and at unusual ones:
    // bounded output for bounded input, and silence afterwards.
    for (const auto sampleRate : { 8000.0, 11025.0, 22050.0, 32000.0, 44100.0, 48000.0, 96000.0, 192000.0, 384000.0 })
    {
        for (const auto amount : { 0.05f, 0.5f, 1.0f })
        {
            for (const auto low : { 1000.0f, 2500.0f, 7000.0f, 12000.0f, 14400.0f, 15200.0f, 15900.0f, 16000.0f })
            {
                for (const auto high : { 2000.0f, 9000.0f, 18000.0f, 18500.0f, 19000.0f, 19500.0f, 19900.0f, 19990.0f, 20000.0f })
                {
                    creme::EngineParams params;
                    params.creme = amount;
                    params.lowHz = low;
                    params.highHz = std::max (high, std::min (low * 1.25f, 20000.0f));

                    creme::Engine engine;
                    engine.prepare (sampleRate, 512, 2);

                    auto buffer = test::toBuffer (noise (2048, 0.25), 2);
                    test::processInBlocks (engine, buffer, params, 512);

                    std::ostringstream where;
                    where << sampleRate << " Hz, creme " << amount << ", " << low << "-" << params.highHz << " Hz";

                    CHECK_MSG (allFinite (buffer), where.str() << ": output is not finite");
                    CHECK_MSG (test::peakDb (buffer.getReadPointer (0), 2048) < 12.0,
                               where.str() << ": peak " << test::peakDb (buffer.getReadPointer (0), 2048) << " dBFS");
                    CHECK_MSG (tailDb (engine, params, sampleRate, 0.25) < -120.0, where.str() << ": does not decay");
                }
            }
        }
    }
}

CREME_TEST (recoversFromNonFiniteInput)
{
    creme::EngineParams params;
    params.creme = 1.0f;

    for (const auto poison : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
    {
        creme::Engine engine;
        engine.prepare (48000.0, 512, 2);

        juce::AudioBuffer<float> buffer (2, 512);
        buffer.clear();
        buffer.setSample (0, 100, poison);
        buffer.setSample (1, 300, -poison);
        engine.setParams (params);
        engine.process (buffer);

        // One clean block may still carry the damage; after that the engine is itself again.
        auto clean = test::toBuffer (noise (512, 0.25), 2);
        engine.setParams (params);
        engine.process (clean);

        const auto input = noise (4800, 0.25, 7);
        auto recovered = test::toBuffer (input, 2);
        test::processInBlocks (engine, recovered, params, 512);
        CHECK (allFinite (recovered));

        creme::Engine fresh;
        fresh.prepare (48000.0, 512, 2);
        auto expected = test::toBuffer (input, 2);
        test::processInBlocks (fresh, expected, params, 512);

        // Compare once both have settled (the leveller's release is 120 ms).
        double worst = 0.0;

        for (int i = 4000; i < 4800; ++i)
            worst = std::max (worst, std::abs (static_cast<double> (recovered.getSample (0, i))
                                               - static_cast<double> (expected.getSample (0, i))));

        CHECK_LESS (worst, 0.05);
    }
}

CREME_TEST (nonFiniteParametersAreIgnored)
{
    creme::EngineParams params;
    params.creme = std::numeric_limits<float>::quiet_NaN();
    params.lowHz = std::numeric_limits<float>::infinity();
    params.highHz = -std::numeric_limits<float>::infinity();
    params.mix = std::numeric_limits<float>::quiet_NaN();
    params.outputDb = std::numeric_limits<float>::quiet_NaN();

    creme::Engine engine;
    engine.prepare (48000.0, 512, 2);

    auto buffer = test::toBuffer (noise (4800, 0.25), 2);
    test::processInBlocks (engine, buffer, params, 512);

    CHECK (allFinite (buffer));
    CHECK_LESS (test::peakDb (buffer.getReadPointer (0), 4800), 12.0);
}

CREME_TEST (extraChannelsPassThrough)
{
    // Prepared for mono but handed a stereo buffer: the first channel is processed, the
    // second is left alone, and nothing is read or written out of bounds.
    creme::EngineParams params;
    params.creme = 1.0f;

    creme::Engine engine;
    engine.prepare (48000.0, 512, 1);

    const auto input = noise (2048, 0.25);
    auto buffer = test::toBuffer (input, 2);
    test::processInBlocks (engine, buffer, params, 512);

    CHECK (allFinite (buffer));

    for (int i = 0; i < 2048; i += 97)
        CHECK (juce::exactlyEqual (buffer.getSample (1, i), input[static_cast<size_t> (i)]));
}

CREME_TEST (lowSampleRatesScaleTheRange)
{
    // Below 44.1 kHz the top of the range comes down with the sample rate, without a step
    // at 44.1 kHz: a rate just under it sounds like 44.1 kHz.
    creme::EngineParams params;
    params.creme = 1.0f;
    params.lowHz = 16000.0f;
    params.highHz = 20000.0f;

    // (The curve, so measured for a pink balance with the cream stage, and with sines before it.)
    const auto near44 = test::pinkResponseDb (params, 44056.0, { 8000.0, 14000.0, 18000.0 }, -60.0);
    const auto at44 = test::pinkResponseDb (params, 44100.0, { 8000.0, 14000.0, 18000.0 }, -60.0);

    for (size_t i = 0; i < near44.size(); ++i)
        CHECK_NEAR (near44[i], at44[i], 0.1);

    for (const auto frequency : { 8000.0, 14000.0, 18000.0 })
        CHECK_NEAR (test::gainDbAt (params, 44056.0, frequency, -60.0, 2, 512, false),
                    test::gainDbAt (params, 44100.0, frequency, -60.0, 2, 512, false), 0.1);

    // At 22.05 kHz the same setting is the same curve an octave down.
    const auto at22 = test::pinkResponseDb (params, 22050.0, { 4000.0, 7000.0, 9000.0 }, -60.0);
    const auto twiceAt44 = test::pinkResponseDb (params, 44100.0, { 8000.0, 14000.0, 18000.0 }, -60.0);

    for (size_t i = 0; i < at22.size(); ++i)
        CHECK_NEAR (at22[i], twiceAt44[i], 0.1);

    for (const auto frequency : { 4000.0, 7000.0, 9000.0 })
        CHECK_NEAR (test::gainDbAt (params, 22050.0, frequency, -60.0, 2, 512, false),
                    test::gainDbAt (params, 44100.0, 2.0 * frequency, -60.0, 2, 512, false), 0.1);

    // Settings that fit under Nyquist are not moved at all.
    params.lowHz = 3000.0f;
    params.highHz = 6000.0f;
    const auto at32 = test::pinkResponseDb (params, 32000.0, { 3000.0, 6000.0 }, -60.0);
    CHECK_NEAR (at32[0], 5.5, 0.15);
    CHECK_NEAR (at32[1], 5.5, 0.15);
    CHECK_NEAR (test::gainDbAt (params, 32000.0, 3000.0, -60.0, 2, 512, false), 5.5, 0.15);
    CHECK_NEAR (test::gainDbAt (params, 32000.0, 6000.0, -60.0, 2, 512, false), 5.5, 0.15);
}
