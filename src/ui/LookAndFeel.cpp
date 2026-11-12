#include "LookAndFeel.h"

#include "Knob.h"
#include "RangeSlider.h"

#include <cmath>

namespace creme::ui
{
namespace
{
    // Settings menu, in logical pixels. The menu window is larger than the panel it
    // shows by metrics::menuMargin on every side, which is where the shadow goes.
    constexpr int menuItemHeight = 27;
    constexpr int menuHeaderHeight = 25;
    constexpr int menuSeparatorHeight = 11;
    constexpr int menuMinimumPanelWidth = 176;
    constexpr float menuTextLeft = 34.0f;       // from the panel's left edge; the tick sits before it
    constexpr float menuTextRight = 22.0f;
    constexpr float menuHeaderLeft = 34.0f;     // from the panel's left edge: in line with the items

    int menuBorder() noexcept
    {
        return metrics::menuMargin + metrics::menuPadding;
    }

    /** The width JUCE should give an item so that the panel ends up panelWidth wide. */
    int itemWidthForPanel (float contentWidth) noexcept
    {
        const auto panelWidth = juce::jmax (menuMinimumPanelWidth, juce::roundToInt (std::ceil (contentWidth)));
        return panelWidth + 2 * metrics::menuMargin - 2 * menuBorder();
    }

    /** The fields in which a value is typed: a knob's, and the range's for one of its edges. */
    bool isValueField (const juce::TextEditor& editor) noexcept
    {
        const auto* parent = editor.getParentComponent();

        return dynamic_cast<const ValueBox*> (parent) != nullptr
            || dynamic_cast<const RangeSlider*> (parent) != nullptr;
    }
}

CremeLookAndFeel::CremeLookAndFeel()
{
    updateColours();
}

CremeLookAndFeel::~CremeLookAndFeel() = default;

void CremeLookAndFeel::setTheme (ThemeId id)
{
    skin.setTheme (id);
    updateColours();
}

void CremeLookAndFeel::setSmoothAmount (float amount)
{
    skin.setSmoothAmount (amount);
    updateColours();
}

void CremeLookAndFeel::updateColours()
{
    const auto& theme = skin.getTheme();
    const auto none = juce::Colours::transparentBlack;

    setColour (juce::ResizableWindow::backgroundColourId, theme.panelBottom);

    setColour (juce::Label::textColourId, theme.ink);
    setColour (juce::Label::textWhenEditingColourId, theme.ink);
    setColour (juce::Label::backgroundColourId, none);
    setColour (juce::Label::backgroundWhenEditingColourId, none);
    setColour (juce::Label::outlineColourId, none);
    setColour (juce::Label::outlineWhenEditingColourId, none);

    setColour (juce::TextEditor::textColourId, theme.ink);
    setColour (juce::TextEditor::backgroundColourId, none);
    setColour (juce::TextEditor::outlineColourId, none);
    setColour (juce::TextEditor::focusedOutlineColourId, none);
    setColour (juce::TextEditor::shadowColourId, none);
    setColour (juce::TextEditor::highlightColourId, skin.getAccent().withAlpha (0.38f));
    setColour (juce::TextEditor::highlightedTextColourId, theme.ink);
    setColour (juce::CaretComponent::caretColourId, theme.ink);

    // A translucent menu colour lets the menu window have rounded corners and a soft shadow.
    setColour (juce::PopupMenu::backgroundColourId, none);
    setColour (juce::PopupMenu::textColourId, theme.ink);
    setColour (juce::PopupMenu::headerTextColourId, theme.soft);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, skin.getMenuHighlight());
    setColour (juce::PopupMenu::highlightedTextColourId, theme.ink);
}

