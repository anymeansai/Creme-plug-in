#include "RangeSlider.h"

#include "Parameters.h"

#include <cmath>
#include <initializer_list>
#include <iterator>
#include <utility>
#include <vector>

namespace creme::ui
{
namespace
{
    // Layout inside the component, logical pixels
    constexpr float trackInset = 14.0f;         // from the left and right edges to the ends of the track
    constexpr float trackThickness = 4.0f;
    constexpr float captionCentreY = 8.0f;
    constexpr float trackCentreY = 38.0f;
    constexpr float tickTop = 50.0f;
    constexpr float tickLength = 4.0f;
    constexpr float tickLabelCentreY = 63.0f;
    constexpr float readoutCentreY = 97.0f;
    constexpr float readoutGrab = 9.0f;         // how far from the read-out's text a double-click still counts
    constexpr int fieldHeight = 18;             // the field a value is typed in: down to the component's lower edge
    constexpr float fieldPadding = 8.0f;        // either side of the longest value it has to hold
    constexpr float fieldGap = 3.0f;            // between the field and where the value it stands in for began or ended
    const char* const longestValue = "12.5 kHz";

    // The zones: their names in a row of chips between the scale and the read-out, halfway
    // between the two. A zone's span is a tint around the track. UTF-8: \xe2\x80\x93 is an en
    // dash, \xc2\xa0 a space that a line never breaks at.
    constexpr float chipCentreY = 79.0f;        // the row, and the names centred on it
    constexpr float chipHeight = 14.0f;
    constexpr float chipPaddingX = 7.0f;        // from a name to the ends of its chip
    constexpr float chipGap = 6.0f;             // between two chips
    constexpr float chipRoom = 2.0f;            // how far around its chip a press still counts (down to the read-out's own)
    constexpr float zoneBandHeight = 12.0f;     // the tint on the track, centred on it

    struct ZoneText
    {
        const char* name;           // in the row
        const char* title;          // to a screen reader,
        const char* description;    // which is told this as well,
        const char* tooltip;        // where the pointer is shown this
    };

    // In the order of the row
    constexpr ZoneText zoneTexts[] =
    {
        { "UPPER MIDS", "UPPER MIDS zone",
          "The upper mids, 2 to 4 kHz: press to set the range here. Clarity and bite; also where harshness lives, "
          "so use little and turn Smooth on.",
          "Upper mids (2\xe2\x80\x93" "4\xc2\xa0kHz): click to set the range here. Clarity and bite; also where "
          "harshness lives, so use little and turn Smooth on." },
        { "PRESENCE", "PRESENCE zone",
          "Presence, 4 to 6 kHz: press to set the range here, to bring a voice or instrument forward.",
          "Presence (4\xe2\x80\x93" "6\xc2\xa0kHz): click to set the range here, to bring a voice or instrument forward." },
        { "BRILLIANCE", "BRILLIANCE zone",
          "Brilliance, 6 to 20 kHz: press to set the range here, for sparkle and definition.",
          "Brilliance (6\xe2\x80\x93" "20\xc2\xa0kHz): click to set the range here, for sparkle and definition." },
        { "CREAM", "CREAM zone",
          "The creamy zone, about 4 to 16 kHz: press to set the range here for a smooth, silky top.",
          "The creamy zone (about 4\xe2\x80\x93" "16\xc2\xa0kHz): click to set the range here for a smooth, silky top." },
        { "AIR", "AIR zone",
          "Air only, 10 to 20 kHz: press to set the range here, to add air without touching the upper mids.",
          "Air only (10\xe2\x80\x93" "20\xc2\xa0kHz): click to set the range here, to add air without touching the upper mids." }
    };

    // A zone under the pointer, or holding the keyboard focus, is lit: its name in the ink and its
    // span tinted, more strongly than the span of the zone the range is on. Pressed, it flashes:
    // brighter still at once, then fading back.
    constexpr float zoneLitTint = 0.75f;        // how much stronger the tint gets while lit, as a part of what it has,
    constexpr float zoneFlashTint = 2.0f;       // and at the height of the flash
    constexpr float zoneFlashWash = 0.3f;       // the accent washed over the chip, at the height of the flash
    constexpr int flashMilliseconds = 480;
    constexpr float chipEdge = 0.35f;           // the soft ink of a chip's edge, at rest,
    constexpr float chipLitEdge = 0.6f;         // and the ink of it while lit
    constexpr float chipOnFill = 1.6f;          // the accent in the chip of the zone the range is on, as a part of the span's tint
    constexpr float focusRingGap = 2.5f;        // the keyboard-focus outline, around a chip

    constexpr float handleHitRadius = metrics::thumbDiameter * 0.5f + 5.0f;
    constexpr float grabBand = 13.0f;           // how far above or below the track the pointer still acts on it
    constexpr float fineScale = 0.1f;
    constexpr float wheelStep = 0.12f;          // of the track, per unit of wheel movement
    constexpr int wheelStreamGap = 100;         // milliseconds; wheel movements closer together than this are one stream

    struct ScaleMark { float hz; const char* text; };
    constexpr ScaleMark scaleMarks[] = { { 1000.0f, "1k" }, { 2000.0f, "2k" }, { 5000.0f, "5k" },
                                         { 10000.0f, "10k" }, { 20000.0f, "20k" } };

    float proportionOf (float hz) noexcept
    {
        const auto clamped = juce::jlimit (params::trackMinHz, params::trackMaxHz, hz);
        return std::log (clamped / params::trackMinHz) / std::log (params::trackMaxHz / params::trackMinHz);
    }

    float frequencyAt (float proportion) noexcept
    {
        return params::trackMinHz * std::pow (params::trackMaxHz / params::trackMinHz, juce::jlimit (0.0f, 1.0f, proportion));
    }

    /** The parameters snap to three significant figures; this is one such step at hz. */
    float stepAt (float hz) noexcept
    {
        return std::pow (10.0f, std::floor (std::log10 (juce::jmax (1.0f, hz))) - 2.0f);
    }

    /** Whether a value is the target, as the parameters snap it. */
    bool isNear (float value, float target) noexcept
    {
        return std::abs (value - target) < 0.5f * stepAt (target * 0.999f);
    }

    bool isFineAdjust (const juce::ModifierKeys& mods) noexcept
    {
        return mods.isShiftDown() || mods.isCommandDown();
    }

