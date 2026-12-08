#include "Skin.h"

#include "CremeAssets.h"

#include <cmath>
#include <vector>

// Ember's two typefaces, from the fonts embedded in the plug-in. (Nothing here is set in the
// light weight of DM Mono, which is not embedded: the regular stands in for it.)
ember::FontSources ember::fontSources()
{
    namespace assets = CremeAssets;

    FontSources sources;
    sources.labelRegular  = { assets::SpaceGroteskRegular_ttf,  static_cast<size_t> (assets::SpaceGroteskRegular_ttfSize) };
    sources.labelMedium   = { assets::SpaceGroteskMedium_ttf,   static_cast<size_t> (assets::SpaceGroteskMedium_ttfSize) };
    sources.labelSemibold = { assets::SpaceGroteskSemiBold_ttf, static_cast<size_t> (assets::SpaceGroteskSemiBold_ttfSize) };
    sources.monoLight     = { assets::DMMonoRegular_ttf,        static_cast<size_t> (assets::DMMonoRegular_ttfSize) };
    sources.monoRegular   = { assets::DMMonoRegular_ttf,        static_cast<size_t> (assets::DMMonoRegular_ttfSize) };
    sources.monoMedium    = { assets::DMMonoMedium_ttf,         static_cast<size_t> (assets::DMMonoMedium_ttfSize) };
    return sources;
}

namespace creme::ui
{
namespace
{
    //==============================================================================
    /** exp (-x) * I0 (x): the exponentially scaled modified Bessel function of the first
        kind and order zero, from the polynomial approximations in Abramowitz & Stegun 9.8.
    */
    double scaledBesselI0 (double x) noexcept
    {
        if (x < 3.75)
        {
            const auto t = (x / 3.75) * (x / 3.75);
            const auto i0 = 1.0 + t * (3.5156229 + t * (3.0899424 + t * (1.2067492
                              + t * (0.2659732 + t * (0.0360768 + t * 0.0045813)))));
            return i0 * std::exp (-x);
        }

        const auto t = 3.75 / x;
        const auto p = 0.39894228 + t * (0.01328592 + t * (0.00225319 + t * (-0.00157565
                         + t * (0.00916281 + t * (-0.02057706 + t * (0.02635537
                         + t * (-0.01647633 + t * 0.00392377)))))));
        return p / std::sqrt (x);
    }

    /** The opacity, at distance r from its centre, of an opaque disc after a Gaussian blur
        of standard deviation sigma. This is exactly what a CSS box-shadow of a round element
        looks like (its blur radius is twice sigma).
    */
    double blurredDiscCoverage (double r, double radius, double sigma) noexcept
    {
        if (sigma < 1.0e-3)
            return r <= radius ? 1.0 : 0.0;

        const auto lower = juce::jmax (0.0, r - 6.0 * sigma);
        const auto upper = juce::jmin (radius, r + 6.0 * sigma);

        if (upper <= lower)
            return 0.0;

        const auto variance = sigma * sigma;

        const auto integrand = [r, sigma, variance] (double rho)
        {
            const auto d = (r - rho) / sigma;
            return rho / variance * std::exp (-0.5 * d * d) * scaledBesselI0 (r * rho / variance);
        };

        constexpr int steps = 96;   // Simpson's rule
        const auto h = (upper - lower) / steps;
        auto sum = integrand (lower) + integrand (upper);

        for (int i = 1; i < steps; ++i)
            sum += integrand (lower + h * i) * ((i & 1) != 0 ? 4.0 : 2.0);

        return juce::jlimit (0.0, 1.0, sum * h / 3.0);
    }

