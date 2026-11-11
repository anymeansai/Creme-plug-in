#include "CremeEngine.h"

#include <algorithm>
#include <cmath>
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
// There is no look-ahead and no oversampling: the latency is zero.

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

    constexpr int numSections = 3;
    constexpr int mixIndex    = 4 * numSections;         // g, k, alpha, beta for each section,
    constexpr int gainIndex   = mixIndex + 1;            // then the mix, the output gain
    constexpr int dryIndex    = gainIndex + 1;           // and the level of the dry signal
    constexpr int numCoefs    = dryIndex + 1;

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
                controlTick();
                countdown = ticksEvery;
            }

            const auto length = std::min (countdown, numSamples - done);
            segment (io, channels, done, length);
            countdown -= length;
            done += length;
        }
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
        bypassTarget      = p.bypassed ? 1.0 : 0.0;
    }

    void snapToTargets() noexcept
    {
        for (auto* s : { &amount, &lowLog2, &highLog2, &closed, &mix, &outputGain, &dryLevel })
            s->snap();

        bypassPosition = bypassTarget;
        computeCoefs (current);
        ramping = false;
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
    }

    /** Runs once every ticksEvery samples. */
    void controlTick() noexcept
    {
        // State that has decayed below -300 dBFS is cleared rather than left to turn into
        // denormals, and state poisoned by a NaN or infinity from the host is thrown away.
        auto healthy = std::isfinite (detector1) && std::isfinite (detector2) && std::isfinite (detector3)
                       && std::isfinite (reductionDb) && std::isfinite (levelCurrent);

        for (auto* states : { &state1, &state2, &weightIn, &weightOut })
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

        if (ramping)
        {
            std::memcpy (current, target, sizeof (current));
            ramping = false;
        }

        // Parameter smoothing; the sections are redesigned only while something is moving.
        auto moving = false;

        for (auto* s : { &amount, &lowLog2, &highLog2, &closed, &mix, &outputGain, &dryLevel })
            moving = moving || ! s->settled();

        if (moving)
        {
            for (auto* s : { &amount, &lowLog2, &highLog2, &closed, &mix, &outputGain, &dryLevel })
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

            for (size_t j = 0; j < count; ++j)
            {
                const auto mixNow = ramping ? ramp[static_cast<size_t> (mixIndex) * perTick + j] : current[mixIndex];
                const auto gainNow = ramping ? ramp[static_cast<size_t> (gainIndex) * perTick + j] : current[gainIndex];
                const auto dryNow = ramping ? ramp[static_cast<size_t> (dryIndex) * perTick + j] : current[dryIndex];

                // The added signal is written first. Where the compiler fuses a multiply into
                // this sum (clang does on ARM) it then takes that one, and dry * x is left
                // exact: x itself while dry is 1.
                auto y = (mixNow * levelGain[j] * added[j] + dryNow * x[j]) * gainNow;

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

    //==============================================================================
    double sampleRate = 48000.0, rangeScale = 1.0;
    int numChannels = 2, ticksEvery = 32, countdown = 0;

    SectionDesigner designer;
    Smoother amount, lowLog2, highLog2, closed, mix, outputGain, dryLevel;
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

} // namespace creme
