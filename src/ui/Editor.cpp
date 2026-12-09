#include "Editor.h"

#include "ActivationPanel.h"
#include "BalanceMeter.h"
#include "HeaderControls.h"
#include "HelpPanel.h"
#include "Knob.h"
#include "LookAndFeel.h"
#include "Metering.h"
#include "Parameters.h"
#include "Preferences.h"
#include "RangeSlider.h"
#include "SmoothActivity.h"
#include "Switch.h"
#include "UpdateNotice.h"
#include "licensing/Activation.h"
#include "update/UpdateChecker.h"

#include <cmath>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>

namespace creme
{
namespace
{
    // The design, in logical pixels at 100 %.
    namespace layout
    {
        constexpr int padX = 24;                    // left and right margins of the panel
        constexpr int headerCentreY = 40;           // logo, Delta button, "Active" switch, help and settings buttons
        constexpr int controlsTop = 62;             // everything below here dims when bypassed
        constexpr int mainKnobCentreY = 190;
        constexpr int rangeTop = 324;
        constexpr int balanceTop = 444;             // BALANCE, just under the range's read-out
        constexpr int smallKnobCentreY = 549;
        constexpr int smallKnobSpacing = 160;       // between the centres of Mix and Output
        constexpr int settingsButtonSize = 28;      // the help and Delta buttons are the same size
        constexpr int deltaGap = 8;                 // between the Delta button and the "Active" label
        constexpr int menuDrop = 14;                // from the settings button down to the menu's panel
        constexpr int noticeTop = 628;              // the update notice: at the foot, under the small knobs' values
        constexpr int noticeMaxWidth = 340;         // centred, clear of the window's resize corner at every size
    }

    constexpr float bypassedAlpha = 0.65f;
    constexpr int tooltipDelay = 600;               // milliseconds the pointer rests before a tooltip shows

    constexpr float windowScales[] = { 0.75f, 1.0f, 1.25f, 1.5f };
    constexpr int scaleMenuIdBase = 200;
    constexpr int aboutMenuId = 300;
    constexpr int deactivateMenuId = Editor::deactivateMenuItemId;
    constexpr int checkForUpdatesMenuId = Editor::checkForUpdatesMenuItemId;

    //==============================================================================
    /** Whole per cent, except that below 10 % the tenths the parameters step in are shown
        when there are any: "65%", "9.5%", "0.3%".
    */
    juce::String percentText (double value)
    {
        const auto tenths = juce::roundToInt (value * 10.0);

        if (tenths > 0 && tenths < 100 && tenths % 10 != 0)
            return juce::String (tenths / 10) + "." + juce::String (tenths % 10) + "%";

        return juce::String (juce::roundToInt (value)) + "%";
    }

    juce::String decibelText (double value)
    {
        const auto tenths = juce::roundToInt (value * 10.0);
        const auto magnitude = juce::String (std::abs (tenths) / 10) + "." + juce::String (std::abs (tenths) % 10) + " dB";

        if (tenths == 0)
            return magnitude;

        return (tenths > 0 ? juce::String ("+") : juce::String::fromUTF8 ("\xe2\x88\x92")) + magnitude;   // a true minus sign
    }

    double parseNumber (const juce::String& text)
    {
        return text.replace (juce::String::fromUTF8 ("\xe2\x88\x92"), "-")
                   .replaceCharacter (',', '.')
                   .retainCharacters ("0123456789.-")
                   .getDoubleValue();
    }

    /** Shows a knob's value in the interface's own compact form, and reads typed values back. */
    void setValueText (ui::KnobSlider& knob, juce::String (*toText) (double))
    {
        knob.textFromValueFunction = toText;
        knob.valueFromTextFunction = [&knob] (const juce::String& text)
        {
            // Text with no number in it leaves the value where it was.
            return text.containsAnyOf ("0123456789") ? parseNumber (text) : knob.getValue();
        };
        knob.updateText();
    }

    /** Gives a knob whose range straddles zero a scale with zero at twelve o'clock, each
        half linear. This only changes how the knob is laid out, not the parameter.
    */
    void centreKnobOnZero (juce::Slider& slider)
    {
        const auto range = slider.getRange();

        if (! (range.getStart() < 0.0 && range.getEnd() > 0.0))
            return;

        juce::NormalisableRange<double> mapped (range.getStart(), range.getEnd(),
                                                [] (double start, double end, double proportion)
                                                {
                                                    return proportion < 0.5 ? start * (1.0 - 2.0 * proportion)
                                                                            : end * (2.0 * proportion - 1.0);
                                                },
                                                [] (double start, double end, double value)
                                                {
                                                    return juce::jlimit (0.0, 1.0, value < 0.0 ? 0.5 * (1.0 - value / start)
                                                                                               : 0.5 + 0.5 * value / end);
                                                });
        mapped.interval = slider.getInterval();
        slider.setNormalisableRange (mapped);
    }