    float defaultOf (const juce::RangedAudioParameter& parameter) noexcept
    {
        return parameter.convertFrom0to1 (parameter.getDefaultValue());
    }

    /** How far the wheel was turned: up and to the right are positive.

        With Shift held, macOS reports a vertical wheel as a horizontal one. That is turned
        back, so that Shift + wheel moves the same way as the wheel alone.
    */
    float wheelMovement (const juce::ModifierKeys& mods, juce::MouseWheelDetails wheel) noexcept
    {
       #if JUCE_MAC
        if (mods.isShiftDown() && juce::exactlyEqual (wheel.deltaY, 0.0f))
            std::swap (wheel.deltaX, wheel.deltaY);
       #else
        juce::ignoreUnused (mods);
       #endif

        return (std::abs (wheel.deltaX) > std::abs (wheel.deltaY) ? -wheel.deltaX : wheel.deltaY)
                   * (wheel.isReversed ? -1.0f : 1.0f);
    }
}

//==============================================================================
/** Stands in for one handle towards assistive technology: an invisible child that
    reports the edge as an ordinary slider with a frequency value.
*/
class RangeSlider::EdgeProxy final : public juce::Component
{
public:
    EdgeProxy (RangeSlider& ownerToUse, bool isHighEdge)
        : owner (ownerToUse), highEdge (isHighEdge)
    {
        setInterceptsMouseClicks (false, false);
        setWantsKeyboardFocus (false);
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler> (*this,
                                                             juce::AccessibilityRole::slider,
                                                             juce::AccessibilityActions(),
                                                             juce::AccessibilityHandler::Interfaces { std::make_unique<ValueInterface> (owner, highEdge) });
    }

private:
    class ValueInterface final : public juce::AccessibilityValueInterface
    {
    public:
        ValueInterface (RangeSlider& ownerToUse, bool isHighEdge)
            : owner (ownerToUse), highEdge (isHighEdge) {}

        bool isReadOnly() const override                        { return false; }
        double getCurrentValue() const override                 { return static_cast<double> (owner.getEdge (highEdge)); }
        juce::String getCurrentValueAsString() const override   { return params::formatFrequency (owner.getEdge (highEdge)); }
        void setValue (double newValue) override                { owner.setEdgeAsCompleteGesture (highEdge, static_cast<float> (newValue)); }
        void setValueAsString (const juce::String& text) override   { setValue (static_cast<double> (params::parseFrequency (text))); }

        AccessibleValueRange getRange() const override
        {
            return highEdge ? AccessibleValueRange ({ static_cast<double> (params::highFreqMin), static_cast<double> (params::highFreqMax) }, 100.0)
                            : AccessibleValueRange ({ static_cast<double> (params::lowFreqMin),  static_cast<double> (params::lowFreqMax) },  100.0);
        }

    private:
        RangeSlider& owner;
        const bool highEdge;
    };

    RangeSlider& owner;
    const bool highEdge;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EdgeProxy)
};

//==============================================================================
/** One of the zones as something to press: an invisible button over the zone's chip in the
    row. The slider draws the name and the zone's span, and lights them while this is under
    the pointer or holds the keyboard focus; this takes the click, the keys and a screen
    reader's press, and sets the range to the zone.

    A click does not take the keyboard focus: the keys stay with whatever had them, so that
    Space after a click still reaches the host and starts playback. The wheel is not this
    button's: it goes on to the slider, which moves the handle nearest the pointer, as it
    does next to the button.
*/
class RangeSlider::ZoneButton final : public juce::Button
{
public:
    ZoneButton (RangeSlider& ownerToUse, Zone zoneToSet, const juce::String& title,
                const juce::String& description, const juce::String& tip)
        : juce::Button (title), owner (ownerToUse), zone (zoneToSet)
    {
        setTitle (title);
        setDescription (description);
        setTooltip (tip);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setWantsKeyboardFocus (true);
        setMouseClickGrabsKeyboardFocus (false);
    }

    /** Under the pointer, held down, or holding keyboard focus that the keyboard gave it. */
    bool isLit() const noexcept         { return isOver() || isDown() || showsFocus(); }
    bool showsFocus() const noexcept    { return focusFromKeyboard && hasKeyboardFocus (false); }

    void paintButton (juce::Graphics&, bool, bool) override {}      // the slider draws the zone
    void buttonStateChanged() override                              { owner.repaint(); }

    using juce::Button::clicked;

    void clicked (const juce::ModifierKeys& mods) override
    {
        if (! mods.isPopupMenu())
            owner.setRangeToZone (zone);
    }

    // As on the rest of the slider, a right-click is left alone.
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu())
            juce::Button::mouseDown (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu())
            juce::Button::mouseDrag (e);
    }

    /** Return presses any button; Space, on its own, presses this one as well. */
    bool keyPressed (const juce::KeyPress& key) override
    {
        if (isEnabled() && key.isKeyCode (juce::KeyPress::spaceKey) && ! key.getModifiers().isAnyModifierKeyDown())
        {
            triggerClick();
            return true;
        }

        return juce::Button::keyPressed (key);
    }

    void focusGained (FocusChangeType cause) override
    {
        focusFromKeyboard = cause != focusChangedByMouseClick;
        juce::Button::focusGained (cause);
        owner.repaint();
    }

    void focusLost (FocusChangeType cause) override
    {
        focusFromKeyboard = false;
        juce::Button::focusLost (cause);
        owner.repaint();
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler> (*this,
                                                             juce::AccessibilityRole::button,
                                                             juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press,
                                                                                                     [this] { triggerClick(); }));
    }

private:
    RangeSlider& owner;
    const Zone zone;
    bool focusFromKeyboard = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ZoneButton)
};

//==============================================================================
/** The window's own keyboard-focus order, with one exception. A click on the slider itself
    (a handle, the track, the scale, the read-out) is not a click on a zone, and must not be
    stopped by one on its way: asked which component takes the focus on the slider's behalf,
    this passes the zones over, so that the focus goes where it went before the zones could
    take it. Tab reaches the zones as it reaches everything else.
*/
class RangeSlider::FocusTraverser final : public juce::ComponentTraverser
{
public:
    FocusTraverser (RangeSlider& ownerToUse, std::unique_ptr<juce::ComponentTraverser> windowsOwn)
        : owner (ownerToUse), inner (std::move (windowsOwn))
    {
    }

