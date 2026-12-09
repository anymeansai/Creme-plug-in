// Renders the editor to PNG files, without a host.
//
//   CremeSnapshot <output-dir> [pixel-scale]
//
// For the look ("ember") it writes
//
//   creme-<look>.png                   a representative state, window at 100 %
//   creme-<look>-default.png           every parameter at its default (the Range on the CREAM zone, 4-16 kHz)
//   creme-<look>-bypassed.png          the representative state, bypassed
//   creme-<look>-delta.png             the representative state with Delta on
//   creme-<look>-smooth.png            the representative state with Smooth on
//   creme-<look>-smooth-bypassed.png   the same, bypassed
//   creme-<look>-balance-dull.png      the representative state, BALANCE reading -6 dB (room for more)
//   creme-<look>-balance-balanced.png  the same, reading 0 dB (balanced)
//   creme-<look>-balance-bright.png    the same, reading +4 dB (too bright)
//   creme-<look>-balance-idle.png      the same, on screen with no reading (silence)
//   creme-<look>-smooth-active.png     Smooth on and holding back 3 dB, BALANCE reading -1 dB
//   creme-<look>-smooth-quiet.png      Smooth on and holding back nothing, BALANCE reading -3 dB
//   creme-<look>-tooltip-balance.png   BALANCE's tooltip, reading -2.5 dB
//   creme-<look>-tooltip-smooth.png    the Smooth lights' tooltip, holding back 2.1 dB
//   creme-<look>-tooltip-cream.png     the range's CREAM zone tooltip, the pointer on the zone's chip: the representative
//                                      state, the Range at its default
//   creme-<look>-tooltip-air.png       the range's AIR zone tooltip, the pointer on the zone's chip
//   creme-<look>-tooltip-upper-mids.png  the UPPER MIDS zone's tooltip (the longest)
//   creme-<look>-hover-<zone>.png      the representative state with the pointer on a zone's chip: the zone lit, its span
//                                      shown, to be clicked; <zone> is upper-mids, presence, brilliance, cream and air
//   creme-<look>-on-presence.png       the Range on the PRESENCE zone (its chip shown as chosen, its span shown)
//   creme-<look>-on-air-hover-brilliance.png  the Range on AIR, the pointer on BRILLIANCE, whose span takes AIR's in
//   creme-<look>-zones-smooth.png      the zones in Smooth's accent: the Range at its default (on CREAM), Smooth on
//   creme-<look>-hover-cream-smooth.png  the same with the pointer on CREAM's chip,
//   creme-<look>-hover-air-smooth.png    on AIR's,
//   creme-<look>-hover-upper-mids-smooth.png  and on UPPER MIDS'
//   creme-<look>-on-brilliance-smooth.png  Smooth on, the Range on BRILLIANCE
//   creme-<look>-menu.png              with the settings menu open
//   creme-<look>-help.png              with the how-to open
//   creme-<look>-edit.png              while a value is being typed
//   creme-<look>-range-edit.png        while a value is being typed for the high edge of the range
//   creme-<look>-150.png               window at 150 %, one image pixel per logical pixel
//   creme-<look>-125.png               window at 125 %, one image pixel per logical pixel
//   creme-<look>-75.png                window at 75 %, one image pixel per logical pixel
//   creme-<look>-live-<size>.png       at 150, 125 and 75 %, one image pixel per logical pixel: Smooth on and
//                                      holding back 2 dB, BALANCE reading +2.5 dB
//
// The first thirty-three are rendered at <pixel-scale> image pixels per logical pixel
// (default 2, i.e. as on a HiDPI display). Smooth is off in all but those that show it on,
// the how-to is closed in all but the one that shows it, and the meter has no reading
// (BALANCE idle, Smooth's lights dim) in all but those that give it one.
//
// Then, for each look, the licence activation (as a build with CREME_REQUIRE_ACTIVATION shows it),
// in a window of its own whose store is a stand-in: nothing is sent anywhere, and the licence is
// kept in a scratch folder, never in the user's settings.
//
//   creme-<look>-activate.png              the key panel, empty (the keyboard focus in the field)
//   creme-<look>-activate-typed.png        a key typed
//   creme-<look>-activate-checking.png     while the store is asked
//   creme-<look>-activate-invalid.png      a key with a typo, caught before anything is sent
//   creme-<look>-activate-rejected.png     403: the store's text (a key for another product)
//   creme-<look>-activate-limit.png        409: the store's text and what to do
//   creme-<look>-activate-offline.png      no connection
//   creme-<look>-activate-error.png        500
//   creme-<look>-activate-unverified.png   200 without a signed licence
//   creme-<look>-activate-<size>.png       the empty panel at 75, 125 and 150 %, and
//   creme-<look>-activate-limit-75.png     the longest message at 75 %, one image pixel per logical pixel
//   creme-<look>-menu-licence.png          activated: the settings menu with "Deactivate this computer..."
//   creme-<look>-deactivate.png            the confirmation
//   creme-<look>-deactivate-busy.png       while the store is asked
//   creme-<look>-deactivate-offline.png    no connection: still activated
//
// Then the update notice, as the plug-in shows it when the store says a newer version is out, in
// windows whose store is a stand-in (nothing is sent, and the update check's settings are kept in a
// scratch folder, never in the user's):
//
//   creme-<look>-update.png                "Crème 2.0.0 is available", DOWNLOAD and the cross
//   creme-<look>-update-message.png        the store's own message instead
//   creme-<look>-update-long.png           a long product name and version,
//   creme-<look>-update-long-message.png   and a long message from the store: cut short
//   creme-<look>-update-no-link.png        no installer for this platform (null, as the store sends
//                                          today; its product page is never used instead): no DOWNLOAD
//   creme-<look>-update-hover.png          the pointer on DOWNLOAD
//   creme-<look>-update-focus.png          DOWNLOAD with the keyboard focus, then the cross with it
//   creme-<look>-update-focus-dismiss.png
//   creme-<look>-update-smooth.png         Smooth on (the look's second accent)
//   creme-<look>-update-help.png           the how-to open: the notice is under it
//   creme-<look>-update-locked.png         the key panel up (a build that needs activation): under it too
//   creme-<look>-update-menu.png           the settings menu: "Check for updates", ticked
//   creme-<look>-update-menu-off.png       unticked (and no notice)
//   creme-<look>-update-<size>.png         at 75, 125 and 150 %, one image pixel per logical pixel,
//   creme-<look>-update-long-75.png        and the long one at 75 %
//
// On Linux run it under a virtual display:  xvfb-run -a CremeSnapshot out