    //==============================================================================
    /** The editor's tooltips.

        BALANCE's and Smooth's lights' tooltips carry a live number, which changes several
        times a second while music plays. juce::TooltipWindow starts its wait again whenever
        the text under the pointer changes, so on its own it would never show them. While no
        tip is up, this keeps the text such a read-out had when the pointer came to it, for as
        long as it has one; once the tip is up, the tip follows the text.

        Only the read-outs that follow the meter are held like this. Elsewhere a different text
        means a different place, such as the range's zones, and the tip follows the pointer.
    */
    class Tooltips final : public juce::TooltipWindow
    {
    public:
        using juce::TooltipWindow::TooltipWindow;

        juce::String getTipFor (juce::Component& c) override
        {
            const auto tip = juce::TooltipWindow::getTipFor (c);

            if (dynamic_cast<ui::MeterView*> (&c) == nullptr)
            {
                heldFor = nullptr;
                held.clear();
                return tip;
            }

            if (! isVisible() && &c == heldFor.getComponent() && held.isNotEmpty() && tip.isNotEmpty())
                return held;

            heldFor = &c;
            held = tip;
            return tip;
        }

    private:
        juce::Component::SafePointer<juce::Component> heldFor;
        juce::String held;
    };

    //==============================================================================
    /** The knobs, the range slider, BALANCE and the Smooth switch with its activity lights:
        the part of the window that dims when bypassed.
    */
    class Controls final : public juce::Component
    {
    public:
        Controls (ui::Skin& skin, juce::AudioProcessorValueTreeState& state, MeterSource* meterSource)
            : cremeKnob (ui::KnobSize::large, juce::String::fromUTF8 ("CR\xc3\x88ME")),
              mixKnob (ui::KnobSize::small, "MIX"),
              outputKnob (ui::KnobSize::small, "OUTPUT"),
              range (skin, state),
              balance (skin, meterSource),
              smoothSwitch (skin, state),
              smoothActivity (skin, meterSource)
        {
            setInterceptsMouseClicks (false, true);

            cremeKnob.setGlowFollowsValue (true);
            cremeKnob.setComponentID ("creme");
            mixKnob.setComponentID ("mix");
            outputKnob.setComponentID ("output");
            range.setComponentID ("range");
            balance.setComponentID ("balance");
            smoothSwitch.setComponentID ("smooth");
            smoothActivity.setComponentID ("smooth-activity");

            cremeKnob.setTitle (juce::String::fromUTF8 ("Cr\xc3\xa8me"));
            cremeKnob.setHelpText ("How much of the smoothed top is blended in.");
            mixKnob.setTitle ("Mix");
            mixKnob.setHelpText ("Balance between the dry and the enhanced signal.");
            outputKnob.setTitle ("Output");
            outputKnob.setHelpText ("Output level trim.");

            addAndMakeVisible (cremeKnob);
            addAndMakeVisible (range);
            addAndMakeVisible (balance);
            addAndMakeVisible (mixKnob);
            addAndMakeVisible (smoothSwitch);
            addChildComponent (smoothActivity);     // shown while Smooth is on
            addAndMakeVisible (outputKnob);

            // Tab goes down the window, then along the bottom row from left to right.
            auto focusOrder = 0;

            for (auto* control : std::initializer_list<juce::Component*> { &cremeKnob, &range, &mixKnob, &smoothSwitch, &outputKnob })
                control->setExplicitFocusOrder (++focusOrder);

            cremeAttachment  = std::make_unique<SliderAttachment> (state, params::id::creme, cremeKnob);
            mixAttachment    = std::make_unique<SliderAttachment> (state, params::id::mix, mixKnob);
            outputAttachment = std::make_unique<SliderAttachment> (state, params::id::output, outputKnob);

            // The attachments installed the parameters' own text conversion and range; the
            // interface shows the same values in its own, more compact form.
            centreKnobOnZero (outputKnob);

            setValueText (cremeKnob, percentText);
            setValueText (mixKnob, percentText);
            setValueText (outputKnob, decibelText);

            cremeKnob.setGestureTarget (state.getParameter (params::id::creme), state.undoManager);
            mixKnob.setGestureTarget (state.getParameter (params::id::mix), state.undoManager);
            outputKnob.setGestureTarget (state.getParameter (params::id::output), state.undoManager);

            cremeKnob.setKeyboardStep (1.0);     // per cent
            mixKnob.setKeyboardStep (1.0);
            outputKnob.setKeyboardStep (0.5);    // decibels
        }