    juce::Component* getDefaultComponent (juce::Component* parent) override
    {
        if (parent != &owner)
            return inner->getDefaultComponent (parent);

        for (auto* candidate : inner->getAllComponents (parent))
            if (! isZone (candidate) && candidate->getWantsKeyboardFocus() && owner.isParentOf (candidate))
                return candidate;

        return nullptr;
    }

    juce::Component* getNextComponent (juce::Component* current) override               { return inner->getNextComponent (current); }
    juce::Component* getPreviousComponent (juce::Component* current) override           { return inner->getPreviousComponent (current); }
    std::vector<juce::Component*> getAllComponents (juce::Component* parent) override   { return inner->getAllComponents (parent); }

private:
    bool isZone (const juce::Component* candidate) const noexcept
    {
        for (const auto& button : owner.zoneButtons)
            if (candidate == button.get())
                return true;

        return false;
    }

    RangeSlider& owner;
    const std::unique_ptr<juce::ComponentTraverser> inner;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FocusTraverser)
};

//==============================================================================
/** The field in which a value is typed for one edge. It is set up like the one that the
    knobs' values open, and the look-and-feel draws it the same.

    A click anywhere outside it closes it again. (The keyboard focus alone does not tell:
    most of the window does not take it.)
*/
class RangeSlider::ValueEditor final : public juce::TextEditor
{
public:
    ValueEditor (RangeSlider& ownerToUse, bool isHighEdge)
        : owner (ownerToUse), highEdge (isHighEdge)
    {
        setJustification (juce::Justification::centred);
        setKeyboardType (juce::TextInputTarget::decimalKeyboard);
        setPopupMenuEnabled (false);      // no desktop-level menu from inside a plug-in window
        setScrollbarsShown (false);
        setInputRestrictions (16);
        setIndents (0, 0);
        setBorder ({});

        juce::Desktop::getInstance().addGlobalMouseListener (&clickWatcher);
    }

    ~ValueEditor() override
    {
        juce::Desktop::getInstance().removeGlobalMouseListener (&clickWatcher);
    }

    bool isForHighEdge() const noexcept     { return highEdge; }

private:
    struct ClickWatcher final : public juce::MouseListener
    {
        explicit ClickWatcher (ValueEditor& editorToWatch) : editor (editorToWatch) {}

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.eventComponent != &editor && ! editor.isParentOf (e.eventComponent))
                editor.owner.hideValueEditor (false);   // deletes the editor, and this with it
        }

        ValueEditor& editor;
    };

    RangeSlider& owner;
    const bool highEdge;
    ClickWatcher clickWatcher { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ValueEditor)
};

//==============================================================================
RangeSlider::RangeSlider (Skin& skinToUse, juce::AudioProcessorValueTreeState& state)
    : skin (skinToUse),
      lowParameter (state.getParameter (params::id::lowFreq)),
      highParameter (state.getParameter (params::id::highFreq)),
      lowHz (params::lowFreqDefault),
      highHz (params::highFreqDefault)
{
    jassert (lowParameter != nullptr && highParameter != nullptr);

    setTitle ("Range");
    setHelpText ("The part of the top that is smoothed and blended in. Drag a handle to move one edge, drag the "
                 "bar between the handles to move both, double-click a handle or the read-out to type a value, "
                 "double-click the track to reset. Five zones are named under the scale: the upper mids, 2 to "
                 "4 kHz; presence, 4 to 6 kHz; brilliance, 6 to 20 kHz; CREAM, about 4 to 16 kHz, for a smooth, "
                 "silky top; and AIR, 10 to 20 kHz, for air only. Press one to set the range to it.");
    setWantsKeyboardFocus (false);

    lowProxy = std::make_unique<EdgeProxy> (*this, false);
    highProxy = std::make_unique<EdgeProxy> (*this, true);
    lowProxy->setTitle (lowParameter != nullptr ? lowParameter->getName (64) : juce::String ("Range Low"));
    highProxy->setTitle (highParameter != nullptr ? highParameter->getName (64) : juce::String ("Range High"));
    addAndMakeVisible (*lowProxy);
    addAndMakeVisible (*highProxy);

    static constexpr const char* zoneIds[] = { upperMidsZoneId, presenceZoneId, brillianceZoneId, creamZoneId, airZoneId };
    static_assert (std::size (zoneTexts) == numZones && std::size (zoneIds) == numZones);

    for (size_t i = 0; i < numZones; ++i)
    {
        auto& button = zoneButtons[i];
        button = std::make_unique<ZoneButton> (*this, static_cast<Zone> (i), zoneTexts[i].title,
                                               zoneTexts[i].description, juce::String::fromUTF8 (zoneTexts[i].tooltip));
        button->setComponentID (zoneIds[i]);
        addAndMakeVisible (*button);
    }

    // Screen readers go through the two edges first, then the zones, in the order of the row.
    // The keyboard focus goes the same way: the edges do not take it, so within the slider it
    // goes from one zone to the next along the row.
    auto readingOrder = 0;

    for (auto* child : std::initializer_list<juce::Component*> { lowProxy.get(), highProxy.get() })
        child->setExplicitFocusOrder (++readingOrder);

    for (auto& button : zoneButtons)
        button->setExplicitFocusOrder (++readingOrder);

    if (lowParameter != nullptr && highParameter != nullptr)
    {
        lowAttachment = std::make_unique<juce::ParameterAttachment> (*lowParameter,
                                                                     [this] (float value) { lowHz = value; parameterChanged(); },
                                                                     state.undoManager);
        highAttachment = std::make_unique<juce::ParameterAttachment> (*highParameter,
                                                                      [this] (float value) { highHz = value; parameterChanged(); },
                                                                      state.undoManager);
        lowAttachment->sendInitialUpdate();
        highAttachment->sendInitialUpdate();
    }
}

RangeSlider::~RangeSlider()
{
    stopTimer();
    hideValueEditor (false);    // in case the window closes while a value is being typed,
    endGesture();               // or in the middle of a drag
}

//==============================================================================
RangeSlider::Range RangeSlider::getShownRange() const noexcept
{
    const auto legal = params::constrainRange (lowHz, highHz);
    return { legal.lowHz, legal.highHz };
}

