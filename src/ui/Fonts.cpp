#include "Fonts.h"

#include "CremeAssets.h"

#include <cmath>

namespace creme::ui
{

FontLibrary::FontLibrary()
{
    const auto load = [this] (Face face, const char* data, int size)
    {
        typefaces[static_cast<size_t> (face)] = juce::Typeface::createSystemTypefaceFor (data, static_cast<size_t> (size));
        jassert (typefaces[static_cast<size_t> (face)] != nullptr);
    };

    load (Face::frauncesRegular,      CremeAssets::FrauncesRegular_ttf,      CremeAssets::FrauncesRegular_ttfSize);
    load (Face::frauncesSemiBold,     CremeAssets::FrauncesSemiBold_ttf,     CremeAssets::FrauncesSemiBold_ttfSize);
    load (Face::frauncesMediumItalic, CremeAssets::FrauncesMediumItalic_ttf, CremeAssets::FrauncesMediumItalic_ttfSize);
    load (Face::jostLight,            CremeAssets::JostLight_ttf,            CremeAssets::JostLight_ttfSize);
    load (Face::jostRegular,          CremeAssets::JostRegular_ttf,          CremeAssets::JostRegular_ttfSize);
    load (Face::jostMedium,           CremeAssets::JostMedium_ttf,           CremeAssets::JostMedium_ttfSize);
    load (Face::spaceGroteskRegular,  CremeAssets::SpaceGroteskRegular_ttf,  CremeAssets::SpaceGroteskRegular_ttfSize);
    load (Face::spaceGroteskMedium,   CremeAssets::SpaceGroteskMedium_ttf,   CremeAssets::SpaceGroteskMedium_ttfSize);
    load (Face::spaceGroteskSemiBold, CremeAssets::SpaceGroteskSemiBold_ttf, CremeAssets::SpaceGroteskSemiBold_ttfSize);
    load (Face::dmMonoRegular,        CremeAssets::DMMonoRegular_ttf,        CremeAssets::DMMonoRegular_ttfSize);
    load (Face::dmMonoMedium,         CremeAssets::DMMonoMedium_ttf,         CremeAssets::DMMonoMedium_ttfSize);
}

juce::Font FontLibrary::createFont (const TextStyle& style) const
{
    const auto index = juce::jmin (static_cast<size_t> (style.face), numFaces - 1);
    const auto size = juce::jmax (1.0f, style.size);

    // If a typeface could not be created the default sans-serif stands in, so text never disappears.
    auto options = typefaces[index] != nullptr ? juce::FontOptions (typefaces[index])
                                               : juce::FontOptions();

    options = options.withPointHeight (size);

    if (style.tabularFigures)
        options = options.withFeatureEnabled (juce::FontFeatureTag ("tnum"));

    juce::Font font (options);

    // JUCE expresses tracking as a proportion of the font's height (ascent + descent), the design in ems.
    if (std::abs (style.tracking) > 1.0e-4f && font.getHeight() > 0.0f)
        font.setExtraKerningFactor (style.tracking * size / font.getHeight());

    return font;
}

} // namespace creme::ui
