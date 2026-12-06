// The crush: the parallel bus's limiter, inside the engine (see the notes at the top of src/dsp/CremeEngine.cpp
// and reference/creme_reference.py, THE CRUSH), and the sheen. The tests follow the requirements C1 to C13 of the
// crush's design; "the plain lift" is the same engine with setCrush (false): no crush, no makeup.
//
// Set CREME_TEST_NOTES in the environment to have the measured numbers printed as well:
//
//   CREME_TEST_NOTES=1 CremeTests crush

#include "Measure.h"
#include "TestFramework.h"
#include "Voice.h"
#include "Drums.h"

#include <chrono>
#include <limits>

namespace
{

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

using test::noise;
using test::allFinite;

double powerToDb (double power)   { return 10.0 * std::log10 (std::max (power, 1.0e-300)); }

creme::EngineParams settings (float amount, float lowHz = 10000.0f, float highHz = 20000.0f, bool smooth = false, bool delta = false)
{
    creme::EngineParams params;
    params.creme = amount;
    params.lowHz = lowHz;
    params.highHz = highHz;
    params.smooth = smooth;
    params.delta = delta;
    return params;
}

/** Runs a signal through a new engine (the same on every channel) and returns the first
    channel. crush: with the crush (the engine as it is), or without it (the plain lift, for comparisons). */
std::vector<float> run (const std::vector<float>& input, const creme::EngineParams& params, double sampleRate,
                        bool crush = true, int channels = 1, int blockSize = 512)
{
    creme::Engine engine;
    engine.setCrush (crush);
    engine.prepare (sampleRate, blockSize, channels);
    engine.setParams (params);
    engine.reset();

    auto buffer = test::toBuffer (input, channels);
    test::processInBlocks (engine, buffer, params, blockSize);
    return { buffer.getReadPointer (0), buffer.getReadPointer (0) + buffer.getNumSamples() };
}

/** What the engine adds: its output less its input. */
std::vector<float> addedBy (const std::vector<float>& input, const creme::EngineParams& params, double sampleRate, bool crush = true)
{
    auto out = run (input, params, sampleRate, crush);

    for (size_t i = 0; i < out.size(); ++i)
        out[i] -= input[i];

    return out;
}

int orderFor (size_t length)
{
    int order = 1;

    while ((static_cast<size_t> (1) << order) < length)
        ++order;

    return order;
}

/** One biquad over a signal in place, forwards. */
void biquad (std::vector<double>& x, double b0, double b1, double b2, double a1, double a2)
{
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;

    for (auto& v : x)
    {
        const auto out = b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = v; y2 = y1; y1 = out;
        v = out;
    }
}

/** The part of a signal between two frequencies: 4th-order Butterworth high-pass and low-pass
    (bilinear, prewarped), run forwards and backwards (zero phase), so a window of it holds
    what happened in that window and not the ringing of a brick wall. */
std::vector<float> bandPassed (const std::vector<float>& signal, double sampleRate, double lowHz, double highHz)
{
    std::vector<double> x (signal.begin(), signal.end());
    const double qs[2] = { 0.54119610014619701, 1.3065629648763766 };

    for (int pass = 0; pass < 2; ++pass)
    {
        for (const auto q : qs)
        {
            auto k = std::tan (test::pi * lowHz / sampleRate);
            auto norm = 1.0 / (1.0 + k / q + k * k);
            biquad (x, norm, -2.0 * norm, norm, 2.0 * (k * k - 1.0) * norm, (1.0 - k / q + k * k) * norm);

            k = std::tan (test::pi * std::min (highHz, 0.45 * sampleRate) / sampleRate);
            norm = 1.0 / (1.0 + k / q + k * k);
            biquad (x, k * k * norm, 2.0 * k * k * norm, k * k * norm, 2.0 * (k * k - 1.0) * norm, (1.0 - k / q + k * k) * norm);
        }

        std::reverse (x.begin(), x.end());
    }

    return { x.begin(), x.end() };
}

double energy (const std::vector<float>& signal, size_t from, size_t to)
{
    double sum = 0.0;

    for (auto i = from; i < std::min (to, signal.size()); ++i)
        sum += static_cast<double> (signal[i]) * static_cast<double> (signal[i]);

    return sum;
}

/** Bessel I0 for the Kaiser window. */
double besselI0 (double x)
{
    double sum = 1.0, term = 1.0;

    for (int k = 1; k < 200 && term > 1.0e-20 * sum; ++k)
    {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
    }

    return sum;
}

/** Kaiser-windowed (beta 30: side lobes far under anything measured here) magnitude spectrum
    of 2^order samples in dBFS: a full-scale sine reads 0 dB. The main lobe is about ten bins
    either side. */
std::vector<double> kaiserSpectrumDb (const float* samples, int order)
{
    using Complex = juce::dsp::Complex<float>;
    const auto size = static_cast<size_t> (1) << order;
    std::vector<Complex> time (size), spectrum (size);
    const auto beta = 30.0, norm = besselI0 (beta);
    double windowSum = 0.0;

    for (size_t i = 0; i < size; ++i)
    {
        const auto r = 2.0 * (static_cast<double> (i) + 0.5) / static_cast<double> (size) - 1.0;
        const auto window = besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / norm;
        time[i] = { static_cast<float> (window * static_cast<double> (samples[i])), 0.0f };
        windowSum += window;
    }

    juce::dsp::FFT (order).perform (time.data(), spectrum.data(), false);
    std::vector<double> out (size / 2 + 1);

    for (size_t bin = 0; bin < out.size(); ++bin)
        out[bin] = test::gainToDb (2.0 * std::abs (std::complex<double> (spectrum[bin].real(), spectrum[bin].imag())) / windowSum);

    return out;
}

/** The loudest bin within `tolerance` Hz of a frequency, in dB. */
double peakNear (const std::vector<double>& spectrum, double sampleRate, double frequency, double tolerance)
{
    const auto binHz = sampleRate / static_cast<double> (2 * (spectrum.size() - 1));
    auto loudest = -400.0;

    for (size_t bin = 0; bin < spectrum.size(); ++bin)
        if (std::abs (static_cast<double> (bin) * binHz - frequency) <= tolerance)
            loudest = std::max (loudest, spectrum[bin]);

    return loudest;
}

/** The loudest bin in [lowHz, highHz] that is further than `guard` Hz from every frequency listed. */
double loudestBetween (const std::vector<double>& spectrum, double sampleRate, double lowHz, double highHz,
                       const std::vector<double>& avoid = {}, double guard = 0.0)
{
    const auto binHz = sampleRate / static_cast<double> (2 * (spectrum.size() - 1));
    auto loudest = -400.0;

    for (size_t bin = 0; bin < spectrum.size(); ++bin)
    {
        const auto f = static_cast<double> (bin) * binHz;

        if (f < lowHz || f > highHz)
            continue;

        auto near = false;

        for (const auto a : avoid)
            near = near || std::abs (f - a) <= guard;

        if (! near)
            loudest = std::max (loudest, spectrum[bin]);
    }

    return loudest;
}

/** Third-octave centres from 1 kHz up to `top`. */
std::vector<double> thirdsUpTo (double top, double bottom = 1000.0)
{
    std::vector<double> out;

    for (int k = 0; ; ++k)
    {
        const auto f = bottom * std::exp2 (k / 3.0);

        if (f > top * 1.001)
            break;

        out.push_back (f);
    }

    return out;
}

//==============================================================================
// The synthetic voice (Voice.h)

using test::voice::Voice;
using test::voice::makeVoice;

/** Peak over RMS in dB. */
double crestDb (const std::vector<float>& signal, size_t from)
{
    double peak = 0.0, sum = 0.0;

    for (auto i = from; i < signal.size(); ++i)
    {
        peak = std::max (peak, std::abs (static_cast<double> (signal[i])));
        sum += static_cast<double> (signal[i]) * static_cast<double> (signal[i]);
    }

    return test::gainToDb (peak / std::sqrt (sum / static_cast<double> (signal.size() - from)));
}

/** The second and third harmonics of a sine at `levelDb` (RMS) and f0, in dB re the fundamental. */
std::pair<double, double> harmonics (double sampleRate, double levelDb, float amount, float lowHz = 6000.0f, double f0 = 3000.0)
{
    const auto settle = static_cast<int> (0.3 * sampleRate);
    const auto order = orderFor (static_cast<size_t> (0.6 * sampleRate));
    const auto input = test::sine (f0, test::dbToGain (levelDb) * std::sqrt (2.0), sampleRate, settle + (1 << order));
    const auto out = run (input, settings (amount, lowHz), sampleRate);
    const auto spectrum = kaiserSpectrumDb (out.data() + settle, order);
    const auto first = peakNear (spectrum, sampleRate, f0, 5.0);
    return { peakNear (spectrum, sampleRate, 2.0 * f0, 5.0) - first, peakNear (spectrum, sampleRate, 3.0 * f0, 5.0) - first };
}


//==============================================================================
// The crush on a drum loop and a voice (Drums.h, Voice.h): what C4, C5, C7, C10 and C11 measure.

/** What the crush does to a drum loop in the range: the peak level of each hit (the largest sample in its first
    30 ms) against the dry signal's, and the lift of the rest of each hit (from 30 ms to the next eighth) and the
    crest factor of what is added, with the crush and without it (the plain lift). From the second half of an
    eight-second loop, by then in its steady state. */
struct DrumNumbers
{
    double peakRise = 0.0, peakRisePlain = 0.0;     // dB, the mean over the hits
    double decayLift = 0.0, decayPlain = 0.0;       // dB
    double crest = 0.0, crestPlain = 0.0;           // dB, of what is added in the range
};

DrumNumbers drumNumbers (double sampleRate, float amount, float lowHz, float highHz, double levelDb = 0.0)
{
    const auto loop = test::drums::makeDrumLoop (sampleRate, 8.0, levelDb);
    const auto& x = loop.signal;
    const auto params = settings (amount, lowHz, highHz);
    const auto top = std::min (static_cast<double> (highHz), 20000.0);
    const auto dry = bandPassed (x, sampleRate, lowHz, top);
    const auto with = bandPassed (run (x, params, sampleRate, true), sampleRate, lowHz, top);
    const auto plain = bandPassed (run (x, params, sampleRate, false), sampleRate, lowHz, top);
    const auto split = static_cast<size_t> (0.030 * sampleRate);
    const auto from = static_cast<size_t> (4.0 * sampleRate);
    DrumNumbers r;
    double decayDry = 0.0, decayWith = 0.0, decayPlain = 0.0;
    int hits = 0;

    const auto peak = [] (const std::vector<float>& s, size_t a, size_t b)
    {
        double p = 0.0;

        for (auto i = a; i < std::min (b, s.size()); ++i)
            p = std::max (p, std::abs (static_cast<double> (s[i])));

        return p;
    };

    for (size_t k = 0; k < loop.onsets.size(); ++k)
    {
        const auto onset = loop.onsets[k];

        if (onset < from)
            continue;

        const auto next = k + 1 < loop.onsets.size() ? loop.onsets[k + 1] : x.size();
        const auto p = peak (dry, onset, onset + split);
        r.peakRise += test::gainToDb (peak (with, onset, onset + split) / p);
        r.peakRisePlain += test::gainToDb (peak (plain, onset, onset + split) / p);
        decayDry += energy (dry, onset + split, next);
        decayWith += energy (with, onset + split, next);
        decayPlain += energy (plain, onset + split, next);
        ++hits;
    }

    r.peakRise /= hits;
    r.peakRisePlain /= hits;
    r.decayLift = powerToDb (decayWith / decayDry);
    r.decayPlain = powerToDb (decayPlain / decayDry);

    std::vector<float> addedWith (x.size()), addedPlain (x.size());

    for (size_t i = 0; i < x.size(); ++i)
    {
        addedWith[i] = with[i] - dry[i];
        addedPlain[i] = plain[i] - dry[i];
    }

    r.crest = crestDb (addedWith, from);
    r.crestPlain = crestDb (addedPlain, from);
    return r;
}

/** What the crush does to the synthetic voice (Voice.h, its top 22 dB under the pink balance of its body) in the
    range: the energy added during the hard "s" sounds and the lift of the breaths, with the crush and without it,
    and the crest factor of what is added. From the second phrase on. */
struct VoiceNumbers
{
    double sibilants = 0.0;                         // dB: energy added during the "s" sounds, against the plain lift's
    double breathLift = 0.0, breathPlain = 0.0;     // dB
    double crest = 0.0, crestPlain = 0.0;           // dB, of what is added in the range
};

VoiceNumbers voiceNumbers (double sampleRate, float amount, float lowHz, float highHz, double levelDb = 0.0, bool smooth = false)
{
    auto voice = makeVoice (sampleRate, -22.0);

    for (auto& v : voice.signal)
        v = static_cast<float> (static_cast<double> (v) * test::dbToGain (levelDb));

    const auto& x = voice.signal;
    const auto params = settings (amount, lowHz, highHz, smooth);
    const auto top = std::min (static_cast<double> (highHz), 20000.0);
    const auto dry = bandPassed (x, sampleRate, lowHz, top);
    const auto with = bandPassed (run (x, params, sampleRate, true), sampleRate, lowHz, top);
    const auto plain = bandPassed (run (x, settings (amount, lowHz, highHz), sampleRate, false), sampleRate, lowHz, top);
    std::vector<float> addedWith (x.size()), addedPlain (x.size());

    for (size_t i = 0; i < x.size(); ++i)
    {
        addedWith[i] = with[i] - dry[i];
        addedPlain[i] = plain[i] - dry[i];
    }

    VoiceNumbers r;
    double sWith = 0.0, sPlain = 0.0, bDry = 0.0, bWith = 0.0, bPlain = 0.0;

    for (size_t k = 1; k < voice.bursts.size(); ++k)
    {
        sWith += energy (addedWith, voice.bursts[k].first, voice.bursts[k].second);
        sPlain += energy (addedPlain, voice.bursts[k].first, voice.bursts[k].second);
    }

    for (size_t k = 1; k < voice.breaths.size(); ++k)
    {
        bDry += energy (dry, voice.breaths[k].first, voice.breaths[k].second);
        bWith += energy (with, voice.breaths[k].first, voice.breaths[k].second);
        bPlain += energy (plain, voice.breaths[k].first, voice.breaths[k].second);
    }

    r.sibilants = powerToDb (sWith / sPlain);
    r.breathLift = powerToDb (bWith / bDry);
    r.breathPlain = powerToDb (bPlain / bDry);
    r.crest = crestDb (addedWith, voice.bursts[1].first);
    r.crestPlain = crestDb (addedPlain, voice.bursts[1].first);
    return r;
}

} // namespace

