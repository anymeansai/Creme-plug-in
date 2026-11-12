#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

namespace creme
{

/** The three looks, selectable from the settings menu. */
enum class ThemeId
{
    brulee = 0,   // warm cream and caramel
    whipped,      // white, minimal, pastel glow
    espresso      // dark hardware
};

inline constexpr int numThemes = 3;

/** The plug-in window. Depends only on the parameter tree and, if the processor offers one,
    its meter (creme::MeterSource), not on the processor class.

    The interface is designed at baseWidth x baseHeight and scaled as a whole, so the
    window keeps that aspect ratio at every size. The look and the window size are
    global user preferences shared by every open Creme window, not session state.
*/
class Editor final : public juce::AudioProcessorEditor
{
public:
    Editor (juce::AudioProcessor&, juce::AudioProcessorValueTreeState&);
    ~Editor() override;

    /** The size of the window at 100 %, in logical pixels. */
    static constexpr int baseWidth = 420;
    static constexpr int baseHeight = 600;

    /** Switches the look immediately without touching the saved preference. */
    void applyTheme (ThemeId);
    ThemeId getTheme() const noexcept;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Editor)
};

} // namespace creme
