#pragma once

// A synthetic voice for the tests: a vowel with a top a given number of dB under the pink balance of its
// body, hard "s" sounds before each phrase and a breath after it (see makeVoice). EngineCream.cpp measures
// the cream stage on it, EngineSmooth.cpp Smooth.

#include "Measure.h"

#include <algorithm>
#include <complex>
#include <utility>
#include <vector>

namespace test
{
namespace voice
{

inline double powerToDb (double power)   { return 10.0 * std::log10 (std::max (power, 1.0e-300)); }

inline int orderFor (size_t length)
{
    int order = 1;

    while ((static_cast<size_t> (1) << order) < length)
        ++order;

    return order;
}

/** A Butterworth second-order section (bilinear, prewarped), high-pass or low-pass. */
inline std::vector<float> butterworth2 (const std::vector<float>& x, double sampleRate, double frequency, bool highPass)
{
    const auto k = std::tan (test::pi * frequency / sampleRate);
    const auto q = std::sqrt (0.5);
    const auto norm = 1.0 / (1.0 + k / q + k * k);
    const auto b0 = highPass ? norm : k * k * norm;
    const auto b1 = highPass ? -2.0 * b0 : 2.0 * b0;
    const auto a1 = 2.0 * (k * k - 1.0) * norm, a2 = (1.0 - k / q + k * k) * norm;
    std::vector<float> y (x.size());
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;

    for (size_t i = 0; i < x.size(); ++i)
    {
        const auto in = static_cast<double> (x[i]);
        const auto out = b0 * in + b1 * x1 + b0 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = in; y2 = y1; y1 = out;
        y[i] = static_cast<float> (out);
    }

    return y;
}

/** A two-pole resonance (a formant). */
inline std::vector<double> resonance (const std::vector<double>& x, double sampleRate, double frequency, double bandwidth)
{
    const auto r = std::exp (-test::pi * bandwidth / sampleRate);
    const auto a1 = -2.0 * r * std::cos (2.0 * test::pi * frequency / sampleRate), a2 = r * r;
    std::vector<double> y (x.size());
    double y1 = 0.0, y2 = 0.0;

    for (size_t i = 0; i < x.size(); ++i)
    {
        const auto out = (1.0 - r) * x[i] - a1 * y1 - a2 * y2;
        y2 = y1; y1 = out;
        y[i] = out;
    }

    return y;
}

/** Power between two frequencies, from one FFT of the whole signal (relative units). */
inline double bandPowerOf (const std::vector<double>& signal, double sampleRate, double lowHz, double highHz)
{
    using Complex = juce::dsp::Complex<float>;
    const auto order = orderFor (signal.size());
    const auto size = static_cast<size_t> (1) << order;
    std::vector<Complex> time (size), spectrum (size);

    for (size_t i = 0; i < signal.size(); ++i)
        time[i] = { static_cast<float> (signal[i]), 0.0f };

    juce::dsp::FFT (order).perform (time.data(), spectrum.data(), false);
    double sum = 0.0;

    for (size_t bin = 1; bin < size / 2; ++bin)
    {
        const auto f = static_cast<double> (bin) * sampleRate / static_cast<double> (size);

        if (f >= lowHz && f < highHz)
            sum += static_cast<double> (std::norm (spectrum[bin]));
    }

    return sum;
}

inline double thirdLevelDb (const std::vector<double>& signal, double sampleRate, double centre)
{
    return powerToDb (bandPowerOf (signal, sampleRate, centre * std::exp2 (-1.0 / 6.0), centre * std::exp2 (1.0 / 6.0)));
}

/** A raised-cosine gate: 1 from `start` for `length` seconds, with edges of `edge` seconds inside. */
inline void addGate (std::vector<double>& gate, double sampleRate, double start, double length, double edge)
{
    const auto from = static_cast<size_t> (start * sampleRate);
    const auto to = std::min (static_cast<size_t> ((start + length) * sampleRate), gate.size());
    const auto ramp = std::max<size_t> (1, static_cast<size_t> (edge * sampleRate));

    for (auto i = from; i < to; ++i)
    {
        const auto in = i - from, out = to - 1 - i;
        const auto r = std::min (in, out);
        gate[i] += r < ramp ? 0.5 - 0.5 * std::cos (test::pi * (static_cast<double> (r) + 0.5) / static_cast<double> (ramp)) : 1.0;
    }
}

/** A synthetic voice for K5: a vowel (glottal-like pulses on 140 Hz with a 5 Hz vibrato,
    through five formants) whose top sits `vowelTopDb` under the pink balance of its body at
    7.1 kHz (real vowels: 20 to 30 dB), 80 ms "s" sounds of noise in 6 to 9 kHz 15 dB over the
    vowel's own level there, and a breath (noise high-passed at 2 kHz) 30 dB under the vowel
    between phrases. Six phrases of 1.25 s: an "s" at the start of each, the vowel from
    0.1 s for 0.6 s, the breath from 0.75 s for 0.4 s. */
struct Voice
{
    std::vector<float> signal;
    std::vector<std::pair<size_t, size_t>> bursts, breaths;
};

inline Voice makeVoice (double sampleRate, double vowelTopDb, double burstEdge = 0.010, unsigned seed = 11)
{
    const auto phrases = 6;
    const auto phrase = 1.25;
    const auto n = static_cast<size_t> (phrases * phrase * sampleRate);
    auto state = seed * 2654435761u + 12345u;
    const auto random = [&state]
    {
        state = state * 1664525u + 1013904223u;
        return static_cast<double> (state >> 8) / 16777216.0;
    };

    // The source: harmonics of 140 Hz falling at 6 dB per octave, with random phases.
    std::vector<double> source (n, 0.0);
    {
        const auto f0 = 140.0;
        std::vector<std::complex<double>> harmonics;

        for (int k = 1; k * f0 * 1.02 < 0.45 * sampleRate && k * f0 < 20000.0; ++k)
            harmonics.push_back (std::polar (1.0 / k, 2.0 * test::pi * random()));

        auto phase = 0.0;

        for (size_t i = 0; i < n; ++i)
        {
            const auto t = static_cast<double> (i) / sampleRate;
            phase += 2.0 * test::pi * f0 * (1.0 + 0.01 * std::sin (2.0 * test::pi * 5.0 * t)) / sampleRate;
            const auto z = std::polar (1.0, phase);
            auto power = z;
            auto sum = 0.0;

            for (const auto& h : harmonics)
            {
                sum += (h * power).imag();
                power *= z;
            }

            source[i] = sum;
        }
    }

    std::vector<double> vowel (n, 0.0);
    const double formants[5][3] = { { 700.0, 90.0, 1.0 }, { 1200.0, 110.0, 1.0 }, { 2600.0, 160.0, 0.5 }, { 3500.0, 250.0, 0.5 }, { 4500.0, 300.0, 0.5 } };

    for (const auto& f : formants)
    {
        const auto r = resonance (source, sampleRate, f[0], f[1]);

        for (size_t i = 0; i < n; ++i)
            vowel[i] += f[2] * r[i];
    }

    // Its top: the source above 2.5 kHz, added until the vowel sits vowelTopDb under the pink
    // balance of its body (the mean third-octave level from 315 to 800 Hz) at 7.1 kHz.
    {
        std::vector<float> asFloat (source.begin(), source.end());
        const auto highPassed = butterworth2 (asFloat, sampleRate, 2500.0, true);
        const std::vector<double> top (highPassed.begin(), highPassed.end());
        auto body = 0.0;

        for (const auto centre : { 315.0, 400.0, 500.0, 630.0, 800.0 })
            body += thirdLevelDb (vowel, sampleRate, centre) / 5.0;

        const auto need = body + vowelTopDb, have = thirdLevelDb (vowel, sampleRate, 7100.0), add = thirdLevelDb (top, sampleRate, 7100.0);

        if (need > have)
        {
            const auto gain = std::pow (10.0, (10.0 * std::log10 (std::pow (10.0, need / 10.0) - std::pow (10.0, have / 10.0)) - add) / 20.0);

            for (size_t i = 0; i < n; ++i)
                vowel[i] += gain * top[i];
        }
    }

    std::vector<double> vowelGate (n, 0.0), burstGate (n, 0.0), breathGate (n, 0.0);
    Voice voice;

    for (int p = 0; p < phrases; ++p)
    {
        const auto t0 = p * phrase;
        addGate (burstGate, sampleRate, t0, 0.080, burstEdge);
        addGate (vowelGate, sampleRate, t0 + 0.10, 0.600, 0.030);
        addGate (breathGate, sampleRate, t0 + 0.75, 0.400, 0.050);
        voice.bursts.emplace_back (static_cast<size_t> (t0 * sampleRate), static_cast<size_t> ((t0 + 0.080) * sampleRate));
        voice.breaths.emplace_back (static_cast<size_t> ((t0 + 0.75) * sampleRate), static_cast<size_t> ((t0 + 1.15) * sampleRate));
    }

    // The vowel at -20 dBFS while it sounds, and its own level in 6 to 9 kHz.
    double vowelPower = 0.0, count = 0.0;

    for (size_t i = 0; i < n; ++i)
        if (vowelGate[i] > 0.99) { vowelPower += vowel[i] * vowel[i]; count += 1.0; }

    const auto vowelScale = test::dbToGain (-20.0) / std::sqrt (vowelPower / count);

    for (auto& v : vowel)
        v *= vowelScale;

    // (the vowel's spectrum does not change while it sounds: its share of power in 6 to 9 kHz)
    const auto bandShare = bandPowerOf (vowel, sampleRate, 6000.0, 9000.0) / bandPowerOf (vowel, sampleRate, 0.0, sampleRate);
    const auto burstDb = -20.0 + powerToDb (bandShare) + 15.0;
    const auto order = orderFor (n);
    const auto hiss = test::periodicNoise (order, sampleRate, seed + 1, burstDb, [] (double f) { return f >= 6000.0 && f <= 9000.0 ? 1.0 : 0.0; });
    const auto breath = test::periodicNoise (order, sampleRate, seed + 2, -50.0, [] (double f)
    {
        const auto highPass = std::pow (f / 2000.0, 4.0) / (1.0 + std::pow (f / 2000.0, 4.0));
        const auto lowPass = 0.0025 / (1.0 + (f / 800.0) * (f / 800.0));
        return f >= 20.0 ? (highPass + lowPass) / (1.0 + (f / 14000.0) * (f / 14000.0)) : 0.0;
    });

    voice.signal.resize (n);

    for (size_t i = 0; i < n; ++i)
        voice.signal[i] = static_cast<float> (vowel[i] * vowelGate[i] + static_cast<double> (hiss[i]) * burstGate[i]
                                              + static_cast<double> (breath[i]) * breathGate[i]);

    return voice;
}

} // namespace voice
} // namespace test
