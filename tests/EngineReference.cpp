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
    // The lift itself, measured with sines: a steady tone is not crushed, so this is the curve
    // (curveOnPinkMatchesTheReference measures the engine with a pink probe).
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

            // A steady sine: the crush leaves it alone (its envelope is flat), and its makeup
            // (0.045 dB on what is added) is all that is on top of the lift: at most 0.033 dB.
            const auto measured = test::gainDbAt (params, sampleRate, frequency, -60.0, 2, 512);

            // The reference's own digital response: the implementation must be the same filter.
            CHECK_MSG (std::abs (measured - static_cast<double> (digital[i])) < 0.05,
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
    // The engine as it is, crush and all, with a pink-balanced probe at -40 dBFS: the curve a
    // pink balance gets is the lift's own (the crush takes next to nothing off steady noise, and
    // its makeup gives that back), within 0.15 dB of the reference's digital response and 0.3 dB
    // of the analog one, at every sample rate and frequency in the golden data (C2, C6). The
    // phase, and everything else in time, is pinned by waveformMatchesTheReference.
    const auto golden = loadGolden();
    const auto* cases = golden["response"].getArray();
    CHECK_MSG (cases != nullptr && cases->size() > 0, "tests/data/golden.json is missing or empty");

    if (cases == nullptr)
        return;

    double worstDigital = 0.0;

    for (const auto& c : *cases)
    {
        const auto sampleRate = static_cast<double> (c["sampleRate"]);
        const auto params = paramsFrom (c);
        const auto& digital = *c["digitalDb"].getArray();
        const auto& analog = *c["analogDb"].getArray();
        std::vector<double> frequencies;

        for (const auto& f : *c["frequencies"].getArray())
            frequencies.push_back (static_cast<double> (f));

        const auto response = test::probeResponse (params, sampleRate, frequencies, -40.0);

        for (size_t i = 0; i < frequencies.size(); ++i)
        {
            const auto measured = test::gainToDb (std::abs (response[i]));
            const auto expected = static_cast<double> (digital[static_cast<int> (i)]);
            worstDigital = std::max (worstDigital, std::abs (measured - expected));

            CHECK_MSG (std::abs (measured - expected) < 0.15,
                       describe (c) << " at " << frequencies[i] << " Hz on pink: " << measured << " dB, reference " << expected << " dB");
            CHECK_MSG (std::abs (measured - static_cast<double> (analog[static_cast<int> (i)])) < 0.3,
                       describe (c) << " at " << frequencies[i] << " Hz on pink: " << measured << " dB, analog "
                                    << static_cast<double> (analog[static_cast<int> (i)]) << " dB");
        }
    }

    CHECK_LESS (worstDigital, 0.15);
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
        for (const auto blockSize : { 64, 480 })
        {
            creme::Engine engine;
            engine.prepare (sampleRate, 512, channels);
            engine.setParams (first);
            engine.reset();

            auto input = noise (numSamples, static_cast<double> (c["noiseAmplitude"]));

            if (c.hasProperty ("burstPeriod"))   // decaying bursts, for the crush to work on
            {
                const auto period = static_cast<int> (c["burstPeriod"]);
                const auto decay = static_cast<double> (c["burstDecay"]);

                for (int i = 0; i < numSamples; ++i)
                    input[static_cast<size_t> (i)] = static_cast<float> (static_cast<double> (input[static_cast<size_t> (i)])
                                                                         * std::exp (-(i % period) / decay));
            }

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

CREME_TEST (amountFollowsTheKnobsLaw)
{
    // The plateau lift follows the knob's law, for a pink balance and for a steady tone alike: 1.1 dB per 10 % up to
    // 20 %, exactly as it was (mix bus and mastering use is unchanged), then about 2 dB per 10 %, 18 dB at 100 %:
    // 11 u + 13 r (u - 0.2) - 4.8 (u - 0.2)^2, r a ramp eased in over 5 % of the knob. (Before, it was 11 dB x Creme
    // all the way: 5.5 dB at 50 %, 11 dB at 100 %.)
    const auto law = [] (double u)
    {
        const auto v = std::max (0.0, u - 0.2);
        const auto ramp = v < 0.05 ? 0.5 * v * v / 0.05 : v - 0.025;
        return 11.0 * u + 13.0 * ramp - 4.8 * v * v;
    };

    for (const auto amount : { 0.1f, 0.2f, 0.25f, 0.5f, 0.75f, 1.0f })
    {
        creme::EngineParams params;
        params.creme = amount;
        params.lowHz = 3000.0f;

        CHECK_NEAR (test::pinkResponseDb (params, 96000.0, { 20000.0 }, -60.0)[0], law (amount), 0.25);
        CHECK_NEAR (test::gainDbAt (params, 96000.0, 20000.0, -60.0, 2, 512), law (amount), 0.25);

        if (amount <= 0.2f)     // the low settings: as they always were
            CHECK_NEAR (law (amount), 11.0 * amount, 1.0e-9);
    }

    CHECK_NEAR (law (0.5), 8.64, 0.01);
    CHECK_NEAR (law (1.0), 18.0, 0.01);
}

CREME_TEST (edgesAreTheHalfLiftPoints)
{
    // Open top: half the lift (in dB) on the low handle, for a pink balance and with sines.
    creme::EngineParams open;
    open.creme = 1.0f;
    open.lowHz = 5000.0f;
    // (18 dB at 100 %: see amountFollowsTheKnobsLaw.)
    CHECK_NEAR (test::pinkResponseDb (open, 48000.0, { 5000.0 }, -60.0)[0], 9.0, 0.1);
    CHECK_NEAR (test::gainDbAt (open, 48000.0, 5000.0, -60.0, 2, 512), 9.0, 0.1);

    // Closed band: half the lift on both handles, the full lift in between, nothing far above.
    creme::EngineParams band;
    band.creme = 1.0f;
    band.lowHz = 2000.0f;
    band.highHz = 10000.0f;
    const auto onPink = test::pinkResponseDb (band, 96000.0, { 2000.0, 10000.0, 4472.0, 40000.0 }, -60.0);
    CHECK_NEAR (onPink[0], 9.0, 0.1);
    CHECK_NEAR (onPink[1], 9.0, 0.1);
    CHECK_NEAR (onPink[2], 18.0, 0.3);
    CHECK_NEAR (test::gainDbAt (band, 96000.0, 2000.0, -60.0, 2, 512), 9.0, 0.1);
    CHECK_NEAR (test::gainDbAt (band, 96000.0, 10000.0, -60.0, 2, 512), 9.0, 0.1);
    CHECK_NEAR (test::gainDbAt (band, 96000.0, 4472.0, -60.0, 2, 512), 18.0, 0.3);
    CHECK_NEAR (test::gainDbAt (band, 96000.0, 40000.0, -60.0), 0.0, 0.5);       // above the probe: a sine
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

    // Steady sines from -80 dBFS: the lift alone (the crush leaves a steady tone as it is).
    for (const auto frequency : { 6000.0, 12000.0 })
    {
        const auto quiet = test::gainDbAt (params, 48000.0, frequency, -80.0, 2, 512);
        CHECK_NEAR (test::gainDbAt (params, 48000.0, frequency, -60.0, 2, 512), quiet, 0.02);
        CHECK_NEAR (test::gainDbAt (params, 48000.0, frequency, -45.0, 2, 512), quiet, 0.02);
        CHECK_NEAR (test::gainDbAt (params, 48000.0, frequency, 0.0, 2, 512), quiet, 0.02);
    }

    // A pink balance from -70 dBFS to -20 dBFS: every comparison the crush and Smooth make is a ratio.
    const std::vector<double> frequencies { 6000.0, 8000.0, 12000.0, 16000.0 };
    const auto quiet = test::pinkResponseDb (params, 48000.0, frequencies, -70.0);

    for (const auto level : { -55.0, -40.0, -20.0 })
    {
        const auto louder = test::pinkResponseDb (params, 48000.0, frequencies, level);

        for (size_t i = 0; i < frequencies.size(); ++i)
            CHECK_NEAR (louder[i], quiet[i], 0.05);
    }
}

CREME_TEST (loudSteadyTonesGetTheirFullLift)
{
    // There is no leveller any more (it took up to 6 dB off loud bright signals, so the lift depended
    // on the playback level): a full-scale steady 8 kHz tone gets the same lift as a quiet one.
    creme::EngineParams params;
    params.creme = 1.0f;

    const auto quiet = test::gainDbAt (params, 48000.0, 8000.0, -60.0);
    const auto loud  = test::gainDbAt (params, 48000.0, 8000.0, 0.0);
    CHECK_NEAR (loud, quiet, 0.02);
    CHECK_GREATER (loud, 7.5);      // the curve at 8 kHz with the low edge at 6 kHz: 8.1 dB

    // The dry signal is never touched: with the low edge far above the tone, even a
    // full-scale tone passes at unity.
    params.lowHz = 16000.0f;
    CHECK_NEAR (test::gainDbAt (params, 48000.0, 500.0, 0.0), 0.0, 0.05);
}

CREME_TEST (addsNoHarmonicsOrAliases)
{
    // The design is linear apart from the crush and the sheen, and the crush leaves a steady tone
    // alone: a steady tone in the octave below the range comes out as itself and its second
    // harmonic inside the range (at the sheen's level, 24 to 32 dB under it at full amount: the sheen grows with the
    // top of the knob, new air on a dull source; it was 40 to 52 dB under with 11 dB of lift), and nothing else: no
    // third harmonic, no alias, nothing below the range. (Measured: -27.6 dB.)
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
                engine.prepare (sampleRate, 512, 2);
                engine.setParams (params);
                engine.reset();

                auto buffer = test::toBuffer (input, 2);
                test::processInBlocks (engine, buffer, params, 512);

                const auto spectrum = test::spectrumDb (buffer.getReadPointer (0) + settle, order);
                const auto toneDb = test::loudestOtherBinDb (spectrum, sampleRate, {}, 0);

                const auto binHz = sampleRate / (1 << order);
                const auto second = spectrum[static_cast<size_t> (std::lround (2.0 * frequency / binHz))] - toneDb;
                CHECK_MSG (second < -24.0 && second > -32.0, sampleRate << " Hz, level " << level << ": second harmonic " << second << " dB");
                CHECK_LESS (test::loudestOtherBinDb (spectrum, sampleRate, { frequency, 2.0 * frequency }, 12), -100.0);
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

        // Compare once both have settled.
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

    // (The curve, measured for a pink balance and with sines.)
    const auto near44 = test::pinkResponseDb (params, 44056.0, { 8000.0, 14000.0, 18000.0 }, -60.0);
    const auto at44 = test::pinkResponseDb (params, 44100.0, { 8000.0, 14000.0, 18000.0 }, -60.0);

    for (size_t i = 0; i < near44.size(); ++i)
        CHECK_NEAR (near44[i], at44[i], 0.1);

    for (const auto frequency : { 8000.0, 14000.0, 18000.0 })
        CHECK_NEAR (test::gainDbAt (params, 44056.0, frequency, -60.0, 2, 512),
                    test::gainDbAt (params, 44100.0, frequency, -60.0, 2, 512), 0.1);

    // At 22.05 kHz the same setting is the same curve an octave down.
    const auto at22 = test::pinkResponseDb (params, 22050.0, { 4000.0, 7000.0, 9000.0 }, -60.0);
    const auto twiceAt44 = test::pinkResponseDb (params, 44100.0, { 8000.0, 14000.0, 18000.0 }, -60.0);

    for (size_t i = 0; i < at22.size(); ++i)
        CHECK_NEAR (at22[i], twiceAt44[i], 0.1);

    for (const auto frequency : { 4000.0, 7000.0, 9000.0 })
        CHECK_NEAR (test::gainDbAt (params, 22050.0, frequency, -60.0, 2, 512),
                    test::gainDbAt (params, 44100.0, 2.0 * frequency, -60.0, 2, 512), 0.1);

    // Settings that fit under Nyquist are not moved at all.
    params.lowHz = 3000.0f;
    params.highHz = 6000.0f;
    const auto at32 = test::pinkResponseDb (params, 32000.0, { 3000.0, 6000.0 }, -60.0);
    CHECK_NEAR (at32[0], 9.0, 0.15);    // half of 18 dB
    CHECK_NEAR (at32[1], 9.0, 0.15);
    CHECK_NEAR (test::gainDbAt (params, 32000.0, 3000.0, -60.0, 2, 512), 9.0, 0.15);
    CHECK_NEAR (test::gainDbAt (params, 32000.0, 6000.0, -60.0, 2, 512), 9.0, 0.15);
}
