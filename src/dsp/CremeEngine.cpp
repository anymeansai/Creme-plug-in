#include "CremeEngine.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// The signal path, everything in parallel with the untouched dry signal. It is the classic "parallel crushed
// top" (a copy of the track filtered to the top, crushed by a very fast limiter and blended in under the dry
// signal) done inside one instance, phase-safe, alias-free, with no pre-ringing and no latency:
//
//   air = S3 (S2 (S1 (x))) - x      the band: what a minimum-phase shelf (or band) adds to the input, from
//                                   three second-order sections, each computed in "delta" form (what the
//                                   section adds to its input), so air is exactly zero at Creme = 0 and is
//                                   never the difference of two nearly equal signals. dry + air is a clean
//                                   shelf: for a steady signal it never cancels the dry signal, as a
//                                   band-passed copy summed with the dry one does at its edges
//   q   = sheenGain * sheenAmountFor (creme) * sheen (x)
//   air = air + S3 (S2 (S1 (q))) - q
//                                   the sheen (see below): second harmonics of the octave below the range,
//                                   through a copy of the lift with its own state
//   air = shared * (air + sum (w[k] * held[k] (air) + wl[k] * low[k] (air)))
//                                   Smooth (see below): a product of one minimum-phase dip per band on what is
//                                   added, realised in parallel (a weight on each band's band-pass output and one
//                                   on its low-pass output), and one plain gain for what EVERY band of the range
//                                   wants withheld; with Smooth off, shared is 1 and the weights are 0
//   c   = makeup * crush            the crush (see below): one gain for every channel and every frequency (with Smooth
//                                   on, the lower of it and Smooth's limiter's, blended in with Smooth's depth)
//   air = air - (1 - c) HP (air)    ... put on what is added so that what it takes away is high-passed at
//                                   crushHighPassRatio x the low edge: under the range the lift adds a little
//                                   phase and next to no level, and taking part of that away would leave the
//                                   phase without the lift (the output a little under the input)
//   y   = (dry * x + mix * air) * outputGain
//                                   dry is 1, or 0 in Delta mode, where only what is added is heard (the
//                                   crushed band alone, like soloing the parallel bus); it is smoothed like
//                                   the mix and the output gain
//   out = raised-cosine crossfade between y and x when bypass changes, also in Delta mode
//
// The plateau lift follows the knob's law (liftDbFor): 11 dB per unit of the knob up to 20 %, as it always was, then
// 13 dB per unit more, eased in over 5 % of the knob, less 4.8 (u - 0.2)^2: 8.64 dB at 50 %, 18 dB at 100 %.
//
// S1 is a Butterworth high shelf at the low edge. S2 and S3 together are a Butterworth band
// shelf between the two edges. The lift moves from S1 to S2/S3 as the high edge comes down
// from 20 kHz to 18 kHz, so "open top" turns into "closed band" without a step.
//
// Every section is fitted to its analog prototype up to 0.9 x Nyquist, so the curve is the
// same at every sample rate without oversampling, and is realised as a trapezoidal
// state-variable filter, which stays well behaved while its coefficients move.
//
// The crush: the parallel bus's limiter. It listens to the band (air before the sheen, over what a pink balance of
// unit level leaves in what the lift adds, so that a move of the knob or of the range is not heard as a change of
// the music: on a pink balance it changes nothing) and acts on everything that is added. All the channels share
// it. reference/creme_reference.py (CRUSH_*) is the same stage. Every sample:
//
//   p        the band's power: the square of its analytic signal (a 90-degree pair of all-pass chains, 300 Hz
//            to 20 kHz), the mean over the channels. It is a smooth envelope with no ripple at twice the
//            frequency, so working it out at the sample rate folds nothing back
//   quick    p through two one-poles of half of crushAverageBand periods of the range's equivalent bandwidth
//            for a pink spectrum, (ln (top / low))^2 / (1 / low - 1 / top) (0.35 ms in all for 4 to 16 kHz: a
//            narrow band needs longer to show its level, and rings that long anyway); then up in crushAttack and
//            down in crushRelease
//   steady   p through two one-poles of crushSteadyTime;  long: steady through one of crushLongTime
//   recent   follows steady down in crushFall; up in crushRiseLoud while steady is at or over long, in
//            crushRiseQuiet while it is crushQuiet of long or less (a smooth step between). The onset of a loud
//            event (a hit, a hard "s") stays over it for a while; a quiet one (a breath, a tail, the room) does
//            not. After a reset, and when the knob comes up from 0, it follows the quick average up at once for
//            crushAcquireTime: a start, not a hit. While the range moves (and for crushAcquireTime after), it rises in
//            crushRiseQuiet whatever the long-term level: the band has changed, not the music, and a hit during the
//            move is still crushed (a range move changes the band of a track that is not pink-balanced). A move of
//            the knob alone changes next to nothing the crush hears, so the crush works on while the knob moves or
//            is automated
//   gain     quick over recent, less crushThresholdDb, through a crushKneeDb soft knee, all of it taken off (at
//            most crushMostDb) up to crushGiveFrom on the knob, and from there on less of it (crushDepthFor: 15 %
//            less at 100 %, so that the top of the knob gives part of the lift back to the spikes): a limiter whose
//            threshold sits crushThresholdDb over the band's recent level, so the playback level makes no
//            difference, and a steady tone (its analytic envelope is flat) is never touched. Then two one-poles of
//            crushGainTime: the gain moves no faster than about 2 kHz, so what it does to the band lands next to the
//            band
//   Smooth's limiter, while Smooth is (at all) on: a quick level of its own (the same average, up as quickly,
//            down in crushSmoothRelease, three times as fast), over the same threshold, crushSmoothRatio times what
//            is over taken off and all of it at every position of the knob, never less than the crush takes; its own
//            two one-poles of crushGainTime; the lower of the two gains, blended in with Smooth's depth and its
//            guard near silence (so it never gives more than the crush alone). While Smooth is off it shadows the
//            crush's levels and gain, and Smooth leaves no trace
//   makeup   crushMakeupDb: what steady pink noise loses on its own peaks, given back, so that a pink balance
//            gets the knob's nominal curve
//
// Every path in it is smooth (no instant attack, nothing that steps at the control rate), so nothing that is not
// a harmonic of the music appears in the gain, and nothing folds back: no oversampling is needed. A steady sound
// gets the knob's curve; a transient gets its lift in its body and its tail instead of on its spike. There is no
// look-ahead: the attack is a fraction of a millisecond for a hit well over the recent level.
//
// The bank. Twelve band-pass filters on the added signal, a third of an octave apart: ten from
// 2 kHz to 16 kHz, and a listener at each end (1.6 kHz and 19.8 kHz). Each is one trapezoidal
// state-variable filter with two outputs:
//
//   held    k * bandpass: unity gain and zero phase on the band's centre at every sample
//           rate, so 1 - w * held is the classic minimum-phase cut, exact on the centre
//   heard   beta * bandpass + alpha * highpass, fitted so that its magnitude follows the
//           analog band-pass, skirts included: the detector hears the same spectrum at
//           every sample rate (as nearly as one second-order filter can, close to Nyquist)
//
// Once per control period the mean square of every band's "heard" output (the mean over the
// channels, so the stage is channel-linked) is divided by what the lift as it stands would
// do to a pink spectrum in that band. That gives band levels of the INPUT, whatever the
// amount and the range are doing (the bank hears what is added before the crush). The body of
// the input is a wide band-pass around 800 Hz on x, followed up at once and down slowly. A small
// floor (levelFloor) is added to every level before it is compared with another, so that
// silence and what is next to it read as 0 dB.
//
// Every band also has a quick level (two poles, 6 x 3 / f seconds, within 1-20 ms) and its own
// usual level (a one-second average of the quick level in dB, quicker once the quick level has
// stayed ownLowDb over it for ownSnapTime; it follows the band up at once for ownAcquireTime after
// silence or after the band was outside the lift).
//
// Smooth. A dynamic equaliser on what is added: band by band and moment by moment, the lift is held back only
// where, and only while, that band would go past the pink balance; a band under it keeps all of its lift whatever
// its neighbours do. Once per control period, from the bank's levels (referred to the input), every band k from
// 2 kHz up to the top listener (which withholds too: an open top lifts everything above the bank) gets a part
// W[k] of its lift to withhold, the largest of these:
//
//   ceiling    the band against the balance: the body over 300 ms (as the meter has it), or over 1.5 s when
//              that is more. The band's level is the mean of its quick level since it last changed its level
//              (the quick level ceilingSnapDb away from that mean), over 300 ms at most: a steady band is read
//              steadily, and a burst, or the end of one, is a new level at once. It is sharpened (unmixAmount)
//              towards what the band's own third octave holds: the bands overlap, and a band next to a bump
//              reads some of the bump. What is added raises the band's power by 1 + 2 v g re(a) + v^2 g^2 |a|^2
//              when a fraction v of it is kept (a: what the lift adds, the mean over bandPoints frequencies
//              around the centre; g: the mix and what the crush leaves of the power added lately, so the ceiling
//              is on what is heard); v is the largest that leaves the band at most ceilingDb over the balance.
//              A level that is new (a moment) may go momentMarginDb further over it for momentShort, none of it
//              from momentLong on: a hit's spike is the crush's business. When the moment is over, what is left
//              of it is judged on its own (the mean restarts from the quick level if that is lower)
//   hiss       a hard "s" or a spitty transient: the band's level since it last changed over its own usual level
//              by more than a band an octave away is over its own (a drum hit lifts them all), not when far under
//              the balance (a breath; read on that level, not the quick one, which wanders on a steady noise)
//   ring       a resonance: the band (100 ms, as it sounds now) over the bands two places either side, and narrow:
//              those two stand no more than a little over the bands three places either side (a peak wider than
//              a band or two is a region, and the ceiling's business), and a peak of its own: what its third
//              octave holds by itself not under what either band next to it holds (half of a peak between two
//              bands counts; a band beside a peak, which reads some of it, does not)
//   presence   2 to 6.4 kHz standing out over the line from the octave below (or the body) to the octave above,
//              near the balance: that band's ceiling is presenceDropDb lower
//   voicing    always: what is added on the harsh region is held back by voicingLeastDb + (voicingMostDb -
//              voicingLeastDb) x the knob (dB of what is added), all of it on bands centred up to voicingFullHz, less
//              above, none from voicingEndHz, and only inside the range (knee (centre / low edge, voicingInsideLow,
//              voicingInsideHigh)): Smooth is a voicing you hear on every track, the air keeps its lift
//
// The ceiling is mirrored under the balance (ceilingMirror): a band that is under it may go as far over it as it was
// under, so a dark top keeps its air at the top of the knob, while on pink and brighter the ceiling is what it was.
//
// all fading in from levelFloor (nothing to judge near silence). W follows quickly up (1 ms) and down in 60 ms;
// kept[k] = 1 - depth W[k]. `shared`, one plain gain on everything added, is the largest kept[k] among the bands
// of the range (those the lift adds at least sharedFraction of its most to): what EVERY band wants withheld, and
// no more, so one band under the ceiling keeps it at 1; and, for the moment a hard "s" lasts, the part of it on
// bands whose own cut cannot take it (hissShared: below the range, where what is added is a quarter turn ahead of
// the dry signal), letting go in hissSharedRelease. Everything else is the bank's: a product of dips,
// prod (1 - cut[k] held[k]), each minimum phase and never over 1. The cuts are solved once per control period
// (solveCuts: one Gauss-Seidel sweep from the last period's): band by band, the cut that brings the band's output,
// with the other bands' cuts as they are, to what the plain gain kept[k] would give there; at most smoothMost,
// and never so deep that the output could fall below the dry signal next to the band (deepestCutFor: around the
// low edge of the range what is added is out of phase with the dry signal, and a deep dip would do that), or no
// more than dryFloorBeside (0.4 dB) under it beside a band held to the curve or inside the range. A band that is to
// keep everything gets a cut only if its neighbours' cuts would leave it more than the plain lift, and a small
// boost (a negative cut, at most boostMost) if they leave it less: never more than the plain lift.
// Each cut moves towards its solution in cutTime. The product is realised in parallel as its partial fractions
// (every band's poles are its own filter's): a weight on each band's held output and one on its low-pass
// output, interpolated per sample.
// Below the range what is added is small and a quarter turn ahead of the dry signal, and every dip lags below its
// centre: the dips turn it towards the dry signal's phase, and there it would add MORE than the plain lift (1.5 dB at
// 1.6 kHz with a 5 kHz bump held at 100 % from 4 kHz). The skirt takes that back: a one-pole low-pass on the sheen's
// high-pass corner (0.45 x the low edge) and a cut of it, 1 - skirtCut LP, on what the bank lets through. It takes a
// little of what is added far below the range and turns the rest ahead again (a low cut leads). Its cut is solved like
// a band's, after the bands, for the plain lift on skirtPointRatio x its corner, never a boost (at most skirtMost), and
// every band is solved with it in place. Its low-pass runs while Smooth is (at all) on.
//
// For the interface it measures what it holds back: the power added lately in each band, in the
// range (the meter's filters on the bands' centres), with what each band keeps with Smooth and
// without it; the ratio in dB, smoothed (150 ms), at most 40 dB (all of it, near enough), while
// the meter has a reading and Smooth is (at all) on, and 0 otherwise.
//
// Sheen. The input through a band-pass on the octave below the range (4th-order Butterworth
// high-pass at 0.45 x the low edge, 2nd-order low-pass at the low edge or 10 kHz), below 80 kHz
// at twice the sample rate (elliptic half-band filters made of two all-pass chains, up and down),
// split into two signals a and b 90 degrees apart (two all-pass chains, 300 Hz to 20 kHz):
//
//   e = max (a^2 + b^2, keep x e),  sheen = (a^2 - b^2) / sqrt (e + floor^2)
//
// The square of the analytic signal: second harmonics and sum tones only (no third, no difference
// tones, nothing that aliases at the doubled rate), and divided by its own envelope (down in
// 100 ms), so the harmonic's ratio to its source does not depend on the level. It is scaled by sheenAmountFor (the
// knob up to 20 %, growing with the extra lift above it: new air on a dull source at 100 %) and lifted by its
// own copy of the lift, so the lift's curve, range and amount shape it (and keep it to the range),
// and it goes through the bank and the crush with everything else, where Smooth can withhold it.
// Every filter is minimum phase.
//
// There is no look-ahead: the latency is zero.
//
// The meter. A side measurement for the interface, run only while it is asked for; it reads
// the signals above and writes none of them. It listens to y as it would be with the dry
// signal in (so Delta does not change it), before the bypass crossfade, the mean over the
// channels, through two detectors:
//
//   range   a 4th-order Butterworth high-pass on the low edge, a 4th-order low-pass at the
//           top of the range (20 kHz, or 0.45 x the sample rate if that is lower) and, as
//           the band closes, a 4th-order low-pass on the high edge blended in by the same
//           closure amount that moves the lift from the shelf to the band
//   body    the wide band-pass around 800 Hz that Smooth uses for the body of the input
//
// Once per control period the mean square of each over that period is divided by what a
// pink spectrum (equal power per octave from 20 Hz to the top of the range) leaves in that
// detector, and smoothed with a meter-like time constant. The read-out is the ratio of the
// two in dB: 0 for pink noise whatever the range and the sample rate, positive when the
// range is brighter than a pink balance with the body, negative when it is darker. What
// pink leaves in the range detector is integrated numerically from the filters' own
// responses, and again only while the range is moving. There is a reading while the engine
// is not bypassed and the body is above about -70 dBFS, from a tenth of a second after it
// got there; without one the levels are cleared, so the next reading owes nothing to the
// last. A level that no audio has (a mean square above +40 dBFS, from a host's stray
// buffer) is thrown away like a NaN, and the meter then waits a tenth of a second for the
// filters to ring down before it measures again.

namespace creme
{
namespace
{
    constexpr double pi = 3.14159265358979323846;

    // The knob's law (see liftDbFor): the plateau lift is baseLiftDb per unit of the knob (1.1 dB per 10 %) up to
    // lawKnee, as it has always been there (mix bus and mastering); from there extraLiftDb per unit more is eased in
    // over lawEase, so the upper half is much stronger: 7.5 dB at 50 %, 18 dB at 100 %
    constexpr double baseLiftDb   = 11.0;
    constexpr double lawKnee      = 0.2;
    constexpr double lawEase      = 0.05;
    constexpr double extraLiftDb  = 13.0;
    constexpr double lawBend      = 4.8;
    constexpr double crushGiveFrom = 0.4;       // the crush works fully up to here; above it, it gives part of the
    constexpr double crushGiveBack = 0.15;      //   lift back to the spikes: at 100 % it takes this much less (in dB)
    constexpr double crushGiveEase = 0.05;      //   (eased in over this much of the knob, then in proportion)
    constexpr double sheenExtra    = 2.5;       // the sheen grows with the knob's extra lift: this much more per unit

    // Amount and range
    constexpr double openTopHz    = 20000.0;    // high edge at or above this: the top is open
    constexpr double closedTopHz  = 18000.0;    // high edge at or below this: the band is closed
    constexpr double minEdgeRatio = 1.25;
    constexpr double lowMinHz = 1000.0, lowMaxHz = 16000.0, highMinHz = 2000.0, highMaxHz = 20000.0;
    constexpr double fullRangeRate = 44100.0;   // the lowest sample rate that holds the whole range

    // Fitting a section to its analog prototype
    constexpr int    fitGridSize   = 14;                // evenly spaced fit frequencies
    constexpr int    fitSize       = fitGridSize + 2;   // plus the section's zero and pole frequencies
    constexpr double fitTopOfBand  = 0.90;              // as a fraction of Nyquist
    constexpr double fitRegulariser = 1.0e-4;           // pull towards the matched-pole denominator

    // Control rate and smoothing
    constexpr double controlRateHz   = 1500.0;
    constexpr double smoothingTime   = 0.007;   // each of two cascaded one-pole smoothers, seconds
    constexpr double bypassFadeTime  = 0.015;

    // The crush: a limiter on the band (see above), stereo-linked, its threshold over the band's own recent level
    constexpr double crushThresholdDb = 3.7;      // the quick level this far over the recent level is limited ...
    constexpr double crushKneeDb      = 2.0;      //   ... through a soft knee this wide
    constexpr double crushMostDb      = 40.0;     // the deepest the gain ever goes
    constexpr double crushAverageBand = 3.6;      // the quick level: the power averaged (two one-poles of half this each)
                                                  //   over this many periods of the range's equivalent bandwidth for a
                                                  //   pink spectrum ...
    constexpr double crushAverageMin  = 1.0e-4;   //   ... kept within these (s)
    constexpr double crushAverageMax  = 0.005;
    constexpr double crushAttack      = 5.0e-5;   // the quick level follows that up with this (s) ...
    constexpr double crushRelease     = 0.012;    //   ... and down with this (s)
    constexpr double crushSteadyTime  = 0.002;    // the steady level: two one-poles of this on the band's power (s) ...
    constexpr double crushRiseLoud    = 0.360;    // the recent level follows it up with this while the band is at or over
    constexpr double crushRiseQuiet   = 0.020;    //   its long-term level, with this when it is a quarter of it or less (s;
    constexpr double crushQuiet       = 0.25;     //   a smooth step in between) ...
    constexpr double crushFall        = 0.030;    //   ... and down with this (s)
    constexpr double crushLongTime    = 1.0;      // the band's long-term level: one pole on the steady level (s)
    constexpr double crushAcquireTime = 0.030;    // after a reset, and when the knob comes up from 0, the recent level
                                                  //   follows the band up at once for this long (s): a start, not a hit;
                                                  //   while the range moves, and this long after, it rises in crushRiseQuiet
    constexpr double crushGainTime    = 8.0e-5;   // the gain goes through two one-poles of this (s)
    constexpr double crushMakeupDb    = 0.045;    // what steady pink noise loses on its own peaks, given back
    constexpr double crushFloor       = 1.0e-10;  // added to the recent level (in the band's units): nothing is limited
                                                  //   near silence
    constexpr double crushSpanLeast   = 1.0e-6;   // what the lift adds on its plateau, at least, for the crush to listen
    constexpr double crushPinkLeast   = 1.0e-20;  // ... and what a pink balance of unit level leaves in what it adds
    constexpr double crushTopHz       = 20000.0;  // the top of the range for the equivalent bandwidth (or 0.45 x the rate)
    constexpr double crushHighPassRatio = 0.18;   // what the crush takes away is high-passed (2nd-order Butterworth) at this
                                                  //   x the low edge: the lift's skirt under the range is left alone
    constexpr double crushSmoothRelease = 0.004;     // with Smooth on, a second limiter, faster and deeper: its quick level
    constexpr double crushSmoothThresholdDb = crushThresholdDb;   //   lets go in this (s), and from as far over the recent
    constexpr double crushSmoothRatio   = 1.5;       //   level as the crush's, this many times what is over is taken off (dB),
                                                     //   all of it at every position of the knob

    // Smooth, acting on the added signal only
    constexpr int    numBands        = 12;        // band-passes: ten that can withhold, a third of an
    constexpr double firstBandHz     = 2000.0;    //   octave apart from here to 16 kHz, and a listener
    constexpr double topListenerHz   = 19800.0;   //   at each end (a third below the first; here)
    constexpr double bandQ           = 3.0;       // half an octave wide: two neighbours are together as
                                                  //   deep between their centres as one is on its centre
    constexpr double bandMatch       = 0.7071067811865476;   // 2^(-1/2): a band equals its analog
                                                  //   prototype on its centre and half an octave below
    constexpr int    bandFitPoints   = 24;        // the detector's output is fitted to the analog
    constexpr double bandFitBelow    = 8.0;       //   magnitude from this far below the centre ...
    constexpr double bandFitAbove    = 4.0;       //   ... to this far above it, or 0.9 x Nyquist
    constexpr double topBandRatio    = 0.45;      // a band centred above this x sample rate is off
    constexpr int    envelopeReach   = 2;         // a band's neighbours: this many places away
    constexpr double liftGridTopHz   = 20000.0;   // the lift is sampled from here downwards,
    constexpr int    liftGridPerOctave = 6;       //   this many points per octave,
    constexpr int    liftGridSize    = 36;        //   down to 350 Hz
    constexpr double bodyHz          = 800.0;     // the body of the input: a wide band-pass
    constexpr double bodyQ           = 0.5;
    constexpr int    bodyGridSize    = 61;        // its reference: the same grid, down to 20 Hz
    constexpr double bandLevelTime   = 0.020;     // one-pole on every band's mean square
    constexpr double bodyReleaseTime = 1.5;       // the body is the recent level of the programme
    constexpr double levelFloor      = 4.0e-9;    // noise-floor guard, added to every level: about
                                                  //   where a pink input of -75 dBFS sits
    constexpr double dbPerNeper      = 4.3429448190325175;  // 10 / ln 10: levels are powers
    constexpr double dryFloor        = 1.0;       // no cut of the bank's may take the output under the dry signal
                                                  //   next to its band (see deepestCutFor); as a gain ...
    constexpr double dryFloorBeside  = 0.955;     //   ... but for this (0.4 dB under) beside a band that is held to
                                                  //   the curve or stands inside the range (see floorFor)
    constexpr double insideLow       = 0.6;       // a band the lift adds this much of its most to (power) or less is
    constexpr double insideHigh      = 0.9;       //   below the range; this much or more: inside it