        void resized() override
        {
            const auto centreX = getWidth() / 2;
            const auto offsetY = -getY();   // the layout is given in window coordinates

            cremeKnob.setRingCentre ({ centreX, layout::mainKnobCentreY + offsetY });

            range.setBounds (layout::padX, layout::rangeTop + offsetY,
                             getWidth() - 2 * layout::padX, ui::RangeSlider::preferredHeight);
            balance.setBounds (layout::padX, layout::balanceTop + offsetY,
                               getWidth() - 2 * layout::padX, ui::BalanceMeter::preferredHeight);

            mixKnob.setRingCentre ({ centreX - layout::smallKnobSpacing / 2, layout::smallKnobCentreY + offsetY });
            outputKnob.setRingCentre ({ centreX + layout::smallKnobSpacing / 2, layout::smallKnobCentreY + offsetY });

            // Halfway between the two, on the line through their centres, with its caption in line with theirs.
            smoothSwitch.setSwitchCentre ({ centreX, layout::smallKnobCentreY + offsetY },
                                          mixKnob.getY() + juce::roundToInt (mixKnob.getCaptionCentreY()));

            // Its activity lights under its caption, where the knobs beside it show their values.
            smoothActivity.setCentrePosition ({ centreX, mixKnob.getY() + mixKnob.getValueBoxBounds().getCentreY() });
        }

        ui::KnobSlider cremeKnob, mixKnob, outputKnob;
        ui::RangeSlider range;
        ui::BalanceMeter balance;
        ui::SmoothSwitch smoothSwitch;
        ui::SmoothActivity smoothActivity;

    private:
        using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;

        // Declared after the sliders, so destroyed before them.
        std::unique_ptr<SliderAttachment> cremeAttachment, mixAttachment, outputAttachment;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Controls)
    };

    //==============================================================================
    /** The whole interface at its design size. The editor scales it to fit the window. */
    class Content final : public juce::Component
    {
    public:
        Content (ui::Skin& skinToUse, juce::AudioProcessorValueTreeState& state, MeterSource* meterSource,
                 const std::shared_ptr<licensing::Activation>& activation, bool withUpdateNotice)
            : deltaButton (skinToUse, state),
              activeSwitch (skinToUse, state),
              helpButton (skinToUse),
              settingsButton (skinToUse),
              controls (skinToUse, state, meterSource),
              helpPanel (skinToUse),
              skin (skinToUse)
        {
            setOpaque (true);
            setSize (Editor::baseWidth, Editor::baseHeight);

            deltaButton.setComponentID ("delta");
            activeSwitch.setComponentID ("active");
            helpButton.setComponentID ("help");
            settingsButton.setComponentID ("settings");
            helpPanel.setComponentID ("help-panel");

            addAndMakeVisible (controls);

            // With an update check: the notice, under the controls' values, shown while there is
            // something to tell and nothing covers the controls.
            if (withUpdateNotice)
            {
                updateNotice = std::make_unique<ui::UpdateNotice> (skinToUse);
                updateNotice->setComponentID (Editor::updateNoticeId);
                addChildComponent (*updateNotice);
            }

            addChildComponent (helpPanel);      // over the controls, while it is open
            addAndMakeVisible (deltaButton);
            addAndMakeVisible (activeSwitch);
            addAndMakeVisible (helpButton);
            addAndMakeVisible (settingsButton);

            helpButton.onClick = [this] { setHelpOpen (! isHelpOpen()); };
            helpPanel.onClose = [this] { setHelpOpen (false); };

            // With an activation: the key panel while not activated, and the confirmation that
            // deactivates. Both cover the controls, like the how-to.
            if (activation != nullptr)
            {
                activationPanel = std::make_unique<ui::ActivationPanel> (skinToUse, activation);
                deactivatePanel = std::make_unique<ui::DeactivatePanel> (skinToUse, activation);
                activationPanel->setComponentID (Editor::activationPanelId);
                deactivatePanel->setComponentID (Editor::deactivatePanelId);
                deactivatePanel->onClose = [this] { setDeactivateOpen (false); };

                addChildComponent (*activationPanel);
                addChildComponent (*deactivatePanel);

                // Under the header's buttons in the order of the children, as the how-to is.
                for (auto* button : std::initializer_list<juce::Component*> { &deltaButton, &activeSwitch, &helpButton, &settingsButton })
                    button->toFront (false);
            }

            menuLayer.setInterceptsMouseClicks (false, true);
            addAndMakeVisible (menuLayer);

            // Tooltips are shown inside the window, scaled with it, over everything else.
            tooltipWindow = std::make_unique<Tooltips> (this, tooltipDelay);
            tooltipWindow->setOpaque (false);                       // its panel has rounded corners and a shadow
            tooltipWindow->setInterceptsMouseClicks (false, false);

            // Bypassed, the controls dim but stay fully usable.
            const auto dimControls = [this] (float activeAmount)
            {
                controls.setAlpha (bypassedAlpha + (1.0f - bypassedAlpha) * activeAmount);
            };

            activeSwitch.onActiveAmountChanged = dimControls;
            dimControls (activeSwitch.getActiveAmount());
        }

