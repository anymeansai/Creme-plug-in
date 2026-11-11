#include "Editor.h"

// Placeholder editor. Replaced by the real interface.

namespace creme
{

struct Editor::Impl
{
    ThemeId theme = ThemeId::brulee;
};

Editor::Editor (juce::AudioProcessor& p, juce::AudioProcessorValueTreeState&)
    : AudioProcessorEditor (p), impl (std::make_unique<Impl>())
{
    setSize (420, 560);
}

Editor::~Editor() = default;

void Editor::applyTheme (ThemeId theme)
{
    impl->theme = theme;
    repaint();
}

ThemeId Editor::getTheme() const noexcept { return impl->theme; }

void Editor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colours::black);
    g.setColour (juce::Colours::white);
    g.drawText ("Creme", getLocalBounds(), juce::Justification::centred);
}

void Editor::resized() {}

} // namespace creme
