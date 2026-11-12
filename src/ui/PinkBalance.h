#pragma once

#include "Skin.h"

#include <functional>

namespace creme
{
    struct Metering;
    class MeterSource;
}

namespace creme::ui
{

/** The pink-balance glow: a small dot beside the range's read-out that shows how the range
    Crème lifts sits against a pink-noise balance with the body of the track (see
    creme::Metering).

      - within about 1 dB of the curve it glows fully, in the accent;
      - darker than pink it dims, down to its idle state by about 9 dB below the curve:
        there is room for more air;
      - brighter than pink it keeps glowing but turns warm from about +1.5 dB: amber by
        +3 dB, a soft red by +6 dB. The air has gone past the balance;
      - with no reading (silence, bypass, no meter at all) it fades to the idle state, in
        about 400 ms; a gap in the meter shorter than about a tenth of a second does not show.

    It asks the meter for readings only while it is on screen and usable (not under the
    how-to), and polls it about 30 times a second from a timer that runs only then. Every
    call to MeterSource::setMeteringWanted (true) is matched by one with false, at the latest
    when the indicator is destroyed.

    It takes no clicks and no keyboard focus: the range slider it sits in shows its value in
    place of the read-out while the pointer is over it (getReadoutText()).
*/
class PinkBalanceIndicator final : public juce::Component,
                                   private juce::Timer
{
public:
    /** The meter may be null; the indicator then stays idle. */
    PinkBalanceIndicator (Skin&, MeterSource*);
    ~PinkBalanceIndicator() override;

    /** The size of the component, in logical pixels: the dot at its centre, and room for its glow. */
    static constexpr int width = 20;
    static constexpr int height = 18;

    /** How far from the centre the pointer still counts as being over the dot. */
    static constexpr float hoverRadius = 9.0f;

    /** How a reading looks. glow runs from 0 (idle) to 1 (fully lit); warmth from 0 (the
        accent) through 0.5 (amber) to 1 (soft red).
    */
    struct Appearance
    {
        float glow = 0.0f;
        float warmth = 0.0f;
    };

    /** The appearance for a reading of the lifted range against pink, in dB. */
    static Appearance appearanceFor (float airVersusPinkDb) noexcept;

    /** What the range's read-out shows while the pointer is over the dot: "Pink −2.5 dB". */
    juce::String getReadoutText() const;

    /** The value in words, as screen readers and the help text have it: "2.5 dB darker than pink". */
    juce::String getValueText() const;

    /** Called when getReadoutText() has changed. */
    std::function<void()> onReadoutTextChanged;

    void paint (juce::Graphics&) override;
    void parentHierarchyChanged() override;
    void visibilityChanged() override;
    void enablementChanged() override;

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    class AncestorWatcher;
    class ValueInterface;

    bool isOnScreen() const;
    void updateMetering();
    void timerCallback() override;
    void advance (const Metering&, float seconds);
    void updateTexts();
    juce::Colour getLitColour (float warmth) const noexcept;

    Skin& skin;
    MeterSource* const source;
    std::unique_ptr<AncestorWatcher> watcher;

    bool meteringWanted = false;            // whether this has asked the meter for readings
    bool jumpToNextReading = false;         // the first reading after coming on screen is shown at once
    double lastTick = 0.0;                  // millisecond counter at the last frame

    float readingDb = 0.0f;                 // the latest reading,
    bool hasReading = false;                // if there has been one since coming on screen,
    float silentFor = 0.0f;                 // and the seconds since it was last active

    Appearance shown;                       // as it is drawn now,
    Appearance requested;                   // as it was when last repainted,
    float glowStage = 0.0f;                 // and the first of the two smoothing stages its glow goes through

    juce::String readoutText, valueText;
    juce::String announcedText;             // the value screen readers were last told of,
    double lastAnnounced = 0.0;             // and when

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PinkBalanceIndicator)
};

} // namespace creme::ui
