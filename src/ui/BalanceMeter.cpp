#include "BalanceMeter.h"

#include "Metering.h"

#include <cmath>
#include <utility>

namespace creme::ui
{
namespace
{
    // Layout inside the component, logical pixels
    constexpr float scaleInset = 14.0f;         // from the left and right edges to the ends of the scale: as the range's track
    constexpr float captionCentreY = 8.0f;
    constexpr float barCentreY = 25.0f;
    constexpr float barThickness = 3.0f;
    constexpr float zoneHeight = 11.0f;
    constexpr float markerRadius = 4.5f;
    constexpr float rimWidth = 1.5f;            // around the marker, in the colour of a switch's thumb
    constexpr float haloRadius = 13.0f;
    constexpr float labelCentreY = 41.0f;

    const char* const caption = "BALANCE";
    const char* const labels[] = { "DULL", "BALANCED", "BRIGHT" };

    // The reading, in dB against the balance
    constexpr float plainFrom = -9.0f;          // the marker is plain from here down, and glows fully from the zone up
    constexpr float amberAt = 3.0f;             // past the zone it turns warm: amber here,
    constexpr float redAt = 6.0f;               // and a soft red from here up
    constexpr float hysteresis = 0.2f;          // how far past an edge a reading has to go to change the part it is in

    // Seconds. The meter drops out in pauses. A gap shorter than holdTime does not show at all;
    // after that the marker fades out where it is, in about 400 ms.
    constexpr float followTime = 0.05f;         // the marker following the reading (which the meter has smoothed already)
    constexpr float fadeInTime = 0.05f;
    constexpr float fadeOutTime = 0.12f;
    constexpr float litTime = 0.08f;            // a label lighting up or going out
    constexpr float holdTime = 0.12f;           // (the texts hold the reading as long)

    constexpr double announceInterval = 500.0;  // milliseconds; screen readers are told of a new value at most this often

    const char* const explanation = "How bright the range you lift is against a balanced, pink-noise-like top for this track";

    float clamp01 (float x) noexcept            { return juce::jlimit (0.0f, 1.0f, x); }
    float smoothstep (float x) noexcept         { x = clamp01 (x); return x * x * (3.0f - 2.0f * x); }
    float follow (float seconds, float timeConstant) noexcept   { return 1.0f - std::exp (-seconds / timeConstant); }

    /** Moves value towards target, and puts it there once the rest of the way would not show. */
    void approach (float& value, float target, float amount, float closeEnough) noexcept
    {
        value += (target - value) * amount;

        if (std::abs (target - value) < closeEnough)
            value = target;
    }

    juce::Rectangle<float> circle (juce::Point<float> centre, float radius) noexcept
    {
        return { centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f };
    }

    /** "2.5 dB": the size of a reading, to the nearest half decibel. The space does not break. */
    juce::String halfDecibels (float db)
    {
        const auto halves = juce::roundToInt (std::abs (db) * 2.0f);
        return juce::String (halves / 2) + (halves % 2 != 0 ? ".5" : ".0") + juce::String::fromUTF8 ("\xc2\xa0" "dB");
    }

    size_t labelIndex (BalanceMeter::State state) noexcept
    {
        switch (state)
        {
            case BalanceMeter::State::dull:      return 0;
            case BalanceMeter::State::balanced:  return 1;
            case BalanceMeter::State::bright:    return 2;
            case BalanceMeter::State::idle:      break;
        }

        return 3;
    }
}

//==============================================================================
/** The value in words, read-only, for assistive technology. */
class BalanceMeter::ValueInterface final : public juce::AccessibilityTextValueInterface
{
public:
    explicit ValueInterface (BalanceMeter& ownerToUse) : owner (ownerToUse) {}

