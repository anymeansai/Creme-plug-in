#pragma once

#include "Skin.h"

namespace creme::ui
{

/** The "Active" label and its switch: the inverse of the "bypass" parameter.

    The thumb glides between its two positions. The timer that moves it runs only for
    the fraction of a second the glide takes, and only while the window is on screen.
*/
class ActiveSwitch final : public juce::Button,
                           private juce::Timer
{
public:
    ActiveSwitch (Skin&, juce::AudioProcessorValueTreeState&);
    ~ActiveSwitch() override;

    /** Called on the message thread while the switch moves, from here or from the host:
        1 is fully active, 0 fully bypassed. Use it to dim what the switch turns off.
    */
    std::function<void (float activeAmount)> onActiveAmountChanged;

    bool isActive() const noexcept              { return getToggleState(); }
    float getActiveAmount() const noexcept      { return position; }

    /** The width that fits the label and the switch. The switch sits at the right-hand end. */
    int getIdealWidth() const;

    void paintButton (juce::Graphics&, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    void focusGained (FocusChangeType) override;
    void focusLost (FocusChangeType) override;

private:
    void moveTo (bool active);
    void setPosition (float newPosition);
    void timerCallback() override;

    Skin& skin;
    bool focusFromKeyboard = false;

    float position = 1.0f;              // where the thumb is drawn: 0 off, 1 on
    float glideFrom = 1.0f, glideTo = 1.0f;
    juce::uint32 glideStart = 0;

    // Destroyed first, so that no parameter callback can arrive during destruction.
    std::unique_ptr<juce::ParameterAttachment> attachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ActiveSwitch)
};

//==============================================================================
/** The small delta that switches the "delta" parameter: on, only what the effect adds is heard.

    Off, it is as quiet as the gear; on, it is lit in the look's accent colour.
*/
class DeltaButton final : public juce::Button
{
public:
    DeltaButton (Skin&, juce::AudioProcessorValueTreeState&);

    void paintButton (juce::Graphics&, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    void focusGained (FocusChangeType) override;
    void focusLost (FocusChangeType) override;

private:
    Skin& skin;
    bool focusFromKeyboard = false;

    // Destroyed first, so that no parameter callback can arrive during destruction.
    std::unique_ptr<juce::ParameterAttachment> attachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DeltaButton)
};

//==============================================================================
/** The small gear that opens the settings menu. */
class SettingsButton final : public juce::Button
{
public:
    explicit SettingsButton (Skin&);

    void paintButton (juce::Graphics&, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    void focusGained (FocusChangeType) override;
    void focusLost (FocusChangeType) override;

private:
    Skin& skin;
    bool focusFromKeyboard = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SettingsButton)
};

} // namespace creme::ui