    // Smooth's law. Levels are referred to the input and to a pink spectrum, as above, and are in dB.
    constexpr double ceilingDb       = 0.75;      // the pink ceiling: what is added may take a band this far over
                                                  //   the pink balance and no further (it lands within +1.5 dB) ...
    constexpr double ceilingMirror   = 1.0;       //   ... and a band under the balance this much of as far again as it was under
    constexpr double ceilingTime     = 0.300;     // judged on the band and the body over this long (the meter's) ...
    constexpr double momentMarginDb  = 7.5;      // a band's level that is new (see ceilingSnapDb) may go this much further
    constexpr double momentShort     = 0.030;    //   over the ceiling for this long (s): a moment this short is a hit, whose
    constexpr double momentLong      = 0.050;    //   spike the crush keeps the lift off already; none of it from here on
    constexpr double ceilingSnapDb   = 6.0;       //   ... but a band whose quick level is this far from that level has
                                                  //   a new level: the average starts again from the quick level
    constexpr double unmixAmount     = 0.75;      // the ceiling's band levels are sharpened this far towards what the
                                                  //   bands' overlap says each third octave holds by itself ...
    constexpr double unmixLeast      = 0.25;      //   ... never below this x the band's own reading ...
    constexpr double unmixMost       = 2.0;       //   ... nor above this x
    constexpr double unmixBlind      = 0.05;      // a band the lift adds this little to (against its own reading) is not sharpened
    constexpr int    unmixGridPerOctave = 48;     // the overlap is integrated on this grid, from 20 Hz
    constexpr double steadyMarginDb  = 10.0;      // resonance and presence count a burst only this far over the band's
                                                  //   own usual level (the burst is the quick rules' business)
    constexpr double guardDb         = 10.0;      // the body this far over levelFloor: Smooth fully at work
    constexpr double middleTime      = 0.100;     // resonance and presence: the bands over this long, at most
    constexpr double soundingDb      = 1.5;       //   this far over the band's quick level (what is left of a burst
    constexpr double usualDb         = 3.0;       //   is not a resonance) and this far over its own usual level
    constexpr double settledDb       = 0.5;       //   and this far over the level it has had since it last changed
    constexpr double ringLowDb       = 1.0;       // resonance: a band over the mean of the bands two places either
    constexpr double ringHighDb      = 2.25;      //   side, from here, all of it here ...
    constexpr double ringGateLowDb   = -36.0;     //   ... once it is within this much of the balance ...
    constexpr double ringGateHighDb  = -24.0;     //   ... and fully from here
    constexpr double ringPeakLowDb   = -1.0;     // ... and a peak of its own (or half of one between two bands): what the
    constexpr double ringPeakHighDb  = 0.0;      //   band's third octave holds by itself against what either band next to
                                                  //   it holds, from here (none of the rule), all of it from here (dB)
    constexpr int    narrowReach     = 3;         //   ... and narrow: of what it stands over the bands this many places
    constexpr double narrowLow       = 0.20;      //   either side by, the bands two places either side have less than
    constexpr double narrowHigh      = 0.30;      //   this part (all of the rule), not more than this (none of it) ...
    constexpr double narrowLeastDb   = 0.5;       //   ... of at least this (dB)
    constexpr double hissLowDb       = 4.0;       // a hard "s" or a spitty transient: a band's quick level over its
    constexpr double hissHighDb      = 10.0;      //   own usual level, from here, all of it here ...
    constexpr int    hissReach       = 3;         //   ... further over it than a band this many places away is
    constexpr double hissAloneLowDb  = 4.0;       //   over its own (a drum hit lifts them all), from here,
    constexpr double hissAloneHighDb = 8.0;       //   all of it here ...
    constexpr double hissGateLowDb   = 18.0;      //   ... unless it is this far under the balance (counts less) ...
    constexpr double hissGateHighDb  = 26.0;      //   ... or this far (not at all: a breath)
    constexpr double hissReachLow    = 0.55;      // a hissing band whose own cut can take this much of what is added
    constexpr double hissReachHigh   = 0.85;      //   on it or less leaves it to the plain gain; this much or more: none of it
    constexpr double hissSharedRelease = 0.040;   //   ... which lets go in this (s)
    constexpr double presenceTopHz   = 6400.0;    // presence: bands centred from 2 kHz up to here, over the line
    constexpr double presenceLowDb   = 1.5;       //   from the octave below (or the body) to the octave above,
    constexpr double presenceHighDb  = 4.5;       //   from here, all of it here ...
    constexpr double presenceGateLowDb  = -9.0;   //   ... once it is within this much of the balance ...
    constexpr double presenceGateHighDb = -3.0;   //   ... and fully from here
    constexpr double presenceDropDb  = 1.25;      //   ... its ceiling is this much lower then (dB)
    constexpr double voicingLeastDb  = 5.5;       // Smooth's voicing: what is added on the harsh 2 to 6 kHz region is always
    constexpr double voicingMostDb   = 9.5;       //   held back by this much (dB of what is added) at the knob's start, this
                                                  //   much at 100 % (in between, in proportion) ...
    constexpr double voicingFullHz   = 5000.0;    //   ... all of it on bands centred up to here, less above, none from
    constexpr double voicingEndHz    = 8000.0;    //   here on: the air keeps its lift; and only on bands in the range: none
    constexpr double voicingInsideLow  = 0.85;    //   on a band centred this far under the low edge (x the edge) or further,
    constexpr double voicingInsideHigh = 1.15;    //   all of it from here (under the range what is added is small, and a
                                                  //   quarter turn ahead of the dry signal)
    constexpr double smoothAttack    = 0.001;     // what is withheld rises quickly ...
    constexpr double smoothRelease   = 0.060;     //   ... and falls more slowly
    constexpr double sharedFraction  = 0.1;       // bands on which the lift adds this much of what it adds on the band
                                                  //   it adds most to (as power) are the range: what EVERY one of them
                                                  //   wants withheld is one plain gain on all that is added
    constexpr double smoothMost      = 0.98;      // a band's cut takes at most this much of what is added on its centre
    constexpr double boostMost       = 0.5;      // ... and gives back at most this much (to restore the plain lift)
    constexpr double cutTime         = 0.003;     // a band's cut moves towards what is solved for it with this (s)
    constexpr int    skirtPoints     = 3;         // the skirt (see the header) is solved on these frequencies, as ratios
    constexpr double skirtPointRatio[skirtPoints] = { 0.55, 0.9, 1.5 };   //   of its corner (the sheen's, 0.45 x the low edge;
                                                  //   the top one was 1.6: with 18 dB at 100 % that left 0.6 dB more
                                                  //   than Smooth off at 1.6 kHz under a 5 kHz bump; 1.5 keeps it under 0.4)
    constexpr double skirtMost       = 0.98;      // ... and takes at most this much of what is added far below its corner
    constexpr int    bandPoints      = 3;         // a band is solved on this many frequencies: its centre and
    constexpr double pointSpread     = 1.0 / 9.0; //   this far (octaves) either side of it
    constexpr double heldBackTime    = 0.150;     // the held-back reading: one pole on its dB ...
    constexpr double heldBackMostDb  = 40.0;      //   ... which reads no more than this (all of it, near enough)

    // The bank's quick levels and every band's own usual level (Smooth's detectors)
    constexpr double quickBandTime   = 6.0;       // quick detector: bandwidth x time constant (two poles) ...
    constexpr double quickMinTime    = 0.001;     //   ... kept within these (s)
    constexpr double quickMaxTime    = 0.020;
    constexpr double weightTime      = 0.300;     // the power added lately in each band (the held-back reading)
    constexpr double ownTime         = 1.0;       // the band's own usual level (an average in dB) ...
    constexpr double ownSnapTime     = 0.150;     //   ... catches up once the band has stayed ownLowDb over it this long ...
    constexpr double ownFastTime     = 0.050;     //   ... with this time constant
    constexpr double ownLowDb        = 8.0;
    constexpr double ownAcquireTime  = 0.030;     // after silence or blindness it follows the band up for this long
    constexpr double blindFraction   = 1.0e-3;    // a band whose pink reference after the lift is this far under
                                                  //   the most-lifted band's is outside the lift: not a level of the input

    // The sheen
    constexpr double sheenGain       = 0.0072;    // the harmonic's level against its source's envelope, at 100 %
    constexpr double sheenHighPassRatio = 0.45;   // source band: 4th-order high-pass at this x the low edge ...
    constexpr double sheenLowPassHz  = 10000.0;   //   ... 2nd-order low-pass at the low edge or here
    constexpr double sheenTopRatio   = 0.45;      // neither above this x the sample rate
    constexpr double sheenEnvelopeTime = 0.100;   // the envelope falls with this time constant
    constexpr double sheenFloor      = 1.0e-5;    // added to it: below -100 dBFS the sheen fades away
    constexpr double sheenOversampleBelow = 80000.0;  // twice the sample rate below this
    constexpr int    halfbandCount   = 7;         // half-band all-pass coefficients ...
    constexpr double halfbandTransition = 0.02;   //   ... transition band +- this x the doubled rate
    constexpr int    splitterCount   = 7;         // 90-degree pair: 2 x this + 1 first-order sections ...
    constexpr double splitterLowHz   = 300.0;     //   ... from here ...
    constexpr double splitterHighHz  = 20000.0;   //   ... to here
    constexpr int    allpassLanes    = 4;         // two chains for each channel of a pair
    constexpr int    maxAllpass      = 8;         // sections in the longer chain, at most
    constexpr float  butterworthK[2] = { 1.8477590650225735f, 0.7653668647301796f };   // 4th order
    constexpr float  butterworthK2   = 1.4142135623730951f;                           // 2nd order

    // The meter: the lifted range of the output against a pink-noise balance with its body
    constexpr double meterTopHz        = 20000.0; // with the top open the range ends here,
    constexpr double meterTopRatio     = 0.45;    //   or at this x the sample rate; no edge is above it
    constexpr double meterBottomHz     = 20.0;    // a pink spectrum runs from here to the top
    constexpr int    meterGridSize     = 129;     // the range's share of it: Simpson's rule on this many
    constexpr double meterGridBottomHz = 250.0;   //   log-spaced points from here (two octaves below
                                                  //   the lowest low edge, where nothing is left) to the top
    constexpr int    meterBodyGridSize = 257;     // the body's share: the same from 20 Hz
    constexpr double meterTime         = 0.300;   // one-pole on both mean squares, like a level meter
    constexpr double meterGateTime     = 0.050;   // one-pole on the body level that says there is sound
    constexpr double meterOpenLevel    = 1.0e-7;  // -70 dBFS: above this there is something to measure ...
    constexpr double meterCloseLevel   = 4.0e-8;  //   ... until it falls below this, -74 dBFS
    constexpr double meterWarmUp       = 0.100;   // seconds of sound before a reading is given
    constexpr double meterLimitDb      = 60.0;    // the reading stays within +/- this
    constexpr double meterMostLevel    = 1.0e4;   // +40 dBFS: a mean square above this is not audio ...
    constexpr double meterRestTime     = 0.100;   //   ... and after it the meter waits this long for the
                                                  //   filters, the engine's and its own, to ring down
    constexpr int    meterLanes        = 16;      // the meter's filters for a pair of channels, left and
                                                  //   right of each: high-pass 1 and 2, top low-pass 1
                                                  //   and 2, the body, two spare, high-edge low-pass 1 and 2
    constexpr int    meterOpenLanes    = 12;      // with the top fully open the last four are not run
    constexpr int    meterPairStates   = 3 * meterLanes + 2;   // two states and an output for each,
                                                  //   and the range's top two samples ago
    constexpr std::uint32_t meterNothing = 0xffffffffu;   // published instead of a reading: not a float
                                                  //   the meter can produce

    constexpr int numSections = 3;
    constexpr int mixIndex    = 4 * numSections;         // g, k, alpha, beta for each section,
    constexpr int gainIndex   = mixIndex + 1;            // then the mix, the output gain,
    // Delta: what is heard is kept to the range. The difference between output and input
    // also holds the small phase turn every equaliser gives the frequencies around its
    // band, which is not a lift and is not heard in the output; steep filters just outside
    // the range take it out of what Delta plays.
    constexpr double auditionLowRatio  = 0.75;    // high-pass at this x the low edge
    constexpr double auditionHighRatio = 1.33;    // low-pass at this x the high edge (closed band)
    constexpr double auditionTopRatio  = 0.45;    // neither goes above this x the sample rate
    constexpr float  auditionK[2] = { 1.8477590650225735f, 0.7653668647301796f };   // 4th-order Butterworth
    constexpr int    auditionStates = 8;          // two high-pass and two low-pass sections

    constexpr int dryIndex    = gainIndex + 1;           // the level of the dry signal
    constexpr int depthIndex  = dryIndex + 1;            // and the depth of Smooth,
    constexpr int sheenHighPassIndex = depthIndex + 1;   // the sheen's corners (tan (pi f / sr)),
    constexpr int sheenLowPassIndex  = sheenHighPassIndex + 1;
    constexpr int sheenIndex  = sheenLowPassIndex + 1;   // the sheen's scale (sheenAmountFor),
    constexpr int crushDepthIndex = sheenIndex + 1;      // and how much of its reduction the crush takes (crushDepthFor)
    constexpr int numCoefs    = crushDepthIndex + 1;
    constexpr int numSheenSections = 3;                  // its source band: two high-pass sections, one low-pass

    // The sheen's state for a pair of channels, in one block of floats
    constexpr int sheenSourceStates = 2 * 2 * numSheenSections;              // per channel, two per section
    constexpr int sheenChainStates  = 2 * maxAllpass * allpassLanes;         // x[n-1] and y[n-1] of every section
    constexpr int sheenUpAt         = sheenSourceStates;
    constexpr int sheenDownAt       = sheenUpAt + sheenChainStates;
    constexpr int sheenSplitAt      = sheenDownAt + sheenChainStates;
    constexpr int sheenEnvelopeAt   = sheenSplitAt + sheenChainStates;
    constexpr int sheenPairStates   = sheenEnvelopeAt + 2;
    constexpr int crushPairStates   = sheenChainStates;                      // the crush's 90-degree pairs

    static_assert (std::atomic<std::uint32_t>::is_always_lock_free && std::atomic<bool>::is_always_lock_free,
                   "the meter is read without locks");

    inline bool same (double a, double b) noexcept  { return juce::exactlyEqual (a, b); }
    inline bool same (float a, float b) noexcept    { return juce::exactlyEqual (a, b); }

    /** 0 below 0, then v^2 / (2 lawEase) up to lawEase, then v - lawEase / 2: a ramp whose slope rises smoothly. */
    double easedRamp (double v) noexcept
    {
        return v <= 0.0 ? 0.0 : (v < lawEase ? 0.5 * v * v / lawEase : v - 0.5 * lawEase);
    }

    /** The plateau lift in dB at the knob's position (0..1). */
    double liftDbFor (double amount) noexcept
    {
        const auto v = std::max (0.0, amount - lawKnee);
        return baseLiftDb * amount + extraLiftDb * easedRamp (v) - lawBend * v * v;
    }

    /** How much of its reduction (in dB) the crush takes at the knob's position: all of it up to crushGiveFrom,
        easing to 1 - crushGiveBack at 100 %. */
    double crushGivenFor (double amount) noexcept
    {
        const auto v = amount - crushGiveFrom;
        const auto r = v <= 0.0 ? 0.0 : (v < crushGiveEase ? 0.5 * v * v / crushGiveEase : v - 0.5 * crushGiveEase);
        return r / (1.0 - crushGiveFrom - 0.5 * crushGiveEase);
    }

    double crushDepthFor (double amount) noexcept
    {
        return 1.0 - crushGiveBack * crushGivenFor (amount);
    }

    /** The sheen's scale at the knob's position: the knob itself up to lawKnee, growing with the extra lift above. */
    double sheenAmountFor (double amount) noexcept
    {
        return amount + sheenExtra * easedRamp (amount - lawKnee);
    }

    /** 0 with the top open (high edge at 20 kHz), 1 with the band closed (18 kHz or lower). */
    double closure (double highHz) noexcept
    {
        const auto u = juce::jlimit (0.0, 1.0, std::log (openTopHz / std::max (highHz, 1.0))
                                                   / std::log (openTopHz / closedTopHz));
        return u * u * (3.0 - 2.0 * u);
    }

    /** A generalised analog high shelf with unity gain at DC:

            H(s) = ((wp/wz)^2 s^2 + wp^2 / (wz qz) s + wp^2) / (s^2 + (wp/qp) s + wp^2)
    */
    struct AnalogSection
    {
        double wz, qz, wp, qp;
    };

    /** The three sections for a total lift of liftDb, with the closure amount given. */
    void makeAnalogSections (double liftDb, double lowHz, double highHz, double closed, AnalogSection out[numSections]) noexcept
    {
        const auto q = std::sqrt (0.5);
        const auto wl = 2.0 * pi * lowHz;
        const auto wh = 2.0 * pi * highHz;

        // S1: Butterworth high shelf with its midpoint on the low edge.
        const auto r1 = std::pow (10.0, (1.0 - closed) * liftDb / 80.0);
        out[0] = { wl / r1, q, wl * r1, q };

        // S2 and S3: Butterworth band shelf with its midpoints on the two edges.
        const auto r2 = std::pow (10.0, closed * liftDb / 80.0);
        const auto centreSquared = wl * wh;
        const auto bandwidth = wh - wl;

        const auto split = [&] (double radius, double& lower, double& upper, double& quality)
        {
            const auto e = radius * bandwidth * q;
            const auto r = std::sqrt (16.0 * centreSquared * centreSquared + 4.0 * e * e * e * e);
            const auto v = std::sqrt (0.5 * (r + 4.0 * centreSquared));
            const auto u = e * e / v;
            upper = 0.5 * std::hypot (e + u, e + v);
            quality = upper / (e + u);
            lower = centreSquared / upper;
        };

        double zeroLow, zeroHigh, zeroQ, poleLow, poleHigh, poleQ;
        split (r2, zeroLow, zeroHigh, zeroQ);
        split (1.0 / r2, poleLow, poleHigh, poleQ);
        out[1] = { zeroLow, zeroQ, poleLow, poleQ };
        out[2] = { zeroHigh, zeroQ, poleHigh, poleQ };
    }

    /** A trapezoidal state-variable filter in delta form:
        output = input + alpha * highpass + beta * bandpass. */
    struct SectionCoefs
    {
        double g, k, alpha, beta;
    };

    /** Designs digital sections whose magnitude matches the analog one up to 0.9 x Nyquist.

        Numerator and denominator are found together by a small weighted least-squares fit in
        the cos(w) domain, regularised towards the matched-pole denominator, and factored in
        closed form into state-variable coefficients. No allocation; safe on the audio thread.
    */
    class SectionDesigner
    {
    public:
        void prepare (double newSampleRate) noexcept
        {
            sampleRate = newSampleRate;
            topOfBand = fitTopOfBand * 0.5 * sampleRate;

            for (int i = 0; i < fitGridSize; ++i)
                setPoint (i + 2, (i + 1.0) / fitGridSize * topOfBand);
        }

        SectionCoefs design (const AnalogSection& s) noexcept
        {
            const auto period = 1.0 / sampleRate;

            // 1) The reference denominator: the analog poles mapped by z = exp (sT).
            const auto sigma = s.wp / (2.0 * s.qp);
            const auto discriminant = 1.0 - 1.0 / (4.0 * s.qp * s.qp);
            const auto a1 = discriminant >= 0.0
                                ? -2.0 * std::exp (-sigma * period) * std::cos (std::min (s.wp * std::sqrt (discriminant) * period, 0.98 * pi))
                                : -2.0 * std::exp (-sigma * period) * std::cosh (s.wp * std::sqrt (-discriminant) * period);
            const auto a2 = std::exp (-2.0 * sigma * period);
            const auto scale = (1.0 + a1 + a2) * (1.0 + a1 + a2);
            const auto ref1 = 2.0 * a1 * (1.0 + a2) / scale;
            const auto ref2 = 2.0 * a2 / scale;

            // 2) Two extra fit points on the section's own zero and pole frequencies.
            setPoint (0, std::min (s.wz / (2.0 * pi), topOfBand));
            setPoint (1, std::min (s.wp / (2.0 * pi), topOfBand));

            // 3) Normal equations of the weighted least-squares problem (unknowns c1 c2 d1 d2).
            const auto wpSquared = s.wp * s.wp;
            const auto ratio = wpSquared / (s.wz * s.wz);
            const auto numeratorDamping = (wpSquared / (s.wz * s.qz)) * (wpSquared / (s.wz * s.qz));
            const auto denominatorDamping = (s.wp / s.qp) * (s.wp / s.qp);
            double m[4][5] = {};

            for (int i = 0; i < fitSize; ++i)
            {
                const auto x = omegaSquared[i];
                const auto numerator = (wpSquared - ratio * x) * (wpSquared - ratio * x) + numeratorDamping * x;
                const auto denominator = (wpSquared - x) * (wpSquared - x) + denominatorDamping * x;
                const auto target = numerator / denominator;
                const auto weight = 1.0 / (target * (1.0 + ref1 * u[i] + ref2 * v[i]));
                const double row[5] = { u[i] * weight, v[i] * weight, -target * u[i] * weight, -target * v[i] * weight, (target - 1.0) * weight };

                for (int r = 0; r < 4; ++r)
                    for (int c = r; c < 5; ++c)
                        m[r][c] += row[r] * row[c];
            }

            const auto lambda = fitRegulariser * fitSize;
            m[2][2] += lambda;
            m[3][3] += lambda;
            m[2][4] += lambda * ref1;
            m[3][4] += lambda * ref2;

            for (int r = 1; r < 4; ++r)
                for (int c = 0; c < r; ++c)
                    m[r][c] = m[c][r];

            // Gaussian elimination with partial pivoting.
            for (int p = 0; p < 4; ++p)
            {
                auto best = p;

                for (int r = p + 1; r < 4; ++r)
                    if (std::abs (m[r][p]) > std::abs (m[best][p]))
                        best = r;

                if (best != p)
                    for (int c = 0; c < 5; ++c)
                        std::swap (m[p][c], m[best][c]);

                const auto inverse = 1.0 / m[p][p];

                for (int r = p + 1; r < 4; ++r)
                {
                    const auto factor = m[r][p] * inverse;

                    for (int c = p; c < 5; ++c)
                        m[r][c] -= factor * m[p][c];
                }
            }

            double solution[4] = {};

            for (int p = 3; p >= 0; --p)
            {
                auto sum = m[p][4];

                for (int c = p + 1; c < 4; ++c)
                    sum -= m[p][c] * solution[c];

                solution[p] = sum / m[p][p];
            }

            // 4) Spectral factorisation, straight into state-variable coefficients.
            const auto factorise = [] (double c1, double c2, double& s0, double& r0)
            {
                s0 = std::sqrt (std::max (1.0 - 2.0 * c1, 1.0e-12));
                const auto w = 0.5 * (1.0 + s0);
                r0 = std::sqrt (std::max (w * w - 2.0 * c2, 0.0));
            };

            double sn, rn, sd, rd;
            factorise (solution[0], solution[1], sn, rn);
            factorise (solution[2], solution[3], sd, rd);

            SectionCoefs c;
            c.g = 1.0 / std::sqrt (sd);
            c.k = 2.0 * rd * c.g;
            c.alpha = sn / sd - 1.0;
            c.beta = 2.0 * (rn - rd) * c.g;

            // Inside the plug-in's range these limits are never reached (k is at least 0.1).
            // They keep the filter stable whatever a host or an odd sample rate asks for.
            if (! (std::isfinite (c.g) && std::isfinite (c.k) && std::isfinite (c.alpha) && std::isfinite (c.beta)))
                return { 1.0, std::sqrt (2.0), 0.0, 0.0 };

            c.g = juce::jlimit (1.0e-4, 1.0e3, c.g);
            c.k = juce::jlimit (0.02, 1.0e3, c.k);
            c.alpha = juce::jlimit (-64.0, 64.0, c.alpha);
            c.beta = juce::jlimit (-64.0, 64.0, c.beta);
            return c;
        }