juce::String RangeSlider::getReadout() const
{
    const auto range = getShownRange();

    return params::formatFrequency (range.low)
             + juce::String::fromUTF8 (" \xe2\x80\x93 ")     // en dash
             + params::formatFrequency (range.high);
}

float RangeSlider::getEdge (bool highEdge) const noexcept
{
    const auto range = getShownRange();
    return highEdge ? range.high : range.low;
}

float RangeSlider::getTrackLeft() const noexcept    { return trackInset; }
float RangeSlider::getTrackRight() const noexcept   { return juce::jmax (trackInset + 1.0f, static_cast<float> (getWidth()) - trackInset); }
float RangeSlider::getTrackY() const noexcept       { return trackCentreY; }

float RangeSlider::xForProportion (float proportion) const noexcept
{
    return getTrackLeft() + (getTrackRight() - getTrackLeft()) * proportion;
}

float RangeSlider::proportionForX (float x) const noexcept
{
    return juce::jlimit (0.0f, 1.0f, (x - getTrackLeft()) / (getTrackRight() - getTrackLeft()));
}

RangeSlider::Part RangeSlider::getNearestHandle (float x) const noexcept
{
    const auto range = getShownRange();
    const auto toLow = std::abs (x - xForProportion (proportionOf (range.low)));
    const auto toHigh = std::abs (x - xForProportion (proportionOf (range.high)));

    return toLow <= toHigh ? Part::low : Part::high;
}

RangeSlider::Part RangeSlider::getPartAt (juce::Point<float> position) const noexcept
{
    if (std::abs (position.y - getTrackY()) > grabBand)
        return Part::none;

    const auto range = getShownRange();
    const auto lowX = xForProportion (proportionOf (range.low));
    const auto highX = xForProportion (proportionOf (range.high));
    const auto toLow = std::abs (position.x - lowX);
    const auto toHigh = std::abs (position.x - highX);

    if (juce::jmin (toLow, toHigh) <= handleHitRadius)
        return toLow <= toHigh ? Part::low : Part::high;

    return position.x > lowX && position.x < highX ? Part::bar : Part::none;
}

RangeSlider::ReadoutSpan RangeSlider::getReadoutSpan() const
{
    const auto range = getShownRange();
    const auto width = skin.getTextWidth (TextRole::readout, getReadout());
    const auto left = (static_cast<float> (getWidth()) - width) * 0.5f;

    return { left,
             left + skin.getTextWidth (TextRole::readout, params::formatFrequency (range.low)),
             left + width - skin.getTextWidth (TextRole::readout, params::formatFrequency (range.high)),
             left + width };
}

RangeSlider::Part RangeSlider::getReadoutHalfAt (juce::Point<float> position) const
{
    const auto text = getReadoutSpan();

    if (std::abs (position.y - readoutCentreY) > readoutGrab
        || position.x < text.left - readoutGrab || position.x > text.right + readoutGrab)
        return Part::none;

    return position.x < (text.lowRight + text.highLeft) * 0.5f ? Part::low : Part::high;
}

std::array<juce::Rectangle<float>, RangeSlider::numZones> RangeSlider::getZoneChips() const
{
    // One row, centred, with the same gap between every two chips.
    std::array<juce::Rectangle<float>, numZones> chips {};
    auto total = chipGap * static_cast<float> (numZones - 1);

    for (size_t i = 0; i < numZones; ++i)
    {
        chips[i] = { skin.getTextWidth (TextRole::tick, zoneTexts[i].name) + 2.0f * chipPaddingX, chipHeight };
        total += chips[i].getWidth();
    }

    auto x = (static_cast<float> (getWidth()) - total) * 0.5f;

    for (auto& chip : chips)
    {
        chip.setPosition (x, chipCentreY - chipHeight * 0.5f);
        x += chip.getWidth() + chipGap;
    }

    return chips;
}

juce::Rectangle<int> RangeSlider::getZoneArea (Zone zone) const
{
    // A zone's chip, with a little room around it, but not as far as the next chip. The scale
    // above and the read-out below stay outside, and so does all of the track's own band.
    if (zone == Zone::none)
        return {};

    const auto area = getZoneChips()[static_cast<size_t> (zone)].expanded (chipRoom).getSmallestIntegerContainer();

    return area.withBottom (juce::jmin (area.getBottom(), static_cast<int> (std::ceil (readoutCentreY - readoutGrab))));
}

juce::String RangeSlider::getUpperMidsZoneTooltip()     { return juce::String::fromUTF8 (zoneTexts[static_cast<size_t> (Zone::upperMids)].tooltip); }
juce::String RangeSlider::getPresenceZoneTooltip()      { return juce::String::fromUTF8 (zoneTexts[static_cast<size_t> (Zone::presence)].tooltip); }
juce::String RangeSlider::getBrillianceZoneTooltip()    { return juce::String::fromUTF8 (zoneTexts[static_cast<size_t> (Zone::brilliance)].tooltip); }
juce::String RangeSlider::getCreamZoneTooltip()         { return juce::String::fromUTF8 (zoneTexts[static_cast<size_t> (Zone::cream)].tooltip); }
juce::String RangeSlider::getAirZoneTooltip()           { return juce::String::fromUTF8 (zoneTexts[static_cast<size_t> (Zone::air)].tooltip); }

//==============================================================================
float RangeSlider::snapLow (float hz) const noexcept
{
    const auto clamped = juce::jlimit (params::lowFreqMin, params::lowFreqMax, hz);
    return lowParameter != nullptr ? lowParameter->getNormalisableRange().snapToLegalValue (clamped) : clamped;
}

float RangeSlider::snapHigh (float hz) const noexcept
{
    const auto clamped = juce::jlimit (params::highFreqMin, params::highFreqMax, hz);
    return highParameter != nullptr ? highParameter->getNormalisableRange().snapToLegalValue (clamped) : clamped;
}

float RangeSlider::getLegalLow (float wantedHz, float high) const noexcept
{
    auto low = snapLow (juce::jmin (wantedHz, high / params::minRangeRatio));

    // Snapping may have rounded up past the limit: step back down until the pair is legal.
    for (int i = 0; i < 4 && low > params::lowFreqMin && low * params::minRangeRatio > high * 1.00001f; ++i)
        low = snapLow (low - stepAt (low * 0.999f));

    return low;
}

