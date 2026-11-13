#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>

namespace creme
{
    struct Metering;
    class MeterSource;
}

namespace creme::ui
{

/** The base of a read-out that follows the meter (creme::MeterSource): the balance meter
    and Smooth's activity lights.

    It asks the meter for readings only while it is on screen and usable: visible, inside
    visible parents, in a window, and enabled (the controls are disabled while the how-to
    covers them). Only then does a timer poll the meter, about 30 times a second. Every call
    to MeterSource::setMeteringWanted (true) is matched by one with false, at the latest
    when the read-out is destroyed.

    A read-out takes no keyboard focus.
*/
class MeterView : public juce::Component,
                  private juce::Timer
{
public:
    ~MeterView() override;

    /** Whether it is asking the meter for readings now. */
    bool isFollowingMeter() const noexcept      { return following; }

    void parentHierarchyChanged() override;
    void visibilityChanged() override;
    void enablementChanged() override;

protected:
    /** The meter may be null; the read-out then never gets a reading. */
    explicit MeterView (MeterSource*);

    /** Called about 30 times a second while it follows the meter, with the latest reading
        and the seconds since the last call (at most a tenth of a second).
    */
    virtual void meterUpdated (const Metering&, float seconds) = 0;

    /** Called when it starts or stops following the meter. Forget every reading; the first
        one after starting again is best shown at once.
    */
    virtual void meterRestarted() = 0;

    static constexpr int framesPerSecond = 30;

private:
    class AncestorWatcher;

    bool isOnScreen() const;
    void updateFollowing();
    void timerCallback() override;

    MeterSource* const source;
    std::unique_ptr<AncestorWatcher> watcher;
    bool following = false;
    double lastTick = 0.0;          // millisecond counter at the last frame

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MeterView)
};

} // namespace creme::ui
