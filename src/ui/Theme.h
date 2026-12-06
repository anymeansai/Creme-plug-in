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
    TextStyle tooltip;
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

    // BALANCE under the range: the warm tints its marker takes past the balanced zone (lit,
    // it is in the accent; plain, in the soft ink), and the opacities of its parts.
    juce::Colour balanceAmber, balanceRed;
    float balanceHalo = 0.5f;       // the glow around the lit marker, at its centre,
    float balanceHeart = 0.8f;      // the brighter heart of the lit marker,
    float balanceFill = 0.5f;       // the scale up to the marker,
    float balanceZone = 0.14f;      // the accent in the balanced zone,
    float balanceZoneLit = 0.3f;    // and while the marker is in it,
    float balanceZoneEdge = 0.45f;  // and the soft ink of the zone's edge

    // The range's zones: a zone's span, the accent tinted around the track at this opacity,
    // and AIR's first part (10 to 12 kHz, where the low handle usually starts for air) at this;
    // and the edge of the chip of the zone the range is on, in the accent at this opacity
    float zoneTint = 0.14f;
    float airStartTint = 0.26f;
    float zoneChipEdge = 0.6f;

    float smoothActivityDim = 0.3f; // Smooth's activity lights while unlit: the soft ink at this opacity

    // Tooltips: their panel is the settings menu's
    float tooltipRadius = 6.0f;

    // Settings menu
    juce::Colour menuBackground, menuEdge, menuHighlight;
    Shadow menuShadow;
    float menuRadius = 8.0f;

    Typography type;
};

Theme makeTheme (ThemeId);

} // namespace creme::ui
