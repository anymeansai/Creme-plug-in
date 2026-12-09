// The processor with and without an activation: locked, its output is its input, bit for bit;
// activated, it fades into processing; with none (a build that needs none), nothing changes.

#include "Support.h"

#include "Parameters.h"
#include "PluginProcessor.h"
#include "ui/Editor.h"

#include <cstring>

using namespace activationtest;

namespace
{
    constexpr double sampleRate = 48000.0;
    constexpr int maxBlock = 512;

    juce::AudioBuffer<float> noise (int channels, int samples, int seed, float level = 0.3f)
    {
        juce::AudioBuffer<float> buffer (channels, samples);
        juce::Random random (seed);

        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < samples; ++i)
                buffer.setSample (c, i, level * (2.0f * random.nextFloat() - 1.0f));

        return buffer;
    }

    void setParameter (creme::Processor& p, const char* id, float plainValue)
    {
        if (auto* parameter = p.getState().getParameter (id))
            parameter->setValueNotifyingHost (parameter->convertTo0to1 (plainValue));
    }

    /** Parameters well away from their defaults: none of them may matter while locked. */
    void setBusyParameters (creme::Processor& p)
    {
        setParameter (p, creme::params::id::creme, 100.0f);
        setParameter (p, creme::params::id::lowFreq, 2000.0f);
        setParameter (p, creme::params::id::highFreq, 20000.0f);
        setParameter (p, creme::params::id::mix, 100.0f);
        setParameter (p, creme::params::id::output, 6.0f);
        setParameter (p, creme::params::id::smooth, 1.0f);
    }

    bool identical (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
            return false;

        for (int c = 0; c < a.getNumChannels(); ++c)
            if (std::memcmp (a.getReadPointer (c), b.getReadPointer (c), sizeof (float) * static_cast<size_t> (a.getNumSamples())) != 0)
                return false;

        return true;
    }

    /** Runs the input through the processor in blocks of the given sizes, in turn. */
    juce::AudioBuffer<float> run (creme::Processor& p, const juce::AudioBuffer<float>& input, std::initializer_list<int> blockSizes,
                                  bool bypassedCall = false)
    {
        auto buffer = input;
        juce::MidiBuffer midi;
        auto sizes = std::vector<int> (blockSizes);
        size_t next = 0;

        for (int start = 0; start < buffer.getNumSamples();)
        {
            const auto length = juce::jmin (sizes[next++ % sizes.size()], buffer.getNumSamples() - start);
            juce::AudioBuffer<float> block (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start, length);

            if (bypassedCall)
                p.processBlockBypassed (block, midi);
            else
                p.processBlock (block, midi);

            start += length;
        }

        return buffer;
    }

    struct LockedProcessor
    {
        LockedProcessor()
            : transport (std::make_shared<FakeTransport>()),
              activation (std::make_shared<Activation> (testOptions (transport, scratch.file()))),
              processor (activation)
        {
            processor.setPlayConfigDetails (2, 2, sampleRate, maxBlock);
            processor.prepareToPlay (sampleRate, maxBlock);
        }

        void activate()
        {
            const auto key = makeKey (50);
            transport->push (activatedReply (key, testMachineId()));
            std::optional<Result> got;
            CHECK (! activation->activate (key, [&got] (const Result& r) { got = r; }).has_value());
            CHECK (pumpUntil ([&got] { return got.has_value(); }));
            CHECK (activation->isActivated());
        }

        ScratchFolder scratch;
        std::shared_ptr<FakeTransport> transport;
        std::shared_ptr<Activation> activation;
        creme::Processor processor;
    };
}

CREME_TEST (lockedProcessorPassesAudioBitForBit)
{
    LockedProcessor locked;
    auto& p = locked.processor;
    CHECK (p.isLocked());
    CHECK (p.getActivation() == locked.activation);

    setBusyParameters (p);
    setParameter (p, creme::params::id::delta, 1.0f);
    p.setMeteringWanted (true);

    const auto input = noise (2, static_cast<int> (sampleRate), 1);
    CHECK (identical (run (p, input, { 512, 1, 7, 333, 64, 0, 512 }), input));

    // And through the host's bypass, and with the plug-in's own Active switch off.
    CHECK (identical (run (p, input, { 256 }, true), input));
    setParameter (p, creme::params::id::bypass, 1.0f);
    CHECK (identical (run (p, input, { 128 }), input));
    setParameter (p, creme::params::id::bypass, 0.0f);

    // Louder than full scale, and silence: still untouched.
    auto loud = noise (2, 4096, 2, 4.0f);
    CHECK (identical (run (p, loud, { 512 }), loud));
    juce::AudioBuffer<float> silence (2, 2048);
    silence.clear();
    CHECK (identical (run (p, silence, { 512 }), silence));

    // BALANCE and Smooth's lights idle.
    const auto metering = p.getMetering();
    CHECK (! metering.active);

    p.setMeteringWanted (false);
}

