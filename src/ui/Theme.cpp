#include "Theme.h"

namespace creme::ui
{
namespace
{
    juce::Colour rgb (juce::uint32 hex) noexcept
    {
        return juce::Colour (0xff000000u | hex);
    }

    juce::Colour rgba (juce::uint8 r, juce::uint8 g, juce::uint8 b, float alpha) noexcept
    {
        return juce::Colour (r, g, b).withAlpha (alpha);
    }

    Shadow shadow (float offsetY, float blur, juce::Colour colour) noexcept
    {
        return { offsetY, blur, colour, true };
    }

    TextStyle text (Face face, float size, float tracking = 0.0f, bool tabular = false) noexcept
    {
        return { face, size, tracking, tabular };
    }

    Theme makeBrulee()
    {
        Theme t;
        t.id = ThemeId::brulee;
        t.name = juce::String::fromUTF8 ("Cr\xc3\xa8me Br\xc3\xbbl\xc3\xa9" "e");
        t.logoText = juce::String::fromUTF8 ("Cr\xc3\xa8me");

        t.panelTop = rgb (0xf6ead2);
        t.panelBottom = rgb (0xecd9b4);
        t.edge = rgb (0xd9c296);
        t.ink = rgb (0x3b2616);
        t.soft = rgb (0x8a6a48);
        t.accent = rgb (0xc9862f);
        t.smoothAccent = rgb (0xd76e7e);    // strawberries and cream
        t.track = rgb (0xdcc59c);
        t.switchThumb = rgb (0xfff6e2);

        t.cap.highlight = rgb (0xf0c477);
        t.cap.body = rgb (0xc4802c);
        t.cap.shade = rgb (0x99591a);
        t.cap.bodyStop = 0.6f;
        t.cap.drop = shadow (6.0f, 12.0f, rgba (74, 45, 16, 0.40f));
        t.cap.inset = shadow (2.0f, 2.0f, rgba (255, 236, 190, 0.70f));
        t.cap.smoothGlow = shadow (0.0f, 40.0f, rgba (215, 110, 126, 0.60f));
        t.cap.pointer = rgb (0x3b2616);
        t.cap.pointerWidth = 3.0f;

        t.balanceAmber = rgb (0xe0841c);
        t.balanceRed = rgb (0xd2493a);
        t.balanceHalo = 0.55f;
        t.balanceHeart = 0.4f;
        t.balanceFill = 0.55f;
        t.balanceZone = 0.16f;
        t.balanceZoneLit = 0.34f;
        t.balanceZoneEdge = 0.45f;
        t.zoneTint = 0.13f;
        t.airStartTint = 0.26f;
        t.zoneChipEdge = 0.8f;
        t.smoothActivityDim = 0.28f;
        t.tooltipRadius = 7.0f;

        t.menuBackground = rgb (0xfbf3e2);
        t.menuEdge = rgb (0xdcc79f);
        t.menuHighlight = rgb (0xc9862f).withAlpha (0.20f);
        t.menuShadow = shadow (8.0f, 20.0f, rgba (74, 45, 16, 0.30f));
        t.menuRadius = 9.0f;

        t.type.logo        = text (Face::frauncesMediumItalic, 26.0f);
        t.type.label       = text (Face::jostRegular, 11.0f, 0.18f);
        t.type.switchLabel = text (Face::jostRegular, 11.0f, 0.14f);
        t.type.valueLarge  = text (Face::frauncesRegular, 20.0f);
        t.type.value       = text (Face::frauncesRegular, 13.0f);
        t.type.tick        = text (Face::jostRegular, 9.5f, 0.06f);
        t.type.readout     = text (Face::frauncesRegular, 13.0f);
        t.type.menuItem    = text (Face::jostRegular, 13.5f, 0.01f);
        t.type.menuHeader  = text (Face::jostMedium, 9.5f, 0.18f);
        t.type.helpTitle   = text (Face::jostMedium, 11.0f, 0.18f);
        t.type.help        = text (Face::jostRegular, 14.5f, 0.01f);
        t.type.helpStrong  = text (Face::jostMedium, 14.5f, 0.01f);
        t.type.tooltip     = text (Face::jostRegular, 12.5f, 0.01f);
        return t;
    }

