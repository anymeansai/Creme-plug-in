// Smooth: Creme does not add to what is already bright or harsh, judged against the rest of the track.
//
// The plug-in's Smooth (the engine with the cream stage, at the end of this file) keeps every band of the
// output from going past a pink balance with the body of the track (the pink ceiling), and holds the lift
// back on narrow resonances, hard "s" sounds and spitty transients, and a presence region that stands out;
// a dull top keeps its lift. The tests before that section pin what the two Smooths share (off is off, no
// latency, no allocation, only the added signal is touched, stability, stereo, robustness) and, on the
// engine before the cream stage (setCreamStage (false), for comparisons only), the Smooth it has always had.
//
// Every test here measures the engine from the outside. Set CREME_TEST_NOTES in the
// environment to have the measured numbers printed as well:
//
//   CREME_TEST_NOTES=1 CremeTests smooth

#include "Measure.h"
#include "TestFramework.h"
#include "Voice.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <functional>
#include <limits>
#include <new>
#include <numeric>

//==============================================================================
// Counts allocations while a test asks for it, so that "the audio thread never allocates"
// can be measured. Replacing these two operators covers every form of new and delete.
namespace
{
std::atomic<bool> countingAllocations { false };
std::atomic<int> allocationCount { 0 };
} // namespace

// Kept out of line: inlined into a container's own allocation code, GCC sees free() next to
// the standard operator new and warns about a mismatch that is not there.
#if defined (__GNUC__)
 #define CREME_NOINLINE __attribute__ ((noinline))
#else
 #define CREME_NOINLINE
#endif

CREME_NOINLINE void* operator new (std::size_t size)
{
    if (countingAllocations.load (std::memory_order_relaxed))
        allocationCount.fetch_add (1, std::memory_order_relaxed);

    if (auto* memory = std::malloc (size > 0 ? size : 1))
        return memory;

    throw std::bad_alloc();
}

CREME_NOINLINE void operator delete (void* memory) noexcept
{
    std::free (memory);
}

CREME_NOINLINE void operator delete (void* memory, std::size_t) noexcept
{
    std::free (memory);
}

// The same counter for the tests in the other files (declared in Measure.h).
namespace test
{
void countAllocations (bool on) noexcept    { countingAllocations = on; }
int allocationsCounted() noexcept           { return allocationCount; }
} // namespace test

//==============================================================================
namespace
{

using test::noise;
using test::allFinite;
using Complex = juce::dsp::Complex<float>;

void note (const std::string& text)
{
    static const auto wanted = juce::SystemStats::getEnvironmentVariable ("CREME_TEST_NOTES", {}).isNotEmpty();

    if (wanted)
        std::printf ("    note: %s\n", text.c_str());
}

#define NOTE(message)                 \
    do                                \
    {                                 \
        std::ostringstream cremeNote; \
        cremeNote << message;         \
        note (cremeNote.str());       \
    } while (false)

double powerToDb (double power)   { return 10.0 * std::log10 (std::max (power, 1.0e-30)); }

creme::EngineParams settings (float amount, float lowHz, float highHz = 20000.0f, bool smooth = false, bool delta = false)
{
    creme::EngineParams params;
    params.creme = amount;
    params.lowHz = lowHz;
    params.highHz = highHz;
    params.smooth = smooth;
    params.delta = delta;
    return params;
}

//==============================================================================
// Signals

using test::periodicNoise;
using test::tilted;

/** Pink noise with a band of noise `width` octaves wide around `centre` on top of it,
    excessDb above the pink noise's own level in that band. */
std::function<double (double)> pinkWithHarshBand (double centre, double excessDb, double width = 1.0 / 6.0)
{
    return [=] (double frequency)
    {
        const auto inBand = frequency >= centre * std::exp2 (-0.5 * width) && frequency <= centre * std::exp2 (0.5 * width);
        return tilted (0.0) (frequency) * (inBand ? 1.0 + std::pow (10.0, excessDb / 10.0) : 1.0);
    };
}

/** Power in every FFT bin of 2^order samples, without a window: for a signal that repeats
    with that period. */
std::vector<double> binPowers (const float* samples, int order)
{
    const auto size = static_cast<size_t> (1) << order;
    std::vector<Complex> signal (size), spectrum (size);

    for (size_t i = 0; i < size; ++i)
        signal[i] = { samples[i], 0.0f };

    juce::dsp::FFT (order).perform (signal.data(), spectrum.data(), false);

    std::vector<double> powers (size / 2 + 1);

    for (size_t bin = 0; bin < powers.size(); ++bin)
        powers[bin] = static_cast<double> (std::norm (spectrum[bin]));

    return powers;
}

/** The sum of the bins from lowHz up to highHz. */
double bandPower (const std::vector<double>& powers, double sampleRate, double lowHz, double highHz)
{
    const auto binHz = sampleRate / static_cast<double> (2 * (powers.size() - 1));
    double sum = 0.0;

    for (size_t bin = 1; bin < powers.size(); ++bin)
        if (static_cast<double> (bin) * binHz >= lowHz && static_cast<double> (bin) * binHz < highHz)
            sum += powers[bin];

    return sum;
}

/** Level of `output` over `input` in dB, in the band `width` octaves wide around `centre`. */
double bandDb (const std::vector<double>& output, const std::vector<double>& input, double sampleRate, double centre, double width)
{
    const auto low = centre * std::exp2 (-0.5 * width), high = centre * std::exp2 (0.5 * width);
    return powerToDb (bandPower (output, sampleRate, low, high) / bandPower (input, sampleRate, low, high));
}

/** The centres of the third-octave bands from 2 kHz to 16 kHz. */
std::vector<double> thirdOctaves()
{
    std::vector<double> centres;

    for (int i = 0; i < 10; ++i)
        centres.push_back (2000.0 * std::exp2 (i / 3.0));

    return centres;
}

//==============================================================================
// Running the engine

/** Whether the engines made here have the cream stage (density and sheen). Smooth's own law
    is measured on the engine as it was before the stage, where the lift Smooth starts from is
    the curve itself: see WithoutTheCreamStage. What Smooth does on top of the stage is pinned in
    EngineCream.cpp. */
bool withCreamStage = true;

/** For the length of a test: the engines made by process() are the engine before the stage. */
struct WithoutTheCreamStage
{
    WithoutTheCreamStage()  { withCreamStage = false; }
    ~WithoutTheCreamStage() { withCreamStage = true; }
};

/** Runs the signal through a new engine `passes` times in a row, the same on every
    channel, and returns the first channel of the last pass: for a signal that repeats,
    the last pass is the steady state. */
std::vector<float> process (const std::vector<float>& input, const creme::EngineParams& params, double sampleRate,
                            int passes = 1, int channels = 1, int blockSize = 512)
{
    creme::Engine engine;
    engine.setCreamStage (withCreamStage);
    engine.prepare (sampleRate, 512, channels);
    engine.setParams (params);
    engine.reset();

    juce::AudioBuffer<float> buffer;

    for (int pass = 0; pass < passes; ++pass)
    {
        buffer = test::toBuffer (input, channels);
        test::processInBlocks (engine, buffer, params, blockSize);
    }

    return { buffer.getReadPointer (0), buffer.getReadPointer (0) + buffer.getNumSamples() };
}

/** Bin powers of the engine's steady output for noise that repeats every 2^order samples. */
std::vector<double> steadyPowers (const std::vector<float>& input, const creme::EngineParams& params, double sampleRate, int order)
{
    return binPowers (process (input, params, sampleRate, 2).data(), order);
}

/** What Smooth withholds in each third-octave band from 2 kHz to 16 kHz, in dB of the added
    signal (zero or less): the level of what is added with Smooth on over the level with it
    off, both heard through Delta. */
std::vector<double> withheldDb (const std::vector<float>& input, creme::EngineParams params, double sampleRate, int order)
{
    params.delta = true;
    params.smooth = false;
    const auto off = steadyPowers (input, params, sampleRate, order);
    params.smooth = true;
    const auto on = steadyPowers (input, params, sampleRate, order);

    std::vector<double> out;

    for (const auto centre : thirdOctaves())
        out.push_back (bandDb (on, off, sampleRate, centre, 1.0 / 3.0));

    return out;
}

double largestDifference (const std::vector<double>& a, const std::vector<double>& b)
{
    double worst = 0.0;

    for (size_t i = 0; i < std::min (a.size(), b.size()); ++i)
        worst = std::max (worst, std::abs (a[i] - b[i]));

    return worst;
}

std::string list (const std::vector<double>& values)
{
    std::ostringstream s;
    s.precision (2);
    s << std::fixed;

    for (const auto value : values)
        s << " " << value;

    return s.str();
}

/** The largest difference between one sample and the next, from sample `from` onwards. */
double largestStep (const float* samples, int from, int numSamples)
{
    double largest = 0.0;

    for (int i = std::max (from, 1); i < numSamples; ++i)
        largest = std::max (largest, std::abs (static_cast<double> (samples[i]) - static_cast<double> (samples[i - 1])));

    return largest;
}

int differingSamples (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int from, int to)
{
    int count = 0;

    for (int channel = 0; channel < std::min (a.getNumChannels(), b.getNumChannels()); ++channel)
        for (int i = from; i < to; ++i)
            if (! juce::exactlyEqual (a.getSample (channel, i), b.getSample (channel, i)))
                ++count;

    return count;
}

const int noiseOrder = 16;     // 1.4 seconds at 48 kHz

} // namespace

//==============================================================================
// With Smooth off the engine is the engine it was.

CREME_TEST (smoothIsOffUnlessAskedFor)
{
    CHECK (! creme::EngineParams().smooth);

    // Off and on are different things: white noise is bright, so Smooth has work to do.
    const auto input = noise (24000, 0.25);
    const auto off = process (input, settings (1.0f, 6000.0f), 48000.0);
    const auto on = process (input, settings (1.0f, 6000.0f, 20000.0f, true), 48000.0);

    double difference = 0.0;

    for (size_t i = 12000; i < input.size(); ++i)
        difference = std::max (difference, std::abs (static_cast<double> (on[i]) - static_cast<double> (off[i])));

    CHECK_GREATER (test::gainToDb (difference), -30.0);
}

CREME_TEST (smoothOffLeavesNoTrace)
{
    // Smooth only ever takes something away from what is added. Once it has been switched
    // off and has faded out (well within 200 ms) the output is, bit for bit, that of an
    // engine on which Smooth was never used: the filters and the leveller never knew.
    // The input is loud, so the leveller is working, and the amount and the range move.
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        const auto blockSize = 256;
        const auto numSamples = blockSize * static_cast<int> (sampleRate / blockSize);   // about a second
        const auto offAt = blockSize * (numSamples / (2 * blockSize));
        const auto input = noise (numSamples, 0.5);

        creme::Engine plainEngine, usedEngine;
        plainEngine.prepare (sampleRate, blockSize, 2);
        usedEngine.prepare (sampleRate, blockSize, 2);

        auto plain = test::toBuffer (input, 2);
        auto used = test::toBuffer (input, 2);

        for (int start = 0, block = 0; start < numSamples; start += blockSize, ++block)
        {
            creme::EngineParams params;
            params.creme = start < numSamples / 4 ? 0.8f : 1.0f;
            params.lowHz = start < 3 * (numSamples / 4) ? 3000.0f : 5000.0f;
            params.mix = 0.7f;
            params.outputDb = -2.0f;

            // On for a quarter of a second, then switched with every block, then off for good.
            auto withSmooth = params;
            withSmooth.smooth = start < offAt && (start < offAt / 2 || block % 2 == 0);

            juce::AudioBuffer<float> plainView (plain.getArrayOfWritePointers(), 2, start, blockSize);
            plainEngine.setParams (params);
            plainEngine.process (plainView);

            juce::AudioBuffer<float> usedView (used.getArrayOfWritePointers(), 2, start, blockSize);
            usedEngine.setParams (withSmooth);
            usedEngine.process (usedView);
        }

        const auto settled = offAt + static_cast<int> (0.2 * sampleRate);

        CHECK_MSG (differingSamples (plain, used, settled, numSamples) == 0,
                   sampleRate << " Hz: " << differingSamples (plain, used, settled, numSamples)
                              << " samples still differ 200 ms after Smooth was switched off");

        // While Smooth was on, the two were nothing alike.
        CHECK_GREATER (differingSamples (plain, used, offAt / 4, offAt / 2), (offAt / 4) * 2 * 9 / 10);
    }
}

//==============================================================================
// No latency, nothing allocated while audio runs.

