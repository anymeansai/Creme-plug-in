// Renders the editor to PNG files, without a host.
//
//   CremeSnapshot <output-dir> [pixel-scale]
//
// For each of the three looks it writes
//
//   creme-<look>.png                   a representative state, window at 100 %
//   creme-<look>-default.png           every parameter at its default
//   creme-<look>-bypassed.png          the representative state, bypassed
//   creme-<look>-delta.png             the representative state with Delta on
//   creme-<look>-smooth.png            the representative state with Smooth on
//   creme-<look>-smooth-bypassed.png   the same, bypassed
//   creme-<look>-pink-near.png         the representative state, the pink-balance glow reading 0 dB (on the curve)
//   creme-<look>-pink-dark.png         the same, reading -6 dB (darker than pink)
//   creme-<look>-pink-over.png         the same, reading +4 dB (past the curve)
//   creme-<look>-menu.png              with the settings menu open
//   creme-<look>-help.png              with the how-to open
//   creme-<look>-edit.png              while a value is being typed
//   creme-<look>-range-edit.png        while a value is being typed for the high edge of the range
//   creme-<look>-150.png               window at 150 %, one image pixel per logical pixel
//   creme-<look>-75.png                window at 75 %, one image pixel per logical pixel
//
// The first thirteen are rendered at <pixel-scale> image pixels per logical pixel
// (default 2, i.e. as on a HiDPI display). Smooth is off in all but the two that show it
// on, the how-to is closed in all but the one that shows it, and the pink-balance glow has
// no reading (its idle state) in all but the three that give it one.
//
// On Linux run it under a virtual display:  xvfb-run -a CremeSnapshot out

#include "Metering.h"
#include "Parameters.h"
#include "ui/Editor.h"
#include "ui/RangeSlider.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <iostream>
#include <utility>

namespace
{

/** The smallest processor that can own the plug-in's parameter tree, with a meter that
    reads whatever it is told to.
*/
class ParameterHost final : public juce::AudioProcessor,
                            public creme::MeterSource
{
public:
    ParameterHost() : state (*this, nullptr, "CremeState", creme::params::createLayout()) {}

    const juce::String getName() const override { return "Creme"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
    using juce::AudioProcessor::processBlock;
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}

    creme::Metering getMetering() const noexcept override       { return reading; }
    void setMeteringWanted (bool wanted) noexcept override      { metersWanted += wanted ? 1 : -1; }

    juce::AudioProcessorValueTreeState state;
    creme::Metering reading;        // no reading (inactive) unless a snapshot sets one
    int metersWanted = 0;           // requests for readings not yet given up
};

bool writePng (const juce::Image& image, const juce::File& file)
{
    file.deleteFile();
    juce::FileOutputStream stream (file);
    return stream.openedOk() && juce::PNGImageFormat().writeImageToStream (image, stream);
}

void setParameter (juce::AudioProcessorValueTreeState& state, const char* id, float plainValue)
{
    if (auto* parameter = state.getParameter (id))
        parameter->setValueNotifyingHost (parameter->convertTo0to1 (plainValue));
}

void setParameterToDefault (juce::AudioProcessorValueTreeState& state, const char* id)
{
    if (auto* parameter = state.getParameter (id))
        parameter->setValueNotifyingHost (parameter->getDefaultValue());
}

/** A representative, non-default state so every control shows a value. */
void setRepresentativeState (juce::AudioProcessorValueTreeState& state, bool bypassed, bool delta = false, bool smooth = false)
{
    setParameter (state, creme::params::id::creme, 65.0f);
    setParameter (state, creme::params::id::lowFreq, 5000.0f);
    setParameter (state, creme::params::id::highFreq, 16000.0f);
    setParameter (state, creme::params::id::mix, 100.0f);
    setParameter (state, creme::params::id::output, -1.5f);
    setParameter (state, creme::params::id::smooth, smooth ? 1.0f : 0.0f);
    setParameter (state, creme::params::id::delta, delta ? 1.0f : 0.0f);
    setParameter (state, creme::params::id::bypass, bypassed ? 1.0f : 0.0f);
}

void setDefaultState (juce::AudioProcessorValueTreeState& state)
{
    for (const auto* id : { creme::params::id::creme, creme::params::id::lowFreq, creme::params::id::highFreq,
                            creme::params::id::mix, creme::params::id::output, creme::params::id::smooth,
                            creme::params::id::delta, creme::params::id::bypass })
        setParameterToDefault (state, id);
}

void pump (int milliseconds)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil (milliseconds);
}

juce::Component* findComponentWithId (juce::Component& root, const juce::String& id)
{
    if (root.getComponentID() == id)
        return &root;

    for (auto* child : root.getChildren())
        if (auto* found = findComponentWithId (*child, id))
            return found;

    return nullptr;
}

void setWindowScale (creme::Editor& editor, float scale)
{
    editor.setSize (juce::roundToInt (static_cast<float> (creme::Editor::baseWidth) * scale),
                    juce::roundToInt (static_cast<float> (creme::Editor::baseHeight) * scale));
}

} // namespace

