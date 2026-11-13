#include "CremeEngine.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// The signal path, everything in parallel with the untouched dry signal:
//
//   air = S3 (S2 (S1 (x))) - x      three second-order sections, each computed in "delta" form
//                                   (what the section adds to its input), so air is exactly zero
//                                   at Creme = 0 and is never the difference of two nearly
//                                   equal signals
//   c   = leveller (air)            a slow, channel-linked gain on the added signal only: unity
//                                   below its knee, it eases the lift on loud, bright events
//   q   = sheenGain * creme * sheen (x) / c
//   air = air + S3 (S2 (S1 (q))) - q
//                                   the sheen (see below): second harmonics of the octave below
//                                   the range, through a copy of the lift with its own state
//   air = common * (air + sum (w[k] * band[k] (air)))
//                                   the density and Smooth (see below): one plain gain for what
//                                   all bands have in common, and a band-pass gain on each band
//                                   for what differs; with neither at work, common is 1 and the
//                                   w[k] are 0
//   y   = (dry * x + mix * c * air) * outputGain
//                                   dry is 1, or 0 in Delta mode, where only what is added is
//                                   heard; it is smoothed like the mix and the output gain
//   out = raised-cosine crossfade between y and x when bypass changes, also in Delta mode
//
// S1 is a Butterworth high shelf at the low edge. S2 and S3 together are a Butterworth band
// shelf between the two edges. The lift moves from S1 to S2/S3 as the high edge comes down
// from 20 kHz to 18 kHz, so "open top" turns into "closed band" without a step.
//
// Every section is fitted to its analog prototype up to 0.9 x Nyquist, so the curve is the
// same at every sample rate without oversampling, and is realised as a trapezoidal
// state-variable filter, which stays well behaved while its coefficients move.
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
// amount and the range are doing.
//
// Smooth on the engine before the cream stage (setCreamStage (false), kept for comparisons;
// the plug-in's Smooth is further down). The ten inner bands can withhold, the listeners are
// only ever neighbours. From the band levels, smoothed, two things are measured, both ratios
// and so independent of the playback level:
//
//   prominence   the band's level over the mean level (in dB) of the bands two places below
//                and above it: a resonance or a piercing peak, whatever the spectral tilt
//   brightness   the band's level over the body of the input (a wide band-pass around
//                800 Hz, followed up at once and down slowly), which is 0 dB for a pink
//                spectrum: a hard "s", a cymbal wash, the whole top already loud
//
// A small floor is added to every level first, so that silence and what is next to it read
// as 0 dB on both counts and nothing is withheld. Each measure goes through a soft knee, the
// two are combined, and the result (smoothed, quick up and slower down) is how much of the
// lift to withhold on that band's centre. It is limited where the added signal is out of
// phase with the dry one (around the edges of the range), where a deep cut in what is added
// would push the output below the dry signal next to the band. Neighbouring bands overlap,
// so each band's share is divided by what all of them would do together on its centre. The
// weights w[k] are interpolated per sample.
//
// The leveller listens to the added signal as it was before Smooth, so Smooth only ever
// takes away: with Smooth on, the leveller's gain is exactly what it is with Smooth off,
// and once Smooth is off again nothing in the engine remembers that it was on. (Listening
// after Smooth, the leveller would hand back up to 2 dB of what Smooth had just withheld,
// to every band alike.)
//
// The cream stage: density and sheen, both on the added signal only, both scaled by the amount
// and exactly nothing at Creme = 0, with no control of their own. reference/creme_reference.py
// (CREAM, CreamControl, SheenDesign) is the same stage; every constant below is explained there.
//
// Density. Quiet high-frequency detail is lifted more than loud highs, loud peaks less, judged
// only against the signal itself. With the stage the bank above runs all the time, and once per
// control period every band k gets an amount m[k] (1 = the knob's own lift): the band behaves as
// if the knob stood at m[k] x its setting. All levels are levels of the input (as Smooth's) in dB:
//
//   L   the band's level: the largest of its quick level (two poles, 6 x 3 / f seconds, within
//       1-20 ms), its 20 ms level M and its neighbours' 50 ms levels less 2 dB per band (spill)
//   Q   the quick level alone;  O its own usual level (a one-second average of Q in dB, quicker once
//       Q has stayed 8 dB over it for 150 ms, following Q up at once for 30 ms after silence or
//       after the band was outside the lift);  T its programme level (M, up at once, down 1.5 s)
//   P   the programme: Smooth's body (up at once, down in 1.5 s);  N the body sounding now (20 ms)
//
//   loud    = knee (Q - O, 8, 14) (1 - knee (P - Q, 15, 25))         a peak against its own level
//   down    = max (6/11 knee (L - P, 1, 9), 4.5/11 loud)              steadily bright, or a peak
//   dark    = knee (N - L, 0, 10) (1 - loud)
//   exposed = knee (L - N, 6, 12) knee (P - L, 6, 16) knee ((P - N) - (T - M), 3, 9) (1 - loud) recent
//                                                                     quiet top-only moments
//   up      = max (dark, exposed) (1 - knee (P - Q, 30, 42))          not a noise floor
//   conf    = 1 - knee (T - P, 8, 18)                                 a track with little body: nominal
//   wanted  = 1 + conf (3/11 up - down);  m follows it down in 1 ms, up in 60 ms after 8 ms
//   gain[k] = (10^(G m / 20) - 1) / (10^(G / 20) - 1),  G = 11 dB x Creme
//
// ("recent" is 1 until the body has been 6 dB under the programme for 1 s, 0 after 2 s. The third
// factor of exposed: the body has fallen further under its programme level than the band has under
// its own, as in a breath or a tail; a fade lowers both alike and is not taken for quiet detail.) What the
// bands have in common, their gains weighted by the power added in each over 300 ms, is applied as
// one plain gain to everything added; only the rest goes through the bank, Smooth's share with it:
//
//   e[k] = gain[k] / common x kept[k] / shared - 1,  at most 0.4 x (most[k] / 0.95)^2 above 0
//          (a band-pass raises the level only where the added signal is in phase with the dry
//          one) and at least -most[k] below;  w[k] = e[k] |e[k]| / sum (overlap |e|)
//
// With Smooth off kept[k] and shared are exactly 1 and this is the density alone, to the bit.
// Pink noise reads 0 dB on every comparison: m = 1, and the curve is the knob's own.
//
// Smooth (the plug-in's: with the cream stage). Creme does not add to what is already bright or
// harsh, judged against the rest of the track; a dull top keeps its lift. Once per control
// period, from the bank's levels (referred to the input) and the density's detectors, every
// band k from 2 kHz up to the top listener (which withholds too: an open top lifts everything
// above the bank) gets a part W[k] of its lift (as the density leaves it) to withhold, the
// largest of these:
//
//   ceiling    the band over 300 ms against the balance: the body over 300 ms (as the meter has
//              it), or over 1.5 s when that is more. What is added raises the band's power by
//              1 + 2 v g re(a) + v^2 g^2 |a|^2 when a fraction v of it is kept (a: what the lift
//              adds, averaged over the band for a pink spectrum; g: the density's gain, the mix
//              and the leveller's gain, so the ceiling is on what is heard); v is the largest that
//              leaves the band at most ceilingDb over the balance. The slow levels count a burst
//              only steadyMarginDb over the band's own usual level (the density's), and the same
//              rule on the band's quick level, quickMarginDb higher, catches a sudden bright section
//   hiss       a hard "s" or a spitty transient: the quick level over the band's own usual level
//              by more than a band an octave away is over its own (a drum hit lifts them all),
//              not when far under the balance (a breath)
//   ring       a resonance: the band (100 ms, as it sounds now) over the bands two places either side
//   presence   2 to 6.4 kHz standing out over the line from the octave below (or the body) to the
//              octave above, near the balance
//
// all fading in from levelFloor (nothing to judge near silence). W follows quickly up (1 ms)
// and down in 60 ms; kept[k] = 1 - depth W[k]. The part of it that a broad stretch of bands
// shares is one plain gain on everything added, `shared`: the largest that leaves the bank at
// most broadCut to take from any band with a neighbour wanting as much (so one or two bands, a
// resonance or an "s", are the bank's alone). The bank takes the rest, e[k] = min (gain[k] / common, 1.4) x kept[k] / shared - 1 (at most smoothMost
// of a band, less where out of phase), and gives back at most smoothMore (times the phase
// factor). With Smooth on the weights move (by the depth) towards the overlap's inverse times
// e, which gives every centre exactly its share: a deep cut next to shallow ones needs that.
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
// 100 ms), so the harmonic's ratio to its source does not depend on the level. It is divided by
// the leveller's gain (which listens to the lift of the input alone) and lifted by its own copy of
// the lift, so the lift's curve, range and amount shape it, and it goes through the bank with
// everything else, where Smooth can withhold it. Every filter is minimum phase.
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

    // Amount and range
    constexpr double maxLiftDb    = 11.0;       // plateau lift at Creme = 100 %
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

    // Leveller, acting on the added signal only
    constexpr double weightingHz      = 6000.0;   // side-chain low-pass
    constexpr double weightingMatchHz = 16000.0;  // where that low-pass is matched to analog
    constexpr double detectorTime     = 0.001;    // three cascaded one-poles on the mean square
    constexpr double thresholdDb      = -24.0;
    constexpr double kneeDb           = 12.0;
    constexpr double slope            = 0.5;      // dB of reduction per dB over the threshold
    constexpr double maxReductionDb   = 6.0;
    constexpr double attackTime       = 0.002;
    constexpr double releaseTime      = 0.120;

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
    constexpr double prominenceLowDb  = 1.2;      // over the local envelope: withholding starts ...
    constexpr double prominenceHighDb = 3.3;      //   ... and is complete
    constexpr double brightnessLowDb  = 2.0;      // over a pink spectrum with the same body: starts ...
    constexpr double brightnessHighDb = 12.0;     //   ... and reaches brightnessMost
    constexpr double brightnessMost  = 0.75;      // brightness alone withholds this much of the most
    constexpr double mostWithheld    = 0.95;      // the largest part of the lift ever withheld
    constexpr double phaseMargin     = 1.5;       // safety factor on the out-of-phase part of the
                                                  //   added signal when the limit is worked out
    constexpr double withholdAttack  = 0.005;     // the withheld amount rises quickly ...
    constexpr double withholdRelease = 0.040;     //   ... and falls more slowly

    // Smooth with the cream stage (the plug-in's Smooth; the constants above are for the engine before the
    // stage). Levels are referred to the input and to a pink spectrum, as above, and are in dB.
    constexpr double ceilingDb       = 0.75;      // the pink ceiling: what is added may take a band this far over
                                                  //   the pink balance and no further (it lands within +1.5 dB)
    constexpr double ceilingTime     = 0.300;     // judged on the band and the body over this long (the meter's) ...
    constexpr double quickMarginDb   = 7.5;       //   ... and on the band's quick level, this much higher
    constexpr double steadyMarginDb  = 10.0;      // those slow levels count a burst only this far over the band's
                                                  //   own usual level (the burst is the quick rules' business)
    constexpr double guardDb         = 10.0;      // the body this far over levelFloor: Smooth fully at work
    constexpr double middleTime      = 0.100;     // resonance and presence: the bands over this long, at most
    constexpr double soundingDb      = 1.5;       //   this far over the band's quick level (what is left of a burst
    constexpr double usualDb         = 3.0;       //   is not a resonance) and this far over its own usual level
    constexpr double ringLowDb       = 1.0;       // resonance: a band over the mean of the bands two places either
    constexpr double ringHighDb      = 2.5;       //   side, from here, all of it here ...
    constexpr double ringGateLowDb   = -36.0;     //   ... once it is within this much of the balance ...
    constexpr double ringGateHighDb  = -24.0;     //   ... and fully from here
    constexpr double hissLowDb       = 4.0;       // a hard "s" or a spitty transient: a band's quick level over its
    constexpr double hissHighDb      = 10.0;      //   own usual level, from here, all of it here ...
    constexpr int    hissReach       = 3;         //   ... further over it than a band this many places away is
    constexpr double hissAloneLowDb  = 4.0;       //   over its own (a drum hit lifts them all), from here,
    constexpr double hissAloneHighDb = 8.0;       //   all of it here ...
    constexpr double hissGateLowDb   = 18.0;      //   ... unless it is this far under the balance (counts less) ...
    constexpr double hissGateHighDb  = 26.0;      //   ... or this far (not at all: a breath)
    constexpr double presenceTopHz   = 6400.0;    // presence: bands centred from 2 kHz up to here, over the line
    constexpr double presenceLowDb   = 1.5;       //   from the octave below (or the body) to the octave above,
    constexpr double presenceHighDb  = 4.5;       //   from here, all of it here ...
    constexpr double presenceGateLowDb  = -9.0;   //   ... once it is within this much of the balance ...
    constexpr double presenceGateHighDb = -3.0;   //   ... and fully from here
    constexpr double smoothAttack    = 0.001;     // what is withheld rises quickly ...
    constexpr double smoothRelease   = 0.060;     //   ... and falls more slowly
    constexpr double sharedFraction  = 0.1;       // bands whose pink power after the lift is this close to the
                                                  //   largest's decide the plain gain on all that is added ...
    constexpr double broadCut        = 0.35;      //   ... which leaves the bank at most this much to take from
    constexpr int    broadReach      = 1;         //   any stretch of bands this many places either side of a band
    constexpr double smoothMost      = 0.98;      // the bank takes at most this much of a band's lift
    constexpr double smoothMore      = 1.0;       //   and gives a band at most this much more than the plain gain
    constexpr double heldBackTime    = 0.150;     // the held-back reading: one pole on its dB ...
    constexpr double heldBackMostDb  = 40.0;      //   ... which reads no more than this (all of it, near enough)

    // The cream stage: density (dB are of plateau lift at Creme = 100 %, in proportion below)
    constexpr double densityUpDb     = 3.0;       // the most a band's lift grows ...
    constexpr double densityDownDb   = 6.0;       //   ... shrinks where the band is steadily bright ...
    constexpr double densityPeakDb   = 4.5;       //   ... and shrinks for a loud peak
    constexpr double brightLowDb     = 1.0;       // band over the programme's pink balance: the cut starts ...
    constexpr double brightHighDb    = 9.0;       //   ... and is complete
    constexpr double darkHighDb      = 10.0;      // band under the balance of the body sounding now: all the extra lift
    constexpr double exposedLowDb    = 6.0;       // band over the body sounding now: a top-only moment ...
    constexpr double exposedHighDb   = 12.0;
    constexpr double quietLowDb      = 6.0;       //   ... that is quiet detail this far under the programme's balance
    constexpr double quietHighDb     = 16.0;
    constexpr double fellLowDb       = 3.0;       //   ... while the body has fallen this much further under its
    constexpr double fellHighDb      = 9.0;       //   programme level than the band under its own (a fade: both alike)
    constexpr double gapDb           = 6.0;       // the body has gone when it is this far under the programme ...
    constexpr double gapLowTime      = 1.0;       //   ... and top-only moments stop being detail after this long (s) ...
    constexpr double gapHighTime     = 2.0;       //   ... to this long
    constexpr double floorLowDb      = 30.0;      // noise guard: a band this far under the programme's balance loses
    constexpr double floorHighDb     = 42.0;      //   its extra lift, all of it here
    constexpr double spreadDb        = 2.0;       // spill: a band is as loud as its neighbour less this, per band
    constexpr double quickBandTime   = 6.0;       // quick detector: bandwidth x time constant (two poles) ...
    constexpr double quickMinTime    = 0.001;     //   ... kept within these (s)
    constexpr double quickMaxTime    = 0.020;
    constexpr double spillTime       = 0.050;     // the level a band spills into its neighbours
    constexpr double weightTime      = 0.300;     // the common gain weighs the bands by the power added lately
    constexpr double moreMost        = 0.4;       // a band gets at most this much more than the common gain
    constexpr double amountAttack    = 0.001;     // m moves down quickly ...
    constexpr double amountHold      = 0.008;     //   ... waits this long after it last moved down ...
    constexpr double amountRelease   = 0.060;     //   ... and moves up slowly
    constexpr double ownTime         = 1.0;       // the band's own usual level (an average in dB) ...
    constexpr double ownSnapTime     = 0.150;     //   ... catches up once the band has stayed ownLowDb over it this long ...
    constexpr double ownFastTime     = 0.050;     //   ... with this time constant
    constexpr double ownAcquireTime  = 0.030;     // after silence or blindness it follows the band up for this long
    constexpr double blindFraction   = 1.0e-3;    // a band whose pink reference after the lift is this far under
                                                  //   the most-lifted band's is outside the lift: not a level of the input
    constexpr double ownLowDb        = 8.0;       // over its own usual level: a band starts to be a loud peak ...
    constexpr double ownHighDb       = 14.0;      //   ... and is one fully
    constexpr double peakGateLowDb   = 15.0;      // unless it is this far under the programme's balance (counts less) ...
    constexpr double peakGateHighDb  = 25.0;      //   ... or this far (not at all: a breath is not a peak)
    constexpr double bodyLowDb       = 8.0;       // a band's programme level this far over the programme's balance: a
    constexpr double bodyHighDb      = 18.0;      //   track with little body, and here the density stands down

    // The cream stage: sheen
    constexpr double sheenGain       = 0.0145;    // the harmonic's level against its source's envelope, at 100 %
    constexpr double sheenHighPassRatio = 0.45;   // source band: 4th-order high-pass at this x the low edge ...
    constexpr double sheenLowPassHz  = 10000.0;   //   ... 2nd-order low-pass at the low edge or here
    constexpr double sheenTopRatio   = 0.45;      // neither above this x the sample rate
    constexpr double sheenEnvelopeTime = 0.100;   // the envelope falls with this time constant
    constexpr double sheenFloor      = 1.0e-5;    // added to it: below -100 dBFS the sheen fades away
    constexpr double sheenOversampleBelow = 80000.0;  // twice the sample rate below this
    constexpr int    halfbandCount   = 7;         // half-band all-pass coefficients ...
    constexpr double halfbandTransition = 0.02;   //   ... transition band +- this x the doubled rate
    constexpr int    splitterCount   = 5;         // 90-degree pair: 2 x this + 1 first-order sections ...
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
    constexpr int cremeIndex  = sheenLowPassIndex + 1;   // and the amount, which scales the sheen
    constexpr int numCoefs    = cremeIndex + 1;
    constexpr int numSheenSections = 3;                  // its source band: two high-pass sections, one low-pass

    // The sheen's state for a pair of channels, in one block of floats
    constexpr int sheenSourceStates = 2 * 2 * numSheenSections;              // per channel, two per section
    constexpr int sheenChainStates  = 2 * maxAllpass * allpassLanes;         // x[n-1] and y[n-1] of every section
    constexpr int sheenUpAt         = sheenSourceStates;
    constexpr int sheenDownAt       = sheenUpAt + sheenChainStates;
    constexpr int sheenSplitAt      = sheenDownAt + sheenChainStates;
    constexpr int sheenEnvelopeAt   = sheenSplitAt + sheenChainStates;
    constexpr int sheenPairStates   = sheenEnvelopeAt + 2;

    static_assert (std::atomic<std::uint32_t>::is_always_lock_free && std::atomic<bool>::is_always_lock_free,
                   "the meter is read without locks");

    inline bool same (double a, double b) noexcept  { return juce::exactlyEqual (a, b); }
    inline bool same (float a, float b) noexcept    { return juce::exactlyEqual (a, b); }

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

    /** Gain reduction in dB (zero or more) for a detector level in dB. */
    double levellerReductionDb (double levelDb) noexcept
    {
        const auto over = levelDb - thresholdDb;
        const auto halfKnee = 0.5 * kneeDb;

        if (over <= -halfKnee)
            return 0.0;

        const auto f = over >= halfKnee ? over : (over + halfKnee) * (over + halfKnee) / (2.0 * kneeDb);
        return maxReductionDb * std::tanh (slope * f / maxReductionDb);
    }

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

        /** The real part of "held" at that frequency. */
        double heldInPhase (double tangent) const noexcept
        {
            const auto x2 = (tangent / g) * (tangent / g);
            return k * k * x2 / ((1.0 - x2) * (1.0 - x2) + k * k * x2);
        }
    };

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

    /** The largest w for which 1 + a (1 - w / (1 + ju)) never falls below 1 in magnitude for
        any u: the deepest cut in the added signal a (relative to the dry signal) that does
        not push the output below the dry signal next to the band. With A = |a|,
        c = cos (arg a), s = sin (arg a) and v = 1 - w it is the root of

            ((2c + A) A - s^2) v^2 + (2c (2c + A) + 2 s^2) v - s^2 = 0

        The out-of-phase part s is taken phaseMargin times larger than it is, because
        neighbouring bands that withhold together turn the phase further than one alone.
    */
    double mostWithheldFor (double real, double imaginary) noexcept
    {
        const auto size = std::hypot (real, imaginary);

        if (! (size > 0.0) || ! std::isfinite (size))
            return 0.0;

        const auto c = real / size;
        const auto s2 = (phaseMargin * imaginary / size) * (phaseMargin * imaginary / size);
        const auto lead = 2.0 * c + size;

        if (lead <= 0.0)
            return 0.0;

        const auto qa = lead * size - s2;
        const auto qb = 2.0 * c * lead + 2.0 * s2;
        double v;

        if (std::abs (qa) > 1.0e-9 * qb)
        {
            const auto discriminant = qb * qb + 4.0 * qa * s2;

            if (discriminant < 0.0)
                return 0.0;

            v = (-qb + std::sqrt (discriminant)) / (2.0 * qa);
        }
        else
        {
            v = qb > 0.0 ? s2 / qb : 1.0;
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

        // Side-chain weighting: a one-pole low-pass matched to analog at DC and at 16 kHz
        // (or just below Nyquist when the sample rate is too low for that).
        {
            const auto matchHz = std::min (weightingMatchHz, 0.45 * sampleRate);
            const auto pole = std::exp (-2.0 * pi * weightingHz / sampleRate);
            const auto wm = 2.0 * pi * matchHz / sampleRate;
            const auto atDc = (1.0 - pole) * (1.0 - pole);
            const auto analog = 1.0 / (1.0 + (matchHz / weightingHz) * (matchHz / weightingHz));
            const auto atMatch = analog * (1.0 + pole * pole - 2.0 * pole * std::cos (wm));
            const auto c1 = (atDc - atMatch) / (1.0 - std::cos (wm));
            const auto atNyquist = std::max (atDc - 2.0 * c1, 0.0);
            weightB0 = static_cast<float> (0.5 * (std::sqrt (atDc) + std::sqrt (atNyquist)));
            weightB1 = static_cast<float> (0.5 * (std::sqrt (atDc) - std::sqrt (atNyquist)));
            weightPole = static_cast<float> (pole);
        }

        detectorCoef = 1.0 - std::exp (-1.0 / (detectorTime * sampleRate));
        attackCoef = 1.0 - std::exp (-ticksEvery / (attackTime * sampleRate));
        releaseCoef = 1.0 - std::exp (-ticksEvery / (releaseTime * sampleRate));

        const auto perChannel = static_cast<size_t> (numChannels);
        const auto perTick = static_cast<size_t> (ticksEvery);
        state1.assign (numSections * perChannel, 0.0f);
        state2.assign (numSections * perChannel, 0.0f);
        weightIn.assign (perChannel, 0.0f);
        weightOut.assign (perChannel, 0.0f);
        air.assign (perChannel * perTick, 0.0f);
        power.assign (perTick, 0.0f);
        levelGain.assign (perTick, 0.0f);
        coefRamp.assign (numCoefs * perTick, 0.0f);
        a1Ramp.assign ((numSections + numSheenSections) * perTick, 0.0f);

        prepareSmooth();
        prepareCream();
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
        cream = creamWanted;
        clearSignalState();
        countdown = 0;
        snapToTargets();
        snapNextParams = true;
    }

    void setCreamStage (bool enabled) noexcept
    {
        creamWanted = enabled;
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
    }

    void clearSignalState() noexcept
    {
        std::fill (state1.begin(), state1.end(), 0.0f);
        std::fill (state2.begin(), state2.end(), 0.0f);
        std::fill (weightIn.begin(), weightIn.end(), 0.0f);
        std::fill (weightOut.begin(), weightOut.end(), 0.0f);
        detector1 = detector2 = detector3 = 0.0;
        reductionDb = 0.0;
        levelCurrent = levelTarget = 1.0f;
        levelStep = 0.0f;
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
        for (auto* states : { &bandState1, &bandState2, &bandEnergy, &bodyState1, &bodyState2, &bodyEnergy })
            std::fill (states->begin(), states->end(), 0.0f);

        for (int b = 0; b < numBands; ++b)
        {
            bandLevel[b] = withheld[b] = 0.0;
            bandWeight[b] = bandWeightTarget[b] = bandWeightStep[b] = 0.0f;

            // the density's detectors and amounts
            quick1[b] = quick[b] = recentPower[b] = spill[b] = programme[b] = 0.0;
            own[b] = dbPerNeper * std::log (levelFloor);
            bandAmount[b] = 1.0;
            holdTicks[b] = risenTicks[b] = acquireTicks[b] = 0;
            armed[b] = true;

            // Smooth's own detectors (with the cream stage)
            ceilingLevel[b] = middleLevel[b] = 0.0;
        }

        balanceLevel = balanceSlow = balance = bodyPower = 0.0;
        heldBackDb = 0.0;
        bodyLevel = body = 0.0;
        bodyGone = 0.0;
        densityCommon = densityCommonTarget = 1.0f;
        densityCommonStep = 0.0f;
        smoothAwake = false;
        liftKnown = false;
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
            bandG[b] = bandC1[b] = bandC2[b] = bandHeld[b] = bandHeard1[b] = bandHeard3[b] = 0.0f;

            if (! bandOn[b])    // all its coefficients are zero: it stays silent and costs nothing more
                continue;

            designs[b] = designBand (centre, bandQ, sampleRate);
            setBandCoefs (designs[b], bandG[b], bandC1[b], bandC2[b], bandHeard1[b], bandHeard3[b]);
            bandHeld[b] = static_cast<float> (designs[b].k);
            centreTan[b] = std::tan (pi * centre / sampleRate);
        }

        for (int b = 0; b < numBands; ++b)
        {
            bandCentre[b] = b == numBands - 1 ? topListenerHz : firstBandHz * std::exp2 ((b - 1) / 3.0);
            bandPink[b] = 0.0;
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

        for (int i = 0; i < numBands; ++i)
            for (int j = 0; j < numBands; ++j)
                overlap[i][j] = ! (bandOn[i] && bandOn[j]) ? 0.0
                                    : i == j ? 1.0 : designs[j].heldInPhase (centreTan[i]);

        // The inverse of the overlap between the bands that can withhold (1 and up; a band that is off
        // is a row and a column of the identity): the weights that give each centre exactly its share.
        {
            double a[numBands][numBands], inverse[numBands][numBands];

            for (int i = 0; i < numBands; ++i)
                for (int j = 0; j < numBands; ++j)
                {
                    const auto inside = i > 0 && j > 0 && bandOn[i] && bandOn[j];
                    a[i][j] = inside ? overlap[i][j] : (i == j ? 1.0 : 0.0);
                    inverse[i][j] = i == j ? 1.0 : 0.0;
                }

            for (int c = 0; c < numBands; ++c)      // Gauss-Jordan with partial pivoting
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
                    overlapInverse[i][j] = i > 0 && j > 0 && bandOn[i] && bandOn[j] && std::isfinite (inverse[i][j]) ? inverse[i][j] : 0.0;
        }

        const auto bodyDesign = designBand (std::min (bodyHz, 0.1 * sampleRate), bodyQ, sampleRate);
        setBandCoefs (bodyDesign, bodyG, bodyC1, bodyC2, bodyHeard1, bodyHeard3);
        bodyReference = 0.0;

        for (int m = 0; m < bodyGridSize; ++m)
            bodyReference += gridStep * (m == 0 || m == bodyGridSize - 1 ? 0.5 : 1.0)
                             * bodyDesign.heardPower (std::tan (pi * gridTop * std::exp2 (-m / static_cast<double> (liftGridPerOctave)) / sampleRate));

        bandLevelCoef = 1.0 - std::exp (-ticksEvery / (bandLevelTime * sampleRate));
        bodyReleaseCoef = 1.0 - std::exp (-ticksEvery / (bodyReleaseTime * sampleRate));
        withholdAttackCoef = 1.0 - std::exp (-ticksEvery / (withholdAttack * sampleRate));
        withholdReleaseCoef = 1.0 - std::exp (-ticksEvery / (withholdRelease * sampleRate));

        ceilingCoef = 1.0 - std::exp (-ticksEvery / (ceilingTime * sampleRate));
        middleCoef = 1.0 - std::exp (-ticksEvery / (middleTime * sampleRate));
        smoothAttackCoef = 1.0 - std::exp (-ticksEvery / (smoothAttack * sampleRate));
        smoothReleaseCoef = 1.0 - std::exp (-ticksEvery / (smoothRelease * sampleRate));
        heldBackCoef = 1.0 - std::exp (-ticksEvery / (heldBackTime * sampleRate));
    }

    /** Everything about the cream stage that depends only on the sample rate. */
    void prepareCream() noexcept
    {
        const auto perTick = static_cast<double> (ticksEvery);

        for (int b = 0; b < numBands; ++b)
        {
            const auto centre = b == numBands - 1 ? topListenerHz : firstBandHz * std::exp2 ((b - 1) / 3.0);
            const auto time = juce::jlimit (quickMinTime, quickMaxTime, quickBandTime * bandQ / centre);
            quickCoef[b] = 1.0 - std::exp (-perTick / (0.5 * time * sampleRate));    // two poles, half the time each
        }

        amountAttackCoef = 1.0 - std::exp (-perTick / (amountAttack * sampleRate));
        amountReleaseCoef = 1.0 - std::exp (-perTick / (amountRelease * sampleRate));
        weightCoef = 1.0 - std::exp (-perTick / (weightTime * sampleRate));
        spillCoef = 1.0 - std::exp (-perTick / (spillTime * sampleRate));
        ownCoef = 1.0 - std::exp (-perTick / (ownTime * sampleRate));
        ownFastCoef = 1.0 - std::exp (-perTick / (ownFastTime * sampleRate));
        amountHoldTicks = static_cast<int> (std::lround (amountHold * sampleRate / perTick));
        ownSnapTicks = static_cast<int> (std::lround (ownSnapTime * sampleRate / perTick));
        ownAcquireTicks = static_cast<int> (std::lround (ownAcquireTime * sampleRate / perTick));
        tickSeconds = perTick / sampleRate;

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
    void computeLift() noexcept
    {
        // What is added, H - 1, at one frequency: built up section by section, so it is
        // never the difference of two nearly equal numbers.
        const auto addedAt = [this] (double tangent, double& real, double& imaginary)
        {
            real = imaginary = 0.0;

            for (int q = 0; q < numSections; ++q)
            {
                const auto x = tangent / static_cast<double> (current[4 * q]);
                const auto k = static_cast<double> (current[4 * q + 1]);
                const auto numeratorReal = -static_cast<double> (current[4 * q + 2]) * x * x;
                const auto numeratorImaginary = static_cast<double> (current[4 * q + 3]) * x;
                const auto denominatorReal = 1.0 - x * x;
                const auto denominatorImaginary = k * x;
                const auto scale = 1.0 / (denominatorReal * denominatorReal + denominatorImaginary * denominatorImaginary);
                const auto sectionReal = (numeratorReal * denominatorReal + numeratorImaginary * denominatorImaginary) * scale;
                const auto sectionImaginary = (numeratorImaginary * denominatorReal - numeratorReal * denominatorImaginary) * scale;
                const auto nextReal = real + sectionReal + real * sectionReal - imaginary * sectionImaginary;
                imaginary = imaginary + sectionImaginary + real * sectionImaginary + imaginary * sectionReal;
                real = nextReal;
            }
        };

        for (int b = 0; b < numBands; ++b)
            bandLift[b] = bandMost[b] = bandReal[b] = smoothMostOf[b] = 0.0;

        for (int m = 0; m < liftGridSize; ++m)
        {
            double real, imaginary;
            addedAt (gridTan[m], real, imaginary);
            const auto size2 = real * real + imaginary * imaginary;

            for (int b = 0; b < numBands; ++b)
            {
                bandLift[b] += liftWeights[b][m] * size2;
                bandReal[b] += liftWeights[b][m] * real;
            }
        }

        for (int b = 0; b < numBands; ++b)
        {
            if (! bandOn[b])
                continue;

            double real, imaginary;
            addedAt (centreTan[b], real, imaginary);
            const auto most = mostWithheldFor (real, imaginary);
            bandMost[b] = std::min (mostWithheld, most);
            smoothMostOf[b] = std::min (smoothMost, most);
        }
    }

    /** Coefficients for the smoothed parameter values as they stand. */
    void computeCoefs (float* out) noexcept
    {
        const auto liftDb = maxLiftDb * amount.b;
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
        out[cremeIndex] = static_cast<float> (amount.b);
    }

    /** Runs once every ticksEvery samples. */
    void controlTick (int channels) noexcept
    {
        // State that has decayed below -300 dBFS is cleared rather than left to turn into
        // denormals, and state poisoned by a NaN or infinity from the host is thrown away.
        auto healthy = std::isfinite (detector1) && std::isfinite (detector2) && std::isfinite (detector3)
                       && std::isfinite (reductionDb) && std::isfinite (levelCurrent)
                       && std::isfinite (bodyLevel) && std::isfinite (body);

        for (int b = 0; b < numBands; ++b)
            healthy = healthy && std::isfinite (bandLevel[b]) && std::isfinite (withheld[b]) && std::isfinite (bandWeight[b])
                      && std::isfinite (quick1[b]) && std::isfinite (quick[b]) && std::isfinite (recentPower[b])
                      && std::isfinite (spill[b]) && std::isfinite (programme[b]) && std::isfinite (own[b])
                      && std::isfinite (bandAmount[b]) && std::isfinite (ceilingLevel[b]) && std::isfinite (middleLevel[b]);

        healthy = healthy && std::isfinite (bodyGone) && std::isfinite (densityCommon)
                  && std::isfinite (balanceLevel) && std::isfinite (balanceSlow) && std::isfinite (balance) && std::isfinite (heldBackDb);

        for (auto* states : { &state1, &state2, &weightIn, &weightOut, &auditionState,
                              &bandState1, &bandState2, &bandEnergy, &bodyState1, &bodyState2, &bodyEnergy,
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

        if (detector1 < 1.0e-30) detector1 = 0.0;
        if (detector2 < 1.0e-30) detector2 = 0.0;
        if (detector3 < 1.0e-30) detector3 = 0.0;

        // Land exactly on the values the last ramps were heading for.
        if (! same (levelStep, 0.0f))
            levelCurrent = levelTarget;

        if (smoothAwake)
        {
            std::memcpy (bandWeight, bandWeightTarget, sizeof (bandWeight));
            densityCommon = densityCommonTarget;
        }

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

        // Leveller: detector level to a smoothed gain, ramped over the coming segment.
        const auto levelDb = 10.0 * std::log10 (detector3 + 1.0e-20);
        const auto wanted = levellerReductionDb (levelDb);
        reductionDb += (wanted > reductionDb ? attackCoef : releaseCoef) * (wanted - reductionDb);

        if (reductionDb < 1.0e-7 && same (wanted, 0.0))
            reductionDb = 0.0;

        levelTarget = static_cast<float> (std::pow (10.0, -reductionDb / 20.0));
        levelStep = (levelTarget - levelCurrent) / static_cast<float> (ticksEvery);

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

        // With the cream stage the bank is always awake: the density needs it, and Smooth's
        // share is scaled by its depth.
        if (cream)
        {
            smoothAwake = true;

            if (! liftKnown)
            {
                computeLift();
                liftKnown = true;
            }

            creamControl (channels);
            return;
        }

        // Smooth alone is awake while its depth is not exactly zero, or is on its way up from zero.
        // Asleep, it holds no state: the next time it wakes it starts as a new engine would.
        if (same (current[depthIndex], 0.0f) && ! (ramping && ! same (target[depthIndex], 0.0f)))
        {
            if (smoothAwake)
                clearSmooth();

            return;
        }

        smoothAwake = true;

        // The lift as the sections stand in `current`: at the end of the period the band
        // levels were measured over. (What is moving has only written new targets so far.)
        if (! liftKnown)
        {
            computeLift();
            liftKnown = true;
        }

        smoothControl (channels);
    }

    /** Band powers of the last control period in, the weights for the coming one out. */
    void smoothControl (int channels) noexcept
    {
        double bandPower[numBands];
        smoothLevels (channels, bandPower);
        smoothBefore();
        smoothWeights();
        heldBackReading.store (0u, std::memory_order_relaxed);   // 0.0f: this Smooth does not say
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

    /** Smooth on the engine before the cream stage: how much it wants withheld on each band, from
        the levels and the body. */
    void smoothBefore() noexcept
    {
        // 2) How much each band sticks out, and how much of the lift to withhold on its
        //    centre. The floor keeps every ratio at 0 dB for silence and near it.
        double levelDb[numBands];

        for (int b = 0; b < numBands; ++b)
            levelDb[b] = dbPerNeper * std::log (bandLevel[b] + levelFloor);

        const auto bodyDb = dbPerNeper * std::log (body + levelFloor);

        for (int b = 1; b < numBands - 1; ++b)
        {
            if (! bandOn[b])
                continue;

            const auto below = std::max (b - envelopeReach, 0);
            const auto above = std::min (b + envelopeReach, numBands - 1);

            // At low sample rates there may be nothing above to compare with.
            const auto envelope = bandOn[above] ? 0.5 * (levelDb[below] + levelDb[above]) : levelDb[below];
            const auto prominence = levelDb[b] - envelope;
            const auto brightness = levelDb[b] - bodyDb;
            const auto wanted = bandMost[b] * (1.0 - (1.0 - knee (prominence, prominenceLowDb, prominenceHighDb))
                                                         * (1.0 - brightnessMost * knee (brightness, brightnessLowDb, brightnessHighDb)));

            withheld[b] += (wanted > withheld[b] ? withholdAttackCoef : withholdReleaseCoef) * (wanted - withheld[b]);

            if (withheld[b] < 1.0e-7 && same (wanted, 0.0))
                withheld[b] = 0.0;
        }
    }

    /** Smooth alone: the weights for the coming period from what it wants withheld. */
    void smoothWeights() noexcept
    {
        // 3) Neighbouring bands overlap. Dividing each band's share by what all of them
        //    together would do on its centre keeps the total at the wanted depth: exact for
        //    one band alone, for equal neighbours and for all bands alike.
        for (int b = 1; b < numBands - 1; ++b)
        {
            auto weight = 0.0;

            if (withheld[b] > 0.0)
            {
                auto total = 0.0;

                for (int other = 1; other < numBands - 1; ++other)
                    total += overlap[b][other] * withheld[other];

                weight = withheld[b] * withheld[b] / total;
            }

            bandWeightTarget[b] = static_cast<float> (weight);
            bandWeightStep[b] = (bandWeightTarget[b] - bandWeight[b]) / static_cast<float> (ticksEvery);
        }
    }

    /** The cream stage's control: Smooth's detectors, then the density. Band powers of the last
        control period in; the common gain and the weights for the coming one out. */
    void creamControl (int channels) noexcept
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

        // The detectors, all referred to the input: quick (two poles), the power added lately
        // (the common gain's weights, in added units), what spills (50 ms) and the band's
        // programme level (up at once, down like the body).
        for (int b = 0; b < numBands; ++b)
        {
            if (! bandOn[b])
                continue;

            const auto in = bandLift[b] > 1.0e-30 ? bandPower[b] / bandLift[b] : 0.0;
            quick1[b] += quickCoef[b] * (in - quick1[b]);
            quick[b] += quickCoef[b] * (quick1[b] - quick[b]);
            recentPower[b] += weightCoef * (bandPower[b] - recentPower[b]);
            spill[b] += spillCoef * (in - spill[b]);

            if (bandLevel[b] > programme[b])
                programme[b] = bandLevel[b];
            else
                programme[b] += bodyReleaseCoef * (bandLevel[b] - programme[b]);

            // Smooth's: the band over 300 ms (the ceiling) and over 100 ms (resonance, presence), both of
            // what the band does steadily: a burst far over its own usual level (a hard "s", a hit) is the
            // quick rules' business, and counts here only as far as steadyMarginDb over that level (the
            // level of the last control period: own is brought up to date below).
            const auto steady = std::min (in, std::exp ((own[b] + steadyMarginDb) / dbPerNeper));
            ceilingLevel[b] += ceilingCoef * (steady - ceilingLevel[b]);
            middleLevel[b] += middleCoef * (steady - middleLevel[b]);

            // decayed below -300 dB: cleared, like the rest of the state, rather than left to turn into denormals
            for (auto* state : { &quick1[b], &quick[b], &recentPower[b], &spill[b], &programme[b], &ceilingLevel[b], &middleLevel[b] })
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

        const auto programmeDb = db (body);     // the programme: up at once, down slowly
        const auto nowDb = db (bodyLevel);      // the body that sounds now

        // Each band's level in dB: the largest of its quick level (a rising edge counts at once),
        // its 20 ms level (which moves like the body's) and what its neighbours spill into it.
        // Its own usual level: an average of the quick level in dB, which catches up once the
        // band has stayed well over it for longer than a peak lasts (a new level).
        double levelDb[numBands], quickDb[numBands], spillDb[numBands];

        for (int b = 0; b < numBands; ++b)
        {
            levelDb[b] = quickDb[b] = 0.0;
            spillDb[b] = -1.0e9;

            if (! bandOn[b])
                continue;

            levelDb[b] = db (std::max (quick[b], bandLevel[b]));
            quickDb[b] = db (quick[b]);
            risenTicks[b] = quickDb[b] > own[b] + ownLowDb ? std::min (risenTicks[b] + 1, ownSnapTicks) : 0;
            own[b] += (risenTicks[b] >= ownSnapTicks ? ownFastCoef : ownCoef) * (quickDb[b] - own[b]);

            if (acquireTicks[b] > 0 && quickDb[b] > own[b])
                own[b] = quickDb[b];

            spillDb[b] = db (spill[b]);
        }

        for (int b = 1; b < numBands; ++b)              // spilling upwards ...
            spillDb[b] = std::max (spillDb[b], spillDb[b - 1] - spreadDb);

        for (int b = numBands - 2; b >= 0; --b)         // ... and downwards
            spillDb[b] = std::max (spillDb[b], spillDb[b + 1] - spreadDb);

        const auto bodyFell = programmeDb - nowDb;
        bodyGone = bodyFell > gapDb ? std::min (bodyGone + tickSeconds, gapHighTime) : 0.0;
        const auto recent = 1.0 - knee (bodyGone, gapLowTime, gapHighTime);

        // The law, band by band, and the gain each band's added signal should get.
        const auto span = (std::log (10.0) / 20.0) * maxLiftDb * amount.b;
        const auto perSpan = span >= 1.0e-6 ? 1.0 / std::expm1 (span) : 0.0;
        double gain[numBands] = {};
        auto total = 0.0, sum = 0.0;

        for (int b = 1; b < numBands - 1; ++b)
        {
            if (! bandOn[b])
                continue;

            const auto level = std::max (levelDb[b], spillDb[b]);
            const auto over = level - programmeDb;
            const auto underNow = nowDb - level;
            const auto underFloor = programmeDb - quickDb[b];
            const auto loud = knee (quickDb[b] - own[b], ownLowDb, ownHighDb) * (1.0 - knee (underFloor, peakGateLowDb, peakGateHighDb));
            const auto down = std::max (densityDownDb / maxLiftDb * knee (over, brightLowDb, brightHighDb),
                                        densityPeakDb / maxLiftDb * loud);
            const auto dark = knee (underNow, 0.0, darkHighDb) * (1.0 - loud);
            const auto programmeBandDb = db (programme[b]);
            const auto fell = bodyFell - (programmeBandDb - db (bandLevel[b]));
            const auto exposed = knee (-underNow, exposedLowDb, exposedHighDb) * knee (-over, quietLowDb, quietHighDb)
                                 * knee (fell, fellLowDb, fellHighDb) * (1.0 - loud) * recent;
            const auto up = std::max (dark, exposed) * (1.0 - knee (underFloor, floorLowDb, floorHighDb));
            const auto confidence = 1.0 - knee (programmeBandDb - programmeDb, bodyLowDb, bodyHighDb);
            const auto wanted = 1.0 + confidence * (densityUpDb / maxLiftDb * up - down);

            // Down at once; up only after the wanted amount has stayed above m for the hold time,
            // so an envelope that beats faster than that leaves m where its troughs put it.
            if (wanted < bandAmount[b])
            {
                bandAmount[b] += amountAttackCoef * (wanted - bandAmount[b]);
                holdTicks[b] = amountHoldTicks;
            }
            else if (holdTicks[b] > 0)
            {
                --holdTicks[b];
            }
            else
            {
                bandAmount[b] += amountReleaseCoef * (wanted - bandAmount[b]);
            }

            gain[b] = span >= 1.0e-6 ? std::expm1 (span * bandAmount[b]) * perSpan : bandAmount[b];

            const auto weight = recentPower[b] + bandLift[b] * levelFloor;
            total += weight;
            sum += weight * gain[b];
        }

        // What the bands have in common is one plain gain on everything added. A band that wants
        // more than that gets it only as far as its added signal is in phase with the dry one; a
        // band that wants less may lose no more than Smooth's limit. Smooth withholds its share of
        // whatever the density leaves.
        const auto common = total > 1.0e-30 ? sum / total : 1.0;
        const auto depth = smoothDepth.b;

        // Smooth: what it wants withheld on each band (its detectors run all the time, so it starts warm;
        // its law only while it is on or on its way). With it on, part of it is one plain gain on all
        // that is added, as the density's common gain is, and the bank takes the rest from each band.
        // The bank can take only so much (less where what is added is out of phase with the dry signal),
        // so the plain gain is the largest that leaves no band that matters more to take than it can.
        // Off, the kept parts are exactly 1 and this is the density alone.
        if (depth > 0.0 || smoothDepth.target > 0.0)
            smoothLaw (gain, common, quickDb);
        else
            std::fill (std::begin (withheld), std::end (withheld), 0.0);
        double kept[numBands];
        auto shared = 1.0;

        for (int b = 0; b < numBands; ++b)
            kept[b] = 1.0 - depth * withheld[b];

        if (depth > 0.0)
        {
            // What each band that matters could keep with the bank taking no more than broadCut of it; a
            // band pulls the plain gain down only together with a neighbour (a broad stretch of the
            // spectrum), so that one narrow band (a resonance, an "s") is the bank's alone.
            double could[numBands];

            for (int b = 0; b < numBands; ++b)
            {
                const auto matters = b > 0 && bandOn[b] && bandLift[b] >= sharedFraction * liftMost;
                could[b] = matters ? kept[b] / (1.0 - broadCut) : -1.0;
            }

            for (int b = 1; b < numBands; ++b)
            {
                if (could[b] < 0.0)
                    continue;

                auto most = could[b];

                for (int other = std::max (1, b - broadReach); other <= std::min (numBands - 1, b + broadReach); ++other)
                    most = std::max (most, could[other]);

                shared = std::min (shared, most);
            }

            shared = juce::jlimit (1.0e-3, 1.0, shared);
        }

        double share[numBands] = {}, shareOff[numBands] = {};
        const auto measuring = metering && meterOpen;

        for (int b = 1; b < numBands; ++b)
        {
            if (! bandOn[b])
                continue;

            // b is the top listener: no density there, only Smooth's share
            const auto top = b == numBands - 1;
            const auto limit = [&] (double v, double more, double most)
            {
                if (v > 0.0)
                {
                    const auto phase = bandMost[b] / mostWithheld;
                    return std::min (v, more) * phase * phase;
                }

                return std::max (v, -most);
            };

            // (with Smooth on, the density's own wish for more stays within its own limit: Smooth's larger
            // one is for what Smooth takes away from the plain gain and hands back here)
            const auto density = top ? 1.0 : (depth > 0.0 ? std::min (gain[b] / common, 1.0 + moreMost) : gain[b] / common);
            share[b] = limit (density * (kept[b] / shared) - 1.0,
                              moreMost + depth * (smoothMore - moreMost), bandMost[b] + depth * (smoothMostOf[b] - bandMost[b]));

            if (measuring)
                shareOff[b] = limit (top ? 0.0 : gain[b] / common - 1.0, moreMost, bandMost[b]);
        }

        // Neighbouring bands overlap: each band's share over what all would do on its centre. With
        // Smooth on, the weights move towards those that give every band's centre exactly its share
        // (in phase): a deep cut next to shallow ones, a resonance withheld while its neighbours keep
        // their lift, is more than the share over the overlap can do.
        double weights[numBands];

        for (int b = 0; b < numBands; ++b)
        {
            auto weight = 0.0;

            if (! same (share[b], 0.0))
            {
                auto all = 0.0;

                for (int other = 1; other < numBands; ++other)
                    all += overlap[b][other] * std::abs (share[other]);

                weight = share[b] * std::abs (share[b]) / all;
            }

            weights[b] = weight;
        }

        if (depth > 0.0)
        {
            for (int b = 1; b < numBands; ++b)
            {
                auto exact = 0.0;

                for (int other = 1; other < numBands; ++other)
                    exact += overlapInverse[b][other] * share[other];

                weights[b] += depth * (exact - weights[b]);
            }
        }

        for (int b = 0; b < numBands; ++b)
        {
            bandWeightTarget[b] = static_cast<float> (weights[b]);
            bandWeightStep[b] = (bandWeightTarget[b] - bandWeight[b]) / static_cast<float> (ticksEvery);
        }

        densityCommonTarget = static_cast<float> (common * shared);
        densityCommonStep = (densityCommonTarget - densityCommon) / static_cast<float> (ticksEvery);

        // For the interface: how much less is added because of Smooth, from the power added lately in
        // each band and what each band keeps with Smooth and would keep without it. Only while the
        // meter has a reading to show, and only with Smooth (at all) on.
        auto heldBack = 0.0;

        if (measuring && meterWarm >= meterWarmUpTicks && depth > 0.0)
        {
            auto with = 0.0, without = 0.0;

            for (int b = 0; b < numBands; ++b)
            {
                if (! bandOn[b])
                    continue;

                const auto keptWith = shared * (1.0 + share[b]), keptWithout = 1.0 + shareOff[b];
                with += rangeShare[b] * recentPower[b] * keptWith * keptWith;
                without += rangeShare[b] * recentPower[b] * keptWithout * keptWithout;
            }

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

    /** Smooth with the cream stage: from Smooth's detectors and the density's, how much of the lift (as
        the density leaves it) to withhold on each band, smoothed: quick up, slower down. b runs up to
        the top listener, which withholds too: an open top lifts everything above the bank. */
    void smoothLaw (const double* gain, double common, const double* quickDb) noexcept
    {
        const auto db = [] (double level) { return dbPerNeper * std::log (level + levelFloor); };
        const auto balanceDb = db (balance);
        const auto guard = knee (balanceDb - db (0.0), 0.0, guardDb);    // nothing to judge against near silence
        const auto drive = mix.b * static_cast<double> (levelTarget);    // the mix and the leveller: as heard
        double middleDb[numBands];

        for (int b = 0; b < numBands; ++b)
            middleDb[b] = bandOn[b] ? db (middleLevel[b]) : 0.0;

        for (int b = 1; b < numBands; ++b)
        {
            auto wanted = 0.0;

            if (bandOn[b] && bandPink[b] > 0.0)
            {
                // The pink ceiling. With what is added a (a fraction v of it kept) the band's power goes
                // up by 1 + 2 v g re(a) + v^2 g^2 |a|^2 (averaged over the band for a pink spectrum); it may
                // go up until the band is ceilingDb over the pink balance, and no further.
                const auto g = drive * (b < numBands - 1 ? gain[b] : common);
                const auto real = g * bandReal[b] / bandPink[b], size2 = g * g * bandLift[b] / bandPink[b];
                const auto withheldFor = [&] (double levelDbHere, double allowanceDb)
                {
                    const auto room = std::exp ((balanceDb + allowanceDb - levelDbHere) / dbPerNeper) - 1.0;

                    if (! (size2 > 1.0e-12) || room >= 2.0 * real + size2)
                        return 0.0;

                    if (room <= 0.0)
                        return 1.0;

                    return juce::jlimit (0.0, 1.0, 1.0 - (std::sqrt (real * real + size2 * room) - real) / size2);
                };

                wanted = std::max (withheldFor (db (ceilingLevel[b]), ceilingDb), withheldFor (quickDb[b], ceilingDb + quickMarginDb));

                // A hard "s" or a spitty transient: the band's quick level far over its own usual level, and
                // further over it than a band an octave away is over its own (a drum hit lifts them all).
                const auto rise = [&] (int other) { return other >= 1 && other < numBands && bandOn[other] ? quickDb[other] - own[other] : 1.0e9; };
                const auto onset = quickDb[b] - own[b];
                const auto aside = std::min (rise (b - hissReach), rise (b + hissReach));
                wanted = std::max (wanted, knee (onset, hissLowDb, hissHighDb)
                                               * knee (onset - (aside < 1.0e8 ? aside : onset), hissAloneLowDb, hissAloneHighDb)
                                               * (1.0 - knee (balanceDb - quickDb[b], hissGateLowDb, hissGateHighDb)));

                if (b < numBands - 1)
                {
                    // Both of these judge the band as it sounds now: its 100 ms level, or its quick level if that
                    // is well under it (what is left of a burst in the slower level is not a resonance).
                    const auto hereDb = std::min ({ middleDb[b], quickDb[b] + soundingDb, own[b] + usualDb });

                    // A resonance: the band over the bands two places either side.
                    const auto below = std::max (b - envelopeReach, 0), above = std::min (b + envelopeReach, numBands - 1);
                    const auto envelope = bandOn[above] ? 0.5 * (middleDb[below] + middleDb[above]) : middleDb[below];
                    wanted = std::max (wanted, knee (hereDb - envelope, ringLowDb, ringHighDb)
                                                   * knee (hereDb - balanceDb, ringGateLowDb, ringGateHighDb));

                    // The presence zone standing out: over the line from the octave below (the body for the
                    // lowest bands) to the octave above.
                    const auto up = b + 3, down = b - 3;

                    if (bandCentre[b] <= presenceTopHz && up < numBands && bandOn[up])
                    {
                        const auto lowDb = down >= 0 ? middleDb[down] : balanceDb;
                        const auto lowHz = down >= 0 ? bandCentre[down] : bodyHz;
                        const auto line = lowDb + (middleDb[up] - lowDb) * std::log (bandCentre[b] / lowHz) / std::log (bandCentre[up] / lowHz);
                        wanted = std::max (wanted, knee (hereDb - line, presenceLowDb, presenceHighDb)
                                                       * knee (hereDb - balanceDb, presenceGateLowDb, presenceGateHighDb));
                    }
                }

                wanted *= guard;
            }

            withheld[b] += (wanted > withheld[b] ? smoothAttackCoef : smoothReleaseCoef) * (wanted - withheld[b]);

            if (withheld[b] < 1.0e-7 && same (wanted, 0.0))
                withheld[b] = 0.0;
        }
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

        // The leveller's gain for this segment (its ramp was set at the control tick), and the
        // sheen's scale: the amount over that gain, so that the leveller does not move the sheen.
        const auto* cremeRamp = ramp + static_cast<size_t> (cremeIndex) * perTick;

        for (size_t j = 0; j < count; ++j)
        {
            levelCurrent += levelStep;
            levelGain[j] = levelCurrent;
            sheenScale[j] = static_cast<float> (sheenGain) * (ramping ? cremeRamp[j] : current[cremeIndex]) / levelCurrent;
        }

        if (cream)
            sheenSegment (io, channels, start, length);

        std::fill (power.begin(), power.begin() + length, 0.0f);

        for (int channel = 0; channel < channels; ++channel)
        {
            const auto ch = static_cast<size_t> (channel);
            const auto* x = io[channel] + start;
            auto* added = air.data() + ch * perTick;
            const auto* sheen = sheenAir.data() + ch * perTick;

            if (ramping)
            {
                if (cream)
                    liftChannel<true, true> (ch, x, sheen, added, count);
                else
                    liftChannel<true, false> (ch, x, sheen, added, count);
            }
            else
            {
                if (cream)
                    liftChannel<false, true> (ch, x, sheen, added, count);
                else
                    liftChannel<false, false> (ch, x, sheen, added, count);
            }
        }

        if (smoothAwake)
        {
            if (cream)
                smoothSegment<true> (io, channels, start, length);
            else
                smoothSegment<false> (io, channels, start, length);
        }

        // Detector: the mean square over the channels, so the leveller is channel-linked.
        const auto perChannel = 1.0 / channels;

        for (size_t j = 0; j < count; ++j)
        {
            const auto p = static_cast<double> (power[j]) * perChannel;
            detector1 += detectorCoef * (p - detector1);
            detector2 += detectorCoef * (detector1 - detector2);
            detector3 += detectorCoef * (detector2 - detector3);
        }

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
                auto y = (mixNow * levelGain[j] * addedNow + dryNow * x[j]) * gainNow;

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

    /** The lift of one channel for one segment: what it adds goes into `added`, and the leveller's
        detector (which hears that alone) into `power`. With the sheen, what the sheen generator has
        put into `sheen` then goes through a copy of the lift (same coefficients, its own state), and
        what that copy adds is added too. */
    template <bool coefsMove, bool withSheen>
    void liftChannel (size_t ch, const float* x, const float* sheen, float* added, size_t count) noexcept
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

        auto previousIn = weightIn[ch];
        auto previousOut = weightOut[ch];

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

            const auto weighted = weightB0 * sum + weightB1 * previousIn + weightPole * previousOut;
            previousIn = sum;
            previousOut = weighted;
            power[j] += weighted * weighted;

            if constexpr (withSheen)
            {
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

        weightIn[ch] = previousIn;
        weightOut[ch] = previousOut;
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
        detector, and the weighted bands added back in place. Smooth alone (creamOn false)
        withholds them, scaled by its depth; with the cream stage the weights carry the density
        and Smooth's depth, and everything added gets the common gain. */
    template <bool creamOn>
    void smoothSegment (float* const* io, int channels, int start, int length) noexcept
    {
        const auto perTick = static_cast<size_t> (ticksEvery);
        const auto count = static_cast<size_t> (length);
        const auto* depthRamp = coefRamp.data() + static_cast<size_t> (depthIndex) * perTick;
        const auto depthNow = current[depthIndex];
        const auto commonStep = densityCommonStep;
        float weight[numBands];
        auto common = densityCommon;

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

            auto body1 = bodyState1[ch];
            auto body2 = bodyState2[ch];
            auto bodySum = bodyEnergy[ch];
            common = densityCommon;                                  // the same ramp for every channel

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
                    part[b] = weight[b] * (bandHeld[b] * v1);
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

                if constexpr (creamOn)
                {
                    common += commonStep;
                    added[j] = common * (in + held);
                }
                else
                {
                    added[j] = in - (ramping ? depthRamp[j] : depthNow) * held;
                }
            }

            std::memcpy (bandState1.data() + ch * numBands, s1, sizeof (s1));
            std::memcpy (bandState2.data() + ch * numBands, s2, sizeof (s2));
            std::memcpy (bandEnergy.data() + ch * numBands, energy, sizeof (energy));
            bodyState1[ch] = body1;
            bodyState2[ch] = body2;
            bodyEnergy[ch] = bodySum;
        }

        std::memcpy (bandWeight, weight, sizeof (weight));
        densityCommon = common;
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
        been added and the leveller's gain; writes nothing but its own state.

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
                const auto mixed = ramping ? mixRamp[j] * levelGain[j] : mixNow * levelGain[j];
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

    std::vector<float> state1, state2, weightIn, weightOut, air, power, levelGain, coefRamp, a1Ramp;

    float weightB0 = 1.0f, weightB1 = 0.0f, weightPole = 0.0f;
    double detectorCoef = 0.0, attackCoef = 0.0, releaseCoef = 0.0;
    double detector1 = 0.0, detector2 = 0.0, detector3 = 0.0, reductionDb = 0.0;
    float levelCurrent = 1.0f, levelTarget = 1.0f, levelStep = 0.0f;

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

    // Smooth: what depends on the sample rate only ...
    bool bandOn[numBands] = {};
    double centreTan[numBands] = {}, gridTan[liftGridSize] = {};
    double liftWeights[numBands][liftGridSize] = {}, overlap[numBands][numBands] = {}, overlapInverse[numBands][numBands] = {};
    double bodyReference = 1.0;
    double bandLevelCoef = 0.0, bodyReleaseCoef = 0.0, withholdAttackCoef = 0.0, withholdReleaseCoef = 0.0;

    // ... what depends on the lift ...
    double bandLift[numBands] = {}, bandMost[numBands] = {};
    bool liftKnown = false;

    // ... and the detector's state
    double bandLevel[numBands] = {}, withheld[numBands] = {};
    double bodyLevel = 0.0, body = 0.0, bodyPower = 0.0;   // bodyPower: the last control period's, referred to pink
    bool smoothAwake = false;

    // Smooth with the cream stage: what depends on the sample rate only (each band's centre, and what a
    // pink spectrum leaves in it without the lift) ...
    double bandCentre[numBands] = {}, bandPink[numBands] = {};
    double ceilingCoef = 0.0, middleCoef = 0.0, smoothAttackCoef = 0.0, smoothReleaseCoef = 0.0, heldBackCoef = 0.0;

    // ... what depends on the lift (the in-phase part of what is added, as bandLift has its power, and
    // the most a band may withhold) ...
    double bandReal[numBands] = {}, smoothMostOf[numBands] = {};

    // ... and its own detectors: each band over 300 ms and over 60 ms, the body over 300 ms and the
    // balance drawn through it, and the held-back reading in dB
    double ceilingLevel[numBands] = {}, middleLevel[numBands] = {};
    double balanceLevel = 0.0, balanceSlow = 0.0, balance = 0.0, heldBackDb = 0.0;

    // The cream stage: on or off (for comparisons only), taking effect at prepare() or reset()
    bool creamWanted = true, cream = true;

    // The density: what depends on the sample rate only ...
    double quickCoef[numBands] = {};
    double amountAttackCoef = 0.0, amountReleaseCoef = 0.0, weightCoef = 0.0, spillCoef = 0.0;
    double ownCoef = 0.0, ownFastCoef = 0.0, tickSeconds = 0.0;
    int amountHoldTicks = 0, ownSnapTicks = 0, ownAcquireTicks = 0;

    // ... and its state: per band the quick level (two poles), the power added lately (in added
    // units), what it spills, its programme level, its own usual level (dB), its amount m, and the
    // counters of the hold, of the time over its own level and of the acquisition; then how long
    // the body has been gone, and the common gain, interpolated per sample like the weights
    double quick1[numBands] = {}, quick[numBands] = {}, recentPower[numBands] = {}, spill[numBands] = {};
    double programme[numBands] = {}, own[numBands] = {}, bandAmount[numBands] = {};
    int holdTicks[numBands] = {}, risenTicks[numBands] = {}, acquireTicks[numBands] = {};
    bool armed[numBands] = {};
    double bodyGone = 0.0;
    float densityCommon = 1.0f, densityCommonTarget = 1.0f, densityCommonStep = 0.0f;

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

void Engine::setCreamStage (bool enabled) noexcept
{
    impl->setCreamStage (enabled);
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