float RangeSlider::getLegalHigh (float wantedHz, float low) const noexcept
{
    auto high = snapHigh (juce::jmax (wantedHz, low * params::minRangeRatio));

    // Snapping may have rounded down below the limit: step up until the pair is legal.
    for (int i = 0; i < 4 && high < params::highFreqMax && high * 1.00001f < low * params::minRangeRatio; ++i)
        high = snapHigh (high + stepAt (high));

    return high;
}

//==============================================================================
void RangeSlider::beginGesture (Part part)
{
    if (draggedPart != Part::none || lowAttachment == nullptr || highAttachment == nullptr)
        return;

    draggedPart = part;

    if (part == Part::low || part == Part::bar)
        lowAttachment->beginGesture();

    if (part == Part::high || part == Part::bar)
        highAttachment->beginGesture();
}

void RangeSlider::endGesture()
{
    const auto part = std::exchange (draggedPart, Part::none);

    if (lowAttachment == nullptr || highAttachment == nullptr)
        return;

    if (part == Part::low || part == Part::bar)
        lowAttachment->endGesture();

    if (part == Part::high || part == Part::bar)
        highAttachment->endGesture();
}

void RangeSlider::moveDraggedPartTo (float proportion)
{
    if (lowAttachment == nullptr || highAttachment == nullptr)
        return;

    const auto range = getShownRange();

    switch (draggedPart)
    {
        case Part::low:
            lowAttachment->setValueAsPartOfGesture (getLegalLow (frequencyAt (proportion), range.high));
            break;

        case Part::high:
            highAttachment->setValueAsPartOfGesture (getLegalHigh (frequencyAt (proportion), range.low));
            break;

        case Part::bar:
        {
            // Both edges move by the same distance on the logarithmic track, which keeps their ratio.
            const auto highestLow = juce::jmax (0.0f, juce::jmin (proportionOf (params::lowFreqMax), 1.0f - dragSpan));
            const auto lowProportion = juce::jlimit (0.0f, highestLow, proportion);
            const auto low = snapLow (frequencyAt (lowProportion));
            const auto high = getLegalHigh (frequencyAt (lowProportion + dragSpan), low);

            // Write the leading edge first so that the pair is legal at every moment.
            if (low > range.low)
            {
                highAttachment->setValueAsPartOfGesture (high);
                lowAttachment->setValueAsPartOfGesture (low);
            }
            else
            {
                lowAttachment->setValueAsPartOfGesture (low);
                highAttachment->setValueAsPartOfGesture (high);
            }

            break;
        }

        case Part::none:
            break;
    }
}

void RangeSlider::setEdgeAsCompleteGesture (bool highEdge, float hz)
{
    if (lowAttachment == nullptr || highAttachment == nullptr || draggedPart != Part::none)
        return;

    const auto range = getShownRange();

    if (highEdge)
        highAttachment->setValueAsCompleteGesture (getLegalHigh (hz, range.low));
    else
        lowAttachment->setValueAsCompleteGesture (getLegalLow (hz, range.high));
}

RangeSlider::Range RangeSlider::getZoneRange (Zone zone) const noexcept
{
    switch (zone)
    {
        case Zone::upperMids:   return { snapLow (upperMidsZoneLowHz),  snapHigh (upperMidsZoneHighHz) };
        case Zone::presence:    return { snapLow (presenceZoneLowHz),   snapHigh (presenceZoneHighHz) };
        case Zone::brilliance:  return { snapLow (brillianceZoneLowHz), snapHigh (brillianceZoneHighHz) };
        case Zone::cream:       return { snapLow (creamZoneLowHz),      snapHigh (creamZoneHighHz) };
        case Zone::air:         return { snapLow (airZoneLowHz),        snapHigh (airZoneHighHz) };
        case Zone::none:        break;
    }

    return { 0.0f, 0.0f };
}

RangeSlider::Zone RangeSlider::getZoneRangeIsOn() const noexcept
{
    for (size_t i = 0; i < numZones; ++i)
    {
        const auto zone = getZoneRange (static_cast<Zone> (i));

        if (isNear (lowHz, zone.low) && isNear (highHz, zone.high))
            return static_cast<Zone> (i);
    }

    return Zone::none;
}

void RangeSlider::setRangeToZone (Zone zone)
{
    if (zone == Zone::none || lowAttachment == nullptr || highAttachment == nullptr || draggedPart != Part::none)
        return;

    hideValueEditor (false);    // a value that was being typed is given up

    const auto [low, high] = getZoneRange (zone);

    flashZone (zone);           // also when the range is there already: the press was seen

    if (isNear (lowHz, low) && isNear (highHz, high))
        return;

    // One gesture for the two parameters together, so that a host records one move.
    lowAttachment->beginGesture();
    highAttachment->beginGesture();

    // The pair is legal at every moment in between: the low edge goes first if the high
    // edge, where it is now, is far enough above the low edge's new place. If it is not,
    // the high edge's new place is far enough above the low edge where it is now, and the
    // high edge goes first. (That holds for any legal pair. An illegal one, which only
    // a host can have set, is at least legal at the end.)
    if (highHz >= low * params::minRangeRatio)
    {
        lowAttachment->setValueAsPartOfGesture (low);
        highAttachment->setValueAsPartOfGesture (high);
    }
    else
    {
        highAttachment->setValueAsPartOfGesture (high);
        lowAttachment->setValueAsPartOfGesture (low);
    }

    lowAttachment->endGesture();
    highAttachment->endGesture();
}

void RangeSlider::flashZone (Zone zone)
{
    // Nobody is watching an editor that is not on screen.
    if (! isShowing())
        return;

    flashedZone = zone;
    flashStart = juce::Time::getMillisecondCounter();
    startTimerHz (60);
    repaint();
}

float RangeSlider::getZoneFlash (Zone zone) const noexcept
{
    if (zone != flashedZone || zone == Zone::none)
        return 0.0f;

    const auto elapsed = static_cast<float> (juce::Time::getMillisecondCounter() - flashStart);
    const auto remaining = 1.0f - juce::jlimit (0.0f, 1.0f, elapsed / static_cast<float> (flashMilliseconds));

    return remaining * remaining;   // at its brightest at once, then fading out ever more slowly
}