    bool isReadOnly() const override                        { return true; }
    juce::String getCurrentValueAsString() const override   { return owner.getValueText(); }
    void setValueAsString (const juce::String&) override    {}

private:
    BalanceMeter& owner;
};

//==============================================================================
BalanceMeter::BalanceMeter (Skin& skinToUse, MeterSource* meterSource)
    : MeterView (meterSource),
      skin (skinToUse)
{
    setTitle ("Balance");
    setDescription (juce::String (explanation) + ".");       // what it shows; the help says what to do with it
    setHelpText (juce::String::fromUTF8 ("Stop turning Cr\xc3\xa8me up when it reads balanced; past it the top is getting harsh."));

    updateTexts();
    announcedText = valueText;
}

BalanceMeter::~BalanceMeter() = default;

//==============================================================================
float BalanceMeter::positionFor (float db) noexcept
{
    if (! std::isfinite (db))
        return 0.0f;

    if (db < balancedLowDb)
        return zoneStart * clamp01 ((db - scaleLowDb) / (balancedLowDb - scaleLowDb));

    if (db <= balancedHighDb)
        return zoneStart + (zoneEnd - zoneStart) * (db - balancedLowDb) / (balancedHighDb - balancedLowDb);

    return zoneEnd + (1.0f - zoneEnd) * clamp01 ((db - balancedHighDb) / (scaleHighDb - balancedHighDb));
}

BalanceMeter::State BalanceMeter::stateFor (float db, State previous) noexcept
{
    if (! std::isfinite (db))
        return State::idle;

    // The zone is a little wider for a reading already in it, and a little narrower on the
    // side a reading comes from.
    auto low = balancedLowDb;
    auto high = balancedHighDb;

    switch (previous)
    {
        case State::balanced:   low -= hysteresis; high += hysteresis; break;
        case State::dull:       low += hysteresis; break;
        case State::bright:     high -= hysteresis; break;
        case State::idle:       break;
    }

    return db < low ? State::dull : db > high ? State::bright : State::balanced;
}

BalanceMeter::Appearance BalanceMeter::appearanceFor (float db) noexcept
{
    if (! std::isfinite (db))
        return {};

    Appearance appearance;
    appearance.glow = 1.0f - smoothstep ((balancedLowDb - db) / (balancedLowDb - plainFrom));
    appearance.warmth = db <= amberAt ? 0.5f * clamp01 ((db - balancedHighDb) / (amberAt - balancedHighDb))
                                      : 0.5f + 0.5f * clamp01 ((db - amberAt) / (redAt - amberAt));
    return appearance;
}

//==============================================================================
void BalanceMeter::meterRestarted()
{
    hasReading = false;
    silentFor = 0.0f;
    jumpToNextReading = true;
    state = State::idle;
    shown = paintedBar = paintedWords = {};
    updateTexts();
    repaint();
}

void BalanceMeter::meterUpdated (const Metering& metering, float seconds)
{
    const auto active = metering.active && std::isfinite (metering.airVersusPinkDb);

    if (active)
    {
        readingDb = juce::jlimit (-60.0f, 60.0f, metering.airVersusPinkDb);
        hasReading = true;
        silentFor = 0.0f;
    }
    else
    {
        silentFor += seconds;
    }

    // Without a reading the marker holds for a moment, then fades out where it is.
    const auto holding = hasReading && silentFor < holdTime;

    if (holding && std::exchange (jumpToNextReading, false))
    {
        shown.db = readingDb;
        shown.presence = 1.0f;
        state = stateFor (shown.db);

        for (size_t i = 0; i < shown.lit.size(); ++i)
            shown.lit[i] = i == labelIndex (state) ? 1.0f : 0.0f;
    }
    else
    {
        if (holding)
            approach (shown.db, readingDb, follow (seconds, followTime), 0.01f);

        approach (shown.presence, holding ? 1.0f : 0.0f, follow (seconds, holding ? fadeInTime : fadeOutTime), 0.002f);
        state = holding ? stateFor (shown.db, state) : State::idle;

        for (size_t i = 0; i < shown.lit.size(); ++i)
            approach (shown.lit[i], i == labelIndex (state) ? 1.0f : 0.0f, follow (seconds, litTime), 0.002f);
    }

    shown.appearance = appearanceFor (shown.db);

    // The scale is redrawn only when the marker (or the zone, which brightens while the marker
    // is in it) would change, the words only when they would, and each once more when it has
    // come to rest.
    const auto atRest = [] (float x) { return juce::exactlyEqual (x, 0.0f) || juce::exactlyEqual (x, 1.0f); };

    const auto barChanged = std::abs (xForPosition (positionFor (shown.db)) - xForPosition (positionFor (paintedBar.db))) > 0.2f
                         || std::abs (shown.presence - paintedBar.presence) > 0.004f
                         || std::abs (shown.appearance.glow - paintedBar.appearance.glow) > 0.004f
                         || std::abs (shown.appearance.warmth - paintedBar.appearance.warmth) > 0.004f
                         || std::abs (shown.lit[1] - paintedBar.lit[1]) > 0.01f;
    const auto barDiffers = ! juce::exactlyEqual (shown.db, paintedBar.db) || ! juce::exactlyEqual (shown.presence, paintedBar.presence)
                         || ! juce::exactlyEqual (shown.lit[1], paintedBar.lit[1]);
    const auto barAtRest = (! holding || juce::exactlyEqual (shown.db, readingDb)) && atRest (shown.presence) && atRest (shown.lit[1]);

    if (barChanged || (barAtRest && barDiffers))
    {
        repaint (getLocalBounds().withTop (juce::roundToInt (barCentreY - haloRadius) - 1)
                                 .withBottom (juce::roundToInt (barCentreY + haloRadius) + 1));
        paintedBar = shown;
    }

    auto wordsChanged = std::abs (shown.presence - paintedWords.presence) > 0.01f;
    auto wordsDiffer = ! juce::exactlyEqual (shown.presence, paintedWords.presence);
    auto wordsAtRest = atRest (shown.presence);

    for (size_t i = 0; i < shown.lit.size(); ++i)
    {
        wordsChanged = wordsChanged || std::abs (shown.lit[i] - paintedWords.lit[i]) > 0.01f;
        wordsDiffer = wordsDiffer || ! juce::exactlyEqual (shown.lit[i], paintedWords.lit[i]);
        wordsAtRest = wordsAtRest && atRest (shown.lit[i]);
    }

    if (wordsChanged || (wordsAtRest && wordsDiffer))
    {
        repaint (getLocalBounds().withBottom (juce::roundToInt (captionCentreY + 8.0f)));
        repaint (getLocalBounds().withTop (juce::roundToInt (labelCentreY - 7.0f)));
        paintedWords = shown;
    }

    updateTexts();
}

//==============================================================================
void BalanceMeter::updateTexts()
{
    juce::String newValue ("No signal");
    juce::String newTooltip = juce::String (explanation) + ". It reads while audio plays.";

    // A short gap in the meter does not make the texts flicker: the state holds through it.
    if (state != State::idle)
    {
        const auto amount = halfDecibels (shown.db);
        const auto under = shown.db < 0.0f;

        switch (state)
        {
            case State::dull:
                newValue = "Room for more: " + amount + " under balanced";
                newTooltip = juce::String (explanation) + ": " + amount + " under, room to add more.";
                break;

            case State::balanced:
                newValue = "Balanced";
                newTooltip = juce::String (explanation)
                           + (juce::roundToInt (std::abs (shown.db) * 2.0f) == 0 ? juce::String (": right on it, balanced.")
                                                                                 : ": " + amount + (under ? " under" : " over") + ", balanced.");
                break;

            case State::bright:
                newValue = "Too bright: " + amount + " over balanced";
                newTooltip = juce::String (explanation) + ": " + amount + " over, the top is getting harsh.";
                break;

            case State::idle:
                break;
        }
    }

    tooltipText = newTooltip;

    if (newValue == valueText)
        return;

    valueText = newValue;

    // Screen readers hear of it now and then, not at every frame.
    const auto now = juce::Time::getMillisecondCounterHiRes();

    if (valueText != announcedText && now - lastAnnounced >= announceInterval)
    {
        lastAnnounced = now;
        announcedText = valueText;

        if (auto* handler = getAccessibilityHandler())
            handler->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
    }
}

//==============================================================================
float BalanceMeter::getScaleLeft() const noexcept   { return scaleInset; }
float BalanceMeter::getScaleRight() const noexcept  { return juce::jmax (scaleInset + 1.0f, static_cast<float> (getWidth()) - scaleInset); }

float BalanceMeter::xForPosition (float position) const noexcept
{
    return getScaleLeft() + (getScaleRight() - getScaleLeft()) * clamp01 (position);
}

juce::Colour BalanceMeter::getLitColour (float warmth) const noexcept
{
    const auto& theme = skin.getTheme();
    const auto w = clamp01 (warmth);

    return w <= 0.5f ? skin.getAccent().interpolatedWith (theme.balanceAmber, w * 2.0f)
                     : theme.balanceAmber.interpolatedWith (theme.balanceRed, w * 2.0f - 1.0f);
}

void BalanceMeter::paint (juce::Graphics& g)
{
    const auto& theme = skin.getTheme();
    const auto presence = clamp01 (shown.presence);
    const auto words = 0.5f + 0.5f * presence;         // the words are greyed while there is no reading
    const auto left = getScaleLeft();
    const auto right = getScaleRight();
    const auto line = Skin::snapToPixels (g, 1.0f);

    skin.drawText (g, TextRole::label, caption, static_cast<float> (getWidth()) * 0.5f, captionCentreY,
                   juce::Justification::horizontallyCentred, theme.soft.withMultipliedAlpha (words));

    // The scale
    g.setColour (theme.track);
    g.fillRoundedRectangle (left - barThickness * 0.5f, barCentreY - barThickness * 0.5f,
                            right - left + barThickness, barThickness, barThickness * 0.5f);

    // The balanced zone, which brightens while the marker is in it
    const auto zoneLeft = xForPosition (zoneStart);
    const auto zoneRight = xForPosition (zoneEnd);
    const juce::Rectangle<float> zone (zoneLeft, barCentreY - zoneHeight * 0.5f, zoneRight - zoneLeft, zoneHeight);

    g.setColour (skin.getAccent().withAlpha (theme.balanceZone + (theme.balanceZoneLit - theme.balanceZone) * shown.lit[1] * presence));
    g.fillRoundedRectangle (zone, zoneHeight * 0.5f);
    g.setColour (theme.soft.withAlpha (theme.balanceZoneEdge));
    g.drawRoundedRectangle (zone.reduced (line * 0.5f), zoneHeight * 0.5f - line * 0.5f, line);

    // The marker
    if (presence > 0.002f)
    {
        const auto glow = clamp01 (shown.appearance.glow);
        const auto lit = getLitColour (shown.appearance.warmth);
        const auto colour = theme.soft.interpolatedWith (lit, glow);
        const juce::Point<float> centre (xForPosition (positionFor (shown.db)), barCentreY);

        // The scale fills up to it.
        g.setColour (colour.withAlpha (theme.balanceFill * presence));
        g.fillRoundedRectangle (left - barThickness * 0.5f, barCentreY - barThickness * 0.5f,
                                centre.x - left + barThickness * 0.5f, barThickness, barThickness * 0.5f);

        // The glow around it: a Gaussian falloff, bent down to nothing by the edge.
        if (glow > 0.002f)
        {
            constexpr int stops = 10;
            constexpr float spread = 2.0f;      // the falloff's exponent at the edge
            const auto alpha = theme.balanceHalo * glow * presence;

            juce::ColourGradient halo (lit.withAlpha (alpha), centre, lit.withAlpha (0.0f), centre.translated (haloRadius, 0.0f), true);

            for (int i = 1; i < stops; ++i)
            {
                const auto position = static_cast<float> (i) / static_cast<float> (stops);
                const auto falloff = std::exp (-spread * position * position) - std::exp (-spread) * position;
                halo.addColour (static_cast<double> (position), lit.withAlpha (alpha * juce::jmax (0.0f, falloff)));
            }

            g.setGradientFill (halo);
            g.fillEllipse (circle (centre, haloRadius));
        }

        // A rim like a switch's thumb sets it off from the zone; lit, its heart is brighter, as a lamp's is.
        g.setColour (theme.switchThumb.withAlpha (presence));
        g.fillEllipse (circle (centre, markerRadius + rimWidth));

        const auto heart = colour.interpolatedWith (lit.interpolatedWith (juce::Colours::white, 0.6f), theme.balanceHeart * glow);

        juce::ColourGradient dot (heart.withMultipliedAlpha (presence), centre,
                                  colour.withMultipliedAlpha (presence), centre.translated (markerRadius, 0.0f), true);
        dot.addColour (0.3, heart.withMultipliedAlpha (presence));
        dot.addColour (0.7, heart.interpolatedWith (colour, 0.75f).withMultipliedAlpha (presence));
        g.setGradientFill (dot);
        g.fillEllipse (circle (centre, markerRadius));
    }

    // DULL, BALANCED and BRIGHT, the one the marker is in lit
    const juce::Justification placement[] = { juce::Justification::left, juce::Justification::horizontallyCentred, juce::Justification::right };
    const float labelX[] = { left - barThickness * 0.5f, (zoneLeft + zoneRight) * 0.5f, right + barThickness * 0.5f };

    for (size_t i = 0; i < std::size (labels); ++i)
        skin.drawText (g, TextRole::tick, labels[i], labelX[i], labelCentreY, placement[i],
                       theme.soft.interpolatedWith (theme.ink, clamp01 (shown.lit[i])).withMultipliedAlpha (words));
}

std::unique_ptr<juce::AccessibilityHandler> BalanceMeter::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (*this,
                                                         juce::AccessibilityRole::label,
                                                         juce::AccessibilityActions(),
                                                         juce::AccessibilityHandler::Interfaces { std::make_unique<ValueInterface> (*this) });
}

} // namespace creme::ui