        void paint (juce::Graphics& g) override
        {
            const auto& theme = skin.getTheme();

            skin.fillPanel (g, getLocalBounds());
            skin.drawPanelEdge (g, getLocalBounds());

            // Most repaints are a single control redrawing itself, well away from the header.
            if (g.getClipBounds().getY() < layout::controlsTop)
            {
                skin.drawHeaderRule (g, getLocalBounds(), layout::controlsTop - 2);
                skin.drawText (g, ui::TextRole::logo, theme.logoText,
                               static_cast<float> (layout::padX), static_cast<float> (layout::headerCentreY),
                               juce::Justification::left, theme.ink);

                // The company beside it, where the look prints it and there is room before the buttons.
                const auto bylineLeft = static_cast<float> (layout::padX) + skin.getTextWidth (ui::TextRole::logo, theme.logoText) + 10.0f;

                if (theme.byline.isNotEmpty()
                    && bylineLeft + skin.getTextWidth (ui::TextRole::menuHeader, theme.byline) + 8.0f <= static_cast<float> (deltaButton.getX()))
                    skin.drawText (g, ui::TextRole::menuHeader, theme.byline, bylineLeft,
                                   static_cast<float> (layout::headerCentreY) + (skin.getType (ui::TextRole::logo).capHeight
                                                                                    - skin.getType (ui::TextRole::menuHeader).capHeight) * 0.5f,
                                   juce::Justification::left, theme.soft.withAlpha (0.7f));
            }
        }

        void resized() override
        {
            controls.setBounds (0, layout::controlsTop, getWidth(), getHeight() - layout::controlsTop);
            helpPanel.setBounds (controls.getBounds());

            for (auto* panel : std::initializer_list<juce::Component*> { activationPanel.get(), deactivatePanel.get() })
                if (panel != nullptr)
                    panel->setBounds (controls.getBounds());

            layOutUpdateNotice();

            const auto buttonSize = layout::settingsButtonSize;
            const auto gearRight = getWidth() - layout::padX + 6;   // the icon is smaller than the button around it

            settingsButton.setBounds (gearRight - buttonSize, layout::headerCentreY - buttonSize / 2, buttonSize, buttonSize);
            helpButton.setBounds (settingsButton.getBounds().translated (-buttonSize, 0));

            const auto switchWidth = activeSwitch.getIdealWidth();
            activeSwitch.setBounds (helpButton.getX() - 2 - switchWidth, layout::headerCentreY - buttonSize / 2,
                                    switchWidth, buttonSize);

            deltaButton.setBounds (activeSwitch.getX() - layout::deltaGap - buttonSize, layout::headerCentreY - buttonSize / 2,
                                   buttonSize, buttonSize);
        }

        /** Gets the layer ready for the settings menu and returns where to open it: an empty
            area at a point, in screen coordinates. JUCE puts the right-hand edge of the menu's
            window and the top of its first item at such a point, so that at every window size
            the panel's right-hand edge lines up with the settings button's icon and the panel's
            margin.
        */
        juce::Rectangle<int> prepareMenuLayer()
        {
            // JUCE keeps a menu inside its parent, shadow margin included, with a clearance of
            // its own: the menu's border (margin + padding) in screen pixels, plus 6. The layer
            // overhangs the panel by just enough for the margin to hang over the right-hand edge
            // (where it is clipped away) when the panel is in its place.
            const auto border = ui::metrics::menuMargin + ui::metrics::menuPadding;
            const auto clearance = getLocalArea (nullptr, juce::Rectangle<int> (border, border)).getWidth();

            menuLayer.setBounds (getLocalBounds().expanded (ui::metrics::menuMargin + 6 - layout::padX + clearance));

            const juce::Point<int> corner (getWidth() - layout::padX + ui::metrics::menuMargin,
                                           settingsButton.getBottom() + layout::menuDrop + ui::metrics::menuPadding);
            const auto wanted = corner - menuLayer.getPosition();   // in the layer

            // JUCE takes the point in whole screen pixels and turns it back into the layer's own,
            // rounding at every scaled component on the way. Nudge it until it comes back as the
            // wanted one. (Below 100 % a screen pixel is larger than one of the layer's, so it
            // can still end up one out.)
            auto target = juce::Rectangle<int>().withPosition (localPointToGlobal (corner));

            for (int i = 0; i < 16; ++i)
            {
                const auto offset = wanted - menuLayer.getLocalArea (nullptr, target).getPosition();

                if (offset.isOrigin())
                    break;

                target.translate (juce::jlimit (-1, 1, offset.x), juce::jlimit (-1, 1, offset.y));
            }

            return target;
        }