    Theme makeWhipped()
    {
        Theme t;
        t.id = ThemeId::whipped;
        t.name = "Whipped";
        t.logoText = juce::String::fromUTF8 ("cr\xc3\xa8me");

        t.panelTop = rgb (0xfbfaf8);
        t.panelBottom = rgb (0xfbfaf8);
        t.edge = rgb (0xebe8e3);
        t.ink = rgb (0x3d3b3a);
        t.soft = rgb (0xa09c98);
        t.accent = rgb (0xf2a9b8);
        t.smoothAccent = rgb (0xbcaaf0);    // lavender
        t.track = rgb (0xebe8e3);
        t.switchThumb = rgb (0xffffff);

        t.cap.highlight = rgb (0xffffff);
        t.cap.body = rgb (0xffffff);
        t.cap.shade = rgb (0xffffff);
        t.cap.bodyStop = 0.6f;
        t.cap.drop = shadow (8.0f, 18.0f, rgba (60, 50, 40, 0.14f));
        t.cap.glow = shadow (0.0f, 34.0f, rgba (242, 169, 184, 0.55f));
        t.cap.smoothGlow = shadow (0.0f, 44.0f, rgba (188, 170, 240, 0.35f));
        t.cap.pointer = rgb (0x3d3b3a);
        t.cap.pointerWidth = 2.0f;

        t.balanceAmber = rgb (0xf4ab45);
        t.balanceRed = rgb (0xec6658);
        t.balanceHalo = 0.65f;
        t.balanceHeart = 0.35f;
        t.balanceFill = 0.7f;
        t.balanceZone = 0.22f;
        t.balanceZoneLit = 0.45f;
        t.balanceZoneEdge = 0.4f;
        t.zoneTint = 0.2f;
        t.airStartTint = 0.4f;
        t.zoneChipEdge = 0.95f;
        t.smoothActivityDim = 0.3f;
        t.tooltipRadius = 10.0f;

        t.menuBackground = rgb (0xffffff);
        t.menuEdge = rgb (0xebe8e3);
        t.menuHighlight = rgb (0xf2a9b8).withAlpha (0.24f);
        t.menuShadow = shadow (10.0f, 26.0f, rgba (60, 50, 40, 0.16f));
        t.menuRadius = 13.0f;

        t.type.logo        = text (Face::jostLight, 26.0f, 0.08f);
        t.type.label       = text (Face::jostRegular, 11.0f, 0.18f);
        t.type.switchLabel = text (Face::jostRegular, 11.0f, 0.14f);
        t.type.valueLarge  = text (Face::jostRegular, 20.0f, 0.0f, true);
        t.type.value       = text (Face::jostRegular, 13.0f, 0.0f, true);
        t.type.tick        = text (Face::jostRegular, 9.5f, 0.06f);
        t.type.readout     = text (Face::jostRegular, 13.0f, 0.0f, true);
        t.type.menuItem    = text (Face::jostRegular, 13.5f, 0.01f);
        t.type.menuHeader  = text (Face::jostMedium, 9.5f, 0.18f);
        t.type.helpTitle   = text (Face::jostMedium, 11.0f, 0.18f);
        t.type.help        = text (Face::jostRegular, 14.5f, 0.01f);
        t.type.helpStrong  = text (Face::jostMedium, 14.5f, 0.01f);
        t.type.tooltip     = text (Face::jostRegular, 12.5f, 0.01f);
        return t;
    }

    Theme makeEspresso()
    {
        Theme t;
        t.id = ThemeId::espresso;
        t.name = "Espresso";
        t.logoText = juce::String::fromUTF8 ("CR\xc3\x88ME");

        t.panelTop = rgb (0x2a211c);
        t.panelBottom = rgb (0x1b1512);
        t.edge = rgb (0x3b2f27);
        t.ink = rgb (0xefe2c8);
        t.soft = rgb (0xa48f73);
        t.accent = rgb (0xc9a45a);
        t.smoothAccent = rgb (0xb4c4cf);    // cool pearl
        t.track = rgb (0x40342b);
        t.switchThumb = rgb (0x1b1512);

        t.cap.highlight = rgb (0xfbf1dc);
        t.cap.body = rgb (0xe4d3b1);
        t.cap.shade = rgb (0xc2ae88);
        t.cap.bodyStop = 0.65f;
        t.cap.drop = shadow (6.0f, 14.0f, rgba (0, 0, 0, 0.60f));
        t.cap.inset = shadow (-2.0f, 3.0f, rgba (90, 70, 40, 0.35f));
        t.cap.smoothGlow = shadow (0.0f, 40.0f, rgba (180, 196, 207, 0.42f));
        t.cap.pointer = rgb (0x2a211c);
        t.cap.pointerWidth = 3.0f;

        t.balanceAmber = rgb (0xeea03a);
        t.balanceRed = rgb (0xe45c49);
        t.balanceHalo = 0.5f;
        t.balanceHeart = 0.85f;
        t.balanceFill = 0.5f;
        t.balanceZone = 0.14f;
        t.balanceZoneLit = 0.3f;
        t.balanceZoneEdge = 0.4f;
        t.zoneTint = 0.12f;
        t.airStartTint = 0.24f;
        t.zoneChipEdge = 0.7f;
        t.smoothActivityDim = 0.3f;
        t.tooltipRadius = 4.0f;

        t.menuBackground = rgb (0x30261f);
        t.menuEdge = rgb (0x4a3c31);
        t.menuHighlight = rgb (0xc9a45a).withAlpha (0.20f);
        t.menuShadow = shadow (8.0f, 20.0f, rgba (0, 0, 0, 0.55f));
        t.menuRadius = 5.0f;

        t.type.logo        = text (Face::spaceGroteskSemiBold, 20.0f, 0.22f);
        t.type.label       = text (Face::spaceGroteskRegular, 11.0f, 0.18f);
        t.type.switchLabel = text (Face::spaceGroteskRegular, 11.0f, 0.14f);
        t.type.valueLarge  = text (Face::dmMonoRegular, 20.0f);
        t.type.value       = text (Face::dmMonoRegular, 13.0f);
        t.type.tick        = text (Face::spaceGroteskRegular, 9.5f, 0.06f);
        t.type.readout     = text (Face::dmMonoRegular, 13.0f);
        t.type.menuItem    = text (Face::spaceGroteskRegular, 13.0f, 0.01f);
        t.type.menuHeader  = text (Face::spaceGroteskMedium, 9.5f, 0.18f);
        t.type.helpTitle   = text (Face::spaceGroteskMedium, 11.0f, 0.18f);
        t.type.help        = text (Face::spaceGroteskRegular, 13.0f, 0.01f);
        t.type.helpStrong  = text (Face::spaceGroteskSemiBold, 13.0f, 0.01f);
        t.type.tooltip     = text (Face::spaceGroteskRegular, 11.5f, 0.01f);
        return t;
    }
}

Theme makeTheme (ThemeId id)
{
    switch (id)
    {
        case ThemeId::brulee:    return makeBrulee();
        case ThemeId::whipped:   return makeWhipped();
        case ThemeId::espresso:  return makeEspresso();
    }

    return makeBrulee();
}

} // namespace creme::ui