void RangeSlider::timerCallback()
{
    // The timer runs only for the moment the flash takes, and only while the window is on screen.
    if (! isShowing() || juce::Time::getMillisecondCounter() - flashStart >= static_cast<juce::uint32> (flashMilliseconds))
    {
        stopTimer();
        flashedZone = Zone::none;
    }

    repaint();
}

//==============================================================================
void RangeSlider::showValueEditor (bool highEdge)
{
    if (lowAttachment == nullptr || highAttachment == nullptr || draggedPart != Part::none)
        return;

    hideValueEditor (false);

    const auto text = params::formatFrequency (getEdge (highEdge));

    valueTyped = false;
    valueEditor = std::make_unique<ValueEditor> (*this, highEdge);
    valueEditor->setTitle ((highEdge ? highProxy : lowProxy)->getTitle());
    addAndMakeVisible (*valueEditor);
    valueEditor->applyFontToAllText (skin.getType (TextRole::readout).font);
    valueEditor->setText (text, false);
    valueEditor->addListener (this);
    placeValueEditor();

    if (isShowing())
        valueEditor->grabKeyboardFocus();

    if (valueEditor != nullptr)     // the focus changing hands may have closed it again
        valueEditor->setHighlightedRegion ({ 0, text.length() });

    repaint();
}

void RangeSlider::hideValueEditor (bool applyTypedValue)
{
    if (valueEditor == nullptr)
        return;

    // The field goes first, so that nothing the new value sets off can come back to it.
    auto editor = std::move (valueEditor);
    const auto highEdge = editor->isForHighEdge();
    const auto text = editor->getText().trim();

    // The focus it holds is given up, not left to fall to the first control in the window.
    if (editor->hasKeyboardFocus (true))
        editor->giveAwayKeyboardFocus();

    editor.reset();
    repaint();

    // Text with no number in it changes nothing, and neither does text that was never touched:
    // it is the value as the read-out rounds it.
    if (applyTypedValue && valueTyped && text.containsAnyOf ("0123456789"))
        setEdgeAsCompleteGesture (highEdge, params::parseFrequency (text));
}

void RangeSlider::placeValueEditor()
{
    if (valueEditor == nullptr)
        return;

    // The dash and the other value stay where they are; the field goes next to the dash.
    const auto text = getReadoutSpan();
    const auto width = juce::roundToInt (skin.getTextWidth (TextRole::readout, longestValue) + 2.0f * fieldPadding);
    const auto x = valueEditor->isForHighEdge() ? juce::roundToInt (text.highLeft + fieldGap)
                                                : juce::roundToInt (text.lowRight - fieldGap) - width;

    valueEditor->setBounds (x, juce::roundToInt (readoutCentreY) - fieldHeight / 2, width, fieldHeight);
}

void RangeSlider::textEditorTextChanged (juce::TextEditor&)         { valueTyped = true; }
void RangeSlider::textEditorReturnKeyPressed (juce::TextEditor&)    { hideValueEditor (true); }
void RangeSlider::textEditorEscapeKeyPressed (juce::TextEditor&)    { hideValueEditor (false); }

void RangeSlider::textEditorFocusLost (juce::TextEditor&)
{
    // (This arrives a moment after the event; the focus may be back by now.)
    if (valueEditor != nullptr && ! valueEditor->hasKeyboardFocus (true))
        hideValueEditor (false);
}

//==============================================================================
void RangeSlider::parameterChanged()
{
    wheelTravel = 0.0f;     // it was collected for the values as they were

    setDescription (getReadout());
    updateProxies();
    placeValueEditor();
    repaint();
}

void RangeSlider::updateProxies()
{
    const auto range = getShownRange();
    const auto size = juce::roundToInt (metrics::thumbDiameter) + 6;

    const auto place = [this, size] (EdgeProxy& proxy, float hz)
    {
        proxy.setBounds (juce::Rectangle<int> (size, size)
                             .withCentre ({ juce::roundToInt (xForProportion (proportionOf (hz))), juce::roundToInt (getTrackY()) }));

        if (auto* handler = proxy.getAccessibilityHandler())
            handler->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
    };

    if (lowProxy != nullptr)
        place (*lowProxy, range.low);

    if (highProxy != nullptr)
        place (*highProxy, range.high);
}

void RangeSlider::setHoveredPart (Part part)
{
    if (hoveredPart != part)
    {
        hoveredPart = part;
        repaint();
    }
}

void RangeSlider::resized()
{
    updateProxies();
    placeValueEditor();

    for (size_t i = 0; i < numZones; ++i)
        if (zoneButtons[i] != nullptr)
            zoneButtons[i]->setBounds (getZoneArea (static_cast<Zone> (i)));
}

void RangeSlider::lookAndFeelChanged()
{
    hideValueEditor (false);    // it was set in the type of the look that has gone
    resized();                  // the zones' areas depend on the type's measurements
}

std::unique_ptr<juce::AccessibilityHandler> RangeSlider::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::group);
}

std::unique_ptr<juce::ComponentTraverser> RangeSlider::createKeyboardFocusTraverser()
{
    if (auto windowsOwn = juce::Component::createKeyboardFocusTraverser())
        return std::make_unique<FocusTraverser> (*this, std::move (windowsOwn));

    return nullptr;
}

//==============================================================================
void RangeSlider::mouseMove (const juce::MouseEvent& e)
{
    if (draggedPart == Part::none)
        setHoveredPart (getPartAt (e.position));
}

void RangeSlider::mouseExit (const juce::MouseEvent&)
{
    if (draggedPart == Part::none)
        setHoveredPart (Part::none);
}

void RangeSlider::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu() || draggedPart != Part::none || lowAttachment == nullptr || highAttachment == nullptr)
        return;

    auto part = getPartAt (e.position);
    auto jumpToPointer = false;

    if (e.getNumberOfClicks() < 2)
        clickedPart = part;

    if (part == Part::none)
    {
        if (std::abs (e.position.y - getTrackY()) > grabBand)
            return;

        // A click on the track outside the range brings the nearer handle to the pointer.
        part = getNearestHandle (e.position.x);
        jumpToPointer = true;
    }

    const auto range = getShownRange();
    const auto lowProportion = proportionOf (range.low);
    const auto highProportion = proportionOf (range.high);

    dragSpan = highProportion - lowProportion;
    dragProportion = part == Part::high ? highProportion : lowProportion;
    grabOffset = jumpToPointer ? 0.0f : e.position.x - xForProportion (dragProportion);
    lastDragX = e.position.x;
    fineDrag = false;

    beginGesture (part);
    setHoveredPart (part);

    if (jumpToPointer)
    {
        dragProportion = proportionForX (e.position.x);
        moveDraggedPartTo (dragProportion);
    }
}

