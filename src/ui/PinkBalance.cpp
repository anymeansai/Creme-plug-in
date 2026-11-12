#include "PinkBalance.h"

#include "Metering.h"

#include <cmath>
#include <utility>

namespace creme::ui
{
namespace
{
    constexpr int framesPerSecond = 30;

    // Logical pixels
    constexpr float dotRadius = 3.0f;
    constexpr float haloRadius = 8.5f;          // fits the component: the glow fades out before its edges

    // The reading, in dB against pink
    constexpr float fullGlowFrom = -1.0f;       // fully lit from here up,
    constexpr float idleFrom = -9.0f;           // idle from here down
    constexpr float warmFrom = 1.5f;            // past the curve: the accent turns warm from here,
    constexpr float amberAt = 3.0f;             // is amber here,
    constexpr float redAt = 6.0f;               // and a soft red from here up

    // Seconds. The meter drops out in pauses. A gap shorter than holdTime does not show at all;
    // after that the glow fades to the idle state in about 400 ms. It goes through two
    // smoothing stages with these time constants, which starts every change gently.
    constexpr float followTime = 0.05f;         // while there is a reading (which the meter has smoothed already)
    constexpr float holdTime = 0.12f;
    constexpr float fadeTime = 0.08f;           // fading out: 90 % of the way about 430 ms after the reading went
    constexpr float warmthTime = 0.08f;
    constexpr float textHold = 0.4f;            // the value stays in the texts this long after the reading drops out

    constexpr double announceInterval = 500.0;  // milliseconds; screen readers are told of a new value at most this often

    float clamp01 (float x) noexcept            { return juce::jlimit (0.0f, 1.0f, x); }
    float smoothstep (float x) noexcept         { x = clamp01 (x); return x * x * (3.0f - 2.0f * x); }

    juce::Rectangle<float> circle (juce::Point<float> centre, float radius) noexcept
    {
        return { centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f };
    }

    const char* const noSignalText = "No signal";
}

//==============================================================================
/** Tells the indicator when one of the components it sits in is shown or hidden. (Its own
    visibility, and changes to where it sits, it hears about itself.)
*/
class PinkBalanceIndicator::AncestorWatcher final : private juce::ComponentListener
{
public:
    explicit AncestorWatcher (PinkBalanceIndicator& ownerToUse) : owner (ownerToUse)    { watch(); }
    ~AncestorWatcher() override                                                       { unwatch(); }

    /** Call when the indicator has moved to another place in the hierarchy. */
    void rewatch()
    {
        unwatch();
        watch();
    }

private:
    void watch()
    {
        for (auto* c = owner.getParentComponent(); c != nullptr; c = c->getParentComponent())
        {
            c->addComponentListener (this);
            watched.add (c);
        }
    }

    void unwatch()
    {
        for (auto* c : watched)
            c->removeComponentListener (this);

        watched.clear();
    }

    void componentVisibilityChanged (juce::Component&) override      { owner.updateMetering(); }
    void componentBeingDeleted (juce::Component& c) override          { watched.removeAllInstancesOf (&c); }

    PinkBalanceIndicator& owner;
    juce::Array<juce::Component*> watched;

    JUCE_DECLARE_NON_COPYABLE (AncestorWatcher)
};

//==============================================================================
/** The value in words, read-only, for assistive technology. */
class PinkBalanceIndicator::ValueInterface final : public juce::AccessibilityTextValueInterface
{
public:
    explicit ValueInterface (PinkBalanceIndicator& ownerToUse) : owner (ownerToUse) {}

