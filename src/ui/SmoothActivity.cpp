#include "SmoothActivity.h"

#include "Metering.h"

#include <cmath>

namespace creme::ui
{
namespace
{
    // Logical pixels
    constexpr float segmentWidth = 7.0f;
    constexpr float segmentHeight = 5.0f;
    constexpr float segmentGap = 3.0f;

    // dB: segment i fills as the amount goes from edges[i] to edges[i + 1].
    constexpr float edges[SmoothActivity::numSegments + 1] = { 0.1f, 0.5f, 1.0f, 2.0f, 3.0f, 4.5f, 6.0f };

    // Seconds
    constexpr float riseTime = 0.02f;
    constexpr float fallTime = 0.3f;
    constexpr float textHold = 0.4f;            // the reading stays in the texts this long after it drops out
    constexpr double textInterval = 250.0;      // milliseconds; the number in the texts changes at most this often
    constexpr double announceInterval = 500.0;  // and screen readers are told of it at most this often

    constexpr float nothingHeldBack = 0.05f;    // dB; less than this is nothing

    const char* const idleTooltip = "Smooth holds back the lift where the track is already bright or harsh. "
                                    "These lights show how much while audio plays.";

    float clamp01 (float x) noexcept    { return juce::jlimit (0.0f, 1.0f, x); }
}

//==============================================================================
class SmoothActivity::ValueInterface final : public juce::AccessibilityTextValueInterface
{
public:
    explicit ValueInterface (SmoothActivity& ownerToUse) : owner (ownerToUse) {}

    bool isReadOnly() const override                        { return true; }
    juce::String getCurrentValueAsString() const override   { return owner.getValueText(); }
    void setValueAsString (const juce::String&) override    {}

private:
    SmoothActivity& owner;
};

//==============================================================================
SmoothActivity::SmoothActivity (Skin& skinToUse, MeterSource* meterSource)
    : MeterView (meterSource),
      skin (skinToUse)
{
    setTitle ("Smooth activity");
    setDescription ("How much lift Smooth is holding back right now, where the track is already bright or harsh.");
    setSize (width, height);
    setVisible (false);         // until Smooth is on

    updateTexts (true);
    announcedText = valueText;
}

SmoothActivity::~SmoothActivity() = default;

std::array<float, SmoothActivity::numSegments> SmoothActivity::segmentsFor (float db) noexcept
{
    std::array<float, numSegments> lit {};

    if (std::isfinite (db))
        for (size_t i = 0; i < numSegments; ++i)
            lit[i] = clamp01 ((db - edges[i]) / (edges[i + 1] - edges[i]));

    return lit;
}

void SmoothActivity::setSmoothAmount (float amount)
{
    amount = clamp01 (amount);

    if (juce::exactlyEqual (amount, smoothAmount))
        return;

    smoothAmount = amount;
    setVisible (amount > 0.0f);     // and so following the meter only while there is something to see
    repaint();
}

//==============================================================================
void SmoothActivity::meterRestarted()
{
    hasReading = false;
    silentFor = 0.0f;
    shownDb = 0.0f;
    painted = {};
    updateTexts (true);
    repaint();
}

void SmoothActivity::meterUpdated (const Metering& metering, float seconds)
{
    const auto active = metering.active && std::isfinite (metering.smoothHeldBackDb);

    if (active)
    {
        readingDb = juce::jlimit (0.0f, 60.0f, metering.smoothHeldBackDb);
        hasReading = true;
        silentFor = 0.0f;
    }
    else
    {
        silentFor += seconds;
    }

    // Like a gain-reduction meter: up at once, back down slowly. With no reading it falls to nothing.
    const auto target = active ? readingDb : 0.0f;
    const auto time = target > shownDb ? riseTime : fallTime;

    shownDb += (target - shownDb) * (1.0f - std::exp (-seconds / time));

    if (std::abs (target - shownDb) < 0.01f)
        shownDb = target;

    // Only the lights are drawn here: they are redrawn when one of them would change.
    const auto lit = segmentsFor (shownDb);
    auto changed = false;

    for (size_t i = 0; i < numSegments; ++i)
        changed = changed || std::abs (lit[i] - painted[i]) > 0.01f
                          || (juce::exactlyEqual (shownDb, target) && ! juce::exactlyEqual (lit[i], painted[i]));

    if (changed)
    {
        painted = lit;
        repaint();
    }

    // The texts catch up at once when the lights have come to rest.
    updateTexts (juce::exactlyEqual (shownDb, target) && shownDb >= nothingHeldBack && juce::String (shownDb, 1) != textAmount);
}

void SmoothActivity::updateTexts (bool force)
{
    const auto now = juce::Time::getMillisecondCounterHiRes();
    const auto reading = hasReading && silentFor < textHold && isFollowingMeter();
    const auto holding = reading && shownDb >= nothingHeldBack;
    const auto kind = holding ? Kind::holding : reading ? Kind::nothing : Kind::idle;

    // A change of kind shows at once; the number changes a few times a second, not at every frame.
    if (! force && kind == textKind && (kind != Kind::holding || now - lastTextUpdate < textInterval))
        return;

    textKind = kind;
    lastTextUpdate = now;

    switch (kind)
    {
        case Kind::holding:
        {
            textAmount = juce::String (shownDb, 1);
            const auto amount = textAmount + juce::String::fromUTF8 ("\xc2\xa0" "dB");
            valueText = "Holding back " + amount;
            tooltipText = "Smooth is holding back " + amount + " of lift where the track is already bright or harsh.";
            break;
        }

        case Kind::nothing:
            valueText = "Holding nothing back";
            tooltipText = "Smooth is holding nothing back right now: the top is not bright or harsh here.";
            break;

        case Kind::idle:
            valueText = "No signal";
            tooltipText = idleTooltip;
            break;
    }

    // Screen readers hear of it now and then.
    if (valueText != announcedText && now - lastAnnounced >= announceInterval)
    {
        lastAnnounced = now;
        announcedText = valueText;

        if (auto* handler = getAccessibilityHandler())
            handler->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
    }
}

//==============================================================================
void SmoothActivity::paint (juce::Graphics& g)
{
    const auto& theme = skin.getTheme();
    const auto rowWidth = segmentWidth * static_cast<float> (numSegments) + segmentGap * static_cast<float> (numSegments - 1);
    const auto left = (static_cast<float> (getWidth()) - rowWidth) * 0.5f;
    const auto top = (static_cast<float> (getHeight()) - segmentHeight) * 0.5f;
    const auto lit = segmentsFor (shownDb);
    const auto accent = skin.getAccent();
    const auto dim = theme.soft.withAlpha (theme.smoothActivityDim);

    for (size_t i = 0; i < numSegments; ++i)
    {
        const juce::Rectangle<float> segment (left + (segmentWidth + segmentGap) * static_cast<float> (i), top, segmentWidth, segmentHeight);

        g.setColour (dim.interpolatedWith (accent, lit[i]).withMultipliedAlpha (smoothAmount));
        g.fillRoundedRectangle (segment, segmentHeight * 0.4f);
    }
}

std::unique_ptr<juce::AccessibilityHandler> SmoothActivity::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (*this,
                                                         juce::AccessibilityRole::label,
                                                         juce::AccessibilityActions(),
                                                         juce::AccessibilityHandler::Interfaces { std::make_unique<ValueInterface> (*this) });
}

} // namespace creme::ui
