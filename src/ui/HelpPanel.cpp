#include "HelpPanel.h"

#include <cmath>
#include <iterator>
#include <vector>

namespace creme::ui
{
namespace
{
    // Layout inside the panel, logical pixels
    constexpr float marginX = 24.0f;            // as the window's own
    constexpr float headingCentreY = 28.0f;
    constexpr float textTop = 56.0f;            // top of the first line
    constexpr float textIndent = 22.0f;         // the text starts this far in; the numbers hang before it
    constexpr float numeralGap = 7.0f;          // between a number and its text
    constexpr float lineSpacing = 1.5f;         // line height, in ems
    constexpr float stepSpacing = 0.6f;         // between two steps, in lines
    constexpr float narrowestColumn = 0.72f;    // of the full width: as far as a step's lines are drawn in to even them out
    constexpr float bottomMargin = 20.0f;
    constexpr int closeButtonSize = 28;         // as the buttons in the header
    constexpr float crossSize = 10.0f;
    constexpr float wheelStep = 80.0f;          // per unit of wheel movement

    const char* const heading = "HOW TO USE";

    /** One paragraph: its lead-in, in the stronger weight, and the rest. UTF-8: \xe2\x80\x93
        is an en dash, and \xc2\xa0 a space that a line never breaks at.
    */
    struct Step { const char* lead; const char* rest; };

    /** What Crème does, before the steps: the parallel "crushed top" technique, in one plug-in. */
    constexpr Step intro =
    {
        "No parallel bus needed.",
        "Cr\xc3\xa8me takes the top of the track, crushes its spiky peaks like a very fast limiter and "
        "blends that smooth copy under the original: the top gets fuller and silkier, not harsher, "
        "and the transients stay as they were."
    };

    constexpr Step steps[] =
    {
        { "Put it last,",
          "after compression and de-essing, on any track, a bus or the master." },
        { "Set the Range on CREAM",
          "(4\xe2\x80\x93" "16\xc2\xa0kHz) for a silky top, or move the low handle up to AIR "
          "(10\xe2\x80\x93" "20\xc2\xa0kHz) for air only. A click on a chip under the scale sets its "
          "zone; the upper mids, presence and brilliance are there too." },
        { "Use little.",
          "10\xe2\x80\x93" "20\xc2\xa0% (1\xe2\x80\x93" "2\xc2\xa0" "dB) on a mix or master, "
          "15\xe2\x80\x93" "30\xc2\xa0% on a vocal or one instrument. 100\xc2\xa0% is a lot: about 18\xc2\xa0" "dB." },
        { "Watch BALANCE:",
          "stop turning up once it reads BALANCED; past it the top is getting harsh." },
        { "Turn Smooth on",
          "for a rounder, silkier top: it softens the harsh 2\xe2\x80\x93" "6\xc2\xa0kHz part of what Cr\xc3\xa8me adds and its spikes. Its lights show how much." },
        { "Press the triangle (Delta)",
          "to hear the crushed top on its own, like soloing a parallel bus." },
        { "Match the level",
          "with Output, then compare with Active." }
    };

    constexpr juce::juce_wchar noBreakSpace = 0x00a0;

    /** The whole text as one string, for a screen reader. */
    juce::String plainText()
    {
        juce::String all;
        all << juce::String::fromUTF8 (intro.lead) << " " << juce::String::fromUTF8 (intro.rest);

        for (size_t i = 0; i < std::size (steps); ++i)
            all << "\n" << static_cast<int> (i + 1) << ". "
                << juce::String::fromUTF8 (steps[i].lead) << " " << juce::String::fromUTF8 (steps[i].rest);

        return all.replaceCharacter (noBreakSpace, ' ');
    }
}

//==============================================================================
/** The small cross at the top of the page. A mouse click on it does not take the keyboard
    focus, which stays with whatever opened the page.
*/
class HelpPanel::CloseButton final : public juce::Button
{
public:
    explicit CloseButton (Skin& skinToUse)
        : juce::Button ("Close"), skin (skinToUse)
    {
        setTitle ("Close");
        setHelpText ("Close the how-to.");
        setTooltip (getHelpText());     // what a screen reader is given as a button's description
        setWantsKeyboardFocus (true);
        setMouseClickGrabsKeyboardFocus (false);
    }

