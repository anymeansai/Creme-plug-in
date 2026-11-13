#pragma once

#include "MeterView.h"
#include "Skin.h"

#include <array>

namespace creme::ui
{

/** BALANCE: how bright the air Crème adds sits against a balanced, pink-noise-like top
    for the track (creme::Metering::airVersusPinkDb), shown in words rather than numbers.

    A slim scale runs from DULL on the left to BRIGHT on the right, with the BALANCED zone
    marked in its middle (within 1.5 dB of the balance either way). A marker slides along
    it, and the label of the part it is in lights up:

      - left of the zone, the top is darker than the balance: there is room for more air.
        The marker is plain there, and starts to glow as it nears the zone;
      - in the zone it glows in the accent;
      - right of it the air has gone past the balance: the marker turns warm, amber and
        then a soft red by the end of the scale.

    The scale is not in proportion to decibels: its left part covers -12 to -1.5 dB, the
    zone -1.5 to +1.5 dB and its right part +1.5 to +6 dB, so that the zone sits in the
    middle. Readings beyond the ends stay at the ends.

    With no reading (silence, bypass, no meter) the marker fades out and the words grey;
    a gap in the meter shorter than about a tenth of a second does not show. The number
    itself is only in the tooltip and in what screen readers are told.
*/
class BalanceMeter final : public MeterView,
                           public juce::TooltipClient
{
public:
    /** The meter may be null; the read-out then stays idle. */
    BalanceMeter (Skin&, MeterSource*);
    ~BalanceMeter() override;

    static constexpr int preferredHeight = 48;

    // The scale, in dB against the balance
    static constexpr float scaleLowDb = -12.0f;
    static constexpr float balancedLowDb = -1.5f;
    static constexpr float balancedHighDb = 1.5f;
    static constexpr float scaleHighDb = 6.0f;

    /** Where on the scale a reading sits: 0 at the DULL end, 1 at the BRIGHT end. The
        BALANCED zone runs from zoneStart to zoneEnd.
    */
    static float positionFor (float airVersusPinkDb) noexcept;
    static constexpr float zoneStart = 0.4f;
    static constexpr float zoneEnd = 0.6f;

    enum class State { idle, dull, balanced, bright };

    /** The part of the scale a reading is in. Coming from another part, a reading has to be
        a little way past the edge (hysteresis), so that a reading on an edge does not flicker.
    */
    static State stateFor (float airVersusPinkDb, State previous = State::idle) noexcept;

    /** How the marker looks at a reading. glow runs from 0 (plain) to 1 (fully lit), warmth
        from 0 (the accent) through 0.5 (amber) to 1 (soft red).
    */
    struct Appearance
    {
        float glow = 0.0f;
        float warmth = 0.0f;
    };

    static Appearance appearanceFor (float airVersusPinkDb) noexcept;

    /** What it shows now. */
    State getState() const noexcept                 { return state; }

    /** The reading in words, as screen readers have it: "Room to add air, 2.5 dB under balanced". */
    juce::String getValueText() const               { return valueText; }

    /** One sentence on what it shows, with the number: shown while the pointer rests on it. */
    juce::String getTooltip() override              { return tooltipText; }

    void paint (juce::Graphics&) override;

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    class ValueInterface;

    void meterUpdated (const Metering&, float seconds) override;
    void meterRestarted() override;
    void updateTexts();

    float getScaleLeft() const noexcept;
    float getScaleRight() const noexcept;
    float xForPosition (float position) const noexcept;
    juce::Colour getLitColour (float warmth) const noexcept;

    /** What is drawn, so that it is repainted only when it changes. */
    struct Shown
    {
        float db = 0.0f;                    // the reading the marker shows
        float presence = 0.0f;              // 0 idle (no marker, grey words), 1 reading
        Appearance appearance;
        std::array<float, 3> lit {};        // how lit the DULL, BALANCED and BRIGHT labels are
    };

    Skin& skin;

    float readingDb = 0.0f;                 // the latest reading,
    bool hasReading = false;                // if there has been one since it started following the meter,
    float silentFor = 0.0f;                 // and the seconds since the meter last had one
    bool jumpToNextReading = true;          // the first reading after starting is shown at once
    State state = State::idle;

    Shown shown;                            // as it is now,
    Shown paintedBar, paintedWords;         // and as the scale and the words were last repainted

    juce::String valueText, tooltipText;
    juce::String announcedText;             // the value screen readers were last told of,
    double lastAnnounced = 0.0;             // and when

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BalanceMeter)
};

} // namespace creme::ui
