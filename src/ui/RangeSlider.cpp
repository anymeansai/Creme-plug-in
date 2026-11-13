#include "RangeSlider.h"

#include "Parameters.h"

#include <cmath>
#include <initializer_list>
#include <utility>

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

    // The CREAM zone: a bracket under the scale, its ends turned up towards it, and the
    // zone's name in a gap in the middle. UTF-8: \xe2\x80\x93 is an en dash, \xc2\xa0 a
    // space that a line never breaks at.
    constexpr float creamCentreY = 77.0f;       // the bracket's line, and the name centred on it
    constexpr float creamHookHeight = 5.0f;     // how far its ends turn up
    constexpr float creamLineWidth = 1.25f;
    constexpr float creamCornerRadius = 2.0f;
    constexpr float creamLabelGap = 5.0f;       // between the name and the line on either side
    const char* const creamLabel = "CREAM";
    const char* const creamTooltip = "The creamy zone (about 4\xe2\x80\x93" "16\xc2\xa0kHz): set the range here for a smooth, silky top.";
    const char* const creamDescription = "The creamy zone, about 4 to 16 kHz: set the range here for a smooth, silky top.";

    // The AIR zone
    constexpr float airBandHeight = 12.0f;      // the tint on the track, centred on it
    constexpr float airLabelCentreY = 21.0f;    // "AIR", over the middle of the zone
    const char* const airLabel = "AIR";
    const char* const airTooltip = "Air only (10\xe2\x80\x93" "20\xc2\xa0kHz): move the low handle up here to add air "
                                   "without touching the upper mids.";
    const char* const airDescription = "Air only, 10 to 20 kHz: move the low handle up here to add air without touching the upper mids.";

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
/** Stands in for one of the marked zones towards assistive technology: an invisible child
    over the zone that reads as a piece of text. Like the zone, it takes no clicks.
*/
class RangeSlider::ZoneProxy final : public juce::Component
{
public:
    ZoneProxy (const juce::String& name, const juce::String& text)
    {
        setTitle (name);
        setDescription (text);
        setInterceptsMouseClicks (false, false);
        setWantsKeyboardFocus (false);
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::staticText);
    }

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ZoneProxy)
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
                 "double-click the track to reset. Two zones are marked: CREAM, about 4 to 16 kHz, for a smooth, "
                 "silky top, and AIR, 10 to 20 kHz, for air only.");
    setWantsKeyboardFocus (false);

    lowProxy = std::make_unique<EdgeProxy> (*this, false);
    highProxy = std::make_unique<EdgeProxy> (*this, true);
    lowProxy->setTitle (lowParameter != nullptr ? lowParameter->getName (64) : juce::String ("Range Low"));
    highProxy->setTitle (highParameter != nullptr ? highParameter->getName (64) : juce::String ("Range High"));
    addAndMakeVisible (*lowProxy);
    addAndMakeVisible (*highProxy);

    creamProxy = std::make_unique<ZoneProxy> ("CREAM zone", creamDescription);
    airProxy = std::make_unique<ZoneProxy> ("AIR zone", airDescription);
    addAndMakeVisible (*creamProxy);
    addAndMakeVisible (*airProxy);

    // Screen readers go through the two edges first, then the zones, CREAM before AIR.
    // (None of them takes the keyboard focus.)
    auto readingOrder = 0;

    for (auto* proxy : std::initializer_list<juce::Component*> { lowProxy.get(), highProxy.get(), creamProxy.get(), airProxy.get() })
        proxy->setExplicitFocusOrder (++readingOrder);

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

juce::Rectangle<float> RangeSlider::getCreamZoneArea() const noexcept
{
    // The bracket and its name, with a little room around them. The scale above and the
    // read-out below stay outside.
    const auto left = xForProportion (proportionOf (creamZoneLowHz)) - 6.0f;
    const auto right = xForProportion (proportionOf (creamZoneHighHz)) + 6.0f;
    const auto top = creamCentreY - creamHookHeight - 3.0f;
    const auto bottom = creamCentreY + skin.getType (TextRole::tick).capHeight * 0.5f + 4.0f;

    return { left, top, right - left, bottom - top };
}