    private:
        void setPoint (int index, double frequency) noexcept
        {
            const auto cosine = std::cos (2.0 * pi * frequency / sampleRate);
            u[index] = cosine - 1.0;
            v[index] = 2.0 * cosine * cosine - 2.0;
            omegaSquared[index] = (2.0 * pi * frequency) * (2.0 * pi * frequency);
        }

        double sampleRate = 48000.0, topOfBand = 0.0;
        double u[fitSize] = {}, v[fitSize] = {}, omegaSquared[fitSize] = {};
    };

    /** Two cascaded one-pole smoothers run at the control rate; lands exactly on its target. */
    struct Smoother
    {
        double a = 0.0, b = 0.0, target = 0.0, epsilon = 1.0e-6;

        void snap (double value) noexcept    { a = b = target = value; }
        void snap() noexcept                 { a = b = target; }
        bool settled() const noexcept        { return same (a, target) && same (b, target); }

        void tick (double coefficient) noexcept
        {
            if (settled())
                return;

            a += coefficient * (target - a);
            b += coefficient * (a - b);

            if (std::abs (b - target) < epsilon && std::abs (a - target) < epsilon)
                a = b = target;
        }
    };

    /** 0 below low, 1 above high, a smooth step in between. */
    double knee (double value, double low, double high) noexcept
    {
        const auto t = juce::jlimit (0.0, 1.0, (value - low) / (high - low));
        return t * t * (3.0 - 2.0 * t);
    }

    /** One band of Smooth: a trapezoidal state-variable band-pass at f0 with two outputs.

        "held" is k x the band-pass output: unity gain and zero phase on f0 at every sample
        rate. The damping k makes it equal to the analog band-pass (s/q) / (s^2 + s/q + 1)
        at one more frequency, bandMatch x f0. Below its centre the band is then close to
        its analog shape; above it, it is narrower near Nyquist, as a filter with zero
        phase on its centre must be.

        "heard" is beta x band-pass + alpha x high-pass: alpha and beta are fitted (least
        squares on the relative error of |H|^2 at log-spaced frequencies) so that its
        magnitude follows the analog band-pass at every sample rate. Its phase is free.
    */
    struct BandDesign
    {
        double g = 0.0, k = 0.0, alpha = 0.0, beta = 0.0;

        /** |heard|^2 at the frequency whose tan (pi f / sampleRate) is given. */
        double heardPower (double tangent) const noexcept
        {
            const auto x2 = (tangent / g) * (tangent / g);
            return (alpha * alpha * x2 * x2 + beta * beta * x2) / ((1.0 - x2) * (1.0 - x2) + k * k * x2);
        }

        /** "held" at that frequency: k s / (s^2 + k s + 1) on s = j tangent / g. */
        void held (double tangent, double& real, double& imaginary) const noexcept
        {
            const auto x = tangent / g, x2 = x * x;
            const auto scale = 1.0 / ((1.0 - x2) * (1.0 - x2) + k * k * x2);
            real = k * k * x2 * scale;
            imaginary = k * x * (1.0 - x2) * scale;
        }
    };

    /** The inverse of a matrix between the bands, by Gauss-Jordan elimination with partial pivoting. False if it
        has none to speak of (then `inverse` is not to be used). */
    bool invertBands (double a[numBands][numBands], double inverse[numBands][numBands]) noexcept
    {
        for (int i = 0; i < numBands; ++i)
            for (int j = 0; j < numBands; ++j)
                inverse[i][j] = i == j ? 1.0 : 0.0;

        for (int c = 0; c < numBands; ++c)
        {
            auto pivot = c;

            for (int r = c + 1; r < numBands; ++r)
                if (std::abs (a[r][c]) > std::abs (a[pivot][c]))
                    pivot = r;

            for (int j = 0; j < numBands; ++j)
            {
                std::swap (a[c][j], a[pivot][j]);
                std::swap (inverse[c][j], inverse[pivot][j]);
            }

            if (! (std::abs (a[c][c]) > 1.0e-12))
                return false;

            const auto scale = 1.0 / a[c][c];

            for (int j = 0; j < numBands; ++j)
            {
                a[c][j] *= scale;
                inverse[c][j] *= scale;
            }

            for (int r = 0; r < numBands; ++r)
            {
                if (r == c)
                    continue;

                const auto factor = a[r][c];

                for (int j = 0; j < numBands; ++j)
                {
                    a[r][j] -= factor * a[c][j];
                    inverse[r][j] -= factor * inverse[c][j];
                }
            }
        }

        for (int i = 0; i < numBands; ++i)
            for (int j = 0; j < numBands; ++j)
                if (! std::isfinite (inverse[i][j]))
                    return false;

        return true;
    }

    BandDesign designBand (double f0, double q, double sampleRate) noexcept
    {
        BandDesign band;
        const auto matchHz = bandMatch * f0;
        const auto matchTan = std::tan (pi * matchHz / sampleRate);
        auto g = std::tan (pi * f0 / sampleRate);
        auto k = (matchTan / g - g / matchTan) / (q * (matchHz / f0 - f0 / matchHz));

        if (! (std::isfinite (g) && std::isfinite (k)))
        {
            g = 1.0;
            k = 1.0 / q;
        }

        band.g = juce::jlimit (1.0e-4, 1.0e3, g);
        band.k = juce::jlimit (0.02, 1.0e3, k);

        // The detector's numerator: |alpha s^2 + beta s|^2 = alpha^2 x^4 + beta^2 x^2 on s = jx.
        const auto top = std::min (fitTopOfBand * 0.5 * sampleRate, bandFitAbove * f0);
        const auto bottom = f0 / bandFitBelow;
        double m11 = 0.0, m12 = 0.0, m22 = 0.0, r1 = 0.0, r2 = 0.0;

        for (int i = 0; i < bandFitPoints; ++i)
        {
            const auto f = bottom * std::pow (top / bottom, i / (bandFitPoints - 1.0));
            const auto x = std::tan (pi * f / sampleRate) / band.g;
            const auto x2 = x * x;
            const auto denominator = (1.0 - x2) * (1.0 - x2) + band.k * band.k * x2;
            const auto detune = q * (f / f0 - f0 / f);
            const auto target = 1.0 / (1.0 + detune * detune);
            const auto a = x2 * x2 / (denominator * target);
            const auto b = x2 / (denominator * target);
            m11 += a * a;
            m12 += a * b;
            m22 += b * b;
            r1 += a;
            r2 += b;
        }

        const auto determinant = m11 * m22 - m12 * m12;
        auto alphaSquared = determinant > 0.0 ? (r1 * m22 - r2 * m12) / determinant : 0.0;
        auto betaSquared = determinant > 0.0 ? (m11 * r2 - m12 * r1) / determinant : band.k * band.k;

        if (! (alphaSquared >= 0.0 && betaSquared > 0.0 && std::isfinite (alphaSquared) && std::isfinite (betaSquared)))
        {
            alphaSquared = 0.0;                 // never seen; the plain band-pass is always there
            betaSquared = band.k * band.k;
        }

        band.alpha = std::sqrt (alphaSquared);
        band.beta = std::sqrt (betaSquared);
        return band;
    }

    /** The deepest cut c of a band for which 1 + q (1 - c / (1 + ju)) never falls below dryFloor in magnitude for
        any u: q is what is added on the band (relative to the dry signal, as the other bands' cuts leave it), and
        1 - c / (1 + ju) is the band's cut around its centre. Where q is in phase with the dry signal a cut only
        ever lowers the output towards the dry signal; where q leads or lags (around the edges of the range, and
        next to a deep cut of another band) the cut turns what is left further, and a deep one would push the
        output BELOW the dry signal next to the band's centre. With v = 1 - c, R = re q, I = im q, D = |1 + q|^2 -
        dryFloor^2 and G = 1 - dryFloor^2, v is the root of

            (|q|^2 D - I^2) v^2 + 2 (I^2 + R D) v - (I^2 - G D) = 0
    */
    double deepestCutFor (double real, double imaginary, double floor = dryFloor) noexcept
    {
        const auto size2 = real * real + imaginary * imaginary;

        if (! (size2 > 0.0) || ! std::isfinite (size2))
            return 0.0;

        const auto i2 = imaginary * imaginary;
        const auto d = (1.0 + real) * (1.0 + real) + i2 - floor * floor;
        const auto rest = i2 - (1.0 - floor * floor) * d;

        if (d <= 0.0)
            return 0.0;         // under the floor before any cut

        if (rest <= 0.0)
            return 1.0;         // no cut takes it under the floor

        const auto qa = size2 * d - i2, qb = i2 + real * d;
        double v;

        if (std::abs (qa) > 1.0e-9 * std::abs (qb))
        {
            const auto discriminant = qb * qb + qa * rest;

            if (discriminant < 0.0)
                return 0.0;

            v = (-qb + std::sqrt (discriminant)) / qa;

            if (v < 0.0)
                return 0.0;     // (qa < 0, qb < 0: what is added is against the dry signal already)
        }
        else
        {
            v = qb > 0.0 ? 0.5 * rest / qb : 1.0;
        }

        return juce::jlimit (0.0, 1.0, 1.0 - v);
    }

    /** Coefficients of an elliptic half-band filter made of two all-pass chains, in closed form:
        H (z) = (A0 (z^2) + z^-1 A1 (z^2)) / 2, A0 from the even-numbered coefficients and A1 from
        the odd ones, each section (c + z^-2) / (1 + c z^-2). Pass band up to (1/4 - transition)
        of the sample rate, stop band from (1/4 + transition). Writes `count` coefficients. */
    void halfbandCoefs (int count, double transition, double* out) noexcept
    {
        const auto k = std::pow (std::tan ((1.0 - 2.0 * transition) * pi / 4.0), 2.0);
        const auto kk = std::pow (1.0 - k * k, 0.25);
        const auto e = 0.5 * (1.0 - kk) / (1.0 + kk);
        const auto e4 = e * e * e * e;
        const auto q = e * (1.0 + e4 * (2.0 + e4 * (15.0 + 150.0 * e4)));
        const auto order = 2.0 * count + 1.0;

        for (int index = 0; index < count; ++index)
        {
            const auto c = index + 1.0;
            auto numerator = 0.0, denominator = 0.0, sign = 1.0;

            for (int i = 0; i < 64; ++i, sign = -sign)     // a handful of terms reach 1e-100
            {
                const auto term = std::pow (q, i * (i + 1.0)) * std::sin ((2.0 * i + 1.0) * c * pi / order) * sign;
                numerator += term;

                if (std::abs (term) < 1.0e-100)
                    break;
            }

            sign = -1.0;

            for (int i = 1; i < 64; ++i, sign = -sign)
            {
                const auto term = std::pow (q, static_cast<double> (i) * i) * std::cos (2.0 * i * c * pi / order) * sign;
                denominator += term;

                if (std::abs (term) < 1.0e-100)
                    break;
            }

            numerator *= std::pow (q, 0.25);
            denominator += 0.5;
            const auto ww = (numerator / denominator) * (numerator / denominator);
            const auto x = std::sqrt ((1.0 - ww * k) * (1.0 - ww / k)) / (1.0 + ww);
            out[index] = (1.0 - x) / (1.0 + x);
        }
    }

    /** Two chains of first-order all-pass sections (p - s) / (p + s) whose outputs are 90 degrees
        apart over a band of the given ratio (top / bottom), centred on 1 rad/s: the half-band design
        moved to the analog axis. count is odd: count + 1 poles in the first chain, count in the
        second, each in ascending order. */
    void phaseSplitterPoles (int count, double ratio, double* first, double* second) noexcept
    {
        double coefs[maxAllpass] = {};
        halfbandCoefs (count, std::atan (1.0 / std::sqrt (ratio)) / pi, coefs);
        int numFirst = 0, numSecond = 0;
        second[numSecond++] = 1.0;

        for (int i = 0; i < count; ++i)
        {
            const auto r = std::sqrt (coefs[i]);
            auto* chain = i % 2 == 0 ? first : second;
            auto& size = i % 2 == 0 ? numFirst : numSecond;
            chain[size++] = (1.0 - r) / (1.0 + r);
            chain[size++] = (1.0 + r) / (1.0 - r);
        }

        // A plain insertion sort: std::sort on these short arrays makes GCC 13 warn about
        // an out-of-bounds read that cannot happen (its 16-element fast path).
        const auto sortAscending = [] (double* values, int size) noexcept
        {
            for (int i = 1; i < size; ++i)
                for (int j = i; j > 0 && values[j] < values[j - 1]; --j)
                    std::swap (values[j], values[j - 1]);
        };

        sortAscending (first, numFirst);
        sortAscending (second, numSecond);
    }

    /** Sections y[n] = c (x[n] - y[n-1]) + x[n-1] in two chains for each channel of a pair, run
        side by side, one lane each, so that the compiler can use one vector for all four: lane 0
        is the left channel's first chain, 1 its second, 2 and 3 the same on the right. The longer
        chain's last sections run alone. */
    struct AllpassChains
    {
        float coef[maxAllpass][allpassLanes] = {};
        int together = 0, alone = 0, aloneLane = 0;

        void set (const double* first, int numFirst, const double* second, int numSecond) noexcept
        {
            together = std::min (numFirst, numSecond);
            alone = std::max (numFirst, numSecond) - together;
            aloneLane = numFirst >= numSecond ? 0 : 1;

            for (int j = 0; j < maxAllpass; ++j)
                for (int l = 0; l < allpassLanes; ++l)
                    coef[j][l] = static_cast<float> (l % 2 == 0 ? (j < numFirst ? first[j] : 0.0)
                                                                : (j < numSecond ? second[j] : 0.0));
        }

        /** One sample through every lane: v in, v out. The state is x[n-1] for every section and
            lane, then y[n-1] for every section and lane. */
        void run (float* state, float* v) const noexcept
        {
            auto* x1 = state;
            auto* y1 = state + maxAllpass * allpassLanes;

            for (int j = 0; j < together; ++j)
            {
                for (int l = 0; l < allpassLanes; ++l)
                {
                    const auto at = j * allpassLanes + l;
                    const auto out = coef[j][l] * (v[l] - y1[at]) + x1[at];
                    x1[at] = v[l];
                    y1[at] = out;
                    v[l] = out;
                }
            }

            for (int j = together; j < together + alone; ++j)
            {
                for (int l = aloneLane; l < allpassLanes; l += 2)
                {
                    const auto at = j * allpassLanes + l;
                    const auto out = coef[j][l] * (v[l] - y1[at]) + x1[at];
                    x1[at] = v[l];
                    y1[at] = out;
                    v[l] = out;
                }
            }
        }
    };
} // namespace

//==============================================================================
struct Engine::Impl
{
    void prepare (double newSampleRate, int newNumChannels)
    {
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;

        // Below 44.1 kHz the 20 kHz top of the range does not fit under Nyquist, so the top
        // of the range (and with it the point where the band opens into a shelf) scales
        // down with the sample rate. The edges keep the positions relative to Nyquist that
        // they can have at 44.1 kHz, where the section design is known to be well behaved.
        rangeScale = std::min (1.0, sampleRate / fullRangeRate);
        numChannels = std::max (1, newNumChannels);
        ticksEvery = std::max (1, static_cast<int> (std::lround (sampleRate / controlRateHz)));

        designer.prepare (sampleRate);
        smoothingCoef = 1.0 - std::exp (-ticksEvery / (smoothingTime * sampleRate));
        outputGain.epsilon = 1.0e-7;
        bypassStep = 1.0 / std::max (1.0, bypassFadeTime * sampleRate);

        const auto perChannel = static_cast<size_t> (numChannels);
        const auto perTick = static_cast<size_t> (ticksEvery);
        state1.assign (numSections * perChannel, 0.0f);
        state2.assign (numSections * perChannel, 0.0f);
        air.assign (perChannel * perTick, 0.0f);
        band.assign (perChannel * perTick, 0.0f);
        crushGain.assign (perTick, 0.0f);
        prepareCrush();
        crushState.assign (static_cast<size_t> ((numChannels + 1) / 2) * crushPairStates, 0.0f);
        crushHighPass.assign (2 * perChannel, 0.0f);
        crushPower.assign (perTick, 0.0f);
        coefRamp.assign (numCoefs * perTick, 0.0f);
        a1Ramp.assign ((numSections + numSheenSections) * perTick, 0.0f);

        prepareSmooth();
        prepareSheen();
        sheenState.assign (static_cast<size_t> ((numChannels + 1) / 2) * sheenPairStates, 0.0f);
        sheenLift1.assign (numSections * perChannel, 0.0f);
        sheenLift2.assign (numSections * perChannel, 0.0f);
        sheenAir.assign (perChannel * perTick, 0.0f);
        sheenScale.assign (perTick, 0.0f);
        bandState1.assign (numBands * perChannel, 0.0f);
        bandState2.assign (numBands * perChannel, 0.0f);
        bandEnergy.assign (numBands * perChannel, 0.0f);
        bodyState1.assign (perChannel, 0.0f);
        bodyState2.assign (perChannel, 0.0f);
        bodyEnergy.assign (perChannel, 0.0f);
        skirtState.assign (perChannel, 0.0f);

        auditionState.assign (perChannel * auditionStates, 0.0f);

        prepareMeter();
        meterState.assign (static_cast<size_t> (meterPairs) * meterPairStates, 0.0f);
        meterSums.assign (static_cast<size_t> (meterPairs) * 4, 0.0f);

        setTargets ({});
        reset();
    }

    /** Clears the audio state and makes the parameters take effect at once: the current
        targets now, and whatever the next setParams call brings. */
    void reset() noexcept
    {
        crushOn = crushWanted;
        clearSignalState();
        countdown = 0;
        snapToTargets();
        snapNextParams = true;
    }

    void setCrush (bool enabled) noexcept
    {
        crushWanted = enabled;
    }

    void setParams (const EngineParams& p) noexcept
    {
        setTargets (p);

        if (snapNextParams)
        {
            snapToTargets();
            snapNextParams = false;
        }
    }

    void process (float* const* io, int channels, int numSamples) noexcept
    {
        channels = std::min (channels, numChannels);

        if (channels <= 0)
            return;

        for (int done = 0; done < numSamples;)
        {
            if (countdown == 0)
            {
                controlTick (channels);
                countdown = ticksEvery;
            }

            const auto length = std::min (countdown, numSamples - done);
            segment (io, channels, done, length);
            countdown -= length;
            done += length;
        }
    }

    void setMeteringEnabled (bool enabled) noexcept
    {
        meterWanted.store (enabled, std::memory_order_relaxed);

        // The audio thread clears the meter within a control period. Should it not be
        // running just now, this keeps an old reading from being shown when the meter is
        // switched on again.
        if (! enabled)
            meterReading.store (meterNothing, std::memory_order_relaxed);
    }

    Metering getMetering() const noexcept
    {
        Metering result;
        const auto bits = meterReading.load (std::memory_order_relaxed);

        if (bits != meterNothing && meterWanted.load (std::memory_order_relaxed))
        {
            std::memcpy (&result.airVersusPinkDb, &bits, sizeof (bits));
            const auto heldBits = heldBackReading.load (std::memory_order_relaxed);
            std::memcpy (&result.smoothHeldBackDb, &heldBits, sizeof (heldBits));
            result.active = true;
        }

        return result;
    }

private:
    void setTargets (const EngineParams& p) noexcept
    {
        const auto finiteOr = [] (float value, double fallback)
        {
            return std::isfinite (value) ? static_cast<double> (value) : fallback;
        };

        const auto low = juce::jlimit (lowMinHz, lowMaxHz, finiteOr (p.lowHz, 6000.0));
        const auto high = juce::jlimit (std::min (low * minEdgeRatio, highMaxHz), highMaxHz,
                                        juce::jlimit (highMinHz, highMaxHz, finiteOr (p.highHz, highMaxHz)));

        amount.target     = juce::jlimit (0.0, 1.0, finiteOr (p.creme, 0.0));
        lowLog2.target    = std::log2 (low);
        highLog2.target   = std::log2 (high);
        closed.target     = closure (std::min (high, highMaxHz * rangeScale) / rangeScale);
        mix.target        = juce::jlimit (0.0, 1.0, finiteOr (p.mix, 1.0));
        outputGain.target = std::pow (10.0, juce::jlimit (-120.0, 24.0, finiteOr (p.outputDb, 0.0)) / 20.0);
        dryLevel.target   = p.delta ? 0.0 : 1.0;
        smoothDepth.target = p.smooth ? 1.0 : 0.0;
        bypassTarget      = p.bypassed ? 1.0 : 0.0;
    }

    void snapToTargets() noexcept
    {
        for (auto* s : { &amount, &lowLog2, &highLog2, &closed, &mix, &outputGain, &dryLevel, &smoothDepth })
            s->snap();

        bypassPosition = bypassTarget;
        computeCoefs (current);
        ramping = false;
        liftKnown = false;
        crushPinkKnown = false;
    }

    void clearSignalState() noexcept
    {
        std::fill (state1.begin(), state1.end(), 0.0f);
        std::fill (state2.begin(), state2.end(), 0.0f);
        clearCrush();
        clearSmooth();
        clearSheen();
        clearAudition();
        clearMeter();
    }

    /** The sheen as it is before it has heard anything. */
    void clearSheen() noexcept
    {
        for (auto* states : { &sheenState, &sheenLift1, &sheenLift2, &sheenAir })
            std::fill (states->begin(), states->end(), 0.0f);
    }

    void clearAudition() noexcept
    {
        std::fill (auditionState.begin(), auditionState.end(), 0.0f);
        auditioning = false;
    }

    /** Smooth as it is before it has heard anything. */
    void clearSmooth() noexcept
    {
        for (auto* states : { &bandState1, &bandState2, &bandEnergy, &bodyState1, &bodyState2, &bodyEnergy, &skirtState })
            std::fill (states->begin(), states->end(), 0.0f);

        skirtCut = 0.0;
        skirtWeight = skirtWeightTarget = skirtWeightStep = 0.0f;
        skirtRunning = false;

        for (int b = 0; b < numBands; ++b)
        {
            bandLevel[b] = withheld[b] = curve[b] = 0.0;
            floorFor[b] = dryFloor;
            bandWeight[b] = bandWeightTarget[b] = bandWeightStep[b] = 0.0f;
            bandLowWeight[b] = bandLowWeightTarget[b] = bandLowWeightStep[b] = 0.0f;
            cut[b] = 0.0;
            ceilingCount[b] = 0;
            quick1[b] = quick[b] = recentPower[b] = 0.0;
            own[b] = dbPerNeper * std::log (levelFloor);
            risenTicks[b] = acquireTicks[b] = 0;
            armed[b] = true;
            ceilingLevel[b] = middleLevel[b] = 0.0;
        }

        balanceLevel = balanceSlow = balance = bodyPower = 0.0;
        heldBackDb = 0.0;
        hissShared = 0.0;
        bodyLevel = body = 0.0;
        plainGain = plainGainTarget = 1.0f;
        plainGainStep = 0.0f;
        bandLowPass = false;
        liftKnown = false;
    }

    //==============================================================================
    // The crush