        /** Call after the skin's theme has changed: the type, and so the layout, may differ. */
        void themeChanged()
        {
            resized();
            helpPanel.themeChanged();

            if (activationPanel != nullptr)
                activationPanel->themeChanged();

            if (deactivatePanel != nullptr)
                deactivatePanel->themeChanged();

            if (updateNotice != nullptr)
                updateNotice->themeChanged();

            layOutUpdateNotice();
            repaint();
        }

        //==============================================================================
        /** Shows the update notice for this release, or takes it away (nullopt). */
        void setUpdateNotice (const std::optional<update::UpdateChecker::Notice>& notice)
        {
            if (updateNotice == nullptr)
                return;

            noticeWanted = notice.has_value();

            if (notice.has_value())
                updateNotice->setNotice (notice->product, notice->version, notice->message, notice->link.isNotEmpty());

            layOutUpdateNotice();
            updateNoticeVisibility();
        }

        /** As wide as it needs to be, up to a limit, and centred, between the small knobs' values
            and the foot of the window, where there is nothing else.
        */
        void layOutUpdateNotice()
        {
            if (updateNotice == nullptr)
                return;

            const auto width = juce::jmin (updateNotice->getIdealWidth(), layout::noticeMaxWidth);
            updateNotice->setBounds ((getWidth() - width) / 2, layout::noticeTop, width, ui::UpdateNotice::preferredHeight);
        }

        /** The notice goes under whatever covers the controls (the how-to, the key panel, the
            deactivation's confirmation), out of reach of the keyboard and a screen reader as well.
        */
        void updateNoticeVisibility()
        {
            if (updateNotice == nullptr)
                return;

            const auto show = noticeWanted && ! (isHelpOpen() || isLocked() || isDeactivateOpen());

            if (! show && updateNotice->hasKeyboardFocus (true))
                settingsButton.grabKeyboardFocus();

            updateNotice->setVisible (show);
        }

        //==============================================================================
        bool isHelpOpen() const noexcept            { return helpPanel.isVisible(); }

        /** Shows the how-to over the controls, or takes it away again. */
        void setHelpOpen (bool shouldBeOpen)
        {
            // Nothing opens over the key panel.
            if (shouldBeOpen == isHelpOpen() || (shouldBeOpen && isLocked()))
                return;

            // The how-to and the deactivation's confirmation take turns (the confirmation stays
            // while its request is out).
            if (shouldBeOpen && isDeactivateOpen())
            {
                deactivatePanel->cancel();

                if (isDeactivateOpen())
                    return;
            }

            // Focus that is inside the how-to goes back to the button that opens it.
            if (! shouldBeOpen && helpPanel.hasKeyboardFocus (true))
                helpButton.grabKeyboardFocus();

            helpPanel.setVisible (shouldBeOpen);
            helpButton.setToggleState (shouldBeOpen, juce::dontSendNotification);
            updateControlsEnablement();
        }

        //==============================================================================
        /** True while the key panel is up: the plug-in is waiting to be activated. */
        bool isLocked() const noexcept              { return activationPanel != nullptr && activationPanel->isVisible(); }
        bool isDeactivateOpen() const noexcept      { return deactivatePanel != nullptr && deactivatePanel->isVisible(); }

        /** Shows the key panel over the controls, or takes it away once activated. While it is up
            the header keeps only the settings button: nothing else does anything until then.
        */
        void setLocked (bool locked)
        {
            if (activationPanel == nullptr)
                return;

            if (locked)
            {
                setHelpOpen (false);
                deactivatePanel->setVisible (false);
            }

            if (locked != isLocked())
            {
                if (! locked && activationPanel->hasKeyboardFocus (true))
                    activationPanel->giveAwayKeyboardFocus();

                activationPanel->setVisible (locked);
            }

            for (auto* c : std::initializer_list<juce::Component*> { &deltaButton, &activeSwitch, &helpButton })
                c->setVisible (! locked);

            updateControlsEnablement();
        }

        /** Shows "Deactivate this computer" over the controls, or takes it away again. */
        void setDeactivateOpen (bool shouldBeOpen)
        {
            if (deactivatePanel == nullptr || shouldBeOpen == isDeactivateOpen() || (shouldBeOpen && isLocked()))
                return;

            if (shouldBeOpen)
            {
                setHelpOpen (false);
                deactivatePanel->reset();
            }
            else if (deactivatePanel->hasKeyboardFocus (true))
            {
                settingsButton.grabKeyboardFocus();
            }

            deactivatePanel->setVisible (shouldBeOpen);
            updateControlsEnablement();
        }

