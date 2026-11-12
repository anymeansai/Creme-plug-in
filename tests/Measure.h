#pragma once

// Signal generation and measurement helpers for the DSP tests.

#include "dsp/CremeEngine.h"

#include <cmath>
#include <complex>
#include <functional>
#include <vector>

namespace test
{

constexpr double pi = 3.14159265358979323846;

inline double dbToGain (double db)   { return std::pow (10.0, db / 20.0); }
inline double gainToDb (double gain) { return 20.0 * std::log10 (std::max (gain, 1.0e-10)); }

/** A sine of the given peak amplitude. */
inline std::vector<float> sine (double frequency, double amplitude, double sampleRate, int numSamples, double phase = 0.0)
{
    std::vector<float> out (static_cast<size_t> (numSamples));
    const auto step = 2.0 * pi * frequency / sampleRate;

    for (int i = 0; i < numSamples; ++i)
        out[static_cast<size_t> (i)] = static_cast<float> (amplitude * std::sin (phase + step * i));

    return out;
}

/** Deterministic noise in -1..1 so runs are repeatable.
    reference/make_golden.py generates exactly the same sequence. */
inline std::vector<float> noise (int numSamples, double amplitude, unsigned seed = 1)
{
    std::vector<float> out (static_cast<size_t> (numSamples));
    auto state = seed * 2654435761u + 12345u;

    for (auto& sample : out)
    {
        state = state * 1664525u + 1013904223u;
        sample = static_cast<float> (amplitude * (static_cast<double> (state >> 8) / 8388608.0 - 1.0));
    }

    return out;
}

inline bool allFinite (const juce::AudioBuffer<float>& buffer)
{
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            if (! std::isfinite (buffer.getSample (channel, i)))
                return false;

    return true;
}

/** Copies one mono signal into every channel of a new buffer. */
inline juce::AudioBuffer<float> toBuffer (const std::vector<float>& mono, int numChannels)
{
    juce::AudioBuffer<float> buffer (numChannels, static_cast<int> (mono.size()));

    for (int channel = 0; channel < numChannels; ++channel)
        buffer.copyFrom (channel, 0, mono.data(), static_cast<int> (mono.size()));

    return buffer;
}

/** A stereo buffer with a different signal on each side. */
inline juce::AudioBuffer<float> toStereo (const std::vector<float>& left, const std::vector<float>& right)
{
    const auto length = static_cast<int> (std::min (left.size(), right.size()));
    juce::AudioBuffer<float> buffer (2, length);
    buffer.copyFrom (0, 0, left.data(), length);
    buffer.copyFrom (1, 0, right.data(), length);
    return buffer;
}

/** The largest difference between two channels, as an absolute sample value. */
inline double largestDifference (const juce::AudioBuffer<float>& a, int channelA,
                                 const juce::AudioBuffer<float>& b, int channelB, int from = 0)
{
    double worst = 0.0;

    for (int i = from; i < std::min (a.getNumSamples(), b.getNumSamples()); ++i)
        worst = std::max (worst, std::abs (static_cast<double> (a.getSample (channelA, i))
                                           - static_cast<double> (b.getSample (channelB, i))));

    return worst;
}

/** Runs the whole buffer through the engine in host-sized blocks, setting the parameters before each block. */
inline void processInBlocks (creme::Engine& engine, juce::AudioBuffer<float>& buffer,
                             const creme::EngineParams& params, int blockSize)
{
    const auto total = buffer.getNumSamples();

    for (int start = 0; start < total; start += blockSize)
    {
        const auto length = std::min (blockSize, total - start);
        juce::AudioBuffer<float> block (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start, length);

        engine.setParams (params);
        engine.process (block);
    }
}

/** Peak amplitude of the component at one frequency, by Hann-windowed correlation.
    Accurate for steady tones when the region holds many cycles. */
inline double toneAmplitude (const float* samples, int numSamples, double frequency, double sampleRate)
{
    const auto step = 2.0 * pi * frequency / sampleRate;
    double re = 0.0, im = 0.0, windowSum = 0.0;

    for (int i = 0; i < numSamples; ++i)
    {
        const auto window = 0.5 - 0.5 * std::cos (2.0 * pi * (i + 0.5) / numSamples);
        re += window * samples[i] * std::cos (step * i);
        im -= window * samples[i] * std::sin (step * i);
        windowSum += window;
    }

    return 2.0 * std::sqrt (re * re + im * im) / windowSum;
}

inline double rmsDb (const float* samples, int numSamples)
{
    double sum = 0.0;

    for (int i = 0; i < numSamples; ++i)
        sum += static_cast<double> (samples[i]) * samples[i];

    return gainToDb (std::sqrt (sum / std::max (1, numSamples)));
}

inline double peakDb (const float* samples, int numSamples)
{
    double peak = 0.0;

    for (int i = 0; i < numSamples; ++i)
        peak = std::max (peak, std::abs (static_cast<double> (samples[i])));

    return gainToDb (peak);
}

/** Steady-state gain in dB at one frequency: a sine goes in, the level of the
    same frequency coming out is compared with the level that went in.

    With the cream stage a lone sine is not the curve: the stage judges every band against
    the body of the signal, and a sine is all top or all body. Where the curve itself is the
    point, measure it with pinkResponseDb(), or with this and creamStage false (the lift as
    it was before the stage, which is the curve the stage keeps for a pink balance). */
inline double gainDbAt (const creme::EngineParams& params, double sampleRate, double frequency,
                        double levelDb = -40.0, int numChannels = 2, int blockSize = 512, bool creamStage = true)
{
    const auto settle  = static_cast<int> (0.30 * sampleRate);
    const auto measure = static_cast<int> (0.20 * sampleRate);

    creme::Engine engine;
    engine.setCreamStage (creamStage);
    engine.prepare (sampleRate, blockSize, numChannels);
    engine.setParams (params);
    engine.reset();

    const auto input = sine (frequency, dbToGain (levelDb), sampleRate, settle + measure);
    auto buffer = toBuffer (input, numChannels);
    processInBlocks (engine, buffer, params, blockSize);

    const auto in  = toneAmplitude (input.data() + settle, measure, frequency, sampleRate);
    const auto out = toneAmplitude (buffer.getReadPointer (0) + settle, measure, frequency, sampleRate);

    return gainToDb (out / in);
}

/** Noise that repeats every 2^order samples and has exactly the power spectrum asked for:
    every FFT bin gets the power powerAt (its frequency) and a random phase. Scaled to the
    RMS level given. */
inline std::vector<float> periodicNoise (int order, double sampleRate, unsigned seed, double rmsDb,
                                         const std::function<double (double)>& powerAt)
{
    using Complex = juce::dsp::Complex<float>;
    const auto size = static_cast<size_t> (1) << order;
    std::vector<Complex> spectrum (size), signal (size);
    auto state = seed * 2654435761u + 12345u;

    for (size_t bin = 1; bin < size / 2; ++bin)
    {
        state = state * 1664525u + 1013904223u;
        const auto phase = 2.0 * pi * static_cast<double> (state >> 8) / 16777216.0;
        const auto magnitude = std::sqrt (std::max (0.0, powerAt (static_cast<double> (bin) * sampleRate / static_cast<double> (size))));

        spectrum[bin] = { static_cast<float> (magnitude * std::cos (phase)), static_cast<float> (magnitude * std::sin (phase)) };
        spectrum[size - bin] = std::conj (spectrum[bin]);
    }

    juce::dsp::FFT (order).perform (spectrum.data(), signal.data(), true);

    double sum = 0.0;

    for (const auto& sample : signal)
        sum += static_cast<double> (sample.real()) * static_cast<double> (sample.real());

    const auto scale = dbToGain (rmsDb) / std::sqrt (sum / static_cast<double> (size));
    std::vector<float> out (size);

    for (size_t i = 0; i < size; ++i)
        out[i] = static_cast<float> (scale * static_cast<double> (signal[i].real()));

    return out;
}

/** Power per Hz for a spectrum whose power per octave changes by tiltDb per octave between
    20 Hz and 20 kHz: 0 is pink noise, +3 is white noise. */
inline std::function<double (double)> tilted (double tiltDb)
{
    return [tiltDb] (double frequency)
    {
        return frequency >= 20.0 && frequency <= 20000.0 ? std::pow (frequency, tiltDb / (10.0 * std::log10 (2.0)) - 1.0) : 0.0;
    };
}

/** The FFT size the pink probe repeats with at a sample rate: about 1.4 seconds. */
inline int probeOrder (double sampleRate)
{
    return sampleRate <= 50000.0 ? 16 : (sampleRate <= 100000.0 ? 17 : 18);
}

/** Complex FFT of 2^order samples, no window: bins 0 to 2^(order-1). */
inline std::vector<std::complex<double>> spectrumOf (const float* samples, int order)
{
    using Complex = juce::dsp::Complex<float>;
    const auto size = static_cast<size_t> (1) << order;
    std::vector<Complex> signal (size), spectrum (size);

    for (size_t i = 0; i < size; ++i)
        signal[i] = { samples[i], 0.0f };

    juce::dsp::FFT (order).perform (signal.data(), spectrum.data(), false);
    std::vector<std::complex<double>> out (size / 2 + 1);

    for (size_t bin = 0; bin < out.size(); ++bin)
        out[bin] = { static_cast<double> (spectrum[bin].real()), static_cast<double> (spectrum[bin].imag()) };

    return out;
}

/** The engine's response to a noise with the given tilt against a pink balance (0: pink), from
    20 Hz to 20 kHz, at an RMS level: periodic noise (every bin its exact power, random phases)
    through a new engine three times over, the same on every channel, and the last pass compared
    bin by bin with the input. At each frequency H = sum (Y conj (X)) / sum |X|^2 over a twelfth of
    an octave around it: the long-term linear response, the curve as a pink-balanced programme
    gets it. */
inline std::vector<std::complex<double>> probeResponse (const creme::EngineParams& params, double sampleRate,
                                                        const std::vector<double>& frequencies, double levelDb = -40.0,
                                                        bool creamStage = true, double tiltDb = 0.0, int numChannels = 2)
{
    const auto order = probeOrder (sampleRate);
    const auto size = 1 << order;
    const auto input = periodicNoise (order, sampleRate, 17, levelDb, tilted (tiltDb));

    creme::Engine engine;
    engine.setCreamStage (creamStage);
    engine.prepare (sampleRate, 512, numChannels);
    engine.setParams (params);
    engine.reset();

    juce::AudioBuffer<float> buffer;

    for (int pass = 0; pass < 3; ++pass)
    {
        buffer = toBuffer (input, numChannels);
        processInBlocks (engine, buffer, params, 512);
    }

    const auto x = spectrumOf (input.data(), order);
    const auto y = spectrumOf (buffer.getReadPointer (0), order);
    std::vector<std::complex<double>> out;

    for (const auto frequency : frequencies)
    {
        const auto first = static_cast<size_t> (std::ceil (frequency * std::exp2 (-1.0 / 24.0) * size / sampleRate));
        const auto last = static_cast<size_t> (std::floor (frequency * std::exp2 (1.0 / 24.0) * size / sampleRate));
        std::complex<double> cross;
        double power = 0.0;

        for (auto bin = std::max<size_t> (first, 1); bin <= std::min (last, x.size() - 1); ++bin)
        {
            cross += y[bin] * std::conj (x[bin]);
            power += std::norm (x[bin]);
        }

        out.push_back (power > 0.0 ? cross / power : std::complex<double> (0.0, 0.0));
    }

    return out;
}

/** probeResponse() in dB: the curve a pink-balanced input gets, at each frequency. */
inline std::vector<double> pinkResponseDb (const creme::EngineParams& params, double sampleRate,
                                           const std::vector<double>& frequencies, double levelDb = -40.0,
                                           bool creamStage = true, double tiltDb = 0.0)
{
    std::vector<double> out;

    for (const auto& h : probeResponse (params, sampleRate, frequencies, levelDb, creamStage, tiltDb))
        out.push_back (gainToDb (std::abs (h)));

    return out;
}

/** A dense set of tones on whole numbers of Hz, 36 to the octave from 100 Hz to 20 kHz,
    with random phases: a signal with a noise-like spectrum that repeats every second and
    is exactly the same signal at every sample rate. powerAt gives the power per octave. */
struct Tones
{
    std::vector<double> frequency, amplitude, phase;

