#pragma once

#include "Switch.h"

namespace creme::ui
{

/** The "Active" label and its switch: the inverse of the "bypass" parameter. */
class ActiveSwitch final : public ParameterSwitch
{
public:
    ActiveSwitch (Skin&, juce::AudioProcessorValueTreeState&);

    /** Called on the message thread while the switch moves, from here or from the host:
        1 is fully active, 0 fully bypassed. Use it to dim what the switch turns off.
    */
    std::function<void (float activeAmount)> onActiveAmountChanged;

    bool isActive() const noexcept              { return getToggleState(); }
    float getActiveAmount() const noexcept      { return getThumbPosition(); }

    /** The width that fits the label and the switch. The switch sits at the right-hand end. */
    int getIdealWidth() const;

    void paintButton (juce::Graphics&, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;

private:
    void thumbMoved() override;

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
/** The small question mark that opens and closes the how-to. It is not a parameter.

    Its toggle state says whether the how-to is open, which is when the mark is drawn in
    full ink. Whoever shows the how-to sets it.
*/
class HelpButton final : public juce::Button
{
public:
    explicit HelpButton (Skin&);

    void paintButton (juce::Graphics&, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    void focusGained (FocusChangeType) override;
    void focusLost (FocusChangeType) override;

private:
    Skin& skin;
    bool focusFromKeyboard = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HelpButton)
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