//==============================================================================
// C1: at Creme = 0 the output is the input; silence in, silence out.

CREME_TEST (crushAtZeroAddsNothing)
{
    // At Creme = 0 the output is the input bit for bit (with Smooth too; in Delta nothing at all), at every
    // sample rate, mono and stereo, also after the amount has come down to 0 from the full amount (C1).
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        for (const auto channels : { 1, 2 })
        {
            auto input = noise (16384, 0.4);
            const auto tone = test::sine (4000.0, 0.3, sampleRate, 16384);

            for (size_t i = 0; i < input.size(); ++i)
                input[i] += tone[i];

            for (const auto smooth : { false, true })
            {
                for (const auto delta : { false, true })
                {
                    creme::Engine engine;
                    engine.prepare (sampleRate, 512, channels);
                    auto buffer = test::toBuffer (input, channels);
                    test::processInBlocks (engine, buffer, settings (0.0f, 6000.0f, 20000.0f, smooth, delta), 512);

                    int different = 0;

                    for (int channel = 0; channel < channels; ++channel)
                        for (int i = 0; i < buffer.getNumSamples(); ++i)
                            if (! juce::exactlyEqual (buffer.getSample (channel, i), delta ? 0.0f : input[static_cast<size_t> (i)]))
                                ++different;

                    CHECK_MSG (different == 0, sampleRate << " Hz, " << channels << " channel(s), Smooth " << smooth << ", Delta " << delta
                                                          << ": " << different << " samples differ");
                }
            }
        }

        // From the full amount down to 0: once the knob has settled, nothing is added again.
        {
            creme::Engine engine;
            engine.prepare (sampleRate, 512, 2);
            const auto input = noise (static_cast<int> (sampleRate), 0.4, 3);
            auto buffer = test::toBuffer (input, 2);
            const auto half = 512 * (buffer.getNumSamples() / 1024);

            for (int start = 0; start < buffer.getNumSamples(); start += 512)
            {
                const auto length = std::min (512, buffer.getNumSamples() - start);
                juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, start, length);
                engine.setParams (settings (start < half ? 1.0f : 0.0f, 6000.0f, 20000.0f, true));
                engine.process (view);
            }

            int different = 0;

            for (int i = half + static_cast<int> (0.2 * sampleRate); i < buffer.getNumSamples(); ++i)
                if (! juce::exactlyEqual (buffer.getSample (0, i), input[static_cast<size_t> (i)]))
                    ++different;

            CHECK_MSG (different == 0, sampleRate << " Hz: " << different << " samples differ 200 ms after the amount reached 0");
        }

        // Silence in, silence out: exact zeros, at full amount with Smooth on.
        {
            creme::Engine engine;
            engine.prepare (sampleRate, 512, 2);
            juce::AudioBuffer<float> silence (2, static_cast<int> (sampleRate / 2));
            silence.clear();
            test::processInBlocks (engine, silence, settings (1.0f, 6000.0f, 20000.0f, true), 512);
            CHECK_LESS (test::peakDb (silence.getReadPointer (0), silence.getNumSamples()), -199.0);
            CHECK_LESS (test::peakDb (silence.getReadPointer (1), silence.getNumSamples()), -199.0);
        }
    }
}

//==============================================================================
// C2: no latency, nothing before an impulse, and small steady signals get the curve.

CREME_TEST (crushAddsNoLatencyAndSmallSignalsGetTheCurve)
{
    // What is added in answer to a click starts on the click's own sample (nothing before it: no look-ahead and
    // no pre-ringing), at every rate, with the sheen's half-band filters in place below 80 kHz. And steady
    // signals at -40 dBFS, a pink balance and sines from 1 to 18 kHz, get the plain lift's curve within 0.3 dB
    // (the crush leaves them alone; its makeup is 0.045 dB on what is added) at 44.1, 48, 96 and 192 kHz.
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        creme::Engine engine;
        engine.prepare (sampleRate, 512, 2);
        CHECK (engine.getLatencySamples() == 0);

        std::vector<float> click (2048, 0.0f);
        click[1000] = 0.5f;
        const auto out = run (click, settings (1.0f, 4000.0f, 20000.0f, false, true), sampleRate);
        auto before = 0.0;

        for (size_t i = 0; i < 1000; ++i)
            before = std::max (before, std::abs (static_cast<double> (out[i])));

        CHECK (juce::exactlyEqual (before, 0.0));
        CHECK_GREATER (std::abs (out[1000]), 0.05f);

        const auto thirds = thirdsUpTo (18000.0);
        double worstPink = 0.0, worstSine = 0.0;

        for (const auto& params : { settings (1.0f, 4000.0f, 16000.0f), settings (0.2f, 4000.0f, 16000.0f), settings (1.0f, 2000.0f, 6300.0f),
                                    settings (1.0f, 10000.0f), settings (0.5f, 1000.0f) })
        {
            const auto with = test::pinkResponseDb (params, sampleRate, thirds, -40.0);
            creme::Engine plainEngine;
            plainEngine.setCrush (false);

            for (size_t i = 0; i < thirds.size(); ++i)
            {
                // the plain lift's curve: the lift itself (a steady sine through the engine without the crush)
                const auto curve = [&]
                {
                    plainEngine.prepare (sampleRate, 512, 1);
                    plainEngine.setParams (params);
                    plainEngine.reset();
                    const auto settle = static_cast<int> (0.3 * sampleRate), measure = static_cast<int> (0.2 * sampleRate);
                    const auto input = test::sine (thirds[i], test::dbToGain (-40.0), sampleRate, settle + measure);
                    auto buffer = test::toBuffer (input, 1);
                    test::processInBlocks (plainEngine, buffer, params, 512);
                    return test::gainToDb (test::toneAmplitude (buffer.getReadPointer (0) + settle, measure, thirds[i], sampleRate)
                                           / test::toneAmplitude (input.data() + settle, measure, thirds[i], sampleRate));
                }();

                worstPink = std::max (worstPink, std::abs (with[i] - curve));
                worstSine = std::max (worstSine, std::abs (test::gainDbAt (params, sampleRate, thirds[i], -40.0, 1) - curve));
            }
        }

        NOTE (sampleRate << " Hz: at -40 dBFS, against the curve: pink at most " << worstPink << " dB, sines at most " << worstSine << " dB");
        CHECK_LESS (worstPink, 0.3);
        CHECK_LESS (worstSine, 0.3);
    }
}

