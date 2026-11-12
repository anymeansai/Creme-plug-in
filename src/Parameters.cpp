#include "Parameters.h"

#include <cmath>

namespace creme::params
{
namespace
{
    constexpr int versionHint = 1;

    juce::ParameterID pid (const char* identifier) { return { identifier, versionHint }; }

    /** A logarithmic range: equal knob travel per octave. */
    juce::NormalisableRange<float> logRange (float minHz, float maxHz)
    {
        const auto ratio = maxHz / minHz;

        return { minHz, maxHz,
                 [ratio] (float start, float, float t)     { return start * std::pow (ratio, t); },
                 [ratio] (float start, float, float value) { return std::log (value / start) / std::log (ratio); },
                 [] (float start, float end, float value)
                 {
                     // Snap to 3 significant figures so automation values read cleanly.
                     const auto clamped = juce::jlimit (start, end, value);
                     const auto magnitude = std::pow (10.0f, std::floor (std::log10 (clamped)) - 2.0f);
                     return juce::jlimit (start, end, std::round (clamped / magnitude) * magnitude);
                 } };
    }

    /** The number in a piece of typed text. Accepts a decimal comma and a true minus sign,
        and ignores units and anything else around the number. */
    float numberIn (const juce::String& text)
    {
        return text.replace (juce::String::fromUTF8 ("\xe2\x88\x92"), "-")
                   .replaceCharacter (',', '.')
                   .retainCharacters ("0123456789.-")
                   .getFloatValue();
    }

    /** One decimal, dropped when it is zero: "40", "0.3". */
    juce::String tenths (float value)
    {
        const auto scaled = juce::roundToInt (value * 10.0f);
        return scaled % 10 == 0 ? juce::String (scaled / 10) : juce::String (static_cast<float> (scaled) / 10.0f, 1);
    }

    juce::String percentText (float value, int)        { return tenths (value) + " %"; }
    float percentValue (const juce::String& text)      { return numberIn (text); }

    juce::String decibelText (float value, int)
    {
        const auto rounded = std::round (value * 10.0f) / 10.0f;
        return (rounded > 0.0f ? "+" : "") + juce::String (rounded, 1) + " dB";
    }

    float decibelValue (const juce::String& text)      { return numberIn (text); }
}

juce::String formatFrequency (float hz)
{
    if (hz < 1000.0f)
        return juce::String (juce::roundToInt (hz)) + " Hz";

    // Below 10 kHz always one decimal ("6.0 kHz"); above it only when there is one to
    // show ("12.5 kHz", "20 kHz"), which is as fine as the parameters step there.
    const auto khz = hz / 1000.0f;
    return (khz < 9.95f ? juce::String (khz, 1) : tenths (khz)) + " kHz";
}

float parseFrequency (const juce::String& text)
{
    const auto lower = text.trim().toLowerCase();
    const auto number = lower.replaceCharacter (',', '.').retainCharacters ("0123456789.").getFloatValue();

    // No frequency here is below 1 kHz, so a small number without a unit means kHz.
    const auto kilohertz = lower.containsChar ('k') || (! lower.containsChar ('h') && number < 100.0f);
    return kilohertz ? number * 1000.0f : number;
}

FrequencyRange constrainRange (float lowHz, float highHz) noexcept
{
    const auto low  = juce::jlimit (lowFreqMin, lowFreqMax, lowHz);
    const auto high = juce::jlimit (juce::jmax (highFreqMin, low * minRangeRatio), highFreqMax, highHz);
    return { low, high };
}

juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    using Float = juce::AudioParameterFloat;
    using Attributes = juce::AudioParameterFloatAttributes;

    const auto frequencyAttributes = Attributes()
                                         .withStringFromValueFunction ([] (float v, int) { return formatFrequency (v); })
                                         .withValueFromStringFunction ([] (const juce::String& t) { return parseFrequency (t); });

    const auto percentAttributes = Attributes()
                                       .withStringFromValueFunction (percentText)
                                       .withValueFromStringFunction (percentValue);

    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add (std::make_unique<Float> (pid (id::creme), juce::String::fromUTF8 ("Cr\xc3\xa8me"),
                                         juce::NormalisableRange<float> (cremeMin, cremeMax, 0.1f),
                                         cremeDefault, percentAttributes));

    layout.add (std::make_unique<Float> (pid (id::lowFreq), "Range Low",
                                         logRange (lowFreqMin, lowFreqMax),
                                         lowFreqDefault, frequencyAttributes));

    layout.add (std::make_unique<Float> (pid (id::highFreq), "Range High",
                                         logRange (highFreqMin, highFreqMax),
                                         highFreqDefault, frequencyAttributes));

    layout.add (std::make_unique<Float> (pid (id::mix), "Mix",
                                         juce::NormalisableRange<float> (mixMin, mixMax, 0.1f),
                                         mixDefault, percentAttributes));

    layout.add (std::make_unique<Float> (pid (id::output), "Output",
                                         juce::NormalisableRange<float> (outputMin, outputMax, 0.1f),
                                         outputDefault,
                                         Attributes()
                                             .withStringFromValueFunction (decibelText)
                                             .withValueFromStringFunction (decibelValue)));

    layout.add (std::make_unique<juce::AudioParameterBool> (pid (id::smooth), "Smooth", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (pid (id::delta), "Delta", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (pid (id::bypass), "Bypass", false));

    return layout;
}

} // namespace creme::params