void RangeSlider::mouseDrag (const juce::MouseEvent& e)
{
    if (draggedPart == Part::none)
        return;

    const auto range = getShownRange();
    const auto currentProportion = proportionOf (draggedPart == Part::high ? range.high : range.low);
    const auto fine = isFineAdjust (e.mods);

    if (fine)
    {
        // Relative movement at a tenth of the speed, starting from wherever the edge is now.
        if (! fineDrag)
            dragProportion = currentProportion;

        const auto lowest = draggedPart == Part::high ? proportionOf (juce::jmax (params::highFreqMin, range.low * params::minRangeRatio)) : 0.0f;
        const auto highest = draggedPart == Part::high ? 1.0f
                           : draggedPart == Part::low  ? proportionOf (juce::jmin (params::lowFreqMax, range.high / params::minRangeRatio))
                                                       : juce::jmin (proportionOf (params::lowFreqMax), 1.0f - dragSpan);

        dragProportion = juce::jlimit (lowest, juce::jmax (lowest, highest),
                                       dragProportion + (e.position.x - lastDragX) / (getTrackRight() - getTrackLeft()) * fineScale);
    }
    else
    {
        // The edge follows the pointer. After fine adjustment it is re-anchored so that it does not jump.
        if (fineDrag)
            grabOffset = e.position.x - xForProportion (currentProportion);

        dragProportion = proportionForX (e.position.x - grabOffset);
    }

    fineDrag = fine;
    lastDragX = e.position.x;
    moveDraggedPartTo (dragProportion);
}

void RangeSlider::mouseUp (const juce::MouseEvent& e)
{
    if (draggedPart == Part::none)
        return;

    endGesture();
    setHoveredPart (isMouseOver (true) ? getPartAt (e.position) : Part::none);
}

void RangeSlider::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu() || lowAttachment == nullptr || highAttachment == nullptr || draggedPart != Part::none)
        return;

    // On one half of the read-out, or on a handle: type a value for that edge.
    const auto onTrack = std::abs (e.position.y - getTrackY()) <= grabBand;
    const auto edge = onTrack ? clickedPart : getReadoutHalfAt (e.position);

    if (edge == Part::low || edge == Part::high)
    {
        showValueEditor (edge == Part::high);
        return;
    }

    if (! onTrack)
        return;

    // Anywhere else on the track: back to the defaults.
    const auto lowDefault = defaultOf (*lowParameter);
    const auto highDefault = defaultOf (*highParameter);

    // Leading edge first, as when dragging the bar.
    if (lowDefault > getShownRange().low)
    {
        highAttachment->setValueAsCompleteGesture (highDefault);
        lowAttachment->setValueAsCompleteGesture (lowDefault);
    }
    else
    {
        lowAttachment->setValueAsCompleteGesture (lowDefault);
        highAttachment->setValueAsCompleteGesture (highDefault);
    }
}

void RangeSlider::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (draggedPart != Part::none || e.mods.isAnyMouseButtonDown()
        || std::abs (e.position.y - getTrackY()) > grabBand + 12.0f)
    {
        juce::Component::mouseWheelMove (e, wheel);
        return;
    }

    const auto movement = wheelMovement (e.mods, wheel);

    if (std::abs (movement) < 1.0e-6f)
        return;

    const auto highEdge = getNearestHandle (e.position.x) == Part::high;
    const auto current = getEdge (highEdge);
    const auto position = proportionOf (current);

    // One notch of an ordinary wheel moves the edge by a step of the parameter at least, however
    // small the movement it reports. A trackpad or a free-spinning wheel sends a stream of small
    // movements instead: those add up here until they amount to a step, and never run on past
    // the ends of the track.
    const auto isNotch = ! wheel.isSmooth && (e.eventTime - lastWheelTime).inMilliseconds() > wheelStreamGap;
    lastWheelTime = e.eventTime;

    if (highEdge != wheelOnHighEdge)
        wheelTravel = 0.0f;

    wheelOnHighEdge = highEdge;
    wheelTravel = juce::jlimit (-position, 1.0f - position,
                                wheelTravel + movement * wheelStep * (isFineAdjust (e.mods) ? 0.2f : 1.0f));

    auto target = frequencyAt (position + wheelTravel);

    // (Going down, the step is the one below this value: under a power of ten it is ten times finer.)
    if (std::abs (target - current) < stepAt (target < current ? current * 0.999f : current))
    {
        if (! isNotch)
            return;

        target = movement > 0.0f ? current + stepAt (current) : current - stepAt (current * 0.999f);
    }

    wheelTravel = 0.0f;
    setEdgeAsCompleteGesture (highEdge, target);
}