CREME_TEST (smoothAddsNoLatency)
{
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        creme::Engine engine;
        engine.prepare (sampleRate, 512, 2);
        engine.setParams (settings (1.0f, 6000.0f, 20000.0f, true));
        CHECK (engine.getLatencySamples() == 0);

        // What is added in answer to a click starts on the click's own sample, and for the
        // first control period it is exactly what it is without Smooth.
        std::vector<float> click (512, 0.0f);
        click[0] = 0.5f;

        const auto off = process (click, settings (1.0f, 6000.0f, 20000.0f, false, true), sampleRate);
        const auto on = process (click, settings (1.0f, 6000.0f, 20000.0f, true, true), sampleRate);

        CHECK_GREATER (std::abs (on[0]), 0.1f);

        for (size_t i = 0; i < 16; ++i)
            CHECK (juce::exactlyEqual (on[i], off[i]));
    }
}

CREME_TEST (smoothNeverAllocatesWhileProcessing)
{
    int allocations = 0;
    allocationCount = 0;    // whatever another test left behind

    for (const auto channels : { 1, 2 })
    {
        creme::Engine engine;
        engine.prepare (48000.0, 512, channels);

        const auto input = noise (48000, 0.25);
        auto buffer = test::toBuffer (input, channels);
        creme::EngineParams params;

        countingAllocations = true;

        for (int start = 0, block = 0; start + 480 <= buffer.getNumSamples(); start += 480, ++block)
        {
            // Smooth on and off, and everything else moving while it works.
            params.smooth = (block / 7) % 2 == 0;
            params.creme = block % 3 == 0 ? 1.0f : 0.3f;
            params.lowHz = block % 2 == 0 ? 2000.0f : 9000.0f;
            params.highHz = block % 5 == 0 ? 12000.0f : 20000.0f;
            params.delta = (block / 11) % 2 == 1;

            juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), channels, start, 480);
            engine.setParams (params);
            engine.process (view);
        }

        engine.reset();
        countingAllocations = false;
        allocations = allocationCount;
    }

    CHECK_MSG (allocations == 0, allocations << " allocations in setParams(), process() and reset()");

    // The counter itself works. The pointer is volatile so that the compiler cannot decide
    // the allocation is not needed and leave it out (clang does).
    countingAllocations = true;
    std::vector<float>* volatile something = new std::vector<float> (64);
    countingAllocations = false;
    CHECK (allocationCount > allocations);
    delete something;
    allocationCount = 0;
}

//==============================================================================
// Only the added signal is touched.

CREME_TEST (smoothAtZeroAmountIsTheInput)
{
    // Nothing is added at Creme = 0, so there is nothing to withhold: the output is the
    // input bit for bit, however harsh.
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        for (const auto channels : { 1, 2 })
        {
            auto input = noise (16384, 0.5);
            const auto tone = test::sine (5000.0, 0.4, sampleRate, 16384);

            for (size_t i = 0; i < input.size(); ++i)
                input[i] += tone[i];

            creme::Engine engine;
            engine.prepare (sampleRate, 512, channels);

            auto buffer = test::toBuffer (input, channels);
            test::processInBlocks (engine, buffer, settings (0.0f, 3000.0f, 20000.0f, true), 512);

            int different = 0;

            for (int channel = 0; channel < channels; ++channel)
                for (int i = 0; i < buffer.getNumSamples(); ++i)
                    if (! juce::exactlyEqual (buffer.getSample (channel, i), input[static_cast<size_t> (i)]))
                        ++different;

            CHECK_MSG (different == 0, sampleRate << " Hz, " << channels << " channel(s): " << different << " samples are not the input");
        }
    }
}

CREME_TEST (smoothDeltaIsStillWhatIsAddedInsideTheRange)
{
    // With Smooth working, Delta is still Delta off minus the dry signal at the output
    // gain, inside the range (outside it Delta is silent: see EngineDelta.cpp).
    struct Setting { float creme, lowHz, highHz, mix, outputDb; };

    const Setting list[] = { { 1.0f, 3000.0f, 20000.0f, 1.0f, 0.0f },
                             { 0.7f, 2000.0f, 12000.0f, 0.6f, -3.0f },
                             { 0.4f, 6000.0f, 20000.0f, 0.35f, 6.0f } };

    const auto numSamples = 24000;
    auto input = noise (numSamples, 0.3);
    const auto tone = test::sine (7000.0, 0.2, 48000.0, numSamples);

    for (size_t i = 0; i < input.size(); ++i)
        input[i] += tone[i];

    for (const auto& setting : list)
    {
        auto params = settings (setting.creme, setting.lowHz, setting.highHz, true);
        params.mix = setting.mix;
        params.outputDb = setting.outputDb;

        const auto whole = process (input, params, 48000.0, 1, 2);
        params.delta = true;
        const auto added = process (input, params, 48000.0, 1, 2);
        params.smooth = false;
        const auto addedWithoutSmooth = process (input, params, 48000.0, 1, 2);

        const auto gain = static_cast<float> (test::dbToGain (static_cast<double> (setting.outputDb)));
        std::vector<float> difference (input.size());
        double smoothDoes = 0.0;

        for (size_t i = 0; i < input.size(); ++i)
        {
            difference[i] = whole[i] - gain * input[i];

            if (i >= input.size() / 2)
                smoothDoes = std::max (smoothDoes, std::abs (static_cast<double> (added[i]) - static_cast<double> (addedWithoutSmooth[i])));
        }

        const auto from = 1.25 * setting.lowHz;
        const auto to = setting.highHz >= 20000.0f ? 18000.0 : 0.85 * setting.highHz;
        const auto heard = test::bandPowerDb (added.data(), numSamples, 48000.0, from, to);
        const auto wholeDifference = test::bandPowerDb (difference.data(), numSamples, 48000.0, from, to);

        CHECK_MSG (std::abs (heard - wholeDifference) < 0.5,
                   "creme " << setting.creme << ": inside the range Delta is " << heard << " dB, what is added " << wholeDifference << " dB");
        CHECK_MSG (test::gainToDb (smoothDoes) > -40.0, "creme " << setting.creme << ": Smooth changes what is added by only " << test::gainToDb (smoothDoes) << " dBFS");
    }
}

CREME_TEST (smoothNeverCutsTheDrySignal)
{
    // A steady tone is the harshest thing there is: Smooth withholds as much of its lift as
    // it ever does. However much that is, the tone never comes out below its level going
    // in: Smooth takes lift away and stops there, also around the edges of the range, where
    // what is added is out of phase with the dry signal. (Measured on the engine before the
    // cream stage: the stage's density can take a tone next to a closed band a little under
    // its level by itself, with Smooth or without; EngineCream.cpp keeps that small.)
    auto lowest = 100.0, mostWithheld = 0.0;
    std::string lowestAt;

    for (const auto low : { 1000.0f, 3000.0f, 6000.0f, 12000.0f })
    {
        for (const auto high : { 20000.0f, 14000.0f })
        {
            if (high < 1.25f * low)
                continue;

            for (const auto amount : { 0.4f, 1.0f })
            {
                for (double frequency = 1000.0; frequency < 19000.0; frequency *= std::exp2 (1.0 / 6.0))
                {
                    const auto on = test::gainDbAt (settings (amount, low, high, true), 48000.0, frequency, -30.0, 1, 512, false);

                    if (on < lowest)
                    {
                        std::ostringstream where;
                        where << frequency << " Hz with creme " << amount << ", range " << low << " to " << high << " Hz";
                        lowest = on;
                        lowestAt = where.str();
                    }

                    if (juce::exactlyEqual (low, 3000.0f) && juce::exactlyEqual (high, 20000.0f) && juce::exactlyEqual (amount, 1.0f) && frequency > 6000.0)
                        mostWithheld = std::max (mostWithheld, test::gainDbAt (settings (amount, low, high), 48000.0, frequency, -30.0, 1, 512, false) - on);
                }
            }
        }
    }

    NOTE ("lowest gain of a steady tone with Smooth on: " << lowest << " dB at " << lowestAt << "; most lift withheld from a tone: " << mostWithheld << " dB");
    CHECK_GREATER (lowest, -0.15);
    CHECK_GREATER (mostWithheld, 6.0);
}

//==============================================================================
// Silence.

CREME_TEST (smoothIdlesOnSilenceAndNearIt)
{
    // Below about -90 dBFS there is nothing to judge: nothing is withheld, however the
    // spectrum of what is left looks.
    const auto shape = pinkWithHarshBand (4500.0, 12.0);

    for (const auto level : { -95.0, -110.0 })
    {
        const auto quiet = withheldDb (periodicNoise (noiseOrder, 48000.0, 21, level, shape), settings (1.0f, 2000.0f), 48000.0, noiseOrder);
        NOTE ("input at " << level << " dBFS: withheld" << list (quiet));

        for (const auto band : quiet)
            CHECK_NEAR (band, 0.0, 0.1);
    }

    // The guard is a floor, not a gate: 20 dB further up Smooth is at work.
    const auto audible = withheldDb (periodicNoise (noiseOrder, 48000.0, 21, -70.0, shape), settings (1.0f, 2000.0f), 48000.0, noiseOrder);
    CHECK_LESS (*std::min_element (audible.begin(), audible.end()), -6.0);

    // Digital silence in, digital silence out, from the first sample on and after noise.
    creme::Engine engine;
    engine.prepare (48000.0, 512, 2);
    const auto params = settings (1.0f, 2000.0f, 20000.0f, true);

    juce::AudioBuffer<float> silence (2, 4800);
    silence.clear();
    test::processInBlocks (engine, silence, params, 512);
    CHECK_LESS (test::peakDb (silence.getReadPointer (0), 4800), -199.0);   // exact zeros read as -200

    auto loud = test::toBuffer (noise (48000, 0.5), 2);
    test::processInBlocks (engine, loud, params, 512);

    for (int pass = 0; pass < 20; ++pass)
    {
        silence.clear();
        test::processInBlocks (engine, silence, params, 512);
    }

    CHECK (allFinite (silence));
    CHECK_LESS (test::peakDb (silence.getReadPointer (0), 4800), -199.0);
}

//==============================================================================
// The engine before the cream stage keeps the Smooth it had: selectivity.

CREME_TEST (smoothWithholdsANarrowHarshComponent)
{
    // Pink noise with a sixth of an octave of noise 12 dB above it. On that band the lift
    // drops to under 30 % of what it is without Smooth (in dB); an octave or more away it
    // stays where it was. Smooth's own law, so on the engine before the cream stage, whose
    // density already takes some lift off such a band by itself (EngineCream.cpp).
    const WithoutTheCreamStage today;

    for (const auto low : { 2000.0f, 1000.0f })
    {
        for (const auto centre : { 4500.0, 3000.0, 7000.0, 10000.0 })
        {
            const auto input = periodicNoise (noiseOrder, 48000.0, 1, -20.0, pinkWithHarshBand (centre, 12.0));
            const auto in = binPowers (input.data(), noiseOrder);
            const auto off = steadyPowers (input, settings (1.0f, low), 48000.0, noiseOrder);
            const auto on = steadyPowers (input, settings (1.0f, low, 20000.0f, true), 48000.0, noiseOrder);

            const auto liftOff = bandDb (off, in, 48000.0, centre, 1.0 / 6.0);
            const auto liftOn = bandDb (on, in, 48000.0, centre, 1.0 / 6.0);
            double farChange = 0.0;

            for (const auto band : thirdOctaves())
                if (std::abs (std::log2 (band / centre)) >= 1.0)
                    farChange = std::max (farChange, std::abs (bandDb (on, in, 48000.0, band, 1.0 / 3.0) - bandDb (off, in, 48000.0, band, 1.0 / 3.0)));

            NOTE ("harsh band at " << centre << " Hz, low edge " << low << " Hz: lift " << liftOff << " dB without, " << liftOn << " dB with Smooth ("
                                   << 100.0 * liftOn / liftOff << " %); an octave or more away it changes by at most " << farChange << " dB");

            CHECK_GREATER (liftOff, 5.0);
            CHECK_LESS (liftOn, 0.3 * liftOff);
            CHECK_GREATER (liftOn, 0.0);        // withheld, not cut
            CHECK_LESS (farChange, 1.0);
        }
    }
}