int main (int argc, char* argv[])
{
   #if JUCE_LINUX || JUCE_BSD
    // The pink-balance snapshots put the window on screen for a moment. A virtual display has
    // no window manager, and X then rejects some of the window's properties: as a standalone
    // app, JUCE installs X error handlers that let that pass, where Xlib's own would end the
    // process. (No application object is ever created from this.)
    juce::JUCEApplicationBase::createInstance = [] () -> juce::JUCEApplicationBase* { return nullptr; };
   #endif

    const juce::ScopedJuceInitialiser_GUI gui;

    const auto outputDir = juce::File::getCurrentWorkingDirectory()
                               .getChildFile (argc > 1 ? juce::String (argv[1]) : juce::String ("snapshots"));
    const auto pixelScale = juce::jlimit (0.5f, 4.0f, argc > 2 ? juce::String (argv[2]).getFloatValue() : 2.0f);

    if (! outputDir.createDirectory())
    {
        std::cerr << "Cannot create " << outputDir.getFullPathName() << std::endl;
        return 1;
    }

    ParameterHost host;
    setRepresentativeState (host.state, false);

    static const char* const names[creme::numThemes] = { "brulee", "whipped", "espresso" };

    auto ok = true;

    {
        creme::Editor editor (host, host.state);

        const auto save = [&] (const juce::String& name, float scale)
        {
            const auto image = editor.createComponentSnapshot (editor.getLocalBounds(), true, scale);
            const auto file = outputDir.getChildFile (name + ".png");

            if (writePng (image, file))
                std::cout << file.getFullPathName() << std::endl;
            else
                ok = false;
        };

        // Let attachments and any async updates settle before drawing.
        pump (150);

        for (int i = 0; i < creme::numThemes; ++i)
        {
            const auto base = juce::String ("creme-") + names[i];

            setWindowScale (editor, 1.0f);
            editor.applyTheme (static_cast<creme::ThemeId> (i));

            setRepresentativeState (host.state, false);
            pump (50);
            save (base, pixelScale);

            setDefaultState (host.state);
            pump (50);
            save (base + "-default", pixelScale);

            setRepresentativeState (host.state, true);
            pump (50);
            save (base + "-bypassed", pixelScale);

            setRepresentativeState (host.state, false, true);
            pump (50);
            save (base + "-delta", pixelScale);

            setRepresentativeState (host.state, false, false, true);
            pump (50);
            save (base + "-smooth", pixelScale);

            setRepresentativeState (host.state, true, false, true);
            pump (50);
            save (base + "-smooth-bypassed", pixelScale);

            setRepresentativeState (host.state, false);
            pump (50);

            // The pink-balance glow asks for readings only while it is on screen, and shows
            // the first one it gets there at once.
            for (const auto& [suffix, db] : { std::pair ("-pink-near", 0.0f), std::pair ("-pink-dark", -6.0f), std::pair ("-pink-over", 4.0f) })
            {
                host.reading = { db, true };
                editor.addToDesktop (0);
                editor.setVisible (true);
                pump (200);
                save (base + suffix, pixelScale);

                editor.removeFromDesktop();
                editor.setVisible (false);
                host.reading = {};
                pump (50);
            }

            // The settings menu opens inside the editor, so it is part of the snapshot.
            if (auto* settings = dynamic_cast<juce::Button*> (findComponentWithId (editor, "settings")))
            {
                if (settings->onClick != nullptr)
                    settings->onClick();

                save (base + "-menu", pixelScale);
                juce::PopupMenu::dismissAllActiveMenus();
                pump (50);
            }
            else
            {
                std::cerr << "No settings button found" << std::endl;
                ok = false;
            }

            // The how-to opens over the controls, and closes again with the button that opened it.
            if (auto* help = dynamic_cast<juce::Button*> (findComponentWithId (editor, "help")))
            {
                if (help->onClick != nullptr)
                    help->onClick();

                save (base + "-help", pixelScale);

                if (help->onClick != nullptr)
                    help->onClick();

                pump (50);
            }
            else
            {
                std::cerr << "No help button found" << std::endl;
                ok = false;
            }

            // Typing a value: double-clicking a value opens an editor in its place.
            if (auto* knob = findComponentWithId (editor, "creme"))
            {
                for (auto* child : knob->getChildren())
                {
                    if (auto* valueBox = dynamic_cast<juce::Label*> (child))
                    {
                        valueBox->showEditor();
                        save (base + "-edit", pixelScale);
                        valueBox->hideEditor (true);
                        pump (50);
                    }
                }
            }

            // The range: double-clicking a handle opens an editor in place of its half of the read-out.
            if (auto* range = dynamic_cast<creme::ui::RangeSlider*> (findComponentWithId (editor, "range")))
            {
                range->showValueEditor (true);
                save (base + "-range-edit", pixelScale);
                range->hideValueEditor (false);
                pump (50);
            }
            else
            {
                std::cerr << "No range slider found" << std::endl;
                ok = false;
            }

            setWindowScale (editor, 1.5f);
            pump (50);
            save (base + "-150", 1.0f);

            setWindowScale (editor, 0.75f);
            pump (50);
            save (base + "-75", 1.0f);
        }
    }

    // Deliver anything still queued (a closing menu, for instance) before JUCE shuts down.
    pump (50);

    if (host.metersWanted != 0)
    {
        std::cerr << "The editor asked for meter readings " << host.metersWanted << " more time(s) than it gave them up" << std::endl;
        ok = false;
    }

    return ok ? 0 : 1;
}
