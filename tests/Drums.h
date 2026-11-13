#pragma once

// A synthetic drum loop for the tests: kick, snare and hats made of decaying noise and tones (see makeDrumLoop).
// EngineCrush.cpp measures the crush on it.

#include "Voice.h"

#include <vector>

namespace test
{
namespace drums
{

struct Loop
{
    std::vector<float> signal;
    std::vector<size_t> onsets;     // where every eighth note starts, in samples
};

/** Two-pole decaying envelope with a linear attack: up in `attack` seconds, down with time constant `decay`. */
inline double envelope (double t, double attack, double decay)
{
    return (attack > 0.0 ? std::min (1.0, t / attack) : 1.0) * std::exp (-t / decay);
}

/** 120 BPM, eighth notes (250 ms): closed hats on every eighth (accented on the beat), kick on 1 and 3, snare on
    2 and 4, an open hat on the last eighth of every second bar. Noise high-passed at 7 kHz for the hats
    (22 ms and 120 ms decays), a falling sine and a 4 ms click for the kick, a 190 Hz tone and noise from 800 Hz
    to 12 kHz (70 ms) for the snare. Peaks near -1 dBFS at levelDb = 0. */
inline Loop makeDrumLoop (double sampleRate, double seconds, double levelDb = 0.0, unsigned seed = 5)
{
    const auto n = static_cast<size_t> (seconds * sampleRate);
    auto state = seed * 2654435761u + 12345u;
    const auto gaussian = [&state]
    {
        // the sum of four uniform numbers: close enough to Gaussian for noise bursts
        auto sum = 0.0;

        for (int k = 0; k < 4; ++k)
        {
            state = state * 1664525u + 1013904223u;
            sum += static_cast<double> (state >> 8) / 16777216.0 - 0.5;
        }

        return sum * std::sqrt (3.0);
    };

    const auto noise = [&] (double length, double lowHz, double highHz)
    {
        std::vector<float> w (static_cast<size_t> (length * sampleRate));

        for (auto& v : w)
            v = static_cast<float> (gaussian());

        w = voice::butterworth2 (w, sampleRate, lowHz, true);

        if (highHz > 0.0 && highHz < 0.45 * sampleRate)
            w = voice::butterworth2 (w, sampleRate, highHz, false);

        double power = 0.0;

        for (const auto v : w)
            power += static_cast<double> (v) * static_cast<double> (v);

        const auto scale = 1.0 / std::sqrt (std::max (power / static_cast<double> (w.size()), 1.0e-30));

        for (auto& v : w)
            v = static_cast<float> (static_cast<double> (v) * scale);

        return w;
    };

    std::vector<double> x (n, 0.0);
    Loop loop;
    const auto gain = std::pow (10.0, levelDb / 20.0);

    for (int k = 0; ; ++k)
    {
        const auto t0 = 0.25 * k;

        if (t0 > seconds - 0.3)
            break;

        const auto start = static_cast<size_t> (std::lround (t0 * sampleRate));
        loop.onsets.push_back (start);
        const auto onBeat = k % 2 == 0;
        const auto beat = (k / 2) % 4;
        const auto bar = k / 8;

        const auto add = [&] (double length, const std::function<double (double, size_t)>& sample)
        {
            for (size_t i = 0; i < static_cast<size_t> (length * sampleRate) && start + i < n; ++i)
                x[start + i] += sample (static_cast<double> (i) / sampleRate, i);
        };

        if (k % 8 == 7 && bar % 2 == 1)
        {
            const auto hat = noise (0.45, 7000.0, 20000.0);
            add (0.45, [&] (double t, size_t i) { return 0.10 * hat[i] * envelope (t, 0.0005, 0.120); });
        }
        else
        {
            const auto hat = noise (0.2, 7000.0, 20000.0);
            const auto level = onBeat ? 0.12 : 0.07;
            add (0.2, [&] (double t, size_t i) { return level * hat[i] * envelope (t, 0.0005, 0.022); });
        }

        if (onBeat && (beat == 0 || beat == 2))
        {
            auto phase = 0.0;
            add (0.4, [&] (double t, size_t)
            {
                phase += 2.0 * test::pi * (50.0 + 90.0 * std::exp (-t / 0.03)) / sampleRate;
                return 0.6 * std::sin (phase) * envelope (t, 0.002, 0.12);
            });
            const auto click = noise (0.05, 1500.0, 20000.0);
            add (0.05, [&] (double t, size_t i) { return 0.10 * click[i] * envelope (t, 0.0005, 0.004); });
        }

        if (onBeat && (beat == 1 || beat == 3))
        {
            add (0.35, [&] (double t, size_t) { return 0.25 * std::sin (2.0 * test::pi * 190.0 * t) * envelope (t, 0.001, 0.05); });
            const auto snare = noise (0.35, 800.0, 12000.0);
            add (0.35, [&] (double t, size_t i) { return 0.20 * snare[i] * envelope (t, 0.0005, 0.07); });
        }
    }

    loop.signal.resize (n);

    for (size_t i = 0; i < n; ++i)
        loop.signal[i] = static_cast<float> (gain * x[i]);

    return loop;
}

} // namespace drums
} // namespace test