    Tones (const std::function<double (double)>& powerAt, double rmsDb, unsigned seed)
    {
        auto state = seed * 2654435761u + 12345u;
        double total = 0.0;

        for (int i = 0; ; ++i)
        {
            const auto f = std::round (100.0 * std::exp2 (i / 36.0));

            if (f > 20000.0)
                break;

            state = state * 1664525u + 1013904223u;
            frequency.push_back (f);
            amplitude.push_back (std::sqrt (powerAt (f)));
            phase.push_back (2.0 * pi * static_cast<double> (state >> 8) / 16777216.0);
            total += 0.5 * powerAt (f);
        }

        for (auto& a : amplitude)
            a *= dbToGain (rmsDb) / std::sqrt (total);
    }

    /** One second of the signal: one period. */
    std::vector<float> render (double sampleRate) const
    {
        std::vector<double> sum (static_cast<size_t> (sampleRate), 0.0);

        for (size_t tone = 0; tone < frequency.size(); ++tone)
        {
            const auto step = 2.0 * pi * frequency[tone] / sampleRate;
            const auto stepCos = std::cos (step), stepSin = std::sin (step);
            auto re = amplitude[tone] * std::cos (phase[tone]), im = amplitude[tone] * std::sin (phase[tone]);

            for (auto& sample : sum)
            {
                sample += im;
                const auto next = re * stepCos - im * stepSin;
                im = im * stepCos + re * stepSin;
                re = next;
            }
        }

        return { sum.begin(), sum.end() };
    }

