#pragma once

// What the interface can show about the sound. Plain C++: no JUCE, so that the engine, the
// processor and the editor can all include it.

namespace creme
{

/** What the interface shows about the sound. */
struct Metering
{
    float airVersusPinkDb = 0.0f;   // the lifted range against a pink-noise balance, in dB: 0 = on the curve,
                                    // negative = darker than pink, positive = brighter
    float smoothHeldBackDb = 0.0f;  // how much Smooth is holding the added air back right now, in dB:
                                    // 0 = not at all (or Smooth off), larger = more held back
    bool  active = false;           // false while there is nothing to measure (silence, bypass, measuring off)
};

/** Implemented by the processor; the editor finds it with dynamic_cast on the AudioProcessor. */
class MeterSource
{
public:
    virtual ~MeterSource() = default;
    virtual Metering getMetering() const noexcept = 0;        // any thread, never blocks
    virtual void setMeteringWanted (bool wanted) noexcept = 0; // message thread: true while an editor shows the meter
};

} // namespace creme
