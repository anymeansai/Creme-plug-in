#pragma once

#include "Skin.h"

namespace creme::ui
{

/** The how-to: a short page of text that covers the controls while it is shown.

    It is drawn on the window's own panel, in the look's type and colours, and has a
    small button that asks for it to be closed. Showing and hiding it is up to the
    owner; hidden, it keeps nothing but its close button.

    At the design size the text fits the page in every look. If it ever does not (a
    stand-in font, say), the mouse wheel and the arrow keys scroll it instead of the
    text being made smaller.
*/
class HelpPanel final : public juce::Component
{
public:
    explicit HelpPanel (Skin&);
    ~HelpPanel() override;

    /** Called when the close button is clicked. */
    std::function<void()> onClose;

    /** Call after the skin's theme has changed: the type, and so the layout, differs. */
    void themeChanged();

    /** Scrolls the text if this is one of the arrow, page, Home and End keys and there is
        something to scroll. Returns true if the key was used.
    */
    bool scrollWithKey (const juce::KeyPress&);

    void paint (juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    class CloseButton;

    void layOutText();
    void forgetLayout();
    float getMaximumScroll();
    void scrollTo (float newOffset);

    Skin& skin;
    std::unique_ptr<CloseButton> closeButton;

    // The text, set out for the current size and look: made when it is first needed.
    juce::GlyphArrangement numerals, text;
    float textBottom = 0.0f;            // where the last line ends, before scrolling
    float lineHeight = 0.0f;
    bool laidOut = false;

    float scrollOffset = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HelpPanel)
};

} // namespace creme::ui
