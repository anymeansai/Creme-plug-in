// The meter: how the lifted range of the output sits against a pink-noise balance.
//
// Every test here drives the engine from the outside and reads the meter the way the
// interface does, through getMetering(). Set CREME_TEST_NOTES in the environment to have
// the measured numbers printed as well:
//
//   CREME_TEST_NOTES=1 CremeTests metering

#include "Measure.h"
#include "TestFramework.h"

#include <atomic>
#include <cstring>
#include <limits>
#include <string>
#include <thread>
#include <vector>

namespace
{

using test::noise;

void note (const std::string& text)
{
    static const auto wanted = juce::SystemStats::getEnvironmentVariable ("CREME_TEST_NOTES", {}).isNotEmpty();

    if (wanted)
        std::printf ("    note: %s\n", text.c_str());
}

/** Noise whose power falls as f^-slope between two frequencies, with nothing outside them:
    slope 0 is white, 1 pink (equal power per octave), 2 brown (6 dB per octave down).

    It is made in the frequency domain, so every component has exactly the magnitude the
    slope asks for and only the phases are random (and repeatable). */
std::vector<float> colouredNoise (double sampleRate, int numSamples, double slope, double rmsDb,
                                  double lowHz, double highHz, unsigned seed)
{
    auto order = 1;

    while ((1 << order) < numSamples)
        ++order;

    const auto size = 1 << order;
    juce::dsp::FFT fft (order);
    std::vector<float> data (static_cast<size_t> (size) * 2, 0.0f);
    auto state = seed * 2654435761u + 12345u;

    for (int bin = 1; bin < size / 2; ++bin)
    {
        const auto frequency = bin * sampleRate / size;
        state = state * 1664525u + 1013904223u;
        const auto phase = 2.0 * test::pi * (static_cast<double> (state >> 8) / 16777216.0);

        if (frequency < lowHz || frequency > highHz)
            continue;

        const auto magnitude = std::pow (frequency, -0.5 * slope);
        data[static_cast<size_t> (2 * bin)] = static_cast<float> (magnitude * std::cos (phase));
        data[static_cast<size_t> (2 * bin + 1)] = static_cast<float> (magnitude * std::sin (phase));
    }

    fft.performRealOnlyInverseTransform (data.data());

    double sum = 0.0;

    for (int i = 0; i < numSamples; ++i)
        sum += static_cast<double> (data[static_cast<size_t> (i)]) * data[static_cast<size_t> (i)];

    const auto scale = test::dbToGain (rmsDb) / std::sqrt (sum / numSamples);
    std::vector<float> out (static_cast<size_t> (numSamples));

    for (int i = 0; i < numSamples; ++i)
        out[static_cast<size_t> (i)] = static_cast<float> (scale * data[static_cast<size_t> (i)]);

    return out;
}

/** Pink noise as the meter's reference has it: equal power per octave from 20 Hz to 20 kHz. */
std::vector<float> pinkNoise (double sampleRate, int numSamples, double rmsDb, unsigned seed)
{
    return colouredNoise (sampleRate, numSamples, 1.0, rmsDb, 20.0, 20000.0, seed);
}

constexpr int pollBlock = 512;

/** What the meter showed, polled after every block. */
struct Readings
{
    double sum = 0.0, lowest = 1.0e9, highest = -1.0e9, last = 0.0;
    int active = 0, polls = 0;
    bool finite = true;

    void add (creme::Metering m)
    {
        ++polls;
        finite = finite && std::isfinite (m.airVersusPinkDb);

        if (m.active)
        {
            ++active;
            last = static_cast<double> (m.airVersusPinkDb);
            sum += last;
            lowest = std::min (lowest, last);
            highest = std::max (highest, last);
        }
    }

    double mean() const         { return active > 0 ? sum / active : std::nan (""); }
    bool alwaysActive() const   { return polls > 0 && active == polls; }
    bool neverActive() const    { return active == 0; }
};

/** Runs samples [from, to) of the two signals through the engine in blocks, setting the
    parameters before each one; reads the meter after each block that starts at or after
    `readFrom`. With one channel prepared only the left signal is used. */
Readings run (creme::Engine& engine, const creme::EngineParams& params, int channels,
              const std::vector<float>& left, const std::vector<float>& right,
              int from, int to, int readFrom = 0)
{
    Readings readings;
    juce::AudioBuffer<float> block (channels, pollBlock);

    for (int start = from; start < to; start += pollBlock)
    {
        const auto length = std::min (pollBlock, to - start);
        juce::AudioBuffer<float> view (block.getArrayOfWritePointers(), channels, 0, length);
        view.copyFrom (0, 0, left.data() + start, length);

        if (channels > 1)
            view.copyFrom (1, 0, right.data() + start, length);

        engine.setParams (params);
        engine.process (view);

        if (start >= readFrom)
            readings.add (engine.getMetering());
    }

    return readings;
}

/** A new engine with the meter on, the whole of the two signals through it, and what the
    meter showed over the last second. */
Readings lastSecond (double sampleRate, const creme::EngineParams& params,
                     const std::vector<float>& left, const std::vector<float>& right, int channels = 2)
{
    creme::Engine engine;
    engine.prepare (sampleRate, pollBlock, channels);
    engine.setMeteringEnabled (true);

    const auto total = static_cast<int> (std::min (left.size(), right.size()));
    return run (engine, params, channels, left, right, 0, total, total - static_cast<int> (sampleRate));
}

creme::EngineParams withRange (float creme, float lowHz, float highHz)
{
    creme::EngineParams params;
    params.creme = creme;
    params.lowHz = lowHz;
    params.highHz = highHz;
    return params;
}

std::string text (double value)
{
    char buffer[32];
    std::snprintf (buffer, sizeof (buffer), "%+.2f", value);
    return buffer;
}

struct Range { float lowHz, highHz; };

// The ranges the calibration is asked for, and one whose top is half closed (the low-pass
// on the high edge is then blended with the open top, and the two must stay in step).
constexpr Range calibrationRanges[] = { { 10000.0f, 20000.0f }, { 6000.0f, 20000.0f }, { 2000.0f, 6300.0f },
                                        { 1000.0f, 2000.0f }, { 16000.0f, 20000.0f }, { 8000.0f, 19000.0f } };

} // namespace

//==============================================================================
// M1: the meter is a side measurement.