namespace
{

/** A steady vowel on 140 Hz: harmonics falling at 6 dB per octave under four formants,
    with some of the source straight through so that the top is not empty. `bandLevel`
    receives its power between 7 kHz and 9 kHz. */
std::vector<float> vowel (int numSamples, double sampleRate, double rmsDb, double& bandLevel)
{
    const double formants[4][3] = { { 700.0, 110.0, 1.0 }, { 1200.0, 120.0, 0.7 }, { 2600.0, 160.0, 0.35 }, { 3400.0, 200.0, 0.2 } };
    std::vector<double> sum (static_cast<size_t> (numSamples), 0.0);
    double total = 0.0;
    bandLevel = 0.0;

    for (int harmonic = 1; harmonic * 140.0 < 20000.0; ++harmonic)
    {
        const auto frequency = harmonic * 140.0;
        auto amplitude = 0.3;

        for (const auto& formant : formants)
            amplitude += formant[2] / std::sqrt (1.0 + std::pow ((frequency - formant[0]) / (0.5 * formant[1]), 2.0));

        amplitude /= harmonic;
        total += 0.5 * amplitude * amplitude;

        if (frequency >= 7000.0 && frequency < 9000.0)
            bandLevel += 0.5 * amplitude * amplitude;

        // A rotating phasor is quicker than a sine per sample.
        const auto step = 2.0 * test::pi * frequency / sampleRate;
        const auto stepCos = std::cos (step), stepSin = std::sin (step);
        auto re = std::cos (0.3 * harmonic * harmonic), im = std::sin (0.3 * harmonic * harmonic);

        for (auto& sample : sum)
        {
            sample += amplitude * im;
            const auto next = re * stepCos - im * stepSin;
            im = im * stepCos + re * stepSin;
            re = next;
        }
    }

    const auto scale = test::dbToGain (rmsDb) / std::sqrt (total);
    bandLevel *= scale * scale;

    std::vector<float> out (sum.size());

    for (size_t i = 0; i < sum.size(); ++i)
        out[i] = static_cast<float> (scale * sum[i]);

    return out;
}

/** Energy between lowHz and highHz in one stretch of a signal, in dB: the stretch as it
    is (no window, so its beginning and its end count as much as its middle), padded with
    silence to 2^13 samples. */
double stretchDb (const std::vector<float>& signal, double sampleRate, double fromSeconds, double toSeconds, double lowHz, double highHz)
{
    const auto order = 13;
    std::vector<float> stretch (static_cast<size_t> (1) << order, 0.0f);
    const auto from = static_cast<size_t> (fromSeconds * sampleRate);
    const auto length = std::min (static_cast<size_t> ((toSeconds - fromSeconds) * sampleRate), stretch.size());

    std::copy (signal.begin() + static_cast<std::ptrdiff_t> (from), signal.begin() + static_cast<std::ptrdiff_t> (from + length), stretch.begin());
    return powerToDb (bandPower (binPowers (stretch.data(), order), sampleRate, lowHz, highHz));
}

} // namespace

CREME_TEST (smoothEasesSibilanceAndLetsGo)
{
    // A voice with hard "s" sounds: 80 ms of noise between 7 and 9 kHz, 15 dB above the
    // vowel's own level there. During each one, at least 6 dB less is added in that band
    // than without Smooth; 150 ms later Smooth has let go again. Smooth's own law, so on the
    // engine before the cream stage, whose density already rounds such bursts by itself
    // (EngineCream.cpp).
    const WithoutTheCreamStage today;
    const auto sampleRate = 48000.0;
    const auto numSamples = 3 * 48000;
    const double bursts[] = { 1.0, 1.5, 2.0, 2.5 };

    for (const auto amount : { 1.0f, 0.4f })
    {
        double vowelBand = 0.0;
        auto input = vowel (numSamples, sampleRate, -20.0, vowelBand);

        // The noise for the "s" sounds, 15 dB above the vowel between 7 and 9 kHz.
        const auto hiss = periodicNoise (17, sampleRate, 3, powerToDb (vowelBand) + 15.0,
                                         [] (double f) { return f >= 7000.0 && f <= 9000.0 ? 1.0 : 0.0; });

        for (const auto start : bursts)
        {
            for (int i = 0; i < static_cast<int> (0.08 * sampleRate); ++i)
            {
                const auto edge = static_cast<int> (0.005 * sampleRate);
                const auto fromEnd = static_cast<int> (0.08 * sampleRate) - 1 - i;
                const auto gate = i < edge ? 0.5 - 0.5 * std::cos (test::pi * (i + 0.5) / edge)
                                           : fromEnd < edge ? 0.5 - 0.5 * std::cos (test::pi * (fromEnd + 0.5) / edge) : 1.0;
                const auto index = static_cast<size_t> (static_cast<int> (start * sampleRate) + i);
                input[index] += static_cast<float> (gate * static_cast<double> (hiss[index]));
            }
        }

        const auto off = process (input, settings (amount, 6000.0f, 20000.0f, false, true), sampleRate);
        const auto on = process (input, settings (amount, 6000.0f, 20000.0f, true, true), sampleRate);

        const auto change = [&] (double from, double to)
        {
            return stretchDb (on, sampleRate, from, to, 7000.0, 9000.0) - stretchDb (off, sampleRate, from, to, 7000.0, 9000.0);
        };

        for (const auto start : bursts)
        {
            const auto during = change (start, start + 0.08);
            const auto before = change (start - 0.06, start - 0.01);
            const auto after = change (start + 0.23, start + 0.28);

            NOTE ("creme " << amount << ", burst at " << start << " s: added between 7 and 9 kHz " << during << " dB during it, "
                           << after << " dB 150 ms after it, " << before << " dB just before it");

            CHECK_LESS (during, -6.0);
            CHECK_NEAR (after, 0.0, 1.0);
            CHECK_NEAR (before, 0.0, 0.2);      // the vowel alone is left alone
        }
    }
}

//==============================================================================
// The engine before the cream stage: broad brightness.

CREME_TEST (smoothGivesBrightMaterialLessLift)
{
    // The brighter the input is against its own body, the less lift its top gets. White
    // noise gets at least 3 dB less at 12 kHz than pink noise of the same level, and the
    // way there is gradual: no half dB per octave of tilt changes the lift by much. Smooth's
    // own law, so on the engine before the cream stage: the stage's density has a law of its
    // own for brightness, pinned in EngineCream.cpp.
    const WithoutTheCreamStage today;
    std::vector<double> lifts;

    for (double tilt = 0.0; tilt <= 6.01; tilt += 0.5)
    {
        const auto input = periodicNoise (noiseOrder, 48000.0, 5, -30.0, tilted (tilt));
        const auto in = binPowers (input.data(), noiseOrder);
        const auto on = steadyPowers (input, settings (1.0f, 6000.0f, 20000.0f, true), 48000.0, noiseOrder);
        lifts.push_back (bandDb (on, in, 48000.0, 12000.0, 1.0 / 3.0));
    }

    NOTE ("lift at 12 kHz with Smooth, from pink (0) to +6 dB per octave in steps of 0.5:" << list (lifts));

    const auto pink = lifts[0], white = lifts[6];
    CHECK_NEAR (pink, 10.2, 0.3);              // the full lift
    CHECK_LESS (white, pink - 3.0);
    CHECK_GREATER (white, 2.0);                // less lift, not none

    for (size_t i = 1; i < lifts.size(); ++i)
    {
        CHECK_LESS (lifts[i], lifts[i - 1] + 0.05);        // never more for brighter
        CHECK_GREATER (lifts[i], lifts[i - 1] - 1.6);      // and never a jump
    }
}

//==============================================================================
// Artefacts.

namespace
{

/** The loudest bin whose distance from `frequency` is between nearHz and farHz (on either
    side), in dB relative to the loudest bin at `frequency` itself. */
double sidebandDb (const std::vector<double>& spectrum, double sampleRate, double frequency, double nearHz, double farHz)
{
    const auto binHz = sampleRate / static_cast<double> (2 * (spectrum.size() - 1));
    const auto centre = static_cast<int> (std::lround (frequency / binHz));
    auto carrier = -300.0, loudest = -300.0;

    for (int offset = -3; offset <= 3; ++offset)
        carrier = std::max (carrier, spectrum[static_cast<size_t> (centre + offset)]);

    for (auto offset = static_cast<int> (std::ceil (nearHz / binHz)); offset <= static_cast<int> (farHz / binHz); ++offset)
        loudest = std::max ({ loudest, spectrum[static_cast<size_t> (centre + offset)], spectrum[static_cast<size_t> (centre - offset)] });

    return loudest - carrier;
}

} // namespace

CREME_TEST (smoothDoesNotRoughenASteadyTone)
{
    // A steady 6 kHz tone at -12 dBFS, and next to it ten bursts a second of narrow noise
    // that Smooth works on. What that does to the tone is read off the tone's sidebands.
    //
    // The withheld amounts move smoothly (no steps, no control-rate pattern): more than
    // 100 Hz from the tone there is nothing above -70 dB. Closer in, the sidebands are the
    // bursts' own rhythm: each band is the classic cut, whose skirt reaches the tone half
    // an octave away, so while a burst is held back the tone's own lift moves a little
    // with it. That part is small and slow, and it is all there is.
    const auto sampleRate = 48000.0;
    const auto order = 17;
    const auto settle = 48000;
    const auto numSamples = settle + (1 << order);
    const auto tone = test::sine (6000.0, test::dbToGain (-12.0), sampleRate, numSamples);   // on the centre of a bin

    //
    // Three cases: bursts half an octave above the tone, 8 dB below it; the same 18 dB
    // below it; and bursts half an octave below the tone. `farHz` stops short of the noise.
    struct Case { double noiseHz, noiseDb, farHz, slowLimit; };

    for (const auto& c : { Case { 8485.0, -20.0, 1600.0, -34.0 }, Case { 8485.0, -30.0, 1600.0, -42.0 }, Case { 4243.0, -20.0, 1200.0, -50.0 } })
    {
        const auto hiss = periodicNoise (18, sampleRate, 4, c.noiseDb, [&c] (double f)
        {
            return f >= c.noiseHz * std::exp2 (-1.0 / 12.0) && f <= c.noiseHz * std::exp2 (1.0 / 12.0) ? 1.0 : 0.0;
        });

        auto input = tone;

        for (int i = 0; i < numSamples; ++i)
        {
            // 50 ms on, 50 ms off, with 5 ms raised-cosine edges.
            const auto position = i % 4800;
            const auto gate = position < 240 ? 0.5 - 0.5 * std::cos (test::pi * (position + 0.5) / 240.0)
                            : position < 2400 ? 1.0
                            : position < 2640 ? 0.5 + 0.5 * std::cos (test::pi * (position - 2400 + 0.5) / 240.0) : 0.0;
            input[static_cast<size_t> (i)] += static_cast<float> (gate * static_cast<double> (hiss[static_cast<size_t> (i)]));
        }

        const auto off = process (input, settings (1.0f, 6000.0f), sampleRate);
        const auto on = process (input, settings (1.0f, 6000.0f, 20000.0f, true), sampleRate);
        const auto spectrumOff = test::spectrumDb (off.data() + settle, order);
        const auto spectrumOn = test::spectrumDb (on.data() + settle, order);

        const auto report = [&] (const std::vector<double>& spectrum)
        {
            std::ostringstream s;
            s.precision (1);
            s << std::fixed << sidebandDb (spectrum, sampleRate, 6000.0, 5.0, 15.0) << " dB at the burst rate (10 Hz), "
              << sidebandDb (spectrum, sampleRate, 6000.0, 15.0, 35.0) << " at 20 to 30 Hz, "
              << sidebandDb (spectrum, sampleRate, 6000.0, 35.0, 105.0) << " at 40 to 100 Hz, "
              << sidebandDb (spectrum, sampleRate, 6000.0, 105.0, c.farHz) << " beyond 100 Hz";
            return s.str();
        };

        NOTE ("bursts at " << c.noiseHz << " Hz, " << c.noiseDb << " dBFS. Sidebands on the tone without Smooth (the leveller): " << report (spectrumOff));
        NOTE ("                                    with Smooth: " << report (spectrumOn));

        CHECK_LESS (sidebandDb (spectrumOn, sampleRate, 6000.0, 105.0, c.farHz), -70.0);
        CHECK_LESS (sidebandDb (spectrumOn, sampleRate, 6000.0, 35.0, 105.0), -58.0);
        CHECK_LESS (sidebandDb (spectrumOn, sampleRate, 6000.0, 5.0, 35.0), c.slowLimit);

        // Smooth is at work on the bursts: less of them comes out than without it.
        const auto noiseBand = [&] (const std::vector<float>& output)
        {
            return powerToDb (bandPower (binPowers (output.data() + settle, order), sampleRate,
                                         c.noiseHz * std::exp2 (-1.0 / 12.0), c.noiseHz * std::exp2 (1.0 / 12.0)));
        };

        if (c.noiseHz > 6000.0)
            CHECK_LESS (noiseBand (on), noiseBand (off) - 1.0);
    }
}

