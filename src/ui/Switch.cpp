#include "Switch.h"

#include "Parameters.h"

#include <cmath>

namespace creme::ui
{
namespace
{
    constexpr int glideMilliseconds = 130;

    // The Smooth switch
    const char* const smoothCaption = "SMOOTH";
    constexpr int smoothWidth = 76;             // of the component: room for the caption in every look
    constexpr int focusMargin = 5;              // above the switch, room for the keyboard-focus outline
    constexpr int captionDepth = 10;            // of the component below the caption's centre line
    constexpr float hitMargin = 4.0f;           // how close to the switch or the caption a click has to be
}

//==============================================================================
ParameterSwitch::ParameterSwitch (const juce::String& name, Skin& skinToUse, juce::AudioProcessorValueTreeState& state,
                                  const char* parameterId, bool onWhenParameterIsOff)
    : juce::Button (name),
      skin (skinToUse),
      inverted (onWhenParameterIsOff),
      position (onWhenParameterIsOff ? 1.0f : 0.0f),
      glideFrom (position),
      glideTo (position)
{
    setToggleable (true);
    setClickingTogglesState (true);
    setToggleState (inverted, juce::dontSendNotification);     // as for a parameter that is off
    setWantsKeyboardFocus (true);

    if (auto* parameter = state.getParameter (parameterId))
    {
        attachment = std::make_unique<juce::ParameterAttachment> (*parameter,
                                                                  [this] (float value) { parameterChanged (value); },
                                                                  state.undoManager);
        attachment->sendInitialUpdate();
    }
    else
    {
        jassertfalse;
    }

    // The button has already flipped its own state by the time this runs.
    onClick = [this]
    {
        if (attachment != nullptr)
            attachment->setValueAsCompleteGesture (getToggleState() != inverted ? 1.0f : 0.0f);
    };
}

ParameterSwitch::~ParameterSwitch()
{
    stopTimer();
}

void ParameterSwitch::parameterChanged (float newValue)
{
    const auto on = (newValue >= 0.5f) != inverted;

    setToggleState (on, juce::dontSendNotification);
    moveTo (on);
}

void ParameterSwitch::moveTo (bool on)
{
    const auto target = on ? 1.0f : 0.0f;

    // Nobody is watching an editor that is not on screen: go straight there.
    if (! isShowing())
    {
        stopTimer();
        glideTo = target;
        setPosition (target);
        return;
    }

    if (std::abs (target - glideTo) < 0.5f && (isTimerRunning() || std::abs (position - target) < 1.0e-3f))
        return;     // already there, or on the way

    glideFrom = position;
    glideTo = target;
    glideStart = juce::Time::getMillisecondCounter();
    startTimerHz (60);
}

void ParameterSwitch::timerCallback()
{
    const auto elapsed = static_cast<float> (juce::Time::getMillisecondCounter() - glideStart);

    // A window that has gone from the screen in the middle of a glide has nobody watching
    // the rest of it: the glide ends here.
    const auto t = isShowing() ? juce::jlimit (0.0f, 1.0f, elapsed / static_cast<float> (glideMilliseconds)) : 1.0f;
    const auto eased = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);     // ease out

    if (t >= 1.0f)
        stopTimer();

    setPosition (glideFrom + (glideTo - glideFrom) * eased);
}

void ParameterSwitch::setPosition (float newPosition)
{
    position = juce::jlimit (0.0f, 1.0f, newPosition);
    repaint();
    thumbMoved();
}

void ParameterSwitch::drawSwitch (juce::Graphics& g, juce::Rectangle<float> area) const
{
    skin.drawSwitch (g, area, position, focusFromKeyboard && hasKeyboardFocus (false));
}

void ParameterSwitch::focusGained (FocusChangeType cause)
{
    focusFromKeyboard = cause != focusChangedByMouseClick;
    juce::Button::focusGained (cause);
}

void ParameterSwitch::focusLost (FocusChangeType cause)
{
    focusFromKeyboard = false;
    juce::Button::focusLost (cause);
}

//==============================================================================
SmoothSwitch::SmoothSwitch (Skin& skinToUse, juce::AudioProcessorValueTreeState& state)
    : ParameterSwitch ("Smooth", skinToUse, state, params::id::smooth)
{
    setTitle ("Smooth");
    setHelpText ("Hold the lift back where the sound is already harsh");
    setTooltip (getHelpText());     // what a screen reader is given as a button's description
}

void SmoothSwitch::thumbMoved()
{
    if (onSmoothAmountChanged != nullptr)
        onSmoothAmountChanged (getThumbPosition());
}

void SmoothSwitch::setSwitchCentre (juce::Point<int> centreInParent, int captionCentreYInParent)
{
    const auto top = centreInParent.y - juce::roundToInt (metrics::largeSwitchHeight * 0.5f) - focusMargin;

    switchCentreY = static_cast<float> (centreInParent.y - top);
    captionCentreY = static_cast<float> (captionCentreYInParent - top);

    setBounds (centreInParent.x - smoothWidth / 2, top, smoothWidth, captionCentreYInParent + captionDepth - top);
}

juce::Rectangle<float> SmoothSwitch::getSwitchArea() const noexcept
{
    return juce::Rectangle<float> (metrics::largeSwitchWidth, metrics::largeSwitchHeight)
               .withCentre ({ static_cast<float> (getWidth()) * 0.5f, switchCentreY });
}

juce::Rectangle<float> SmoothSwitch::getCaptionArea() const
{
    return juce::Rectangle<float> (skin.getTextWidth (TextRole::label, smoothCaption), skin.getType (TextRole::label).capHeight)
               .withCentre ({ static_cast<float> (getWidth()) * 0.5f, captionCentreY });
}

bool SmoothSwitch::hitTest (int x, int y)
{
    const auto point = juce::Point<int> (x, y).toFloat();

    return getSwitchArea().expanded (hitMargin).contains (point)
        || getCaptionArea().expanded (hitMargin).contains (point);
}

void SmoothSwitch::paintButton (juce::Graphics& g, bool, bool)
{
    drawSwitch (g, getSwitchArea());

    // The caption, exactly as the knobs have theirs.
    skin.drawText (g, TextRole::label, smoothCaption, static_cast<float> (getWidth()) * 0.5f, captionCentreY,
                   juce::Justification::horizontallyCentred, skin.getTheme().soft);
}

} // namespace creme::ui