CREME_TEST (meteringLeavesTheAudioUntouched)
{
    // Three engines get the same input and the same moving parameters: one never measures,
    // one always does, one is switched on and off as it goes. Their outputs must be the
    // same, bit for bit, in every block.
    const int blockSizes[] = { 512, 64, 1, 480, 333, 2048, 7, 256 };
    const float cremes[] = { 0.2f, 1.0f, 0.0f, 0.6f };
    const float lows[] = { 10000.0f, 2000.0f, 6000.0f, 16000.0f, 1000.0f };
    const float highs[] = { 20000.0f, 6300.0f, 20000.0f, 19000.0f, 12000.0f };
    const float mixes[] = { 1.0f, 0.5f, 0.0f };
    const float outputs[] = { 0.0f, -6.0f, 3.0f };

    for (const auto sampleRate : { 44100.0, 96000.0 })
    {
        for (const auto channels : { 1, 2 })
        {
            const auto numSamples = static_cast<int> (3.0 * sampleRate);
            auto left = noise (numSamples, 0.3, 1);
            auto right = noise (numSamples, 0.3, 2);

            // A stretch of silence, so that the meter's gate closes and opens along the way.
            for (int i = numSamples / 3; i < numSamples / 3 + static_cast<int> (0.8 * sampleRate); ++i)
                left[static_cast<size_t> (i)] = right[static_cast<size_t> (i)] = 0.0f;

            creme::Engine engines[3];

            for (auto& engine : engines)
                engine.prepare (sampleRate, 2048, channels);

            engines[1].setMeteringEnabled (true);

            juce::AudioBuffer<float> blocks[3];

            for (auto& block : blocks)
                block.setSize (channels, 2048);

            auto identical = true;
            int readings = 0, blockIndex = 0;

            for (int start = 0; start < numSamples; ++blockIndex)
            {
                const auto length = std::min (blockSizes[blockIndex % 8], numSamples - start);

                creme::EngineParams params;
                params.creme    = cremes[(blockIndex / 5) % 4];
                params.lowHz    = lows[(blockIndex / 7) % 5];
                params.highHz   = highs[(blockIndex / 11) % 5];
                params.mix      = mixes[(blockIndex / 19) % 3];
                params.outputDb = outputs[(blockIndex / 23) % 3];
                params.smooth   = (blockIndex / 9) % 2 == 1;
                params.delta    = (blockIndex / 13) % 3 == 1;
                params.bypassed = (blockIndex / 17) % 4 == 3;

                engines[2].setMeteringEnabled ((blockIndex / 6) % 2 == 0);

                for (int e = 0; e < 3; ++e)
                {
                    if (blockIndex % 150 == 149)
                        engines[e].reset();

                    juce::AudioBuffer<float> view (blocks[e].getArrayOfWritePointers(), channels, 0, length);
                    view.copyFrom (0, 0, left.data() + start, length);

                    if (channels > 1)
                        view.copyFrom (1, 0, right.data() + start, length);

                    engines[e].setParams (params);
                    engines[e].process (view);
                }

                for (int channel = 0; channel < channels; ++channel)
                    for (int e = 1; e < 3; ++e)
                        identical = identical && std::memcmp (blocks[0].getReadPointer (channel), blocks[e].getReadPointer (channel),
                                                              sizeof (float) * static_cast<size_t> (length)) == 0;

                readings += engines[1].getMetering().active ? 1 : 0;
                CHECK (! engines[0].getMetering().active);
                start += length;
            }

            CHECK_MSG (identical, "the output changed with the meter on, at " << sampleRate << " Hz with " << channels << " channels");
            CHECK_MSG (readings > blockIndex / 8, "the meter was hardly measuring: " << readings << " readings in " << blockIndex << " blocks");
        }
    }
}

//==============================================================================
// M2: pink noise reads 0 dB, whatever the range and the sample rate.

CREME_TEST (meteringReadsZeroOnPinkNoise)
{
    auto worst = 0.0;

    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        // (A different noise at every sample rate: the seed is part of what is measured.)
        const auto numSamples = static_cast<int> (4.0 * sampleRate);
        const auto seed = static_cast<unsigned> (sampleRate / 100.0);
        const auto left = pinkNoise (sampleRate, numSamples, -26.0, seed);
        const auto right = pinkNoise (sampleRate, numSamples, -26.0, seed + 1);
        std::string line;

        for (const auto& range : calibrationRanges)
        {
            const auto readings = lastSecond (sampleRate, withRange (0.0f, range.lowHz, range.highHz), left, right);

            CHECK_MSG (readings.alwaysActive(), "no reading at " << sampleRate << " Hz, " << range.lowHz << "-" << range.highHz);
            CHECK_MSG (std::abs (readings.mean()) < 0.7, "pink noise reads " << readings.mean() << " dB at " << sampleRate
                                                             << " Hz with the range " << range.lowHz << "-" << range.highHz);

            // The read-out is steady enough to show: it stays within half a decibel either side.
            CHECK_LESS (readings.highest - readings.lowest, 1.0);

            worst = std::max (worst, std::abs (readings.mean()));
            line += "  " + std::to_string (static_cast<int> (range.lowHz)) + "-" + std::to_string (static_cast<int> (range.highHz))
                    + ": " + text (readings.mean());
        }

        note ("pink 20 Hz-20 kHz at " + std::to_string (static_cast<int> (sampleRate)) + " Hz:" + line);
    }

    note ("worst: " + text (worst) + " dB");
}

CREME_TEST (meteringOnPinkNoiseUpToNyquist)
{
    // A pink spectrum that runs on above 20 kHz, as a noise generator's does at any sample
    // rate, has something above the top of the range, and the 4th-order low-pass there lets
    // some of it through. At 44.1 kHz and 48 kHz there is little room for it and the meter
    // still reads 0. At 96 kHz and above it reads a little bright: within the 0.7 dB of
    // the calibration except with the narrowest range right under the top, which is two
    // thirds of that low-pass's skirt.
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        const auto numSamples = static_cast<int> (4.0 * sampleRate);
        const auto seed = static_cast<unsigned> (sampleRate / 100.0);
        const auto left = colouredNoise (sampleRate, numSamples, 1.0, -26.0, 20.0, 0.4999 * sampleRate, seed);
        const auto right = colouredNoise (sampleRate, numSamples, 1.0, -26.0, 20.0, 0.4999 * sampleRate, seed + 1);
        std::string line;

        for (const auto& range : calibrationRanges)
        {
            const auto readings = lastSecond (sampleRate, withRange (0.0f, range.lowHz, range.highHz), left, right);
            const auto narrowUnderTheTop = range.lowHz >= 16000.0f && sampleRate > 50000.0;

            CHECK (readings.alwaysActive());
            CHECK_MSG (readings.mean() > -0.5 && readings.mean() < (narrowUnderTheTop ? 1.8 : 0.7),
                       "pink noise up to Nyquist reads " << readings.mean() << " dB at " << sampleRate
                           << " Hz with the range " << range.lowHz << "-" << range.highHz);

            line += "  " + std::to_string (static_cast<int> (range.lowHz)) + "-" + std::to_string (static_cast<int> (range.highHz))
                    + ": " + text (readings.mean());
        }

        note ("pink 20 Hz-Nyquist at " + std::to_string (static_cast<int> (sampleRate)) + " Hz:" + line);
    }
}

