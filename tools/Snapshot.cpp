// Renders the editor in every theme to PNG files, without a host.
//
//   CremeSnapshot <output-dir> [scale]
//
// On Linux run it under a virtual display:  xvfb-run -a CremeSnapshot out

#include "Parameters.h"
#include "ui/Editor.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <iostream>

namespace
{

/** The smallest processor that can own the plug-in's parameter tree. */
class ParameterHost final : public juce::AudioProcessor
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

    juce::AudioProcessorValueTreeState state;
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

} // namespace

int main (int argc, char* argv[])
{
    const juce::ScopedJuceInitialiser_GUI gui;

    const auto outputDir = juce::File::getCurrentWorkingDirectory()
                               .getChildFile (argc > 1 ? juce::String (argv[1]) : juce::String ("snapshots"));
    const auto scale = argc > 2 ? juce::String (argv[2]).getFloatValue() : 2.0f;

    if (! outputDir.createDirectory())
    {
        std::cerr << "Cannot create " << outputDir.getFullPathName() << std::endl;
        return 1;
    }

    ParameterHost host;

    // A representative, non-default state so every control shows a value.
    setParameter (host.state, creme::params::id::creme, 65.0f);
    setParameter (host.state, creme::params::id::lowFreq, 5000.0f);
    setParameter (host.state, creme::params::id::highFreq, 16000.0f);
    setParameter (host.state, creme::params::id::mix, 100.0f);
    setParameter (host.state, creme::params::id::output, -1.5f);

    static const char* const names[creme::numThemes] = { "brulee", "whipped", "espresso" };

    auto ok = true;

    {
        creme::Editor editor (host, host.state);

        // Let attachments and any async updates settle before drawing.
        juce::MessageManager::getInstance()->runDispatchLoopUntil (150);

        for (int i = 0; i < creme::numThemes; ++i)
        {
            editor.applyTheme (static_cast<creme::ThemeId> (i));
            juce::MessageManager::getInstance()->runDispatchLoopUntil (50);

            const auto image = editor.createComponentSnapshot (editor.getLocalBounds(), true, scale);
            const auto file = outputDir.getChildFile (juce::String ("creme-") + names[i] + ".png");

            if (writePng (image, file))
                std::cout << file.getFullPathName() << std::endl;
            else
                ok = false;
        }
    }

    return ok ? 0 : 1;
}
