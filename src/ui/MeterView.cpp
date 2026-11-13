#include "MeterView.h"

#include "Metering.h"

namespace creme::ui
{

//==============================================================================
/** Tells the read-out when one of the components it sits in is shown or hidden. (Its own
    visibility, and changes to where it sits, it hears about itself.)
*/
class MeterView::AncestorWatcher final : private juce::ComponentListener
{
public:
    explicit AncestorWatcher (MeterView& ownerToUse) : owner (ownerToUse)     { watch(); }
    ~AncestorWatcher() override                                             { unwatch(); }

    /** Call when the read-out has moved to another place in the hierarchy. */
    void rewatch()
    {
        unwatch();
        watch();
    }

private:
    void watch()
    {
        for (auto* c = owner.getParentComponent(); c != nullptr; c = c->getParentComponent())
        {
            c->addComponentListener (this);
            watched.add (c);
        }
    }

    void unwatch()
    {
        for (auto* c : watched)
            c->removeComponentListener (this);

        watched.clear();
    }

    void componentVisibilityChanged (juce::Component&) override      { owner.updateFollowing(); }
    void componentBeingDeleted (juce::Component& c) override          { watched.removeAllInstancesOf (&c); }

    MeterView& owner;
    juce::Array<juce::Component*> watched;

    JUCE_DECLARE_NON_COPYABLE (AncestorWatcher)
};

//==============================================================================
MeterView::MeterView (MeterSource* meterSource)
    : source (meterSource)
{
    setWantsKeyboardFocus (false);
    setMouseClickGrabsKeyboardFocus (false);

    watcher = std::make_unique<AncestorWatcher> (*this);
}

MeterView::~MeterView()
{
    watcher.reset();
    stopTimer();

    if (following && source != nullptr)
        source->setMeteringWanted (false);
}

bool MeterView::isOnScreen() const
{
    // As isShowing(), except that a minimised window still counts: no component is told
    // when one comes back.
    for (auto* c = static_cast<const juce::Component*> (this); c != nullptr; c = c->getParentComponent())
        if (! c->isVisible())
            return false;

    return getPeer() != nullptr;
}

void MeterView::parentHierarchyChanged()
{
    if (watcher != nullptr)
        watcher->rewatch();

    updateFollowing();
}

void MeterView::visibilityChanged()     { updateFollowing(); }
void MeterView::enablementChanged()     { updateFollowing(); }

void MeterView::updateFollowing()
{
    // Disabled, the controls are under the how-to, where nobody sees the read-out.
    const auto wanted = source != nullptr && isOnScreen() && isEnabled();

    if (wanted == following)
        return;

    following = wanted;
    source->setMeteringWanted (wanted);

    // Nothing is kept from before: back on screen, the first reading is shown at once.
    meterRestarted();

    if (wanted)
    {
        lastTick = juce::Time::getMillisecondCounterHiRes();
        startTimerHz (framesPerSecond);
    }
    else
    {
        stopTimer();
    }
}

void MeterView::timerCallback()
{
    // A window taken off the desktop tells nobody inside it.
    if (source == nullptr || ! isOnScreen() || ! isEnabled())
    {
        updateFollowing();
        return;
    }

    const auto now = juce::Time::getMillisecondCounterHiRes();
    const auto seconds = static_cast<float> (juce::jlimit (0.0, 0.1, (now - lastTick) * 0.001));
    lastTick = now;

    meterUpdated (source->getMetering(), seconds);
}

} // namespace creme::ui