CREME_TEST (meteringKeepsItsCalibrationWhileTheRangeMoves)
{
    // The handles are dragged about for three seconds, through open top and closed band:
    // what pink leaves in the range is worked out again as they go, and pink noise goes on
    // reading 0. Once they rest, the reading is that of an engine that never moved.
    const auto sampleRate = 48000.0;
    const auto second = static_cast<int> (sampleRate);
    const auto left = pinkNoise (sampleRate, 6 * second, -26.0, 1);
    const auto right = pinkNoise (sampleRate, 6 * second, -26.0, 2);

    creme::Engine engine;
    engine.prepare (sampleRate, pollBlock, 2);
    engine.setMeteringEnabled (true);

    auto furthest = 0.0;
    int shown = 0;

    for (int start = 0, block = 0; start + pollBlock <= 3 * second; start += pollBlock, ++block)
    {
        const auto params = withRange (0.0f, 1500.0f * std::exp2 (1.5f * (1.0f + std::sin (0.05f * static_cast<float> (block)))),
                                       20000.0f * std::exp2 (-1.3f * (0.5f + 0.5f * std::sin (0.031f * static_cast<float> (block)))));
        const auto readings = run (engine, params, 2, left, right, start, start + pollBlock);

        if (start >= second / 2)
        {
            CHECK (readings.alwaysActive());
            shown += readings.active;
            furthest = std::max (furthest, std::abs (readings.last));
        }
    }

    note ("furthest from 0 dB while the range was moving: " + text (furthest) + " dB");
    CHECK_GREATER (shown, 200);
    CHECK_LESS (furthest, 1.0);

    const auto resting = withRange (0.0f, 6000.0f, 12000.0f);
    const auto moved = run (engine, resting, 2, left, right, 3 * second, 6 * second, 5 * second);
    const auto never = lastSecond (sampleRate, resting, left, right);
    note ("at rest: " + text (moved.mean()) + " dB; an engine that never moved: " + text (never.mean()) + " dB");
    CHECK (moved.alwaysActive());
    CHECK_NEAR (moved.mean(), never.mean(), 0.05);
}

CREME_TEST (meteringFollowsTheRangeAsItMoves)
{
    // Pink noise reads 0 dB with any range, so it cannot tell whether the detector has gone
    // with the handles. White noise can: the higher the range, the brighter it reads. The
    // range is moved from one place to the next, dragged over half a second or all at once
    // (as a preset does), and three seconds later the meter reads what an engine reads that
    // has never been anywhere else. On the way the reading stays between where it was and
    // where it is going: nothing jumps.
    const auto sampleRate = 48000.0;
    const auto second = static_cast<int> (sampleRate);
    const auto left = noise (8 * second, 0.1, 1);
    const auto right = noise (8 * second, 0.1, 2);
    const Range stops[] = { { 2000.0f, 6300.0f }, { 10000.0f, 20000.0f }, { 1000.0f, 2000.0f }, { 6000.0f, 12000.0f },
                            { 6000.0f, 20000.0f }, { 16000.0f, 20000.0f }, { 2000.0f, 6300.0f } };
    auto furthestOutside = 0.0;

    for (const auto dragged : { true, false })
    {
        for (size_t stop = 0; stop + 1 < std::size (stops); ++stop)
        {
            const auto from = stops[stop], to = stops[stop + 1];

            creme::Engine engine;
            engine.prepare (sampleRate, pollBlock, 2);
            engine.setMeteringEnabled (true);
            const auto before = run (engine, withRange (0.0f, from.lowHz, from.highHz), 2, left, right, 0, 3 * second, 2 * second);

            auto lowest = 1.0e9, highest = -1.0e9;

            for (int start = 3 * second, block = 0; start + pollBlock <= 4 * second; start += pollBlock, ++block)
            {
                const auto way = dragged ? std::min (1.0f, static_cast<float> (block) / 47.0f) : 1.0f;
                const auto readings = run (engine, withRange (0.0f, from.lowHz * std::pow (to.lowHz / from.lowHz, way),
                                                              from.highHz * std::pow (to.highHz / from.highHz, way)),
                                           2, left, right, start, start + pollBlock);
                CHECK (readings.alwaysActive());
                lowest = std::min (lowest, readings.lowest);
                highest = std::max (highest, readings.highest);
            }

            const auto after = run (engine, withRange (0.0f, to.lowHz, to.highHz), 2, left, right, 4 * second, 8 * second, 7 * second);
            const auto never = lastSecond (sampleRate, withRange (0.0f, to.lowHz, to.highHz), left, right);
            const auto low = std::min (before.mean(), after.mean()), high = std::max (before.mean(), after.mean());

            CHECK (before.alwaysActive() && after.alwaysActive());
            CHECK_MSG (std::abs (after.mean() - never.mean()) < 0.05,
                       "moved from " << from.lowHz << "-" << from.highHz << " to " << to.lowHz << "-" << to.highHz << ", white noise reads "
                           << after.mean() << " dB; an engine that was always there reads " << never.mean() << " dB");
            CHECK_GREATER (high - low, 1.0);        // the two places read differently, so this does tell
            CHECK_GREATER (lowest, low - 0.7);
            CHECK_LESS (highest, high + 0.7);
            furthestOutside = std::max ({ furthestOutside, low - lowest, highest - high });
        }
    }

    note ("white noise, the range moved between seven places: the reading leaves the span between before and after by at most "
          + text (furthestOutside) + " dB");
}

//==============================================================================
// M3: the sign and the size of the reading.

CREME_TEST (meteringReadsWhiteAsBrightAndBrownAsDark)
{
    // White noise has 3 dB more in every octave than pink, brown noise 3 dB less: the
    // further the range is above the body (around 800 Hz), the further from 0 they read.
    const auto sampleRate = 48000.0;
    const auto numSamples = static_cast<int> (4.0 * sampleRate);
    const Range ranges[] = { { 1000.0f, 2000.0f }, { 2000.0f, 6300.0f }, { 6000.0f, 20000.0f },
                             { 10000.0f, 20000.0f }, { 16000.0f, 20000.0f } };

    // What the two detectors as they are described should read, worked out apart from the
    // engine: the analog prototypes (4th-order Butterworth filters on the edges of the range
    // and at 20 kHz, a band-pass at 800 Hz with a Q of 0.5 for the body) with their
    // frequencies warped as a trapezoidal filter warps them, integrated over a spectrum of
    // f^-slope from 20 Hz to 20 kHz, less the same for pink. This pins the size of the
    // reading, and with it where the body sits and how wide it is.
    const double expectedWhite[] = { 0.92, 5.02, 9.79, 10.70, 11.62 };
    const double expectedBrown[] = { -4.10, -7.94, -12.76, -14.04, -15.16 };

    for (const auto slope : { 0.0, 2.0 })
    {
        const auto white = slope < 1.0;
        const auto left = colouredNoise (sampleRate, numSamples, slope, -26.0, 20.0, 20000.0, 1);
        const auto right = colouredNoise (sampleRate, numSamples, slope, -26.0, 20.0, 20000.0, 2);
        auto previous = 0.0;
        std::string line;
        size_t index = 0;

        for (const auto& range : ranges)
        {
            const auto readings = lastSecond (sampleRate, withRange (0.0f, range.lowHz, range.highHz), left, right);
            const auto reading = readings.mean();
            CHECK (readings.alwaysActive());
            CHECK_NEAR (reading, (white ? expectedWhite : expectedBrown)[index++], 0.4);

            if (white)
            {
                // Right above the body the difference is small; from 2 kHz up it is plain.
                CHECK_GREATER (reading, range.lowHz < 2000.0f ? 0.5 : 4.0);
                CHECK_GREATER (reading, previous + 0.5);
            }
            else
            {
                CHECK_LESS (reading, range.lowHz < 2000.0f ? -3.0 : -7.0);
                CHECK_LESS (reading, previous - 0.5);
            }

            previous = reading;
            line += "  " + std::to_string (static_cast<int> (range.lowHz)) + "-" + std::to_string (static_cast<int> (range.highHz))
                    + ": " + text (reading);
        }

        CHECK (white ? previous > 10.0 : previous < -13.0);
        note (std::string (white ? "white:" : "brown:") + line);
    }
}