//==============================================================================
void CremeLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                                         float sliderPosProportional, float rotaryStartAngle, float rotaryEndAngle,
                                         juce::Slider& slider)
{
    if (auto* knob = dynamic_cast<KnobSlider*> (&slider))
    {
        const auto centre = knob->getRingCentre();

        skin.drawKnob (g, centre, knob->getKnobSize(), sliderPosProportional,
                       rotaryStartAngle, rotaryEndAngle, knob->getGlowLevel(), knob->shouldShowFocus());

        skin.drawText (g, TextRole::label, knob->getCaption(), centre.x, knob->getCaptionCentreY(),
                       juce::Justification::horizontallyCentred, skin.getTheme().soft);
        return;
    }

    juce::LookAndFeel_V4::drawRotarySlider (g, x, y, width, height, sliderPosProportional,
                                            rotaryStartAngle, rotaryEndAngle, slider);
}

juce::Label* CremeLookAndFeel::createSliderTextBox (juce::Slider& slider)
{
    if (auto* knob = dynamic_cast<KnobSlider*> (&slider))
    {
        const auto role = knob->getKnobSize() == KnobSize::large ? TextRole::valueLarge : TextRole::value;

        auto* box = new ValueBox (role);
        box->setFont (skin.getType (role).font);   // also the font of the editor that opens on a double-click
        return box;
    }

    return juce::LookAndFeel_V4::createSliderTextBox (slider);
}

juce::Slider::SliderLayout CremeLookAndFeel::getSliderLayout (juce::Slider& slider)
{
    if (auto* knob = dynamic_cast<KnobSlider*> (&slider))
    {
        juce::Slider::SliderLayout layout;
        layout.sliderBounds = slider.getLocalBounds();
        layout.textBoxBounds = knob->getValueBoxBounds();
        return layout;
    }

    return juce::LookAndFeel_V4::getSliderLayout (slider);
}

void CremeLookAndFeel::drawLabel (juce::Graphics& g, juce::Label& label)
{
    if (auto* box = dynamic_cast<ValueBox*> (&label))
    {
        if (! label.isBeingEdited())
            skin.drawText (g, box->getRole(), label.getText(),
                           static_cast<float> (label.getWidth()) * 0.5f,
                           static_cast<float> (label.getHeight()) * 0.5f,
                           juce::Justification::horizontallyCentred, skin.getTheme().ink);
        return;
    }

    juce::LookAndFeel_V4::drawLabel (g, label);
}

void CremeLookAndFeel::fillTextEditorBackground (juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    if (! isValueField (editor))
    {
        juce::LookAndFeel_V4::fillTextEditorBackground (g, width, height, editor);
        return;
    }

    // A quiet field behind the text while a value is being typed.
    const auto& theme = skin.getTheme();
    const auto line = Skin::snapToPixels (g, 1.0f);
    const auto field = juce::Rectangle<float> (static_cast<float> (width), static_cast<float> (height))
                           .withSizeKeepingCentre (juce::jmin (static_cast<float> (width), 104.0f), static_cast<float> (height))
                           .reduced (line * 0.5f);
    const auto radius = juce::jmin (6.0f, field.getHeight() * 0.3f);

    g.setColour (theme.ink.withAlpha (0.06f));
    g.fillRoundedRectangle (field, radius);
    g.setColour (skin.getAccent());
    g.drawRoundedRectangle (field, radius, line);
}

void CremeLookAndFeel::drawTextEditorOutline (juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    if (! isValueField (editor))
        juce::LookAndFeel_V4::drawTextEditorOutline (g, width, height, editor);
}

//==============================================================================
juce::Font CremeLookAndFeel::getPopupMenuFont()
{
    return skin.getType (TextRole::menuItem).font;
}

void CremeLookAndFeel::drawPopupMenuBackgroundWithOptions (juce::Graphics& g, int width, int height,
                                                           const juce::PopupMenu::Options&)
{
    skin.drawMenuBackground (g, juce::Rectangle<float> (static_cast<float> (width), static_cast<float> (height)));
}