        /** Whatever covers the controls takes every click that would land on them. This keeps
            the keyboard off them as well.
        */
        void updateControlsEnablement()
        {
            controls.setEnabled (! (isHelpOpen() || isLocked() || isDeactivateOpen()));
            updateNoticeVisibility();
        }

        /** Keys come up to here from whichever control has the focus, if it had no use for them. */
        bool keyPressed (const juce::KeyPress& key) override
        {
            const auto mods = key.getModifiers();

            // Anything with Ctrl, Cmd or Alt is left for the host.
            if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown())
                return false;

            if (isDeactivateOpen() && key.isKeyCode (juce::KeyPress::escapeKey))
            {
                deactivatePanel->cancel();
                return true;
            }

            if (! isHelpOpen())
                return false;

            if (key.isKeyCode (juce::KeyPress::escapeKey))
            {
                setHelpOpen (false);
                return true;
            }

            return helpPanel.scrollWithKey (key);
        }

        ui::DeltaButton deltaButton;
        ui::ActiveSwitch activeSwitch;
        ui::HelpButton helpButton;
        ui::SettingsButton settingsButton;
        Controls controls;
        ui::HelpPanel helpPanel;        // the how-to: covers the controls while it is open
        std::unique_ptr<ui::ActivationPanel> activationPanel;     // with an activation only
        std::unique_ptr<ui::DeactivatePanel> deactivatePanel;
        std::unique_ptr<ui::UpdateNotice> updateNotice;           // with an update check only
        juce::Component menuLayer;      // the settings menu is shown in here, above everything else

    private:
        bool noticeWanted = false;      // there is an update to tell of

        ui::Skin& skin;
        std::unique_ptr<Tooltips> tooltipWindow;                // declared last, so gone first

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Content)
    };
}