//==============================================================================
// M4: the reading follows the lift.

CREME_TEST (meteringFollowsTheLift)
{
    // Pink noise, the default range (from 10 kHz, open top). The reading starts at 0 and
    // rises with Creme by about what the lift does to the range: the engine's gain,
    // measured with sines, averaged as power over the range's octave.
    const auto sampleRate = 48000.0;
    const auto numSamples = static_cast<int> (4.0 * sampleRate);
    const auto left = pinkNoise (sampleRate, numSamples, -26.0, 1);
    const auto right = pinkNoise (sampleRate, numSamples, -26.0, 2);

    const auto liftOverTheRange = [sampleRate] (float creme)
    {
        const auto points = 13;
        auto power = 0.0;

        for (int i = 0; i < points; ++i)
            power += std::pow (10.0, test::gainDbAt (withRange (creme, 10000.0f, 20000.0f), sampleRate,
                                                    10000.0 * std::exp2 (i / (points - 1.0)), -50.0) / 10.0);

        return 10.0 * std::log10 (power / points);
    };

    auto previous = -100.0, atZero = 0.0, atFull = 0.0;
    std::string line;

    for (const auto creme : { 0.0f, 0.125f, 0.25f, 0.375f, 0.5f, 0.625f, 0.75f, 0.875f, 1.0f })
    {
        const auto readings = lastSecond (sampleRate, withRange (creme, 10000.0f, 20000.0f), left, right);
        const auto reading = readings.mean();
        CHECK (readings.alwaysActive());
        CHECK_GREATER (reading, previous + 0.7);     // it rises with every eighth of Creme, by about a decibel

        if (creme <= 0.0f)
            atZero = reading;

        atFull = reading;
        previous = reading;
        if (static_cast<int> (8.0f * creme) % 2 == 0)
            line += "  " + std::to_string (static_cast<int> (100.0f * creme)) + " %: " + text (reading);
    }

    const auto lift = liftOverTheRange (1.0f);
    note ("pink, 10 kHz-open:" + line);
    note ("at 100 % the reading has risen by " + text (atFull - atZero) + " dB; the lift averaged over 10-20 kHz is " + text (lift) + " dB");

    CHECK_NEAR (atZero, 0.0, 0.7);
    CHECK_GREATER (atFull - atZero, 6.0);

    // A little less than the lift over the range itself: the range detector's high-pass has
    // a skirt below the low edge, where the lift is smaller, and the lift reaches down into
    // the body a little.
    CHECK_LESS (atFull - atZero, lift + 0.2);
    CHECK_GREATER (atFull - atZero, lift - 2.0);

    // The same at 20 %, where the plug-in starts: about 2 dB of lift, about 2 dB of reading.
    const auto atDefault = lastSecond (sampleRate, withRange (0.2f, 10000.0f, 20000.0f), left, right).mean();
    const auto defaultLift = liftOverTheRange (0.2f);
    note ("at 20 % the reading has risen by " + text (atDefault - atZero) + " dB; the lift averaged over 10-20 kHz is " + text (defaultLift) + " dB");
    CHECK_NEAR (atDefault - atZero, defaultLift, 0.6);
}

//==============================================================================
// M5: the level does not matter.

CREME_TEST (meteringIsIndependentOfLevel)
{
    // The same noise 20 dB up and 20 dB down. At Creme 0 the output is the input, and the
    // reading is a ratio. At 20 % the leveller is still below its knee at all three levels.
    const auto sampleRate = 48000.0;
    const auto numSamples = static_cast<int> (4.0 * sampleRate);

    for (const auto creme : { 0.0f, 0.2f })
    {
        auto lowest = 1.0e9, highest = -1.0e9;
        std::string line;

        for (const auto levelDb : { -46.0, -26.0, -6.0 })
        {
            const auto left = pinkNoise (sampleRate, numSamples, levelDb, 1);
            const auto right = pinkNoise (sampleRate, numSamples, levelDb, 2);
            const auto readings = lastSecond (sampleRate, withRange (creme, 10000.0f, 20000.0f), left, right);
            CHECK (readings.alwaysActive());
            lowest = std::min (lowest, readings.mean());
            highest = std::max (highest, readings.mean());
            line += "  " + std::to_string (static_cast<int> (levelDb)) + " dBFS: " + text (readings.mean());
        }

        note ("Creme " + std::to_string (static_cast<int> (100.0f * creme)) + " %:" + line);
        CHECK_LESS (highest - lowest, 0.3);
    }

    // Where the level does change the sound, the meter says so: at 100 % the leveller eases
    // the lift on a loud, bright input, and the reading comes down with it.
    {
        const auto quiet = lastSecond (sampleRate, withRange (1.0f, 10000.0f, 20000.0f),
                                       pinkNoise (sampleRate, numSamples, -26.0, 1), pinkNoise (sampleRate, numSamples, -26.0, 2)).mean();
        const auto loud = lastSecond (sampleRate, withRange (1.0f, 10000.0f, 20000.0f),
                                      pinkNoise (sampleRate, numSamples, -6.0, 1), pinkNoise (sampleRate, numSamples, -6.0, 2)).mean();
        note ("Creme 100 %:  -26 dBFS: " + text (quiet) + "  -6 dBFS: " + text (loud) + " (the leveller at work)");
        CHECK_LESS (loud, quiet - 1.0);
        CHECK_GREATER (loud, quiet - 6.0);
    }
}

//==============================================================================
// M6: Mix and Output.