//==============================================================================
// C3: no phase cancellation.

CREME_TEST (crushNeverCancels)
{
    // Steady sines from 20 Hz to 20 kHz and pink noise, at amounts and ranges including the closed bands 4 to 16 kHz
    // and 2 to 6.3 kHz: the output is never more than 0.5 dB under the input at any sine's frequency or in any third
    // octave (what is added is what a minimum-phase shelf adds, so dry + added is that shelf, and the crush leaves
    // steady signals alone). Measured: 0.00 dB for the sines, at most 0.06 dB under on pink with Smooth on.
    const auto sampleRate = 48000.0;
    const std::vector<double> frequencies { 20.0, 50.0, 100.0, 200.0, 400.0, 800.0, 1000.0, 1500.0, 2000.0, 2500.0, 3000.0, 3500.0,
                                            4000.0, 5000.0, 6300.0, 7000.0, 8000.0, 10000.0, 12500.0, 16000.0, 18000.0, 20000.0 };
    const creme::EngineParams cases[] = { settings (0.1f, 4000.0f, 16000.0f), settings (1.0f, 4000.0f, 16000.0f), settings (1.0f, 2000.0f, 6300.0f),
                                          settings (0.5f, 2000.0f, 6300.0f), settings (1.0f, 10000.0f), settings (1.0f, 1000.0f, 2000.0f) };
    auto lowestSine = 0.0, lowestPink = 0.0;

    for (const auto& params : cases)
    {
        for (const auto frequency : frequencies)
            lowestSine = std::min (lowestSine, test::gainDbAt (params, sampleRate, frequency, -20.0, 1));

        for (const auto smooth : { false, true })
        {
            auto p = params;
            p.smooth = smooth;
            const auto order = 17;
            const auto period = test::periodicNoise (order, sampleRate, 2, -20.0, test::tilted (0.0));
            std::vector<float> input;

            for (int pass = 0; pass < 3; ++pass)
                input.insert (input.end(), period.begin(), period.end());

            const auto out = run (input, p, sampleRate);
            const auto x = test::spectrumOf (period.data(), order);
            const auto y = test::spectrumOf (out.data() + 2 * period.size(), order);
            const auto binHz = sampleRate / static_cast<double> (1 << order);

            for (const auto centre : thirdsUpTo (20000.0, 25.0))
            {
                double px = 0.0, py = 0.0;

                for (auto bin = static_cast<size_t> (std::ceil (centre * std::exp2 (-1.0 / 6.0) / binHz));
                     bin < std::min (x.size(), static_cast<size_t> (centre * std::exp2 (1.0 / 6.0) / binHz)); ++bin)
                {
                    px += std::norm (x[bin]);
                    py += std::norm (y[bin]);
                }

                if (px > 0.0)
                    lowestPink = std::min (lowestPink, powerToDb (py / px));
            }
        }
    }

    NOTE ("steady sines: at most " << -lowestSine << " dB under the input; pink: at most " << -lowestPink << " dB in a third octave");
    CHECK_GREATER (lowestSine, -0.5);
    CHECK_GREATER (lowestPink, -0.5);
}

CREME_TEST (crushNeverTakesTransientsUnderTheDrySignal)
{
    // On the drum loop and the voice (Smooth off), the long-term output is not under the input in any third octave
    // that carries the material (within 40 dB of its loudest): what the crush takes away is high-passed under the
    // range, so the lift's skirt there (a little phase, next to no level) is left as it is. Measured: 0.00 dB on the
    // drums, 0.014 dB under on the voice at 100 Hz, a band 39 dB under its loudest. (Taking a plain gain off all that
    // is added, as before, left the drums 0.09 dB under at 400 Hz with a band at 2 to 6.3 kHz; bands 60 dB and more
    // under the voice's loudest, below its fundamental, still move by up to 0.2 dB either way.)
    const auto sampleRate = 48000.0;
    const auto drums = test::drums::makeDrumLoop (sampleRate, 8.0).signal;
    const auto voice = makeVoice (sampleRate, -22.0).signal;
    auto lowest = 0.0;

    for (const auto* signal : { &drums, &voice })
    {
        const auto order = orderFor (signal->size());
        auto padded = *signal;
        padded.resize (static_cast<size_t> (1) << order, 0.0f);
        const auto x = test::spectrumOf (padded.data(), order);
        const auto binHz = sampleRate / static_cast<double> (1 << order);
        std::vector<double> centres, powers;

        for (const auto centre : thirdsUpTo (20000.0, 25.0))
        {
            double p = 0.0;

            for (auto bin = static_cast<size_t> (std::ceil (centre * std::exp2 (-1.0 / 6.0) / binHz));
                 bin < std::min (x.size(), static_cast<size_t> (centre * std::exp2 (1.0 / 6.0) / binHz)); ++bin)
                p += std::norm (x[bin]);

            centres.push_back (centre);
            powers.push_back (p);
        }

        const auto loudest = *std::max_element (powers.begin(), powers.end());

        for (const auto& params : { settings (0.5f, 4000.0f, 16000.0f), settings (1.0f, 4000.0f, 16000.0f), settings (1.0f, 2000.0f, 6300.0f),
                                    settings (1.0f, 10000.0f) })
        {
            auto out = run (*signal, params, sampleRate);
            out.resize (padded.size(), 0.0f);
            const auto y = test::spectrumOf (out.data(), order);

            for (size_t c = 0; c < centres.size(); ++c)
            {
                if (powers[c] < 1.0e-4 * loudest)
                    continue;

                double p = 0.0;

                for (auto bin = static_cast<size_t> (std::ceil (centres[c] * std::exp2 (-1.0 / 6.0) / binHz));
                     bin < std::min (y.size(), static_cast<size_t> (centres[c] * std::exp2 (1.0 / 6.0) / binHz)); ++bin)
                    p += std::norm (y[bin]);

                lowest = std::min (lowest, powerToDb (p / powers[c]));
            }
        }
    }

    NOTE ("drums and voice: the long-term output at most " << -lowest << " dB under the input in a third octave");
    CHECK_GREATER (lowest, -0.05);
}

//==============================================================================
// C4, C5: transients keep their peaks; what is added loses its spikes.

CREME_TEST (crushKeepsDrumPeaksAndLiftsTheTails)
{
    // The drum loop, range 4 to 16 kHz: the peak level in the range rises over the dry signal by much less than the
    // plain lift's (about the whole lift), while the rest of each hit, its decay, gets at least 75 % of the plain
    // lift in dB.
    //   20 %  as it always was (the low settings did not change): peaks at most 1 dB. Measured: 0.39 dB of 1.94, 74 %
    //         (73 % is allowed here: the decays get a fraction of a dB either way)
    //   50 %  the crush at full depth on 8.6 dB of lift (5.5 dB before the top of the knob was made stronger, when the
    //         peaks rose 1.2 dB): at most 2.75 dB. Measured: 2.25 dB of 7.7, 80 %
    //   100%  18 dB of lift, and the crush gives part of it back to the spikes (15 % of its reduction, eased in from
    //         40 %): the range sounds brighter, not only denser. Peaks rise 5 to 8 dB (a plain shelf: about 16 dB;
    //         3.1 dB with 11 dB of lift before). Measured: 7.6 dB of 16.1, 87 %
    struct Case { float amount; double most, least, plainOver, decayShare; };

    for (const auto& c : { Case { 0.2f, 1.0, -1.0, 1.5, 0.73 }, Case { 0.5f, 2.75, -1.0, 6.0, 0.75 }, Case { 1.0f, 8.0, 5.0, 14.0, 0.75 } })
    {
        const auto r = drumNumbers (48000.0, c.amount, 4000.0f, 16000.0f);
        NOTE ("drum loop at " << 100.0 * c.amount << " %: peaks rise " << r.peakRise << " dB (" << r.peakRisePlain << " dB without the crush); decays get "
                              << r.decayLift << " dB of " << r.decayPlain << " dB (" << 100.0 * r.decayLift / r.decayPlain << " %)");
        CHECK_LESS (r.peakRise, c.most);
        CHECK_GREATER (r.peakRise, c.least);
        CHECK_GREATER (r.peakRisePlain, c.plainOver);
        CHECK_GREATER (r.decayLift, c.decayShare * r.decayPlain);
    }
}

CREME_TEST (crushGivesTheTopOfTheKnobItsWeight)
{
    // The user's complaint this pins: "Creme at 100 % sounds weak". The energy the engine adds in the range of the drum
    // loop (range 4 to 16 kHz, Smooth off), with the crush: at 100 % at least 10 dB (5.6 dB before: 11 dB of lift,
    // fully crushed), at 50 % at least 3.5 dB (2.3 dB before), at 20 % what it always was (0.8 dB). Measured: 11.1,
    // 4.1 and 0.83 dB. (On a dense mix of drums, bass, guitar, pad and a dark bed: +13.3, +5.8 and +1.35 dB.)
    const auto sampleRate = 48000.0;
    const auto loop = test::drums::makeDrumLoop (sampleRate, 8.0);
    const auto from = static_cast<size_t> (2.0 * sampleRate);
    const auto dry = bandPassed (loop.signal, sampleRate, 4000.0, 16000.0);
    const auto dryEnergy = energy (dry, from, dry.size());
    double added[3] = {};
    int i = 0;

    for (const auto amount : { 0.2f, 0.5f, 1.0f })
    {
        const auto wet = bandPassed (run (loop.signal, settings (amount, 4000.0f, 16000.0f), sampleRate), sampleRate, 4000.0, 16000.0);
        added[i++] = powerToDb (energy (wet, from, wet.size()) / dryEnergy);
    }

    NOTE ("energy in 4 to 16 kHz over the dry loop's: " << added[0] << " dB at 20 %, " << added[1] << " dB at 50 %, " << added[2] << " dB at 100 %");
    CHECK_NEAR (added[0], 0.83, 0.2);
    CHECK_GREATER (added[1], 3.5);
    CHECK_GREATER (added[2], 10.0);
}

