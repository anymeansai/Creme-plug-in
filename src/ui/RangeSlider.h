#pragma once

#include "Skin.h"

namespace creme
{
    class MeterSource;
}

namespace creme::ui
{

class PinkBalanceIndicator;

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

    Beside the read-out sits the pink-balance glow (PinkBalanceIndicator); while the pointer
    is over it, its value stands in place of the read-out.

    Every change goes through a juce::ParameterAttachment with a begin/end gesture,
    so host automation and undo behave. The control always draws a legal range, even
    if the host automates the two parameters into an illegal pair.
*/
class RangeSlider final : public juce::Component,
                          private juce::TextEditor::Listener
{
public:
    /** The meter is the one the pink-balance glow shows; without one the glow stays idle. */
    RangeSlider (Skin&, juce::AudioProcessorValueTreeState&, MeterSource* = nullptr);
    ~RangeSlider() override;

    static constexpr int preferredHeight = 96;

    /** Opens a field for typing a value for one edge, in place of that edge's half of the
        read-out, as a double-click on its handle does. Return applies what was typed, as
        one complete gesture; Escape, or a click anywhere else, leaves the edge alone.
    */
    void showValueEditor (bool highEdge);

    /** Closes that field. What was typed is applied if asked for, and otherwise forgotten. */
    void hideValueEditor (bool applyTypedValue);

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

private:
    enum class Part { none, low, high, bar };

    class EdgeProxy;
    friend class EdgeProxy;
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
    float getEdge (bool highEdge) const noexcept;

    void parameterChanged();
    void setHoveredPart (Part);
    void updateProxies();
    void placeValueEditor();

    // The pink-balance glow
    void placeIndicator();
    bool isOverIndicator (juce::Point<float>) const noexcept;
    void setIndicatorHovered (bool);
    void repaintReadout();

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
    std::unique_ptr<PinkBalanceIndicator> pinkIndicator;
    bool indicatorHovered = false;              // whether the pointer is over it
    std::unique_ptr<ValueEditor> valueEditor;   // there only while a value is being typed
    bool valueTyped = false;                    // whether its text has been touched

    // Destroyed first, so that no parameter callback can arrive during destruction.
    std::unique_ptr<juce::ParameterAttachment> lowAttachment, highAttachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RangeSlider)
};

} // namespace creme::ui