CREME_TEST (smoothToggleDoesNotClick)
{
    // A 5 kHz tone loses most of its lift to Smooth. Switching Smooth on and off, slowly and
    // then faster than the transition takes, never makes a step between samples larger
    // than the tone's own steps are without Smooth (the larger signal of the two). On the
    // engine before the cream stage, and on the engine with it, where the stage's density
    // has already taken part of a lone tone's lift before Smooth starts.
    for (const auto cream : { false, true })
    {
        withCreamStage = cream;
        const auto numSamples = 48000;
        const auto input = test::sine (5000.0, test::dbToGain (-12.0), 48000.0, numSamples);
        const auto params = settings (1.0f, 2000.0f);

        const auto off = process (input, params, 48000.0, 1, 2, 256);
        const auto on = process (input, settings (1.0f, 2000.0f, 20000.0f, true), 48000.0, 1, 2, 256);

        creme::Engine engine;
        engine.setCreamStage (cream);
        engine.prepare (48000.0, 256, 2);
        engine.setParams (params);
        engine.reset();

        auto buffer = test::toBuffer (input, 2);
        auto levelWithSmoothDb = -300.0;

        for (int start = 0, block = 0; start < numSamples; start += 256, ++block)
        {
            // Roughly every 100 ms in the first half second, every 16 ms after that.
            auto now = params;
            now.smooth = block < 94 ? (block / 20) % 2 == 1 : (block / 3) % 2 == 1;

            const auto length = std::min (256, numSamples - start);
            juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, start, length);
            engine.setParams (now);
            engine.process (view);

            // The last block before Smooth is switched off again: the transition has finished.
            if (block == 39 || block == 79)
                levelWithSmoothDb = std::max (levelWithSmoothDb, test::peakDb (view.getReadPointer (0), length));
        }

        const auto stepOff = largestStep (off.data(), 4800, numSamples);
        const auto stepOn = largestStep (on.data(), 4800, numSamples);
        NOTE ((cream ? "with the cream stage" : "before the cream stage") << ": largest step " << stepOff << " without Smooth, "
              << stepOn << " with, " << largestStep (buffer.getReadPointer (0), 4800, numSamples) << " while it is switched on and off");

        for (int channel = 0; channel < 2; ++channel)
            CHECK_LESS (largestStep (buffer.getReadPointer (channel), 4800, numSamples), 1.001 * std::max (stepOff, stepOn));

        // Smooth really did take most of the tone's lift away each time: the tone is nearly
        // 9 dB up without it before the stage, and with the stage, which has taken part of
        // that already, Smooth still takes more than 4 dB.
        const auto levelOffDb = test::peakDb (off.data() + 24000, 24000), levelOnDb = test::peakDb (on.data() + 24000, 24000);
        const auto taken = cream ? 4.0 : 5.0;
        NOTE ("    the tone's level: " << levelOffDb << " dBFS without Smooth, " << levelOnDb << " dBFS with");
        CHECK_LESS (levelOnDb, levelOffDb - taken);
        CHECK_LESS (levelWithSmoothDb, levelOffDb - taken);
        CHECK_GREATER (levelOnDb, -12.1);       // and never below the tone going in
    }

    withCreamStage = true;
}

CREME_TEST (smoothFollowsMovingControlsWithoutZipperNoise)
{
    // The same tone while the amount and the low edge glide up and down, set once per host
    // block, with Smooth holding most of the lift back. The tone's level follows smoothly:
    // away from the tone itself there is no trace of the block rate (750 Hz) or of the
    // engine's control rate (1500 Hz).
    const auto sampleRate = 48000.0;
    const auto order = 16;
    const auto settle = 24000;
    const auto numSamples = settle + (1 << order);
    const auto frequency = std::round (5000.0 * (1 << order) / sampleRate) * sampleRate / (1 << order);
    const auto input = test::sine (frequency, test::dbToGain (-12.0), sampleRate, numSamples);

    double levelDb[2] = {};

    for (const auto smooth : { false, true })
    {
        creme::Engine engine;
        engine.prepare (sampleRate, 64, 1);

        auto buffer = test::toBuffer (input, 1);

        for (int start = 0; start < numSamples; start += 64)
        {
            // A triangle with a period of one second.
            const auto phase = std::fmod (start / sampleRate, 1.0);
            const auto glide = phase < 0.5 ? 2.0 * phase : 2.0 - 2.0 * phase;
            const auto params = settings (static_cast<float> (0.3 + 0.7 * glide), static_cast<float> (2000.0 * std::pow (4.0, glide)), 20000.0f, smooth);

            juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 1, start, std::min (64, numSamples - start));
            engine.setParams (params);
            engine.process (view);
        }

        const auto spectrum = test::spectrumDb (buffer.getReadPointer (0) + settle, order);
        const auto far = sidebandDb (spectrum, sampleRate, frequency, 300.0, 4000.0);
        const auto near = sidebandDb (spectrum, sampleRate, frequency, 0.5, 10.0);

        NOTE ((smooth ? "with Smooth" : "without Smooth") << ": " << far << " dB re the tone between 300 Hz and 4 kHz from it; "
                                                          << near << " dB within 10 Hz (the glide itself)");
        CHECK_LESS (far, -90.0);
        CHECK_GREATER (near, -40.0);   // the controls really are moving the tone's level

        levelDb[smooth ? 1 : 0] = test::rmsDb (buffer.getReadPointer (0) + settle, 1 << order);
    }

    // Smooth is at work all the while: the tone comes out lower than without it.
    NOTE ("the tone's level: " << levelDb[0] << " dBFS without Smooth, " << levelDb[1] << " dBFS with");
    CHECK_LESS (levelDb[1], levelDb[0] - 1.0);
}

//==============================================================================
// Sample rates.

namespace
{

using test::Tones;

/** What Smooth withholds from the tones in each third-octave band, 2 kHz to 16 kHz, in dB
    of the added signal. `period` is one second of the tones at this sample rate; the
    engine hears it twice and the second time is measured. */
std::vector<double> withheldFromTones (const Tones& tones, const std::vector<float>& period, double sampleRate, const creme::EngineParams& params)
{
    const auto second = static_cast<int> (sampleRate);
    auto input = period;
    input.insert (input.end(), period.begin(), period.end());

    auto p = params;
    p.delta = true;
    p.smooth = false;
    const auto off = process (input, p, sampleRate);
    p.smooth = true;
    const auto on = process (input, p, sampleRate);

    std::vector<double> out;

    for (const auto centre : thirdOctaves())
    {
        const auto low = centre * std::exp2 (-1.0 / 6.0), high = centre * std::exp2 (1.0 / 6.0);
        out.push_back (powerToDb (tones.power (on.data() + second, sampleRate, low, high) / tones.power (off.data() + second, sampleRate, low, high)));
    }

    return out;
}

} // namespace

CREME_TEST (smoothIsTheSameAtEverySampleRate)
{
    // Exactly the same input at four sample rates: what Smooth withholds in each third
    // octave, in dB of the added signal, is the same within half a dB, for a harsh band up
    // to 7 kHz and for material that is bright all over.
    //
    // That is a strict measure. Where 10 dB of what is added is held back, half a dB is a
    // change of 0.02 in a band's weight. And higher up the bands themselves differ a
    // little between rates: a band with unity gain and no phase shift on its centre is
    // narrower above that centre the closer it is to Nyquist, and no second-order filter
    // hears a spectrum next to Nyquist exactly as its analog original would. A harsh band
    // at 10 kHz comes out half a dB apart between 44.1 kHz and 192 kHz; the limit checked
    // for it is 0.75 dB.
    //
    // Smooth's own law, so on the engine before the cream stage; the stage at four sample
    // rates is in EngineCream.cpp.
    const WithoutTheCreamStage today;
    struct Case { const char* name; std::function<double (double)> spectrum; float lowHz; double limit; };

    const Case cases[] = { { "harsh band at 3 kHz", pinkWithHarshBand (3000.0, 12.0), 1000.0f, 0.5 },
                           { "harsh band at 4.5 kHz", pinkWithHarshBand (4500.0, 12.0), 2000.0f, 0.5 },
                           { "harsh band at 7 kHz", pinkWithHarshBand (7000.0, 12.0), 6000.0f, 0.5 },
                           { "white noise", tilted (3.0), 6000.0f, 0.5 },
                           { "harsh band at 10 kHz", pinkWithHarshBand (10000.0, 12.0), 6000.0f, 0.75 } };

    for (const auto& c : cases)
    {
        // Power per octave: the spectra above are per Hz.
        const Tones tones ([&c] (double f) { return f * c.spectrum (f); }, -30.0, 11);
        const auto params = settings (1.0f, c.lowHz);

        // Nothing in the signal is above 20 kHz, so every second (or fourth) sample of it
        // at 192 kHz is the signal at 96 kHz (or 48 kHz).
        const auto at192 = tones.render (192000.0);
        const auto everyNth = [&at192] (size_t n)
        {
            std::vector<float> out (at192.size() / n);

            for (size_t i = 0; i < out.size(); ++i)
                out[i] = at192[i * n];

            return out;
        };

        const auto reference = withheldFromTones (tones, at192, 192000.0, params);
        double worst = 0.0;

        NOTE (c.name << ": withheld per third octave, 2 k to 16 k, at 192 kHz:" << list (reference));
        CHECK_LESS (*std::min_element (reference.begin(), reference.end()), -4.0);   // Smooth is working

        for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
        {
            const auto period = sampleRate > 90000.0 ? everyNth (2) : sampleRate > 45000.0 ? everyNth (4) : tones.render (sampleRate);
            const auto difference = largestDifference (withheldFromTones (tones, period, sampleRate, params), reference);
            NOTE ("    " << sampleRate << " Hz differs by at most " << difference << " dB");
            worst = std::max (worst, difference);
        }

        CHECK_MSG (worst < c.limit, c.name << ": differs by " << worst << " dB between sample rates");
    }
}

CREME_TEST (smoothIsStableAtEverySampleRate)
{
    // The usual sample rates and unusual ones, with bands missing at the low ones: bounded
    // output for bounded input, and silence afterwards.
    for (const auto sampleRate : { 8000.0, 11025.0, 16000.0, 22050.0, 32000.0, 44100.0, 48000.0, 96000.0, 192000.0, 384000.0 })
    {
        for (const auto amount : { 0.5f, 1.0f })
        {
            for (const auto low : { 1000.0f, 7000.0f, 16000.0f })
            {
                for (const auto high : { 2000.0f, 12000.0f, 20000.0f })
                {
                    auto params = settings (amount, low, std::max (high, std::min (low * 1.25f, 20000.0f)), true);

                    creme::Engine engine;
                    engine.prepare (sampleRate, 512, 2);

                    // Noise with a tone a third of the way up to Nyquist, for Smooth to find.
                    auto input = noise (4096, 0.25);
                    const auto tone = test::sine (sampleRate / 6.0, 0.25, sampleRate, 4096);

                    for (size_t i = 0; i < input.size(); ++i)
                        input[i] += tone[i];

                    auto buffer = test::toBuffer (input, 2);
                    test::processInBlocks (engine, buffer, params, 512);

                    std::ostringstream where;
                    where << sampleRate << " Hz, creme " << amount << ", " << low << "-" << params.highHz << " Hz";

                    CHECK_MSG (allFinite (buffer), where.str() << ": output is not finite");
                    CHECK_MSG (test::peakDb (buffer.getReadPointer (0), 4096) < 12.0,
                               where.str() << ": peak " << test::peakDb (buffer.getReadPointer (0), 4096) << " dBFS");

                    juce::AudioBuffer<float> silence (2, 512);

                    for (int block = 0; block < static_cast<int> (0.25 * sampleRate / 512.0) + 1; ++block)
                    {
                        silence.clear();
                        engine.setParams (params);
                        engine.process (silence);
                    }

                    CHECK_MSG (test::peakDb (silence.getReadPointer (0), 512) < -120.0, where.str() << ": does not decay");
                }
            }
        }
    }
}

//==============================================================================
// Stereo.

CREME_TEST (smoothTreatsEqualChannelsAsMono)
{
    // The same signal left and right is, sample for sample, what a mono engine makes of it.
    for (const auto sampleRate : { 44100.0, 96000.0 })
    {
        auto input = noise (24000, 0.25);
        const auto tone = test::sine (5000.0, 0.2, sampleRate, 24000);

        for (size_t i = 0; i < input.size(); ++i)
            input[i] += tone[i];

        const auto params = settings (1.0f, 3000.0f, 20000.0f, true);

        creme::Engine mono, stereo;
        mono.prepare (sampleRate, 512, 1);
        stereo.prepare (sampleRate, 512, 2);

        auto monoBuffer = test::toBuffer (input, 1);
        auto stereoBuffer = test::toBuffer (input, 2);
        test::processInBlocks (mono, monoBuffer, params, 512);
        test::processInBlocks (stereo, stereoBuffer, params, 512);

        int different = 0;

        for (int i = 0; i < 24000; ++i)
            if (! juce::exactlyEqual (monoBuffer.getSample (0, i), stereoBuffer.getSample (0, i))
                || ! juce::exactlyEqual (stereoBuffer.getSample (0, i), stereoBuffer.getSample (1, i)))
                ++different;

        CHECK_MSG (different == 0, sampleRate << " Hz: " << different << " samples differ between mono and stereo");
    }
}

