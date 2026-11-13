#pragma once

#include "MeterView.h"
#include "Skin.h"

#include <array>

namespace creme::ui
{

/** Smooth's activity lights: a short row of segments under the SMOOTH switch, where the
    knobs beside it show their values, that light up with how much air Smooth is holding
    back at this moment (creme::Metering::smoothHeldBackDb), as a compressor's
    gain-reduction meter does.

    They are there only while Smooth is on: they come and go with the switch's thumb. With
    Smooth on and nothing held back (or no signal) they rest dim. They rise quickly and
    fall back slowly, so that a short catch can be seen.
*/
class SmoothActivity final : public MeterView,
                             public juce::TooltipClient
{
public:
    /** The meter may be null; the lights then stay dim. */
    SmoothActivity (Skin&, MeterSource*);
    ~SmoothActivity() override;

    static constexpr size_t numSegments = 6;

    /** The size of the component, in logical pixels. */
    static constexpr int width = 64;
    static constexpr int height = 14;

    /** How lit each segment is, from 0 to 1, for an amount held back in dB. The first lights
        up from a tenth of a decibel, the last is full at 6 dB; the steps are finer at the bottom.
    */
    static std::array<float, numSegments> segmentsFor (float heldBackDb) noexcept;

    /** Follows the Smooth switch: 0 (off) hides the lights, 1 (on) shows them fully. */
    void setSmoothAmount (float amount);

    /** The amount the lights show now, in dB. */
    float getShownDb() const noexcept               { return shownDb; }

    /** The reading in words, as screen readers have it: "Holding back 2.1 dB". */
    juce::String getValueText() const               { return valueText; }

    /** One sentence on what the lights show, with the number. */
    juce::String getTooltip() override              { return tooltipText; }

    void paint (juce::Graphics&) override;

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    class ValueInterface;

    void meterUpdated (const Metering&, float seconds) override;
    void meterRestarted() override;
    void updateTexts (bool force);

    Skin& skin;
    float smoothAmount = 0.0f;

    float readingDb = 0.0f;                 // the latest reading,
    bool hasReading = false;                // if there has been one since it started following the meter,
    float silentFor = 0.0f;                 // and the seconds since the meter last had one
    float shownDb = 0.0f;                   // what the lights show: the reading with a meter's rise and fall
    std::array<float, numSegments> painted {};

    enum class Kind { idle, nothing, holding };

    juce::String valueText, tooltipText;
    Kind textKind = Kind::idle;             // what the texts say,
    juce::String textAmount;                // the amount in them, while holding back,
    double lastTextUpdate = 0.0;            // and when they were last brought up to date
    juce::String announcedText;
    double lastAnnounced = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SmoothActivity)
};

} // namespace creme::ui