CREME_TEST (crushTakesTheSpikesOutOfWhatIsAdded)
{
    // The crest factor of what is added in the range: on the drum loop under 24 dB (30.0 dB with the leveller and
    // the density this replaces, 23.6 dB with the plain lift); on the voice under 18 dB (18.6 dB before). Measured:
    // 21.0 and 17.4 dB. (A drop of 6 dB on the voice is out of reach for a limiter that does not distort: its
    // vowel's top is a train of glottal pulses with a crest of 12 dB of its own, which no release in the tens of
    // milliseconds touches, and which a faster one would turn into distortion.)
    const auto drums = drumNumbers (48000.0, 0.5f, 4000.0f, 16000.0f);
    const auto voice = voiceNumbers (48000.0, 0.5f, 4000.0f, 16000.0f);
    NOTE ("crest of what is added: drums " << drums.crest << " dB (plain lift " << drums.crestPlain << "), voice " << voice.crest
                                           << " dB (plain lift " << voice.crestPlain << ")");
    CHECK_LESS (drums.crest, 24.0);
    CHECK_LESS (drums.crest, drums.crestPlain - 1.0);
    CHECK_LESS (voice.crest, 18.0);
    CHECK_LESS (voice.crest, voice.crestPlain - 3.0);
}

//==============================================================================
// C6: pink calibration.

CREME_TEST (crushGivesPinkTheNominalCurve)
{
    // Pink noise at -20 dBFS: the long-term lift in every third octave from 1 kHz up is the plain lift's within
    // 0.2 dB (C6 allows 0.7) at 20, 50 and 100 % for ranges 4 to 16 kHz and 10 to 20 kHz: the crush takes next to
    // nothing off steady noise, and its makeup gives that back.
    double worst = 0.0;

    for (const auto amount : { 0.2f, 0.5f, 1.0f })
    {
        for (const auto& range : { std::pair<float, float> { 4000.0f, 16000.0f }, { 10000.0f, 20000.0f } })
        {
            const auto params = settings (amount, range.first, range.second);
            const auto thirds = thirdsUpTo (std::min (20000.0, 0.45 * 48000.0));
            const auto with = test::pinkResponseDb (params, 48000.0, thirds, -20.0);
            const auto order = test::probeOrder (48000.0);
            const auto input = test::periodicNoise (order, 48000.0, 17, -20.0, test::tilted (0.0));
            std::vector<float> three;

            for (int pass = 0; pass < 3; ++pass)
                three.insert (three.end(), input.begin(), input.end());

            const auto plain = run (three, params, 48000.0, false, 2);
            const auto x = test::spectrumOf (input.data(), order);
            const auto y = test::spectrumOf (plain.data() + 2 * input.size(), order);
            const auto binHz = 48000.0 / static_cast<double> (1 << order);

            for (size_t i = 0; i < thirds.size(); ++i)
            {
                double px = 0.0, py = 0.0;

                for (auto bin = static_cast<size_t> (std::ceil (thirds[i] * std::exp2 (-1.0 / 24.0) / binHz));
                     bin <= static_cast<size_t> (thirds[i] * std::exp2 (1.0 / 24.0) / binHz); ++bin)
                {
                    px += std::norm (x[bin]);
                    py += std::norm (y[bin]);
                }

                worst = std::max (worst, std::abs (with[i] - powerToDb (py / px)));
            }
        }
    }

    NOTE ("pink: at most " << worst << " dB from the plain lift's curve");
    CHECK_LESS (worst, 0.2);
}

//==============================================================================
// C7: the playback level makes no difference.

CREME_TEST (crushIsLevelIndependent)
{
    // The drum loop's and the voice's numbers move by less than 0.5 dB (C7) over -20 to +18 dB of input level, and
    // so does a pink balance's curve: every quantity in the crush is a ratio of levels of the band. Measured: under
    // 0.05 dB.
    const auto drums0 = drumNumbers (48000.0, 0.5f, 4000.0f, 16000.0f);
    const auto voice0 = voiceNumbers (48000.0, 0.5f, 4000.0f, 16000.0f);
    double worst = 0.0;

    for (const auto level : { -20.0, 18.0 })
    {
        const auto d = drumNumbers (48000.0, 0.5f, 4000.0f, 16000.0f, level);
        const auto v = voiceNumbers (48000.0, 0.5f, 4000.0f, 16000.0f, std::min (level, 12.0));
        worst = std::max ({ worst, std::abs (d.peakRise - drums0.peakRise), std::abs (d.decayLift - drums0.decayLift), std::abs (d.crest - drums0.crest),
                            std::abs (v.sibilants - voice0.sibilants), std::abs (v.breathLift - voice0.breathLift), std::abs (v.crest - voice0.crest) });
    }

    const std::vector<double> frequencies { 5000.0, 8000.0, 12500.0 };
    const auto quiet = test::pinkResponseDb (settings (1.0f, 4000.0f, 16000.0f), 48000.0, frequencies, -40.0);
    const auto loud = test::pinkResponseDb (settings (1.0f, 4000.0f, 16000.0f), 48000.0, frequencies, 0.0);

    for (size_t i = 0; i < frequencies.size(); ++i)
        worst = std::max (worst, std::abs (loud[i] - quiet[i]));

    NOTE ("over -20 to +18 dB of level the numbers move by at most " << worst << " dB");
    CHECK_LESS (worst, 0.5);
}

//==============================================================================
// C8: no aliases.

/** The power on each line of a periodic signal's spectrum, measured over 2^order samples with a Kaiser window
    (beta 20): lines every `lineHz` from 0 to Nyquist, the power within 4 bins of each, scaled so that a full-scale
    sine reads 1. */
std::vector<double> linePowers (const float* samples, int order, double sampleRate, double lineHz)
{
    using Complex = juce::dsp::Complex<float>;
    const auto size = static_cast<size_t> (1) << order;
    std::vector<Complex> time (size), spectrum (size);
    const auto beta = 20.0, norm = besselI0 (beta);
    double windowSquares = 0.0;

    for (size_t i = 0; i < size; ++i)
    {
        const auto r = 2.0 * (static_cast<double> (i) + 0.5) / static_cast<double> (size) - 1.0;
        const auto window = besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / norm;
        time[i] = { static_cast<float> (window * static_cast<double> (samples[i])), 0.0f };
        windowSquares += window * window;
    }

    juce::dsp::FFT (order).perform (time.data(), spectrum.data(), false);
    const auto binHz = sampleRate / static_cast<double> (size);
    const auto fullScale = static_cast<double> (size) * windowSquares / 4.0;
    std::vector<double> out;

    for (double f = 0.0; f < 0.5 * sampleRate - 5.0 * binHz; f += lineHz)
    {
        const auto centre = static_cast<int> (std::lround (f / binHz));
        double p = 0.0;

        for (auto bin = std::max (centre - 4, 0); bin <= centre + 4; ++bin)
            p += std::norm (std::complex<double> (spectrum[static_cast<size_t> (bin)].real(), spectrum[static_cast<size_t> (bin)].imag()));

        out.push_back (p / fullScale);
    }

    return out;
}