    /** Renders a blurred disc of the given colour into a square image at the given pixel scale. */
    juce::Image renderBlurredDisc (float radius, float blur, juce::Colour colour, float pixelScale, float& halfExtent)
    {
        const auto sigma = juce::jmax (0.05f, blur * 0.5f);
        const auto reach = radius + sigma * 3.2f + 1.0f;   // past this the shadow is invisible
        const auto sizeInPixels = juce::jlimit (2, 4096, static_cast<int> (std::ceil (2.0f * reach * pixelScale)));
        halfExtent = static_cast<float> (sizeInPixels) / (2.0f * pixelScale);

        // The radial profile, tabulated finely enough to interpolate linearly.
        constexpr int tableSize = 384;
        std::vector<float> table (static_cast<size_t> (tableSize) + 2);
        const auto tableReach = halfExtent * 1.4143f;

        for (size_t i = 0; i < table.size(); ++i)
            table[i] = static_cast<float> (blurredDiscCoverage (static_cast<double> (tableReach) * static_cast<double> (i) / tableSize,
                                                                static_cast<double> (radius),
                                                                static_cast<double> (sigma)));

        juce::Image image (juce::Image::ARGB, sizeInPixels, sizeInPixels, true);

        {
            juce::Image::BitmapData pixels (image, juce::Image::BitmapData::writeOnly);
            const auto centre = static_cast<float> (sizeInPixels) * 0.5f;
            const auto toTable = static_cast<float> (tableSize) / (tableReach * pixelScale);

            for (int y = 0; y < sizeInPixels; ++y)
            {
                const auto dy = static_cast<float> (y) + 0.5f - centre;

                for (int x = 0; x < sizeInPixels; ++x)
                {
                    const auto dx = static_cast<float> (x) + 0.5f - centre;
                    const auto position = juce::jmin (static_cast<float> (tableSize), std::sqrt (dx * dx + dy * dy) * toTable);
                    const auto index = static_cast<size_t> (position);
                    const auto coverage = table[index] + (table[index + 1] - table[index]) * (position - static_cast<float> (index));

                    pixels.setPixelColour (x, y, colour.withMultipliedAlpha (coverage));
                }
            }
        }

        return image;
    }

    float measureCapHeight (const juce::Font& font, float fallback)
    {
        juce::GlyphArrangement glyphs;
        glyphs.addLineOfText (font, "H", 0.0f, 0.0f);

        juce::Path outline;
        glyphs.createPath (outline);

        const auto height = -outline.getBounds().getY();
        return height > 0.5f ? height : fallback;
    }