    /** Everything about the crush that depends only on the sample rate: the 90-degree pair and the time constants. */
    void prepareCrush() noexcept
    {
        const auto lowTan = std::tan (pi * std::min (splitterLowHz, 0.05 * sampleRate) / sampleRate);
        const auto highTan = std::tan (pi * std::min (splitterHighHz, sheenTopRatio * sampleRate) / sampleRate);
        const auto centre = std::sqrt (lowTan * highTan);
        double first[maxAllpass] = {}, second[maxAllpass] = {};
        phaseSplitterPoles (splitterCount, highTan / lowTan, first, second);

        for (auto* poles : { first, second })
            for (int i = 0; i < maxAllpass; ++i)
                poles[i] = (centre * poles[i] - 1.0) / (centre * poles[i] + 1.0);

        crushChains.set (first, splitterCount + 1, second, splitterCount);

        crushAttackCoef = 1.0 - std::exp (-1.0 / (crushAttack * sampleRate));
        crushThreshold = std::pow (10.0, crushThresholdDb / 10.0);
        crushSmoothReleaseCoef = 1.0 - std::exp (-1.0 / (crushSmoothRelease * sampleRate));
        crushSmoothThreshold = std::pow (10.0, crushSmoothThresholdDb / 10.0);
        crushReleaseCoef = 1.0 - std::exp (-1.0 / (crushRelease * sampleRate));
        crushGainCoef = 1.0 - std::exp (-1.0 / (crushGainTime * sampleRate));
        crushRiseLoudCoef = 1.0 - std::exp (-1.0 / (crushRiseLoud * sampleRate));
        crushRiseQuietCoef = 1.0 - std::exp (-1.0 / (crushRiseQuiet * sampleRate));
        crushFallCoef = 1.0 - std::exp (-1.0 / (crushFall * sampleRate));
        crushSteadyCoef = 1.0 - std::exp (-1.0 / (crushSteadyTime * sampleRate));
        crushLongCoef = 1.0 - std::exp (-1.0 / (crushLongTime * sampleRate));
        crushMakeup = std::pow (10.0, crushMakeupDb / 20.0);
        crushAcquireSamples = static_cast<int> (std::lround (crushAcquireTime * sampleRate));
        crushRangeKnown = false;
        crushPinkKnown = false;
    }

    /** The crush as it is before it has heard anything: no gain reduction, no levels. */
    void clearCrush() noexcept
    {
        std::fill (crushState.begin(), crushState.end(), 0.0f);
        std::fill (crushHighPass.begin(), crushHighPass.end(), 0.0f);
        crushAverage1 = crushAverage = crushQuick = crushSteady1 = crushSteady = 0.0;
        crushGain1 = crushGain2 = 1.0;
        crushQuickSmooth = 0.0;
        crushGuard = crushGuardTarget = crushGuardStep = 0.0f;
        crushSmoothing = false;
        crushSmoothGain1 = crushSmoothGain2 = 1.0;
        crushRecent = crushLong = 0.0;
        crushSum = crushHeardSum = crushPlainSum = 0.0;
        crushCount = 0;
        crushIn = crushOut = crushPlainOut = 0.0;

        crushListening = false;
        crushAcquire = crushAcquireSamples;
        crushMoving = 0;
        crushAmount = -1.0;
    }

    /** The averaging of the quick level for the range as it stands: crushAverageBand periods of the range's
        equivalent bandwidth for a pink spectrum, (ln (top / low))^2 / (1 / low - 1 / top). */
    void designCrushAverage() noexcept
    {
        const auto low = std::min (std::exp2 (lowLog2.b), lowMaxHz * rangeScale);
        const auto high = std::max (std::min (std::exp2 (highLog2.b), highMaxHz * rangeScale), minEdgeRatio * low);
        const auto top = std::max (std::min ({ high, crushTopHz, 0.45 * sampleRate }), minEdgeRatio * low);
        const auto ratio = std::log (top / low);
        const auto bandwidth = ratio * ratio / (1.0 / low - 1.0 / top);
        const auto time = juce::jlimit (crushAverageMin, crushAverageMax, crushAverageBand / bandwidth);
        crushAverageCoef = 1.0 - std::exp (-1.0 / (0.5 * time * sampleRate));
        crushHighPassG = static_cast<float> (std::tan (pi * std::min (crushHighPassRatio * low, 0.45 * sampleRate) / sampleRate));

        crushLowLog2 = lowLog2.b;
        crushHighLog2 = highLog2.b;
        crushRangeKnown = true;
    }

    /** Once per control period: the averaging for the range, the band's scale for the coming period, and what the
        crush leaves of the power added lately (for Smooth). When the knob comes up from 0 the crush starts afresh:
        its recent level follows the band up at once (the acquisition). A move of the knob alone changes next to
        nothing it hears (the band is over what a pink balance leaves in it), so the crush keeps working while the
        knob moves or is automated. A move of the range changes the band itself on a track that is not pink-balanced:
        while it moves, the recent level follows the band up quickly (in crushRiseQuiet), so that a band that has
        really grown is soon its new level, while a hit during the move is still crushed. */
    void crushControl() noexcept
    {
        if (! (crushRangeKnown && same (lowLog2.b, crushLowLog2) && same (highLog2.b, crushHighLog2)))
        {
            designCrushAverage();
            crushMoving = crushAcquireSamples;
        }

        if (! same (amount.b, crushAmount))
        {
            if (! crushListening)
                crushAcquire = crushAcquireSamples;

            crushAmount = amount.b;
        }

        if (crushCount > 0)
        {
            crushIn += ceilingCoef * (crushSum / crushCount - crushIn);
            crushOut += ceilingCoef * (crushHeardSum / crushCount - crushOut);
            crushPlainOut += ceilingCoef * (crushPlainSum / crushCount - crushPlainOut);
        }

        // decayed below -300 dB: cleared rather than left to turn into denormals
        for (auto* state : { &crushAverage1, &crushAverage, &crushQuick, &crushQuickSmooth, &crushSteady1, &crushSteady, &crushRecent, &crushLong,
                             &crushIn, &crushOut, &crushPlainOut })
            if (*state < 1.0e-30)
                *state = 0.0;

        crushSum = crushHeardSum = crushPlainSum = 0.0;
        crushCount = 0;

        // The band in the band's own units: what is added over what a pink balance of unit level adds through the
        // lift as it stands at the end of the coming period, so that a move of the knob or of the range is not heard
        // as a change of the music (on a pink balance it changes nothing at all). Worked out again only while the
        // sections move. With the knob at 0 there is no band to hear: the levels wait as they are.
        if (ramping || ! crushPinkKnown)
        {
            crushPink = pinkAddedOf (ramping ? target : current);
            crushPinkKnown = ! ramping;
        }

        const auto span = std::expm1 ((std::log (10.0) / 20.0) * liftDbFor (amount.b));
        crushListening = span >= crushSpanLeast && crushPink > crushPinkLeast;
        crushScale = crushListening ? 1.0 / crushPink : 0.0;
    }

    /** What the crush leaves of the power added lately: the mix and this are what Smooth's ceiling is on. */
    double crushPowerGain() const noexcept
    {
        return crushIn > 1.0e-30 ? crushOut / crushIn : crushMakeup * crushMakeup;
    }

    /** The crush on everything added (in `air`, after Smooth), channel by channel: what it takes away, (1 - gain)
        times what is added, is high-passed first, so that the lift's skirt under the range (which adds a little
        phase and next to no level, over all the low end) is neither turned down nor moved: there, taking part of it
        away would leave a little of its phase without its lift, and the output a little under the input. (Smooth's
        own cuts are worked out against that phase, and its plain gain is exact in the range, as it has to be for
        its pink ceiling: they stay as they were.) */
    void crushApply (int channels, int length) noexcept
    {
        const auto perTick = static_cast<size_t> (ticksEvery);
        const auto count = static_cast<size_t> (length);
        const auto g = crushHighPassG;
        const auto c1 = 1.0f / (1.0f + g * (g + butterworthK2)), c2 = g * c1;

        for (int channel = 0; channel < channels; ++channel)
        {
            const auto ch = static_cast<size_t> (channel);
            auto* added = air.data() + ch * perTick;
            auto s1 = crushHighPass[2 * ch], s2 = crushHighPass[2 * ch + 1];

            for (size_t j = 0; j < count; ++j)
            {
                const auto in = added[j];
                const auto v3 = in - s2;
                const auto v1 = c1 * s1 + c2 * v3;
                const auto v2 = s2 + g * v1;
                s1 = 2.0f * v1 - s1;
                s2 = 2.0f * v2 - s2;
                added[j] = in - (1.0f - crushGain[j]) * (in - butterworthK2 * v1 - v2);
            }

            crushHighPass[2 * ch] = s1;
            crushHighPass[2 * ch + 1] = s2;
        }
    }

    /** The crush's gain for one segment: for every sample in crushGain (the makeup included), from the band of
        every channel (in `band`, written by liftChannel). */
    void crushSegment (int channels, int length) noexcept
    {
        const auto perTick = static_cast<size_t> (ticksEvery);
        const auto count = static_cast<size_t> (length);

        if (! crushListening || ! crushOn)
        {
            std::fill (crushGain.begin(), crushGain.begin() + length, crushOn ? static_cast<float> (crushMakeup) : 1.0f);
            return;
        }

        std::fill (crushPower.begin(), crushPower.begin() + length, 0.0f);

        // The analytic signal of every channel's band: a pair of channels at a time, four all-pass chains side by side.
        for (int first = 0; first < channels; first += 2)
        {
            const auto pair = static_cast<size_t> (first / 2);
            const auto stereo = first + 1 < channels;
            const auto* left = band.data() + static_cast<size_t> (first) * perTick;
            const auto* right = stereo ? left + perTick : left;
            auto* state = crushState.data() + pair * crushPairStates;

            for (size_t j = 0; j < count; ++j)
            {
                float v[allpassLanes] = { left[j], left[j], stereo ? right[j] : 0.0f, stereo ? right[j] : 0.0f };
                crushChains.run (state, v);
                crushPower[j] += (v[0] * v[0] + v[1] * v[1]) + (v[2] * v[2] + v[3] * v[3]);
            }
        }

        // One gain for all the channels.
        const auto scale = crushScale / channels;
        const auto kneeStart = std::pow (10.0, -0.05 * crushKneeDb);    // half the knee under the threshold
        const auto halfKnee = 0.5 * crushKneeDb;
        auto average1 = crushAverage1, average = crushAverage, quickLevel = crushQuick, steady1 = crushSteady1, steady = crushSteady;
        auto recent = crushRecent, longTerm = crushLong, gain1 = crushGain1, gain2 = crushGain2;
        auto sum = crushSum, heardSum = crushHeardSum, plainSum = crushPlainSum;
        const auto quietSpan = 1.0 / (1.0 - crushQuiet);
        const auto* depthRamp = coefRamp.data() + static_cast<size_t> (crushDepthIndex) * perTick;
        const auto* smoothRamp = coefRamp.data() + static_cast<size_t> (depthIndex) * perTick;

        // Smooth's limiter runs while Smooth is (at all) on (decided once per control period); otherwise it waits on
        // the crush's own levels and gain, so that it starts from them.
        const auto smoothing = crushSmoothing;
        auto quickSmooth = smoothing ? crushQuickSmooth : quickLevel;
        auto guard = crushGuard;
        auto smooth1 = smoothing ? crushSmoothGain1 : gain1, smooth2 = smoothing ? crushSmoothGain2 : gain2;

        for (size_t j = 0; j < count; ++j)
        {
            const auto p = static_cast<double> (crushPower[j]) * scale;

            // the quick level: averaged, then held (quickly up, slowly down); everything here is smooth, so that
            // working it out at the sample rate does not fold anything back into the gain
            average1 += crushAverageCoef * (p - average1);
            average += crushAverageCoef * (average1 - average);
            quickLevel += (average > quickLevel ? crushAttackCoef : crushReleaseCoef) * (average - quickLevel);

            // the steady level, its long-term level, and the recent level that follows it: up slowly while the band
            // is loud against its long-term level, quickly while it is quiet; down quickly
            steady1 += crushSteadyCoef * (p - steady1);
            steady += crushSteadyCoef * (steady1 - steady);
            longTerm += crushLongCoef * (steady - longTerm);

            if (crushAcquire > 0)   // a start: what the crush heard so far is not this band
            {
                --crushAcquire;
                recent = std::max (recent, average);
            }

            auto moving = false;    // the range moves: up quickly, as for a quiet band

            if (crushMoving > 0)
            {
                --crushMoving;
                moving = true;
            }

            if (steady > recent)
            {
                const auto t = moving ? 0.0 : juce::jlimit (0.0, 1.0, (steady / (longTerm + crushFloor) - crushQuiet) * quietSpan);
                recent += (crushRiseQuietCoef + t * t * (3.0 - 2.0 * t) * (crushRiseLoudCoef - crushRiseQuietCoef)) * (steady - recent);
            }
            else
            {
                recent += crushFallCoef * (steady - recent);
            }

            // the reduction: a limiter over the threshold, through the soft knee, of which the knob's depth is taken
            const auto depth = static_cast<double> (ramping ? depthRamp[j] : current[crushDepthIndex]);
            const auto ratio = quickLevel / ((recent + crushFloor) * crushThreshold);
            auto reduction = 0.0, gain = 1.0;

            if (ratio > kneeStart)
            {
                const auto over = dbPerNeper * std::log (ratio);
                reduction = depth * std::min (over < halfKnee ? (over + halfKnee) * (over + halfKnee) / (2.0 * crushKneeDb) : over, crushMostDb);
                gain = std::pow (10.0, -0.05 * reduction);
            }

            gain1 += crushGainCoef * (gain - gain1);
            gain2 += crushGainCoef * (gain1 - gain2);
            const auto plain = crushMakeup * gain2;
            auto heard = plain;

            if (smoothing)
            {
                // Smooth's limiter: its own quick level, which lets go faster, limited from a lower threshold, never
                // less than the crush itself takes; blended in with Smooth's depth, and never more than the crush gives.
                quickSmooth += (average > quickSmooth ? crushAttackCoef : crushSmoothReleaseCoef) * (average - quickSmooth);
                const auto ratioSmooth = quickSmooth / ((recent + crushFloor) * crushSmoothThreshold);
                auto most = reduction;

                if (ratioSmooth > kneeStart)
                {
                    const auto over = dbPerNeper * std::log (ratioSmooth);
                    most = std::max (most, crushSmoothRatio * std::min (over < halfKnee ? (over + halfKnee) * (over + halfKnee) / (2.0 * crushKneeDb) : over, crushMostDb));
                }

                const auto smoothGain = most > reduction ? std::pow (10.0, -0.05 * most) : gain;
                smooth1 += crushGainCoef * (smoothGain - smooth1);
                smooth2 += crushGainCoef * (smooth1 - smooth2);
                guard += crushGuardStep;
                const auto share = static_cast<double> (ramping ? smoothRamp[j] : current[depthIndex]) * static_cast<double> (guard);
                heard = crushMakeup * (gain2 + share * (std::min (smooth2, gain2) - gain2));
            }

            crushGain[j] = static_cast<float> (heard);
            sum += p;
            heardSum += p * heard * heard;
            plainSum += p * plain * plain;
        }

        crushQuickSmooth = smoothing ? quickSmooth : quickLevel;
        crushGuard = guard;
        crushSmoothGain1 = smoothing ? smooth1 : gain1;
        crushSmoothGain2 = smoothing ? smooth2 : gain2;
        crushPlainSum = plainSum;

        crushAverage1 = average1;
        crushAverage = average;
        crushQuick = quickLevel;
        crushSteady1 = steady1;
        crushSteady = steady;
        crushRecent = recent;
        crushLong = longTerm;
        crushGain1 = gain1;
        crushGain2 = gain2;
        crushSum = sum;
        crushHeardSum = heardSum;
        crushCount += length;
    }

    /** Everything about Smooth that depends only on the sample rate: the bands, what a
        pink spectrum (equal power per octave, up to 20 kHz) leaves in each of them for a
        given lift, the same for the body filter, and how much of each band is heard on
        its neighbours' centres. */
    void prepareSmooth() noexcept
    {
        const auto gridTop = std::min (liftGridTopHz, 0.49 * sampleRate);
        const auto gridStep = std::log (2.0) / liftGridPerOctave;
        BandDesign designs[numBands];

        for (int b = 0; b < numBands; ++b)
        {
            const auto centre = b == numBands - 1 ? topListenerHz : firstBandHz * std::exp2 ((b - 1) / 3.0);
            bandOn[b] = centre <= topBandRatio * sampleRate;
            centreTan[b] = 1.0;
            bandDesign[b] = {};
            bandG[b] = bandC1[b] = bandC2[b] = bandHeld[b] = bandHeard1[b] = bandHeard3[b] = 0.0f;

            if (! bandOn[b])    // all its coefficients are zero: it stays silent and costs nothing more
                continue;

            designs[b] = designBand (centre, bandQ, sampleRate);
            bandDesign[b] = designs[b];
            setBandCoefs (designs[b], bandG[b], bandC1[b], bandC2[b], bandHeard1[b], bandHeard3[b]);
            bandHeld[b] = static_cast<float> (designs[b].k);
            centreTan[b] = std::tan (pi * centre / sampleRate);
        }

        for (int b = 0; b < numBands; ++b)
        {
            bandCentre[b] = b == numBands - 1 ? topListenerHz : firstBandHz * std::exp2 ((b - 1) / 3.0);
            bandPink[b] = 0.0;
            voicingShape[b] = 1.0 - knee (std::log (bandCentre[b] / voicingFullHz) / std::log (voicingEndHz / voicingFullHz), 0.0, 1.0);
        }

        for (int m = 0; m < liftGridSize; ++m)
        {
            gridTan[m] = std::tan (pi * gridTop * std::exp2 (-m / static_cast<double> (liftGridPerOctave)) / sampleRate);
            const auto weight = gridStep * (m == 0 || m == liftGridSize - 1 ? 0.5 : 1.0);

            for (int b = 0; b < numBands; ++b)
            {
                liftWeights[b][m] = bandOn[b] ? weight * designs[b].heardPower (gridTan[m]) : 0.0;
                bandPink[b] += liftWeights[b][m];
            }
        }

        // The bank's cuts multiply (see the header): each band is solved on bandPoints frequencies around its centre,
        // so here is every band's held output on those; and for the partial fractions each band's pole (in its own
        // variable), the residue of its own unit cut there, and every other band's held output on that pole.
        for (int i = 0; i < numBands; ++i)
        {
            for (int m = 0; m < bandPoints; ++m)
            {
                const auto offset = pointSpread * (2.0 * m / (bandPoints - 1.0) - 1.0);
                pointTan[i][m] = std::tan (pi * std::min (bandCentre[i] * std::exp2 (offset), 0.47 * sampleRate) / sampleRate);

                for (int k = 0; k < numBands; ++k)
                {
                    heldRe[i][k][m] = heldIm[i][k][m] = 0.0;

                    if (bandOn[i] && bandOn[k])
                        designs[k].held (pointTan[i][m], heldRe[i][k][m], heldIm[i][k][m]);
                }
            }

            bandDamping[i] = bandOn[i] ? designs[i].k : 1.0;
            poleRe[i] = -0.5 * bandDamping[i];
            poleIm[i] = std::sqrt (std::max (1.0 - 0.25 * bandDamping[i] * bandDamping[i], 1.0e-4));
            residueRe[i] = -0.5 * bandDamping[i];
            residueIm[i] = -0.25 * bandDamping[i] * bandDamping[i] / poleIm[i];

            for (int j = 0; j < numBands; ++j)
            {
                poleHeldRe[i][j] = poleHeldIm[i][j] = 0.0;

                if (i == j || ! (bandOn[i] && bandOn[j]))
                    continue;

                // band j's k s / (s^2 + k s + 1) on s = band i's pole, in band j's variable
                const auto ratio = designs[i].g / designs[j].g;
                const auto sr = ratio * poleRe[i], si = ratio * poleIm[i], kj = designs[j].k;
                const auto dr = sr * sr - si * si + kj * sr + 1.0, di = 2.0 * sr * si + kj * si;
                const auto scale = kj / (dr * dr + di * di);
                poleHeldRe[i][j] = (sr * dr + si * di) * scale;
                poleHeldIm[i][j] = (si * dr - sr * di) * scale;
            }
        }

        // What a unit pink level in each third octave (the lowest takes all below it, the highest all above) leaves
        // in each band's detector, and its inverse: what each third octave holds by itself, from the bands' readings.
        {
            double leaves[numBands][numBands] = {};
            const auto bottom = meterBottomHz;
            const auto points = std::max (1, static_cast<int> (std::ceil (std::log2 (gridTop / bottom) * unmixGridPerOctave)));
            const auto width = std::log (gridTop / bottom) / points;

            for (int p = 0; p < points; ++p)
            {
                const auto frequency = bottom * std::exp ((p + 0.5) * width);
                const auto tangent = std::tan (pi * frequency / sampleRate);
                int third = 0;

                while (third + 1 < numBands && bandOn[third + 1] && frequency * frequency >= bandCentre[third] * bandCentre[third + 1])
                    ++third;

                for (int b = 0; b < numBands; ++b)
                    if (bandOn[b])
                        leaves[b][third] += width * designs[b].heardPower (tangent);
            }

            for (int b = 0; b < numBands; ++b)
                if (! bandOn[b])
                    leaves[b][b] = 1.0;

            if (! invertBands (leaves, unmixBase))
                for (int i = 0; i < numBands; ++i)
                    for (int j = 0; j < numBands; ++j)
                        unmixBase[i][j] = 0.0;      // no sharpening (see computeLift)
        }

        const auto bodyDesign = designBand (std::min (bodyHz, 0.1 * sampleRate), bodyQ, sampleRate);
        setBandCoefs (bodyDesign, bodyG, bodyC1, bodyC2, bodyHeard1, bodyHeard3);
        bodyReference = 0.0;

        for (int m = 0; m < bodyGridSize; ++m)
            bodyReference += gridStep * (m == 0 || m == bodyGridSize - 1 ? 0.5 : 1.0)
                             * bodyDesign.heardPower (std::tan (pi * gridTop * std::exp2 (-m / static_cast<double> (liftGridPerOctave)) / sampleRate));

        bandLevelCoef = 1.0 - std::exp (-ticksEvery / (bandLevelTime * sampleRate));
        bodyReleaseCoef = 1.0 - std::exp (-ticksEvery / (bodyReleaseTime * sampleRate));

        ceilingCoef = 1.0 - std::exp (-ticksEvery / (ceilingTime * sampleRate));
        ceilingTicks = std::max (1, static_cast<int> (std::lround (ceilingTime * sampleRate / ticksEvery)));
        momentTicks = std::max (2, static_cast<int> (std::lround (momentLong * sampleRate / ticksEvery)));
        middleCoef = 1.0 - std::exp (-ticksEvery / (middleTime * sampleRate));
        smoothAttackCoef = 1.0 - std::exp (-ticksEvery / (smoothAttack * sampleRate));
        smoothReleaseCoef = 1.0 - std::exp (-ticksEvery / (smoothRelease * sampleRate));
        hissSharedReleaseCoef = 1.0 - std::exp (-ticksEvery / (hissSharedRelease * sampleRate));
        heldBackCoef = 1.0 - std::exp (-ticksEvery / (heldBackTime * sampleRate));
        cutCoef = 1.0 - std::exp (-ticksEvery / (cutTime * sampleRate));

        // every band's quick level and its own usual level
        const auto perTick = static_cast<double> (ticksEvery);

        for (int b = 0; b < numBands; ++b)
        {
            const auto centre = b == numBands - 1 ? topListenerHz : firstBandHz * std::exp2 ((b - 1) / 3.0);
            const auto time = juce::jlimit (quickMinTime, quickMaxTime, quickBandTime * bandQ / centre);
            quickCoef[b] = 1.0 - std::exp (-perTick / (0.5 * time * sampleRate));    // two poles, half the time each
        }

        weightCoef = 1.0 - std::exp (-perTick / (weightTime * sampleRate));
        ownCoef = 1.0 - std::exp (-perTick / (ownTime * sampleRate));
        ownFastCoef = 1.0 - std::exp (-perTick / (ownFastTime * sampleRate));
        ownSnapTicks = static_cast<int> (std::lround (ownSnapTime * sampleRate / perTick));
        ownAcquireTicks = static_cast<int> (std::lround (ownAcquireTime * sampleRate / perTick));
    }