CREME_TEST (meteringFollowsMixAndIgnoresOutputGain)
{
    const auto sampleRate = 48000.0;
    const auto numSamples = static_cast<int> (4.0 * sampleRate);
    const auto left = pinkNoise (sampleRate, numSamples, -26.0, 1);
    const auto right = pinkNoise (sampleRate, numSamples, -26.0, 2);

    // Mix 0 is the dry signal: the reading of Creme 0, whatever Creme is.
    const auto atZero = lastSecond (sampleRate, withRange (0.0f, 10000.0f, 20000.0f), left, right).mean();
    auto params = withRange (1.0f, 10000.0f, 20000.0f);
    const auto wet = lastSecond (sampleRate, params, left, right).mean();
    params.mix = 0.0f;
    const auto dry = lastSecond (sampleRate, params, left, right).mean();
    params.mix = 0.5f;
    const auto half = lastSecond (sampleRate, params, left, right).mean();

    note ("Creme 0: " + text (atZero) + "  Creme 100 %, Mix 0: " + text (dry) + "  Mix 50 %: " + text (half) + "  Mix 100 %: " + text (wet));
    CHECK_NEAR (dry, atZero, 0.01);
    CHECK_GREATER (half, dry + 1.0);
    CHECK_LESS (half, wet - 1.0);

    // The output gain scales the range and the body alike.
    auto lowest = 1.0e9, highest = -1.0e9;
    std::string line;

    for (const auto outputDb : { -24.0f, -6.0f, 0.0f, 12.0f })
    {
        params = withRange (0.5f, 10000.0f, 20000.0f);
        params.outputDb = outputDb;
        const auto readings = lastSecond (sampleRate, params, left, right);
        CHECK (readings.alwaysActive());
        lowest = std::min (lowest, readings.mean());
        highest = std::max (highest, readings.mean());
        line += "  " + std::to_string (static_cast<int> (outputDb)) + " dB: " + text (readings.mean());
    }

    note ("Creme 50 %, Output" + line);
    CHECK_LESS (highest - lowest, 0.02);
}

//==============================================================================
// M7: Delta, bypass and silence.

CREME_TEST (meteringIgnoresDelta)
{
    // In Delta the dry signal is not heard, but the meter goes on measuring the output as
    // it is without Delta: the same reading at every moment, also while Delta is switched.
    const auto sampleRate = 48000.0;
    const auto numSamples = static_cast<int> (3.0 * sampleRate);
    const auto left = pinkNoise (sampleRate, numSamples, -26.0, 1);
    const auto right = pinkNoise (sampleRate, numSamples, -26.0, 2);

    creme::Engine plain, delta, switched;

    for (auto* engine : { &plain, &delta, &switched })
    {
        engine->prepare (sampleRate, pollBlock, 2);
        engine->setMeteringEnabled (true);
    }

    auto params = withRange (0.6f, 6000.0f, 20000.0f);
    params.smooth = true;
    auto largest = 0.0;
    int compared = 0;

    for (int start = 0, block = 0; start + pollBlock <= numSamples; start += pollBlock, ++block)
    {
        creme::Metering shown[3];
        int index = 0;

        for (auto* engine : { &plain, &delta, &switched })
        {
            auto p = params;
            p.delta = index == 1 || (index == 2 && (block / 20) % 2 == 1);
            run (*engine, p, 2, left, right, start, start + pollBlock);
            shown[index++] = engine->getMetering();
        }

        CHECK (shown[0].active == shown[1].active && shown[0].active == shown[2].active);

        if (shown[0].active)
        {
            ++compared;
            largest = std::max (largest, std::abs (static_cast<double> (shown[0].airVersusPinkDb - shown[1].airVersusPinkDb)));
            largest = std::max (largest, std::abs (static_cast<double> (shown[0].airVersusPinkDb - shown[2].airVersusPinkDb)));
        }
    }

    note ("largest difference between the readings with and without Delta: " + std::to_string (largest) + " dB");
    CHECK_GREATER (compared, 200);
    CHECK_LESS (largest, 0.001);
}