//==============================================================================
struct Editor::Impl final : private ui::Preferences::Listener,
                            private licensing::Activation::Listener,
                            private update::UpdateChecker::Listener,
                            private juce::MouseListener
{
    Impl (Editor& owner, juce::AudioProcessorValueTreeState& state, std::shared_ptr<licensing::Activation> activationToUse,
          std::shared_ptr<update::UpdateChecker> updateCheckerToUse)
        : editor (owner),
          activation (std::move (activationToUse)),
          updateChecker (std::move (updateCheckerToUse)),
          lookAndFeel (std::make_shared<ui::CremeLookAndFeel>()),
          content (lookAndFeel->getSkin(), state, dynamic_cast<MeterSource*> (&owner.processor),   // there may be no meter
                   activation, updateChecker != nullptr)
    {
        theme = preferences->getTheme();
        lookAndFeel->setTheme (theme);

        // Setting the look-and-feel after the content has been added tells every child
        // about it, which is when the sliders create their value boxes.
        editor.addAndMakeVisible (content);
        editor.setLookAndFeel (lookAndFeel.get());
        content.themeChanged();

        content.settingsButton.onClick = [this] { showSettingsMenu(); };

        // While Smooth is on the window wears the look's second accent. It comes and goes
        // with the switch's thumb, and is there from the start if Smooth already is.
        content.controls.smoothSwitch.onSmoothAmountChanged = [this] (float amount) { setSmoothAmount (amount); };
        setSmoothAmount (content.controls.smoothSwitch.getSmoothAmount());

        preferences->addListener (this);

        if (activation != nullptr)
        {
            // Opening a window reads the licence again: another host may have activated or
            // deactivated this computer since.
            activation->refresh();
            activation->addListener (this);
            content.setLocked (! activation->isActivated());
        }

        if (updateChecker != nullptr)
        {
            content.updateNotice->onDownload = [this] { updateChecker->openLink(); };
            content.updateNotice->onDismiss = [this] { updateChecker->dismiss(); };

            // Reads the settings again (another window or process may have checked, or dismissed
            // the notice), and asks the store a little later if a check is due.
            updateChecker->addEditor (this);
            content.setUpdateNotice (updateChecker->getNotice());
        }
    }

    ~Impl() override
    {
        preferences->removeListener (this);

        if (activation != nullptr)
            activation->removeListener (this);

        if (updateChecker != nullptr)
            updateChecker->removeEditor (this);

        if (resizeCorner != nullptr)
            resizeCorner->removeMouseListener (this);

        // A menu that is still open belongs to this window: close it now. It is deleted a
        // little later by the message loop, and keeps the look-and-feel alive until then.
        if (content.menuLayer.getNumChildComponents() > 0)
            juce::PopupMenu::dismissAllActiveMenus();

        // Detach the interface before letting go of the look-and-feel, so that nothing in it
        // is asked to restyle itself on the way out.
        editor.removeChildComponent (&content);
        editor.setLookAndFeel (nullptr);
    }

    //==============================================================================
    float getInitialScale() const               { return preferences->getWindowScale(); }

    void setTheme (ThemeId newTheme)
    {
        if (newTheme == theme)
            return;

        theme = newTheme;
        lookAndFeel->setTheme (theme);
        content.themeChanged();
        editor.sendLookAndFeelChange();   // the sliders rebuild their value boxes in the new type
        editor.repaint();
    }

    void setSmoothAmount (float amount)
    {
        lookAndFeel->setSmoothAmount (amount);
        content.controls.smoothActivity.setSmoothAmount (amount);
        content.repaint();
    }

    void setWindowScale (float scale)
    {
        editor.setSize (juce::roundToInt (static_cast<float> (baseWidth) * scale),
                        juce::roundToInt (static_cast<float> (baseHeight) * scale));
    }

    /** Scales the interface to fill the window. If a host forces a different aspect
        ratio the interface is centred and the rest is filled with the panel colour.
    */
    void updateLayout()
    {
        const auto width = static_cast<float> (editor.getWidth());
        const auto height = static_cast<float> (editor.getHeight());

        currentScale = juce::jmax (0.1f, juce::jmin (width / static_cast<float> (baseWidth),
                                                     height / static_cast<float> (baseHeight)));

        const auto offsetX = std::round ((width - static_cast<float> (baseWidth) * currentScale) * 0.5f);
        const auto offsetY = std::round ((height - static_cast<float> (baseHeight) * currentScale) * 0.5f);

        content.setTransform ({});
        content.setBounds (0, 0, baseWidth, baseHeight);
        content.setTransform (juce::AffineTransform::scale (currentScale).translated (offsetX, offsetY));
    }

    bool contentFillsWindow() const
    {
        return std::abs (static_cast<float> (baseWidth) * currentScale - static_cast<float> (editor.getWidth())) < 0.75f
            && std::abs (static_cast<float> (baseHeight) * currentScale - static_cast<float> (editor.getHeight())) < 0.75f;
    }

    /** Watches the corner resizer, so that a size chosen by dragging is remembered. */
    void watchResizeCorner()
    {
        for (auto* child : editor.getChildren())
        {
            if (auto* corner = dynamic_cast<juce::ResizableCornerComponent*> (child))
            {
                resizeCorner = corner;
                corner->addMouseListener (this, false);
                break;
            }
        }
    }

    //==============================================================================
    juce::PopupMenu makeSettingsMenu()
    {
        juce::PopupMenu menu;
        menu.setLookAndFeel (lookAndFeel.get());

        menu.addSectionHeader ("WINDOW SIZE");

        for (size_t i = 0; i < std::size (windowScales); ++i)
            menu.addItem (scaleMenuIdBase + static_cast<int> (i),
                          juce::String (juce::roundToInt (windowScales[i] * 100.0f)) + "%",
                          true, std::abs (currentScale - windowScales[i]) < 0.004f);

        if (activation != nullptr && activation->isActivated())
        {
            menu.addSeparator();
            menu.addSectionHeader ("LICENCE");
            menu.addItem (deactivateMenuId, juce::String::fromUTF8 ("Deactivate this computer\xe2\x80\xa6"),
                          ! activation->isBusy(), false);
        }

        if (updateChecker != nullptr)
        {
            menu.addSeparator();
            menu.addSectionHeader ("UPDATES");
            menu.addItem (checkForUpdatesMenuId, "Check for updates", true, updateChecker->isEnabled());
        }

        menu.addSeparator();
        menu.addItem (aboutMenuId, juce::String::fromUTF8 ("Cr\xc3\xa8me ") + CREME_VERSION_STRING, false, false);

        return menu;
    }

    void showSettingsMenu()
    {
        auto menu = makeSettingsMenu();

        // Shown inside the editor, never as a separate desktop window and never modally.
        // The callback owns a reference to the look-and-feel: the menu may outlive the editor by a moment.
        menu.showMenuAsync (juce::PopupMenu::Options()
                                .withTargetComponent (content.settingsButton)
                                .withTargetScreenArea (content.prepareMenuLayer())
                                .withParentComponent (&content.menuLayer)
                                .withDeletionCheck (content),
                            [safeEditor = juce::Component::SafePointer<Editor> (&editor), keepAlive = lookAndFeel] (int result)
                            {
                                juce::ignoreUnused (keepAlive);

                                if (auto* e = safeEditor.getComponent())
                                    if (e->impl != nullptr)
                                        e->impl->menuFinished (result);
                            });
    }

    void menuFinished (int result)
    {
        if (result >= scaleMenuIdBase && result < scaleMenuIdBase + static_cast<int> (std::size (windowScales)))
        {
            preferences->setWindowScale (windowScales[result - scaleMenuIdBase], true);
        }
        else if (result == deactivateMenuId)
        {
            content.setDeactivateOpen (true);
        }
        else if (result == checkForUpdatesMenuId && updateChecker != nullptr)
        {
            updateChecker->setEnabled (! updateChecker->isEnabled());
        }
    }

    //==============================================================================
    void activationChanged (bool isActivated) override
    {
        content.setLocked (! isActivated);
    }

    void updateNoticeChanged() override
    {
        content.setUpdateNotice (updateChecker->getNotice());
    }

    /** The key field takes the keyboard when the window comes up locked. */
    void focusKeyFieldSoon()
    {
        if (content.activationPanel == nullptr)
            return;

        juce::MessageManager::callAsync ([safeEditor = juce::Component::SafePointer<Editor> (&editor)]
        {
            if (auto* e = safeEditor.getComponent())
                if (e->impl != nullptr && e->impl->content.isLocked())
                    e->impl->content.activationPanel->focusKeyField();
        });
    }

    //==============================================================================
    void themePreferenceChanged (ThemeId newTheme) override         { setTheme (newTheme); }
    void windowScalePreferenceChanged (float scale) override        { setWindowScale (scale); }

    void mouseUp (const juce::MouseEvent&) override
    {
        // The corner resizer was released: remember the size for new windows, without
        // pulling the other open windows along.
        preferences->setWindowScale (currentScale, false);
    }

    //==============================================================================
    Editor& editor;
    juce::SharedResourcePointer<ui::Preferences> preferences;
    std::shared_ptr<licensing::Activation> activation;          // nullptr when none is needed
    std::shared_ptr<update::UpdateChecker> updateChecker;       // nullptr: no update check
    std::shared_ptr<ui::CremeLookAndFeel> lookAndFeel;
    Content content;
    juce::Component::SafePointer<juce::Component> resizeCorner;

    ThemeId theme = defaultTheme;
    float currentScale = 1.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Impl)
};