    /** Everything about the sheen that depends only on the sample rate. */
    void prepareSheen() noexcept
    {
        // The sheen: twice the sample rate below 80 kHz, the half-band filters for that, the
        // 90-degree pair for the rate it runs at, and its envelope's fall.
        sheenOversampled = sampleRate < sheenOversampleBelow;
        const auto rate = sampleRate * (sheenOversampled ? 2.0 : 1.0);

        double halfband[halfbandCount] = {}, even[maxAllpass] = {}, odd[maxAllpass] = {};
        halfbandCoefs (halfbandCount, halfbandTransition, halfband);
        int numEven = 0, numOdd = 0;

        for (int i = 0; i < halfbandCount; ++i)
            (i % 2 == 0 ? even[numEven++] : odd[numOdd++]) = halfband[i];

        halfbandChains.set (even, numEven, odd, numOdd);

        const auto lowTan = std::tan (pi * std::min (splitterLowHz, 0.05 * rate) / rate);
        const auto highTan = std::tan (pi * std::min (splitterHighHz, sheenTopRatio * rate) / rate);
        const auto centre = std::sqrt (lowTan * highTan);
        double first[maxAllpass] = {}, second[maxAllpass] = {};
        phaseSplitterPoles (splitterCount, highTan / lowTan, first, second);

        for (auto* poles : { first, second })
            for (int i = 0; i < maxAllpass; ++i)
                poles[i] = (centre * poles[i] - 1.0) / (centre * poles[i] + 1.0);

        splitterChains.set (first, splitterCount + 1, second, splitterCount);
        sheenKeep = static_cast<float> (std::exp (-2.0 / (sheenEnvelopeTime * rate)));
    }

    /** The filter's coefficients as the audio loop uses them. Both outputs are
        c1 * v1 + c3 * v3 in the filter's own variables (v1 the band-pass integrator's
        output, v3 the input minus the low-pass state): the high-pass is v3 - (g + k) v1. */
    static void setBandCoefs (const BandDesign& band, float& g, float& c1, float& c2, float& heard1, float& heard3) noexcept
    {
        g = static_cast<float> (band.g);
        c1 = static_cast<float> (1.0 / (1.0 + band.g * (band.g + band.k)));
        c2 = static_cast<float> (band.g / (1.0 + band.g * (band.g + band.k)));
        heard1 = static_cast<float> (band.beta - band.alpha * (band.g + band.k));
        heard3 = static_cast<float> (band.alpha);
    }

    /** What the lift, as the sections in `current` make it, means for every band:
        bandLift, the band's mean square for a unit pink spectrum after the lift (band
        levels divided by it are levels of the input), and bandMost, the largest part of
        the lift the band may withhold (see mostWithheldFor). */
    /** What the lift as the sections in `coefs` make it adds, H - 1, at one frequency (tan (pi f / sr)): built up
        section by section, so it is never the difference of two nearly equal numbers. */
    static void addedAt (const float* coefs, double tangent, double& real, double& imaginary) noexcept
    {
        real = imaginary = 0.0;

        for (int q = 0; q < numSections; ++q)
        {
            const auto x = tangent / static_cast<double> (coefs[4 * q]);
            const auto k = static_cast<double> (coefs[4 * q + 1]);
            const auto numeratorReal = -static_cast<double> (coefs[4 * q + 2]) * x * x;
            const auto numeratorImaginary = static_cast<double> (coefs[4 * q + 3]) * x;
            const auto denominatorReal = 1.0 - x * x;
            const auto denominatorImaginary = k * x;
            const auto scale = 1.0 / (denominatorReal * denominatorReal + denominatorImaginary * denominatorImaginary);
            const auto sectionReal = (numeratorReal * denominatorReal + numeratorImaginary * denominatorImaginary) * scale;
            const auto sectionImaginary = (numeratorImaginary * denominatorReal - numeratorReal * denominatorImaginary) * scale;
            const auto nextReal = real + sectionReal + real * sectionReal - imaginary * sectionImaginary;
            imaginary = imaginary + sectionImaginary + real * sectionImaginary + imaginary * sectionReal;
            real = nextReal;
        }
    }

    /** What a pink balance (equal power per octave) of unit level leaves in what the lift as the sections in
        `coefs` make it adds: the trapezoidal rule over the lift's grid (the same as the bank's references). */
    double pinkAddedOf (const float* coefs) const noexcept
    {
        const auto gridStep = std::log (2.0) / liftGridPerOctave;
        auto sum = 0.0;

        for (int m = 0; m < liftGridSize; ++m)
        {
            double real, imaginary;
            addedAt (coefs, gridTan[m], real, imaginary);
            sum += gridStep * (m == 0 || m == liftGridSize - 1 ? 0.5 : 1.0) * (real * real + imaginary * imaginary);
        }

        return sum;
    }

    void computeLift() noexcept
    {
        for (int b = 0; b < numBands; ++b)
            bandLift[b] = pointReal[b] = pointPower[b] = 0.0;

        for (int m = 0; m < liftGridSize; ++m)
        {
            double real, imaginary;
            addedAt (current, gridTan[m], real, imaginary);
            const auto size2 = real * real + imaginary * imaginary;

            for (int b = 0; b < numBands; ++b)
                bandLift[b] += liftWeights[b][m] * size2;
        }

        for (int b = 0; b < numBands; ++b)
        {
            if (! bandOn[b])
                continue;

            for (int m = 0; m < bandPoints; ++m)
            {
                addedAt (current, pointTan[b][m], addedRe[b][m], addedIm[b][m]);
                pointReal[b] += addedRe[b][m] / bandPoints;
                pointPower[b] += (addedRe[b][m] * addedRe[b][m] + addedIm[b][m] * addedIm[b][m]) / bandPoints;
            }
        }

        // The sharpening of the ceiling's levels: a third octave's own level is the inverse of the overlap on the
        // bands' powers, over the same on what a pink balance leaves in them (so a pink balance reads the same with
        // it as without). Not where the lift adds next to nothing (there is nothing to read there).
        for (int j = 0; j < numBands; ++j)
        {
            auto pink = 0.0;

            for (int b = 0; b < numBands; ++b)
                pink += unmixBase[j][b] * bandLift[b];

            const auto usable = bandOn[j] && bandPink[j] > 0.0 && pink * bandPink[j] > unmixBlind * bandLift[j] && bandLift[j] > 1.0e-30;

            for (int b = 0; b < numBands; ++b)
                unmix[j][b] = usable ? unmixBase[j][b] * bandLift[b] / pink : (j == b ? 1.0 : 0.0);
        }

        // The skirt: a one-pole low-pass, 1 / (1 + j t / g), on the sheen's high-pass corner as the lift stands; on
        // every band's frequencies, and on its own (skirtPointRatio x its corner, where the lift's skirt is), with what
        // the lift adds there and every band's held output there.
        skirtG = current[sheenHighPassIndex];
        const auto g = static_cast<double> (skirtG);
        const auto lowPassAt = [g] (double tangent, double& real, double& imaginary)
        {
            const auto x = tangent / g, scale = 1.0 / (1.0 + x * x);
            real = scale;
            imaginary = -x * scale;
        };

        for (int b = 0; b < numBands; ++b)
            for (int m = 0; m < bandPoints; ++m)
                lowPassAt (pointTan[b][m], skirtAtRe[b][m], skirtAtIm[b][m]);

        const auto corner = std::atan (g);

        for (int m = 0; m < skirtPoints; ++m)
        {
            const auto tangent = std::tan (std::min (skirtPointRatio[m] * corner, 0.47 * pi));
            lowPassAt (tangent, skirtLowRe[m], skirtLowIm[m]);
            addedAt (current, tangent, skirtAddedRe[m], skirtAddedIm[m]);

            for (int b = 0; b < numBands; ++b)
            {
                skirtHeldRe[b][m] = skirtHeldIm[b][m] = 0.0;

                if (bandOn[b])
                    bandDesign[b].held (tangent, skirtHeldRe[b][m], skirtHeldIm[b][m]);
            }
        }
    }

    /** Coefficients for the smoothed parameter values as they stand. */
    void computeCoefs (float* out) noexcept
    {
        const auto liftDb = liftDbFor (amount.b);
        const auto closedAmount = closed.b;

        // Below 44.1 kHz the top of the range comes down with the sample rate (see
        // rangeScale); at 44.1 kHz and above this changes nothing.
        const auto low = std::min (std::exp2 (lowLog2.b), lowMaxHz * rangeScale);
        const auto high = std::max (std::min (std::exp2 (highLog2.b), highMaxHz * rangeScale), minEdgeRatio * low);

        AnalogSection sections[numSections];
        makeAnalogSections (liftDb, low, high, closedAmount, sections);

        const double lifts[numSections] = { (1.0 - closedAmount) * liftDb, closedAmount * liftDb, closedAmount * liftDb };

        for (int q = 0; q < numSections; ++q)
        {
            auto c = designer.design (sections[q]);

            if (same (lifts[q], 0.0))   // a section with nothing to do adds exactly nothing
                c.alpha = c.beta = 0.0;

            out[4 * q]     = static_cast<float> (c.g);
            out[4 * q + 1] = static_cast<float> (c.k);
            out[4 * q + 2] = static_cast<float> (c.alpha);
            out[4 * q + 3] = static_cast<float> (c.beta);
        }

        out[mixIndex] = static_cast<float> (mix.b);
        out[gainIndex] = static_cast<float> (outputGain.b);
        out[dryIndex] = static_cast<float> (dryLevel.b);
        out[depthIndex] = static_cast<float> (smoothDepth.b);

        // The sheen's source band follows the low edge.
        const auto top = sheenTopRatio * sampleRate;
        out[sheenHighPassIndex] = static_cast<float> (std::tan (pi * std::min (sheenHighPassRatio * low, top) / sampleRate));
        out[sheenLowPassIndex] = static_cast<float> (std::tan (pi * std::min ({ low, sheenLowPassHz, top }) / sampleRate));
        out[sheenIndex] = static_cast<float> (sheenAmountFor (amount.b));
        out[crushDepthIndex] = static_cast<float> (crushDepthFor (amount.b));
    }

    /** Runs once every ticksEvery samples. */
    void controlTick (int channels) noexcept
    {
        // State that has decayed below -300 dBFS is cleared rather than left to turn into
        // denormals, and state poisoned by a NaN or infinity from the host is thrown away.
        auto healthy = std::isfinite (bodyLevel) && std::isfinite (body);

        for (int b = 0; b < numBands; ++b)
            healthy = healthy && std::isfinite (bandLevel[b]) && std::isfinite (withheld[b]) && std::isfinite (bandWeight[b])
                      && std::isfinite (bandLowWeight[b]) && std::isfinite (cut[b])
                      && std::isfinite (quick1[b]) && std::isfinite (quick[b]) && std::isfinite (recentPower[b])
                      && std::isfinite (own[b]) && std::isfinite (ceilingLevel[b]) && std::isfinite (middleLevel[b]);

        healthy = healthy && std::isfinite (plainGain) && std::isfinite (skirtWeight) && std::isfinite (skirtCut)
                  && std::isfinite (balanceLevel) && std::isfinite (balanceSlow) && std::isfinite (balance) && std::isfinite (heldBackDb);

        for (const auto value : { crushAverage1, crushAverage, crushQuick, crushQuickSmooth, crushSteady1, crushSteady, crushGain1, crushGain2,
                                  crushSmoothGain1, crushSmoothGain2, crushRecent, crushLong, crushSum, crushHeardSum, crushPlainSum,
                                  crushIn, crushOut, crushPlainOut })
            healthy = healthy && std::isfinite (value);

        for (auto* states : { &state1, &state2, &auditionState, &crushState, &crushHighPass,
                              &bandState1, &bandState2, &bandEnergy, &bodyState1, &bodyState2, &bodyEnergy, &skirtState,
                              &sheenState, &sheenLift1, &sheenLift2 })
        {
            for (auto& s : *states)
            {
                if (! std::isfinite (s))
                    healthy = false;
                else if (std::abs (s) < 1.0e-15f)
                    s = 0.0f;
            }
        }

        if (! healthy)
            clearSignalState();

        // Land exactly on the values the last ramps were heading for.
        std::memcpy (bandWeight, bandWeightTarget, sizeof (bandWeight));
        std::memcpy (bandLowWeight, bandLowWeightTarget, sizeof (bandLowWeight));
        plainGain = plainGainTarget;
        crushGuard = crushGuardTarget;
        skirtWeight = skirtWeightTarget;

        if (ramping)
        {
            std::memcpy (current, target, sizeof (current));
            ramping = false;
            liftKnown = false;
        }

        // Parameter smoothing; the sections are redesigned only while something is moving.
        auto moving = false;

        for (auto* s : { &amount, &lowLog2, &highLog2, &closed, &mix, &outputGain, &dryLevel, &smoothDepth })
            moving = moving || ! s->settled();

        if (moving)
        {
            for (auto* s : { &amount, &lowLog2, &highLog2, &closed, &mix, &outputGain, &dryLevel, &smoothDepth })
                s->tick (smoothingCoef);

            computeCoefs (target);

            for (int i = 0; i < numCoefs; ++i)
                step[i] = (target[i] - current[i]) / static_cast<float> (ticksEvery);

            ramping = true;
        }

        // The crush: the period that has just ended, and its threshold for the coming one; Smooth's limiter runs in the
        // coming period while Smooth is (at all) on or on its way.
        crushControl();
        crushSmoothing = current[depthIndex] > 0.0f || (ramping && target[depthIndex] > 0.0f);

        // Delta is heard through the range filters while the dry level is not exactly 1, or
        // is on its way down from 1. Otherwise they hold no state.
        if (same (current[dryIndex], 1.0f) && ! (ramping && ! same (target[dryIndex], 1.0f)))
        {
            if (auditioning)
                clearAudition();
        }
        else
        {
            const auto low = std::min (std::exp2 (lowLog2.b), lowMaxHz * rangeScale);
            const auto high = std::max (std::min (std::exp2 (highLog2.b), highMaxHz * rangeScale), minEdgeRatio * low);
            const auto top = auditionTopRatio * sampleRate;

            auditioning = true;
            auditionHighPassG = static_cast<float> (std::tan (pi * std::min (auditionLowRatio * low, top) / sampleRate));
            auditionLowPassG = static_cast<float> (std::tan (pi * std::min (auditionHighRatio * high, top) / sampleRate));
            auditionClosed = static_cast<float> (closed.b);
        }

        // The meter: the period that has just ended, and the range filters for the coming one.
        meterControl();

        // The bank: the lift as the sections stand in `current`, at the end of the period the band levels
        // were measured over (what is moving has only written new targets so far).
        if (! liftKnown)
        {
            computeLift();
            liftKnown = true;
        }

        bankControl (channels);
    }

    /** The bank's detectors: the band powers of the last control period (the mean square of each
        band over the period and the channels: power), the band levels and the body. */
    void smoothLevels (int channels, double* bandPower) noexcept
    {
        // 1) Band levels of the input: the mean square of each band over the period and
        //    over the channels, divided by what the lift does to a pink spectrum there.
        const auto perChannel = static_cast<size_t> (numChannels);
        const auto scale = 1.0 / (static_cast<double> (channels) * ticksEvery);
        double bodySum = 0.0;

        for (size_t ch = 0; ch < perChannel; ++ch)
        {
            bodySum += static_cast<double> (bodyEnergy[ch]);
            bodyEnergy[ch] = 0.0f;
        }

        for (size_t b = 0; b < numBands; ++b)
        {
            double energy = 0.0;

            for (size_t ch = 0; ch < perChannel; ++ch)
            {
                energy += static_cast<double> (bandEnergy[ch * numBands + b]);
                bandEnergy[ch * numBands + b] = 0.0f;
            }

            bandPower[b] = scale * energy;

            if (bandOn[b])
            {
                const auto heard = bandLift[b] > 1.0e-30 ? scale * energy / bandLift[b] : 0.0;
                bandLevel[b] += bandLevelCoef * (heard - bandLevel[b]);

                if (bandLevel[b] < 1.0e-30)
                    bandLevel[b] = 0.0;
            }
        }

        // The body follows its level up at once and falls slowly.
        bodyPower = scale * bodySum / bodyReference;
        bodyLevel += bandLevelCoef * (bodyPower - bodyLevel);

        if (bodyLevel < 1.0e-30)
            bodyLevel = 0.0;

        if (bodyLevel > body)
            body = bodyLevel;
        else
            body += bodyReleaseCoef * (bodyLevel - body);
    }

    /** The bank's control: its detectors, then Smooth. Band powers of the last control period in; the plain gain
        and the weights for the coming one out. */
    void bankControl (int channels) noexcept
    {
        double bandPower[numBands];
        smoothLevels (channels, bandPower);

        const auto db = [] (double level) { return dbPerNeper * std::log (level + levelFloor); };

        // A band's own level is unknown after silence and while the lift adds nothing in it (Creme
        // at 0, or a band the lift does not reach): for a moment after that it follows the band up
        // at once, so that the start of the music, or the knob coming up, is not a run of peaks.
        auto liftMost = 0.0;

        for (int b = 0; b < numBands; ++b)
            if (bandOn[b])
                liftMost = std::max (liftMost, bandLift[b]);

        const auto silent = body < levelFloor;
        const auto blind = blindFraction * liftMost;

        for (int b = 0; b < numBands; ++b)
        {
            if (silent || bandLift[b] <= blind)
            {
                armed[b] = true;
                acquireTicks[b] = 0;
            }
            else if (armed[b])
            {
                armed[b] = false;
                acquireTicks[b] = ownAcquireTicks;
            }
            else if (acquireTicks[b] > 0)
            {
                --acquireTicks[b];
            }
        }

        // The detectors, all referred to the input: quick (two poles), the power added lately (in added units, for
        // the held-back reading), and Smooth's: the band over 300 ms (the ceiling) and over 100 ms (resonance,
        // presence), both of what the band does steadily: a burst far over its own usual level (a hard "s", a hit) is
        // the quick rules' business, and counts here only as far as steadyMarginDb over that level (the level of the
        // last control period: own is brought up to date below).
        for (int b = 0; b < numBands; ++b)
        {
            if (! bandOn[b])
                continue;

            const auto in = bandLift[b] > 1.0e-30 ? bandPower[b] / bandLift[b] : 0.0;
            quick1[b] += quickCoef[b] * (in - quick1[b]);
            quick[b] += quickCoef[b] * (quick1[b] - quick[b]);
            recentPower[b] += weightCoef * (bandPower[b] - recentPower[b]);

            const auto steady = std::min (in, std::exp ((own[b] + steadyMarginDb) / dbPerNeper));
            middleLevel[b] += middleCoef * (steady - middleLevel[b]);

            // The level the ceiling is judged on: the mean of the quick level since the band last changed its level
            // (the quick level ceilingSnapDb away from it), over ceilingTime at most. A steady band is read steadily;
            // a burst, or the end of one, is a new level at once.
            if (ceilingCount[b] <= 0 || std::abs (db (quick[b]) - db (ceilingLevel[b])) > ceilingSnapDb)
            {
                ceilingLevel[b] = quick[b];
                ceilingCount[b] = 1;
            }
            else
            {
                ceilingCount[b] = std::min (ceilingCount[b] + 1, ceilingTicks);
                ceilingLevel[b] += (quick[b] - ceilingLevel[b]) / ceilingCount[b];

                // A moment is over (see momentLong): what is left of it is judged on its own, not on the mean
                // that holds its spike.
                if (ceilingCount[b] == momentTicks && quick[b] < ceilingLevel[b])
                    ceilingLevel[b] = quick[b];
            }

            // decayed below -300 dB: cleared, like the rest of the state, rather than left to turn into denormals
            for (auto* state : { &quick1[b], &quick[b], &recentPower[b], &ceilingLevel[b], &middleLevel[b] })
                if (*state < 1.0e-30)
                    *state = 0.0;
        }

        // The balance the ceiling is drawn through: the body over 300 ms, as the meter has it, or over 1.5 s
        // when that is more (a breath between phrases is not judged against a body that has just gone).
        balanceLevel += ceilingCoef * (bodyPower - balanceLevel);
        balanceSlow += bodyReleaseCoef * (bodyPower - balanceSlow);

        if (balanceLevel < 1.0e-30)
            balanceLevel = 0.0;

        if (balanceSlow < 1.0e-30)
            balanceSlow = 0.0;

        balance = std::max (balanceLevel, balanceSlow);

        // Each band's quick level in dB, and its own usual level: an average of the quick level in dB, which
        // catches up once the band has stayed well over it for longer than a peak lasts (a new level).
        double quickDb[numBands];

        for (int b = 0; b < numBands; ++b)
        {
            quickDb[b] = 0.0;

            if (! bandOn[b])
                continue;

            quickDb[b] = db (quick[b]);
            risenTicks[b] = quickDb[b] > own[b] + ownLowDb ? std::min (risenTicks[b] + 1, ownSnapTicks) : 0;
            own[b] += (risenTicks[b] >= ownSnapTicks ? ownFastCoef : ownCoef) * (quickDb[b] - own[b]);

            if (acquireTicks[b] > 0 && quickDb[b] > own[b])
                own[b] = quickDb[b];
        }

        // Smooth: what it wants withheld on each band. Its detectors run all the time, so it starts warm; its law
        // only while it is on or on its way. With it on, part of it is one plain gain on all that is added, and
        // the bank takes the rest from each band. The bank can take only so much (less where what is added is out
        // of phase with the dry signal), so the plain gain is the largest that leaves no band that matters more to
        // take than it can. Off, every kept part is exactly 1, and so are the plain gain and the weights.
        const auto depth = smoothDepth.b;

        if (depth > 0.0 || smoothDepth.target > 0.0)
            smoothLaw (quickDb);
        else
        {
            smoothGuard = 0.0;
            std::fill (std::begin (withheld), std::end (withheld), 0.0);
            std::fill (std::begin (curve), std::end (curve), 0.0);
            hissShared = 0.0;
        }

        double kept[numBands], keptPower[numBands];
        auto shared = 1.0;
        auto holding = false;

        for (int b = 0; b < numBands; ++b)
        {
            kept[b] = 1.0 - depth * withheld[b];
            keptPower[b] = 1.0;
            holding = holding || kept[b] < 1.0 || ! same (cut[b], 0.0);
        }

        holding = holding || hissShared > 0.0 || ! same (skirtCut, 0.0);

        if (depth > 0.0 && holding)
        {
            // The plain gain: what EVERY band of the range wants withheld (on a pink balance, or on anything
            // brighter, the broad work is one clean gain); a band that wants nothing withheld leaves it at 1.
            auto most = -1.0, reach = 0.0;

            for (int b = 1; b < numBands; ++b)
                if (bandOn[b])
                    reach = std::max (reach, pointPower[b]);

            for (int b = 1; b < numBands; ++b)
                if (bandOn[b] && pointPower[b] >= sharedFraction * reach)
                    most = std::max (most, kept[b]);

            // How far a band's cut may take the output under the dry signal beside it: not at all below the range
            // (there the lift adds next to no level, only phase) unless the band is held to the curve; dryFloorBeside
            // inside the range, and for a band that is over the curve.
            for (int b = 0; b < numBands; ++b)
                floorFor[b] = dryFloor - (dryFloor - dryFloorBeside)
                                         * std::max (curve[b], reach > 0.0 ? knee (pointPower[b] / reach, insideLow, insideHigh) : 0.0);

            // ... and, for a hard "s" on bands whose own cut cannot take it (below the range, where what is added
            // is a quarter turn ahead of the dry signal), what the law leaves to it (hissShared)
            shared = juce::jlimit (1.0e-3, 1.0, std::min (most < 0.0 ? 1.0 : most, 1.0 - depth * hissShared));
            solveCuts (kept, shared, mix.b * std::sqrt (crushPowerGain()), keptPower);
        }
        else
        {
            std::fill (std::begin (cut), std::end (cut), 0.0);
            skirtCut = 0.0;
        }

        // The cuts as the bank realises them: the partial fractions of their product, a weight on each band's
        // held output and one on its low-pass output.
        auto lowPass = false;

        for (int b = 0; b < numBands; ++b)
        {
            auto held = 0.0, low = 0.0;

            if (! same (cut[b], 0.0))
            {
                auto real = cut[b] * residueRe[b], imaginary = cut[b] * residueIm[b];

                for (int other = 1; other < numBands; ++other)
                {
                    if (other == b || same (cut[other], 0.0))
                        continue;

                    const auto fr = 1.0 - cut[other] * poleHeldRe[b][other], fi = -cut[other] * poleHeldIm[b][other];
                    const auto next = real * fr - imaginary * fi;
                    imaginary = real * fi + imaginary * fr;
                    real = next;
                }

                held = 2.0 * real / bandDamping[b];
                low = -2.0 * (real * poleRe[b] + imaginary * poleIm[b]);
            }

            bandWeightTarget[b] = static_cast<float> (held);
            bandWeightStep[b] = (bandWeightTarget[b] - bandWeight[b]) / static_cast<float> (ticksEvery);
            bandLowWeightTarget[b] = static_cast<float> (low);
            bandLowWeightStep[b] = (bandLowWeightTarget[b] - bandLowWeight[b]) / static_cast<float> (ticksEvery);
            lowPass = lowPass || ! same (bandLowWeightTarget[b], 0.0f) || ! same (bandLowWeight[b], 0.0f);
        }

        bandLowPass = lowPass;
        crushGuardTarget = static_cast<float> (smoothGuard);       // Smooth's limiter idles near silence like the rest of it
        crushGuardStep = (crushGuardTarget - crushGuard) / static_cast<float> (ticksEvery);
        plainGainTarget = static_cast<float> (shared);
        plainGainStep = (plainGainTarget - plainGain) / static_cast<float> (ticksEvery);

        // The skirt: its low-pass runs while Smooth is (at all) on, and takes its cut of what the bank lets through.
        skirtWeightTarget = static_cast<float> (skirtCut);
        skirtWeightStep = (skirtWeightTarget - skirtWeight) / static_cast<float> (ticksEvery);
        skirtRunning = depth > 0.0 || ! same (skirtWeight, 0.0f) || ! same (skirtWeightTarget, 0.0f);

        if (! skirtRunning)
            std::fill (skirtState.begin(), skirtState.end(), 0.0f);

        // For the interface: how much less is added because of Smooth, from the power added lately in each band
        // and what each band keeps with Smooth (without it, every band keeps all of it). Only while the meter has
        // a reading to show, and only with Smooth (at all) on.
        auto heldBack = 0.0;

        if (metering && meterOpen && meterWarm >= meterWarmUpTicks && depth > 0.0)
        {
            auto with = 0.0, without = 0.0;

            for (int b = 0; b < numBands; ++b)
            {
                if (! bandOn[b])
                    continue;

                with += rangeShare[b] * recentPower[b] * keptPower[b];
                without += rangeShare[b] * recentPower[b];
            }

            // ... and what Smooth's limiter takes on top of the crush
            with *= crushPlainOut > 1.0e-30 ? std::min (1.0, crushOut / crushPlainOut) : 1.0;
            const auto now = with > 1.0e-30 && without > with ? dbPerNeper * std::log (without / with) : 0.0;
            heldBackDb += heldBackCoef * (std::min (now, heldBackMostDb) - heldBackDb);
            heldBack = heldBackDb;
        }
        else
        {
            heldBackDb = 0.0;
        }

        const auto heldBackFloat = static_cast<float> (heldBack);
        std::uint32_t bits;
        std::memcpy (&bits, &heldBackFloat, sizeof (bits));
        heldBackReading.store (bits, std::memory_order_relaxed);
    }