    juce::Rectangle<float> squareAround (juce::Point<float> centre, float radius) noexcept
    {
        return { centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f };
    }
}

//==============================================================================
Skin::Skin()
{
    setTheme (defaultTheme);
}

Skin::~Skin() = default;

void Skin::setTheme (ThemeId id)
{
    theme = makeTheme (id);
    rebuildType();
    clearCaches();
}

void Skin::rebuildType()
{
    const auto make = [this] (TextRole role, const TextStyle& style)
    {
        auto& t = type[static_cast<size_t> (role)];
        t.font = fonts->createFont (style);
        t.size = style.size;
        t.tracking = style.tracking * style.size;
        t.capHeight = measureCapHeight (t.font, style.size * 0.7f);
    };

    make (TextRole::logo,        theme.type.logo);
    make (TextRole::label,       theme.type.label);
    make (TextRole::switchLabel, theme.type.switchLabel);
    make (TextRole::valueLarge,  theme.type.valueLarge);
    make (TextRole::value,       theme.type.value);
    make (TextRole::tick,        theme.type.tick);
    make (TextRole::readout,     theme.type.readout);
    make (TextRole::menuItem,    theme.type.menuItem);
    make (TextRole::menuHeader,  theme.type.menuHeader);
    make (TextRole::helpTitle,   theme.type.helpTitle);
    make (TextRole::help,        theme.type.help);
    make (TextRole::helpStrong,  theme.type.helpStrong);
    make (TextRole::tooltip,     theme.type.tooltip);
}

void Skin::clearCaches()
{
    for (auto& sprite : sprites)
        sprite = {};
}

const Type& Skin::getType (TextRole role) const noexcept
{
    return type[juce::jmin (static_cast<size_t> (role), numTextRoles - 1)];
}

void Skin::setSmoothAmount (float amount) noexcept
{
    smoothAmount = juce::jlimit (0.0f, 1.0f, amount);
}

juce::Colour Skin::getAccent() const noexcept
{
    return theme.accent.interpolatedWith (theme.smoothAccent, smoothAmount);
}

juce::Colour Skin::getMenuHighlight() const noexcept
{
    return theme.menuHighlight.interpolatedWith (theme.smoothAccent.withAlpha (theme.menuHighlight.getFloatAlpha()),
                                                 smoothAmount);
}

float Skin::getPixelScale (const juce::Graphics& g) noexcept
{
    const auto scale = g.getInternalContext().getPhysicalPixelScaleFactor();
    return std::isfinite (scale) ? juce::jlimit (0.25f, 16.0f, scale) : 1.0f;
}

float Skin::snapToPixels (const juce::Graphics& g, float length) noexcept
{
    const auto scale = getPixelScale (g);
    return juce::jmax (1.0f, std::round (length * scale)) / scale;
}

//==============================================================================
float Skin::getTextWidth (TextRole role, const juce::String& text) const
{
    if (text.isEmpty())
        return 0.0f;

    const auto& t = getType (role);
    return juce::jmax (0.0f, juce::GlyphArrangement::getStringWidth (t.font, text) - t.tracking);
}

void Skin::drawText (juce::Graphics& g, TextRole role, const juce::String& text, float x, float centreY,
                     juce::Justification horizontal, juce::Colour colour) const
{
    if (text.isEmpty() || colour.isTransparent())
        return;

    const auto& t = getType (role);

    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText (t.font, text, 0.0f, 0.0f);

    const auto numGlyphs = glyphs.getNumGlyphs();

    if (numGlyphs == 0)
        return;

    // Tracking is added after every glyph; the space after the last one is not part of the word.
    const auto bounds = glyphs.getBoundingBox (0, numGlyphs, true);
    const auto width = juce::jmax (0.0f, bounds.getWidth() - t.tracking);

    auto left = x - bounds.getX();

    if (horizontal.testFlags (juce::Justification::horizontallyCentred))
        left -= width * 0.5f;
    else if (horizontal.testFlags (juce::Justification::right))
        left -= width;

    glyphs.moveRangeOfGlyphs (0, numGlyphs, left, centreY + t.capHeight * 0.5f);

    g.setColour (colour);
    glyphs.draw (g);
}

//==============================================================================
void Skin::fillPanel (juce::Graphics& g, juce::Rectangle<int> area)
{
    if (area.isEmpty())
        return;

    ember::chassis (g, area.toFloat());
}

void Skin::drawPanelEdge (juce::Graphics& g, juce::Rectangle<int> area) const
{
    const auto line = snapToPixels (g, 1.0f);
    const auto r = area.toFloat();

    g.setColour (theme.edge);
    g.fillRect (r.withHeight (line));
    g.fillRect (r.withTop (r.getBottom() - line));
    g.fillRect (r.withWidth (line));
    g.fillRect (r.withLeft (r.getRight() - line));

    // The chassis catches the light along its top edge, just inside the dark one.
    g.setColour (juce::Colours::white.withAlpha (0.07f));
    g.fillRect (r.reduced (line, 0.0f).withY (r.getY() + line).withHeight (line));
}

void Skin::drawHeaderRule (juce::Graphics& g, juce::Rectangle<int> panel, int y) const
{
    ember::grooveH (g, static_cast<float> (panel.getX() + 1), static_cast<float> (y), static_cast<float> (panel.getWidth() - 2));
}

void Skin::drawTrack (juce::Graphics& g, juce::Rectangle<float> bar) const
{
    const auto radius = bar.getHeight() * 0.5f;

    // A slot in the chassis: black, lit along its lower edge.
    g.setColour (juce::Colours::white.withAlpha (0.085f));
    g.fillRoundedRectangle (bar.expanded (1.0f).translated (0.0f, 1.0f), radius + 1.0f);
    g.setColour (juce::Colour (0xff040506));
    g.fillRoundedRectangle (bar.expanded (1.0f), radius + 1.0f);
    g.setColour (theme.track.withAlpha (0.55f));
    g.fillRoundedRectangle (bar, radius);
}

void Skin::drawLitBar (juce::Graphics& g, juce::Rectangle<float> bar) const
{
    const auto radius = bar.getHeight() * 0.5f;
    const auto accent = getAccent();

    // It glows: the light it throws on the chassis, then the bar, brightest along its top.
    g.setColour (accent.withAlpha (0.1f));
    g.fillRoundedRectangle (bar.expanded (4.0f), radius + 4.0f);
    g.setColour (accent.withAlpha (0.2f));
    g.fillRoundedRectangle (bar.expanded (2.0f), radius + 2.0f);

    g.setGradientFill (juce::ColourGradient (accent.interpolatedWith (juce::Colours::white, 0.35f), 0.0f, bar.getY(),
                                             accent, 0.0f, bar.getBottom(), false));
    g.fillRoundedRectangle (bar, radius);
}

void Skin::drawActivityLight (juce::Graphics& g, juce::Rectangle<float> light, float lit, float presence) const
{
    const auto amount = juce::jlimit (0.0f, 1.0f, lit);
    const auto accent = getAccent();
    const auto dim = theme.soft.withAlpha (theme.smoothActivityDim);
    const auto radius = light.getHeight() * 0.4f;

    if (amount > 0.01f)
    {
        g.setColour (accent.withAlpha (0.22f * amount * presence));
        g.fillRoundedRectangle (light.expanded (2.5f), radius + 2.5f);
    }

    g.setColour (dim.interpolatedWith (accent, amount).withMultipliedAlpha (presence));
    g.fillRoundedRectangle (light, radius);
}

//==============================================================================
const Skin::CachedSprite& Skin::getSprite (Sprite id, float contextScale)
{
    // These are soft shapes: there is nothing to gain from more than two image pixels per
    // logical pixel, and rounding the scale up to the next quarter means a window that is
    // being dragged to a new size re-renders them a few times, not on every frame.
    const auto pixelScale = juce::jlimit (0.5f, 2.0f, std::ceil (contextScale * 4.0f - 0.01f) * 0.25f);

    auto& sprite = sprites[static_cast<size_t> (id)];

    if (sprite.image.isValid() && std::abs (sprite.pixelScale - pixelScale) < 0.01f)
        return sprite;

    const auto largeCap = metrics::largeKnobDiameter * metrics::capRatio * 0.5f;
    const auto& cap = theme.cap;

    auto radius = largeCap;
    auto blur = 0.0f;
    juce::Colour colour;
    auto wanted = false;

    switch (id)
    {
        case Sprite::thumbShadow:   radius = metrics::thumbDiameter * 0.5f;
                                    blur = cap.drop.blur * 0.45f;
                                    colour = cap.drop.colour;
                                    wanted = cap.drop.enabled;
                                    break;
        case Sprite::smoothGlow:    radius = largeCap;
                                    blur = cap.smoothGlow.blur;
                                    colour = cap.smoothGlow.colour.withAlpha (1.0f);
                                    wanted = cap.smoothGlow.enabled;
                                    break;
    }

    sprite = {};
    sprite.pixelScale = pixelScale;

    if (wanted)
        sprite.image = renderBlurredDisc (radius, blur, colour, pixelScale, sprite.halfExtent);

    return sprite;
}

void Skin::drawSprite (juce::Graphics& g, Sprite id, juce::Point<float> centre, float opacity)
{
    if (opacity <= 0.003f)
        return;

    const auto& sprite = getSprite (id, getPixelScale (g));

    if (sprite.image.isNull())
        return;

    g.setOpacity (juce::jmin (1.0f, opacity));
    g.drawImage (sprite.image, squareAround (centre, sprite.halfExtent));
}

void Skin::drawCap (juce::Graphics& g, juce::Point<float> centre, float radius) const
{
    const auto& cap = theme.cap;
    const auto bounds = squareAround (centre, radius);

    // Lit from the upper left; the gradient reaches the farthest corner of the cap's box.
    const auto lightX = bounds.getX() + bounds.getWidth() * 0.35f;
    const auto lightY = bounds.getY() + bounds.getHeight() * 0.28f;
    const auto reach = bounds.getWidth() * std::hypot (0.65f, 0.72f);

    juce::ColourGradient gradient (cap.highlight, lightX, lightY, cap.shade, lightX + reach, lightY, true);
    gradient.addColour (static_cast<double> (cap.bodyStop), cap.body);
    g.setGradientFill (gradient);
    g.fillEllipse (bounds);
}

void Skin::drawKnob (juce::Graphics& g, juce::Point<float> centre, KnobSize size, float proportion, bool lit, bool showFocus)
{
    const auto large = size == KnobSize::large;
    const auto diameter = metrics::knobDiameter (size);
    const auto position = juce::jlimit (0.0f, 1.0f, proportion);

    // While Smooth is on, the large knob gains a glow.
    if (large)
        drawSprite (g, Sprite::smoothGlow, centre, theme.cap.smoothGlow.colour.getFloatAlpha() * smoothAmount);

    // Ember's knob: a dark cap in a metal collar (knurled on the large one), a ring of LEDs
    // lit up to the value along the heat ramp, and a lit pointer.
    ember::drawKnobBody (g, centre, juce::roundToInt (diameter), large);
    ember::ledRing (g, centre, diameter, position, large ? 31 : 13, large ? 4.2f : 2.8f, lit);
    ember::knobPointer (g, centre, diameter, position, large);

    if (showFocus)
    {
        g.setColour (theme.ink.withAlpha (0.45f));
        g.drawEllipse (squareAround (centre, diameter * 0.5f + 5.0f), 1.25f);
    }
}

void Skin::drawThumb (juce::Graphics& g, juce::Point<float> centre, bool emphasised)
{
    const auto radius = metrics::thumbDiameter * 0.5f;

    if (emphasised)
    {
        g.setColour (getAccent().withAlpha (0.28f));
        g.fillEllipse (squareAround (centre, radius + 5.0f));
    }

    if (theme.cap.drop.enabled)
        drawSprite (g, Sprite::thumbShadow, centre.translated (0.0f, theme.cap.drop.offsetY * 0.4f), 1.0f);

    // A small metal cap with a lamp in its middle, in the accent.
    const auto accent = getAccent();

    g.setColour (juce::Colours::black.withAlpha (0.7f));
    g.fillEllipse (squareAround (centre, radius + 1.0f));

    drawCap (g, centre, radius);

    g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (emphasised ? 0.42f : 0.3f), 0.0f, centre.y - radius,
                                             juce::Colours::white.withAlpha (0.0f), 0.0f, centre.y - radius * 0.3f, false));
    g.drawEllipse (squareAround (centre, radius - 0.5f), 1.0f);

    g.setColour (juce::Colours::black.withAlpha (0.55f));
    g.fillEllipse (squareAround (centre, 3.6f));
    g.setColour (accent.withAlpha (0.35f));
    g.fillEllipse (squareAround (centre, 3.6f));
    g.setColour (accent.interpolatedWith (juce::Colours::white, 0.45f));
    g.fillEllipse (squareAround (centre, 2.1f));
}