//==============================================================================
Editor::Editor (juce::AudioProcessor& p, juce::AudioProcessorValueTreeState& state,
                std::shared_ptr<licensing::Activation> activation,
                std::shared_ptr<update::UpdateChecker> updateChecker)
    : AudioProcessorEditor (p)
{
    JUCE_ASSERT_MESSAGE_THREAD

    impl = std::make_unique<Impl> (*this, state, std::move (activation), std::move (updateChecker));

    setOpaque (true);

    const auto limit = [] (int base, float scale) { return juce::roundToInt (static_cast<float> (base) * scale); };

    setResizable (true, true);
    setResizeLimits (limit (baseWidth, ui::Preferences::minWindowScale), limit (baseHeight, ui::Preferences::minWindowScale),
                     limit (baseWidth, ui::Preferences::maxWindowScale), limit (baseHeight, ui::Preferences::maxWindowScale));

    if (auto* limits = getConstrainer())
        limits->setFixedAspectRatio (static_cast<double> (baseWidth) / static_cast<double> (baseHeight));

    impl->watchResizeCorner();
    impl->setWindowScale (impl->getInitialScale());
    impl->updateLayout();
}

Editor::~Editor()
{
    impl.reset();
}

void Editor::applyTheme (ThemeId theme)
{
    impl->setTheme (theme);
}

ThemeId Editor::getTheme() const noexcept
{
    return impl->theme;
}

juce::PopupMenu Editor::createSettingsMenu()
{
    return impl->makeSettingsMenu();
}

void Editor::chooseSettingsMenuItem (int itemId)
{
    impl->menuFinished (itemId);
}

void Editor::paint (juce::Graphics& g)
{
    // The interface covers the window; this only shows if a host imposes another aspect ratio.
    if (impl == nullptr || ! impl->contentFillsWindow())
        g.fillAll (impl != nullptr ? impl->lookAndFeel->getSkin().getTheme().panelBottom : juce::Colours::black);
}

void Editor::resized()
{
    if (impl != nullptr)
        impl->updateLayout();
}

void Editor::parentHierarchyChanged()
{
    // On screen now, perhaps: if the key panel is up, its field takes the keyboard.
    if (impl != nullptr && isShowing())
        impl->focusKeyFieldSoon();
}

void Editor::visibilityChanged()
{
    if (impl != nullptr && isShowing())
        impl->focusKeyFieldSoon();
}

} // namespace creme