    /** The bank's cuts for what Smooth wants kept. kept[b]: the part of what is added that band b is to keep,
        as a plain gain on it would (the law's); shared: the plain gain; drive: the mix and the crush, as heard.
        The bank is a product of cuts, prod (1 - cut[k] held[k]) (each a minimum-phase dip on its band, never over
        1), so a deep cut stays deep whatever its neighbours do. One Gauss-Seidel sweep per control period, from the
        cuts of the last one: band by band, the cut that brings the band's output (the mean square over its
        bandPoints frequencies, with the other bands' cuts as they are) to what the plain gain kept[b] would give
        there; never deeper than smoothMost, nor than keeps the output from falling below the dry signal next to the
        band (deepestCutFor, on what is added on each of those frequencies as the other bands leave it). Writes cut[]
        and, for the held-back reading, what each band keeps of the power added in it (keptPower). */
    void solveCuts (const double* kept, double shared, double drive, double* keptPower) noexcept
    {
        const auto gain = drive * shared;

        for (int b = 0; b < numBands; ++b)
        {
            keptPower[b] = shared * shared;

            if (! bandOn[b])
            {
                cut[b] = 0.0;
                continue;
            }

            // what the other bands' cuts leave on this band's frequencies
            double zr[bandPoints], zi[bandPoints];

            for (int m = 0; m < bandPoints; ++m)
            {
                zr[m] = 1.0 - skirtCut * skirtAtRe[b][m];
                zi[m] = -skirtCut * skirtAtIm[b][m];
            }

            for (int other = 1; other < numBands; ++other)
            {
                if (other == b || same (cut[other], 0.0))
                    continue;

                for (int m = 0; m < bandPoints; ++m)
                {
                    const auto fr = 1.0 - cut[other] * heldRe[b][other][m], fi = -cut[other] * heldIm[b][other][m];
                    const auto next = zr[m] * fr - zi[m] * fi;
                    zi[m] = zr[m] * fi + zi[m] * fr;
                    zr[m] = next;
                }
            }

            auto c = 0.0;

            if (b > 0)
            {
                // out = e - c d on each frequency: e = 1 + a z, d = a z held (a: what is added, as heard)
                const auto relative = std::min (1.0, kept[b] / shared);
                auto sumX = 0.0, sumD = 0.0, sumE = 0.0, aim = 0.0, most = smoothMost;

                for (int m = 0; m < bandPoints; ++m)
                {
                    const auto ar = gain * addedRe[b][m], ai = gain * addedIm[b][m];
                    const auto pr = ar * zr[m] - ai * zi[m], pim = ar * zi[m] + ai * zr[m];
                    const auto er = 1.0 + pr, ei = pim;
                    const auto dr = pr * heldRe[b][b][m] - pim * heldIm[b][b][m], di = pr * heldIm[b][b][m] + pim * heldRe[b][b][m];
                    sumX += er * dr + ei * di;
                    sumD += dr * dr + di * di;
                    sumE += er * er + ei * ei;
                    most = std::min (most, deepestCutFor (pr, pim, floorFor[b]));

                    const auto tr = 1.0 + relative * ar, ti = relative * ai;
                    aim += tr * tr + ti * ti;
                }

                // (a band that is to keep all it has gets a cut only where its neighbours' cuts, which turn what is
                // added towards the dry signal's phase around the edges of the range, would leave it MORE than the
                // plain lift: nothing is added beyond the knob. Its own cut is no cure for what they take from it.)
                if (sumD > 1.0e-18)
                {
                    const auto discriminant = sumX * sumX - sumD * (sumE - aim);
                    c = discriminant > 0.0 ? (sumX - std::sqrt (discriminant)) / sumD : sumX / sumD;
                    c = juce::jlimit (-boostMost, most, c);
                }

                // The cut moves towards that smoothly (the limit steps when a neighbour's cut moves), and stays
                // within the limit as it is now.
                c = std::min (most, cut[b] + cutCoef * (c - cut[b]));

                if (std::abs (c) < 1.0e-6)
                    c = 0.0;
            }

            cut[b] = c;

            auto power = 0.0;

            for (int m = 0; m < bandPoints; ++m)
            {
                const auto fr = 1.0 - c * heldRe[b][b][m], fi = -c * heldIm[b][b][m];
                power += (zr[m] * zr[m] + zi[m] * zi[m]) * (fr * fr + fi * fi);
            }

            keptPower[b] = shared * shared * power / bandPoints;
        }

        // The skirt: the cut of its low-pass that brings its own frequencies, below the range, back to what the
        // plain gain gives there (the bands' dips turn what is added there towards the dry signal's phase, and that
        // would add MORE than the plain lift; its low-pass cut turns it back, and takes a little of it). Never a boost.
        {
            auto sumX = 0.0, sumD = 0.0, sumE = 0.0, aim = 0.0;

            for (int m = 0; m < skirtPoints; ++m)
            {
                auto br = 1.0, bi = 0.0;

                for (int k = 1; k < numBands; ++k)
                {
                    if (same (cut[k], 0.0))
                        continue;

                    const auto fr = 1.0 - cut[k] * skirtHeldRe[k][m], fi = -cut[k] * skirtHeldIm[k][m];
                    const auto next = br * fr - bi * fi;
                    bi = br * fi + bi * fr;
                    br = next;
                }

                const auto ar = gain * skirtAddedRe[m], ai = gain * skirtAddedIm[m];
                const auto pr = ar * br - ai * bi, pim = ar * bi + ai * br;
                const auto er = 1.0 + pr, ei = pim;
                const auto dr = pr * skirtLowRe[m] - pim * skirtLowIm[m], di = pr * skirtLowIm[m] + pim * skirtLowRe[m];
                sumX += er * dr + ei * di;
                sumD += dr * dr + di * di;
                sumE += er * er + ei * ei;
                aim += (1.0 + ar) * (1.0 + ar) + ai * ai;
            }

            auto c = 0.0;

            if (sumD > 1.0e-18)
            {
                const auto discriminant = sumX * sumX - sumD * (sumE - aim);
                c = discriminant > 0.0 ? (sumX - std::sqrt (discriminant)) / sumD : sumX / sumD;
                c = juce::jlimit (0.0, skirtMost, c);
            }

            skirtCut += cutCoef * (c - skirtCut);

            if (std::abs (skirtCut) < 1.0e-6)
                skirtCut = 0.0;
        }
    }

    /** Smooth's law: from the bank's detectors, how much of each band's lift to withhold, smoothed: quick up,
        slower down. b runs up to the top listener, which withholds too: an open top lifts everything above
        the bank. */
    void smoothLaw (const double* quickDb) noexcept
    {
        const auto db = [] (double level) { return dbPerNeper * std::log (level + levelFloor); };
        const auto balanceDb = db (balance);
        const auto guard = knee (balanceDb - db (0.0), 0.0, guardDb);    // nothing to judge against near silence
        smoothGuard = guard;
        const auto drive = mix.b * std::sqrt (crushPowerGain());         // the mix and the crush: as heard
        double middleDb[numBands], settledLevelDb[numBands], ownDb[numBands], voicing[numBands];
        auto hissMost = 0.0, hissPower = 0.0, hissLeft = 0.0;
        const auto voicingDb = voicingLeastDb + (voicingMostDb - voicingLeastDb) * amount.b;
        const auto lowEdge = std::exp2 (lowLog2.b);

        for (int b = 0; b < numBands; ++b)
        {
            middleDb[b] = bandOn[b] ? db (middleLevel[b]) : 0.0;
            settledLevelDb[b] = bandOn[b] ? db (ceilingLevel[b]) : 0.0;

            // what the band's own third octave holds (the bands overlap: see the ceiling's sharpening)
            auto held = 0.0;

            for (int other = 0; other < numBands; ++other)
                held += unmix[b][other] * ceilingLevel[other];

            ownDb[b] = bandOn[b] ? db (juce::jlimit (unmixLeast * ceilingLevel[b], unmixMost * ceilingLevel[b], held)) : 0.0;
            voicing[b] = 1.0 - std::pow (10.0, -0.05 * voicingDb * voicingShape[b] * knee (bandCentre[b] / lowEdge, voicingInsideLow, voicingInsideHigh));
        }

        for (int b = 1; b < numBands; ++b)
        {
            auto wanted = 0.0, overCurve = 0.0;

            if (bandOn[b] && bandPink[b] > 0.0)
            {
                // The pink ceiling. With what is added a (a fraction v of it kept) the band's power goes
                // up by 1 + 2 v g re(a) + v^2 g^2 |a|^2 (averaged over the band for a pink spectrum); it may
                // go up until the band is ceilingDb over the pink balance, and no further.
                const auto g = drive;
                const auto real = g * pointReal[b], size2 = g * g * pointPower[b];
                const auto withheldFor = [&] (double levelDbHere, double allowanceDb)
                {
                    // (a band under the balance may go as far over it, and the allowance, as it was under it)
                    const auto mirrored = ceilingMirror * std::max (0.0, balanceDb - levelDbHere);
                    const auto room = std::exp ((balanceDb + allowanceDb + mirrored - levelDbHere) / dbPerNeper) - 1.0;

                    if (! (size2 > 1.0e-12) || room >= 2.0 * real + size2)
                        return 0.0;

                    if (room <= 0.0)
                        return 1.0;

                    return juce::jlimit (0.0, 1.0, 1.0 - (std::sqrt (real * real + size2 * room) - real) / size2);
                };

                // ... judged on the band's level since it last changed, sharpened towards what its own third
                // octave holds (the bands overlap: a band next to a bump reads some of the bump)
                auto own3 = 0.0;

                for (int other = 0; other < numBands; ++other)
                    own3 += unmix[b][other] * ceilingLevel[other];

                const auto level = juce::jlimit (unmixLeast * ceilingLevel[b], unmixMost * ceilingLevel[b],
                                                 ceilingLevel[b] + unmixAmount * (own3 - ceilingLevel[b]));
                const auto moment = momentMarginDb * (1.0 - knee (ceilingCount[b] * ticksEvery / sampleRate, momentShort, momentLong));
                wanted = withheldFor (db (level), ceilingDb + moment);
                auto curveWanted = wanted;

                // A hard "s" or a spitty transient: the band's quick level far over its own usual level, and
                // further over it than a band an octave away is over its own (a drum hit lifts them all).
                // Both are read on the band's level since it last changed (the ceiling's): the quick level of a
                // steady noise (a breath) wanders by a few dB from one moment to the next, and one band's wandering
                // against another's is not an "s".
                const auto rise = [&] (int other) { return other >= 1 && other < numBands && bandOn[other] ? settledLevelDb[other] - own[other] : 1.0e9; };
                const auto onset = settledLevelDb[b] - own[b];
                const auto aside = std::min (rise (b - hissReach), rise (b + hissReach));
                const auto hiss = knee (onset, hissLowDb, hissHighDb)
                                  * knee (onset - (aside < 1.0e8 ? aside : onset), hissAloneLowDb, hissAloneHighDb)
                                  * (1.0 - knee (balanceDb - settledLevelDb[b], hissGateLowDb, hissGateHighDb));
                wanted = std::max (wanted, hiss);

                if (hiss > 0.0)
                {
                    // Where the band's own cut cannot take it (deepestCutFor on what is added there: below the
                    // range it is a quarter turn ahead of the dry signal, and a dip would take the output under the
                    // dry signal beside the band), the plain gain does: a hard "s" is broadband and over in a
                    // moment. Weighed by the power each hissing band adds now: an "s" inside the range, whose
                    // skirt reaches a band below it, is the bands' own business.
                    auto reach = 1.0;

                    for (int m = 0; m < bandPoints; ++m)
                        reach = std::min (reach, deepestCutFor (g * addedRe[b][m], g * addedIm[b][m]));

                    const auto power = hiss * ceilingLevel[b] * bandLift[b];
                    hissMost = std::max (hissMost, guard * hiss);
                    hissPower += power;
                    hissLeft += power * (1.0 - knee (reach, hissReachLow, hissReachHigh));
                }

                if (b < numBands - 1)
                {
                    // Both of these judge the band as it sounds now: its 100 ms level, or its quick level if that
                    // is well under it (what is left of a burst in the slower level is not a resonance).
                    const auto hereDb = std::min ({ middleDb[b], quickDb[b] + soundingDb, own[b] + usualDb, db (ceilingLevel[b]) + settledDb });

                    // A resonance: the band over the bands two places either side.
                    const auto below = std::max (b - envelopeReach, 0), above = std::min (b + envelopeReach, numBands - 1);
                    const auto envelope = bandOn[above] ? 0.5 * (middleDb[below] + middleDb[above]) : middleDb[below];

                    // ... and narrow: under a peak wider than a band or two (a region that stands out: the ceiling's
                    // business) those bands still stand well over the bands three places either side.
                    const auto farBelow = std::max (b - narrowReach, 0), farAbove = std::min (b + narrowReach, numBands - 1);
                    const auto beyond = bandOn[farAbove] ? 0.5 * (middleDb[farBelow] + middleDb[farAbove])
                                                         : (bandOn[above] ? 0.5 * (middleDb[farBelow] + middleDb[above]) : middleDb[farBelow]);
                    const auto spread = (envelope - beyond) / std::max (hereDb - beyond, narrowLeastDb);
                    const auto nextTo = bandOn[b + 1] ? std::max (ownDb[b - 1], ownDb[b + 1]) : ownDb[b - 1];
                    wanted = std::max (wanted, knee (hereDb - envelope, ringLowDb, ringHighDb)
                                                   * knee (ownDb[b] - nextTo, ringPeakLowDb, ringPeakHighDb)
                                                   * knee (hereDb - balanceDb, ringGateLowDb, ringGateHighDb)
                                                   * (1.0 - knee (spread, narrowLow, narrowHigh)));

                    // The presence zone standing out: over the line from the octave below (the body for the
                    // lowest bands) to the octave above.
                    const auto up = b + 3, down = b - 3;

                    if (bandCentre[b] <= presenceTopHz && up < numBands && bandOn[up])
                    {
                        const auto lowDb = down >= 0 ? middleDb[down] : balanceDb;
                        const auto lowHz = down >= 0 ? bandCentre[down] : bodyHz;
                        const auto line = lowDb + (middleDb[up] - lowDb) * std::log (bandCentre[b] / lowHz) / std::log (bandCentre[up] / lowHz);
                        const auto forward = knee (hereDb - line, presenceLowDb, presenceHighDb)
                                             * knee (hereDb - balanceDb, presenceGateLowDb, presenceGateHighDb);

                        if (forward > 0.0)
                        {
                            curveWanted = std::max (curveWanted, withheldFor (db (level), ceilingDb + moment - presenceDropDb * forward));
                            wanted = std::max (wanted, curveWanted);
                        }
                    }
                }

                // Smooth's voicing: always a little less on the harsh region, deepening with the knob.
                wanted = std::max (wanted, voicing[b]);

                wanted *= guard;
                overCurve = guard * curveWanted;
            }

            withheld[b] += (wanted > withheld[b] ? smoothAttackCoef : smoothReleaseCoef) * (wanted - withheld[b]);
            curve[b] += (overCurve > curve[b] ? smoothAttackCoef : smoothReleaseCoef) * (overCurve - curve[b]);

            if (curve[b] < 1.0e-7 && same (overCurve, 0.0))
                curve[b] = 0.0;

            if (withheld[b] < 1.0e-7 && same (wanted, 0.0))
                withheld[b] = 0.0;
        }

        const auto hissWanted = hissPower > 1.0e-30 ? hissMost * hissLeft / hissPower : 0.0;
        hissShared += (hissWanted > hissShared ? smoothAttackCoef : hissSharedReleaseCoef) * (hissWanted - hissShared);

        if (hissShared < 1.0e-7 && same (hissWanted, 0.0))
            hissShared = 0.0;
    }