CREME_TEST (crushMakesNoAliases)
{
    // At 44.1 kHz, Creme 100 %, range 4 to 20 kHz (the open top: the lift reaches Nyquist). Two periodic signals whose
    // period is not a whole number of samples: a 12 kHz sine at -6 dBFS gated on and off at 40 Hz, and a train of
    // snare-like bursts (noise from 800 Hz to 12 kHz, 30 ms decay, four a second). Everything the engine does to
    // them, the crush's gain movement included, lies on the harmonics of the repetition rate; whatever folds back
    // from above Nyquist lies exactly half-way between them. That is under -80 dB against the signal in the range
    // (C8), and under -90 dBFS below the range. Measured: -97 and -83 dB in the range, -142 and -118 dBFS below.
    // (Working out the gain with a threshold that stepped at the control rate, or with an instant attack, gave -38
    // to -61 dB here.) Steady sines are pinned by creamSheenMakesNoAliases.
    const auto sampleRate = 44100.0;
    const auto order = 19;
    const auto size = static_cast<size_t> (1) << order;
    const auto params = settings (1.0f, 4000.0f, 20000.0f);

    // The off-grid lines against the signal in the range, and below the range in dBFS.
    const auto offGrid = [&] (const std::vector<float>& signal, double repetitionHz)
    {
        const auto lines = linePowers (signal.data() + signal.size() - size, order, sampleRate, 0.5 * repetitionHz);
        double legitimate = 0.0, aliasInRange = 0.0, aliasBelow = 0.0;

        for (size_t q = 1; q < lines.size(); ++q)
        {
            const auto f = 0.5 * repetitionHz * static_cast<double> (q);

            if (f > 20000.0)        // above the range: what folds back lands next to Nyquist first
                break;

            if (q % 2 == 0)
                legitimate += f >= 4000.0 ? lines[q] : 0.0;
            else if (f >= 4000.0)
                aliasInRange += lines[q];
            else if (f >= 20.0)
                aliasBelow += lines[q];
        }

        return std::pair<double, double> { powerToDb (aliasInRange / legitimate), powerToDb (aliasBelow) };
    };

    const auto measure = [&] (const std::vector<float>& input, double repetitionHz, const char* name, double inRangeLimit, double belowLimitDbfs)
    {
        const auto in = offGrid (input, repetitionHz);
        const auto out = offGrid (run (input, params, sampleRate), repetitionHz);
        NOTE (name << ": aliases " << out.first << " dB against the signal in the range, " << out.second << " dBFS below it (the input itself: "
                   << in.first << " dB, " << in.second << " dBFS)");
        CHECK_LESS (in.first, -120.0);      // the method: the input has nothing off the grid
        CHECK_LESS (out.first, inRangeLimit);
        CHECK_LESS (out.second, belowLimitDbfs);
    };

    // (a) The gated tone, band-limited: its Fourier series from 1 to 20 kHz, evaluated at every sample.
    {
        const auto length = size + static_cast<size_t> (3.0 * sampleRate);
        std::vector<double> x (length, 0.0);
        const auto amplitude = test::dbToGain (-6.0);

        // sin (2 pi 12 kHz t) x (a square wave at 40 Hz, on for the first half): 1/2 + sum over odd k of
        // (2 / (pi k)) sin (2 pi 40 k t); the product's lines at 12 kHz +- 40 k
        const auto addLine = [&] (double f, double a, double phase)
        {
            if (f <= 0.0 || f > 20000.0)
                return;

            const auto step = std::polar (1.0, 2.0 * test::pi * f / sampleRate);
            auto z = std::polar (a, phase);

            for (size_t i = 0; i < length; ++i)
            {
                x[i] += z.imag();
                z *= step;

                if ((i & 4095) == 4095)
                    z = std::polar (a, phase + 2.0 * test::pi * f * static_cast<double> (i + 1) / sampleRate);
            }
        };

        addLine (12000.0, 0.5 * amplitude, 0.0);

        for (int k = 1; 12000.0 - 40.0 * k > 1000.0; k += 2)
        {
            // sin (A) sin (B) = (cos (A - B) - cos (A + B)) / 2, with sin written as a phase of -pi/2 from cos
            const auto a = amplitude * 2.0 / (test::pi * k) * 0.5;
            addLine (12000.0 - 40.0 * k, a, 0.5 * test::pi);
            addLine (12000.0 + 40.0 * k, a, -0.5 * test::pi);
        }

        measure (std::vector<float> (x.begin(), x.end()), 40.0, "gated 12 kHz", -80.0, -90.0);
    }

    // (b) The burst train: built at twice the rate with a period of 22051 samples there (so 11025.5 at 44.1 kHz:
    //     every other burst falls between two samples), low-passed at 20.5 kHz (Kaiser-windowed sinc, 1023 taps, more
    //     than 110 dB down from 20.9 kHz), and every other sample kept.
    {
        const auto fineRate = 2.0 * sampleRate;
        const size_t period = 22051;
        const auto length = size + static_cast<size_t> (3.0 * sampleRate);
        auto state = 3u * 2654435761u + 12345u;
        std::vector<double> burst (period, 0.0);

        for (size_t i = 0; i < period; ++i)
        {
            auto sum = 0.0;

            for (int k = 0; k < 4; ++k)
            {
                state = state * 1664525u + 1013904223u;
                sum += static_cast<double> (state >> 8) / 16777216.0 - 0.5;
            }

            const auto t = static_cast<double> (i) / fineRate;
            burst[i] = sum * std::min (1.0, t / 0.0003) * std::exp (-t / 0.03);
        }

        std::vector<float> asFloat (burst.begin(), burst.end());
        asFloat = test::voice::butterworth2 (test::voice::butterworth2 (asFloat, fineRate, 800.0, true), fineRate, 12000.0, false);

        const int taps = 1023, half = taps / 2;
        std::vector<double> fir (static_cast<size_t> (taps));
        const auto cutoff = 20500.0 / fineRate;
        const auto beta = 11.0, kaiserNorm = besselI0 (beta);

        for (int i = 0; i < taps; ++i)
        {
            const auto m = static_cast<double> (i - half);
            const auto sinc = i == half ? 2.0 * cutoff : std::sin (2.0 * test::pi * cutoff * m) / (test::pi * m);
            const auto r = m / half;
            fir[static_cast<size_t> (i)] = sinc * besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / kaiserNorm;
        }

        std::vector<float> train (length);
        auto peak = 0.0;

        for (size_t n = 0; n < length; ++n)
        {
            auto sum = 0.0;

            for (int i = 0; i < taps; ++i)
            {
                const auto at = (2 * n + period * 64 - static_cast<size_t> (i - half + half) + static_cast<size_t> (half)) % period;
                sum += fir[static_cast<size_t> (i)] * static_cast<double> (asFloat[at]);
            }

            train[n] = static_cast<float> (sum);
            peak = std::max (peak, std::abs (sum));
        }

        for (auto& v : train)
            v = static_cast<float> (0.5 * static_cast<double> (v) / peak);

        measure (train, sampleRate / 11025.5, "snare-like bursts", -80.0, -90.0);
    }
}

//==============================================================================
// C9: a steady tone is not distorted.

CREME_TEST (crushLeavesASteadyToneAlone)
{
    // An 8 kHz sine at -12 dBFS, Creme 100 %, range 4 to 16 kHz: apart from the tone and the sheen's deliberate
    // second harmonic (16 kHz, about 66 dB under the tone), nothing the engine adds reaches -60 dB against the tone
    // (C9): its analytic envelope is flat, so the crush never moves. Measured: the sheen's harmonic -66 dB, the
    // next largest product under -140 dB.
    const auto sampleRate = 48000.0;
    const auto order = 16;
    const auto settle = static_cast<int> (0.5 * sampleRate);
    const auto input = test::sine (8000.0, test::dbToGain (-12.0), sampleRate, settle + (1 << order));
    const auto out = run (input, settings (1.0f, 4000.0f, 16000.0f), sampleRate);
    const auto spectrum = kaiserSpectrumDb (out.data() + settle, order);
    const auto tone = peakNear (spectrum, sampleRate, 8000.0, 5.0);
    const auto second = peakNear (spectrum, sampleRate, 16000.0, 5.0) - tone;
    const auto other = loudestBetween (spectrum, sampleRate, 20.0, 0.5 * sampleRate, { 8000.0, 16000.0 }, 30.0) - tone;
    NOTE ("8 kHz at -12 dBFS: the sheen's second harmonic " << second << " dB, anything else " << other << " dB against the tone");
    CHECK_LESS (second, -55.0);
    CHECK_LESS (other, -60.0);
}

//==============================================================================
// C10: a voice: the "s" sounds rounded, the breath lifted.

CREME_TEST (crushRoundsSibilantsAndLiftsTheBreath)
{
    // The synthetic voice at Creme 50 %, range 4 to 16 kHz, Smooth off: the energy added during its hard "s" sounds
    // is at least 9 dB under the plain lift's (the density this replaces took 5 dB off; C10 asks 4 dB more), while
    // its breath between phrases gets the plain lift (within 0.05 dB). Measured: 9.6 dB under; the breath 5.00 dB of
    // 5.01 dB.
    const auto r = voiceNumbers (48000.0, 0.5f, 4000.0f, 16000.0f);
    NOTE ("voice: \"s\" sounds get " << r.sibilants << " dB of the plain lift's added energy; the breath " << r.breathLift
                                     << " dB (plain lift " << r.breathPlain << " dB)");
    CHECK_LESS (r.sibilants, -9.0);
    CHECK_GREATER (r.breathLift, r.breathPlain - 0.05);
}

//==============================================================================
// C11: sample rates.

CREME_TEST (crushIsTheSameAtEverySampleRate)
{
    // The drum loop's and the voice's numbers at 44.1, 48, 96 and 192 kHz agree within 0.5 dB.
    const auto drums48 = drumNumbers (48000.0, 0.5f, 4000.0f, 16000.0f);
    const auto voice48 = voiceNumbers (48000.0, 0.5f, 4000.0f, 16000.0f);
    double worst = 0.0;

    for (const auto sampleRate : { 44100.0, 96000.0, 192000.0 })
    {
        const auto d = drumNumbers (sampleRate, 0.5f, 4000.0f, 16000.0f);
        const auto v = voiceNumbers (sampleRate, 0.5f, 4000.0f, 16000.0f);
        NOTE (sampleRate << " Hz: peaks " << d.peakRise << " dB, decays " << d.decayLift << " dB, crest " << d.crest << " dB; \"s\" "
                         << v.sibilants << " dB, breath " << v.breathLift << " dB");
        worst = std::max ({ worst, std::abs (d.peakRise - drums48.peakRise), std::abs (d.decayLift - drums48.decayLift),
                            std::abs (v.sibilants - voice48.sibilants), std::abs (v.breathLift - voice48.breathLift) });
    }

    NOTE ("the numbers move by at most " << worst << " dB between sample rates");
    CHECK_LESS (worst, 0.5);
}

//==============================================================================
// No pumping, no roughness.

CREME_TEST (creamIsSteadyOnSteadyNoise)
{
    // Steady pink noise: what the crush does to each third octave of what is added, in 20 ms
    // windows, varies by less than 0.2 dB (standard deviation): no pumping on steady material.
    const auto sampleRate = 48000.0;
    const auto order = 16;
    const auto period = test::periodicNoise (order, sampleRate, 29, -20.0, test::tilted (0.0));
    std::vector<float> input;

    for (int pass = 0; pass < 4; ++pass)
        input.insert (input.end(), period.begin(), period.end());

    double worst = 0.0;

    for (const auto low : { 10000.0f, 3000.0f })
    {
        const auto withStage = addedBy (input, settings (1.0f, low), sampleRate, true);
        const auto before = addedBy (input, settings (1.0f, low), sampleRate, false);   // the plain lift
        const auto window = static_cast<size_t> (0.02 * sampleRate);

        for (const auto centre : thirdsUpTo (16000.0, 2000.0))
        {
            if (centre < 1.1 * low)
                continue;

            const auto a = bandPassed (withStage, sampleRate, centre * std::exp2 (-1.0 / 6.0), centre * std::exp2 (1.0 / 6.0));
            const auto b = bandPassed (before, sampleRate, centre * std::exp2 (-1.0 / 6.0), centre * std::exp2 (1.0 / 6.0));
            std::vector<double> ratios;

            for (auto from = static_cast<size_t> (1.5 * sampleRate); from + window <= input.size() - window; from += window)
                ratios.push_back (powerToDb (energy (a, from, from + window) / energy (b, from, from + window)));

            double mean = 0.0, square = 0.0;

            for (const auto r : ratios)
                mean += r / static_cast<double> (ratios.size());

            for (const auto r : ratios)
                square += (r - mean) * (r - mean) / static_cast<double> (ratios.size());

            NOTE ("low edge " << low << " Hz, third octave at " << centre << " Hz: " << mean << " dB, standard deviation " << std::sqrt (square) << " dB");
            worst = std::max (worst, std::sqrt (square));
        }
    }

    CHECK_LESS (worst, 0.2);
}