//==============================================================================
void Skin::drawSwitch (juce::Graphics& g, juce::Rectangle<float> area, float position, bool showFocus) const
{
    const auto on = juce::jlimit (0.0f, 1.0f, position);
    const auto inset = area.getHeight() / 9.0f;     // 2 around the thumb of the header's switch
    const auto thumb = area.getHeight() - inset * 2.0f;

    // A slide switch: a slot in the chassis and a metal thumb that lights up as it goes on.
    const auto radius = area.getHeight() * 0.5f;
    const auto accent = getAccent();
    const auto white = [] (float alpha) { return juce::Colours::white.withAlpha (alpha); };
    const auto black = [] (float alpha) { return juce::Colours::black.withAlpha (alpha); };

    g.setColour (white (0.085f));
    g.fillRoundedRectangle (area.translated (0.0f, 1.0f), radius);
    g.setColour (ember::col::well);
    g.fillRoundedRectangle (area, radius);

    {
        const juce::Graphics::ScopedSaveState state (g);
        juce::Path slot;
        slot.addRoundedRectangle (area, radius);
        g.reduceClipRegion (slot);
        g.setGradientFill (juce::ColourGradient (black (0.95f), 0.0f, area.getY(), black (0.0f), 0.0f, area.getY() + 3.0f, false));
        g.fillRect (area.withHeight (4.0f));
    }

    g.setColour (accent.withAlpha (0.5f * on));
    g.drawRoundedRectangle (area.reduced (0.5f), radius - 0.5f, 1.0f);

    const auto knob = juce::Rectangle<float> (area.getX() + inset + (area.getWidth() - inset * 2.0f - thumb) * on,
                                              area.getY() + inset, thumb, thumb);

    // The light it throws while on, and the shadow under it.
    g.setColour (accent.withAlpha (0.16f * on));
    g.fillEllipse (knob.expanded (4.0f));
    g.setColour (accent.withAlpha (0.3f * on));
    g.fillEllipse (knob.expanded (2.0f));
    g.setColour (black (0.7f));
    g.fillEllipse (knob.translated (0.0f, 1.0f));

    const auto lightX = knob.getX() + thumb * 0.35f;
    const auto lightY = knob.getY() + thumb * 0.3f;
    const auto mix = [on] (juce::Colour off, juce::Colour lit) { return off.interpolatedWith (lit, on); };

    juce::ColourGradient metal (mix (juce::Colour (0xff6e7381), accent.interpolatedWith (juce::Colours::white, 0.75f)), lightX, lightY,
                                mix (juce::Colour (0xff2a2d35), accent.darker (0.45f)), lightX + thumb * 0.9f, lightY, true);
    metal.addColour (0.55, mix (juce::Colour (0xff454953), accent));
    g.setGradientFill (metal);
    g.fillEllipse (knob);

    if (showFocus)
    {
        g.setColour (theme.ink.withAlpha (0.45f));
        g.drawRoundedRectangle (area.expanded (3.0f), radius + 3.0f, 1.25f);
    }
}

