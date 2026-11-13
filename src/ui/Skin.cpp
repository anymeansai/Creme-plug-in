#include "Skin.h"

#include <cmath>
#include <vector>

namespace creme::ui
{
namespace
{
    constexpr int panelStripWidth = 128;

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

    /** A narrow, tileable strip of the panel's vertical gradient, dithered so that the slow
        ramp shows no banding (most visible in the dark look).
    */
    juce::Image renderPanelStrip (juce::Colour top, juce::Colour bottom, int heightInPixels)
    {
        juce::Image image (juce::Image::RGB, panelStripWidth, heightInPixels, false);
        juce::Image::BitmapData pixels (image, juce::Image::BitmapData::writeOnly);
        juce::Random random (0x5eedc0de);

        const float from[3] = { static_cast<float> (top.getRed()),    static_cast<float> (top.getGreen()),    static_cast<float> (top.getBlue()) };
        const float to[3]   = { static_cast<float> (bottom.getRed()), static_cast<float> (bottom.getGreen()), static_cast<float> (bottom.getBlue()) };

        for (int y = 0; y < heightInPixels; ++y)
        {
            const auto t = heightInPixels > 1 ? static_cast<float> (y) / static_cast<float> (heightInPixels - 1) : 0.0f;

            for (int x = 0; x < panelStripWidth; ++x)
            {
                // Triangular noise of +/- one level, applied before rounding.
                const auto noise = random.nextFloat() - random.nextFloat();
                juce::uint8 level[3];

                for (int c = 0; c < 3; ++c)
                    level[c] = static_cast<juce::uint8> (juce::jlimit (0, 255, juce::roundToInt (from[c] + (to[c] - from[c]) * t + noise)));

                pixels.setPixelColour (x, y, juce::Colour (level[0], level[1], level[2]));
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

    /** A gradient that reproduces an inset box-shadow of a round shape: the complement of
        the blurred, offset disc. Fill the shape itself with it.
    */
    juce::ColourGradient makeInsetGradient (juce::Point<float> centre, float radius, float offsetY, float blur, juce::Colour colour)
    {
        const auto sigma = juce::jmax (0.05f, blur * 0.5f);
        const auto origin = centre.translated (0.0f, offsetY);
        const auto reach = radius + std::abs (offsetY) + 1.0f;   // the farthest point of the shape from the shifted centre

        juce::ColourGradient gradient (colour.withAlpha (0.0f), origin.x, origin.y,
                                       colour, origin.x + reach, origin.y, true);

        constexpr int stops = 12;

        for (int i = 0; i <= stops; ++i)
        {
            const auto distance = radius + sigma * 3.0f * (static_cast<float> (2 * i) / stops - 1.0f);
            const auto position = distance / reach;

            if (position <= 0.0f || position >= 1.0f)
                continue;

            const auto exposed = 0.5f * std::erfc ((radius - distance) / (sigma * 1.41421356f));
            gradient.addColour (static_cast<double> (position), colour.withMultipliedAlpha (exposed));
        }

        return gradient;
    }
}

//==============================================================================
Skin::Skin()
{
    setTheme (ThemeId::brulee);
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

    panelStrip = {};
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

    if (theme.panelTop == theme.panelBottom)
    {
        g.setColour (theme.panelTop);
        g.fillRect (area);
        return;
    }

    const auto heightInPixels = juce::jlimit (1, 16384, juce::roundToInt (static_cast<float> (area.getHeight()) * getPixelScale (g)));

    if (panelStrip.isNull() || panelStrip.getHeight() != heightInPixels)
        panelStrip = renderPanelStrip (theme.panelTop, theme.panelBottom, heightInPixels);

    // One image pixel per physical pixel, so the dither survives untouched.
    const auto toLogical = static_cast<float> (area.getHeight()) / static_cast<float> (heightInPixels);

    g.setFillType (juce::FillType (panelStrip,
                                   juce::AffineTransform::scale (toLogical)
                                       .translated (static_cast<float> (area.getX()), static_cast<float> (area.getY()))));
    g.fillRect (area);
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
    const auto smallCap = metrics::smallKnobDiameter * metrics::capRatio * 0.5f;
    const auto& cap = theme.cap;

    const auto secondGlow = cap.smoothGlow.colour.withAlpha (1.0f);

    auto radius = largeCap;
    auto blur = 0.0f;
    juce::Colour colour;
    auto wanted = false;

    switch (id)
    {
        case Sprite::largeShadow:   radius = largeCap;  blur = cap.drop.blur;         colour = cap.drop.colour;               wanted = cap.drop.enabled;  break;
        case Sprite::smallShadow:   radius = smallCap;  blur = cap.drop.blur * 0.8f;  colour = cap.drop.colour;               wanted = cap.drop.enabled;  break;
        case Sprite::largeGlow:     radius = largeCap;  blur = cap.glow.blur;         colour = cap.glow.colour.withAlpha (1.0f); wanted = cap.glow.enabled;  break;
        case Sprite::smallGlow:     radius = smallCap;  blur = cap.glow.blur * 0.6f;  colour = cap.glow.colour.withAlpha (1.0f); wanted = cap.glow.enabled;  break;
        case Sprite::thumbShadow:   radius = metrics::thumbDiameter * 0.5f;
                                    blur = cap.drop.blur * 0.45f;
                                    colour = cap.drop.colour;
                                    wanted = cap.drop.enabled;
                                    break;
        case Sprite::largeSecondGlow:   radius = largeCap;  blur = cap.glow.blur;         colour = secondGlow;  wanted = cap.glow.enabled;        break;
        case Sprite::smallSecondGlow:   radius = smallCap;  blur = cap.glow.blur * 0.6f;  colour = secondGlow;  wanted = cap.glow.enabled;        break;
        case Sprite::smoothGlow:        radius = largeCap;  blur = cap.smoothGlow.blur;   colour = secondGlow;  wanted = cap.smoothGlow.enabled;  break;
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

void Skin::drawCap (juce::Graphics& g, juce::Point<float> centre, float radius, float detailScale) const
{
    const auto& cap = theme.cap;
    const auto bounds = squareAround (centre, radius);

    if (cap.highlight == cap.shade)
    {
        g.setColour (cap.body);
    }
    else
    {
        // Lit from the upper left; the gradient reaches the farthest corner of the cap's box.
        const auto lightX = bounds.getX() + bounds.getWidth() * 0.35f;
        const auto lightY = bounds.getY() + bounds.getHeight() * 0.28f;
        const auto reach = bounds.getWidth() * std::hypot (0.65f, 0.72f);

        juce::ColourGradient gradient (cap.highlight, lightX, lightY, cap.shade, lightX + reach, lightY, true);
        gradient.addColour (static_cast<double> (cap.bodyStop), cap.body);
        g.setGradientFill (gradient);
    }

    g.fillEllipse (bounds);

    if (cap.inset.enabled)
    {
        g.setGradientFill (makeInsetGradient (centre, radius,
                                              cap.inset.offsetY * detailScale,
                                              cap.inset.blur * detailScale,
                                              cap.inset.colour));
        g.fillEllipse (bounds);
    }
}

void Skin::drawKnob (juce::Graphics& g, juce::Point<float> centre, KnobSize size, float proportion,
                     float startAngle, float endAngle, float glow, bool showFocus)
{
    const auto& cap = theme.cap;
    const auto large = size == KnobSize::large;
    const auto diameter = metrics::knobDiameter (size);
    const auto ringWidth = metrics::ringWidth (size);
    const auto capRadius = diameter * metrics::capRatio * 0.5f;
    const auto position = juce::jlimit (0.0f, 1.0f, proportion);
    const auto angle = startAngle + position * (endAngle - startAngle);

    // Halo behind everything. As Smooth comes on it turns to the second accent, and the
    // large knob gains a glow in every look.
    if (cap.glow.enabled)
    {
        const auto opacity = cap.glow.colour.getFloatAlpha() * juce::jmax (0.0f, glow);

        drawSprite (g, large ? Sprite::largeGlow : Sprite::smallGlow, centre, opacity * (1.0f - smoothAmount));
        drawSprite (g, large ? Sprite::largeSecondGlow : Sprite::smallSecondGlow, centre, opacity * smoothAmount);
    }

    if (large)
        drawSprite (g, Sprite::smoothGlow, centre, cap.smoothGlow.colour.getFloatAlpha() * smoothAmount);

    // Value ring: the track first, then the lit part over it
    {
        const auto radius = (diameter - ringWidth) * 0.5f;
        const juce::PathStrokeType stroke (ringWidth, juce::PathStrokeType::curved, juce::PathStrokeType::butt);

        juce::Path track;
        track.addCentredArc (centre.x, centre.y, radius, radius, 0.0f,
                             juce::jmax (startAngle, angle - 0.03f), endAngle, true);
        g.setColour (theme.track);
        g.strokePath (track, stroke);

        if (angle - startAngle > 0.002f)
        {
            juce::Path lit;
            lit.addCentredArc (centre.x, centre.y, radius, radius, 0.0f, startAngle, angle, true);
            g.setColour (getAccent());
            g.strokePath (lit, stroke);
        }
    }

    // Shadow cast by the cap
    if (cap.drop.enabled)
        drawSprite (g, large ? Sprite::largeShadow : Sprite::smallShadow,
                    centre.translated (0.0f, cap.drop.offsetY * (large ? 1.0f : 0.8f)), 1.0f);

    drawCap (g, centre, capRadius, 1.0f);

    // Pointer
    {
        const auto capDiameter = capRadius * 2.0f;
        const auto width = cap.pointerWidth;

        juce::Path pointer;
        pointer.addRoundedRectangle (centre.x - width * 0.5f,
                                     centre.y - capRadius + capDiameter * 0.09f,
                                     width,
                                     capDiameter * 0.24f,
                                     juce::jmin (2.0f, width * 0.5f));

        g.setColour (cap.pointer);
        g.fillPath (pointer, juce::AffineTransform::rotation (angle, centre.x, centre.y));
    }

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

    drawCap (g, centre, radius, 0.6f);
}

//==============================================================================
void Skin::drawSwitch (juce::Graphics& g, juce::Rectangle<float> area, float position, bool showFocus) const
{
    const auto on = juce::jlimit (0.0f, 1.0f, position);
    const auto inset = area.getHeight() / 9.0f;     // 2 around the thumb of the header's switch
    const auto thumb = area.getHeight() - inset * 2.0f;

    g.setColour (theme.track.interpolatedWith (getAccent(), on));
    g.fillRoundedRectangle (area, area.getHeight() * 0.5f);

    g.setColour (theme.switchThumb);
    g.fillEllipse (area.getX() + inset + (area.getWidth() - inset * 2.0f - thumb) * on,
                   area.getY() + inset, thumb, thumb);

    if (showFocus)
    {
        g.setColour (theme.ink.withAlpha (0.45f));
        g.drawRoundedRectangle (area.expanded (3.0f), area.getHeight() * 0.5f + 3.0f, 1.25f);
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
