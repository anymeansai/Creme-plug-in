#include "HeaderControls.h"

#include "Parameters.h"

#include <cmath>

namespace creme::ui
{
namespace
{
    constexpr float labelGap = 8.0f;        // between "ACTIVE" and the switch
    constexpr float focusMargin = 5.0f;     // room for the keyboard-focus outline
    constexpr float gearSize = 16.0f;
    constexpr float deltaSize = 16.0f;      // the triangle, as large as the gear
    constexpr float deltaDiscSize = 22.0f;  // the lit disc behind it when Delta is on
    constexpr int glideMilliseconds = 130;

    const char* const activeText = "ACTIVE";
}

//==============================================================================
ActiveSwitch::ActiveSwitch (Skin& skinToUse, juce::AudioProcessorValueTreeState& state)
    : juce::Button ("Active"), skin (skinToUse)
{
    setTitle ("Active");
    setHelpText ("Turns the effect on or off.");
    setTooltip (getHelpText());     // what a screen reader is given as a button's description
    setToggleable (true);
    setClickingTogglesState (true);
    setToggleState (true, juce::dontSendNotification);
    setWantsKeyboardFocus (true);

    if (auto* bypass = state.getParameter (params::id::bypass))
    {
        attachment = std::make_unique<juce::ParameterAttachment> (*bypass,
                                                                  [this] (float bypassed)
                                                                  {
                                                                      const auto active = bypassed < 0.5f;
                                                                      setToggleState (active, juce::dontSendNotification);
                                                                      moveTo (active);
                                                                  },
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
            attachment->setValueAsCompleteGesture (getToggleState() ? 0.0f : 1.0f);
    };
}

ActiveSwitch::~ActiveSwitch()
{
    stopTimer();
}

void ActiveSwitch::moveTo (bool active)
{
    const auto target = active ? 1.0f : 0.0f;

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

void ActiveSwitch::timerCallback()
{
    const auto elapsed = static_cast<float> (juce::Time::getMillisecondCounter() - glideStart);
    const auto t = juce::jlimit (0.0f, 1.0f, elapsed / static_cast<float> (glideMilliseconds));
    const auto eased = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);     // ease out

    if (t >= 1.0f)
        stopTimer();

    setPosition (glideFrom + (glideTo - glideFrom) * eased);
}

void ActiveSwitch::setPosition (float newPosition)
{
    position = juce::jlimit (0.0f, 1.0f, newPosition);
    repaint();

    if (onActiveAmountChanged != nullptr)
        onActiveAmountChanged (position);
}

int ActiveSwitch::getIdealWidth() const
{
    return juce::roundToInt (std::ceil (skin.getTextWidth (TextRole::switchLabel, activeText)
                                          + labelGap + metrics::switchWidth + focusMargin));
}

void ActiveSwitch::paintButton (juce::Graphics& g, bool, bool)
{
    const auto bounds = getLocalBounds().toFloat();
    const auto switchArea = juce::Rectangle<float> (metrics::switchWidth, metrics::switchHeight)
                                .withCentre ({ bounds.getRight() - focusMargin - metrics::switchWidth * 0.5f, bounds.getCentreY() });

    skin.drawText (g, TextRole::switchLabel, activeText, switchArea.getX() - labelGap, bounds.getCentreY(),
                   juce::Justification::right, skin.getTheme().soft);

    skin.drawSwitch (g, switchArea, position, focusFromKeyboard && hasKeyboardFocus (false));
}

void ActiveSwitch::focusGained (FocusChangeType cause)
{
    focusFromKeyboard = cause != focusChangedByMouseClick;
    juce::Button::focusGained (cause);
}

void ActiveSwitch::focusLost (FocusChangeType cause)
{
    focusFromKeyboard = false;
    juce::Button::focusLost (cause);
}

//==============================================================================
DeltaButton::DeltaButton (Skin& skinToUse, juce::AudioProcessorValueTreeState& state)
    : juce::Button ("Delta"), skin (skinToUse)
{
    setTitle ("Delta");
    setHelpText (juce::String::fromUTF8 ("Hear only what Cr\xc3\xa8me adds"));
    setTooltip (getHelpText());     // what a screen reader is given as a button's description
    setToggleable (true);
    setClickingTogglesState (true);
    setWantsKeyboardFocus (true);

    if (auto* delta = state.getParameter (params::id::delta))
    {
        attachment = std::make_unique<juce::ParameterAttachment> (*delta,
                                                                  [this] (float on)
                                                                  {
                                                                      setToggleState (on >= 0.5f, juce::dontSendNotification);
                                                                  },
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
            attachment->setValueAsCompleteGesture (getToggleState() ? 1.0f : 0.0f);
    };
}

void DeltaButton::paintButton (juce::Graphics& g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    const auto& theme = skin.getTheme();
    const auto centre = getLocalBounds().toFloat().getCentre();
    const auto icon = juce::Rectangle<float> (deltaSize, deltaSize).withCentre (centre);

    if (getToggleState())
    {
        // Lit: a disc in the accent colour, with the triangle in the colour the switch's
        // thumb has on the same accent.
        g.setColour (shouldDrawButtonAsDown ? theme.accent.withMultipliedAlpha (0.8f) : theme.accent);
        g.fillEllipse (juce::Rectangle<float> (deltaDiscSize, deltaDiscSize).withCentre (centre));

        skin.drawDelta (g, icon, theme.switchThumb);
    }
    else
    {
        skin.drawDelta (g, icon, shouldDrawButtonAsDown ? theme.ink.withAlpha (0.8f)
                               : shouldDrawButtonAsHighlighted ? theme.ink
                                                               : theme.soft);
    }

    if (focusFromKeyboard && hasKeyboardFocus (false))
    {
        g.setColour (theme.ink.withAlpha (0.45f));
        g.drawEllipse (juce::Rectangle<float> (deltaDiscSize + 4.5f, deltaDiscSize + 4.5f).withCentre (centre), 1.25f);
    }
}

void DeltaButton::focusGained (FocusChangeType cause)
{
    focusFromKeyboard = cause != focusChangedByMouseClick;
    juce::Button::focusGained (cause);
}

void DeltaButton::focusLost (FocusChangeType cause)
{
    focusFromKeyboard = false;
    juce::Button::focusLost (cause);
}

//==============================================================================
SettingsButton::SettingsButton (Skin& skinToUse)
    : juce::Button ("Settings"), skin (skinToUse)
{
    setTitle ("Settings");
    setHelpText ("Theme and window size.");
    setTooltip (getHelpText());     // what a screen reader is given as a button's description
    setWantsKeyboardFocus (true);
}

void SettingsButton::paintButton (juce::Graphics& g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    const auto& theme = skin.getTheme();
    const auto bounds = getLocalBounds().toFloat();
    const auto colour = shouldDrawButtonAsDown ? theme.ink.withAlpha (0.8f)
                      : shouldDrawButtonAsHighlighted ? theme.ink
                                                      : theme.soft;

    skin.drawGear (g, juce::Rectangle<float> (gearSize, gearSize).withCentre (bounds.getCentre()), colour);

    if (focusFromKeyboard && hasKeyboardFocus (false))
    {
        g.setColour (theme.ink.withAlpha (0.45f));
        g.drawEllipse (juce::Rectangle<float> (gearSize + 7.0f, gearSize + 7.0f).withCentre (bounds.getCentre()), 1.25f);
    }
}

void SettingsButton::focusGained (FocusChangeType cause)
{
    focusFromKeyboard = cause != focusChangedByMouseClick;
    juce::Button::focusGained (cause);
}

void SettingsButton::focusLost (FocusChangeType cause)
{
    focusFromKeyboard = false;
    juce::Button::focusLost (cause);
}

} // namespace creme::ui