//==============================================================================
void RangeSlider::paint (juce::Graphics& g)
{
    const auto& theme = skin.getTheme();
    const auto range = getShownRange();

    const auto left = getTrackLeft();
    const auto right = getTrackRight();
    const auto y = getTrackY();
    const auto lowX = xForProportion (proportionOf (range.low));
    const auto highX = xForProportion (proportionOf (range.high));
    const auto centreX = static_cast<float> (getWidth()) * 0.5f;

    skin.drawText (g, TextRole::label, "RANGE", centreX, captionCentreY,
                   juce::Justification::horizontallyCentred, theme.soft);

    // The zones' spans: a tint around the track, under it. While a zone is lit (under the pointer
    // or with the keyboard focus) its span is shown, more strongly; otherwise the span of the
    // zone the range is on. A zone that has just been pressed flashes. AIR's tint is a little
    // stronger in its first part, where the low handle usually starts for air.
    const auto rangeIsOn = getZoneRangeIsOn();
    auto anyLit = false;

    for (const auto& button : zoneButtons)
        anyLit = anyLit || (button != nullptr && button->isLit());

    for (size_t i = 0; i < numZones; ++i)
    {
        const auto zone = static_cast<Zone> (i);
        const auto lit = zoneButtons[i] != nullptr && zoneButtons[i]->isLit();
        const auto flash = getZoneFlash (zone);
        auto strength = (anyLit ? lit : zone == rangeIsOn) ? 1.0f + (lit ? zoneLitTint : 0.0f) : 0.0f;

        // (A zone whose span is not shown otherwise, as when the pointer has gone on to the
        // next chip, fades out with the flash.)
        if (flash > 0.0f)
            strength = juce::jmax (strength, (strength > 0.0f ? 1.0f : 0.0f) + zoneFlashTint * flash);

        if (strength <= 0.0f)
            continue;

        const auto span = getZoneRange (zone);
        const auto zoneLeft = xForProportion (proportionOf (span.low));
        const auto zoneRight = xForProportion (proportionOf (span.high));
        const auto radius = zoneBandHeight * 0.5f;
        const juce::Rectangle<float> band (zoneLeft - radius, y - radius, zoneRight - zoneLeft + zoneBandHeight, zoneBandHeight);

        g.setColour (skin.getAccent().withAlpha (juce::jmin (1.0f, theme.zoneTint * strength)));
        g.fillRoundedRectangle (band, radius);

        if (zone == Zone::air)
        {
            const juce::Graphics::ScopedSaveState state (g);
            g.reduceClipRegion (band.withRight (xForProportion (proportionOf (airStartHighHz))).getSmallestIntegerContainer());
            g.setColour (skin.getAccent().withAlpha (juce::jmin (1.0f, (theme.airStartTint - theme.zoneTint) * strength)));
            g.fillRoundedRectangle (band, radius);
        }
    }

    // Track, with the enhanced band lit
    g.setColour (theme.track);
    g.fillRoundedRectangle (left - trackThickness * 0.5f, y - trackThickness * 0.5f,
                            right - left + trackThickness, trackThickness, trackThickness * 0.5f);

    const auto barActive = hoveredPart == Part::bar || draggedPart == Part::bar;
    const auto bandThickness = trackThickness + (barActive ? 2.0f : 0.0f);

    g.setColour (skin.getAccent());
    g.fillRoundedRectangle (lowX, y - bandThickness * 0.5f, highX - lowX, bandThickness, bandThickness * 0.5f);

    // Frequency scale
    const auto line = Skin::snapToPixels (g, 1.0f);
    const auto pixelScale = Skin::getPixelScale (g);

    for (const auto& mark : scaleMarks)
    {
        const auto x = xForProportion (proportionOf (mark.hz));
        const auto lineX = std::round ((x - line * 0.5f) * pixelScale) / pixelScale;

        g.setColour (theme.soft.withAlpha (0.5f));
        g.fillRect (lineX, tickTop, line, tickLength);

        skin.drawText (g, TextRole::tick, mark.text, x, tickLabelCentreY,
                       juce::Justification::horizontallyCentred, theme.soft);
    }

    // The zones' chips, in a row. A name is in the soft ink, as the scale's, and in the ink while
    // the zone is lit, a little fainter while it is held down; the chip's edge is drawn faintly,
    // and more strongly while lit. The chip of the zone the range is on is filled with the
    // accent, its name in the ink. With the keyboard focus a chip has an outline around it;
    // pressed, the accent washes over it for a moment. Edges lie on whole physical pixels.
    {
        const auto chips = getZoneChips();
        const auto edge = Skin::snapToPixels (g, 1.0f);
        const auto onPixels = [pixelScale] (float position) { return std::round (position * pixelScale) / pixelScale; };

        for (size_t i = 0; i < numZones; ++i)
        {
            const auto zone = static_cast<Zone> (i);
            const auto* button = zoneButtons[i].get();
            const auto lit = button != nullptr && button->isLit();
            const auto down = button != nullptr && button->isDown();
            const auto on = zone == rangeIsOn;
            const auto flash = getZoneFlash (zone);
            const auto chip = juce::Rectangle<float>::leftTopRightBottom (onPixels (chips[i].getX()), onPixels (chips[i].getY()),
                                                                          onPixels (chips[i].getRight()), onPixels (chips[i].getBottom()));
            const auto radius = chip.getHeight() * 0.5f;

            if (on)
            {
                g.setColour (skin.getAccent().withAlpha (juce::jmin (1.0f, theme.zoneTint * chipOnFill)));
                g.fillRoundedRectangle (chip, radius);
            }

            if (flash > 0.0f)
            {
                g.setColour (skin.getAccent().withAlpha (zoneFlashWash * flash));
                g.fillRoundedRectangle (chip, radius);
            }

            g.setColour (on && ! lit ? skin.getAccent().withAlpha (theme.zoneChipEdge)
                                     : lit ? theme.ink.withAlpha (chipLitEdge) : theme.soft.withAlpha (chipEdge));
            g.drawRoundedRectangle (chip.reduced (edge * 0.5f), radius - edge * 0.5f, edge);

            skin.drawText (g, TextRole::tick, zoneTexts[i].name, chip.getCentreX(), chipCentreY, juce::Justification::horizontallyCentred,
                           down ? theme.ink.withAlpha (0.8f) : lit || on ? theme.ink : theme.soft);

            if (button != nullptr && button->showsFocus())
            {
                const auto ring = chip.expanded (focusRingGap);

                g.setColour (theme.ink.withAlpha (0.45f));
                g.drawRoundedRectangle (ring, ring.getHeight() * 0.5f, 1.25f);
            }
        }
    }

    // Handles. The one a value is being typed for stands out, as under the pointer.
    const auto editedPart = valueEditor == nullptr ? Part::none
                          : valueEditor->isForHighEdge() ? Part::high : Part::low;

    skin.drawThumb (g, { lowX, y }, hoveredPart == Part::low || draggedPart == Part::low || editedPart == Part::low);
    skin.drawThumb (g, { highX, y }, hoveredPart == Part::high || draggedPart == Part::high || editedPart == Part::high);

    // Read-out. A value that is being typed is in its field, not here.
    if (editedPart != Part::none)
    {
        const auto text = getReadoutSpan();

        g.reduceClipRegion (editedPart == Part::high
                                ? getLocalBounds().withRight (static_cast<int> (std::floor (text.highLeft)))
                                : getLocalBounds().withLeft (static_cast<int> (std::ceil (text.lowRight))));
    }

    skin.drawText (g, TextRole::readout, getReadout(), centreX, readoutCentreY,
                   juce::Justification::horizontallyCentred, theme.ink);
}

} // namespace creme::ui