    /** The power of the tones between lowHz and highHz in one second of a signal. */
    double power (const float* samples, double sampleRate, double lowHz, double highHz) const
    {
        const auto length = static_cast<int> (sampleRate);
        double total = 0.0;

        for (const auto f : frequency)
        {
            if (f < lowHz || f >= highHz)
                continue;

            const auto step = 2.0 * pi * f / sampleRate;
            const auto stepCos = std::cos (step), stepSin = std::sin (step);
            double re = 1.0, im = 0.0, sumRe = 0.0, sumIm = 0.0;

            for (int i = 0; i < length; ++i)
            {
                sumRe += static_cast<double> (samples[i]) * re;
                sumIm += static_cast<double> (samples[i]) * im;
                const auto next = re * stepCos - im * stepSin;
                im = im * stepCos + re * stepSin;
                re = next;
            }

            total += sumRe * sumRe + sumIm * sumIm;
        }

        return total;
    }
};

/** Hann-windowed magnitude spectrum in dBFS: a full-scale sine reads 0 dB.
    Uses the first 2^order samples; returns 2^(order-1) + 1 bins. */
inline std::vector<double> spectrumDb (const float* samples, int order)
{
    const auto size = 1 << order;
    juce::dsp::FFT fft (order);
    std::vector<float> data (static_cast<size_t> (size) * 2, 0.0f);
    double windowSum = 0.0;

    for (int i = 0; i < size; ++i)
    {
        const auto window = 0.5 - 0.5 * std::cos (2.0 * pi * (i + 0.5) / size);
        data[static_cast<size_t> (i)] = static_cast<float> (window * samples[i]);
        windowSum += window;
    }

    fft.performFrequencyOnlyForwardTransform (data.data(), true);

    std::vector<double> out (static_cast<size_t> (size / 2 + 1));

    for (size_t bin = 0; bin < out.size(); ++bin)
        out[bin] = gainToDb (2.0 * static_cast<double> (data[bin]) / windowSum);

    return out;
}

/** Mean power in dB of the part of a signal between two frequencies, from a Hann-windowed
    spectrum of its last 2^order samples. */
inline double bandPowerDb (const float* samples, int numSamples, double sampleRate,
                           double lowHz, double highHz, int order = 14)
{
    const auto size = 1 << order;
    const auto spectrum = spectrumDb (samples + (numSamples - size), order);
    double sum = 0.0;
    int count = 0;

    for (size_t bin = 0; bin < spectrum.size(); ++bin)
    {
        const auto frequency = static_cast<double> (bin) * sampleRate / size;

        if (frequency >= lowHz && frequency <= highHz)
        {
            sum += std::pow (10.0, spectrum[bin] / 10.0);
            ++count;
        }
    }

    return 10.0 * std::log10 (std::max (sum / std::max (count, 1), 1.0e-30));
}

/** Loudest spectral bin in dBFS, ignoring bins within +/- guard of any listed frequency. */
inline double loudestOtherBinDb (const std::vector<double>& spectrum, double sampleRate,
                                 const std::vector<double>& ignoreFrequencies, int guardBins = 6)
{
    const auto fftSize = static_cast<double> ((spectrum.size() - 1) * 2);
    auto loudest = -300.0;

    for (size_t bin = 1; bin < spectrum.size(); ++bin)
    {
        auto ignored = false;

        for (const auto frequency : ignoreFrequencies)
            if (std::abs (static_cast<double> (bin) - frequency * fftSize / sampleRate) <= guardBins)
                ignored = true;

        if (! ignored)
            loudest = std::max (loudest, spectrum[bin]);
    }

    return loudest;
}

/** The allocation counter (in EngineSmooth.cpp, with the operator new that feeds it):
    allocations are counted while it is switched on. */
void countAllocations (bool on) noexcept;
int allocationsCounted() noexcept;

} // namespace test