#include "Metering.h"
#include "Parameters.h"
#include "licensing/Activation.h"
#include "licensing/LicenseConfig.h"
#include "licensing/LicenseKey.h"
#include "licensing/MachineId.h"
#include "ui/ActivationPanel.h"
#include "ui/Editor.h"
#include "ui/RangeSlider.h"
#include "ui/UpdateNotice.h"
#include "update/UpdateChecker.h"

#include "monocypher-ed25519.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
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
    creme::Metering reading;        // no reading (inactive) unless a snapshot sets one: see makeReading()
    int metersWanted = 0;           // requests for readings not yet given up
};

/** A reading from the meter while audio plays. */
creme::Metering makeReading (float airVersusPinkDb, float smoothHeldBackDb = 0.0f)
{
    creme::Metering reading;
    reading.airVersusPinkDb = airVersusPinkDb;
    reading.smoothHeldBackDb = smoothHeldBackDb;
    reading.active = true;
    return reading;
}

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

juce::TooltipWindow* findTooltipWindow (juce::Component& root)
{
    if (auto* window = dynamic_cast<juce::TooltipWindow*> (&root))
        return window;

    for (auto* child : root.getChildren())
        if (auto* found = findTooltipWindow (*child))
            return found;

    return nullptr;
}

void setWindowScale (creme::Editor& editor, float scale)
{
    editor.setSize (juce::roundToInt (static_cast<float> (creme::Editor::baseWidth) * scale),
                    juce::roundToInt (static_cast<float> (creme::Editor::baseHeight) * scale));
}

bool pumpUntil (const std::function<bool()>& condition, int timeoutMs = 5000)
{
    const auto end = juce::Time::getMillisecondCounter() + static_cast<juce::uint32> (timeoutMs);

    while (! condition())
    {
        if (juce::Time::getMillisecondCounter() > end)
            return false;

        pump (5);
    }

    return true;
}

//==============================================================================
/** Stands in for the store: answers every request with the reply it was last given, and can hold
    a request to show what the window looks like meanwhile. Nothing reaches the network.
*/
class StandInStore final : public creme::licensing::Transport
{
public:
    void answerWith (creme::licensing::Reply reply)
    {
        const juce::ScopedLock sl (lock);
        next = std::move (reply);
    }

    void hold()
    {
        const juce::ScopedLock sl (lock);
        held = true;
        released.reset();
    }

    void release()
    {
        {
            const juce::ScopedLock sl (lock);
            held = false;
        }

        released.signal();
    }