CREME_TEST (meteringStopsForBypassSilenceAndWhenSwitchedOff)
{
    const auto sampleRate = 48000.0;
    const auto second = static_cast<int> (sampleRate);
    const auto left = pinkNoise (sampleRate, 8 * second, -26.0, 1);
    const auto right = pinkNoise (sampleRate, 8 * second, -26.0, 2);
    const std::vector<float> silence (static_cast<size_t> (8 * second), 0.0f);
    const auto params = withRange (0.3f, 10000.0f, 20000.0f);

    // How long it takes, from sample `from` on, until the meter is (or is no longer) active.
    const auto secondsUntil = [&] (creme::Engine& engine, const creme::EngineParams& p, const std::vector<float>& l,
                                   const std::vector<float>& r, int from, bool active)
    {
        for (int start = from; start + 64 <= from + 2 * second; start += 64)
        {
            juce::AudioBuffer<float> block (2, 64);
            block.copyFrom (0, 0, l.data() + start, 64);
            block.copyFrom (1, 0, r.data() + start, 64);
            engine.setParams (p);
            engine.process (block);

            if (engine.getMetering().active == active)
                return (start + 64 - from) / sampleRate;
        }

        return 1.0e9;
    };

    // Nothing is shown until the meter is asked for, and nothing before there is sound.
    {
        creme::Engine engine;
        engine.prepare (sampleRate, pollBlock, 2);
        CHECK (run (engine, params, 2, left, right, 0, second).neverActive());

        engine.setMeteringEnabled (true);
        CHECK (run (engine, params, 2, silence, silence, 0, second).neverActive());

        // Noise 50 dB further down is below what counts as sound (-70 dBFS in the body).
        const auto faint = pinkNoise (sampleRate, 2 * second, -76.0, 3);
        CHECK (run (engine, params, 2, faint, faint, 0, 2 * second).neverActive());
    }

    // Bypass.
    {
        creme::Engine engine;
        engine.prepare (sampleRate, pollBlock, 2);
        engine.setMeteringEnabled (true);
        const auto before = run (engine, params, 2, left, right, 0, 2 * second, second);
        CHECK (before.alwaysActive());

        auto bypassed = params;
        bypassed.bypassed = true;
        const auto off = secondsUntil (engine, bypassed, left, right, 2 * second, false);
        CHECK_LESS (off, 0.005);
        CHECK (run (engine, bypassed, 2, left, right, 3 * second, 4 * second).neverActive());

        const auto on = secondsUntil (engine, params, left, right, 4 * second, true);
        CHECK_LESS (on, 1.0);
        const auto after = run (engine, params, 2, left, right, 5 * second, 7 * second, 6 * second);
        CHECK (after.alwaysActive());
        CHECK_NEAR (after.mean(), before.mean(), 0.3);
        note ("bypass: no reading after " + std::to_string (1000.0 * off) + " ms; a reading again " + std::to_string (1000.0 * on)
              + " ms after it is lifted (" + text (before.mean()) + " before, " + text (after.mean()) + " after)");
    }

    // Silence, and sound again.
    {
        creme::Engine engine;
        engine.prepare (sampleRate, pollBlock, 2);
        engine.setMeteringEnabled (true);
        const auto before = run (engine, params, 2, left, right, 0, 2 * second, second);
        CHECK (before.alwaysActive());

        const auto off = secondsUntil (engine, params, silence, silence, 0, false);
        CHECK_LESS (off, 1.0);
        CHECK (run (engine, params, 2, silence, silence, 2 * second, 4 * second).neverActive());

        const auto on = secondsUntil (engine, params, left, right, 2 * second, true);
        CHECK_LESS (on, 1.0);
        const auto after = run (engine, params, 2, left, right, 4 * second, 6 * second, 5 * second);
        CHECK (after.alwaysActive());
        CHECK_NEAR (after.mean(), before.mean(), 0.3);
        note ("silence: no reading after " + std::to_string (1000.0 * off) + " ms; a reading again " + std::to_string (1000.0 * on)
              + " ms after sound returns (" + text (before.mean()) + " before, " + text (after.mean()) + " after)");
    }

    // After silence the meter starts afresh. Bright noise before it and pink noise after:
    // the first reading after the silence is the pink one already, with nothing of the
    // white noise left in it, and it comes a tenth of a second after the sound, when there
    // is enough of it to go by.
    {
        creme::Engine engine;
        engine.prepare (sampleRate, pollBlock, 2);
        engine.setMeteringEnabled (true);
        const auto flat = withRange (0.0f, 10000.0f, 20000.0f);
        const auto bright = noise (2 * second, 0.1, 9);
        CHECK_GREATER (run (engine, flat, 2, bright, bright, 0, 2 * second, second).mean(), 9.0);
        CHECK_LESS (secondsUntil (engine, flat, silence, silence, 0, false), 1.0);

        const auto on = secondsUntil (engine, flat, left, right, 0, true);
        const auto first = static_cast<double> (engine.getMetering().airVersusPinkDb);
        CHECK_GREATER (on, 0.05);
        CHECK_LESS (on, 0.3);
        CHECK_LESS (std::abs (first), 2.0);
        note ("white noise, silence, pink noise: the first reading comes after " + std::to_string (1000.0 * on) + " ms and is " + text (first) + " dB");
    }

    // Sound that falls away to a noise floor, not to nothing: the same. (-76 dBFS of pink
    // noise leaves the body filter 11 dB below what counts as sound.)
    {
        creme::Engine engine;
        engine.prepare (sampleRate, pollBlock, 2);
        engine.setMeteringEnabled (true);
        CHECK (run (engine, params, 2, left, right, 0, 2 * second, second).alwaysActive());

        const auto floor = pinkNoise (sampleRate, 4 * second, -76.0, 3);
        const auto off = secondsUntil (engine, params, floor, floor, 0, false);
        CHECK_LESS (off, 1.0);
        CHECK (run (engine, params, 2, floor, floor, 2 * second, 4 * second).neverActive());
        note ("a noise floor at -76 dBFS after the sound: no reading after " + std::to_string (1000.0 * off) + " ms");
    }

    // Switched off, and on again.
    {
        creme::Engine engine;
        engine.prepare (sampleRate, pollBlock, 2);
        engine.setMeteringEnabled (true);
        CHECK (run (engine, params, 2, left, right, 0, second, second / 2).alwaysActive());

        engine.setMeteringEnabled (false);
        CHECK (! engine.getMetering().active);                  // at once, before any more audio
        CHECK (run (engine, params, 2, left, right, second, 2 * second).neverActive());

        engine.setMeteringEnabled (true);
        CHECK (! engine.getMetering().active);                  // nothing left over from before
        CHECK_LESS (secondsUntil (engine, params, left, right, 2 * second, true), 1.0);
    }
}

CREME_TEST (meteringMovesLikeAMeter)
{
    // Both mean squares are smoothed with a time constant of 300 ms. White noise first
    // (+10.7 dB with the default range), then pink noise with the same level in the body
    // (3.6 dB less overall): what the white noise left in the range falls to 1/e in 300 ms,
    // which is 7.0 dB on the read-out, and after a second 1.4 dB are left. (A time constant
    // of 150 ms would show 4.0 dB after 300 ms, one of 600 ms 8.9 dB.)
    const auto sampleRate = 48000.0;
    const auto second = static_cast<int> (sampleRate);
    const auto whiteLeft = colouredNoise (sampleRate, 7 * second, 0.0, -26.0 + 3.6, 20.0, 20000.0, 3);
    const auto whiteRight = colouredNoise (sampleRate, 7 * second, 0.0, -26.0 + 3.6, 20.0, 20000.0, 4);
    const auto left = pinkNoise (sampleRate, 7 * second, -26.0, 1);
    const auto right = pinkNoise (sampleRate, 7 * second, -26.0, 2);
    const auto params = withRange (0.0f, 10000.0f, 20000.0f);

    creme::Engine engine;
    engine.prepare (sampleRate, pollBlock, 2);
    engine.setMeteringEnabled (true);
    const auto before = run (engine, params, 2, whiteLeft, whiteRight, 0, 3 * second, 2 * second);
    CHECK (before.alwaysActive());
    CHECK_NEAR (before.mean(), 10.7, 0.5);

    const auto readingAfter = [&] (double from, double to)
    {
        run (engine, params, 2, left, right, 3 * second + static_cast<int> (from * sampleRate), 3 * second + static_cast<int> (to * sampleRate));
        const auto shown = engine.getMetering();
        CHECK (shown.active);
        return static_cast<double> (shown.airVersusPinkDb);
    };

    const auto early = readingAfter (0.0, 0.3);
    const auto later = readingAfter (0.3, 1.0);
    const auto settled = run (engine, params, 2, left, right, 4 * second, 7 * second, 6 * second).mean();

    note ("white noise " + text (before.mean()) + " dB, then pink: " + text (early) + " dB after 300 ms, " + text (later)
          + " dB after 1 s, " + text (settled) + " dB in the end");
    CHECK_NEAR (settled, 0.0, 0.5);
    CHECK_GREATER (early - settled, 6.0);
    CHECK_LESS (early - settled, 8.0);
    CHECK_GREATER (later - settled, 0.7);
    CHECK_LESS (later - settled, 2.2);
}

CREME_TEST (meteringStaysWithinItsLimits)
{
    // Nothing at all in the range (a 60 Hz tone, the default range): the reading stops at
    // -60 dB, the lowest the meter shows, and stays there.
    const auto sampleRate = 48000.0;
    const auto tone = test::sine (60.0, 0.5, sampleRate, static_cast<int> (3.0 * sampleRate));
    const auto readings = lastSecond (sampleRate, withRange (0.5f, 10000.0f, 20000.0f), tone, tone);

    CHECK (readings.finite && readings.alwaysActive());
    CHECK_NEAR (readings.lowest, -60.0, 1.0e-6);
    CHECK_NEAR (readings.highest, -60.0, 1.0e-6);
}