CREME_TEST (smoothIsLinkedAcrossChannels)
{
    // The same dull noise on both sides (6 dB per octave darker than pink: nothing in it is
    // over the pink ceiling), and a harsh band on the left only. Smooth listens to both sides
    // together and filters each side by itself with the same weights, so the right loses as
    // much of its lift on that band as the left's harsh band does.
    const auto sampleRate = 48000.0;
    const auto size = 1 << noiseOrder;
    const auto low = 4500.0 * std::exp2 (-1.0 / 12.0), high = 4500.0 * std::exp2 (1.0 / 12.0);
    const auto pink = periodicNoise (noiseOrder, sampleRate, 5, -20.0, tilted (-6.0));
    const auto pinkInBand = bandPower (binPowers (pink.data(), noiseOrder), sampleRate, low, high) / (static_cast<double> (size) * static_cast<double> (size) / 2.0);

    // 15 dB above the dull noise on its own side is 12 dB above the level of both sides together.
    const auto harsh = periodicNoise (noiseOrder, sampleRate, 6, powerToDb (pinkInBand) + 15.0,
                                      [low, high] (double f) { return f >= low && f <= high ? 1.0 : 0.0; });
    auto both = pink;

    for (size_t i = 0; i < both.size(); ++i)
        both[i] += harsh[i];

    /** The added signal of both channels in the steady state. */
    const auto added = [&] (const std::vector<float>& left, const std::vector<float>& right, bool smooth)
    {
        creme::Engine engine;
        engine.prepare (sampleRate, 512, 2);
        const auto params = settings (1.0f, 2000.0f, 20000.0f, smooth, true);
        juce::AudioBuffer<float> buffer;

        for (int pass = 0; pass < 2; ++pass)
        {
            buffer = test::toStereo (left, right);
            test::processInBlocks (engine, buffer, params, 512);
        }

        return buffer;
    };

    const auto off = added (both, pink, false), on = added (both, pink, true);

    const auto bandOf = [&] (const juce::AudioBuffer<float>& buffer, bool harshPartOfTheLeft)
    {
        std::vector<float> signal (static_cast<size_t> (size));

        for (int i = 0; i < size; ++i)
            signal[static_cast<size_t> (i)] = harshPartOfTheLeft ? buffer.getSample (0, i) - buffer.getSample (1, i) : buffer.getSample (1, i);

        return bandPower (binPowers (signal.data(), noiseOrder), sampleRate, low, high);
    };

    // The right carries the dull noise only. Left minus right is what was added for the
    // harsh band alone: both sides go through the same filters and the same leveller.
    const auto right = powerToDb (bandOf (on, false) / bandOf (off, false));
    const auto left = powerToDb (bandOf (on, true) / bandOf (off, true));

    NOTE ("harsh band on the left only: " << left << " dB withheld from it, " << right << " dB from the right on the same band");
    CHECK_LESS (left, -6.0);
    CHECK_LESS (right, -6.0);
    CHECK_NEAR (right, left, 0.5);

    // A mono engine given the right side alone finds nothing to withhold.
    const auto alone = withheldDb (pink, settings (1.0f, 2000.0f), sampleRate, noiseOrder);
    CHECK_GREATER (*std::min_element (alone.begin(), alone.end()), -0.1);

    // Left and right are interchangeable: the harsh band on the right instead gives the
    // mirror image. (To the last bit where the compiler adds the channels' powers in plain
    // arithmetic; within rounding where it fuses a multiply into the sum, as on ARM.)
    const auto mirrored = added (pink, both, true);
    const auto difference = std::max (test::largestDifference (mirrored, 1, on, 0),
                                      test::largestDifference (mirrored, 0, on, 1));

    CHECK_MSG (difference < 1.0e-6, "left and right exchanged differ by " << difference);
}

//==============================================================================
// Robustness.