CREME_TEST (crushLeavesASteadyToneAloneNextToQuietBursts)
{
    // A steady 6 kHz tone at -12 dBFS and ten bursts a second of noise from 7.5 to 9.5 kHz next to it. Bursts
    // 12 dB under the tone do not rise over the band's recent level by the threshold: the modulation sidebands on
    // the tone (10 to 40 Hz from it) stay under -60 dB relative to it, as without the crush. Bursts as loud as the
    // tone are crushed, and so is everything else that is added while they sound, the tone's lift included: one
    // gain for the band, as on a parallel bus. That is what the technique does (the dry tone is untouched; its
    // lift dips with each burst): measured sidebands -25 dB at 100 % (the leveller this replaces gave -46 dB) and
    // -37 dB at 20 %, pinned here so that it does not grow. Default range and the low edge at 4 kHz (the tone
    // inside it).
    const auto sampleRate = 48000.0;
    const auto order = 17;
    const auto settle = 48000;
    const auto numSamples = settle + (1 << order);
    const auto tone = test::sine (6000.0, test::dbToGain (-12.0) * std::sqrt (2.0), sampleRate, numSamples);   // on a bin
    double quiet = -400.0, loud = -400.0, loudFifth = -400.0;

    for (const auto burstDb : { -24.0, -12.0 })
    {
        const auto hiss = test::periodicNoise (18, sampleRate, 3, burstDb, [] (double f) { return f >= 7500.0 && f <= 9500.0 ? 1.0 : 0.0; });
        auto input = tone;

        for (int i = 0; i < numSamples; ++i)
        {
            // 50 ms on, 50 ms off, with 2 ms raised-cosine edges.
            const auto position = i % 4800;
            const auto gate = position < 96 ? 0.5 - 0.5 * std::cos (test::pi * (position + 0.5) / 96.0)
                            : position < 2400 ? 1.0
                            : position < 2496 ? 0.5 + 0.5 * std::cos (test::pi * (position - 2400 + 0.5) / 96.0) : 0.0;
            input[static_cast<size_t> (i)] += static_cast<float> (gate * static_cast<double> (hiss[static_cast<size_t> (i)]));
        }

        for (const auto low : { 10000.0f, 4000.0f })
        {
            for (const auto amount : { 1.0f, 0.2f })
            {
                if (burstDb < -20.0 && amount < 0.5f)
                    continue;

                double sidebands[2] = { -400.0, -400.0 };

                for (const auto crush : { false, true })
                {
                    const auto out = run (input, settings (amount, low), sampleRate, crush);
                    const auto spectrum = kaiserSpectrumDb (out.data() + settle, order);
                    const auto carrier = peakNear (spectrum, sampleRate, 6000.0, 1.0);

                    for (const auto k : { -4, -3, -2, -1, 1, 2, 3, 4 })
                        sidebands[crush ? 1 : 0] = std::max (sidebands[crush ? 1 : 0], peakNear (spectrum, sampleRate, 6000.0 + 10.0 * k, 1.0) - carrier);
                }

                NOTE ("bursts at " << burstDb << " dBFS, low edge " << low << " Hz, creme " << amount << ": sidebands " << sidebands[1]
                                   << " dB re the tone (without the crush " << sidebands[0] << ")");

                if (burstDb < -20.0)
                    quiet = std::max (quiet, sidebands[1]);
                else if (amount > 0.5f)
                    loud = std::max (loud, sidebands[1]);
                else
                    loudFifth = std::max (loudFifth, sidebands[1]);
            }
        }
    }

    CHECK_LESS (quiet, -60.0);
    CHECK_LESS (loud, -20.0);
    CHECK_LESS (loudFifth, -32.0);
}

//==============================================================================
// The sheen: its level, a texture not a boost, clean.

CREME_TEST (creamSheenLevel)
{
    // A 3 kHz sine at -12 dBFS, range 6 to 20 kHz: at 100 % its second harmonic is 24 to 32 dB
    // under it (new air on a dull source: the sheen grows with the top of the knob, 2.5 times its scale at 100 %,
    // and the lift it goes through is 7 dB bigger; it was 40 to 52 dB under, measured -42.5), its third at least 6 dB
    // under the second; at 20 % the second is 60 dB under or more, as it always was (measured -71.6). The ratio moves
    // by less than 2 dB over +/- 20 dB of level. (A steady tone: the crush leaves it, and its harmonic, alone.)
    // Measured: -28.4 dB at 100 %.
    const auto full = harmonics (48000.0, -12.0, 1.0f);
    const auto fifth = harmonics (48000.0, -12.0, 0.2f);
    NOTE ("second and third harmonic: " << full.first << " and " << full.second << " dB at 100 %, " << fifth.first << " dB at 20 %");
    CHECK_LESS (full.first, -24.0);
    CHECK_GREATER (full.first, -32.0);
    CHECK_LESS (full.second, full.first - 6.0);
    CHECK_LESS (fifth.first, -60.0);
    // ... and at 20 % exactly what it was before the top of the knob was made stronger (the low settings did not
    // change: -71.63 dB then and now; a sheen that grew from 15 % instead of 20 % read -69.3 and passed every other test)
    CHECK_NEAR (fifth.first, -71.63, 0.25);

    auto lowest = 0.0, highest = -400.0;

    for (const auto level : { -32.0, -12.0, 8.0 })
    {
        const auto h = harmonics (48000.0, level, 1.0f).first;
        lowest = std::min (lowest, h);
        highest = std::max (highest, h);
    }

    NOTE ("second harmonic from -32 to +8 dBFS: " << lowest << " to " << highest << " dB");
    CHECK_LESS (highest - lowest, 2.0);

    // The sheen fades out only near its floor (-100 dBFS): at -72 dBFS its harmonic is no weaker
    // against the tone.
    const auto quiet = harmonics (48000.0, -72.0, 1.0f).first;
    NOTE ("second harmonic at -72 dBFS: " << quiet << " dB");
    CHECK_GREATER (quiet, full.first - 3.0);
}


CREME_TEST (creamSheenIsATextureNotABoost)
{
    // On pink noise the crush and the sheen leave the level in the range where the plain lift has it (within
    // 0.5 dB in every third octave from 6.3 to 20 kHz), and what is not the curve there (the sheen and the crush's
    // motion: what does not follow the input) is more than 20 dB under the output.
    const auto sampleRate = 48000.0;
    const auto order = 16;
    const auto period = test::periodicNoise (order, sampleRate, 47, -20.0, test::tilted (0.0));
    std::vector<float> input;

    for (int pass = 0; pass < 3; ++pass)
        input.insert (input.end(), period.begin(), period.end());

    const auto params = settings (1.0f, 6000.0f);
    const auto withStage = run (input, params, sampleRate, true);
    const auto before = run (input, params, sampleRate, false);
    const auto last = input.size() - period.size();
    const auto x = test::spectrumOf (period.data(), order);
    const auto yWith = test::spectrumOf (withStage.data() + last, order);
    const auto yBefore = test::spectrumOf (before.data() + last, order);
    const auto binHz = sampleRate / static_cast<double> (1 << order);
    double worstLevel = 0.0, worstResidue = -400.0;

    for (const auto centre : thirdsUpTo (20000.0, 6300.0))
    {
        const auto first = static_cast<size_t> (centre * std::exp2 (-1.0 / 6.0) / binHz);
        const auto end = std::min (static_cast<size_t> (centre * std::exp2 (1.0 / 6.0) / binHz), yWith.size());
        double powerWith = 0.0, powerBefore = 0.0, residue = 0.0;

        // the curve fitted per twelfth of an octave, and what it leaves
        for (auto bin = first; bin < end;)
        {
            const auto stop = std::min (end, std::max (bin + 1, static_cast<size_t> (static_cast<double> (bin) * std::exp2 (1.0 / 12.0))));
            std::complex<double> cross;
            double power = 0.0;

            for (auto b = bin; b < stop; ++b)
            {
                cross += yWith[b] * std::conj (x[b]);
                power += std::norm (x[b]);
            }

            const auto h = power > 0.0 ? cross / power : std::complex<double>();

            for (auto b = bin; b < stop; ++b)
            {
                residue += std::norm (yWith[b] - h * x[b]);
                powerWith += std::norm (yWith[b]);
                powerBefore += std::norm (yBefore[b]);
            }

            bin = stop;
        }

        worstLevel = std::max (worstLevel, std::abs (powerToDb (powerWith / powerBefore)));
        worstResidue = std::max (worstResidue, powerToDb (residue / powerWith));
    }

    NOTE ("pink, range 6 to 20 kHz: the level in the range moves by at most " << worstLevel << " dB from the plain lift's; what is not the curve is "
                                                                                  << worstResidue << " dB under the output");
    CHECK_LESS (worstLevel, 0.5);
    CHECK_LESS (worstResidue, -20.0);
}


CREME_TEST (creamSheenMakesNoAliases)
{
    // Full-scale sines from 1 to 10 kHz at 44.1 kHz, low edges 2, 6, 10 and 16 kHz: apart from
    // the tone and its second and third harmonics (and 60 Hz around them), nothing in the output
    // reaches -90 dBFS. Also from sines above the source band's corner (11 to 16 kHz), whose
    // second harmonics are over Nyquist: they stay at the doubled rate and are filtered out
    // there (at the sample rate itself they would fold back into the range).
    const auto sampleRate = 44100.0;
    const auto order = 15;
    const auto settle = static_cast<int> (0.25 * sampleRate);
    auto worst = -400.0;
    std::string where;

    for (const auto f0 : { 1000.0, 2000.0, 3000.0, 4500.0, 6000.0, 7400.0, 8500.0, 10000.0, 11000.0, 13000.0, 16000.0 })
    {
        const auto input = test::sine (f0, 1.0, sampleRate, settle + (1 << order));

        for (const auto low : { 6000.0f, 10000.0f, 16000.0f, 2000.0f })
        {
            const auto out = run (input, settings (1.0f, low), sampleRate);
            const auto spectrum = kaiserSpectrumDb (out.data() + settle, order);
            const auto other = loudestBetween (spectrum, sampleRate, 20.0, 0.5 * sampleRate, { f0, 2.0 * f0, 3.0 * f0 }, 60.0);

            if (other > worst)
            {
                worst = other;
                std::ostringstream s;
                s << f0 << " Hz, low edge " << low << " Hz";
                where = s.str();
            }
        }
    }

    NOTE ("loudest product that is not the tone or its 2nd or 3rd harmonic: " << worst << " dBFS (" << where << ")");
    CHECK_LESS (worst, -90.0);
}


