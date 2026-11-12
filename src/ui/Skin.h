#pragma once

#include "Fonts.h"
#include "Theme.h"

namespace creme::ui
{

/** The pieces of text the interface is made of. */
enum class TextRole
{
    logo = 0,
    label,          // small uppercase captions
    switchLabel,    // "ACTIVE"
    valueLarge,     // the main knob's value
    value,          // the small knobs' values
    tick,           // frequency scale under the range slider
    readout,        // "5.0 kHz - 16 kHz"
    menuItem,
    menuHeader
};

inline constexpr size_t numTextRoles = 9;

/** A ready-to-draw font with the measurements needed to place it precisely. */
struct Type
{
    juce::Font font { juce::FontOptions() };
    float size = 12.0f;         // em size, logical pixels
    float capHeight = 8.4f;     // logical pixels
    float tracking = 0.0f;      // logical pixels added after each glyph
};

enum class KnobSize { large, small };

/** Fixed measurements of the controls, in logical pixels at 100 %. */
namespace metrics
{
    inline constexpr float largeKnobDiameter = 156.0f;   // outer diameter of the value ring
    inline constexpr float smallKnobDiameter = 64.0f;
    inline constexpr float largeRingWidth = 5.0f;
    inline constexpr float smallRingWidth = 3.0f;
    inline constexpr float capRatio = 0.72f;             // cap diameter / ring diameter
    inline constexpr float thumbDiameter = 18.0f;        // range slider handles
    inline constexpr float switchWidth = 34.0f;          // the "Active" switch in the header
    inline constexpr float switchHeight = 18.0f;
    inline constexpr float largeSwitchWidth = 38.0f;     // the "Smooth" switch between the small knobs
    inline constexpr float largeSwitchHeight = 20.0f;

    inline constexpr int menuMargin = 20;                // room around the menu panel for its shadow, which fades out 19 below it
    inline constexpr int menuPadding = 5;                // inside the panel, above and below the items

    constexpr float knobDiameter (KnobSize size) noexcept   { return size == KnobSize::large ? largeKnobDiameter : smallKnobDiameter; }
    constexpr float ringWidth (KnobSize size) noexcept      { return size == KnobSize::large ? largeRingWidth : smallRingWidth; }
}

/** Draws everything in the current look.

    One Skin belongs to one editor. It owns the theme, the fonts made for it and the
    cached bitmaps of the soft, expensive parts (shadows, glow, the dithered panel
    gradient), which are rebuilt only when the theme or the pixel scale changes.
    Hard edges are always drawn as vectors so they stay crisp at any size.
*/
class Skin final
{
public:
    Skin();
    ~Skin();

    void setTheme (ThemeId);
    const Theme& getTheme() const noexcept          { return theme; }
    const Type& getType (TextRole role) const noexcept;

    /** Physical pixels per logical unit for this context: window scale times display scale. */
    static float getPixelScale (const juce::Graphics&) noexcept;

    /** The nearest length that is a whole number of physical pixels, and at least one. */
    static float snapToPixels (const juce::Graphics&, float length) noexcept;

    //==============================================================================
    float getTextWidth (TextRole, const juce::String&) const;

    /** Draws one line of text. x is the left edge, centre or right edge according to the
        justification; the text's capital height is centred on centreY.
    */
    void drawText (juce::Graphics&, TextRole, const juce::String&, float x, float centreY,
                   juce::Justification horizontal, juce::Colour) const;

    //==============================================================================
    void fillPanel (juce::Graphics&, juce::Rectangle<int> area);
    void drawPanelEdge (juce::Graphics&, juce::Rectangle<int> area) const;

    /** A complete knob: halo, value ring, shadow, cap and pointer.
        glow is the strength of the halo, 0..1, in looks that have one.
    */
    void drawKnob (juce::Graphics&, juce::Point<float> centre, KnobSize, float proportion,
                   float startAngle, float endAngle, float glow, bool showFocus);

    /** A range-slider handle: a small cap. */
    void drawThumb (juce::Graphics&, juce::Point<float> centre, bool emphasised);

    /** A switch of any size: its parts keep their proportions. position runs from 0 (off) to 1 (on). */
    void drawSwitch (juce::Graphics&, juce::Rectangle<float> area, float position, bool showFocus) const;

    void drawGear (juce::Graphics&, juce::Rectangle<float> area, juce::Colour) const;

    /** A capital delta: the outline of an equilateral triangle standing on its base, sized to
        the area and placed so that it looks centred in it, alone or inside a circle.
    */
    void drawDelta (juce::Graphics&, juce::Rectangle<float> area, juce::Colour) const;

    void drawCheckMark (juce::Graphics&, juce::Rectangle<float> area, juce::Colour) const;
    void drawMenuBackground (juce::Graphics&, juce::Rectangle<float> window) const;
    void drawResizeGrip (juce::Graphics&, juce::Rectangle<float> area, bool emphasised) const;

private:
    enum class Sprite { largeShadow = 0, smallShadow, largeGlow, smallGlow, thumbShadow };
    static constexpr size_t numSprites = 5;

    struct CachedSprite
    {
        juce::Image image;
        float halfExtent = 0.0f;    // logical half-size of the square the image covers
        float pixelScale = 0.0f;
    };

    const CachedSprite& getSprite (Sprite, float contextScale);
    void drawSprite (juce::Graphics&, Sprite, juce::Point<float> centre, float opacity);
    void drawCap (juce::Graphics&, juce::Point<float> centre, float radius, float detailScale) const;
    void rebuildType();
    void clearCaches();

    juce::SharedResourcePointer<FontLibrary> fonts;
    Theme theme;
    std::array<Type, numTextRoles> type;
    std::array<CachedSprite, numSprites> sprites;
    juce::Image panelStrip;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Skin)
};

} // namespace creme::ui
