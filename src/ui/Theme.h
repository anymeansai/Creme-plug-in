#pragma once

#include "Editor.h"
#include "Fonts.h"

namespace creme::ui
{

/** A CSS-style box shadow of a round shape: vertical offset, blur radius and colour. */
struct Shadow
{
    float offsetY = 0.0f;
    float blur = 0.0f;
    juce::Colour colour;
    bool enabled = false;
};

/** How a knob cap (and the range handles, which are small caps) is finished. */
struct CapFinish
{
    // Radial gradient lit from the upper left: highlight at the centre of the light,
    // body at bodyStop, shade at the far edge.
    juce::Colour highlight, body, shade;
    float bodyStop = 0.6f;

    Shadow drop;     // cast on the panel
    Shadow inset;    // bevel inside the edge
    Shadow glow;     // halo behind the cap

    // While Smooth is on: the glow the main knob gains. The look's own halo takes its colour too.
    Shadow smoothGlow;

    juce::Colour pointer;
    float pointerWidth = 3.0f;
};

/** The typography of one look. */
struct Typography
{
    TextStyle logo, label, switchLabel, valueLarge, value, tick, readout, menuItem, menuHeader;
    TextStyle helpTitle, help, helpStrong;      // the how-to: its heading, its text and the lead-ins
};

/** Everything that differs between the three looks. */
struct Theme
{
    ThemeId id = ThemeId::brulee;

    juce::String name;          // as shown in the settings menu
    juce::String logoText;      // "Creme", with the capitalisation the look uses

    // Panel
    juce::Colour panelTop, panelBottom, edge;

    // Ink
    juce::Colour ink, soft;

    // Controls
    juce::Colour accent, track, switchThumb;
    juce::Colour smoothAccent;      // stands in for the accent while Smooth is on
    CapFinish cap;

    // The pink-balance glow beside the range's read-out: the dot when it is not lit, and the
    // warm tints it takes past the curve. Lit, it is in the accent.
    juce::Colour pinkIdle, pinkAmber, pinkRed;
    float pinkHalo = 0.5f;          // opacity of the glow around the lit dot, at its centre
    float pinkHeart = 0.8f;         // and of the brighter heart of the dot

    // Settings menu
    juce::Colour menuBackground, menuEdge, menuHighlight;
    Shadow menuShadow;
    float menuRadius = 8.0f;

    Typography type;
};

Theme makeTheme (ThemeId);

} // namespace creme::ui