    creme::licensing::Reply post (const juce::String&, const juce::String&, int) override
    {
        bool wait = false;

        {
            const juce::ScopedLock sl (lock);
            wait = held;
        }

        if (wait)
        {
            waiting = true;
            released.wait (-1);
            waiting = false;
        }

        const juce::ScopedLock sl (lock);
        return cancelled ? creme::licensing::Reply {} : next;
    }

    void cancel() override
    {
        {
            const juce::ScopedLock sl (lock);
            cancelled = true;
        }

        released.signal();
    }

    std::atomic<bool> waiting { false };

private:
    juce::CriticalSection lock;
    juce::WaitableEvent released { true };
    creme::licensing::Reply next;
    bool held = false, cancelled = false;
};

creme::licensing::Reply storeReply (int status, const juce::String& body)
{
    creme::licensing::Reply reply;
    reply.reached = true;
    reply.status = status;
    reply.body = body;
    return reply;
}

/** A key pair made up here, so that a window can be shown activated. The plug-in itself only
    ever has the store's public key.
*/
struct StandInSigner
{
    StandInSigner()
    {
        std::uint8_t seed[32];

        for (size_t i = 0; i < sizeof (seed); ++i)
            seed[i] = static_cast<std::uint8_t> (0xa1 + 3 * i);

        crypto_ed25519_key_pair (secretKey, publicKey.data(), seed);
    }

    juce::String sign (const juce::String& text) const
    {
        creme::licensing::SignatureBytes signature {};
        crypto_ed25519_sign (signature.data(), secretKey,
                             reinterpret_cast<const std::uint8_t*> (text.toRawUTF8()), text.getNumBytesAsUTF8());
        return creme::licensing::encodeBase64 (signature.data(), signature.size());
    }

    creme::licensing::PublicKey publicKey {};
    std::uint8_t secretKey[64] {};
};

/** The store's 409 text, word for word: one machine per key, so "another machine". It names the
    support address itself, so the panel shows it as it is.
*/
const char* const storeLimitText = "This key is already active on another machine. Deactivate it there first "
                                   "(or write to support@anymeansaudio.com).";

//==============================================================================
/** Stands in for the store's version endpoint: answers with the reply it was given. */
class StandInVersionServer final : public creme::update::Fetcher
{
public:
    explicit StandInVersionServer (creme::update::Response replyToGive) : reply (std::move (replyToGive)) {}

    creme::update::Response get (const juce::String&, int) override     { return reply; }
    void cancel() override {}

private:
    const creme::update::Response reply;
};

/** The store's reply to GET /api/version, with these fields (null where empty), in the store's
    shape: with the installers on AnyMeans's download hosts, or without them (null, as for Crème
    today). The product page is always there, as the store sends it; the plug-in never opens it.
*/
creme::update::Response versionReply (const juce::String& latestVersion, const juce::String& message = {},
                                      const juce::String& product = juce::String::fromUTF8 ("Cr\xc3\xa8me"),
                                      bool withInstallers = true)
{
    auto* body = new juce::DynamicObject();
    body->setProperty ("ok", true);
    body->setProperty ("product", product);
    body->setProperty ("latestVersion", latestVersion);
    body->setProperty ("downloadUrl", withInstallers ? juce::var ("https://downloads.anymeansaudio.com/Creme-" + latestVersion + "-Windows.exe")
                                                     : juce::var());
    body->setProperty ("downloadUrlMac", withInstallers ? juce::var ("https://dl.anymeansaudio.com/Creme-" + latestVersion + "-macOS.pkg")
                                                        : juce::var());
    body->setProperty ("notesUrl", "https://anymeansaudio.com/creme");
    body->setProperty ("message", message.isNotEmpty() ? juce::var (message) : juce::var());

    creme::update::Response reply;
    reply.reached = true;
    reply.status = 200;
    reply.body = juce::JSON::toString (juce::var (body), true);
    return reply;
}

} // namespace

