#pragma once

#include "Skin.h"

namespace creme::ui
{

/** The frequency range control: two handles on one logarithmic track from 1 kHz to
    20 kHz, setting the "lowFreq" and "highFreq" parameters.

      - drag a handle to move one edge; it stops where the range would become
        narrower than creme::params::minRangeRatio;
      - drag the bar between the handles to move both and keep their ratio;
      - click the track outside the range to bring the nearer handle there;
      - hold Shift (or Ctrl/Cmd) for fine adjustment;
      - the mouse wheel nudges the handle nearest the pointer;
      - double-click a handle, or its half of the read-out, to type a value for that edge;
      - double-click the track to reset both edges to their defaults.

    Two zones are marked on it, and they overlap from 10 to 16 kHz:
      - CREAM, about 4 to 16 kHz, where the range sits for a smooth, silky top (and where a
        new instance starts): a bracket under the scale, with its name in the middle;
      - AIR, 10 to 20 kHz, for air only: a tint around the track with its name over it, its
        first part (10 to 12 kHz, where the low handle usually starts for air) a little stronger.
    A click on a zone sets the range to it, as one gesture on the two parameters: for CREAM
    on its bracket or its name, for AIR on its name only, with a little room around it. The
    tint is on the track, and the track stays the handles': a press there moves a handle or
    the bar as it always did, and so does the wheel, also over AIR's name. Under the pointer
    a zone lights up and the pointer becomes a hand; clicked, it flashes for a moment. Each
    zone has a tooltip, is a button to a screen reader (after the two edges), and takes the
    keyboard focus, where Return or Space presses it. (The edges do not take the focus.)
    Only Tab gives a zone the focus. A click on a zone leaves the focus where it was, so
    that Space still reaches the host afterwards, and a click on the rest of the slider
    does with it what it did before there were zones to press.

    Every change goes through a juce::ParameterAttachment with a begin/end gesture,
    so host automation and undo behave. The control always draws a legal range, even
    if the host automates the two parameters into an illegal pair.
*/
class RangeSlider final : public juce::Component,
                          private juce::TextEditor::Listener,
                          private juce::Timer
{
public:
    RangeSlider (Skin&, juce::AudioProcessorValueTreeState&);
    ~RangeSlider() override;

    /** The CREAM zone, in Hz. */
    static constexpr float creamZoneLowHz = 4000.0f;
    static constexpr float creamZoneHighHz = 16000.0f;

    /** The AIR zone, in Hz, and the part of it where the low handle usually starts. */
    static constexpr float airZoneLowHz = 10000.0f;
    static constexpr float airZoneHighHz = 20000.0f;
    static constexpr float airStartHighHz = 12000.0f;

    static constexpr int preferredHeight = 106;

    /** Opens a field for typing a value for one edge, in place of that edge's half of the
        read-out, as a double-click on its handle does. Return applies what was typed, as
        one complete gesture; Escape, or a click anywhere else, leaves the edge alone.
    */
    void showValueEditor (bool highEdge);

    /** Closes that field. What was typed is applied if asked for, and otherwise forgotten. */
    void hideValueEditor (bool applyTypedValue);

    /** What the zones' tooltips say. */
    static juce::String getCreamZoneTooltip();
    static juce::String getAirZoneTooltip();

    /** The component ids of the two zones' buttons, which are children of the slider. */
    static constexpr const char* creamZoneId = "range-cream";
    static constexpr const char* airZoneId = "range-air";

    void paint (juce::Graphics&) override;
    void resized() override;
    void lookAndFeelChanged() override;

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;
    std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() override;

private:
    enum class Part { none, low, high, bar };
    enum class Zone { none, cream, air };

    class EdgeProxy;
    friend class EdgeProxy;
    class ZoneButton;
    class FocusTraverser;
    class ValueEditor;

    struct Range { float low, high; };
    struct ReadoutSpan { float left, lowRight, highLeft, right; };     // of the read-out's text and its two values

    // The legal range currently shown
    Range getShownRange() const noexcept;
    juce::String getReadout() const;

    // Geometry
    float getTrackLeft() const noexcept;
    float getTrackRight() const noexcept;
    float getTrackY() const noexcept;
    float xForProportion (float proportion) const noexcept;
    float proportionForX (float x) const noexcept;
    Part getPartAt (juce::Point<float>) const noexcept;
    Part getNearestHandle (float x) const noexcept;
    ReadoutSpan getReadoutSpan() const;
    Part getReadoutHalfAt (juce::Point<float>) const;
    juce::Rectangle<int> getCreamZoneArea() const noexcept;
    juce::Rectangle<int> getAirLabelArea() const noexcept;

    // Legal values
    float snapLow (float hz) const noexcept;
    float snapHigh (float hz) const noexcept;
    float getLegalLow (float wantedHz, float highHz) const noexcept;
    float getLegalHigh (float wantedHz, float lowHz) const noexcept;

    // Changing the parameters
    void beginGesture (Part);
    void endGesture();
    void moveDraggedPartTo (float proportion);
    void setEdgeAsCompleteGesture (bool highEdge, float hz);
    void setRangeToZone (Zone);
    float getEdge (bool highEdge) const noexcept;

    // The moment of light a zone gets when it is pressed
    void flashZone (Zone);
    float getZoneFlash (Zone) const noexcept;
    void timerCallback() override;

    void parameterChanged();
    void setHoveredPart (Part);
    void updateProxies();
    void placeValueEditor();

    void textEditorTextChanged (juce::TextEditor&) override;
    void textEditorReturnKeyPressed (juce::TextEditor&) override;
    void textEditorEscapeKeyPressed (juce::TextEditor&) override;
    void textEditorFocusLost (juce::TextEditor&) override;

    Skin& skin;
    juce::RangedAudioParameter* lowParameter = nullptr;
    juce::RangedAudioParameter* highParameter = nullptr;

    float lowHz, highHz;                    // as the parameters have them, legal or not

    Part hoveredPart = Part::none;
    Part draggedPart = Part::none;
    Part clickedPart = Part::none;          // what the first click of a double-click landed on
    bool fineDrag = false;
    float dragProportion = 0.0f;            // where the dragged edge (the low one, for the bar) wants to be
    float grabOffset = 0.0f;                // pointer x minus the dragged edge's x when it was grabbed
    float dragSpan = 0.0f;                  // width of the range in track proportions, while dragging the bar
    float lastDragX = 0.0f;
    float wheelTravel = 0.0f;               // wheel movement still too small to move an edge, in track proportions
    bool wheelOnHighEdge = false;           // the edge it is meant for
    juce::Time lastWheelTime;               // of the last wheel movement that was for an edge

    std::unique_ptr<EdgeProxy> lowProxy, highProxy;
    std::unique_ptr<ZoneButton> creamButton, airButton;
    Zone flashedZone = Zone::none;              // the zone that was pressed a moment ago,
    juce::uint32 flashStart = 0;                // and when
    std::unique_ptr<ValueEditor> valueEditor;   // there only while a value is being typed
    bool valueTyped = false;                    // whether its text has been touched

    // Destroyed first, so that no parameter callback can arrive during destruction.
    std::unique_ptr<juce::ParameterAttachment> lowAttachment, highAttachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RangeSlider)
};

} // namespace creme::ui