    void paintButton (juce::Graphics& g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override
    {
        const auto& theme = skin.getTheme();
        const auto centre = getLocalBounds().toFloat().getCentre();
        const auto colour = shouldDrawButtonAsDown ? theme.ink.withAlpha (0.8f)
                          : shouldDrawButtonAsHighlighted ? theme.ink
                                                          : theme.soft;

        skin.drawCross (g, juce::Rectangle<float> (crossSize, crossSize).withCentre (centre), colour);

        if (hasKeyboardFocus (false))    // which only the keyboard gives it
        {
            g.setColour (theme.ink.withAlpha (0.45f));
            g.drawEllipse (juce::Rectangle<float> (crossSize + 11.0f, crossSize + 11.0f).withCentre (centre), 1.25f);
        }
    }

private:
    Skin& skin;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CloseButton)
};

//==============================================================================
HelpPanel::HelpPanel (Skin& skinToUse)
    : skin (skinToUse)
{
    setOpaque (true);
    setTitle ("How to use");
    setDescription (plainText());

    closeButton = std::make_unique<CloseButton> (skin);
    closeButton->setComponentID ("help-close");
    closeButton->onClick = [this]
    {
        if (onClose != nullptr)
            onClose();
    };
    addAndMakeVisible (*closeButton);
}

HelpPanel::~HelpPanel() = default;

void HelpPanel::themeChanged()
{
    forgetLayout();
    repaint();
}

void HelpPanel::resized()
{
    // In line with the settings button above it.
    closeButton->setBounds (getWidth() - juce::roundToInt (marginX) + 6 - closeButtonSize,
                            juce::roundToInt (headingCentreY) - closeButtonSize / 2,
                            closeButtonSize, closeButtonSize);
    forgetLayout();
}

void HelpPanel::visibilityChanged()
{
    // Every time it is opened it starts at the top, and closed it holds on to nothing.
    scrollOffset = 0.0f;
    forgetLayout();
}

std::unique_ptr<juce::AccessibilityHandler> HelpPanel::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::group);
}

//==============================================================================
void HelpPanel::forgetLayout()
{
    numerals.clear();
    text.clear();
    laidOut = false;
}

void HelpPanel::layOutText()
{
    if (laidOut)
        return;

    numerals.clear();
    text.clear();
    laidOut = true;

    const auto& body = skin.getType (TextRole::help);
    const auto& strong = skin.getType (TextRole::helpStrong);

    lineHeight = std::round (body.size * lineSpacing);

    struct Word
    {
        juce::String text;
        const Type* type;
        float width;        // of the word
        float advance;      // from its start to the start of the next word on the same line
    };

    auto top = textTop;

    std::vector<Word> words;

    // The introduction first, across the page from the heading's edge; then the numbered
    // steps, with their numbers hanging in front of their text.
    for (size_t i = 0; i <= std::size (steps); ++i)
    {
        const auto isIntro = i == 0;
        const auto& step = isIntro ? intro : steps[i - 1];
        const auto left = isIntro ? marginX : marginX + textIndent;
        const auto fullWidth = static_cast<float> (getWidth()) - marginX - left;

        words.clear();

        for (const auto& [part, type] : { std::pair (step.lead, &strong), std::pair (step.rest, &body) })
        {
            const auto space = juce::GlyphArrangement::getStringWidth (type->font, " ");

            for (const auto& token : juce::StringArray::fromTokens (juce::String::fromUTF8 (part), " ", ""))
            {
                const auto word = token.replaceCharacter (noBreakSpace, ' ');
                const auto width = juce::GlyphArrangement::getStringWidth (type->font, word);

                words.push_back ({ word, type, width - type->tracking, width + space });
            }
        }

        // Breaks the lines wherever the next word would not fit in the given width, and
        // says how many lines that made. With a place to put them, the words are added to it.
        const auto setLines = [&] (float width, float firstBaseline, juce::GlyphArrangement* destination)
        {
            auto lines = 1;
            auto x = 0.0f;

            for (const auto& word : words)
            {
                if (x > 0.0f && x + word.width > width)
                {
                    x = 0.0f;
                    ++lines;
                }

                if (destination != nullptr)
                    destination->addLineOfText (word.type->font, word.text, left + x,
                                                firstBaseline + lineHeight * static_cast<float> (lines - 1));

                x += word.advance;
            }

            return lines;
        };

        // A step that takes more than one line is set in a narrower column, as narrow as
        // still gives that many lines, so that they come out more equally long and none
        // ends in a word on its own.
        const auto lines = setLines (fullWidth, 0.0f, nullptr);
        auto width = fullWidth;

        if (lines > 1)
        {
            auto tooNarrow = fullWidth * narrowestColumn;

            while (width - tooNarrow > 0.5f)
            {
                const auto middle = (width + tooNarrow) * 0.5f;
                (setLines (middle, 0.0f, nullptr) > lines ? tooNarrow : width) = middle;
            }
        }

        const auto baseline = top + (lineHeight + body.capHeight) * 0.5f;

        if (! isIntro)
        {
            const auto number = juce::String (static_cast<int> (i)) + ".";

            numerals.addLineOfText (body.font, number,
                                    left - numeralGap - (juce::GlyphArrangement::getStringWidth (body.font, number) - body.tracking),
                                    baseline);
        }

        setLines (width, baseline, &text);

        top += lineHeight * (static_cast<float> (lines) + stepSpacing);
    }

    textBottom = top - lineHeight * stepSpacing;
    scrollOffset = juce::jlimit (0.0f, getMaximumScroll(), scrollOffset);
}