int main (int argc, char* argv[])
{
   #if JUCE_LINUX || JUCE_BSD
    // The snapshots with a meter reading put the window on screen for a moment. A virtual display has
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

    static const char* const names[creme::numThemes] = { "ember" };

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

            // The meter's read-outs ask for readings only while they are on screen, and BALANCE
            // shows the first one it gets there at once; Smooth's lights rise within a few frames.
            const auto onScreen = [&] (const creme::Metering& reading, auto&& action)
            {
                host.reading = reading;
                editor.addToDesktop (0);
                editor.setVisible (true);
                pump (250);
                action();

                editor.removeFromDesktop();
                editor.setVisible (false);
                host.reading = {};
                pump (50);
            };

            for (const auto& [suffix, db] : { std::pair ("-balance-dull", -6.0f), std::pair ("-balance-balanced", 0.0f),
                                              std::pair ("-balance-bright", 4.0f) })
            {
                const auto name = base + suffix;    // (a lambda may not capture a structured binding in C++17)
                onScreen (makeReading (db), [&] { save (name, pixelScale); });
            }

            onScreen ({}, [&] { save (base + "-balance-idle", pixelScale); });

            setRepresentativeState (host.state, false, false, true);
            pump (50);
            onScreen (makeReading (-1.0f, 3.0f), [&] { save (base + "-smooth-active", pixelScale); });
            onScreen (makeReading (-3.0f, 0.0f), [&] { save (base + "-smooth-quiet", pixelScale); });

            // Tooltips: shown as if the pointer had come to rest on each read-out.
            const auto showTooltip = [&] (const char* id, juce::Point<int> offset, const juce::String& suffix)
            {
                auto* target = findComponentWithId (editor, id);
                auto* tooltips = findTooltipWindow (editor);
                auto* client = dynamic_cast<juce::TooltipClient*> (target);

                if (target == nullptr || tooltips == nullptr || client == nullptr)
                {
                    std::cerr << "No tooltip for " << id << std::endl;
                    ok = false;
                    return;
                }

                tooltips->displayTip (target->localPointToGlobal (offset), client->getTooltip());
                save (base + suffix, pixelScale);
                tooltips->hideTip();
            };

            // One of the range's zones as it is with the pointer on its chip: lit. There is no
            // pointer here, so the zone's button is told that it is under one. The action is
            // given the middle of the button.
            const auto withPointerOn = [&] (const char* zoneId, auto&& action)
            {
                if (auto* zone = dynamic_cast<juce::Button*> (findComponentWithId (editor, zoneId)))
                {
                    zone->setState (juce::Button::buttonOver);
                    action (zone->getLocalBounds().getCentre());
                    zone->setState (juce::Button::buttonNormal);
                }
                else
                {
                    std::cerr << "No zone " << zoneId << std::endl;
                    ok = false;
                }
            };

            using creme::ui::RangeSlider;
            const auto* const creamZone = RangeSlider::creamZoneId;
            const auto* const airZone = RangeSlider::airZoneId;
            const auto* const upperMidsZone = RangeSlider::upperMidsZoneId;
            const auto* const brillianceZone = RangeSlider::brillianceZoneId;

            const auto setRange = [&] (float low, float high)
            {
                setParameter (host.state, creme::params::id::lowFreq, creme::params::lowFreqMin);   // (so that the pair is legal throughout)
                setParameter (host.state, creme::params::id::highFreq, high);
                setParameter (host.state, creme::params::id::lowFreq, low);
                pump (50);
            };

            onScreen (makeReading (-2.5f, 2.1f), [&]
            {
                showTooltip ("balance", { 230, 25 }, "-tooltip-balance");
                showTooltip ("smooth-activity", { 32, 7 }, "-tooltip-smooth");
                withPointerOn (airZone, [&] (juce::Point<int> middle) { showTooltip (airZone, middle, "-tooltip-air"); });
                withPointerOn (upperMidsZone, [&] (juce::Point<int> middle) { showTooltip (upperMidsZone, middle, "-tooltip-upper-mids"); });
            });

            // The zones lit: first with Smooth off, in the look's own accent.
            setRepresentativeState (host.state, false);
            pump (50);

            for (const auto& [zoneId, suffix] : { std::pair (upperMidsZone, "-hover-upper-mids"), std::pair (RangeSlider::presenceZoneId, "-hover-presence"),
                                                  std::pair (brillianceZone, "-hover-brilliance"), std::pair (creamZone, "-hover-cream"),
                                                  std::pair (airZone, "-hover-air") })
            {
                const auto name = base + suffix;
                withPointerOn (zoneId, [&] (juce::Point<int>) { save (name, pixelScale); });
            }

            // The range on a zone: its chip shown as chosen. Then the pointer on another zone,
            // whose span is shown instead.
            setRange (RangeSlider::presenceZoneLowHz, RangeSlider::presenceZoneHighHz);
            save (base + "-on-presence", pixelScale);

            setRange (RangeSlider::airZoneLowHz, RangeSlider::airZoneHighHz);
            withPointerOn (brillianceZone, [&] (juce::Point<int>) { save (base + "-on-air-hover-brilliance", pixelScale); });

            setParameterToDefault (host.state, creme::params::id::lowFreq);
            setParameterToDefault (host.state, creme::params::id::highFreq);
            pump (50);
            withPointerOn (creamZone, [&] (juce::Point<int> middle) { showTooltip (creamZone, middle, "-tooltip-cream"); });

            setParameter (host.state, creme::params::id::smooth, 1.0f);
            pump (50);
            save (base + "-zones-smooth", pixelScale);
            withPointerOn (creamZone, [&] (juce::Point<int>) { save (base + "-hover-cream-smooth", pixelScale); });
            withPointerOn (airZone, [&] (juce::Point<int>) { save (base + "-hover-air-smooth", pixelScale); });
            withPointerOn (upperMidsZone, [&] (juce::Point<int>) { save (base + "-hover-upper-mids-smooth", pixelScale); });

            setRange (RangeSlider::brillianceZoneLowHz, RangeSlider::brillianceZoneHighHz);
            save (base + "-on-brilliance-smooth", pixelScale);

            setRepresentativeState (host.state, false);
            pump (50);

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

            for (const auto& [suffix, scale] : { std::pair ("-150", 1.5f), std::pair ("-125", 1.25f), std::pair ("-75", 0.75f) })
            {
                setWindowScale (editor, scale);
                pump (50);
                save (base + suffix, 1.0f);
            }

            setRepresentativeState (host.state, false, false, true);

            for (const auto& [suffix, scale] : { std::pair ("-live-150", 1.5f), std::pair ("-live-125", 1.25f), std::pair ("-live-75", 0.75f) })
            {
                setWindowScale (editor, scale);
                pump (50);
                const auto name = base + suffix;
                onScreen (makeReading (2.5f, 2.0f), [&] { save (name, 1.0f); });
            }

            setRepresentativeState (host.state, false);
        }
    }

    //==============================================================================
    // Licence activation, with a stand-in store and a scratch folder for the licence.
    {
        namespace lic = creme::licensing;

        const auto scratch = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                 .getNonexistentChildFile ("creme-snapshot-activation", "", false);
        scratch.createDirectory();

        const auto store = std::make_shared<StandInStore>();
        const StandInSigner signer;

        lic::Activation::Options options;
        options.transport = store;
        options.file = scratch.getChildFile ("Creme.activation");
        options.terms.publicKey = signer.publicKey;
        options.terms.productId = lic::config::productId;
        options.serverBaseUrl = "https://store.invalid";
        options.machineId = lic::machineIdFromDeviceId ("snapshot computer");

        const auto activation = std::make_shared<lic::Activation> (options);

        const juce::String body ("CREMEDEM0KEY7XQ");
        const auto key = body + lic::keyChecksum (body);
        const auto typo = key.substring (0, 12) + (key.substring (12, 13) == "Z" ? "Y" : "Z") + key.substring (13);

        const auto failure = [] (int status, const char* code, const juce::String& error)
        {
            return storeReply (status, "{\"ok\": false, \"code\": \"" + juce::String (code) + "\", \"error\": \"" + error + "\"}");
        };

        const auto saveWindow = [&] (creme::Editor& window, const juce::String& name, float scale)
        {
            const auto image = window.createComponentSnapshot (window.getLocalBounds(), true, scale);
            const auto file = outputDir.getChildFile (name + ".png");

            if (writePng (image, file))
                std::cout << file.getFullPathName() << std::endl;
            else
                ok = false;
        };

        const auto openWindow = [&] (int look)
        {
            auto window = std::make_unique<creme::Editor> (host, host.state, activation);
            window->applyTheme (static_cast<creme::ThemeId> (look));
            setWindowScale (*window, 1.0f);
            window->addToDesktop (0);
            window->setVisible (true);
            pump (200);
            return window;
        };

        const auto component = [] (creme::Editor& window, const char* id) { return findComponentWithId (window, id); };

        const auto click = [&] (creme::Editor& window, const char* id)
        {
            if (auto* button = dynamic_cast<juce::Button*> (component (window, id)))
            {
                button->triggerClick();
                pump (20);
            }
            else
            {
                std::cerr << "No " << id << std::endl;
                ok = false;
            }
        };

        const auto askAndWait = [&] (creme::Editor& window, const lic::Reply& reply)
        {
            store->answerWith (reply);
            click (window, creme::ui::ActivationPanel::activateButtonId);

            auto* panel = dynamic_cast<creme::ui::ActivationPanel*> (component (window, creme::Editor::activationPanelId));

            if (panel == nullptr || ! pumpUntil ([panel] { return ! panel->isChecking(); }))
                ok = false;

            pump (50);
        };

        const auto keyField = [&] (creme::Editor& window)
        {
            return dynamic_cast<juce::TextEditor*> (component (window, creme::ui::ActivationPanel::keyFieldId));
        };

        for (int i = 0; i < creme::numThemes; ++i)
        {
            const auto base = juce::String ("creme-") + names[i];

            setRepresentativeState (host.state, false);

            {
                auto window = openWindow (i);
                saveWindow (*window, base + "-activate", pixelScale);

                if (auto* field = keyField (*window))
                {
                    field->insertTextAtCaret (lic::formatKey (key).toLowerCase());
                    pump (50);
                    saveWindow (*window, base + "-activate-typed", pixelScale);

                    // Checking: the store is held while the window is drawn, then answers that it cannot be reached.
                    store->answerWith ({});
                    store->hold();
                    click (*window, creme::ui::ActivationPanel::activateButtonId);
                    ok = pumpUntil ([&store] { return store->waiting.load(); }) && ok;
                    pump (130);
                    saveWindow (*window, base + "-activate-checking", pixelScale);
                    store->release();

                    auto* panel = dynamic_cast<creme::ui::ActivationPanel*> (component (*window, creme::Editor::activationPanelId));
                    ok = panel != nullptr && pumpUntil ([panel] { return ! panel->isChecking(); }) && ok;
                    pump (50);
                    saveWindow (*window, base + "-activate-offline", pixelScale);

                    askAndWait (*window, failure (403, "wrong_product", "That license key is for a different AnyMeans plug-in."));
                    saveWindow (*window, base + "-activate-rejected", pixelScale);

                    askAndWait (*window, failure (409, "activation_limit", storeLimitText));
                    saveWindow (*window, base + "-activate-limit", pixelScale);

                    askAndWait (*window, storeReply (500, "Internal Server Error"));
                    saveWindow (*window, base + "-activate-error", pixelScale);

                    askAndWait (*window, storeReply (200, "{\"ok\": true, \"activationToken\": \"" + juce::String::repeatedString ("3f", 32)
                                                            + "\", \"activationsUsed\": 1, \"maxActivations\": 2, \"alreadyActive\": false}"));
                    saveWindow (*window, base + "-activate-unverified", pixelScale);

                    field->clear();
                    field->insertTextAtCaret (typo);
                    pump (50);
                    click (*window, creme::ui::ActivationPanel::activateButtonId);
                    pump (50);
                    saveWindow (*window, base + "-activate-invalid", pixelScale);
                }
                else
                {
                    std::cerr << "No key field" << std::endl;
                    ok = false;
                }
            }

            {
                auto window = openWindow (i);

                for (const auto& [suffix, scale] : { std::pair ("-activate-75", 0.75f), std::pair ("-activate-125", 1.25f),
                                                     std::pair ("-activate-150", 1.5f) })
                {
                    setWindowScale (*window, scale);
                    pump (50);
                    saveWindow (*window, base + suffix, 1.0f);
                }

                setWindowScale (*window, 0.75f);

                if (auto* field = keyField (*window))
                    field->insertTextAtCaret (key);

                pump (50);
                askAndWait (*window, failure (409, "activation_limit", storeLimitText));
                saveWindow (*window, base + "-activate-limit-75", 1.0f);
            }

            // Activated (a licence signed by the stand-in): the settings menu and the confirmation.
            {
                const auto license = "AMLIC1|" + juce::String (lic::config::productId) + "|" + key + "|" + options.machineId
                                   + "|2026-11-18T04:34:25.000Z";
                lic::StoredLicence licence;
                licence.key = key;
                licence.token = juce::String::repeatedString ("3f", 32);
                licence.license = license;
                licence.signature = signer.sign (license);
                lic::ActivationStore (options.file).save (licence);
                activation->refresh();

                if (! activation->isActivated())
                {
                    std::cerr << "The stand-in licence does not check out" << std::endl;
                    ok = false;
                }

                auto window = openWindow (i);

                if (auto* settings = dynamic_cast<juce::Button*> (component (*window, "settings")))
                {
                    settings->onClick();
                    pump (50);
                    saveWindow (*window, base + "-menu-licence", pixelScale);
                    juce::PopupMenu::dismissAllActiveMenus();
                    pump (50);
                }

                window->chooseSettingsMenuItem (creme::Editor::deactivateMenuItemId);
                pump (50);
                saveWindow (*window, base + "-deactivate", pixelScale);

                store->answerWith ({});
                store->hold();
                click (*window, creme::ui::DeactivatePanel::deactivateButtonId);
                ok = pumpUntil ([&store] { return store->waiting.load(); }) && ok;
                pump (130);
                saveWindow (*window, base + "-deactivate-busy", pixelScale);
                store->release();

                auto* confirm = dynamic_cast<creme::ui::DeactivatePanel*> (component (*window, creme::Editor::deactivatePanelId));
                ok = confirm != nullptr && pumpUntil ([confirm] { return ! confirm->isDeactivating(); }) && ok;
                pump (50);
                saveWindow (*window, base + "-deactivate-offline", pixelScale);

                if (! activation->isActivated())
                {
                    std::cerr << "Deactivated although the store could not be reached" << std::endl;
                    ok = false;
                }

                click (*window, creme::ui::DeactivatePanel::cancelButtonId);
            }

            lic::ActivationStore (options.file).clear();
            activation->refresh();
        }

        scratch.deleteRecursively();
    }

    //==============================================================================
    // The update notice, with a stand-in for the store and a scratch folder for the settings.
    {
        namespace upd = creme::update;

        const auto scratch = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                 .getNonexistentChildFile ("creme-snapshot-update", "", false);
        scratch.createDirectory();

        int made = 0;

        // An update check that has just been told of this reply, for a window or two.
        const auto makeChecker = [&] (const upd::Response& reply)
        {
            upd::UpdateChecker::Options o;
            o.fetcher = std::make_shared<StandInVersionServer> (reply);
            o.settingsFile = scratch.getChildFile ("Creme-" + juce::String (++made) + ".settings");
            o.serverBaseUrl = "https://store.invalid";
            o.productId = creme::licensing::config::productId;
            o.productName = juce::String::fromUTF8 ("Cr\xc3\xa8me");
            o.currentVersion = CREME_VERSION_STRING;
            o.platform = upd::Platform::windows;    // a system the store has an installer for, wherever this runs
            o.delayMs = 1;
            o.openLink = [] (const juce::String&) { return true; };     // never the browser from here
            return std::make_shared<upd::UpdateChecker> (o);
        };

        const auto saveWindow = [&] (creme::Editor& window, const juce::String& name, float scale)
        {
            const auto image = window.createComponentSnapshot (window.getLocalBounds(), true, scale);
            const auto file = outputDir.getChildFile (name + ".png");

            if (writePng (image, file))
                std::cout << file.getFullPathName() << std::endl;
            else
                ok = false;
        };

        const auto notice = [] (creme::Editor& window)
        {
            return dynamic_cast<creme::ui::UpdateNotice*> (findComponentWithId (window, creme::Editor::updateNoticeId));
        };

        // A window, once its update check has been told of the release.
        const auto openWindow = [&] (const std::shared_ptr<upd::UpdateChecker>& checker, int look,
                                     std::shared_ptr<creme::licensing::Activation> activation = nullptr)
        {
            auto window = std::make_unique<creme::Editor> (host, host.state, activation, checker);
            window->applyTheme (static_cast<creme::ThemeId> (look));
            setWindowScale (*window, 1.0f);
            window->addToDesktop (0);
            window->setVisible (true);

            if (notice (*window) == nullptr || ! pumpUntil ([&] { return ! checker->isChecking() && checker->getNotice().has_value(); }))
            {
                std::cerr << "The update check did not come back with the release" << std::endl;
                ok = false;
            }

            pump (100);
            return window;
        };

        const auto longProduct = juce::String::fromUTF8 ("Cr\xc3\xa8me Professional Mastering Edition");
        const auto longMessage = juce::String::fromUTF8 ("Cr\xc3\xa8me 12.345.6789 is out, with a new Smooth, "
                                                         "five more zones, and a much longer list of changes than fits here");

        for (int i = 0; i < creme::numThemes; ++i)
        {
            const auto base = juce::String ("creme-") + names[i] + "-update";

            setRepresentativeState (host.state, false);

            const auto plain = makeChecker (versionReply ("2.0.0"));

            {
                auto window = openWindow (plain, i);
                saveWindow (*window, base, pixelScale);

                if (! notice (*window)->isVisible())
                {
                    std::cerr << "No update notice" << std::endl;
                    ok = false;
                }

                if (auto* download = dynamic_cast<juce::Button*> (findComponentWithId (*window, creme::ui::UpdateNotice::downloadButtonId));
                    download != nullptr && download->isVisible())
                {
                    download->setState (juce::Button::buttonOver);
                    saveWindow (*window, base + "-hover", pixelScale);
                    download->setState (juce::Button::buttonNormal);
                }
                else
                {
                    std::cerr << "No DOWNLOAD button" << std::endl;
                    ok = false;
                }

                // This window is on screen, so the Smooth switch glides over (130 ms) and the accent
                // comes in with it: wait until it is all the way there. (After 100 ms the picture
                // caught it on the way, a little further on some runs than others.)
                setRepresentativeState (host.state, false, false, true);
                pump (250);
                saveWindow (*window, base + "-smooth", pixelScale);
                setRepresentativeState (host.state, false);
                pump (250);

                if (auto* help = dynamic_cast<juce::Button*> (findComponentWithId (*window, "help")))
                {
                    help->onClick();
                    pump (50);
                    saveWindow (*window, base + "-help", pixelScale);
                    help->onClick();
                    pump (50);

                    if (! notice (*window)->isVisible())
                    {
                        std::cerr << "The update notice did not come back after the how-to" << std::endl;
                        ok = false;
                    }
                }

                if (auto* settings = dynamic_cast<juce::Button*> (findComponentWithId (*window, "settings")))
                {
                    settings->onClick();
                    pump (50);
                    saveWindow (*window, base + "-menu", pixelScale);
                    juce::PopupMenu::dismissAllActiveMenus();
                    pump (50);
                }

                for (const auto& [suffix, scale] : { std::pair ("-75", 0.75f), std::pair ("-125", 1.25f), std::pair ("-150", 1.5f) })
                {
                    setWindowScale (*window, scale);
                    pump (50);
                    saveWindow (*window, base + suffix, 1.0f);
                }

                // "Check for updates" off: no notice, and the item unticked.
                setWindowScale (*window, 1.0f);
                window->chooseSettingsMenuItem (creme::Editor::checkForUpdatesMenuItemId);
                pump (50);

                if (auto* settings = dynamic_cast<juce::Button*> (findComponentWithId (*window, "settings")))
                {
                    settings->onClick();
                    pump (50);
                    saveWindow (*window, base + "-menu-off", pixelScale);
                    juce::PopupMenu::dismissAllActiveMenus();
                    pump (50);
                }

                window->chooseSettingsMenuItem (creme::Editor::checkForUpdatesMenuItemId);
                pump (50);
            }

            // The keyboard focus on DOWNLOAD, then on the cross (as Tab takes it there), in a window of its own.
            {
                auto window = openWindow (plain, i);

                for (const auto& [id, suffix] : { std::pair (creme::ui::UpdateNotice::downloadButtonId, "-focus"),
                                                  std::pair (creme::ui::UpdateNotice::dismissButtonId, "-focus-dismiss") })
                {
                    if (auto* button = findComponentWithId (*window, id))
                    {
                        button->grabKeyboardFocus();
                        pump (50);
                        saveWindow (*window, base + suffix, pixelScale);
                    }
                    else
                    {
                        std::cerr << "No " << id << std::endl;
                        ok = false;
                    }
                }
            }

            {
                auto window = openWindow (makeChecker (versionReply ("2.0.0", juce::String::fromUTF8 ("New in 2.0: a gentler Smooth"))), i);
                saveWindow (*window, base + "-message", pixelScale);
            }

            {
                auto window = openWindow (makeChecker (versionReply ("12.345.6789", {}, longProduct)), i);
                saveWindow (*window, base + "-long", pixelScale);
            }

            {
                auto window = openWindow (makeChecker (versionReply ("12.345.6789", longMessage, longProduct)), i);
                saveWindow (*window, base + "-long-message", pixelScale);
                setWindowScale (*window, 0.75f);
                pump (50);
                saveWindow (*window, base + "-long-75", 1.0f);
            }

            {
                auto window = openWindow (makeChecker (versionReply ("2.0.0", {}, juce::String::fromUTF8 ("Cr\xc3\xa8me"), false)), i);
                saveWindow (*window, base + "-no-link", pixelScale);

                auto* download = findComponentWithId (*window, creme::ui::UpdateNotice::downloadButtonId);

                if (! notice (*window)->isVisible() || download == nullptr || download->isVisible())
                {
                    std::cerr << "The notice without an installer is not shown, or shows DOWNLOAD" << std::endl;
                    ok = false;
                }
            }

            // Locked, waiting for a licence key: the notice is under the key panel.
            {
                const auto store = std::make_shared<StandInStore>();
                creme::licensing::Activation::Options options;
                options.transport = store;
                options.file = scratch.getChildFile ("Creme.activation");
                options.terms.publicKey = StandInSigner().publicKey;
                options.terms.productId = creme::licensing::config::productId;
                options.serverBaseUrl = "https://store.invalid";
                options.machineId = creme::licensing::machineIdFromDeviceId ("snapshot computer");

                auto window = openWindow (plain, i, std::make_shared<creme::licensing::Activation> (options));
                saveWindow (*window, base + "-locked", pixelScale);

                if (notice (*window)->isVisible())
                {
                    std::cerr << "The update notice shows over the key panel" << std::endl;
                    ok = false;
                }
            }
        }

        scratch.deleteRecursively();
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
