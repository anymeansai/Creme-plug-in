#pragma once

#include "Skin.h"

namespace creme::ui
{

/** A switch for one of the on/off parameters, drawn by the Skin.

    A click flips the parameter as one complete gesture, and the switch follows the
    parameter wherever else it is changed from: host automation, a restored session.

    The thumb glides between its two positions. The timer that moves it runs only for
    the fraction of a second the glide takes, and only while the window is on screen.
*/
class ParameterSwitch : public juce::Button,
                        private juce::Timer
{
public:
    ~ParameterSwitch() override;

    void focusGained (FocusChangeType) override;
    void focusLost (FocusChangeType) override;

protected:
    /** The switch is on while the parameter is on or, with onWhenParameterIsOff, while it is off. */
    ParameterSwitch (const juce::String& name, Skin&, juce::AudioProcessorValueTreeState&,
                     const char* parameterId, bool onWhenParameterIsOff = false);

    /** Where the thumb is drawn: 0 off, 1 on. */
    float getThumbPosition() const noexcept     { return position; }

    /** Draws the switch itself, with an outline around it while it holds keyboard focus
        that did not come from a mouse click.
    */
    void drawSwitch (juce::Graphics&, juce::Rectangle<float> area) const;

    /** Called on the message thread whenever the thumb has moved, from here or from the
        host. Not called while the switch is being constructed.
    */
    virtual void thumbMoved() {}

    Skin& skin;

private:
    void parameterChanged (float newValue);
    void moveTo (bool on);
    void setPosition (float newPosition);
    void timerCallback() override;

    const bool inverted;
    bool focusFromKeyboard = false;

    float position;                     // where the thumb is drawn: 0 off, 1 on
    float glideFrom, glideTo;
    juce::uint32 glideStart = 0;

    // Destroyed first, so that no parameter callback can arrive during destruction.
    std::unique_ptr<juce::ParameterAttachment> attachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ParameterSwitch)
};

//==============================================================================
/** The "Smooth" switch, set out like a small knob with its caption underneath: the
    "smooth" parameter.

    The component is larger than what it shows; only the switch and the caption respond
    to the mouse.
*/
class SmoothSwitch final : public ParameterSwitch
{
public:
    SmoothSwitch (Skin&, juce::AudioProcessorValueTreeState&);

    /** Called on the message thread while the switch moves, from here or from the host:
        0 is fully off, 1 fully on. Use it to bring in what the interface wears while
        Smooth is on, in step with the thumb.
    */
    std::function<void (float smoothAmount)> onSmoothAmountChanged;

    float getSmoothAmount() const noexcept      { return getThumbPosition(); }

    /** Positions the component so that the centre of the switch lands on this point of the
        parent, and the caption on the line at this height of the parent.
    */
    void setSwitchCentre (juce::Point<int> centreInParent, int captionCentreYInParent);

    bool hitTest (int x, int y) override;
    void paintButton (juce::Graphics&, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;

private:
    void thumbMoved() override;

    juce::Rectangle<float> getSwitchArea() const noexcept;
    juce::Rectangle<float> getCaptionArea() const;

    float switchCentreY = 0.0f, captionCentreY = 0.0f;      // in the component's own coordinates

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SmoothSwitch)
};

} // namespace creme::ui