void CremeLookAndFeel::drawPopupMenuItemWithOptions (juce::Graphics& g, const juce::Rectangle<int>& area,
                                                     bool isHighlighted, const juce::PopupMenu::Item& item,
                                                     const juce::PopupMenu::Options&)
{
    const auto& theme = skin.getTheme();
    const auto row = area.toFloat().reduced (static_cast<float> (metrics::menuMargin), 0.0f);

    if (item.isSeparator)
    {
        const auto line = Skin::snapToPixels (g, 1.0f);
        g.setColour (theme.menuEdge);
        g.fillRect (row.getX() + 1.0f, std::floor (row.getCentreY()), row.getWidth() - 2.0f, line);
        return;
    }

    if (isHighlighted && item.isEnabled)
    {
        g.setColour (skin.getMenuHighlight());
        g.fillRoundedRectangle (row.reduced (4.0f, 1.0f), juce::jlimit (2.0f, 6.0f, theme.menuRadius - 3.0f));
    }

    if (item.isTicked)
        skin.drawCheckMark (g, { row.getX() + 13.0f, row.getCentreY() - 6.0f, 12.0f, 12.0f }, theme.ink);

    skin.drawText (g, TextRole::menuItem, item.text, row.getX() + menuTextLeft, row.getCentreY(),
                   juce::Justification::left, item.isEnabled ? theme.ink : theme.soft);
}

void CremeLookAndFeel::drawPopupMenuSectionHeaderWithOptions (juce::Graphics& g, const juce::Rectangle<int>& area,
                                                              const juce::String& sectionName,
                                                              const juce::PopupMenu::Options&)
{
    // JUCE gives a header the row less the menu's border at either end, so this area starts
    // menuPadding inside the panel.
    const auto row = area.toFloat();

    skin.drawText (g, TextRole::menuHeader, sectionName,
                   row.getX() - static_cast<float> (metrics::menuPadding) + menuHeaderLeft, row.getCentreY() + 1.5f,
                   juce::Justification::left, skin.getTheme().soft);
}

void CremeLookAndFeel::getIdealPopupMenuItemSizeWithOptions (const juce::String& text, bool isSeparator, int,
                                                             int& idealWidth, int& idealHeight,
                                                             const juce::PopupMenu::Options&)
{
    if (isSeparator)
    {
        idealWidth = itemWidthForPanel (0.0f);
        idealHeight = menuSeparatorHeight;
        return;
    }

    idealWidth = itemWidthForPanel (menuTextLeft + skin.getTextWidth (TextRole::menuItem, text) + menuTextRight);
    idealHeight = menuItemHeight;
}

void CremeLookAndFeel::getIdealPopupMenuSectionHeaderSizeWithOptions (const juce::String& text, int,
                                                                      int& idealWidth, int& idealHeight,
                                                                      const juce::PopupMenu::Options&)
{
    idealWidth = itemWidthForPanel (menuHeaderLeft + skin.getTextWidth (TextRole::menuHeader, text) + menuTextRight);
    idealHeight = menuHeaderHeight;
}

int CremeLookAndFeel::getPopupMenuBorderSizeWithOptions (const juce::PopupMenu::Options&)
{
    return menuBorder();
}

void CremeLookAndFeel::preparePopupMenuWindow (juce::Component& window)
{
    // Inside the editor the menu is an ordinary child component, so it can always be
    // translucent, even where the desktop itself cannot composite windows.
    if (window.getParentComponent() != nullptr)
        window.setOpaque (false);
}

void CremeLookAndFeel::drawResizableFrame (juce::Graphics&, int, int, const juce::BorderSize<int>&)
{
    // JUCE draws this frame over a menu that is shown inside a component. The menu's
    // background already has its own edge, and nothing else in the editor uses the frame.
}

//==============================================================================
void CremeLookAndFeel::drawCornerResizer (juce::Graphics& g, int width, int height, bool isMouseOver, bool isMouseDragging)
{
    skin.drawResizeGrip (g, juce::Rectangle<float> (static_cast<float> (width), static_cast<float> (height)),
                         isMouseOver || isMouseDragging);
}

} // namespace creme::ui
