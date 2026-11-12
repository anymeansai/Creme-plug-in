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
//   air = air - depth * sum (w[k] * band[k] (air))
//                                   Smooth: the lift is withheld where the input is already
//                                   harsh (see below). depth is 1 with Smooth on and 0 with it
//                                   off, smoothed like the mix; while it is exactly 0 this
//                                   step is not run at all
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
// Smooth. Twelve band-pass filters on the added signal, a third of an octave apart: ten from
// 2 kHz to 16 kHz that can withhold, and a listener at each end (1.6 kHz and 19.8 kHz) that is
// only ever a neighbour. Each is one trapezoidal state-variable filter with two outputs:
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
// amount and the range are doing. From those levels, smoothed, two things are measured,
// both ratios and so independent of the playback level:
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
// what is withheld does not depend on the level, and once Smooth is off again nothing in
// the engine remembers that it was on. (Listening after Smooth, the leveller would hand
// back up to 2 dB of what Smooth had just withheld, to every band alike.)
//
// There is no look-ahead and no oversampling: the latency is zero.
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
    constexpr int depthIndex  = dryIndex + 1;            // and the depth of Smooth
    constexpr int numCoefs    = depthIndex + 1;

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
        a1Ramp.assign (numSections * perTick, 0.0f);

        prepareSmooth();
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
        clearSignalState();
        countdown = 0;
        snapToTargets();
        snapNextParams = true;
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
        clearAudition();
        clearMeter();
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
        }

        bodyLevel = body = 0.0;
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

        for (int m = 0; m < liftGridSize; ++m)
        {
            gridTan[m] = std::tan (pi * gridTop * std::exp2 (-m / static_cast<double> (liftGridPerOctave)) / sampleRate);
            const auto weight = gridStep * (m == 0 || m == liftGridSize - 1 ? 0.5 : 1.0);

            for (int b = 0; b < numBands; ++b)
                liftWeights[b][m] = bandOn[b] ? weight * designs[b].heardPower (gridTan[m]) : 0.0;
        }

        for (int i = 0; i < numBands; ++i)
            for (int j = 0; j < numBands; ++j)
                overlap[i][j] = ! (bandOn[i] && bandOn[j]) ? 0.0
                                    : i == j ? 1.0 : designs[j].heldInPhase (centreTan[i]);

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
            bandLift[b] = bandMost[b] = 0.0;

        for (int m = 0; m < liftGridSize; ++m)
        {
            double real, imaginary;
            addedAt (gridTan[m], real, imaginary);
            const auto size2 = real * real + imaginary * imaginary;

            for (int b = 0; b < numBands; ++b)
                bandLift[b] += liftWeights[b][m] * size2;
        }

        for (int b = 0; b < numBands; ++b)
        {
            if (! bandOn[b])
                continue;

            double real, imaginary;
            addedAt (centreTan[b], real, imaginary);
            bandMost[b] = std::min (mostWithheld, mostWithheldFor (real, imaginary));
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
            healthy = healthy && std::isfinite (bandLevel[b]) && std::isfinite (withheld[b]) && std::isfinite (bandWeight[b]);

        for (auto* states : { &state1, &state2, &weightIn, &weightOut, &auditionState,
                              &bandState1, &bandState2, &bandEnergy, &bodyState1, &bodyState2, &bodyEnergy })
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
            std::memcpy (bandWeight, bandWeightTarget, sizeof (bandWeight));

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

        // Smooth is awake while its depth is not exactly zero, or is on its way up from zero.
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

            if (bandOn[b])
            {
                const auto heard = bandLift[b] > 1.0e-30 ? scale * energy / bandLift[b] : 0.0;
                bandLevel[b] += bandLevelCoef * (heard - bandLevel[b]);

                if (bandLevel[b] < 1.0e-30)
                    bandLevel[b] = 0.0;
            }
        }

        // The body follows its level up at once and falls slowly.
        bodyLevel += bandLevelCoef * (scale * bodySum / bodyReference - bodyLevel);

        if (bodyLevel < 1.0e-30)
            bodyLevel = 0.0;

        if (bodyLevel > body)
            body = bodyLevel;
        else
            body += bodyReleaseCoef * (bodyLevel - body);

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
            }
        }

        std::fill (power.begin(), power.begin() + length, 0.0f);

        for (int channel = 0; channel < channels; ++channel)
        {
            const auto ch = static_cast<size_t> (channel);
            const auto* x = io[channel] + start;
            auto* added = air.data() + ch * perTick;

            float s1[numSections], s2[numSections];

            for (size_t q = 0; q < numSections; ++q)
            {
                s1[q] = state1[q * static_cast<size_t> (numChannels) + ch];
                s2[q] = state2[q * static_cast<size_t> (numChannels) + ch];
            }

            auto previousIn = weightIn[ch];
            auto previousOut = weightOut[ch];

            if (! ramping)
            {
                float g[numSections], k[numSections], alpha[numSections], beta[numSections], c1[numSections], c2[numSections];

                for (size_t q = 0; q < numSections; ++q)
                {
                    g[q] = current[4 * q];
                    k[q] = current[4 * q + 1];
                    alpha[q] = current[4 * q + 2];
                    beta[q] = current[4 * q + 3];
                    c1[q] = 1.0f / (1.0f + g[q] * (g[q] + k[q]));
                    c2[q] = g[q] * c1[q];
                }

                for (size_t j = 0; j < count; ++j)
                {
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

                    added[j] = sum;
                    const auto weighted = weightB0 * sum + weightB1 * previousIn + weightPole * previousOut;
                    previousIn = sum;
                    previousOut = weighted;
                    power[j] += weighted * weighted;
                }
            }
            else
            {
                for (size_t j = 0; j < count; ++j)
                {
                    auto signal = x[j];
                    auto sum = 0.0f;

                    for (size_t q = 0; q < numSections; ++q)
                    {
                        const auto g = ramp[(4 * q) * perTick + j];
                        const auto k = ramp[(4 * q + 1) * perTick + j];
                        const auto alpha = ramp[(4 * q + 2) * perTick + j];
                        const auto beta = ramp[(4 * q + 3) * perTick + j];
                        const auto c1 = a1[q * perTick + j];
                        const auto c2 = g * c1;
                        const auto v3 = signal - s2[q];
                        const auto v1 = c1 * s1[q] + c2 * v3;
                        const auto v2 = s2[q] + g * v1;
                        s1[q] = 2.0f * v1 - s1[q];
                        s2[q] = 2.0f * v2 - s2[q];
                        const auto delta = alpha * (signal - k * v1 - v2) + beta * v1;
                        sum += delta;
                        signal += delta;
                    }

                    added[j] = sum;
                    const auto weighted = weightB0 * sum + weightB1 * previousIn + weightPole * previousOut;
                    previousIn = sum;
                    previousOut = weighted;
                    power[j] += weighted * weighted;
                }
            }

            for (size_t q = 0; q < numSections; ++q)
            {
                state1[q * static_cast<size_t> (numChannels) + ch] = s1[q];
                state2[q * static_cast<size_t> (numChannels) + ch] = s2[q];
            }

            weightIn[ch] = previousIn;
            weightOut[ch] = previousOut;
        }

        if (smoothAwake)
            smoothSegment (io, channels, start, length);

        // Detector (mean square over the channels, so the leveller is channel-linked) and
        // the leveller's gain ramp.
        const auto perChannel = 1.0 / channels;

        for (size_t j = 0; j < count; ++j)
        {
            const auto p = static_cast<double> (power[j]) * perChannel;
            detector1 += detectorCoef * (p - detector1);
            detector2 += detectorCoef * (detector1 - detector2);
            detector3 += detectorCoef * (detector2 - detector3);
            levelCurrent += levelStep;
            levelGain[j] = levelCurrent;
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

    /** Smooth for one segment: the bank on what has just been added, the band energies for
        the detector, and the withheld part taken out of the added signal in place. */
    void smoothSegment (float* const* io, int channels, int start, int length) noexcept
    {
        const auto perTick = static_cast<size_t> (ticksEvery);
        const auto count = static_cast<size_t> (length);
        const auto* depthRamp = coefRamp.data() + static_cast<size_t> (depthIndex) * perTick;
        const auto depthNow = current[depthIndex];
        float weight[numBands];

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

                added[j] = in - (ramping ? depthRamp[j] : depthNow) * held;
            }

            std::memcpy (bandState1.data() + ch * numBands, s1, sizeof (s1));
            std::memcpy (bandState2.data() + ch * numBands, s2, sizeof (s2));
            std::memcpy (bandEnergy.data() + ch * numBands, energy, sizeof (energy));
            bodyState1[ch] = body1;
            bodyState2[ch] = body2;
            bodyEnergy[ch] = bodySum;
        }

        std::memcpy (bandWeight, weight, sizeof (weight));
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
    double liftWeights[numBands][liftGridSize] = {}, overlap[numBands][numBands] = {};
    double bodyReference = 1.0;
    double bandLevelCoef = 0.0, bodyReleaseCoef = 0.0, withholdAttackCoef = 0.0, withholdReleaseCoef = 0.0;

    // ... what depends on the lift ...
    double bandLift[numBands] = {}, bandMost[numBands] = {};
    bool liftKnown = false;

    // ... and the detector's state
    double bandLevel[numBands] = {}, withheld[numBands] = {};
    double bodyLevel = 0.0, body = 0.0;
    bool smoothAwake = false;

    // The meter: what other threads see ...
    std::atomic<bool> meterWanted { false };
    std::atomic<std::uint32_t> meterReading { meterNothing };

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
    double meterRangeReference = 1.0;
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

void Engine::setMeteringEnabled (bool enabled) noexcept
{
    impl->setMeteringEnabled (enabled);
}

Metering Engine::getMetering() const noexcept
{
    return impl->getMetering();
}

} // namespace creme