    /** Processes up to ticksEvery samples, all within one control period. */
    void segment (float* const* io, int channels, int start, int length) noexcept
    {
        const auto perTick = static_cast<size_t> (ticksEvery);
        const auto count = static_cast<size_t> (length);
        auto* ramp = coefRamp.data();
        auto* a1 = a1Ramp.data();

        if (ramping)
        {
            for (size_t j = 0; j < count; ++j)
            {
                for (size_t p = 0; p < numCoefs; ++p)
                {
                    current[p] += step[p];
                    ramp[p * perTick + j] = current[p];
                }

                for (size_t q = 0; q < numSections; ++q)
                    a1[q * perTick + j] = 1.0f / (1.0f + current[4 * q] * (current[4 * q] + current[4 * q + 1]));

                // the sheen's source band: two high-pass sections and a low-pass
                const auto highPass = current[sheenHighPassIndex];
                const auto lowPass = current[sheenLowPassIndex];
                a1[(numSections + 0) * perTick + j] = 1.0f / (1.0f + highPass * (highPass + butterworthK[0]));
                a1[(numSections + 1) * perTick + j] = 1.0f / (1.0f + highPass * (highPass + butterworthK[1]));
                a1[(numSections + 2) * perTick + j] = 1.0f / (1.0f + lowPass * (lowPass + butterworthK2));
            }
        }

        // The sheen's scale: the amount.
        const auto* sheenRamp = ramp + static_cast<size_t> (sheenIndex) * perTick;

        for (size_t j = 0; j < count; ++j)
            sheenScale[j] = static_cast<float> (sheenGain) * (ramping ? sheenRamp[j] : current[sheenIndex]);

        sheenSegment (io, channels, start, length);

        for (int channel = 0; channel < channels; ++channel)
        {
            const auto ch = static_cast<size_t> (channel);
            const auto* x = io[channel] + start;
            auto* added = air.data() + ch * perTick;
            auto* lifted = band.data() + ch * perTick;
            const auto* sheen = sheenAir.data() + ch * perTick;

            if (ramping)
                liftChannel<true> (ch, x, sheen, lifted, added, count);
            else
                liftChannel<false> (ch, x, sheen, lifted, added, count);
        }

        // The crush's gain for the segment, from the band; Smooth, on everything added; then the crush on that.
        crushSegment (channels, length);
        smoothSegment (io, channels, start, length);
        crushApply (channels, length);

        // The meter listens to what is about to be written, while the input is still in place.
        if (metering)
            meterSegment (io, channels, start, length);

        // y = (dry * x + mix * c * air) * gain, then the bypass crossfade.
        const auto fading = ! same (bypassPosition, bypassTarget);
        const auto fullyBypassed = ! fading && bypassPosition >= 1.0;
        auto position = bypassPosition;

        for (int channel = 0; channel < channels; ++channel)
        {
            auto* x = io[channel] + start;
            const auto* added = air.data() + static_cast<size_t> (channel) * perTick;
            position = bypassPosition;

            if (fullyBypassed)
                continue;   // the input is already in place

            // Delta's range filters: two high-pass sections, then two low-pass sections.
            auto* audition = auditionState.data() + static_cast<size_t> (channel) * auditionStates;
            float highPassC1[2] = {}, lowPassC1[2] = {};

            if (auditioning)
            {
                for (int q = 0; q < 2; ++q)
                {
                    highPassC1[q] = 1.0f / (1.0f + auditionHighPassG * (auditionHighPassG + auditionK[q]));
                    lowPassC1[q] = 1.0f / (1.0f + auditionLowPassG * (auditionLowPassG + auditionK[q]));
                }
            }

            for (size_t j = 0; j < count; ++j)
            {
                const auto mixNow = ramping ? ramp[static_cast<size_t> (mixIndex) * perTick + j] : current[mixIndex];
                const auto gainNow = ramping ? ramp[static_cast<size_t> (gainIndex) * perTick + j] : current[gainIndex];
                const auto dryNow = ramping ? ramp[static_cast<size_t> (dryIndex) * perTick + j] : current[dryIndex];
                auto addedNow = added[j];

                if (auditioning)
                {
                    // As the dry signal fades out, what is added is heard more and more
                    // through the range filters; in full Delta, only through them.
                    auto v = addedNow;

                    for (int q = 0; q < 2; ++q)
                    {
                        auto* state = audition + 2 * q;
                        const auto v3 = v - state[1];
                        const auto v1 = highPassC1[q] * state[0] + auditionHighPassG * highPassC1[q] * v3;
                        const auto v2 = state[1] + auditionHighPassG * v1;
                        state[0] = 2.0f * v1 - state[0];
                        state[1] = 2.0f * v2 - state[1];
                        v = v - auditionK[q] * v1 - v2;
                    }

                    const auto highPassed = v;

                    for (int q = 0; q < 2; ++q)
                    {
                        auto* state = audition + 4 + 2 * q;
                        const auto v3 = v - state[1];
                        const auto v1 = lowPassC1[q] * state[0] + auditionLowPassG * lowPassC1[q] * v3;
                        const auto v2 = state[1] + auditionLowPassG * v1;
                        state[0] = 2.0f * v1 - state[0];
                        state[1] = 2.0f * v2 - state[1];
                        v = v2;
                    }

                    const auto inRange = highPassed + auditionClosed * (v - highPassed);
                    addedNow += (1.0f - dryNow) * (inRange - addedNow);
                }

                // The added signal is written first. Where the compiler fuses a multiply into
                // this sum (clang does on ARM) it then takes that one, and dry * x is left
                // exact: x itself while dry is 1.
                auto y = (mixNow * addedNow + dryNow * x[j]) * gainNow;

                if (fading)
                {
                    if (! same (position, bypassTarget))
                        position = juce::jlimit (0.0, 1.0, position + (bypassTarget > position ? bypassStep : -bypassStep));

                    if (position >= 1.0)
                        y = x[j];   // fully bypassed: the input, bit for bit
                    else if (position > 0.0)
                        y += static_cast<float> (0.5 - 0.5 * std::cos (pi * position)) * (x[j] - y);
                }

                x[j] = y;
            }
        }

        bypassPosition = position;
    }

    /** The lift of one channel for one segment: what it adds to the input goes into `lifted` (the band the
        crush listens to) and into `added`. What the sheen generator has put into `sheen` then goes through a
        copy of the lift (same coefficients, its own state), and what that copy adds is added too. */
    template <bool coefsMove>
    void liftChannel (size_t ch, const float* x, const float* sheen, float* lifted, float* added, size_t count) noexcept
    {
        const auto perTick = static_cast<size_t> (ticksEvery);
        const auto stride = static_cast<size_t> (numChannels);
        const auto* ramp = coefRamp.data();
        const auto* a1 = a1Ramp.data();
        float s1[numSections], s2[numSections], t1[numSections], t2[numSections];
        float g[numSections], k[numSections], alpha[numSections], beta[numSections], c1[numSections], c2[numSections];

        for (size_t q = 0; q < numSections; ++q)
        {
            s1[q] = state1[q * stride + ch];
            s2[q] = state2[q * stride + ch];
            t1[q] = sheenLift1[q * stride + ch];
            t2[q] = sheenLift2[q * stride + ch];
            g[q] = current[4 * q];
            k[q] = current[4 * q + 1];
            alpha[q] = current[4 * q + 2];
            beta[q] = current[4 * q + 3];
            c1[q] = 1.0f / (1.0f + g[q] * (g[q] + k[q]));
            c2[q] = g[q] * c1[q];
        }

        for (size_t j = 0; j < count; ++j)
        {
            if constexpr (coefsMove)
            {
                for (size_t q = 0; q < numSections; ++q)
                {
                    g[q] = ramp[(4 * q) * perTick + j];
                    k[q] = ramp[(4 * q + 1) * perTick + j];
                    alpha[q] = ramp[(4 * q + 2) * perTick + j];
                    beta[q] = ramp[(4 * q + 3) * perTick + j];
                    c1[q] = a1[q * perTick + j];
                    c2[q] = g[q] * c1[q];
                }
            }

            auto signal = x[j];
            auto sum = 0.0f;

            for (size_t q = 0; q < numSections; ++q)
            {
                const auto v3 = signal - s2[q];
                const auto v1 = c1[q] * s1[q] + c2[q] * v3;
                const auto v2 = s2[q] + g[q] * v1;
                s1[q] = 2.0f * v1 - s1[q];
                s2[q] = 2.0f * v2 - s2[q];
                const auto delta = alpha[q] * (signal - k[q] * v1 - v2) + beta[q] * v1;
                sum += delta;
                signal += delta;
            }

            lifted[j] = sum;
            auto extra = sheen[j];

            for (size_t q = 0; q < numSections; ++q)
            {
                const auto v3 = extra - t2[q];
                const auto v1 = c1[q] * t1[q] + c2[q] * v3;
                const auto v2 = t2[q] + g[q] * v1;
                t1[q] = 2.0f * v1 - t1[q];
                t2[q] = 2.0f * v2 - t2[q];
                const auto delta = alpha[q] * (extra - k[q] * v1 - v2) + beta[q] * v1;
                sum += delta;
                extra += delta;
            }

            added[j] = sum;
        }

        for (size_t q = 0; q < numSections; ++q)
        {
            state1[q * stride + ch] = s1[q];
            state2[q * stride + ch] = s2[q];
            sheenLift1[q * stride + ch] = t1[q];
            sheenLift2[q * stride + ch] = t2[q];
        }

    }

    /** The sheen generator for one segment, a pair of channels at a time: the source band, (below
        80 kHz) twice the rate, the 90-degree pair, the square over the envelope, back to the sample
        rate, times sheenScale. Writes sheenAir; reads the input, still in place. */
    void sheenSegment (float* const* io, int channels, int start, int length) noexcept
    {
        const auto perTick = static_cast<size_t> (ticksEvery);
        const auto count = static_cast<size_t> (length);
        const auto* highPassRamp = coefRamp.data() + static_cast<size_t> (sheenHighPassIndex) * perTick;
        const auto* lowPassRamp = coefRamp.data() + static_cast<size_t> (sheenLowPassIndex) * perTick;
        const auto* c1Ramp = a1Ramp.data() + static_cast<size_t> (numSections) * perTick;
        const auto keep = sheenKeep;
        const auto floor2 = static_cast<float> (sheenFloor * sheenFloor);

        // The corners as they stand, for a segment in which they do not move.
        const auto highPassNow = current[sheenHighPassIndex];
        const auto lowPassNow = current[sheenLowPassIndex];
        const float c1Now[numSheenSections] = { 1.0f / (1.0f + highPassNow * (highPassNow + butterworthK[0])),
                                                1.0f / (1.0f + highPassNow * (highPassNow + butterworthK[1])),
                                                1.0f / (1.0f + lowPassNow * (lowPassNow + butterworthK2)) };

        for (int first = 0; first < channels; first += 2)
        {
            const auto pair = static_cast<size_t> (first / 2);
            const auto stereo = first + 1 < channels;
            const auto* xLeft = io[first] + start;
            const auto* xRight = stereo ? io[first + 1] + start : xLeft;
            auto* outLeft = sheenAir.data() + static_cast<size_t> (first) * perTick;
            auto* outRight = stereo ? outLeft + perTick : nullptr;

            float state[sheenPairStates];
            auto* stored = sheenState.data() + pair * sheenPairStates;
            std::memcpy (state, stored, sizeof (state));
            auto* source = state;
            auto* up = state + sheenUpAt;
            auto* down = state + sheenDownAt;
            auto* split = state + sheenSplitAt;
            auto* envelope = state + sheenEnvelopeAt;

            // The square of the analytic signal over its envelope, for both channels.
            const auto shape = [&] (const float* in, float* out)
            {
                float v[allpassLanes] = { in[0], in[0], in[1], in[1] };
                splitterChains.run (split, v);

                for (int side = 0; side < 2; ++side)
                {
                    const auto a = v[2 * side], b = v[2 * side + 1];
                    const auto e = std::max (a * a + b * b, keep * envelope[side]);
                    envelope[side] = e;
                    out[side] = (a * a - b * b) / std::sqrt (e + floor2);
                }
            };

            for (size_t j = 0; j < count; ++j)
            {
                const auto highPass = ramping ? highPassRamp[j] : highPassNow;
                const auto lowPass = ramping ? lowPassRamp[j] : lowPassNow;
                float c1[numSheenSections];

                for (size_t q = 0; q < numSheenSections; ++q)
                    c1[q] = ramping ? c1Ramp[q * perTick + j] : c1Now[q];

                // The source band: the octave below the range.
                const float in[2] = { xLeft[j], stereo ? xRight[j] : 0.0f };
                float u[2];

                for (int side = 0; side < 2; ++side)
                {
                    auto* st = source + 2 * numSheenSections * side;
                    auto v = in[side];

                    for (int q = 0; q < 2; ++q)
                    {
                        const auto v3 = v - st[2 * q + 1];
                        const auto v1 = c1[q] * st[2 * q] + highPass * c1[q] * v3;
                        const auto v2 = st[2 * q + 1] + highPass * v1;
                        st[2 * q] = 2.0f * v1 - st[2 * q];
                        st[2 * q + 1] = 2.0f * v2 - st[2 * q + 1];
                        v = v - butterworthK[q] * v1 - v2;
                    }

                    const auto v3 = v - st[5];
                    const auto v1 = c1[2] * st[4] + lowPass * c1[2] * v3;
                    const auto v2 = st[5] + lowPass * v1;
                    st[4] = 2.0f * v1 - st[4];
                    st[5] = 2.0f * v2 - st[5];
                    u[side] = v2;
                }

                float y[2];

                if (sheenOversampled)
                {
                    // Up: the first half-band path gives the earlier of the two samples at the
                    // doubled rate, the second the later; down: the later sample through the
                    // first path and the earlier through the second.
                    float v[allpassLanes] = { u[0], u[0], u[1], u[1] };
                    halfbandChains.run (up, v);
                    const float early[2] = { v[0], v[2] }, late[2] = { v[1], v[3] };
                    float shapedEarly[2], shapedLate[2];
                    shape (early, shapedEarly);
                    shape (late, shapedLate);
                    float w[allpassLanes] = { shapedLate[0], shapedEarly[0], shapedLate[1], shapedEarly[1] };
                    halfbandChains.run (down, w);
                    y[0] = 0.5f * (w[0] + w[1]);
                    y[1] = 0.5f * (w[2] + w[3]);
                }
                else
                {
                    shape (u, y);
                }

                outLeft[j] = sheenScale[j] * y[0];

                if (stereo)
                    outRight[j] = sheenScale[j] * y[1];
            }

            std::memcpy (stored, state, sizeof (state));
        }
    }

    /** The bank for one segment: on what has just been added, the band energies for the
        detector, and the weighted bands added back in place; everything added gets Smooth's
        plain gain. The low-pass outputs are added only while a band has a weight on its own
        (Smooth holding back): without them the loop is the one it has always been. */
    void smoothSegment (float* const* io, int channels, int start, int length) noexcept
    {
        if (bandLowPass)
            smoothSegmentWith<true> (io, channels, start, length);
        else
            smoothSegmentWith<false> (io, channels, start, length);
    }

    template <bool lowPass>
    void smoothSegmentWith (float* const* io, int channels, int start, int length) noexcept
    {
        const auto perTick = static_cast<size_t> (ticksEvery);
        const auto count = static_cast<size_t> (length);
        const auto commonStep = plainGainStep, skirtStep = skirtWeightStep;
        const auto skirtA = skirtG / (1.0f + skirtG);
        float weight[numBands], lowWeight[numBands];
        auto common = plainGain, skirt = skirtWeight;

        for (int channel = 0; channel < channels; ++channel)
        {
            const auto ch = static_cast<size_t> (channel);
            const auto* x = io[channel] + start;
            auto* added = air.data() + ch * perTick;

            // Local copies, so that the loop over the bands below is one the compiler can
            // turn into vector code: twelve independent filters, four at a time.
            float s1[numBands], s2[numBands], energy[numBands], part[numBands];
            std::memcpy (s1, bandState1.data() + ch * numBands, sizeof (s1));
            std::memcpy (s2, bandState2.data() + ch * numBands, sizeof (s2));
            std::memcpy (energy, bandEnergy.data() + ch * numBands, sizeof (energy));
            std::memcpy (weight, bandWeight, sizeof (weight));      // the same ramp for every channel
            std::memcpy (lowWeight, bandLowWeight, sizeof (lowWeight));

            auto body1 = bodyState1[ch];
            auto body2 = bodyState2[ch];
            auto bodySum = bodyEnergy[ch];
            auto skirtLow = skirtState[ch];
            common = plainGain;                                      // the same ramp for every channel
            skirt = skirtWeight;

            for (size_t j = 0; j < count; ++j)
            {
                const auto in = added[j];

                for (size_t b = 0; b < numBands; ++b)
                {
                    const auto v3 = in - s2[b];
                    const auto v1 = bandC1[b] * s1[b] + bandC2[b] * v3;
                    const auto v2 = s2[b] + bandG[b] * v1;
                    s1[b] = 2.0f * v1 - s1[b];
                    s2[b] = 2.0f * v2 - s2[b];
                    const auto heard = bandHeard1[b] * v1 + bandHeard3[b] * v3;
                    energy[b] += heard * heard;
                    weight[b] += bandWeightStep[b];

                    if constexpr (lowPass)
                    {
                        lowWeight[b] += bandLowWeightStep[b];
                        part[b] = weight[b] * (bandHeld[b] * v1) + lowWeight[b] * v2;
                    }
                    else
                    {
                        part[b] = weight[b] * (bandHeld[b] * v1);
                    }
                }

                const auto held = ((part[0] + part[1]) + (part[2] + part[3]))
                                  + ((part[4] + part[5]) + (part[6] + part[7]))
                                  + ((part[8] + part[9]) + (part[10] + part[11]));

                // The body filter listens to the input.
                const auto v3 = x[j] - body2;
                const auto v1 = bodyC1 * body1 + bodyC2 * v3;
                const auto v2 = body2 + bodyG * v1;
                body1 = 2.0f * v1 - body1;
                body2 = 2.0f * v2 - body2;
                const auto heard = bodyHeard1 * v1 + bodyHeard3 * v3;
                bodySum += heard * heard;

                common += commonStep;
                added[j] = common * (in + held);

                if (skirtRunning)
                {
                    // the skirt: its cut of the one-pole low-pass of what the bank lets through
                    const auto v = (added[j] - skirtLow) * skirtA;
                    const auto low = v + skirtLow;
                    skirtLow = low + v;
                    skirt += skirtStep;
                    added[j] -= skirt * low;
                }
            }

            skirtState[ch] = skirtLow;

            std::memcpy (bandState1.data() + ch * numBands, s1, sizeof (s1));
            std::memcpy (bandState2.data() + ch * numBands, s2, sizeof (s2));
            std::memcpy (bandEnergy.data() + ch * numBands, energy, sizeof (energy));
            bodyState1[ch] = body1;
            bodyState2[ch] = body2;
            bodyEnergy[ch] = bodySum;
        }

        std::memcpy (bandWeight, weight, sizeof (weight));
        std::memcpy (bandLowWeight, lowWeight, sizeof (lowWeight));
        plainGain = common;
        skirtWeight = skirt;
    }

    //==============================================================================
    // The meter

    /** The meter as it is before it has heard anything, with no reading to show. */
    void clearMeter() noexcept
    {
        std::fill (meterState.begin(), meterState.end(), 0.0f);
        std::fill (meterSums.begin(), meterSums.end(), 0.0f);
        meterCount = 0;
        meterRangeLevel = meterBodyLevel = meterGateLevel = 0.0;
        meterOpen = false;
        meterWarm = 0;
        meterRest = 0;
        meterReading.store (meterNothing, std::memory_order_relaxed);
        heldBackReading.store (0u, std::memory_order_relaxed);
    }

    /** Everything about the meter that depends only on the sample rate: the top of the
        range, the grid its share of a pink spectrum is integrated on, the body filter and
        the body's share. */
    void prepareMeter() noexcept
    {
        const auto simpson = [] (int index, int size)
        {
            return index == 0 || index == size - 1 ? 1.0 / 3.0 : (index % 2 == 1 ? 4.0 / 3.0 : 2.0 / 3.0);
        };

        const auto top = std::min (meterTopHz, meterTopRatio * sampleRate);
        const auto topTan = juce::jlimit (1.0e-4, 1.0e3, std::tan (pi * top / sampleRate));

        meterPairs = (numChannels + 1) / 2;

        for (size_t i = 0; i < meterLanes; ++i)     // a lane with nothing in it stays at rest
        {
            meterC1[i] = 1.0f;
            meterC2[i] = meterG2[i] = meterA[i] = meterB[i] = meterD[i] = 0.0f;
        }

        // The low-pass at the top of the range. It is there at every sample rate: at 44.1 kHz
        // too there is room between the top of the range and Nyquist, and a pink spectrum
        // that runs on up there would read as much as 1.7 dB bright without it.
        for (size_t i = 4; i < 8; ++i)
            setMeterLowPass (i, topTan, auditionK[(i - 4) / 2]);

        // The range's share: the weights hold the spacing, Simpson's rule and the fixed
        // low-pass at the top; the filters on the edges are added when the range is known.
        {
            const auto bottom = std::min (meterGridBottomHz, 0.25 * top);
            const auto spacing = std::log (top / bottom) / (meterGridSize - 1);

            for (int m = 0; m < meterGridSize; ++m)
            {
                meterGridTan[m] = std::tan (pi * bottom * std::exp (m * spacing) / sampleRate);
                const auto x2 = (meterGridTan[m] / topTan) * (meterGridTan[m] / topTan);
                meterGridWeight[m] = spacing * simpson (m, meterGridSize) / (1.0 + x2 * x2 * x2 * x2);
            }
        }

        // The body: Smooth's filter again, with state of the meter's own.
        {
            const auto design = designBand (std::min (bodyHz, 0.1 * sampleRate), bodyQ, sampleRate);

            for (size_t i = 8; i < 10; ++i)             // "heard", as Smooth has it: heard1 v1 + heard3 v3
            {
                float g;
                setBandCoefs (design, g, meterC1[i], meterC2[i], meterB[i], meterA[i]);
                meterG2[i] = 2.0f * g;
            }

            const auto bottom = std::min (meterBottomHz, 0.25 * top);
            const auto spacing = std::log (top / bottom) / (meterBodyGridSize - 1);
            auto sum = 0.0;

            for (int m = 0; m < meterBodyGridSize; ++m)
                sum += spacing * simpson (m, meterBodyGridSize)
                       * design.heardPower (std::tan (pi * bottom * std::exp (m * spacing) / sampleRate));

            meterBodyReference = sum > 1.0e-12 && std::isfinite (sum) ? sum : 1.0;
        }

        meterCoef = 1.0 - std::exp (-ticksEvery / (meterTime * sampleRate));
        meterGateCoef = 1.0 - std::exp (-ticksEvery / (meterGateTime * sampleRate));
        meterWarmUpTicks = std::max (1, static_cast<int> (std::ceil (meterWarmUp * sampleRate / ticksEvery)));
        meterRestTicks = std::max (1, static_cast<int> (std::ceil (meterRestTime * sampleRate / ticksEvery)));

        metering = false;
        meterRangeKnown = false;
    }

    /** The range filters for the range as it stands, and what they (with the fixed
        low-pass at the top) leave of a pink spectrum: on every grid point

            |HP|^2 = x^8 / (1 + x^8)            the high-pass on the low edge, x = f / low
            L = 1 / D,  |D|^2 = 1 + y^8         the low-pass on the high edge, y = f / high
            |1 - c + c L|^2 = |(1 - c) D + c|^2 / (1 + y^8)

        with the frequencies warped as the trapezoidal filters warp them, so these are
        the responses of the filters that run, not of their prototypes. */
    void designMeter() noexcept
    {
        const auto low = std::min (std::exp2 (lowLog2.b), lowMaxHz * rangeScale);
        const auto high = std::max (std::min (std::exp2 (highLog2.b), highMaxHz * rangeScale), minEdgeRatio * low);
        const auto top = meterTopRatio * sampleRate;
        const auto highPassTan = juce::jlimit (1.0e-4, 1.0e3, std::tan (pi * std::min (low, top) / sampleRate));
        const auto lowPassTan = juce::jlimit (1.0e-4, 1.0e3, std::tan (pi * std::min (high, top) / sampleRate));
        const auto closedNow = juce::jlimit (0.0, 1.0, closed.b);
        const auto open = 1.0 - closedNow;

        const auto dampingProduct = static_cast<double> (auditionK[0]) * static_cast<double> (auditionK[1]);
        const auto dampingSum = static_cast<double> (auditionK[0]) + static_cast<double> (auditionK[1]);
        const auto highPassScale = 1.0 / highPassTan;
        const auto lowPassScale = 1.0 / lowPassTan;
        auto sum = 0.0;

        for (int m = 0; m < meterGridSize; ++m)
        {
            const auto x = meterGridTan[m] * highPassScale;
            const auto x2 = x * x;
            const auto x8 = (x2 * x2) * (x2 * x2);
            const auto y = meterGridTan[m] * lowPassScale;
            const auto y2 = y * y;
            const auto y8 = (y2 * y2) * (y2 * y2);
            const auto real = open * ((1.0 - y2) * (1.0 - y2) - dampingProduct * y2) + closedNow;
            const auto imaginary = open * dampingSum * y * (1.0 - y2);
            sum += meterGridWeight[m] * x8 * (real * real + imaginary * imaginary) / ((1.0 + x8) * (1.0 + y8));
        }

        meterRangeReference = sum > 1.0e-12 && std::isfinite (sum) ? sum : 1.0e-12;

        // The same filters on every band's centre: how much of each band the held-back reading counts.
        const auto topTan = std::tan (pi * std::min (meterTopHz, meterTopRatio * sampleRate) / sampleRate);

        for (int b = 0; b < numBands; ++b)
        {
            const auto x = centreTan[b] * highPassScale, y = centreTan[b] * lowPassScale, t = centreTan[b] / topTan;
            const auto x2 = x * x, y2 = y * y, t2 = t * t;
            const auto x8 = (x2 * x2) * (x2 * x2), y8 = (y2 * y2) * (y2 * y2), t8 = (t2 * t2) * (t2 * t2);
            const auto real = open * ((1.0 - y2) * (1.0 - y2) - dampingProduct * y2) + closedNow;
            const auto imaginary = open * dampingSum * y * (1.0 - y2);
            rangeShare[b] = bandOn[b] ? x8 * (real * real + imaginary * imaginary) / ((1.0 + x8) * (1.0 + y8) * (1.0 + t8)) : 0.0;
        }

        for (size_t i = 0; i < 4; ++i)
        {
            // The high-pass on the low edge: its output is v3 - (g + k) v1.
            const auto k = auditionK[i / 2];
            const auto g = static_cast<float> (highPassTan);
            meterC1[i] = 1.0f / (1.0f + g * (g + k));
            meterC2[i] = g * meterC1[i];
            meterG2[i] = 2.0f * g;
            meterA[i] = 1.0f;
            meterB[i] = -(g + k);

            // The low-pass on the high edge.
            setMeterLowPass (meterOpenLanes + i, lowPassTan, k);
        }

        // With the top fully open the low-pass on the high edge is not run, and holds no state.
        if (same (closedNow, 0.0) && meterClosed > 0.0f)
            for (size_t pair = 0; pair < static_cast<size_t> (meterPairs); ++pair)
                for (size_t part = 0; part < 3; ++part)     // its two states and its output
                    std::fill_n (meterState.begin() + static_cast<std::ptrdiff_t> (pair * meterPairStates + part * meterLanes + meterOpenLanes),
                                 meterLanes - meterOpenLanes, 0.0f);

        meterClosed = static_cast<float> (closedNow);
        meterLowLog2 = lowLog2.b;
        meterHighLog2 = highLog2.b;
        meterClosedAmount = closed.b;
        meterRangeKnown = true;
    }