//==============================================================================
// M8: every sample rate, hostile input, reset() and prepare().

CREME_TEST (meteringIsStableAtEverySampleRate)
{
    // Below 44.1 kHz the engine's range comes down with the sample rate, and the meter's
    // with it. Pink noise that ends where the meter's range ends still reads 0.
    for (const auto sampleRate : { 8000.0, 11025.0, 16000.0, 22050.0, 32000.0, 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0, 384000.0 })
    {
        const auto numSamples = static_cast<int> (2.0 * sampleRate);
        const auto top = std::min (20000.0, 0.45 * sampleRate);
        const auto left = colouredNoise (sampleRate, numSamples, 1.0, -26.0, 20.0, top, 1);
        const auto right = colouredNoise (sampleRate, numSamples, 1.0, -26.0, 20.0, top, 2);
        std::string line;

        for (const auto& range : { Range { 10000.0f, 20000.0f }, Range { 1000.0f, 2000.0f }, Range { 16000.0f, 20000.0f } })
        {
            for (const auto creme : { 0.0f, 1.0f })
            {
                auto params = withRange (creme, range.lowHz, range.highHz);
                params.smooth = creme > 0.0f;

                const auto pink = lastSecond (sampleRate, params, left, right);
                CHECK_MSG (pink.finite && pink.alwaysActive(), "no steady reading at " << sampleRate << " Hz");
                CHECK_MSG (std::abs (pink.mean()) < (creme > 0.0f ? 12.0 : 1.0), "pink noise reads " << pink.mean() << " dB at " << sampleRate
                                                                                      << " Hz, Creme " << creme << ", from " << range.lowHz);
                CHECK_LESS (pink.highest - pink.lowest, 1.5);

                if (creme <= 0.0f)
                    line += "  " + std::to_string (static_cast<int> (range.lowHz)) + "-" + std::to_string (static_cast<int> (range.highHz))
                            + ": " + text (pink.mean());
            }
        }

        // Loud white noise up to Nyquist, in one channel only, with everything switched on.
        auto params = withRange (1.0f, 10000.0f, 20000.0f);
        params.smooth = true;
        const auto white = noise (numSamples, 0.5, 5);
        const auto loud = lastSecond (sampleRate, params, white, white, 1);
        CHECK (loud.finite && loud.alwaysActive());
        CHECK_LESS (std::abs (loud.mean()), 40.0);

        note ("pink 20 Hz-top at " + std::to_string (static_cast<int> (sampleRate)) + " Hz:" + line + "   white, mono, Creme 100 %: " + text (loud.mean()));
    }
}

CREME_TEST (meteringRecoversFromNonFiniteInput)
{
    const auto sampleRate = 48000.0;
    const auto second = static_cast<int> (sampleRate);
    const auto left = pinkNoise (sampleRate, 4 * second, -26.0, 1);
    const auto right = pinkNoise (sampleRate, 4 * second, -26.0, 2);
    const auto params = withRange (0.5f, 6000.0f, 12000.0f);
    const auto expected = lastSecond (sampleRate, params, left, right).mean();

    // (The last two are finite and their squares are too: no NaN comes of them. But they are
    // 200 dB and 300 dB over full scale, and smoothed with the rest they, and what they leave
    // ringing in the filters, would stand in the reading for a quarter of a minute. The meter
    // throws them away as it does a NaN, and waits for the filters.)
    for (const auto poison : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                               -std::numeric_limits<float>::infinity(), 3.0e38f, 1.0e10f, -1.0e15f })
    {
        creme::Engine engine;
        engine.prepare (sampleRate, pollBlock, 2);
        engine.setMeteringEnabled (true);
        CHECK (run (engine, params, 2, left, right, 0, second, second / 2).alwaysActive());

        // A burst of it: whatever the meter shows meanwhile is a number, and not a wild one.
        auto bad = left;

        for (int i = second; i < second + 300; ++i)
            bad[static_cast<size_t> (i)] = poison;

        const auto during = run (engine, params, 2, bad, right, second, second + 4 * pollBlock);
        CHECK (during.finite);
        CHECK (during.neverActive() || (during.lowest >= -60.0 && during.highest <= 60.0));

        // Clean input again: a reading within a second, and the right one once it has settled.
        const auto settling = run (engine, params, 2, left, right, second + 4 * pollBlock, 2 * second + 4 * pollBlock);
        CHECK (settling.finite);
        CHECK_GREATER (settling.active, 0);

        const auto after = run (engine, params, 2, left, right, 2 * second + 4 * pollBlock, 4 * second, 3 * second);
        CHECK (after.finite && after.alwaysActive());
        CHECK_NEAR (after.mean(), expected, 0.3);
    }
}

CREME_TEST (meteringStartsFreshAfterResetAndPrepare)
{
    // After reset() or prepare() the meter shows nothing, and what it shows next is what a
    // new engine shows: nothing is left of the bright noise it heard before.
    const auto sampleRate = 48000.0;
    const auto second = static_cast<int> (sampleRate);
    const auto bright = noise (2 * second, 0.25, 9);
    const auto left = pinkNoise (sampleRate, 2 * second, -26.0, 1);
    const auto right = pinkNoise (sampleRate, 2 * second, -26.0, 2);
    const auto params = withRange (0.0f, 10000.0f, 20000.0f);

    for (const auto usePrepare : { false, true })
    {
        creme::Engine used, fresh;

        for (auto* engine : { &used, &fresh })
        {
            engine->prepare (sampleRate, pollBlock, 2);
            engine->setMeteringEnabled (true);
        }

        const auto before = run (used, params, 2, bright, bright, 0, 2 * second, second);
        CHECK (before.alwaysActive());
        CHECK_GREATER (before.mean(), 9.0);

        if (usePrepare)
            used.prepare (sampleRate, pollBlock, 2);
        else
            used.reset();

        CHECK (! used.getMetering().active);

        auto identical = true;
        int shown = 0;

        for (int start = 0; start + pollBlock <= 2 * second; start += pollBlock)
        {
            run (used, params, 2, left, right, start, start + pollBlock);
            run (fresh, params, 2, left, right, start, start + pollBlock);
            const auto a = used.getMetering(), b = fresh.getMetering();
            identical = identical && a.active == b.active && juce::exactlyEqual (a.airVersusPinkDb, b.airVersusPinkDb);
            shown += a.active ? 1 : 0;

            if (a.active)
                CHECK_LESS (std::abs (static_cast<double> (a.airVersusPinkDb)), 2.0);   // from the first reading on
        }

        CHECK (identical);
        CHECK_GREATER (shown, 150);
    }
}