CREME_TEST (lockedProcessorPassesMonoBitForBit)
{
    LockedProcessor locked;
    auto& p = locked.processor;

    auto layout = p.getBusesLayout();
    layout.getMainInputChannelSet() = juce::AudioChannelSet::mono();
    layout.getMainOutputChannelSet() = juce::AudioChannelSet::mono();
    CHECK (p.setBusesLayout (layout));
    p.prepareToPlay (44100.0, 1024);
    setBusyParameters (p);

    const auto input = noise (1, 44100, 3);
    CHECK (identical (run (p, input, { 1024, 17 }), input));
}

CREME_TEST (activationFadesTheProcessorIn)
{
    LockedProcessor locked;
    auto& p = locked.processor;
    setBusyParameters (p);
    p.setMeteringWanted (true);

    const auto before = noise (2, 24000, 4);
    CHECK (identical (run (p, before, { 480 }), before));

    // Activated (as a reply on the message thread would do it): from the next block on it processes,
    // starting with a fade (the engine's click-free bypass, 15 ms) rather than a jump.
    locked.activate();
    CHECK (! p.isLocked());

    const auto input = noise (2, 48000, 5);
    const auto output = run (p, input, { 480 });
    CHECK (! identical (output, input));

    const auto rmsOfDifference = [&] (int start, int length)
    {
        double sum = 0.0;

        for (int c = 0; c < 2; ++c)
            for (int i = start; i < start + length; ++i)
                sum += juce::square (static_cast<double> (output.getSample (c, i)) - input.getSample (c, i));

        return std::sqrt (sum / (2.0 * length));
    };

    const auto firstMillisecond = rmsOfDifference (0, 48);
    const auto afterTheFade = rmsOfDifference (2400, 4800);
    CHECK (afterTheFade > 1.0e-3);
    CHECK_LESS (firstMillisecond, 0.05 * afterTheFade);

    // The meter comes alive once it is processing.
    run (p, noise (2, 24000, 6), { 480 });
    CHECK (p.getMetering().active);

    // Deactivated: locked again, and once the fade is over, bit for bit again.
    locked.transport->push (deactivatedReply());
    std::optional<Result> got;
    CHECK (! locked.activation->deactivate ([&got] (const Result& r) { got = r; }).has_value());
    CHECK (pumpUntil ([&got] { return got.has_value(); }));
    CHECK (p.isLocked());

    run (p, noise (2, 4800, 7), { 480 });
    const auto after = noise (2, 9600, 8);
    CHECK (identical (run (p, after, { 480 }), after));
    CHECK (! p.getMetering().active);

    p.setMeteringWanted (false);
}

CREME_TEST (processorWithoutActivationIsTheEngine)
{
    // What every build that needs no activation runs: the processor is the engine, bit for bit.
    creme::Processor p;
    CHECK (p.getActivation() == nullptr);
    CHECK (! p.isLocked());

    p.setPlayConfigDetails (2, 2, sampleRate, maxBlock);
    p.prepareToPlay (sampleRate, maxBlock);
    setBusyParameters (p);

    creme::Engine engine;
    engine.prepare (sampleRate, maxBlock, 2);

    // The engine is given what the processor's parameters hold: the values set above, after the
    // round trip through their normalised form. That trip can land a bit away from the literal (6 dB
    // comes back as 6.0000005 where the compiler fuses a multiply and an add, as on Apple silicon),
    // so the literals are only checked to be near.
    const auto raw = [&p] (const char* id) { return p.getState().getRawParameterValue (id)->load(); };
    namespace id = creme::params::id;

    CHECK_NEAR (raw (id::creme), 100.0f, 1.0e-3f);
    CHECK_NEAR (raw (id::lowFreq), 2000.0f, 0.5f);
    CHECK_NEAR (raw (id::highFreq), 20000.0f, 0.5f);
    CHECK_NEAR (raw (id::mix), 100.0f, 1.0e-3f);
    CHECK_NEAR (raw (id::output), 6.0f, 1.0e-3f);

    creme::EngineParams params;
    const auto range = creme::params::constrainRange (raw (id::lowFreq), raw (id::highFreq));
    params.creme = raw (id::creme) / creme::params::cremeMax;
    params.lowHz = range.lowHz;
    params.highHz = range.highHz;
    params.mix = raw (id::mix) / creme::params::mixMax;
    params.outputDb = raw (id::output);
    params.smooth = raw (id::smooth) >= 0.5f;
    CHECK (params.smooth);

    const auto input = noise (2, 48000, 9);
    const auto fromProcessor = run (p, input, { 512 });

    auto fromEngine = input;

    for (int start = 0; start < fromEngine.getNumSamples(); start += 512)
    {
        const auto length = juce::jmin (512, fromEngine.getNumSamples() - start);
        juce::AudioBuffer<float> block (fromEngine.getArrayOfWritePointers(), 2, start, length);
        engine.setParams (params);
        engine.process (block);
    }

    CHECK (! identical (fromProcessor, input));
    CHECK (identical (fromProcessor, fromEngine));
}