    /** Once per control period: the detectors' sums over the period that has just ended
        become levels and a reading, and the range filters follow the range. */
    void meterControl() noexcept
    {
        if (! (meterWanted.load (std::memory_order_relaxed) && bypassTarget < 1.0))
        {
            if (metering)
            {
                clearMeter();
                metering = false;
            }

            return;
        }

        if (! metering)
        {
            clearMeter();
            metering = true;
        }

        // The meter's part of the health check. It is kept apart from the engine's: this is
        // a side measurement, and nothing that happens to it may reach the audio.
        auto healthy = std::isfinite (meterRangeLevel) && std::isfinite (meterBodyLevel) && std::isfinite (meterGateLevel);

        for (auto& s : meterState)
        {
            if (! std::isfinite (s))
                healthy = false;
            else if (std::abs (s) < 1.0e-15f)
                s = 0.0f;
        }

        // A level that no audio has is thrown away like a NaN. Smoothed with the others, a
        // burst of huge (but finite) samples would stand in the reading for many seconds
        // after it: the levels come down by 14 dB a second.
        const auto mostSum = meterMostLevel * std::max (1, meterCount);

        for (const auto sum : meterSums)
            healthy = healthy && static_cast<double> (sum) <= mostSum;     // not so for a NaN or an infinity either

        // And then the meter rests: such a burst is still ringing down in the engine's
        // filters (they have not been cleared: to the engine these were numbers like any
        // others), on its way through every level between there and the programme.
        if (! healthy || meterRest > 0)
        {
            const auto rest = healthy ? meterRest - 1 : meterRestTicks;
            clearMeter();
            meterRest = rest;
        }

        if (meterCount > 0)
        {
            auto rangeSum = 0.0, bodySum = 0.0;

            for (size_t pair = 0; pair < static_cast<size_t> (meterPairs); ++pair)
            {
                auto* sums = meterSums.data() + 4 * pair;
                rangeSum += static_cast<double> (sums[0]) + static_cast<double> (sums[1]);
                bodySum += static_cast<double> (sums[2]) + static_cast<double> (sums[3]);
                sums[0] = sums[1] = sums[2] = sums[3] = 0.0f;
            }

            const auto scale = 1.0 / meterCount;    // channels x samples: the mean over both
            const auto rangeNow = scale * rangeSum;
            const auto bodyNow = scale * bodySum;
            meterCount = 0;

            // Is there anything to measure? The body's level, followed quickly.
            meterGateLevel += meterGateCoef * (bodyNow - meterGateLevel);

            if (meterGateLevel < 1.0e-30)
                meterGateLevel = 0.0;

            if (! meterOpen && meterGateLevel > meterOpenLevel)
            {
                meterOpen = true;
                meterRangeLevel = meterBodyLevel = 0.0;
                meterWarm = 0;
            }
            else if (meterOpen && meterGateLevel < meterCloseLevel)
            {
                meterOpen = false;
            }

            // Both levels are taken relative to a pink spectrum before they are smoothed, so
            // that pink noise still reads 0 dB while the range is being moved. They start
            // from zero together, and their ratio is right from the first period on.
            auto reading = meterNothing;

            if (meterOpen)
            {
                meterRangeLevel += meterCoef * (rangeNow / meterRangeReference - meterRangeLevel);
                meterBodyLevel += meterCoef * (bodyNow / meterBodyReference - meterBodyLevel);
                meterWarm = std::min (meterWarm + 1, meterWarmUpTicks);

                if (meterWarm >= meterWarmUpTicks && meterBodyLevel > 1.0e-30)
                {
                    const auto db = static_cast<float> (juce::jlimit (-meterLimitDb, meterLimitDb,
                                                                      dbPerNeper * std::log ((meterRangeLevel + 1.0e-30) / meterBodyLevel)));
                    std::memcpy (&reading, &db, sizeof (reading));
                }
            }

            meterReading.store (reading, std::memory_order_relaxed);
        }

        // The filters are designed again only while the range is moving (or is not known yet).
        if (! (meterRangeKnown && same (lowLog2.b, meterLowLog2) && same (highLog2.b, meterHighLog2)
               && same (closed.b, meterClosedAmount)))
            designMeter();
    }

    /** One low-pass lane of the meter: its output is v2 = s2 + g v1. */
    void setMeterLowPass (size_t lane, double tangent, float k) noexcept
    {
        const auto g = static_cast<float> (tangent);
        meterC1[lane] = 1.0f / (1.0f + g * (g + k));
        meterC2[lane] = g * meterC1[lane];
        meterG2[lane] = 2.0f * g;
        meterA[lane] = 0.0f;
        meterB[lane] = g;
        meterD[lane] = 1.0f;
    }

    /** The meter's detectors for one segment. Reads the input (still in place), what has
        been added (with the crush on it); writes nothing but its own state.

        All the filters of two channels run side by side, one lane each, so that the
        compiler can turn the loop over the lanes into vector code, four filters at a
        time. Every lane is the same trapezoidal state-variable filter,

            v3 = in - s2,   v1 = c1 s1 + c2 v3,   s1 <- 2 v1 - s1,   s2 <- s2 + 2 g v1

        and puts out a v3 + b v1 + d s2 (with s2 as it was): the high-pass, the low-pass or
        the body's "heard", depending on a, b and d.

        Filters in series are a sample apart: each takes what the one before it put out one
        sample ago. That delays the range by a few samples and changes nothing in what is
        measured. The high edge's low-pass ends up two samples behind the top's, so it is
        blended with the top's output of two samples ago.
    */
    void meterSegment (float* const* io, int channels, int start, int length) noexcept
    {
        const auto perTick = static_cast<size_t> (ticksEvery);
        const auto count = static_cast<size_t> (length);
        const auto* mixRamp = coefRamp.data() + static_cast<size_t> (mixIndex) * perTick;
        const auto* gainRamp = coefRamp.data() + static_cast<size_t> (gainIndex) * perTick;
        const auto mixNow = current[mixIndex];
        const auto gainNow = current[gainIndex];
        const auto closedNow = meterClosed;
        const size_t lanes = closedNow > 0.0f ? meterLanes : meterOpenLanes;

        for (int first = 0; first < channels; first += 2)
        {
            const auto pair = static_cast<size_t> (first / 2);
            const auto stereo = first + 1 < channels;
            const auto* xLeft = io[first] + start;
            const auto* xRight = stereo ? io[first + 1] + start : xLeft;
            const auto* addedLeft = air.data() + static_cast<size_t> (first) * perTick;
            const auto* addedRight = stereo ? addedLeft + perTick : addedLeft;

            float s1[meterLanes], s2[meterLanes], out[meterLanes], before[2], sums[4];
            auto* stored = meterState.data() + pair * meterPairStates;
            std::memcpy (s1, stored, sizeof (s1));
            std::memcpy (s2, stored + meterLanes, sizeof (s2));
            std::memcpy (out, stored + 2 * meterLanes, sizeof (out));
            std::memcpy (before, stored + 3 * meterLanes, sizeof (before));
            std::memcpy (sums, meterSums.data() + 4 * pair, sizeof (sums));

            for (size_t j = 0; j < count; ++j)
            {
                // The output as it is without Delta, before the bypass crossfade.
                const auto mixed = ramping ? mixRamp[j] : mixNow;
                const auto gain = ramping ? gainRamp[j] : gainNow;
                const auto left = (mixed * addedLeft[j] + xLeft[j]) * gain;
                const auto right = stereo ? (mixed * addedRight[j] + xRight[j]) * gain : 0.0f;

                // Every filter's input: the signal, or what the filter before it has just put out.
                const float in[meterLanes] = { left, right, out[0], out[1],         // high-pass 1, 2
                                               out[2], out[3], out[4], out[5],      // top low-pass 1, 2
                                               left, right, 0.0f, 0.0f,             // body, spare
                                               out[6], out[7], out[12], out[13] };  // high-edge low-pass 1, 2
                const auto topLeft = before[0], topRight = before[1];   // the top, two samples ago
                before[0] = out[6];
                before[1] = out[7];

                for (size_t i = 0; i < lanes; ++i)
                {
                    const auto v3 = in[i] - s2[i];
                    const auto v1 = meterC1[i] * s1[i] + meterC2[i] * v3;
                    out[i] = meterA[i] * v3 + meterB[i] * v1 + meterD[i] * s2[i];
                    s1[i] = 2.0f * v1 - s1[i];
                    s2[i] = s2[i] + meterG2[i] * v1;
                }

                const auto rangeLeft = topLeft + closedNow * (out[14] - topLeft);
                const auto rangeRight = topRight + closedNow * (out[15] - topRight);
                sums[0] += rangeLeft * rangeLeft;
                sums[1] += rangeRight * rangeRight;
                sums[2] += out[8] * out[8];
                sums[3] += out[9] * out[9];
            }

            std::memcpy (stored, s1, sizeof (s1));
            std::memcpy (stored + meterLanes, s2, sizeof (s2));
            std::memcpy (stored + 2 * meterLanes, out, sizeof (out));
            std::memcpy (stored + 3 * meterLanes, before, sizeof (before));
            std::memcpy (meterSums.data() + 4 * pair, sums, sizeof (sums));
        }

        meterCount += channels * length;
    }

    //==============================================================================
    double sampleRate = 48000.0, rangeScale = 1.0;
    int numChannels = 2, ticksEvery = 32, countdown = 0;

    SectionDesigner designer;
    Smoother amount, lowLog2, highLog2, closed, mix, outputGain, dryLevel, smoothDepth;
    double smoothingCoef = 0.0;
    bool snapNextParams = true;

    float current[numCoefs] = {}, step[numCoefs] = {}, target[numCoefs] = {};
    bool ramping = false;

    // the lift's state, what is added and the band (per channel and segment), the crush's gain per sample
    std::vector<float> state1, state2, air, band, crushGain, coefRamp, a1Ramp;

    // The crush: what depends on the sample rate only ...
    AllpassChains crushChains;
    double crushAttackCoef = 0.0, crushReleaseCoef = 0.0, crushGainCoef = 0.0, crushRiseLoudCoef = 0.0, crushRiseQuietCoef = 0.0;
    double crushFallCoef = 0.0, crushSteadyCoef = 0.0, crushLongCoef = 0.0, crushMakeup = 1.0, crushThreshold = 1.0;
    double crushSmoothReleaseCoef = 0.0, crushSmoothThreshold = 1.0;

    // ... what depends on the range and the amount (and the range it was worked out for) ...
    double crushAverageCoef = 1.0, crushScale = 0.0, crushPink = 0.0;
    bool crushPinkKnown = false;
    float crushHighPassG = 0.0f;
    bool crushWanted = true, crushOn = true;     // off only for comparisons in the tests, from the next reset
    double crushLowLog2 = 0.0, crushHighLog2 = 0.0, crushAmount = -1.0;
    bool crushRangeKnown = false, crushListening = false;

    // ... and its state: the 90-degree pairs (crushPairStates for every pair of channels), the band's power per
    // sample of the segment, the quick level, the gain's two poles, the recent and long-term levels, the sums
    // over the control period (of the band's power, and of it times the square of the gain) and their 300 ms
    // levels, which say what the crush leaves of the power added lately
    std::vector<float> crushState, crushPower, crushHighPass;
    double crushAverage1 = 0.0, crushAverage = 0.0, crushQuick = 0.0, crushSteady1 = 0.0, crushSteady = 0.0, crushGain1 = 1.0, crushGain2 = 1.0;
    double crushRecent = 0.0, crushLong = 0.0, crushSum = 0.0, crushHeardSum = 0.0, crushIn = 0.0, crushOut = 0.0;
    double crushQuickSmooth = 0.0, crushSmoothGain1 = 1.0, crushSmoothGain2 = 1.0;   // Smooth's limiter ...
    bool crushSmoothing = false;
    float crushGuard = 0.0f, crushGuardTarget = 0.0f, crushGuardStep = 0.0f;         // ... and Smooth's guard near silence
    double crushPlainSum = 0.0, crushPlainOut = 0.0;    // what the crush alone would leave (Smooth's held-back reading)
    int crushCount = 0, crushAcquire = 0, crushAcquireSamples = 0, crushMoving = 0;

    double bypassPosition = 0.0, bypassTarget = 0.0, bypassStep = 0.0;

    // Delta's range filters
    std::vector<float> auditionState;
    float auditionHighPassG = 0.0f, auditionLowPassG = 0.0f, auditionClosed = 0.0f;
    bool auditioning = false;

    // Smooth: the bank (per band: g, 1 / (1 + g (g + k)), g times that, and the two outputs'
    // coefficients), its state for every channel, and the body filter
    static_assert (numBands == 12, "smoothSegment adds the bands up by hand");
    float bandG[numBands] = {}, bandC1[numBands] = {}, bandC2[numBands] = {};
    float bandHeld[numBands] = {}, bandHeard1[numBands] = {}, bandHeard3[numBands] = {};
    float bodyG = 0.0f, bodyC1 = 0.0f, bodyC2 = 0.0f, bodyHeard1 = 0.0f, bodyHeard3 = 0.0f;
    std::vector<float> bandState1, bandState2, bandEnergy, bodyState1, bodyState2, bodyEnergy;
    float bandWeight[numBands] = {}, bandWeightTarget[numBands] = {}, bandWeightStep[numBands] = {};
    float bandLowWeight[numBands] = {}, bandLowWeightTarget[numBands] = {}, bandLowWeightStep[numBands] = {};
    bool bandLowPass = false;                   // a band has a weight on its low-pass output

    // Smooth: what depends on the sample rate only ...
    bool bandOn[numBands] = {};
    double centreTan[numBands] = {}, gridTan[liftGridSize] = {};
    double liftWeights[numBands][liftGridSize] = {};

    // ... the bank as a product of cuts: every band's frequencies (tan (pi f / sr)) and every band's held output
    // on them ([band][other][frequency]); each band's damping, its pole and the residue of its own unit cut there
    // (in its own variable), every other band's held output on that pole; and the inverse of the bands' overlap
    // (what each third octave holds by itself, from the bands' powers)
    double pointTan[numBands][bandPoints] = {};
    double heldRe[numBands][numBands][bandPoints] = {}, heldIm[numBands][numBands][bandPoints] = {};
    double bandDamping[numBands] = {}, poleRe[numBands] = {}, poleIm[numBands] = {}, residueRe[numBands] = {}, residueIm[numBands] = {};
    double poleHeldRe[numBands][numBands] = {}, poleHeldIm[numBands][numBands] = {};
    double unmixBase[numBands][numBands] = {};
    int ceilingTicks = 1, momentTicks = 2;
    double bodyReference = 1.0;
    double bandLevelCoef = 0.0, bodyReleaseCoef = 0.0;

    // ... what depends on the lift ...
    double bandLift[numBands] = {};
    double addedRe[numBands][bandPoints] = {}, addedIm[numBands][bandPoints] = {};   // what it adds on the bands' frequencies
    double unmix[numBands][numBands] = {};      // the sharpening of the ceiling's levels (see computeLift)
    bool liftKnown = false;

    // ... and the detector's state
    double bandLevel[numBands] = {}, withheld[numBands] = {};
    double bodyLevel = 0.0, body = 0.0, bodyPower = 0.0;   // bodyPower: the last control period's, referred to pink

    // Smooth's law: what depends on the sample rate only (each band's centre, and what a
    // pink spectrum leaves in it without the lift) ...
    double bandCentre[numBands] = {}, bandPink[numBands] = {}, voicingShape[numBands] = {};
    double ceilingCoef = 0.0, middleCoef = 0.0, smoothAttackCoef = 0.0, smoothReleaseCoef = 0.0, heldBackCoef = 0.0, cutCoef = 0.0;
    double hissSharedReleaseCoef = 0.0;

    // ... what depends on the lift (the in-phase part of what is added, as bandLift has its power, and
    // the most a band may withhold) ...
    double pointReal[numBands] = {}, pointPower[numBands] = {};

    // ... and its own detectors: each band over 300 ms and over 60 ms, the body over 300 ms and the
    // balance drawn through it, and the held-back reading in dB
    double ceilingLevel[numBands] = {}, middleLevel[numBands] = {};
    int ceilingCount[numBands] = {};            // control periods in ceilingLevel's mean
    double cut[numBands] = {};                  // the bank's cuts (see solveCuts)
    double balanceLevel = 0.0, balanceSlow = 0.0, balance = 0.0, heldBackDb = 0.0;
    double hissShared = 0.0;                    // what the plain gain withholds for a hard "s" below the range
    double smoothGuard = 0.0;                   // Smooth at work (1) or idle near silence (0), from its law
    double curve[numBands] = {};                // the part of each band's lift the ceiling alone wants withheld
    double floorFor[numBands] = {};             // how far each band's cut may take the output under the dry signal

    // The skirt (see the header): every band's design (for its held output on the skirt's frequencies), the skirt's
    // corner (tan (pi f / sr), the sheen's high-pass corner as the lift stands), its low-pass on every band's
    // frequencies and on its own, what the lift adds on its own and every band's held output there; its cut, its
    // weight (interpolated per sample like the bands') and its low-pass's state for every channel
    BandDesign bandDesign[numBands] = {};
    float skirtG = 1.0f;
    double skirtAtRe[numBands][bandPoints] = {}, skirtAtIm[numBands][bandPoints] = {};
    double skirtLowRe[skirtPoints] = {}, skirtLowIm[skirtPoints] = {};
    double skirtAddedRe[skirtPoints] = {}, skirtAddedIm[skirtPoints] = {};
    double skirtHeldRe[numBands][skirtPoints] = {}, skirtHeldIm[numBands][skirtPoints] = {};
    double skirtCut = 0.0;
    float skirtWeight = 0.0f, skirtWeightTarget = 0.0f, skirtWeightStep = 0.0f;
    bool skirtRunning = false;
    std::vector<float> skirtState;

    // The bank's quick levels and every band's own usual level: what depends on the sample rate only ...
    double quickCoef[numBands] = {};
    double weightCoef = 0.0, ownCoef = 0.0, ownFastCoef = 0.0;
    int ownSnapTicks = 0, ownAcquireTicks = 0;

    // ... and their state: per band the quick level (two poles), the power added lately (in added units), its own
    // usual level (dB), and the counters of the time over its own level and of the acquisition; then Smooth's
    // plain gain on all that is added, interpolated per sample like the weights
    double quick1[numBands] = {}, quick[numBands] = {}, recentPower[numBands] = {}, own[numBands] = {};
    int risenTicks[numBands] = {}, acquireTicks[numBands] = {};
    bool armed[numBands] = {};
    float plainGain = 1.0f, plainGainTarget = 1.0f, plainGainStep = 0.0f;

    // The sheen: what depends on the sample rate only (the half-band and 90-degree chains) ...
    AllpassChains halfbandChains, splitterChains;
    bool sheenOversampled = true;
    float sheenKeep = 0.0f;

    // ... and its state: a block of sheenPairStates for every pair of channels, the copy of the lift
    // (as state1 and state2), and per segment what it adds to the input of that copy and its scale
    std::vector<float> sheenState, sheenLift1, sheenLift2, sheenAir, sheenScale;

    // The meter: what other threads see ...
    std::atomic<bool> meterWanted { false };
    std::atomic<std::uint32_t> meterReading { meterNothing };
    std::atomic<std::uint32_t> heldBackReading { 0u };   // the bits of a float, 0.0f while there is none

    // ... what depends on the sample rate only ...
    static_assert (meterLanes == 16 && meterOpenLanes == 12, "meterSegment knows which filter is in which lane");
    int meterPairs = 1;
    double meterGridTan[meterGridSize] = {}, meterGridWeight[meterGridSize] = {};
    double meterBodyReference = 1.0;
    double meterCoef = 0.0, meterGateCoef = 0.0;
    int meterWarmUpTicks = 1, meterRestTicks = 1;

    // ... what depends on the range (and the range it was worked out for) ...
    // (per lane: 1 / (1 + g (g + k)), g times that, 2 g, and the output's shares of v3, v1
    // and s2; the lanes of the top's low-pass and of the body depend on the sample rate only)
    float meterC1[meterLanes] = {}, meterC2[meterLanes] = {}, meterG2[meterLanes] = {};
    float meterA[meterLanes] = {}, meterB[meterLanes] = {}, meterD[meterLanes] = {};
    float meterClosed = 0.0f;
    double meterRangeReference = 1.0, rangeShare[numBands] = {};
    double meterLowLog2 = 0.0, meterHighLog2 = 0.0, meterClosedAmount = 0.0;
    bool meterRangeKnown = false;

    // ... and the detectors' state, which only the audio thread touches
    std::vector<float> meterState, meterSums;
    int meterCount = 0, meterWarm = 0, meterRest = 0;
    double meterRangeLevel = 0.0, meterBodyLevel = 0.0, meterGateLevel = 0.0;
    bool metering = false, meterOpen = false;
};

//==============================================================================
Engine::Engine() : impl (std::make_unique<Impl>())
{
    impl->prepare (48000.0, 2);
}

Engine::~Engine() = default;

void Engine::prepare (double sampleRate, int, int numChannels)
{
    impl->prepare (sampleRate, numChannels);
}

void Engine::reset() noexcept
{
    impl->reset();
}

void Engine::setParams (const EngineParams& newParams) noexcept
{
    impl->setParams (newParams);
}

void Engine::process (juce::AudioBuffer<float>& buffer) noexcept
{
    impl->process (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), buffer.getNumSamples());
}

int Engine::getLatencySamples() const noexcept
{
    return 0;
}

void Engine::setCrush (bool enabled) noexcept
{
    impl->setCrush (enabled);
}

void Engine::setMeteringEnabled (bool enabled) noexcept
{
    impl->setMeteringEnabled (enabled);
}

Metering Engine::getMetering() const noexcept
{
    return impl->getMetering();
}

} // namespace creme