juce::Rectangle<float> RangeSlider::getAirZoneArea() const noexcept
{
    // From the top of its name to just below the tint, over the whole zone.
    const auto left = xForProportion (proportionOf (airZoneLowHz)) - airBandHeight * 0.5f;
    const auto right = xForProportion (proportionOf (airZoneHighHz)) + airBandHeight * 0.5f;
    const auto top = airLabelCentreY - skin.getType (TextRole::tick).capHeight * 0.5f - 4.0f;

    return { left, top, right - left, getTrackY() + airBandHeight * 0.5f + 2.0f - top };
}

juce::String RangeSlider::getTooltip()
{
    if (draggedPart != Part::none || ! isMouseOver (false))
        return {};

    switch (getZoneAt (getMouseXYRelative().toFloat()))
    {
        case Zone::cream:   return getCreamZoneTooltip();
        case Zone::air:     return getAirZoneTooltip();
        case Zone::none:    break;
    }

    return {};
}

RangeSlider::Zone RangeSlider::getZoneAt (juce::Point<float> position) const noexcept
{
    if (getCreamZoneArea().contains (position))
        return Zone::cream;

    // On a handle, the handle is what the pointer is about.
    const auto part = getPartAt (position);

    if (getAirZoneArea().contains (position) && part != Part::low && part != Part::high)
        return Zone::air;

    return Zone::none;
}

juce::String RangeSlider::getCreamZoneTooltip()
{
    return juce::String::fromUTF8 (creamTooltip);
}

juce::String RangeSlider::getAirZoneTooltip()
{
    return juce::String::fromUTF8 (airTooltip);
}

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

    if (creamProxy != nullptr)
        creamProxy->setBounds (getCreamZoneArea().getSmallestIntegerContainer());

    if (airProxy != nullptr)
        airProxy->setBounds (getAirZoneArea().getSmallestIntegerContainer());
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

    // The AIR zone: a tint around the track, a little stronger where the low handle usually
    // starts, and its name over it.
    {
        const auto zoneLeft = xForProportion (proportionOf (airZoneLowHz));
        const auto zoneRight = xForProportion (proportionOf (airZoneHighHz));
        const auto startRight = xForProportion (proportionOf (airStartHighHz));
        const auto radius = airBandHeight * 0.5f;
        const juce::Rectangle<float> band (zoneLeft - radius, y - radius, zoneRight - zoneLeft + airBandHeight, airBandHeight);

        g.setColour (skin.getAccent().withAlpha (theme.airZone));
        g.fillRoundedRectangle (band, radius);

        {
            const juce::Graphics::ScopedSaveState state (g);
            g.reduceClipRegion (band.withRight (startRight).getSmallestIntegerContainer());
            g.setColour (skin.getAccent().withAlpha (theme.airZoneStart - theme.airZone));
            g.fillRoundedRectangle (band, radius);
        }

        skin.drawText (g, TextRole::tick, airLabel, (zoneLeft + zoneRight) * 0.5f, airLabelCentreY,
                       juce::Justification::horizontallyCentred, theme.soft);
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

    // The CREAM zone: a bracket under the scale, its ends turned up towards it, with its name
    // in the middle. Its line lies on whole physical pixels, as the ticks do.
    {
        const auto thickness = Skin::snapToPixels (g, creamLineWidth);
        const auto onPixels = [pixelScale, thickness] (float centre)
        {
            return std::round ((centre - thickness * 0.5f) * pixelScale) / pixelScale + thickness * 0.5f;
        };

        const auto zoneLeft = onPixels (xForProportion (proportionOf (creamZoneLowHz)));
        const auto zoneRight = onPixels (xForProportion (proportionOf (creamZoneHighHz)));
        const auto middle = (zoneLeft + zoneRight) * 0.5f;
        const auto halfGap = skin.getTextWidth (TextRole::tick, creamLabel) * 0.5f + creamLabelGap;
        const auto lineY = onPixels (creamCentreY);
        const auto hookTop = lineY - creamHookHeight;

        juce::Path bracket;
        bracket.startNewSubPath (zoneLeft, hookTop);
        bracket.lineTo (zoneLeft, lineY);
        bracket.lineTo (middle - halfGap, lineY);
        bracket.startNewSubPath (middle + halfGap, lineY);
        bracket.lineTo (zoneRight, lineY);
        bracket.lineTo (zoneRight, hookTop);

        g.setColour (skin.getAccent().withAlpha (theme.creamZone));
        g.strokePath (bracket.createPathWithRoundedCorners (creamCornerRadius),
                      juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        skin.drawText (g, TextRole::tick, creamLabel, middle, creamCentreY,
                       juce::Justification::horizontallyCentred, theme.soft);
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