CREME_TEST (licenceIsNeverInTheProjectState)
{
    LockedProcessor locked;
    locked.activate();

    juce::MemoryBlock state;
    locked.processor.getStateInformation (state);
    const auto text = state.toString() + juce::String::fromUTF8 (static_cast<const char*> (state.getData()), static_cast<int> (state.getSize()));
    const auto stored = ActivationStore (locked.scratch.file()).load();

    CHECK (stored.key.isNotEmpty());
    CHECK (! text.contains (stored.key));
    CHECK (! text.contains ("AMLIC1"));
    CHECK (! text.contains (stored.signature.substring (0, 20)));
    CHECK (! text.contains (stored.token.substring (0, 20)));

    // A project saved on an activated computer, opened on a locked one, stays locked.
    LockedProcessor other;
    other.processor.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    CHECK (other.processor.isLocked());
}

CREME_TEST (theBuildSwitchDecidesThePlugIn)
{
   #if CREME_REQUIRE_ACTIVATION
    // On: the plug-in waits for the process's own activation, with the store's settings. (This reads
    // the per-user licence file, if there is one, but never writes it, and sends nothing.)
    std::unique_ptr<juce::AudioProcessor> plugin (createPluginFilter());
    auto* processor = dynamic_cast<creme::Processor*> (plugin.get());
    CHECK (processor != nullptr);

    if (processor != nullptr)
    {
        CHECK (processor->getActivation() != nullptr);
        CHECK (processor->getActivation() == Activation::getShared());
        CHECK (processor->getActivation()->getOptions().serverBaseUrl == config::serverBaseUrl);
        CHECK (processor->getActivation()->getOptions().file == ActivationStore::defaultFile());
        CHECK (processor->isLocked() == ! processor->getActivation()->isActivated());

        // And the process's own update check (which asks nothing until an editor has been open a while).
        CHECK (processor->getUpdateChecker() != nullptr);
        CHECK (processor->getUpdateChecker() == creme::update::UpdateChecker::getShared());
        CHECK (processor->getUpdateChecker()->getOptions().serverBaseUrl == config::serverBaseUrl);
    }
   #else
    // Off (the default): exactly the plug-in as it was. No activation, never locked, no network.
    std::unique_ptr<juce::AudioProcessor> plugin (createPluginFilter());
    auto* processor = dynamic_cast<creme::Processor*> (plugin.get());
    CHECK (processor != nullptr);

    if (processor != nullptr)
    {
        CHECK (processor->getActivation() == nullptr);
        CHECK (! processor->isLocked());

        // The process's own update check, with the store's settings. (It reads the per-user settings
        // file but writes nothing, and asks nothing: the editor below is gone before the message loop
        // runs again, and a check waits for an editor that has been open for a while.)
        CHECK (processor->getUpdateChecker() != nullptr);
        CHECK (processor->getUpdateChecker() == creme::update::UpdateChecker::getShared());
        CHECK (processor->getUpdateChecker()->getOptions().serverBaseUrl == config::serverBaseUrl);
        CHECK (processor->getUpdateChecker()->getOptions().delayMs >= 500);

        // No editor panel and no menu item for it either.
        std::unique_ptr<juce::AudioProcessorEditor> editor (processor->createEditorAndMakeActive());
        auto* creme = dynamic_cast<creme::Editor*> (editor.get());
        CHECK (creme != nullptr);

        if (creme != nullptr)
        {
            for (auto* child : creme->getChildren())
                for (auto* grandChild : child->getChildren())
                    CHECK (grandChild->getComponentID() != creme::Editor::activationPanelId
                           && grandChild->getComponentID() != creme::Editor::deactivatePanelId);

            const auto menu = creme->createSettingsMenu();

            for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                CHECK (it.getItem().itemID != creme::Editor::deactivateMenuItemId);
        }

        editor.reset();
        CHECK (! processor->getUpdateChecker()->isChecking());
    }
   #endif
}