void Skin::drawGear (juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour) const
{
    const auto size = juce::jmin (area.getWidth(), area.getHeight());
    const auto centre = area.getCentre();
    const auto tip = size * 0.5f;
    const auto root = tip * 0.72f;

    constexpr int teeth = 8;
    const auto pitch = juce::MathConstants<float>::twoPi / teeth;

    juce::Path gear;

    for (int i = 0; i < teeth; ++i)
    {
        const auto a = pitch * static_cast<float> (i);

        const auto rootStart = centre.getPointOnCircumference (root, a - pitch * 0.31f);
        const auto tipStart  = centre.getPointOnCircumference (tip,  a - pitch * 0.19f);
        const auto tipEnd    = centre.getPointOnCircumference (tip,  a + pitch * 0.19f);
        const auto rootEnd   = centre.getPointOnCircumference (root, a + pitch * 0.31f);

        if (i == 0)
            gear.startNewSubPath (rootStart);
        else
            gear.lineTo (rootStart);

        gear.lineTo (tipStart);
        gear.lineTo (tipEnd);
        gear.lineTo (rootEnd);
    }

    gear.closeSubPath();
    gear = gear.createPathWithRoundedCorners (size * 0.05f);
    gear.addEllipse (squareAround (centre, tip * 0.33f));
    gear.setUsingNonZeroWinding (false);

    g.setColour (colour);
    g.fillPath (gear);
}

