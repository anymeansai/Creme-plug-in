#pragma once

// Signal generation and measurement helpers for the DSP tests.

#include "dsp/CremeEngine.h"

#include <cmath>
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
    same frequency coming out is compared with the level that went in. */
inline double gainDbAt (const creme::EngineParams& params, double sampleRate, double frequency,
                        double levelDb = -40.0, int numChannels = 2, int blockSize = 512)
{
    const auto settle  = static_cast<int> (0.30 * sampleRate);
    const auto measure = static_cast<int> (0.20 * sampleRate);

    creme::Engine engine;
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