CREME_TEST (smoothRecoversFromNonFiniteInput)
{
    const auto params = settings (1.0f, 3000.0f, 20000.0f, true);

    for (const auto poison : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
    {
        creme::Engine engine;
        engine.prepare (48000.0, 512, 2);

        // Smooth is at work when the poison arrives.
        auto before = test::toBuffer (noise (9600, 0.25, 3), 2);
        test::processInBlocks (engine, before, params, 512);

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

        const auto input = noise (24000, 0.25, 7);
        auto recovered = test::toBuffer (input, 2);
        test::processInBlocks (engine, recovered, params, 512);
        CHECK (allFinite (recovered));

        creme::Engine fresh;
        fresh.prepare (48000.0, 512, 2);
        auto expected = test::toBuffer (input, 2);
        test::processInBlocks (fresh, expected, params, 512);

        // Compare once both have settled: they started from nothing 512 samples apart.
        CHECK_LESS (test::largestDifference (recovered, 0, expected, 0, 19200), 0.01);

        // ...and Smooth is working in both: this is not what the engine does without it.
        creme::Engine without;
        without.prepare (48000.0, 512, 2);
        auto plain = test::toBuffer (input, 2);
        test::processInBlocks (without, plain, settings (1.0f, 3000.0f), 512);
        CHECK_GREATER (test::largestDifference (recovered, 0, plain, 0, 19200), 0.05);
    }
}

CREME_TEST (smoothSurvivesHostileInput)
{
    for (const auto sampleRate : { 44100.0, 192000.0 })
    {
        creme::Engine engine;
        engine.prepare (sampleRate, 512, 2);

        creme::EngineParams params;
        juce::AudioBuffer<float> buffer (2, 512);

        // Full-scale square at Nyquist/2, then silence, then denormals, then +24 dB overs.
        for (int pass = 0; pass < 80; ++pass)
        {
            for (int i = 0; i < 512; ++i)
            {
                float sample = 0.0f;

                if (pass < 20)       sample = (i / 2) % 2 == 0 ? 1.0f : -1.0f;
                else if (pass < 40)  sample = 0.0f;
                else if (pass < 60)  sample = std::numeric_limits<float>::denorm_min() * static_cast<float> (i % 7);
                else                 sample = (i % 3 == 0 ? 16.0f : -16.0f);

                buffer.setSample (0, i, sample);
                buffer.setSample (1, i, -sample);
            }

            // Wild parameter jumps every block, Smooth among them.
            params.smooth = pass % 4 < 3;
            params.lowHz  = pass % 2 == 0 ? 1000.0f : 16000.0f;
            params.highHz = pass % 3 == 0 ? 2000.0f : 20000.0f;
            params.creme  = pass % 5 == 0 ? 0.0f : 1.0f;
            params.mix    = pass % 7 == 0 ? 0.3f : 1.0f;
            params.delta  = pass % 11 == 0;

            engine.setParams (params);
            engine.process (buffer);

            CHECK (allFinite (buffer));
            CHECK_LESS (test::peakDb (buffer.getReadPointer (0), 512), pass < 60 ? 15.0 : 39.0);
        }

        // After the abuse, silence in decays to digital silence out: nothing is left
        // circulating in Smooth's filters or detectors, denormals included.
        params.smooth = true;
        params.delta = false;

        for (int pass = 0; pass < static_cast<int> (sampleRate / 512.0); ++pass)
        {
            buffer.clear();
            engine.setParams (params);
            engine.process (buffer);
        }

        CHECK_LESS (test::peakDb (buffer.getReadPointer (0), 512), -199.0);   // exact zeros read as -200
    }
}

CREME_TEST (smoothResetGivesAFreshEngine)
{
    auto first = settings (1.0f, 2000.0f, 9000.0f, true);
    first.outputDb = 6.0f;

    auto second = settings (0.8f, 3000.0f, 20000.0f, true);
    second.mix = 0.5f;

    auto input = noise (19200, 0.5, 9);
    const auto tone = test::sine (6000.0, 0.3, 48000.0, 19200);

    for (size_t i = 0; i < input.size(); ++i)
        input[i] += tone[i];

    // A used engine after reset() behaves exactly like a new one: nothing is left in the
    // bands or in the detector, and Smooth is fully on (or off) from the first sample.
    for (const auto smoothAfterwards : { true, false })
    {
        second.smooth = smoothAfterwards;

        creme::Engine used;
        used.prepare (48000.0, 512, 2);
        auto warmUp = test::toBuffer (input, 2);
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
        second.smooth = true;

        creme::Engine used;
        used.prepare (48000.0, 512, 2);
        auto warmUp = test::toBuffer (input, 2);
        test::processInBlocks (used, warmUp, first, 512);
        used.prepare (96000.0, 256, 1);

        creme::Engine fresh;
        fresh.prepare (96000.0, 256, 1);

        auto a = test::toBuffer (input, 1), b = test::toBuffer (input, 1);
        test::processInBlocks (used, a, second, 256);
        test::processInBlocks (fresh, b, second, 256);
        CHECK_LESS (test::largestDifference (a, 0, b, 0), 1.0e-12);
    }

    // On from the first sample after reset(): no fade-in. The first control period is
    // exactly the engine without Smooth (nothing has been heard yet); by the end of the
    // first 10 ms the tone's lift is already being held back.
    {
        const auto withSmooth = process (input, settings (1.0f, 2000.0f, 20000.0f, true, true), 48000.0);
        const auto without = process (input, settings (1.0f, 2000.0f, 20000.0f, false, true), 48000.0);
        double early = 0.0;

        for (size_t i = 240; i < 480; ++i)
            early = std::max (early, std::abs (static_cast<double> (withSmooth[i]) - static_cast<double> (without[i])));

        CHECK_GREATER (early, 0.05);
    }
}

//==============================================================================
//==============================================================================
// The plug-in's Smooth: the engine with the cream stage. The requirements it was built to (S1 to S10):
//
//   S1   the pink ceiling: no band of the output goes past the pink balance by more than 1.5 dB because of
//        the lift (the engine aims at +0.75 dB), and where the dry band is already over, less than 0.5 dB
//        is added there
//   S2   a dull top keeps its lift
//   S3   a mix with drums follows that rule
//   S4   a resonance loses (almost) all of its lift, its neighbours keep theirs
//   S5   hard "s" sounds lose most of what is added, the breath between phrases keeps it
//   S6   steady on steady material, quick on an "s" and letting go soon after, no pumping
//   S7   the level does not matter
//   S9   sample rates and block sizes do not matter
//   S10  the held-back reading for the interface
//
// (S8, Smooth off is bit for bit the engine it was, is pinned by the reference data, tests/data/golden.json,
// whose cases without Smooth did not change with it, and by smoothOffLeavesNoTrace above.)

namespace
{

constexpr double ceilingAllowanceDb = 1.0;     // the ceiling the requirements are checked against (+0.5 dB)

/** Pink below `from`, `tiltDb` per octave brighter (or darker) than pink above it, per Hz. */
std::function<double (double)> tiltAbove (double tiltDb, double from)
{
    return [=] (double f)
    {
        return tilted (0.0) (f) * (f > from ? std::pow (f / from, tiltDb / (10.0 * std::log10 (2.0))) : 1.0);
    };
}

/** Over pink, with the pink scaled to the input's power in the body (a band-pass on 800 Hz, Q 0.5): the
    pink balance the engine and the meter draw. Per FFT bin of the input (bin powers of 2^order samples). */
double pinkScaleOf (const std::vector<double>& input, double sampleRate)
{
    const auto binHz = sampleRate / static_cast<double> (2 * (input.size() - 1));
    double have = 0.0, pink = 0.0;

    for (size_t bin = 1; bin + 1 < input.size(); ++bin)
    {
        const auto f = static_cast<double> (bin) * binHz;

        if (f < 20.0 || f > 20000.0)
            continue;

        const auto detune = 0.5 * (f / 800.0 - 800.0 / f);
        const auto body = 1.0 / (1.0 + detune * detune);
        have += input[bin] * body;
        pink += tilted (0.0) (f) * body;
    }

    return have / pink;
}

/** Third-octave centres from `from` to `to` (2 kHz x 2^(k/3)). */
std::vector<double> thirdsBetween (double from, double to)
{
    std::vector<double> out;

    for (int k = 0; k <= 10; ++k)
    {
        const auto f = 2000.0 * std::exp2 (k / 3.0);

        if (f >= 0.99 * from && f <= 1.02 * to)
            out.push_back (f);
    }

    return out;
}

/** One third octave, steady: the dry band over the pink balance, and the lift without and with Smooth. */
struct Band
{
    double centre, dryDb, liftOff, liftOn;

    double outOn() const     { return dryDb + liftOn; }
    double rule() const      { return std::min (liftOff, std::max (0.0, ceilingAllowanceDb - dryDb)); }   // the ceiling rule
};

/** Steady periodic noise (or any signal that repeats every 2^order samples) through the engine, Smooth off
    and on: every third octave from `from` to `to`. */
std::vector<Band> bandsOf (const std::vector<float>& input, int order, const creme::EngineParams& params, double sampleRate,
                           double from, double to)
{
    auto p = params;
    p.smooth = false;
    const auto off = binPowers (process (input, p, sampleRate, 3).data(), order);
    p.smooth = true;
    const auto on = binPowers (process (input, p, sampleRate, 3).data(), order);
    const auto in = binPowers (input.data(), order);
    const auto scale = pinkScaleOf (in, sampleRate);
    const auto binHz = sampleRate / static_cast<double> (1 << order);
    std::vector<Band> bands;

    for (const auto centre : thirdsBetween (from, to))
    {
        const auto low = centre * std::exp2 (-1.0 / 6.0), high = std::min (centre * std::exp2 (1.0 / 6.0), 0.5 * sampleRate);
        double pink = 0.0;

        for (auto bin = static_cast<size_t> (std::ceil (low / binHz)); static_cast<double> (bin) * binHz < high; ++bin)
            pink += tilted (0.0) (static_cast<double> (bin) * binHz) * scale;

        const auto dry = bandPower (in, sampleRate, low, high);
        bands.push_back ({ centre, powerToDb (dry / pink), powerToDb (bandPower (off, sampleRate, low, high) / dry),
                           powerToDb (bandPower (on, sampleRate, low, high) / dry) });
    }

    return bands;
}

std::string describe (const std::vector<Band>& bands)
{
    std::ostringstream s;
    s.precision (1);
    s << std::fixed;

    for (const auto& b : bands)
        s << "\n        " << b.centre << " Hz: dry " << b.dryDb << " dB re pink, lift " << b.liftOff << " -> " << b.liftOn << " dB (rule " << b.rule() << ")";

    return s.str();
}

/** The part of a signal between two frequencies: 4th-order Butterworth high-pass and low-pass, forwards and
    backwards (zero phase), so a window of it holds what happened in that window. */
std::vector<float> bandPassed (const std::vector<float>& signal, double sampleRate, double lowHz, double highHz)
{
    std::vector<double> x (signal.begin(), signal.end());
    const double qs[2] = { 0.54119610014619701, 1.3065629648763766 };
    const auto biquad = [&x] (double b0, double b1, double b2, double a1, double a2)
    {
        double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;

        for (auto& v : x)
        {
            const auto out = b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = v; y2 = y1; y1 = out;
            v = out;
        }
    };

    for (int pass = 0; pass < 2; ++pass)
    {
        for (const auto q : qs)
        {
            auto k = std::tan (test::pi * lowHz / sampleRate);
            auto norm = 1.0 / (1.0 + k / q + k * k);
            biquad (norm, -2.0 * norm, norm, 2.0 * (k * k - 1.0) * norm, (1.0 - k / q + k * k) * norm);

            k = std::tan (test::pi * std::min (highHz, 0.45 * sampleRate) / sampleRate);
            norm = 1.0 / (1.0 + k / q + k * k);
            biquad (k * k * norm, 2.0 * k * k * norm, k * k * norm, 2.0 * (k * k - 1.0) * norm, (1.0 - k / q + k * k) * norm);
        }

        std::reverse (x.begin(), x.end());
    }

    return { x.begin(), x.end() };
}

double energyOf (const std::vector<float>& signal, size_t from, size_t to)
{
    double sum = 0.0;

    for (auto i = from; i < std::min (to, signal.size()); ++i)
        sum += static_cast<double> (signal[i]) * static_cast<double> (signal[i]);

    return sum;
}

/** What the engine adds: output less input. */
std::vector<float> addedTo (const std::vector<float>& input, const creme::EngineParams& params, double sampleRate)
{
    auto out = process (input, params, sampleRate);

    for (size_t i = 0; i < out.size(); ++i)
        out[i] -= input[i];

    return out;
}

/** A mix, made to repeat every 2^order samples: 1.75 dB per octave darker than pink above 1 kHz, a steady
    part and the same spectrum in hits (1 ms up, 35 ms down, eight to a period, accented), and a kick. */
std::vector<float> typicalMix (double sampleRate, int order, double levelDb)
{
    const auto spectrum = tiltAbove (-1.75, 1000.0);
    const auto size = 1 << order;
    const auto steady = periodicNoise (order, sampleRate, 31, levelDb - 4.0, spectrum);
    const auto hits = periodicNoise (order, sampleRate, 32, levelDb, spectrum);
    std::vector<float> x (static_cast<size_t> (size));
    const auto period = size / 8;

    for (int i = 0; i < size; ++i)
    {
        const auto t = (i % period) / sampleRate;
        const auto accent = (i / period) % 4 == 0 ? 1.6 : ((i / period) % 2 == 0 ? 1.0 : 0.7);
        const auto envelope = accent * std::min (1.0, t / 0.001) * std::exp (-t / 0.035);
        const auto kickT = static_cast<double> (i % (size / 4)) / sampleRate;
        const auto kick = 0.25 * test::dbToGain (levelDb + 6.0) * std::exp (-kickT / 0.12)
                          * std::sin (2.0 * test::pi * (45.0 * kickT + 1.2 * (1.0 - std::exp (-kickT / 0.1))));
        const auto at = static_cast<size_t> (i);
        x[at] = static_cast<float> (steady[at] + 3.0 * envelope * hits[at] + kick);
    }

    return x;
}

/** Noise 3 dB per octave darker than pink above 1 kHz with a Q-20 resonance 10 dB over it at `centre`. */
std::function<double (double)> withResonance (double centre)
{
    const auto background = tiltAbove (-3.0, 1000.0);
    return [=] (double f)
    {
        const auto detune = f / centre - centre / f;
        return background (f) * (1.0 + 9.0 / (1.0 + 400.0 * detune * detune));
    };
}

} // namespace

//==============================================================================
// S1 and S2: the pink ceiling, and a dull top.

CREME_TEST (smoothKeepsTheTopUnderThePinkCeiling)
{
    // Pink noise, and noise 2 and 4 dB per octave brighter than pink above 2 kHz, at Creme 50 % and 100 %,
    // range 2 to 20 kHz and 10 to 20 kHz. With Smooth every third octave of the range ends at most 1.5 dB
    // over the pink balance (the body's), and where the dry band is already over the ceiling less than
    // 0.5 dB is added. Never more than without Smooth, and on pink at 100 % at least 6 dB less.
    auto worst = -100.0;

    for (const auto tilt : { 0.0, 2.0, 4.0 })
    {
        const auto input = periodicNoise (noiseOrder, 48000.0, 5, -20.0, tiltAbove (tilt, 2000.0));

        for (const auto amount : { 0.5f, 1.0f })
        {
            for (const auto low : { 2000.0f, 10000.0f })
            {
                const auto bands = bandsOf (input, noiseOrder, settings (amount, low), 48000.0, low, 20200.0);
                NOTE (tilt << " dB/oct, creme " << amount << ", from " << low << " Hz:" << describe (bands));

                for (const auto& b : bands)
                {
                    const auto margin = b.dryDb > ceilingAllowanceDb ? b.liftOn - 0.5 : b.outOn() - (ceilingAllowanceDb + 0.5);
                    worst = std::max (worst, margin);
                    CHECK_MSG (margin <= 0.0, tilt << " dB/oct, creme " << amount << ", from " << low << " Hz, " << b.centre << " Hz: dry "
                                                   << b.dryDb << " dB re pink, lift " << b.liftOn << " dB with Smooth");
                    CHECK_LESS (b.liftOn, b.liftOff + 0.05);
                }

                if (juce::exactlyEqual (tilt, 0.0) && juce::exactlyEqual (amount, 1.0f))
                    CHECK_LESS (bands[bands.size() / 2].liftOn, bands[bands.size() / 2].liftOff - 6.0);
            }
        }
    }

    NOTE ("closest to the limit: " << worst << " dB (0 is the limit)");
}

CREME_TEST (smoothLeavesADullTopItsLift)
{
    // Noise 4 and 6 dB per octave darker than pink above 1 kHz, Creme 50 %, range 10 to 20 kHz: in every
    // third octave that stays under the ceiling, the lift is the same with Smooth and without, within
    // half a dB.
    for (const auto tilt : { -4.0, -6.0 })
    {
        const auto input = periodicNoise (noiseOrder, 48000.0, 5, -20.0, tiltAbove (tilt, 1000.0));
        const auto bands = bandsOf (input, noiseOrder, settings (0.5f, 10000.0f), 48000.0, 10000.0, 20200.0);
        NOTE (tilt << " dB/oct:" << describe (bands));

        for (const auto& b : bands)
            if (b.dryDb + b.liftOff <= ceilingAllowanceDb)
                CHECK_MSG (std::abs (b.liftOn - b.liftOff) < 0.5, tilt << " dB/oct, " << b.centre << " Hz: " << b.liftOff << " -> " << b.liftOn << " dB");
    }
}

CREME_TEST (smoothFollowsTheCeilingOnAMix)
{
    // A mix 1.75 dB per octave darker than pink above 1 kHz, with drum hits and a kick, at Creme 20, 50 and
    // 100 %: with Smooth every third octave of the range gets what the ceiling rule says (the lift without
    // Smooth, up to the ceiling) within 1 dB for the open top from 10 kHz, and within 1.25 dB for a band from
    // 2 to 6.3 kHz up to 50 %. At 100 % on that band (the closed band's edges are out of phase, so the bank
    // cannot hand the band's edges back what the plain gain takes) it may end up to 1 dB over the S1 limit
    // (measured: 0.75 dB, on 2.5 kHz).
    // Nowhere more than 0.25 dB over the lift without Smooth (the band on the low edge, which the bank hands
    // back what the plain gain takes from the bands above it, ends up to 0.15 dB over).
    const auto input = typicalMix (48000.0, noiseOrder, -26.0);

    struct Case { float amount, low, high; double limit; };

    for (const auto& c : { Case { 0.2f, 10000.0f, 20000.0f, 1.0 }, Case { 0.5f, 10000.0f, 20000.0f, 1.0 }, Case { 1.0f, 10000.0f, 20000.0f, 1.0 },
                           Case { 0.2f, 2000.0f, 6300.0f, 1.25 }, Case { 0.5f, 2000.0f, 6300.0f, 1.25 }, Case { 1.0f, 2000.0f, 6300.0f, 100.0 } })
    {
        const auto bands = bandsOf (input, noiseOrder, settings (c.amount, c.low, c.high), 48000.0, c.low, c.high > 19000.0f ? 20200.0 : c.high);
        NOTE ("creme " << c.amount << ", " << c.low << " to " << c.high << " Hz:" << describe (bands));

        for (const auto& b : bands)
        {
            CHECK_MSG (std::abs (b.liftOn - b.rule()) < c.limit, "creme " << c.amount << ", " << c.low << " to " << c.high << " Hz, " << b.centre
                                                                       << " Hz: " << b.liftOn << " dB with Smooth, the rule says " << b.rule());
            CHECK_LESS (b.outOn(), ceilingAllowanceDb + 0.5 + 1.0);
            CHECK_LESS (b.liftOn, b.liftOff + 0.25);
        }
    }
}

//==============================================================================
// S4: resonances.

CREME_TEST (smoothTakesTheLiftOffAResonance)
{
    // A Q-20 resonance 10 dB over noise 3 dB per octave darker than pink above 1 kHz, range 2 to 20 kHz. On
    // the resonance (f0 +- f0/40) at least 90 % of the lift (in dB) is withheld at 5 and 8 kHz and at least
    // 75 % at 3 kHz (between two bands, half an octave above the low edge, where what is added is turned in
    // phase and the bank may take less), at Creme 50 % and 100 %. The third octaves clear of it get what
    // the ceiling rule says within 1 dB at 50 % (1.5 dB at 3 kHz, where the bank's cut reaches the band
    // below), and within 2.25 dB at 100 %, where the background itself is near the ceiling on 2 to 4 kHz and
    // the plain gain takes a little from everything.
    const auto sampleRate = 48000.0;

    for (const auto centre : { 3000.0, 5000.0, 8000.0 })
    {
        const auto input = periodicNoise (noiseOrder, sampleRate, 7, -20.0, withResonance (centre));
        const auto in = binPowers (input.data(), noiseOrder);

        for (const auto amount : { 0.5f, 1.0f })
        {
            const auto off = binPowers (process (input, settings (amount, 2000.0f), sampleRate, 3).data(), noiseOrder);
            const auto on = binPowers (process (input, settings (amount, 2000.0f, 20000.0f, true), sampleRate, 3).data(), noiseOrder);
            const auto low = centre * (1.0 - 1.0 / 40.0), high = centre * (1.0 + 1.0 / 40.0);
            const auto liftOff = powerToDb (bandPower (off, sampleRate, low, high) / bandPower (in, sampleRate, low, high));
            const auto liftOn = powerToDb (bandPower (on, sampleRate, low, high) / bandPower (in, sampleRate, low, high));
            const auto withheld = 1.0 - liftOn / liftOff;

            NOTE ("resonance at " << centre << " Hz, creme " << amount << ": lift " << liftOff << " -> " << liftOn << " dB, " << 100.0 * withheld << " % withheld");
            CHECK_GREATER (withheld, centre < 4000.0 ? 0.75 : 0.9);
            CHECK_GREATER (liftOn, -0.15);       // withheld, not cut

            const auto bands = bandsOf (input, noiseOrder, settings (amount, 2000.0f), sampleRate, 2000.0, 20200.0);
            auto worst = 0.0;

            for (const auto& b : bands)
                if (b.centre * std::exp2 (1.0 / 6.0) < 0.95 * centre || b.centre * std::exp2 (-1.0 / 6.0) > 1.05 * centre)
                    worst = std::max (worst, std::abs (b.liftOn - b.rule()));

            NOTE ("    the third octaves clear of it are at most " << worst << " dB from the rule");
            CHECK_LESS (worst, amount < 0.75f ? (centre < 4000.0 ? 1.5 : 1.0) : 2.25);
        }
    }
}

//==============================================================================
// S5: sibilance.

CREME_TEST (smoothHoldsBackHardSibilantsAndLetsTheBreathBe)
{
    // The synthetic voice of Voice.h (a vowel, hard "s" sounds 15 dB over the vowel's top before each
    // phrase, a breath after it), a realistic vowel 22 dB under its pink balance and a bright one 7 dB
    // under, at Creme 50 % and 100 %, range from 10 kHz and from 4 kHz: what is added during the "s"
    // sounds is at least 6 dB less with Smooth than without, and the breath between the phrases loses
    // less than 1 dB of it.
    const auto sampleRate = 48000.0;

    for (const auto vowelTopDb : { -22.0, -7.0 })
    {
        const auto voice = test::voice::makeVoice (sampleRate, vowelTopDb);
        const auto trim = static_cast<size_t> (0.05 * sampleRate);

        for (const auto amount : { 0.5f, 1.0f })
        {
            for (const auto low : { 10000.0f, 4000.0f })
            {
                const auto off = addedTo (voice.signal, settings (amount, low), sampleRate);
                const auto on = addedTo (voice.signal, settings (amount, low, 20000.0f, true), sampleRate);
                double burstOn = 0.0, burstOff = 0.0, breathOn = 0.0, breathOff = 0.0;

                for (size_t p = 1; p < voice.bursts.size(); ++p)     // the first phrase starts from nothing
                {
                    burstOn += energyOf (on, voice.bursts[p].first, voice.bursts[p].second);
                    burstOff += energyOf (off, voice.bursts[p].first, voice.bursts[p].second);
                    breathOn += energyOf (on, voice.breaths[p].first + trim, voice.breaths[p].second - trim);
                    breathOff += energyOf (off, voice.breaths[p].first + trim, voice.breaths[p].second - trim);
                }

                const auto bursts = powerToDb (burstOn / burstOff), breath = powerToDb (breathOn / breathOff);
                NOTE ("vowel " << vowelTopDb << " dB, creme " << amount << ", from " << low << " Hz: \"s\" " << bursts << " dB, breath " << breath << " dB");
                CHECK_LESS (bursts, -6.0);
                CHECK_GREATER (breath, -1.0);
            }
        }
    }
}

//==============================================================================
// S6: in time.

CREME_TEST (smoothIsSteadyOnSteadyNoise)
{
    // Steady pink noise, Creme 20, 50 and 100 %, range from 2 kHz and from 10 kHz: in 100 ms windows the
    // lift of every third octave of the range (output over input in the same window) varies by less than
    // 0.3 dB (standard deviation): what Smooth holds back does not wander.
    const auto period = periodicNoise (16, 48000.0, 5, -20.0, tilted (0.0));
    std::vector<float> input;

    for (int pass = 0; pass < 3; ++pass)
        input.insert (input.end(), period.begin(), period.end());

    for (const auto amount : { 0.2f, 0.5f, 1.0f })
    {
        for (const auto low : { 2000.0f, 10000.0f })
        {
            const auto out = process (input, settings (amount, low, 20000.0f, true), 48000.0);
            auto worst = 0.0;

            for (const auto centre : thirdsBetween (low, 16100.0))
            {
                const auto a = bandPassed (out, 48000.0, centre * std::exp2 (-1.0 / 6.0), centre * std::exp2 (1.0 / 6.0));
                const auto b = bandPassed (input, 48000.0, centre * std::exp2 (-1.0 / 6.0), centre * std::exp2 (1.0 / 6.0));
                const auto window = static_cast<size_t> (4800);
                std::vector<double> lifts;

                for (auto at = static_cast<size_t> (72000); at + window <= a.size(); at += window)
                    lifts.push_back (powerToDb (energyOf (a, at, at + window) / energyOf (b, at, at + window)));

                const auto mean = std::accumulate (lifts.begin(), lifts.end(), 0.0) / static_cast<double> (lifts.size());
                auto variance = 0.0;

                for (const auto lift : lifts)
                    variance += (lift - mean) * (lift - mean) / static_cast<double> (lifts.size());

                worst = std::max (worst, std::sqrt (variance));
            }

            NOTE ("creme " << amount << ", from " << low << " Hz: the lift varies by " << worst << " dB at most");
            CHECK_LESS (worst, 0.3);
        }
    }
}

CREME_TEST (smoothCatchesAnSQuicklyAndLetsGo)
{
    // A dull steady programme (6 dB per octave darker than pink above 1 kHz) and an 80 ms "s" (noise in 6 to
    // 9 kHz, 15 dB over the programme there) with no fade-in, range from 4 kHz. In 6.2 to 8.8 kHz what is
    // added, with Smooth over without: nothing changes before the "s"; from 5 ms after its start to its end
    // it is at least 6 dB less (on average); 250 to 300 ms after its end, within 1 dB again (what is
    // withheld falls back with a time constant of 60 ms).
    const auto sampleRate = 48000.0;
    const auto programme = periodicNoise (17, sampleRate, 41, -20.0, tiltAbove (-6.0, 1000.0));
    const auto inBand = bandPower (binPowers (programme.data(), 17), sampleRate, 6000.0, 9000.0) / std::pow (2.0, 33.0);
    const auto hiss = periodicNoise (17, sampleRate, 43, powerToDb (inBand) + 15.0, [] (double f) { return f >= 6000.0 && f <= 9000.0 ? 1.0 : 0.0; });
    const auto start = static_cast<size_t> (sampleRate), end = static_cast<size_t> (1.08 * sampleRate);
    auto input = programme;

    for (auto i = start; i < end; ++i)
        input[i] += hiss[i];

    for (const auto amount : { 0.5f, 1.0f })
    {
        const auto off = bandPassed (addedTo (input, settings (amount, 4000.0f), sampleRate), sampleRate, 6200.0, 8800.0);
        const auto on = bandPassed (addedTo (input, settings (amount, 4000.0f, 20000.0f, true), sampleRate), sampleRate, 6200.0, 8800.0);
        const auto ms = [&] (double t) { return static_cast<size_t> (static_cast<double> (start) + t * 0.001 * sampleRate); };
        const auto ratio = [&] (size_t from, size_t to) { return powerToDb (energyOf (on, from, to) / energyOf (off, from, to)); };
        const auto msAfter = [&] (double t) { return end + static_cast<size_t> (t * 0.001 * sampleRate); };

        const auto before = ratio (ms (-50.0), ms (-5.0));
        const auto during = ratio (ms (5.0), end);
        const auto later = ratio (msAfter (250.0), msAfter (300.0));
        NOTE ("creme " << amount << ": before " << before << " dB, from 5 ms on " << during << " dB, 250 to 300 ms after " << later << " dB");
        CHECK_NEAR (before, 0.0, 0.2);
        CHECK_LESS (during, -6.0);
        CHECK_GREATER (later, -1.0);
    }
}

CREME_TEST (smoothDoesNotPumpOnDrums)
{
    // A drum loop (a kick, a snare on the off-beats, a hat on every sixteenth) at Creme 50 % and 100 %, range
    // from 6 kHz: what Smooth holds back in 6 to 18 kHz, in 5 ms windows, swings (10 to 90 %) by less than
    // 10 dB and by less than a quarter of what the loop itself does there.
    const auto sampleRate = 48000.0;
    const auto order = 17;
    const auto size = 1 << order;
    const auto hatNoise = periodicNoise (order, sampleRate, 51, -24.0, [] (double f) { return f >= 5000.0 ? 1.0 : 0.0; });
    const auto snareNoise = periodicNoise (order, sampleRate, 52, -12.0, [] (double f) { return f >= 150.0 ? 1000.0 / f / (1.0 + std::pow (f / 1500.0, 2.0)) : 0.0; });
    std::vector<float> loop (static_cast<size_t> (size));
    const auto sixteenth = size / 16;

    for (int i = 0; i < size; ++i)
    {
        const auto t16 = static_cast<double> (i % sixteenth) / sampleRate;
        const auto t4 = static_cast<double> (i % (4 * sixteenth)) / sampleRate;
        const auto t8 = static_cast<double> ((i + 2 * sixteenth) % (4 * sixteenth)) / sampleRate;
        const auto at = static_cast<size_t> (i);
        loop[at] = static_cast<float> (std::exp (-t16 / 0.025) * std::min (1.0, t16 / 0.0005) * hatNoise[at]
                                       + test::dbToGain (-8.0) * std::exp (-t4 / 0.15) * std::sin (2.0 * test::pi * (50.0 * t4 + 1.5 * (1.0 - std::exp (-t4 / 0.04))))
                                       + std::exp (-t8 / 0.09) * std::min (1.0, t8 / 0.001) * snareNoise[at]);
    }

    auto input = loop;
    input.insert (input.end(), loop.begin(), loop.end());

    const auto percentile = [] (std::vector<double> v, double p)
    {
        std::sort (v.begin(), v.end());
        return v[static_cast<size_t> (p * static_cast<double> (v.size() - 1))];
    };

    for (const auto amount : { 0.5f, 1.0f })
    {
        const auto off = bandPassed (addedTo (input, settings (amount, 6000.0f), sampleRate), sampleRate, 6000.0, 18000.0);
        const auto on = bandPassed (addedTo (input, settings (amount, 6000.0f, 20000.0f, true), sampleRate), sampleRate, 6000.0, 18000.0);
        const auto material = bandPassed (input, sampleRate, 6000.0, 18000.0);
        const auto window = static_cast<size_t> (0.005 * sampleRate);
        std::vector<double> held, level;

        for (auto at = static_cast<size_t> (size); at + window <= input.size(); at += window)
        {
            held.push_back (powerToDb (energyOf (off, at, at + window) / energyOf (on, at, at + window)));
            level.push_back (powerToDb (energyOf (material, at, at + window)));
        }

        const auto swing = percentile (held, 0.9) - percentile (held, 0.1), materialSwing = percentile (level, 0.9) - percentile (level, 0.1);
        NOTE ("creme " << amount << ": held back " << percentile (held, 0.5) << " dB (median), swinging by " << swing << " dB; the loop swings by " << materialSwing << " dB");
        CHECK_LESS (swing, 10.0);
        CHECK_LESS (swing, 0.25 * materialSwing);
    }
}

//==============================================================================
// S7: the level does not matter.

CREME_TEST (smoothIsLevelIndependent)
{
    // The same inputs 20 dB down and 20 dB up (at the top the leveller is hard at work): the output with
    // Smooth against the pink balance, band by band, moves by less than 0.5 dB on bright noise and on pink
    // noise; the lift left on a resonance moves by less than 0.5 dB; the "s" sounds still lose 6 dB and
    // more, and the breath less than 1 dB.
    const auto sampleRate = 48000.0;

    struct Case { std::function<double (double)> spectrum; float amount, low; };

    for (const auto& c : { Case { tiltAbove (2.0, 2000.0), 1.0f, 2000.0f }, Case { tilted (0.0), 0.5f, 2000.0f }, Case { tilted (0.0), 1.0f, 10000.0f } })
    {
        std::vector<Band> at[3];
        int i = 0;

        for (const auto level : { -20.0, -40.0, 0.0 })
            at[i++] = bandsOf (periodicNoise (noiseOrder, sampleRate, 5, level, c.spectrum), noiseOrder, settings (c.amount, c.low), sampleRate, c.low, 20200.0);

        auto worst = 0.0;

        for (int other = 1; other < 3; ++other)
            for (size_t b = 0; b < at[0].size(); ++b)
                worst = std::max (worst, std::abs (at[other][b].outOn() - at[0][b].outOn()));

        NOTE ("creme " << c.amount << ", from " << c.low << " Hz: the output with Smooth moves by at most " << worst << " dB");
        CHECK_LESS (worst, 0.5);
    }

    {
        double liftOn[3] = {};
        int i = 0;

        for (const auto level : { -20.0, -40.0, 0.0 })
        {
            const auto input = periodicNoise (noiseOrder, sampleRate, 7, level, withResonance (5000.0));
            const auto in = binPowers (input.data(), noiseOrder);
            const auto on = binPowers (process (input, settings (0.5f, 2000.0f, 20000.0f, true), sampleRate, 3).data(), noiseOrder);
            liftOn[i++] = powerToDb (bandPower (on, sampleRate, 4875.0, 5125.0) / bandPower (in, sampleRate, 4875.0, 5125.0));
        }

        NOTE ("resonance at 5 kHz, lift with Smooth at -20, -40 and 0 dBFS: " << liftOn[0] << ", " << liftOn[1] << ", " << liftOn[2] << " dB");
        CHECK_NEAR (liftOn[1], liftOn[0], 0.5);
        CHECK_NEAR (liftOn[2], liftOn[0], 0.5);
    }

    for (const auto shift : { -20.0, 20.0 })
    {
        auto voice = test::voice::makeVoice (sampleRate, -22.0);

        for (auto& sample : voice.signal)
            sample *= static_cast<float> (test::dbToGain (shift));

        const auto off = addedTo (voice.signal, settings (0.5f, 10000.0f), sampleRate);
        const auto on = addedTo (voice.signal, settings (0.5f, 10000.0f, 20000.0f, true), sampleRate);
        const auto trim = static_cast<size_t> (0.05 * sampleRate);
        double burstOn = 0.0, burstOff = 0.0, breathOn = 0.0, breathOff = 0.0;

        for (size_t p = 1; p < voice.bursts.size(); ++p)
        {
            burstOn += energyOf (on, voice.bursts[p].first, voice.bursts[p].second);
            burstOff += energyOf (off, voice.bursts[p].first, voice.bursts[p].second);
            breathOn += energyOf (on, voice.breaths[p].first + trim, voice.breaths[p].second - trim);
            breathOff += energyOf (off, voice.breaths[p].first + trim, voice.breaths[p].second - trim);
        }

        NOTE ("voice " << shift << " dB: \"s\" " << powerToDb (burstOn / burstOff) << " dB, breath " << powerToDb (breathOn / breathOff) << " dB");
        CHECK_LESS (powerToDb (burstOn / burstOff), -6.0);
        CHECK_GREATER (powerToDb (breathOn / breathOff), -1.0);
    }
}

//==============================================================================
// S9: sample rates and block sizes.

CREME_TEST (smoothWithTheStageIsTheSameAtEverySampleRate)
{
    // Pink noise and a dull mix with a resonance at 5 kHz, the same spectrum at 44.1, 48, 96 and 192 kHz:
    // the lift with Smooth in every third octave from 2 to 16 kHz agrees within half a dB.
    struct Case { const char* name; std::function<double (double)> spectrum; float amount, low; };

    for (const auto& c : { Case { "pink", tilted (0.0), 0.5f, 2000.0f }, Case { "pink", tilted (0.0), 1.0f, 6000.0f },
                           Case { "resonance at 5 kHz", withResonance (5000.0), 0.5f, 2000.0f } })
    {
        std::vector<Band> reference;
        auto worst = 0.0;

        for (const auto sampleRate : { 48000.0, 44100.0, 96000.0, 192000.0 })
        {
            const auto order = test::probeOrder (sampleRate);
            const auto bands = bandsOf (periodicNoise (order, sampleRate, 5, -20.0, c.spectrum), order, settings (c.amount, c.low), sampleRate, c.low, 16100.0);

            if (reference.empty())
                reference = bands;

            for (size_t b = 0; b < bands.size(); ++b)
                worst = std::max (worst, std::abs (bands[b].liftOn - reference[b].liftOn));
        }

        NOTE (c.name << ", creme " << c.amount << ", from " << c.low << " Hz: the sample rates differ by at most " << worst << " dB");
        CHECK_LESS (worst, 0.5);
    }
}

CREME_TEST (smoothDoesNotCareAboutTheBlockSize)
{
    // The same bright input in blocks of 1, 7, 64, 512 and 4096 samples, Smooth on, stereo: the same output
    // to the last bit (the engine works in control periods of its own).
    const auto input = periodicNoise (15, 48000.0, 3, -20.0, tiltAbove (2.0, 2000.0));
    const auto reference = process (input, settings (1.0f, 3000.0f, 20000.0f, true), 48000.0, 1, 2, 512);

    for (const auto blockSize : { 1, 7, 64, 4096 })
    {
        const auto other = process (input, settings (1.0f, 3000.0f, 20000.0f, true), 48000.0, 1, 2, blockSize);
        int different = 0;

        for (size_t i = 0; i < reference.size(); ++i)
            if (! juce::exactlyEqual (reference[i], other[i]))
                ++different;

        CHECK_MSG (different == 0, "blocks of " << blockSize << ": " << different << " samples differ from blocks of 512");
    }
}

//==============================================================================
// S10: what Smooth holds back, for the interface.

CREME_TEST (smoothReportsWhatItHoldsBack)
{
    // Metering::smoothHeldBackDb is how much less is added in the range because of Smooth, in dB. Measured
    // here as the energy of what is added (output less input) in the range without Smooth over with it: the
    // reading (the mean of the last second) is within 1 dB of that where Smooth holds part of the lift back,
    // and reads 40 dB (all of it, near enough) where it holds back everything. It is within 1 dB of its final
    // value from 0.7 s on, 0 on a dull top, and 0 with Smooth off, bypassed or with the meter off.
    const auto sampleRate = 48000.0;

    struct Case { const char* name; std::function<double (double)> spectrum; float amount, low; bool smooth; double expectLow, expectHigh; };

    const Case cases[] = { { "pink, 50 %, from 2 kHz", tilted (0.0), 0.5f, 2000.0f, true, -1.0, 1.0 },
                           { "pink, 20 %, from 10 kHz", tilted (0.0), 0.2f, 10000.0f, true, -1.0, 1.0 },
                           { "pink, 100 %, from 10 kHz", tilted (0.0), 1.0f, 10000.0f, true, -1.0, 1.0 },
                           { "2 dB/oct darker, 100 %, from 2 kHz", tiltAbove (-2.0, 1000.0), 1.0f, 2000.0f, true, -1.0, 1.0 },
                           { "4 dB/oct brighter, 100 %, from 2 kHz", tiltAbove (4.0, 2000.0), 1.0f, 2000.0f, true, 39.0, 40.0 },
                           { "6 dB/oct darker, 50 %, from 10 kHz", tiltAbove (-6.0, 1000.0), 0.5f, 10000.0f, true, 0.0, 0.1 },
                           { "4 dB/oct brighter, Smooth off", tiltAbove (4.0, 2000.0), 1.0f, 2000.0f, false, 0.0, 0.0 } };

    for (const auto& c : cases)
    {
        const auto period = periodicNoise (16, sampleRate, 5, -20.0, c.spectrum);
        std::vector<float> input (period);
        input.insert (input.end(), period.begin(), period.end());

        std::vector<std::pair<double, float>> readings;
        creme::Engine engine;
        engine.prepare (sampleRate, 512, 2);
        engine.setMeteringEnabled (true);
        const auto params = settings (c.amount, c.low, 20000.0f, c.smooth);
        engine.setParams (params);
        engine.reset();
        auto buffer = test::toBuffer (input, 2);

        for (int start = 0; start < buffer.getNumSamples(); start += 512)
        {
            juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, start, std::min (512, buffer.getNumSamples() - start));
            engine.setParams (params);
            engine.process (view);
            const auto metering = engine.getMetering();
            CHECK (metering.smoothHeldBackDb >= 0.0f);
            readings.emplace_back ((start + 512) / sampleRate, metering.smoothHeldBackDb);
        }

        const auto end = readings.back().first;
        double reading = 0.0, count = 0.0;

        for (const auto& r : readings)
            if (r.first > end - 1.0) { reading += static_cast<double> (r.second); count += 1.0; }

        reading /= count;
        double settledFrom = 0.0;

        for (const auto& r : readings)
            if (std::abs (static_cast<double> (r.second) - reading) > 1.0)
                settledFrom = r.first;

        // What is added in the range, without Smooth and with it, over the second half.
        const auto withSmooth = std::vector<float> (buffer.getReadPointer (0), buffer.getReadPointer (0) + buffer.getNumSamples());
        const auto without = process (input, settings (c.amount, c.low), sampleRate, 1, 2);
        std::vector<float> addedWith (input.size()), addedWithout (input.size());

        for (size_t i = 0; i < input.size(); ++i)
        {
            addedWith[i] = withSmooth[i] - input[i];
            addedWithout[i] = without[i] - input[i];
        }

        const auto half = input.size() / 2;
        const auto measured = powerToDb (energyOf (bandPassed (addedWithout, sampleRate, c.low, 20000.0), half, input.size())
                                         / energyOf (bandPassed (addedWith, sampleRate, c.low, 20000.0), half, input.size()));

        NOTE (c.name << ": reads " << reading << " dB, measured " << measured << " dB, settled from " << settledFrom << " s");

        if (c.expectLow < 0.0)
        {
            CHECK_NEAR (reading, measured, 1.0);
            CHECK_GREATER (reading, 3.0);
        }
        else
        {
            CHECK_MSG (reading >= c.expectLow && reading <= c.expectHigh, c.name << ": reads " << reading << " dB");
        }

        CHECK_LESS (settledFrom, 0.7);
    }

    // Bypassed, with the meter off, in silence: nothing to read.
    {
        const auto input = periodicNoise (15, sampleRate, 5, -20.0, tilted (0.0));
        creme::Engine engine;
        engine.prepare (sampleRate, 512, 2);
        engine.setMeteringEnabled (true);
        auto params = settings (1.0f, 2000.0f, 20000.0f, true);
        auto buffer = test::toBuffer (input, 2);
        test::processInBlocks (engine, buffer, params, 512);
        CHECK_GREATER (engine.getMetering().smoothHeldBackDb, 3.0f);

        engine.setMeteringEnabled (false);
        CHECK (juce::exactlyEqual (engine.getMetering().smoothHeldBackDb, 0.0f));

        engine.setMeteringEnabled (true);
        params.bypassed = true;
        buffer = test::toBuffer (input, 2);
        test::processInBlocks (engine, buffer, params, 512);
        CHECK (juce::exactlyEqual (engine.getMetering().smoothHeldBackDb, 0.0f));

        params.bypassed = false;
        juce::AudioBuffer<float> silence (2, 512);

        for (int block = 0; block < 100; ++block)
        {
            silence.clear();
            engine.setParams (params);
            engine.process (silence);
        }

        CHECK (juce::exactlyEqual (engine.getMetering().smoothHeldBackDb, 0.0f));
    }
}

