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
    constexpr int glideMilliseconds = 130;

    const char* const activeText = "ACTIVE";
}

//==============================================================================
ActiveSwitch::ActiveSwitch (Skin& skinToUse, juce::AudioProcessorValueTreeState& state)
    : juce::Button ("Active"), skin (skinToUse)
{
    setTitle ("Active");
    setHelpText ("Turns the effect on or off.");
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
SettingsButton::SettingsButton (Skin& skinToUse)
    : juce::Button ("Settings"), skin (skinToUse)
{
    setTitle ("Settings");
    setHelpText ("Theme and window size.");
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