CREME_TEST (meteringIsLinkedAcrossChannels)
{
    // The mean power over the channels is measured: two equal channels read as one, a
    // silent channel next to a sounding one changes nothing, and the block size does not
    // matter either.
    const auto sampleRate = 48000.0;
    const auto numSamples = static_cast<int> (4.0 * sampleRate);
    const auto pink = pinkNoise (sampleRate, numSamples, -26.0, 1);
    const std::vector<float> silence (static_cast<size_t> (numSamples), 0.0f);
    const auto params = withRange (0.4f, 6000.0f, 20000.0f);

    const auto mono = lastSecond (sampleRate, params, pink, pink, 1).mean();
    const auto both = lastSecond (sampleRate, params, pink, pink, 2).mean();
    const auto leftOnly = lastSecond (sampleRate, params, pink, silence, 2).mean();
    const auto rightOnly = lastSecond (sampleRate, params, silence, pink, 2).mean();

    note ("mono " + text (mono) + "  two equal channels " + text (both) + "  left only " + text (leftOnly) + "  right only " + text (rightOnly));
    CHECK_NEAR (both, mono, 0.01);
    CHECK_NEAR (leftOnly, mono, 0.01);
    CHECK_NEAR (rightOnly, mono, 0.01);

    for (const auto blockSize : { 1, 37, 4096 })
    {
        creme::Engine engine;
        engine.prepare (sampleRate, blockSize, 2);
        engine.setMeteringEnabled (true);
        auto buffer = test::toBuffer (pink, 2);
        test::processInBlocks (engine, buffer, params, blockSize);
        CHECK (engine.getMetering().active);

        creme::Engine reference;
        reference.prepare (sampleRate, pollBlock, 2);
        reference.setMeteringEnabled (true);
        auto other = test::toBuffer (pink, 2);
        test::processInBlocks (reference, other, params, pollBlock);
        CHECK_NEAR (engine.getMetering().airVersusPinkDb, reference.getMetering().airVersusPinkDb, 0.01);
    }
}

CREME_TEST (meteringNeverAllocatesWhileProcessing)
{
    // Everything the audio thread and the interface do with the meter while audio runs:
    // measuring with the range still and moving, through silence, bypass and a reset, being
    // switched on and off, and being read. None of it may allocate.
    const auto input = noise (96000, 0.25);
    const auto before = test::allocationsCounted();
    int readings = 0;

    for (const auto channels : { 1, 2 })
    {
        creme::Engine engine;
        engine.prepare (48000.0, 512, channels);
        auto buffer = test::toBuffer (input, channels);

        for (int i = 30000; i < 50000; ++i)     // a stretch of silence: the gate closes and opens
            for (int channel = 0; channel < channels; ++channel)
                buffer.setSample (channel, i, 0.0f);

        creme::EngineParams params;

        test::countAllocations (true);
        engine.setMeteringEnabled (true);

        for (int start = 0, block = 0; start + 480 <= buffer.getNumSamples(); start += 480, ++block)
        {
            params.creme = block % 3 == 0 ? 1.0f : 0.3f;
            params.lowHz = block < 100 ? 10000.0f : 1000.0f * std::exp2 (2.0f + 2.0f * std::sin (0.3f * static_cast<float> (block)));
            params.highHz = block % 5 == 0 ? 12000.0f : 20000.0f;
            params.smooth = (block / 7) % 2 == 0;
            params.delta = (block / 11) % 2 == 1;
            params.bypassed = (block / 23) % 4 == 3;

            if (block % 40 == 39)
                engine.setMeteringEnabled (block % 80 == 79);

            if (block == 150)
                engine.reset();

            juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), channels, start, 480);
            engine.setParams (params);
            engine.process (view);
            readings += engine.getMetering().active ? 1 : 0;
        }

        engine.setMeteringEnabled (false);
        test::countAllocations (false);
    }

    const auto allocations = test::allocationsCounted() - before;
    CHECK_MSG (allocations == 0, allocations << " allocations with the meter at work");
    CHECK_GREATER (readings, 50);       // and it was at work

    // The counter itself works. The pointer is volatile so that the compiler cannot decide
    // the allocation is not needed and leave it out (clang does).
    test::countAllocations (true);
    std::vector<float>* volatile something = new std::vector<float> (64);
    test::countAllocations (false);
    CHECK (test::allocationsCounted() > before);
    delete something;
}

//==============================================================================
// M9: the meter is read from another thread.

CREME_TEST (meteringCanBeReadFromAnotherThread)
{
    // The interface's thread reads the meter and switches it on and off while the audio
    // thread works. Every value it sees is a whole one: finite, within the meter's limits,
    // and never a reading while the meter is switched off.
    const auto sampleRate = 48000.0;
    const auto numSamples = static_cast<int> (2.0 * sampleRate);
    const auto left = pinkNoise (sampleRate, numSamples, -26.0, 1);
    const auto right = pinkNoise (sampleRate, numSamples, -26.0, 2);

    creme::Engine engine;
    engine.prepare (sampleRate, 64, 2);
    engine.setMeteringEnabled (true);

    std::atomic<bool> running { true };
    std::atomic<unsigned> reads { 0 }, readings { 0 }, broken { 0 };

    std::thread reader ([&]
    {
        auto enabled = true;

        for (unsigned i = 0; running.load(); ++i)
        {
            const auto shown = engine.getMetering();
            ++reads;
            readings += shown.active ? 1u : 0u;

            if (! std::isfinite (shown.airVersusPinkDb) || std::abs (shown.airVersusPinkDb) > 60.0f
                || (! shown.active && ! juce::exactlyEqual (shown.airVersusPinkDb, 0.0f))
                || (shown.active && ! enabled))
                ++broken;

            if (i % 400000u == 399999u)     // on for a while, off for a while
            {
                enabled = ! enabled;
                engine.setMeteringEnabled (enabled);
            }

            if (i % 64u == 0u)
                std::this_thread::yield();
        }
    });

    auto params = withRange (0.5f, 8000.0f, 20000.0f);
    juce::AudioBuffer<float> block (2, 64);

    // At least twenty passes, and on until the other thread has had its turn (on a busy
    // machine it may be kept waiting).
    for (int pass = 0; pass < 2000 && (pass < 20 || readings.load() < 1000u); ++pass)
    {
        for (int start = 0; start + 64 <= numSamples; start += 64)
        {
            block.copyFrom (0, 0, left.data() + start, 64);
            block.copyFrom (1, 0, right.data() + start, 64);
            params.lowHz = (start / 6400) % 2 == 0 ? 8000.0f : 3000.0f;     // the range keeps moving
            engine.setParams (params);
            engine.process (block);
        }
    }

    running = false;
    reader.join();

    note (std::to_string (reads.load()) + " reads from the other thread, " + std::to_string (readings.load()) + " of them with a reading");
    CHECK_GREATER (reads.load(), 999u);
    CHECK_GREATER (readings.load(), 999u);
    CHECK (broken.load() == 0u);
}