CREME_TEST (creamSheenMakesNothingBelowTheRange)
{
    // Two tones, 3.0 and 3.5 kHz at -12 dBFS each, range 6 to 20 kHz: what the sheen and the crush make below the
    // range (more than 30 Hz from the tones) is more than 80 dB under the tones: no difference tones, no
    // intermodulation (two steady tones beat, but not far enough over their own level for the crush to move).
    // Also with the tones far apart in the source octave (2.9 and 5.7 kHz), where a difference tone (2.8 kHz)
    // would be close enough to the range for the lift to pass some of it. Without the crush, the same.
    for (const auto& tones : { std::pair<double, double> { 3000.0, 3500.0 }, { 2900.0, 5700.0 } })
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto settle = static_cast<int> (0.5 * sampleRate);
        const auto order = orderFor (static_cast<size_t> (1.2 * sampleRate));
        const auto a = test::sine (tones.first, test::dbToGain (-12.0) * std::sqrt (2.0), sampleRate, settle + (1 << order));
        const auto b = test::sine (tones.second, test::dbToGain (-12.0) * std::sqrt (2.0), sampleRate, settle + (1 << order));
        std::vector<float> input (a.size());

        for (size_t i = 0; i < input.size(); ++i)
            input[i] = a[i] + b[i];

        for (const auto crush : { true, false })
        {
            const auto out = run (input, settings (1.0f, 6000.0f), sampleRate, crush);
            const auto spectrum = kaiserSpectrumDb (out.data() + settle, order);
            const auto tone = peakNear (spectrum, sampleRate, tones.first, 3.0);
            const auto below = loudestBetween (spectrum, sampleRate, 20.0, 0.7 * 6000.0, { tones.first, tones.second }, 30.0) - tone;
            const auto inRange = loudestBetween (spectrum, sampleRate, 6000.0, 20000.0) - tone;

            NOTE (tones.first << " and " << tones.second << " Hz at " << sampleRate << " Hz" << (crush ? "" : " (no crush)") << ": the loudest product "
                              << inRange << " dB re a tone in the range, " << below << " dB below it");
            CHECK_LESS (below, -80.0);
        }
    }
}


//==============================================================================
// C11: stereo, stability, real-time shape, robustness.

CREME_TEST (creamTreatsEqualChannelsAsMono)
{
    // The same voice on both channels gives, bit for bit, what a mono engine gives; and the crush and Smooth are
    // linked: what is on the left changes what the right gets (C11).
    const auto sampleRate = 48000.0;
    auto voice = makeVoice (sampleRate, -22.0).signal;
    voice.resize (static_cast<size_t> (2.5 * sampleRate));

    for (const auto smooth : { false, true })
    {
        const auto params = settings (1.0f, 6000.0f, 20000.0f, smooth);
        creme::Engine mono, stereo;
        mono.prepare (sampleRate, 512, 1);
        stereo.prepare (sampleRate, 512, 2);
        auto monoBuffer = test::toBuffer (voice, 1);
        auto stereoBuffer = test::toBuffer (voice, 2);
        test::processInBlocks (mono, monoBuffer, params, 512);
        test::processInBlocks (stereo, stereoBuffer, params, 512);

        CHECK (juce::exactlyEqual (test::largestDifference (stereoBuffer, 0, monoBuffer, 0), 0.0));
        CHECK (juce::exactlyEqual (test::largestDifference (stereoBuffer, 1, monoBuffer, 0), 0.0));
    }

    // Linked: bright noise on the left, the voice on the right. The right channel comes out
    // differently from the voice alone in a mono engine, and only by a gain on what is added.
    const auto bright = noise (static_cast<int> (voice.size()), 0.3, 5);
    auto both = test::toStereo (bright, voice);
    auto alone = test::toBuffer (voice, 1);
    creme::Engine stereo, mono;
    stereo.prepare (sampleRate, 512, 2);
    mono.prepare (sampleRate, 512, 1);
    test::processInBlocks (stereo, both, settings (1.0f, 6000.0f), 512);
    test::processInBlocks (mono, alone, settings (1.0f, 6000.0f), 512);
    CHECK_GREATER (test::largestDifference (both, 1, alone, 0, static_cast<int> (sampleRate)), 1.0e-4);
}


CREME_TEST (creamIsStableAtEverySampleRate)
{
    // Noise, a full-scale click and a loud tone at 0.21 x the sample rate, from 8 kHz to
    // 384 kHz, Smooth off and on: finite and bounded, and silence afterwards.
    for (const auto sampleRate : { 8000.0, 11025.0, 16000.0, 22050.0, 32000.0, 44100.0, 88200.0, 176400.0, 384000.0 })
    {
        for (const auto smooth : { false, true })
        {
            const auto n = static_cast<int> (0.5 * sampleRate);
            auto left = test::periodicNoise (orderFor (static_cast<size_t> (n)), sampleRate, 3, -6.0, [] (double) { return 1.0; });
            left.resize (static_cast<size_t> (n));
            std::vector<float> right (static_cast<size_t> (n), 0.0f);
            right[static_cast<size_t> (n / 3)] = 1.0f;
            const auto tone = test::sine (0.21 * sampleRate, 0.9, sampleRate, n - n / 2);
            std::copy (tone.begin(), tone.end(), right.begin() + n / 2);

            const auto params = settings (1.0f, static_cast<float> (std::min (10000.0, 0.3 * sampleRate)), 20000.0f, smooth);
            creme::Engine engine;
            engine.prepare (sampleRate, 512, 2);
            auto buffer = test::toStereo (left, right);
            test::processInBlocks (engine, buffer, params, 512);

            CHECK_MSG (allFinite (buffer), sampleRate << " Hz: not finite");
            // (White noise at -6 dBFS, its peaks near +6 dBFS, with up to 18 dB of lift on the top half: bounded under
            // +28 dBFS. It was +18 with 11 dB of lift.)
            CHECK_MSG (test::peakDb (buffer.getReadPointer (0), n) < 28.0 && test::peakDb (buffer.getReadPointer (1), n) < 28.0,
                       sampleRate << " Hz: peak " << test::peakDb (buffer.getReadPointer (1), n) << " dBFS");

            juce::AudioBuffer<float> silence (2, 512);

            for (int i = 0; i < static_cast<int> (sampleRate / 512.0) + 1; ++i)
            {
                silence.clear();
                engine.setParams (params);
                engine.process (silence);
            }

            CHECK_MSG (test::peakDb (silence.getReadPointer (0), 512) < -120.0, sampleRate << " Hz: does not decay");
        }
    }
}


CREME_TEST (creamNeverAllocatesWhileProcessing)
{
    for (const auto channels : { 1, 2 })
    {
        creme::Engine engine;
        engine.prepare (44100.0, 512, channels);
        engine.setMeteringEnabled (true);
        auto buffer = test::toBuffer (noise (44100, 0.25), channels);
        creme::EngineParams params;

        test::countAllocations (true);
        const auto before = test::allocationsCounted();

        for (int start = 0, block = 0; start + 441 <= buffer.getNumSamples(); start += 441, ++block)
        {
            params.creme = block % 3 == 0 ? 1.0f : 0.2f;
            params.lowHz = block % 2 == 0 ? 2000.0f : 12000.0f;
            params.highHz = block % 5 == 0 ? 9000.0f : 20000.0f;
            params.smooth = (block / 7) % 2 == 0;

            juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), channels, start, 441);
            engine.setParams (params);
            engine.process (view);
        }

        engine.reset();
        const auto counted = test::allocationsCounted() - before;
        test::countAllocations (false);
        CHECK_MSG (counted == 0, counted << " allocations in setParams(), process() and reset() with " << channels << " channel(s)");
    }
}


