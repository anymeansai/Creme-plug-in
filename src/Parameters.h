#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

/** The plug-in's automatable parameters: ids, ranges and defaults.

    This is the contract shared by the processor, the DSP engine and the editor.
*/
namespace creme::params
{
namespace id
{
    inline constexpr const char* creme    = "creme";     // main amount, 0..100 %
    inline constexpr const char* lowFreq  = "lowFreq";   // lower edge of the enhanced band, Hz
    inline constexpr const char* highFreq = "highFreq";  // upper edge of the enhanced band, Hz
    inline constexpr const char* mix      = "mix";       // dry/wet, 0..100 %
    inline constexpr const char* output   = "output";    // output trim, dB
    inline constexpr const char* smooth   = "smooth";    // hold the lift back where the sound is already harsh
    inline constexpr const char* delta    = "delta";     // hear only what is added, without the dry signal
    inline constexpr const char* bypass   = "bypass";    // host-visible bypass
}

// Main amount
// The default is a couple of decibels (20 % is 2.2 dB), where published mixing and mastering
// advice puts a top-end lift. See "How to use" in the README.
inline constexpr float cremeMin = 0.0f, cremeMax = 100.0f, cremeDefault = 20.0f;

// Frequency range. Both edges share one logarithmic track in the editor
// (trackMinHz..trackMaxHz); the high edge at its maximum means "open top":
// everything above the low edge is enhanced. A new instance starts on the CREAM zone,
// 4 to 16 kHz, the band the parallel "crushed top" technique keeps on its parallel bus.
// (Saved sessions keep their own values.)
inline constexpr float lowFreqMin  = 1000.0f, lowFreqMax  = 16000.0f, lowFreqDefault  = 4000.0f;
inline constexpr float highFreqMin = 2000.0f, highFreqMax = 20000.0f, highFreqDefault = 16000.0f;
inline constexpr float trackMinHz  = lowFreqMin, trackMaxHz = highFreqMax;

/** The high edge is always kept at least this factor above the low edge. */
inline constexpr float minRangeRatio = 1.25f;

// Mix and output
inline constexpr float mixMin = 0.0f, mixMax = 100.0f, mixDefault = 100.0f;
inline constexpr float outputMin = -24.0f, outputMax = 12.0f, outputDefault = 0.0f;

/** Builds the parameter layout used by the processor's AudioProcessorValueTreeState. */
juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

/** Formats a frequency for display, e.g. "850 Hz", "6.0 kHz", "12.5 kHz", "20 kHz". */
juce::String formatFrequency (float hz);

/** Parses text such as "6k", "6.5 kHz", "6,5 kHz", "6500" or "850 Hz" into Hz.
    A number below 100 with no unit is taken as kHz: "8" means 8 kHz. */
float parseFrequency (const juce::String& text);

/** Returns the pair with highHz >= lowHz * minRangeRatio, both clamped to their ranges.
    The low edge wins when the two collide.
*/
struct FrequencyRange { float lowHz, highHz; };
FrequencyRange constrainRange (float lowHz, float highHz) noexcept;

} // namespace creme::params