    bool isReadOnly() const override                        { return true; }
    juce::String getCurrentValueAsString() const override   { return owner.getValueText(); }
    void setValueAsString (const juce::String&) override    {}

private:
    PinkBalanceIndicator& owner;
};

//==============================================================================
PinkBalanceIndicator::PinkBalanceIndicator (Skin& skinToUse, MeterSource* meterSource)
    : skin (skinToUse),
      source (meterSource),
      readoutText (noSignalText),
      valueText (noSignalText),
      announcedText (noSignalText)
{
    setTitle ("Pink balance");
    setHelpText (valueText);
    setInterceptsMouseClicks (false, false);
    setWantsKeyboardFocus (false);
    setSize (width, height);

    watcher = std::make_unique<AncestorWatcher> (*this);
}

PinkBalanceIndicator::~PinkBalanceIndicator()
{
    watcher.reset();
    stopTimer();

    if (meteringWanted && source != nullptr)
        source->setMeteringWanted (false);
}

//==============================================================================
PinkBalanceIndicator::Appearance PinkBalanceIndicator::appearanceFor (float airVersusPinkDb) noexcept
{
    if (! std::isfinite (airVersusPinkDb))
        return {};

    const auto db = airVersusPinkDb;

    Appearance appearance;
    appearance.glow = 1.0f - smoothstep ((fullGlowFrom - db) / (fullGlowFrom - idleFrom));
    appearance.warmth = db <= amberAt ? 0.5f * clamp01 ((db - warmFrom) / (amberAt - warmFrom))
                                      : 0.5f + 0.5f * clamp01 ((db - amberAt) / (redAt - amberAt));
    return appearance;
}

juce::String PinkBalanceIndicator::getReadoutText() const   { return readoutText; }
juce::String PinkBalanceIndicator::getValueText() const     { return valueText; }

//==============================================================================
bool PinkBalanceIndicator::isOnScreen() const
{
    // As isShowing(), except that a minimised window still counts: no component is told
    // when one comes back.
    for (auto* c = static_cast<const juce::Component*> (this); c != nullptr; c = c->getParentComponent())
        if (! c->isVisible())
            return false;

    return getPeer() != nullptr;
}

void PinkBalanceIndicator::parentHierarchyChanged()
{
    if (watcher != nullptr)
        watcher->rewatch();

    updateMetering();
}

void PinkBalanceIndicator::visibilityChanged()     { updateMetering(); }
void PinkBalanceIndicator::enablementChanged()     { updateMetering(); }

void PinkBalanceIndicator::updateMetering()
{
    // Disabled, the controls are under the how-to, where nobody sees the glow.
    const auto wanted = source != nullptr && isOnScreen() && isEnabled();

    if (wanted == meteringWanted)
        return;

    meteringWanted = wanted;
    source->setMeteringWanted (wanted);

    // Nothing is kept from before: back on screen, the first reading is shown at once.
    hasReading = false;
    silentFor = 0.0f;
    shown = requested = {};
    glowStage = 0.0f;
    updateTexts();
    repaint();

    if (wanted)
    {
        jumpToNextReading = true;
        lastTick = juce::Time::getMillisecondCounterHiRes();
        startTimerHz (framesPerSecond);
    }
    else
    {
        stopTimer();
    }
}

void PinkBalanceIndicator::timerCallback()
{
    // A window taken off the desktop tells nobody inside it.
    if (source == nullptr || ! isOnScreen() || ! isEnabled())
    {
        updateMetering();
        return;
    }

    const auto now = juce::Time::getMillisecondCounterHiRes();
    const auto seconds = static_cast<float> (juce::jlimit (0.0, 0.1, (now - lastTick) * 0.001));
    lastTick = now;

    advance (source->getMetering(), seconds);
}

void PinkBalanceIndicator::advance (const Metering& metering, float seconds)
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

    // Without a reading the glow holds for a moment, then fades and keeps its colour.
    const auto holding = active || (hasReading && silentFor < holdTime);
    const auto target = holding ? appearanceFor (readingDb) : Appearance { 0.0f, shown.warmth };

    if (std::exchange (jumpToNextReading, false))
    {
        shown = target;
        glowStage = target.glow;
    }
    else
    {
        const auto follow = 1.0f - std::exp (-seconds / (holding ? followTime : fadeTime));

        glowStage += (target.glow - glowStage) * follow;
        shown.glow += (glowStage - shown.glow) * follow;
        shown.warmth += (target.warmth - shown.warmth) * (1.0f - std::exp (-seconds / warmthTime));

        // The last, invisible steps are skipped: it comes to rest exactly where it is going.
        if (std::abs (target.glow - shown.glow) < 0.001f && std::abs (target.glow - glowStage) < 0.001f)
            shown.glow = glowStage = target.glow;

        if (std::abs (target.warmth - shown.warmth) < 0.001f)
            shown.warmth = target.warmth;
    }