CREME_TEST (creamFollowsMovingControlsCleanly)
{
    // Pink noise at -20 dBFS while Creme comes up from 0, the low edge goes from 10 kHz to 1 kHz,
    // the top closes to 8 kHz and the low edge goes up to 16 kHz with the top open: in the 60 ms
    // after each move the output differs from the plain lift (given the same moves) by less than
    // -20 dB re the input, in every 10 ms window. The crush does not misread a move as a burst
    // (the band it hears is over what a pink balance leaves in it; when the knob comes up from 0
    // its levels follow the band up at once for 30 ms, a start, not a hit). On a dark track (6 dB
    // per octave darker than pink from 1 kHz up) the range moves do change the band the crush hears:
    // while the range moves its recent level follows the band up quickly, so that the difference
    // stays under -9 dB (measured: -12 dB; about -6 dB if the recent level rises only as it does for a
    // hit). (Smooth's switching is pinned in EngineSmooth.cpp; that the crush keeps working while
    // the controls move, in crushKeepsWorkingWhileTheControlsMove.)
    const auto sampleRate = 48000.0;
    const double moves[] = { 1.0, 2.0, 3.0, 4.0 };

    const auto at = [] (double t)
    {
        return settings (t < 1.0 ? 0.0f : 1.0f, t < 2.0 ? 10000.0f : (t < 4.0 ? 1000.0f : 16000.0f), t >= 3.0 && t < 4.0 ? 8000.0f : 20000.0f);
    };

    for (const auto tilt : { 0.0, -6.0 })
    {
        const auto spectrum = [tilt] (double f)   // pink, and from 1 kHz up `tilt` dB per octave darker
        {
            return test::tilted (0.0) (f) * (f > 1000.0 ? std::pow (f / 1000.0, tilt / (10.0 * std::log10 (2.0))) : 1.0);
        };
        const auto period = test::periodicNoise (16, sampleRate, 61, -20.0, spectrum);
        std::vector<float> input;

        while (input.size() < static_cast<size_t> (5.5 * sampleRate))
            input.insert (input.end(), period.begin(), period.end());

        input.resize (static_cast<size_t> (5.5 * sampleRate));
        std::vector<float> outputs[2];

        for (const auto crush : { false, true })
        {
            creme::Engine engine;
            engine.setCrush (crush);
            engine.prepare (sampleRate, 64, 1);
            auto buffer = test::toBuffer (input, 1);

            for (int start = 0; start < buffer.getNumSamples(); start += 64)
            {
                const auto length = std::min (64, buffer.getNumSamples() - start);
                juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 1, start, length);
                engine.setParams (at (start / sampleRate));
                engine.process (view);
            }

            outputs[crush ? 1 : 0].assign (buffer.getReadPointer (0), buffer.getReadPointer (0) + buffer.getNumSamples());
        }

        const auto window = static_cast<size_t> (0.01 * sampleRate);
        const auto inputPower = energy (input, 0, input.size()) / static_cast<double> (input.size());
        auto worst = -400.0;

        for (const auto move : moves)
        {
            for (auto from = static_cast<size_t> (move * sampleRate); from < static_cast<size_t> ((move + 0.06) * sampleRate); from += window)
            {
                double sum = 0.0;

                for (auto i = from; i < from + window; ++i)
                    sum += (static_cast<double> (outputs[1][i]) - static_cast<double> (outputs[0][i])) * (static_cast<double> (outputs[1][i]) - static_cast<double> (outputs[0][i]));

                worst = std::max (worst, powerToDb (sum / static_cast<double> (window) / inputPower));
            }
        }

        NOTE (tilt << " dB/oct: largest difference from the plain lift within 60 ms of a move: " << worst << " dB re the input");
        // (On the dark track: -6.5 dB now that 100 % lifts 18 dB, not 11: what the crush does differently while the
        // range moves is a part of what is added, and that is 7 dB larger. Measured: -7.5 dB.)
        CHECK_LESS (worst, juce::exactlyEqual (tilt, 0.0) ? -20.0 : -6.5);
    }
}

CREME_TEST (crushKeepsWorkingWhileTheControlsMove)
{
    // The drum loop while the controls are automated, block by block: Creme rising from 20 to 50 % over six seconds,
    // Creme stepping between 30 and 40 % every half second, and the low edge gliding from 4 to 6 kHz. The hits are
    // still crushed: the mean peak rise in the range over the hits from 2.5 s on is at most 1.5 dB while the knob
    // moves (a move of the knob changes nothing the crush hears), and at least 1.5 dB under the plain lift's while
    // the range moves (the band itself changes then, and the crush's recent level follows it up quickly, so part of
    // each hit gets through). Measured: 0.84 and 0.76 dB (3.9 and 3.5 dB without the crush; with every move of the
    // knob restarting the crush's levels, as it once did, nearly as much as without it), 1.36 dB for the range (3.4
    // dB without the crush).
    const auto sampleRate = 48000.0;
    const auto loop = test::drums::makeDrumLoop (sampleRate, 8.0);
    const auto& x = loop.signal;
    const auto blockSize = 512;

    struct Ride { const char* name; std::function<creme::EngineParams (double)> at; };
    const Ride rides[] = {
        { "Creme 20 to 50 %", [] (double t) { return settings (0.2f + 0.3f * static_cast<float> (juce::jlimit (0.0, 1.0, (t - 1.0) / 6.0)), 4000.0f, 16000.0f); } },
        { "Creme 30/40 % steps", [] (double t) { return settings (static_cast<int> (t / 0.5) % 2 == 0 ? 0.3f : 0.4f, 4000.0f, 16000.0f); } },
        { "low edge 4 to 6 kHz", [] (double t) { return settings (0.35f, 4000.0f * static_cast<float> (std::pow (1.5, juce::jlimit (0.0, 1.0, (t - 1.0) / 6.0))), 16000.0f); } },
    };

    const auto ride = [&] (const Ride& r, bool crush)
    {
        creme::Engine engine;
        engine.setCrush (crush);
        engine.prepare (sampleRate, blockSize, 2);
        engine.setParams (r.at (0.0));
        engine.reset();
        auto buffer = test::toBuffer (x, 2);

        for (int start = 0; start < buffer.getNumSamples(); start += blockSize)
        {
            const auto length = std::min (blockSize, buffer.getNumSamples() - start);
            juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, start, length);
            engine.setParams (r.at (start / sampleRate));
            engine.process (view);
        }

        return std::vector<float> (buffer.getReadPointer (0), buffer.getReadPointer (0) + buffer.getNumSamples());
    };

    const auto dry = bandPassed (x, sampleRate, 4000.0, 16000.0);
    const auto peakRise = [&] (const std::vector<float>& out)
    {
        const auto wet = bandPassed (out, sampleRate, 4000.0, 16000.0);
        const auto split = static_cast<size_t> (0.030 * sampleRate);
        double sum = 0.0;
        int hits = 0;

        for (const auto onset : loop.onsets)
        {
            if (onset < static_cast<size_t> (2.5 * sampleRate))
                continue;

            double p = 0.0, q = 0.0;

            for (auto i = onset; i < std::min (onset + split, x.size()); ++i)
            {
                p = std::max (p, std::abs (static_cast<double> (dry[i])));
                q = std::max (q, std::abs (static_cast<double> (wet[i])));
            }

            sum += test::gainToDb (q / p);
            ++hits;
        }

        return sum / hits;
    };

    for (const auto& r : rides)
    {
        const auto with = peakRise (ride (r, true)), plain = peakRise (ride (r, false));
        NOTE (r.name << ": mean peak rise " << with << " dB, plain lift " << plain << " dB");
        CHECK_MSG (with < plain - 1.5, r.name << ": " << with << " dB, plain lift " << plain << " dB");

        if (r.name[0] == 'C')
            CHECK_MSG (with < 1.5, r.name << ": " << with << " dB");
    }
}


CREME_TEST (creamRecoversFromNonFiniteInput)
{
    // A NaN or an infinity from the host clears the crush's state (the health check) like the
    // rest of the engine: after a clean block, it is a fresh engine again (C11).
    for (const auto poison : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
    {
        for (const auto sampleRate : { 48000.0, 96000.0 })
        {
            const auto params = settings (1.0f, 3000.0f, 20000.0f, true);
            creme::Engine engine;
            engine.prepare (sampleRate, 512, 2);

            auto warm = test::toBuffer (noise (4096, 0.3, 2), 2);
            test::processInBlocks (engine, warm, params, 512);

            juce::AudioBuffer<float> buffer (2, 512);
            buffer.clear();
            buffer.setSample (0, 100, poison);
            buffer.setSample (1, 300, -poison);
            engine.setParams (params);
            engine.process (buffer);

            juce::AudioBuffer<float> clean (2, 512);
            clean.clear();
            engine.setParams (params);
            engine.process (clean);

            const auto input = noise (static_cast<int> (2.0 * sampleRate), 0.25, 7);
            auto recovered = test::toBuffer (input, 2);
            test::processInBlocks (engine, recovered, params, 512);
            CHECK (allFinite (recovered));

            creme::Engine fresh;
            fresh.prepare (sampleRate, 512, 2);
            auto expected = test::toBuffer (input, 2);
            test::processInBlocks (fresh, expected, params, 512);

            // Once the slow parts have settled (the band's own level and the crush's long-term level are one-second averages).
            const auto from = static_cast<int> (1.5 * sampleRate);
            CHECK_LESS (test::largestDifference (recovered, 0, expected, 0, from), 1.0e-4);
        }
    }
}


CREME_TEST (creamResetGivesAFreshEngine)
{
    // After loud, bright material, reset() leaves nothing behind: the crush's levels and gain, the bank's
    // levels and own-level references, Smooth and the sheen. A voice afterwards (whose "s" sounds the crush
    // judges against what it has heard) comes out bit for bit as from a new engine.
    const auto sampleRate = 48000.0;
    auto voice = makeVoice (sampleRate, -22.0).signal;
    voice.resize (static_cast<size_t> (3.0 * sampleRate));
    const auto params = settings (1.0f, 6000.0f, 20000.0f, true);

    creme::Engine used, fresh;
    used.prepare (sampleRate, 512, 2);
    fresh.prepare (sampleRate, 512, 2);
    auto warmUp = test::toBuffer (noise (static_cast<int> (sampleRate), 0.9, 4), 2);
    test::processInBlocks (used, warmUp, settings (1.0f, 2000.0f), 512);
    used.reset();

    auto a = test::toBuffer (voice, 2), b = test::toBuffer (voice, 2);
    test::processInBlocks (used, a, params, 512);
    test::processInBlocks (fresh, b, params, 512);
    CHECK (juce::exactlyEqual (test::largestDifference (a, 0, b, 0), 0.0));
    CHECK (juce::exactlyEqual (test::largestDifference (a, 1, b, 1), 0.0));
}


//==============================================================================
// C12: cost (measured properly with a timing run; here only a coarse guard).

CREME_TEST (creamCostIsBounded)
{
    // 192 kHz stereo with everything on (Smooth, the meter): two seconds of audio take less
    // than one, whatever machine runs the tests in a Release build (the engine takes about 2.4 %
    // of a core here, so this only catches something gone badly wrong, such as work that grows
    // with the block or an allocation per sample).
    const auto sampleRate = 192000.0;
    creme::Engine engine;
    engine.prepare (sampleRate, 512, 2);
    engine.setMeteringEnabled (true);
    const auto input = noise (static_cast<int> (2.0 * sampleRate), 0.25);
    auto buffer = test::toBuffer (input, 2);

    const auto start = std::chrono::steady_clock::now();
    test::processInBlocks (engine, buffer, settings (1.0f, 6000.0f, 20000.0f, true), 512);
    const auto seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();

    NOTE ("two seconds at 192 kHz stereo took " << seconds << " s (" << 50.0 * seconds << " % of real time)");
    CHECK_LESS (seconds, 1.0);
}