//==============================================================================
// Never below the dry signal.

CREME_TEST (smoothWithTheStageNeverCutsTheDrySignal)
{
    // A steady tone is the brightest thing there is against its own body: Smooth takes what it can of its
    // lift. The tone never comes out more than 0.15 dB below its level going in, or (next to a closed band,
    // where what is added is out of phase with the dry signal and the stage alone takes a tone up to 0.6 dB
    // under: EngineCream.cpp) never more than 0.05 dB below where it is without Smooth. (Before this Smooth,
    // the lowest was 0.24 dB under, with Smooth on; now 0.25 dB, on 3.6 kHz under a 6 to 14 kHz band.)
    auto lowest = 100.0, lowestOff = 100.0;
    std::string lowestAt;

    for (const auto low : { 1000.0f, 3000.0f, 6000.0f, 12000.0f })
    {
        for (const auto high : { 20000.0f, 14000.0f })
        {
            if (high < 1.25f * low)
                continue;

            for (const auto amount : { 0.4f, 1.0f })
            {
                for (double frequency = 1000.0; frequency < 19000.0; frequency *= std::exp2 (1.0 / 6.0))
                {
                    const auto on = test::gainDbAt (settings (amount, low, high, true), 48000.0, frequency, -30.0, 1);
                    const auto off = test::gainDbAt (settings (amount, low, high), 48000.0, frequency, -30.0, 1);
                    lowestOff = std::min (lowestOff, off);

                    if (on < lowest)
                    {
                        std::ostringstream where;
                        where << frequency << " Hz with creme " << amount << ", range " << low << " to " << high << " Hz (" << off << " dB without Smooth)";
                        lowest = on;
                        lowestAt = where.str();
                    }

                    CHECK_GREATER (on, std::min (-0.15, off - 0.05));
                }
            }
        }
    }

    NOTE ("lowest gain of a steady tone with Smooth on: " << lowest << " dB at " << lowestAt << "; without Smooth " << lowestOff << " dB");
}