void Skin::drawDelta (juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour) const
{
    const auto size = juce::jmin (area.getWidth(), area.getHeight());
    const auto lineWidth = size * 0.1f;

    // A triangle looks centred a little below the point its corners are equally far from.
    const auto centre = area.getCentre().translated (0.0f, size * 0.05f);

    // Drawn as a path, not as text: the embedded fonts have no Greek letters.
    juce::Path triangle;
    triangle.addPolygon (centre, 3, (size - lineWidth) * 0.5f);

    g.setColour (colour);
    g.strokePath (triangle, juce::PathStrokeType (lineWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void Skin::drawQuestionMark (juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour) const
{
    const auto size = area.getHeight();
    const auto lineWidth = size * 0.11f;
    const auto x = area.getCentreX();
    const auto top = area.getY();

    // Drawn as a path, like the delta: the same mark in every look, crisp at every size.
    // The hook: most of a circle, from its left round over the top, running out into the stem.
    const auto radius = size * 0.235f;
    const auto hookCentreY = top + lineWidth * 0.5f + radius;

    juce::Path mark;
    mark.addCentredArc (x, hookCentreY, radius, radius, 0.0f,
                        juce::MathConstants<float>::pi * -0.56f, juce::MathConstants<float>::pi * 0.82f, true);
    mark.quadraticTo (x, hookCentreY + radius * 1.18f, x, top + size * 0.68f);

    g.setColour (colour);
    g.strokePath (mark, juce::PathStrokeType (lineWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const auto dot = lineWidth * 0.68f;
    g.fillEllipse (squareAround ({ x, area.getBottom() - dot }, dot));
}

void Skin::drawCross (juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour) const
{
    const auto size = juce::jmin (area.getWidth(), area.getHeight());
    const auto lineWidth = size * 0.14f;
    const auto arm = (size - lineWidth) * 0.5f;
    const auto centre = area.getCentre();

    juce::Path cross;
    cross.startNewSubPath (centre.x - arm, centre.y - arm);
    cross.lineTo (centre.x + arm, centre.y + arm);
    cross.startNewSubPath (centre.x + arm, centre.y - arm);
    cross.lineTo (centre.x - arm, centre.y + arm);

    g.setColour (colour);
    g.strokePath (cross, juce::PathStrokeType (lineWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void Skin::drawCheckMark (juce::Graphics& g, juce::Rectangle<float> area, juce::Colour colour) const
{
    juce::Path tick;
    tick.startNewSubPath (area.getX() + area.getWidth() * 0.16f, area.getY() + area.getHeight() * 0.54f);
    tick.lineTo (area.getX() + area.getWidth() * 0.41f, area.getY() + area.getHeight() * 0.78f);
    tick.lineTo (area.getX() + area.getWidth() * 0.86f, area.getY() + area.getHeight() * 0.24f);

    g.setColour (colour);
    g.strokePath (tick, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void Skin::drawMenuBackground (juce::Graphics& g, juce::Rectangle<float> window) const
{
    const auto panel = window.reduced (static_cast<float> (metrics::menuMargin));

    juce::Path shape;
    shape.addRoundedRectangle (panel, theme.menuRadius);

    if (theme.menuShadow.enabled)
        juce::DropShadow (theme.menuShadow.colour,
                          juce::jmax (1, juce::roundToInt (theme.menuShadow.blur * 0.5f)),
                          { 0, juce::roundToInt (theme.menuShadow.offsetY) })
            .drawForPath (g, shape);

    g.setColour (theme.menuBackground);
    g.fillPath (shape);

    const auto line = snapToPixels (g, 1.0f);
    g.setColour (theme.menuEdge);
    g.drawRoundedRectangle (panel.reduced (line * 0.5f), theme.menuRadius - line * 0.5f, line);
}

void Skin::drawResizeGrip (juce::Graphics& g, juce::Rectangle<float> area, bool emphasised) const
{
    const auto right = area.getRight() - 3.0f;
    const auto bottom = area.getBottom() - 3.0f;

    g.setColour (theme.soft.withAlpha (emphasised ? 0.9f : 0.5f));

    for (const auto length : { 4.0f, 8.0f })
        g.drawLine (right - length, bottom, right, bottom - length, 1.0f);
}

} // namespace creme::ui