float HelpPanel::getMaximumScroll()
{
    layOutText();
    return juce::jmax (0.0f, textBottom + bottomMargin - static_cast<float> (getHeight()));
}

void HelpPanel::scrollTo (float newOffset)
{
    const auto offset = juce::jlimit (0.0f, getMaximumScroll(), newOffset);

    if (! juce::approximatelyEqual (offset, scrollOffset))
    {
        scrollOffset = offset;
        repaint();
    }
}

bool HelpPanel::scrollWithKey (const juce::KeyPress& key)
{
    if (! isVisible() || getMaximumScroll() <= 0.0f)
        return false;

    const auto page = static_cast<float> (getHeight()) - textTop - lineHeight;

    if (key.isKeyCode (juce::KeyPress::upKey))              scrollTo (scrollOffset - lineHeight);
    else if (key.isKeyCode (juce::KeyPress::downKey))       scrollTo (scrollOffset + lineHeight);
    else if (key.isKeyCode (juce::KeyPress::pageUpKey))     scrollTo (scrollOffset - page);
    else if (key.isKeyCode (juce::KeyPress::pageDownKey))   scrollTo (scrollOffset + page);
    else if (key.isKeyCode (juce::KeyPress::homeKey))       scrollTo (0.0f);
    else if (key.isKeyCode (juce::KeyPress::endKey))        scrollTo (getMaximumScroll());
    else
        return false;

    return true;
}

void HelpPanel::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (getMaximumScroll() > 0.0f && ! juce::exactlyEqual (wheel.deltaY, 0.0f))
        scrollTo (scrollOffset - wheel.deltaY * (wheel.isReversed ? -1.0f : 1.0f) * wheelStep);
    else
        juce::Component::mouseWheelMove (e, wheel);
}

//==============================================================================
void HelpPanel::paint (juce::Graphics& g)
{
    const auto& theme = skin.getTheme();

    // The window's own panel carries on under the header, so that the page is part of it.
    const auto* parent = getParentComponent();
    const auto window = parent != nullptr ? getLocalArea (parent, parent->getLocalBounds()) : getLocalBounds();

    skin.fillPanel (g, window);
    skin.drawPanelEdge (g, window);

    skin.drawText (g, TextRole::helpTitle, heading, marginX, headingCentreY, juce::Justification::left, theme.soft);

    layOutText();

    const auto maximumScroll = getMaximumScroll();
    const auto page = getLocalBounds().toFloat().withTop (textTop - 4.0f);

    {
        // Text that has been scrolled up goes under the heading, not through it.
        const juce::Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (page.toNearestInt());

        const auto scrolled = juce::AffineTransform::translation (0.0f, -scrollOffset);

        g.setColour (theme.soft);
        numerals.draw (g, scrolled);
        g.setColour (theme.ink);
        text.draw (g, scrolled);
    }

    if (maximumScroll > 0.0f)
    {
        // A slim bar at the edge shows how much there is and where the page is in it.
        const auto track = page.reduced (0.0f, 8.0f).removeFromRight (9.0f).withWidth (3.0f);
        const auto length = juce::jmax (16.0f, track.getHeight() * page.getHeight() / (page.getHeight() + maximumScroll));

        g.setColour (theme.soft.withAlpha (0.5f));
        g.fillRoundedRectangle (track.withHeight (length)
                                     .translated (0.0f, (track.getHeight() - length) * scrollOffset / maximumScroll),
                                1.5f);
    }
}

} // namespace creme::ui