    // Only the dot is redrawn, and only when the change would show, or it has come to rest.
    const auto atRest = juce::exactlyEqual (shown.glow, target.glow) && juce::exactlyEqual (shown.warmth, target.warmth);
    const auto moved = std::abs (shown.glow - requested.glow) > 0.002f || std::abs (shown.warmth - requested.warmth) > 0.002f;
    const auto changed = ! juce::exactlyEqual (shown.glow, requested.glow) || ! juce::exactlyEqual (shown.warmth, requested.warmth);

    if (moved || (atRest && changed))
    {
        requested = shown;
        repaint();
    }

    updateTexts();
}

void PinkBalanceIndicator::updateTexts()
{
    juce::String newReadout (noSignalText), newValue (noSignalText);

    // A short gap in the meter does not make the value flicker.
    if (hasReading && silentFor < textHold)
    {
        const auto tenths = juce::roundToInt (readingDb * 10.0f);
        const auto magnitude = juce::String (std::abs (tenths) / 10) + "." + juce::String (std::abs (tenths) % 10) + " dB";
        const auto sign = tenths > 0 ? juce::String ("+")
                        : tenths < 0 ? juce::String::fromUTF8 ("\xe2\x88\x92")      // a true minus sign
                                     : juce::String();

        newReadout = "Pink " + sign + magnitude;
        newValue = tenths == 0 ? juce::String ("On the pink curve")
                               : magnitude + (tenths < 0 ? " darker than pink" : " brighter than pink");
    }

    if (newValue != valueText)
    {
        valueText = newValue;
        setHelpText (valueText);
    }

    // Screen readers hear of it now and then, not at every frame.
    const auto now = juce::Time::getMillisecondCounterHiRes();

    if (valueText != announcedText && now - lastAnnounced >= announceInterval)
    {
        lastAnnounced = now;
        announcedText = valueText;

        if (auto* handler = getAccessibilityHandler())
            handler->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
    }

    if (newReadout != readoutText)
    {
        readoutText = newReadout;

        if (onReadoutTextChanged != nullptr)
            onReadoutTextChanged();
    }
}

//==============================================================================
juce::Colour PinkBalanceIndicator::getLitColour (float warmth) const noexcept
{
    const auto& theme = skin.getTheme();
    const auto w = clamp01 (warmth);

    return w <= 0.5f ? skin.getAccent().interpolatedWith (theme.pinkAmber, w * 2.0f)
                     : theme.pinkAmber.interpolatedWith (theme.pinkRed, w * 2.0f - 1.0f);
}

void PinkBalanceIndicator::paint (juce::Graphics& g)
{
    const auto& theme = skin.getTheme();
    const auto centre = juce::Point<float> (static_cast<float> (getWidth()) * 0.5f, static_cast<float> (getHeight()) * 0.5f);
    const auto glow = clamp01 (shown.glow);
    const auto lit = getLitColour (shown.warmth);

    // The glow around the dot: a Gaussian falloff, bent down to nothing by the edge.
    if (glow > 0.002f)
    {
        constexpr int stops = 10;
        constexpr float spread = 2.0f;      // the falloff's exponent at the edge
        const auto alpha = theme.pinkHalo * glow;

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

    // The dot. Lit, its heart is brighter, as a lamp's is.
    const auto edge = theme.pinkIdle.interpolatedWith (lit, glow);
    const auto heart = edge.interpolatedWith (lit.interpolatedWith (juce::Colours::white, 0.6f), theme.pinkHeart * glow);

    juce::ColourGradient dot (heart, centre, edge, centre.translated (dotRadius, 0.0f), true);
    dot.addColour (0.3, heart);
    dot.addColour (0.7, heart.interpolatedWith (edge, 0.75f));
    g.setGradientFill (dot);
    g.fillEllipse (circle (centre, dotRadius));
}

std::unique_ptr<juce::AccessibilityHandler> PinkBalanceIndicator::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (*this,
                                                         juce::AccessibilityRole::label,
                                                         juce::AccessibilityActions(),
                                                         juce::AccessibilityHandler::Interfaces { std::make_unique<ValueInterface> (*this) });
}

} // namespace creme::ui
