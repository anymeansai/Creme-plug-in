#!/usr/bin/env python3
"""
Creme -- the parallel crushed top, done inside one instance: reference implementation
=====================================================================================

Self-contained reference implementation (numpy + scipy only).

    y = process(x, sr, params)

    x       float array, shape (channels, samples)   (a 1-D array is treated as mono)
    sr      sample rate in Hz (44.1 k .. 192 k)
    params  dict:  creme (0..1), lowHz, highHz, mix (0..1), outputDb
            optional: bypass (bool), delta (bool: output only what is added, without the dry signal),
                      smooth (bool: hold the lift back where the sound is already harsh)

LATENCY: 0 samples at every sample rate (LATENCY_SAMPLES).  The dry path needs no delay.

The technique.  A mastering engineer's "parallel top": send the track to a parallel bus, cut its lows and mids so
only the top is left, crush that with a very fast limiter so that its spikes are flattened, and blend it in under
the untouched dry track.  Done naively in the digital domain it has three problems: the band-passed copy, summed
with the dry signal, cancels it around the band's edges (its phase there is far from the dry signal's); the fast
gain movement of the limiter spreads energy that folds back (aliases); and a linear-phase filter or a look-ahead
limiter rings before every transient (and adds latency).  Here the copy is what a minimum-phase shelf adds to the
input, the limiter's gain is worked out from an alias-free envelope and kept smooth, and nothing looks ahead.

The chain (zero latency, minimum phase, everything in parallel with the dry signal):

    air   = S3(S2(S1(x))) - x          the band: three analog-matched ("decramped") TPT-SVF sections, each
                                        computed in delta form (y = x + alpha*hp + beta*bp), so `air` is exactly
                                        0 at Creme = 0 and never formed by subtracting two nearly equal signals.
                                        x + air is a clean minimum-phase shelf: for a steady signal it never
                                        cancels the dry signal (the measured worst case: 0.000 dB below the input)
    q     = SH_GAIN * sheen_amount_for(creme) * sheen(x)
    air   = air + (S3(S2(S1(q))) - q)  the sheen (see SHEEN) through its own copy of the lift
    air   = shared * (air + sum_k w_k BP_k(air))
                                        Smooth (see SMOOTH): its plain gain and the bank's band cuts; with Smooth off
                                        shared is 1 and the w_k are 0
    c     = makeup * crush             the crush's gain (see THE CRUSH): one gain for all the channels and all
                                        frequencies
    air   = air - (1 - c) HP(air)      applied so that what it takes away is high-passed (2nd-order Butterworth at
                                        CRUSH_HIGH_PASS_RATIO x the low edge): the lift's skirt under the range adds
                                        a little phase and next to no level there, and taking part of it away would
                                        leave that phase without the lift (the output a little under the input)
    y     = (dry * x + mix * air) * outGain
                                        dry = 1 normally, 0 in Delta mode (only the added signal is heard, through
                                        steep range filters: the crushed band alone, like soloing the parallel bus);
                                        smoothed like mix and outGain, so Delta switches without a click
    out   = raised-cosine bypass crossfade (15 ms) between y and x (bypass wins over Delta)

S1            : 2nd-order Butterworth high shelf, gain G*(1-t) dB, midpoint at lowHz
S2 * S3       : 4th-order Butterworth band shelf, gain G*t dB, midpoints at lowHz and highHz
G  = lift_db_for(creme)                 the knob's law: 11 dB x creme up to 20 % (as it always was), then
                                        13 dB per unit more eased in over 5 %, less 4.8 (creme - 0.2)^2:
                                        8.64 dB at 50 %, 18 dB at 100 %
t  = smoothstep(log(20k/highHz) / log(20k/18k))      0 = open top (>= 20 k), 1 = closed (<= 18 k)

Every section is designed so that its magnitude equals the ANALOG prototype up to
0.9 * Nyquist at any sample rate: numerator AND denominator are found by a small weighted
linear least-squares fit in the cos(w) domain (16 frequencies, 4 unknowns), regularised
towards the impulse-invariant pole positions, then factored in closed form straight into
trapezoidal state-variable (TPT-SVF) coefficients.  The SVF stays well behaved when its
coefficients are modulated; all coefficients are interpolated per sample between control ticks.

THE CRUSH (CrushDesign, Engine._crush_sample; constants CRUSH_*).  The parallel bus's limiter.  It listens to the
band (air before the sheen, divided by what a pink balance of unit level leaves in what the lift adds,
SmoothDesign.pink_added, so that a move of the knob or of the range is not heard as a change of the music: on a pink
balance it changes nothing), the mean over the channels (stereo-linked), every sample:

    p        the band's power: the square of its analytic signal, a^2 + b^2, (a, b) a 90-degree pair of all-pass
             chains (CRUSH_SPLIT_*).  A smooth envelope without the ripple at twice the frequency that squaring a
             real signal has, so working it out at the sample rate folds nothing back
    quick    p through two one-poles of half of CRUSH_AVERAGE_BAND periods of the range's equivalent bandwidth for a
             pink spectrum, (ln(top/low))^2 / (1/low - 1/top) (0.35 ms in all for 4 to 16 kHz: a narrower band needs
             longer to show its level, and rings that long anyway); then up in CRUSH_ATTACK, down in CRUSH_RELEASE
    steady   p through two one-poles of CRUSH_STEADY;  long: steady through one of CRUSH_LONG
    recent   follows steady down in CRUSH_FALL; up in CRUSH_RISE_LOUD while steady is at or over long, in
             CRUSH_RISE_QUIET while it is CRUSH_QUIET of long or less (a smooth step between): the onset of a loud
             event (a hit, a hard "s") stays over it for a while, a quiet one (a breath, a tail, the room) does not.
             After a reset, and when the knob comes up from 0, it follows the quick average up at once for
             CRUSH_ACQUIRE: a start, not a hit.  While the range moves (and for CRUSH_ACQUIRE after), it rises in
             CRUSH_RISE_QUIET whatever the long-term level: the band has changed, not the music, and a hit during
             the move is still crushed (a range move changes the band of a track that is not pink-balanced).  A
             move of the knob alone changes next to nothing the crush hears, so the crush works on while the knob
             moves or is automated
    gain     over = 10 log10(quick / (recent + CRUSH_FLOOR)) - CRUSH_THRESHOLD_DB, through a CRUSH_KNEE_DB soft
             knee, all of it taken off (a limiter), at most CRUSH_MOST_DB; then two one-poles of CRUSH_GAIN_TAU
    makeup   CRUSH_MAKEUP_DB: what steady pink noise loses on its own peaks, given back
    depth    the reduction (in dB) is taken in full up to CRUSH_GIVE_FROM on the knob, and from there a part of it is
             given back to the spikes (crush_depth_for: CRUSH_GIVE_BACK of it at 100 %): the top of the knob sounds
             brighter, not only denser
    Smooth's limiter (while Smooth is on, _crush_sample): its own quick level from the same average, down in
             CRUSH_SMOOTH_RELEASE, over the same threshold, CRUSH_SMOOTH_RATIO times what is over taken off, at every
             position of the knob, never less than the crush takes; its own gain poles; the lower gain is blended in
             with Smooth's depth and its guard near silence: never more than the crush alone

Every quantity is a ratio of levels of the band, so the playback level makes no difference; a steady tone (whose
analytic envelope is flat) is never touched; every per-sample path is smooth (no instant attack, no threshold
that steps at the control rate), so nothing non-harmonic appears in the gain and nothing folds back: no
oversampling is needed (the gain's own aliases, measured on a gated 12 kHz tone and a burst train whose periods
fall between samples, are 83 dB or more under the signal in the range).  The constants were set by measurement
on the engine (this reference agrees with it to float precision): on a drum loop at Creme 50 %, 4-16 kHz, the
peak level in the range rises by 1.2 to 1.4 dB over the dry signal (by 4.9 dB with the plain lift) while the
decays get 77 % of the plain lift in dB; a synthetic voice's "s" sounds get 9.5 dB less added energy than with
the plain lift, its breath the plain lift; pink noise gets the nominal curve within 0.05 dB.

What was there before and is not any more: a slow, channel-linked "air leveller" on the added signal (its
threshold was absolute, so the lift depended on the playback level, and on a drum loop it took the lift off the
tails: 45 % of the nominal lift there, while the peaks still rose by 3.7 dB) and the "density" (per-band amounts:
quiet air up to +3 dB, loud peaks and bright bands up to -6 dB), which the crush replaces with one gain that does
what the parallel technique does, and nothing that changes the knob's curve on steady material.

SMOOTH (BankControl; constants SC_*).  A bank of twelve band-passes on the added signal, a third of an octave apart
and about half an octave wide (Q = 3): ten from 2 kHz to 16 kHz, and a "listener" at each end (1.6 kHz and
19.8 kHz).  A band centred above 0.45 x the sample rate is switched off.  Each band is ONE TPT-SVF with two outputs
(see BandPass):

    held    k * bandpass: unity gain and zero phase on the band's centre at every sample rate,
            so 1 - w * held is the classic minimum-phase cut, exact on the centre
    heard   beta * bandpass + alpha * highpass, fitted so that its magnitude follows the analog
            band-pass: what the detector hears

Once per control tick the band powers (mean over the tick and the channels) are divided by what the lift as it
stands does to a pink spectrum in that band (SmoothDesign.lift): band levels of the INPUT (the bank hears what is
added before the crush).  The body is a wide band-pass around 800 Hz on x.  Every band also has a quick level and
its own usual level (QUICK_*, OWN_*).  Creme does not add to what is already bright or harsh, judged against the
rest of the track; a dull top keeps its lift.  Every control tick each band k from 2 kHz up to the top listener
gets a part W_k of its lift to withhold, the largest of:

    ceiling   C_k against the balance B (the body over SC_CEILING_TAU, or over SM_BODY_REL when that is more: a breath
              is not judged against a body that has just gone).  C_k is the mean of the band's quick level since
              the band last changed its level (the quick level SC_CEILING_SNAP_DB away from it), over
              SC_CEILING_TAU at most: a steady band is read steadily, a burst or the end of one is a new level at
              once; it is sharpened by SC_UNMIX towards what the band's own third octave holds (the bands
              overlap: SmoothDesign.unmix_base).  With a fraction v of what is added kept, the band's power goes
              up by 1 + 2 v g re(a) + v^2 g^2 |a|^2 (a: what the lift adds, the mean over SC_POINTS frequencies
              around the band's centre; g = mix x the crush's gain on the power added lately: the ceiling is on
              what is heard); v is the largest that leaves the band at most SC_CEILING_DB over B.  A level that is
              new (a moment) may go SC_MOMENT_DB further for SC_MOMENT_SHORT, none of it from SC_MOMENT_LONG on: a
              hit's spike is the crush's business; when the moment is over, what is left of it is judged on its own
    hiss      knee(C_k - O_k, 4, 10) knee((C_k - O_k) - (C_j - O_j), 4, 8) (1 - knee(B - C_k, 18, 26)), j the band
              SC_HISS_REACH places away that rose least: a hard "s" or a spitty transient (a drum hit lifts all
              bands alike), not a breath far under the balance (read on C, not on the quick level: the quick level
              of a steady noise wanders by a few dB)
    ring      knee(L_k - mean(L_k-2, L_k+2), 1, 2.25) knee(L_k - B, -36, -24) (1 - knee(spread, 0.2, 0.3)), L the
              bands over SC_MIDDLE_TAU in dB (for the band itself at most SC_SOUNDING_DB over its quick level,
              SC_USUAL_DB over O_k and SC_SETTLED_DB over C_k: what is left of a burst is not a resonance);
              spread = (mean(L_k-2, L_k+2) - mean(L_k-3, L_k+3)) / (L_k - mean(L_k-3, L_k+3)): a resonance is
              narrow; a peak wider than a band or two is a region, and the ceiling's business; and
              knee(U_k - max(U_k-1, U_k+1), -1, 0), U what each third octave holds by itself (unmixed C): the band
              is a peak of its own, or half of one between two bands, not a band beside a peak
    presence  2 to 6.4 kHz standing out, knee(L_k - line, 1.5, 4.5) knee(L_k - B, -9, -3), line: from the octave
              below (or the body at 800 Hz) to the octave above: the band's ceiling is SC_PRESENCE_DROP_DB lower
    voicing   always: 1 - 10^(-dB shape_k inside_k / 20), dB = SC_VOICING_LEAST_DB + (SC_VOICING_MOST_DB -
              SC_VOICING_LEAST_DB) creme, shape_k 1 up to SC_VOICING_FULL_HZ and 0 from SC_VOICING_END_HZ,
              inside_k = knee(f_k / low edge, SC_VOICING_INSIDE_LO, SC_VOICING_INSIDE_HI): the harsh region of what is
              added is always held back a little, the air keeps its lift
    (the ceiling is mirrored under the balance, SC_CEILING_MIRROR: a band under B may go as far over it as it was
     under, so a dark top keeps its air at the top of the knob; on pink and brighter it is what it was)

all times knee(B over SM_FLOOR, 0, 10 dB) (nothing to judge near silence).  W_k follows up in SC_ATT_TAU and down
in SC_REL_TAU; kept_k = 1 - depth W_k.  Smooth is a dynamic equaliser on what is added: every band is held back by
itself, and a band that wants nothing withheld keeps all of its lift whatever its neighbours do.

    shared  = max_k kept_k over the bands of the range (those the lift adds at least SC_SHARED_FRACTION of its most
              to): one plain gain for what EVERY band of the range wants withheld (on a pink balance the broad
              work is mostly one clean gain); one band under the ceiling keeps it at 1.  For the moment a hard "s"
              lasts it also takes the part of it on bands whose own cut cannot (hiss_shared: below the range, where
              what is added is a quarter turn ahead of the dry signal); that lets go in SC_HISS_SHARED_REL
    bank    prod_k (1 - c_k held_k): a product of minimum-phase dips, never over 1.  The c_k are solved once per
              control tick (one Gauss-Seidel sweep from the last tick's): band by band, the cut that brings the
              band's output (the mean square over its SC_POINTS frequencies, with the other bands' cuts as they
              are) to what the plain gain kept_k would give there; at most SC_MOST, and never so deep that the
              output could fall below the dry signal next to the band (_deepest_cut: where what is added is out
              of phase with the dry signal, around the low edge of the range, a deep dip would do that), or more
              than to SM_DRY_FLOOR_BESIDE (0.4 dB under) beside a band held to the curve or inside the range.  A
              band that is to keep all it has gets a cut only if its neighbours' cuts would leave it more than the
              plain lift, and a small boost (at most SC_BOOST_MOST) if they leave it less: never more than the
              plain lift; each cut moves towards its solution with SC_CUT_TAU.  The product is realised in
              parallel as its partial
              fractions: a weight on each band's held output and one on its low-pass output.
    skirt   1 - c_s LP: a one-pole low-pass on the sheen's high-pass corner (SH_HP_RATIO x the low edge), and a
              cut of it on what the bank lets through.  Below the range what is added is small and a quarter turn
              ahead of the dry signal; every dip lags below its centre, so the dips turn it towards the dry
              signal's phase and it would add MORE than the plain lift there.  The skirt takes a little of what is
              added far below the range and turns the rest ahead again (a low cut leads).  c_s is solved like a
              cut, after the bands, for the plain lift on SC_SKIRT_POINTS x its corner, never a boost (at most
              SC_SKIRT_MOST); the bands are solved with it in place.  Its low-pass runs while Smooth is (at all) on.

The engine also measures, for the interface, how much less is added in the range because of Smooth
(CremeEngine.cpp; no part of the audio).

SHEEN (SheenDesign, sheen_static, Engine._sheen_sample).  The input goes through a band-pass (4th-order
Butterworth high-pass at 0.45 x the low edge, 2nd-order low-pass at the low edge or 10 kHz), then, below
80 kHz sample rate, to twice the rate (elliptic half-band all-pass pair); two all-pass chains turn it into
a pair (a, b) 90 degrees apart (300 Hz .. 20 kHz), i.e. the analytic signal z = a + jb; then

    e2[n] = max(a^2 + b^2, keep * e2[n-1])      squared envelope: up at once, down in 100 ms
    y     = (a^2 - b^2) / sqrt(e2 + floor^2)    = |z| cos(2 arg z) * |z| / envelope

back to the sample rate (the same half-band pair).  Squaring the analytic signal gives sum frequencies only:
a sine becomes its second harmonic and nothing else (no third, no DC), two tones give 2 f1, f1 + f2 and 2 f2
and no difference tone; dividing by the envelope makes the ratio the same at any level; the doubled rate keeps
every product below the generator's Nyquist, so nothing aliases.  Its own copy of the lift keeps it to the range.

Engine.process_block() is the real-time algorithm, sample by sample, with parameter smoothing and per-sample
coefficient interpolation, in float32 when asked (dtype=np.float32) to follow src/dsp/CremeEngine.cpp to float
precision; process() runs it.
"""
import math
import numpy as np
from scipy.signal import lfilter

# ----------------------------------------------------------------------------- constants
# The knob's law (lift_db_for): the plateau lift is LAW_BASE_DB per unit of the knob (1.1 dB per 10 %) up to LAW_KNEE,
# as it has always been there (mix bus and mastering); from there LAW_EXTRA_DB per unit more is eased in over LAW_EASE,
# less LAW_BEND v^2: 7.5 dB at 50 % (8.6 with the bend), 18 dB at 100 %
LAW_BASE_DB   = 11.0
LAW_KNEE      = 0.2
LAW_EASE      = 0.05
LAW_EXTRA_DB  = 13.0
LAW_BEND      = 4.8
CRUSH_GIVE_FROM = 0.4       # the crush works fully up to here; above it, it gives part of the lift back to the spikes:
CRUSH_GIVE_BACK = 0.15      #   at 100 % it takes this much less of its reduction (in dB) ...
CRUSH_GIVE_EASE = 0.05      #   ... eased in over this much of the knob, then in proportion
SH_EXTRA      = 2.5         # the sheen grows with the knob's extra lift: this much more per unit
F_OPEN_HZ     = 20000.0     # highHz at/above this: open top
F_CLOSED_HZ   = 18000.0     # highHz at/below this: top fully closed
MIN_RATIO     = 1.25        # highHz >= MIN_RATIO * lowHz
LOW_MIN, LOW_MAX   = 1000.0, 16000.0
HIGH_MIN, HIGH_MAX = 2000.0, 20000.0
Q_BW          = math.sqrt(0.5)

# matched ("decramped") section design
FIT_KLIN      = 14          # fixed linear fit grid: (k/KLIN) * FIT_FMAX * Nyquist, k = 1..KLIN
FIT_FMAX      = 0.90        #   ... plus two moving points at the section's zero and pole frequency
FIT_LAMBDA    = 1.0e-4      # Tikhonov weight pulling the denominator to the matched-pole one

# control rate / smoothing
CTRL_HZ       = 1500.0      # control tick rate: K = round(sr / CTRL_HZ) samples
SMOOTH_TAU    = 0.007       # each of the two cascaded one-pole parameter smoothers (s)
BYPASS_MS     = 15.0        # bypass crossfade length

# the crush: the parallel bus's limiter (see THE CRUSH in the header)
CRUSH_THRESHOLD_DB = 3.7    # the quick level this far over the band's recent level is limited ...
CRUSH_KNEE_DB      = 2.0    #   ... through a soft knee this wide (dB)
CRUSH_MOST_DB      = 40.0   # the deepest the gain ever goes (dB)
CRUSH_AVERAGE_BAND = 3.6    # the quick level: the band's power averaged (two one-poles of half this each) over this many
                            #   periods of the range's equivalent bandwidth for a pink spectrum ...
CRUSH_AVERAGE_MIN  = 1.0e-4 #   ... kept within these (s)
CRUSH_AVERAGE_MAX  = 0.005
CRUSH_ATTACK       = 5.0e-5 # the quick level follows that up with this ...
CRUSH_RELEASE      = 0.012  #   ... and down with this (s)
CRUSH_STEADY       = 0.002  # the steady level: two one-poles of this on the band's power (s) ...
CRUSH_RISE_LOUD    = 0.360  # the recent level follows it up with this while the band is at or over its long-term level,
CRUSH_RISE_QUIET   = 0.020  #   with this when it is CRUSH_QUIET of it or less (a smooth step in between) (s) ...
CRUSH_QUIET        = 0.25
CRUSH_FALL         = 0.030  #   ... and down with this (s)
CRUSH_LONG         = 1.0    # the band's long-term level: one pole on the steady level (s)
CRUSH_ACQUIRE      = 0.030  # after a reset, and when the knob comes up from 0, the recent level follows the band (its
                            #   averaged power) up at once for this long (s): a start, not a hit; while the range moves,
                            #   and this long after, it rises in CRUSH_RISE_QUIET
CRUSH_GAIN_TAU     = 8.0e-5 # the gain goes through two one-poles of this (s)
CRUSH_MAKEUP_DB    = 0.045  # what steady pink noise loses on its own peaks, given back (measured)
CRUSH_FLOOR        = 1.0e-10    # added to the recent level, in the band's units: nothing is limited near silence
CRUSH_SPAN_LEAST   = 1.0e-6     # what the lift adds on its plateau, at least, for the crush to listen
CRUSH_PINK_LEAST   = 1.0e-20    # ... and what a pink balance of unit level leaves in what it adds
CRUSH_TOP_HZ       = 20000.0    # the top of the range for the equivalent bandwidth (or 0.45 x the sample rate)
CRUSH_SPLIT_N      = 7          # the band's 90-degree pair: 2 * this + 1 first-order all-pass sections, ...
CRUSH_SPLIT_LO     = 300.0      #   ... accurate from here (or 0.05 x the sample rate) ...
CRUSH_SPLIT_HI     = 20000.0    #   ... to here (or 0.45 x the sample rate)
CRUSH_HIGH_PASS_RATIO = 0.18    # what the crush takes away is high-passed (2nd-order Butterworth) at this x the low edge:
                                #   the lift's skirt under the range is left alone
CRUSH_SMOOTH_RELEASE = 0.004    # with Smooth on, a second limiter, faster and deeper: its quick level lets go in this (s),
CRUSH_SMOOTH_THRESHOLD_DB = CRUSH_THRESHOLD_DB  # and from as far over the recent level as the crush's, this many times
CRUSH_SMOOTH_RATIO = 1.5        #   what is over is taken off (in dB), all of it at every position of the knob

# Smooth: withholds the lift where the input is harsh (acts on the added signal only)
SM_BANDS      = 12          # band-pass filters on the added signal: ten that can withhold, a third
SM_FIRST_HZ   = 2000.0      #   of an octave apart from here to 16 kHz, and one listener at each end
SM_TOP_HZ     = 19800.0     #   (a third of an octave below the first; here above the last), which
                            #   are only ever neighbours: they never withhold
SM_Q          = 3.0         # about half an octave wide: two neighbours together are as deep between
                            #   their centres as one band is on its centre
BAND_MATCH      = 2.0 ** (-0.5)         # a band equals its analog prototype on its centre and here
                                        #   (as a ratio to the centre: half an octave below it)
BAND_FIT_POINTS = 24        # fitting the detector's output to the analog magnitude: log-spaced frequencies ...
BAND_FIT_BELOW  = 8.0       #   ... from this far below the centre (as a ratio) ...
BAND_FIT_ABOVE  = 4.0       #   ... to this far above it, or 0.9 x Nyquist
SM_TOP_RATIO  = 0.45        # a band centred above this fraction of the sample rate is switched off
SM_REACH      = 2           # the local envelope of a band: the bands this many places below and above
                            #   (the listener next to it, for the first and the last)
SM_GRID_TOP   = 20000.0     # the lift is sampled on a grid from here downwards ...
SM_GRID_STEP  = 6           #   ... this many points per octave ...
SM_GRID_SIZE  = 36          #   ... down to 350 Hz
SM_BODY_HZ    = 800.0       # the "body" of the input: a wide band-pass on x
SM_BODY_Q     = 0.5
SM_BODY_GRID  = 61          # its own reference grid, 20 kHz down to 20 Hz
SM_DET_TAU    = 0.020       # one-pole on each band's mean square, and on the body filter's (s)
SM_BODY_REL   = 1.5         # the body follows that level up at once and falls slowly: it is the
                            #   recent level of the programme (s)
SM_FLOOR      = 4.0e-9      # noise-floor guard, added to every level before it is compared with another:
                            #   -84 dB re a full-scale square wave, about where a pink input of -75 dBFS sits
DB_PER_NEPER  = 10.0 / math.log(10.0)     # levels are powers: dB = DB_PER_NEPER * ln(power)
SM_DRY_FLOOR  = 1.0         # no cut of the bank's may take the output under the dry signal next to its band (as a gain)
SM_DRY_FLOOR_BESIDE = 0.955 #   ... but for this (0.4 dB under) beside a band that is held or stands inside the range
SC_INSIDE_LO, SC_INSIDE_HI = 0.6, 0.9   # a band the lift adds this much of its most to (power) or less is below the
                            #   range; this much or more: inside it
METER_BOTTOM  = 20.0        # a pink spectrum runs from here to the top (the meter's, and the overlap's grid)

# Smooth's law (see SMOOTH in the header).  Levels in dB, referred to the input and to a pink spectrum through the
# body, as above.
SC_CEILING_DB   = 0.75      # the pink ceiling: what is added may take a band this far over the pink balance, no
                            #   further (measured: bands land within +1.5 dB of the balance) ...
SC_CEILING_MIRROR = 1.0     #   ... and a band under the balance this much of as far again as it was under
SC_CEILING_TAU  = 0.300     # judged on the band and the body over this long (s; the meter's time constant) ...
SC_CEILING_SNAP_DB = 6.0    #   ... but a band whose quick level is this far from that level has a new level
SC_MOMENT_DB    = 7.5       # a band's level that is new may go this much further over the ceiling for SC_MOMENT_SHORT
SC_MOMENT_SHORT = 0.030     #   (s): a moment this short is a hit, whose spike the crush keeps the lift off already;
SC_MOMENT_LONG  = 0.050     #   none of it from SC_MOMENT_LONG (s) on, and what is left of the moment is judged on its own
SC_UNMIX        = 0.75      # the ceiling's band levels are sharpened this far towards what the bands' overlap says
SC_UNMIX_LEAST  = 0.25      #   each third octave holds by itself: never below this x the band's own reading ...
SC_UNMIX_MOST   = 2.0       #   ... nor above this x
SC_UNMIX_BLIND  = 0.05      # a band the lift adds this little to (against its own reading) is not sharpened
SC_UNMIX_GRID   = 48        # the overlap is integrated on this many points per octave, from METER_BOTTOM
SC_STEADY_DB    = 10.0      # resonance and presence count a burst only this far over the band's own usual level
SC_GUARD_DB     = 10.0      # the balance this far over SM_FLOOR: Smooth fully at work (it fades in from SM_FLOOR)
SC_MIDDLE_TAU   = 0.100     # resonance and presence: the bands over this long (s), at most SC_SOUNDING_DB over
SC_SOUNDING_DB  = 1.5       #   the band's quick level (what is left of a burst is not a resonance) and SC_USUAL_DB
SC_USUAL_DB     = 3.0       #   over its own usual level,
SC_SETTLED_DB   = 0.5       #   and this far over the level it has had since it last changed
SC_RING_LO, SC_RING_HI = 1.0, 2.25            # resonance: over the mean of the bands two places either side
SC_RING_GATE_LO, SC_RING_GATE_HI = -36.0, -24.0   #   once within this much of the balance (dB)
SC_RING_PEAK_LO, SC_RING_PEAK_HI = -1.0, 0.0  #   ... a peak of its own (or half of one between two bands): what its
                                              #   third octave holds by itself against what either band next to it
                                              #   holds, from here (none of the rule), all of it from here (dB)
SC_NARROW_REACH = 3                           #   ... and narrow: of what it stands over the bands this many places
SC_NARROW_LO, SC_NARROW_HI = 0.20, 0.30       #   either side by, the bands two places either side have less than
SC_NARROW_LEAST_DB = 0.5                      #   this part (all of the rule) ... this (none), of at least this (dB)
SC_HISS_LO, SC_HISS_HI = 4.0, 10.0            # a hard "s", a spitty transient: quick level over its own usual level ...
SC_HISS_REACH   = 3                           #   ... and further over it than a band this many places away is over
SC_HISS_ALONE_LO, SC_HISS_ALONE_HI = 4.0, 8.0 #   its own (a drum hit lifts them all) ...
SC_HISS_GATE_LO, SC_HISS_GATE_HI = 18.0, 26.0 #   ... unless this far under the balance (counts less ... not at all)
SC_HISS_REACH_LO, SC_HISS_REACH_HI = 0.55, 0.85   # a hissing band whose own cut can take this much of what is added on
                                              #   it or less leaves it to the plain gain; this much or more: none of it
SC_HISS_SHARED_REL = 0.040                    #   ... which lets go in this (s)
SC_PRESENCE_TOP = 6400.0                      # presence: bands centred from 2 kHz up to here, over the line from the
SC_PRESENCE_LO, SC_PRESENCE_HI = 1.5, 4.5     #   octave below (or the body) to the octave above
SC_PRESENCE_GATE_LO, SC_PRESENCE_GATE_HI = -9.0, -3.0   #   once within this much of the balance:
SC_PRESENCE_DROP_DB = 1.25                    #   its ceiling is this much lower then (dB)
SC_VOICING_LEAST_DB, SC_VOICING_MOST_DB = 5.5, 9.5   # Smooth's voicing: what is added on the harsh 2 to 6 kHz region is
                                              #   always held back by this much (dB of what is added) at the knob's
                                              #   start, this much at 100 % (in between, in proportion) ...
SC_VOICING_FULL_HZ, SC_VOICING_END_HZ = 5000.0, 8000.0   # ... all of it on bands centred up to here, less above, none
                                              #   from here on: the air keeps its lift; and only on bands in the range:
SC_VOICING_INSIDE_LO, SC_VOICING_INSIDE_HI = 0.85, 1.15  # none on a band centred this far under the low edge (x the
                                              #   edge) or further, all of it from here
SC_ATT_TAU      = 0.001     # what is withheld rises quickly ... (s)
SC_REL_TAU      = 0.060     #   ... and falls more slowly (s)
SC_SHARED_FRACTION = 0.1    # bands on which the lift adds this much of what it adds on the band it adds most to (as
                            #   power) are the range: what EVERY one of them wants withheld is one plain gain
SC_MOST         = 0.98      # a band's cut takes at most this much of what is added on its centre
SC_BOOST_MOST   = 0.5       #   ... and gives back at most this much (to restore the plain lift its neighbours take)
SC_CUT_TAU      = 0.003     # a band's cut moves towards what is solved for it with this (s)
SC_POINTS       = 3         # a band is solved on this many frequencies: its centre and
SC_POINT_SPREAD = 1.0 / 9.0 #   this far (octaves) either side of it
SC_SKIRT_POINTS = (0.55, 0.9, 1.5)   # the skirt (see SMOOTH) is solved on these frequencies, as ratios of its corner
                            #   (the sheen's high-pass corner, SH_HP_RATIO x the low edge) ...
SC_SKIRT_MOST   = 0.98      #   ... and takes at most this much of what is added far below its corner


# ----------------------------------------------------------------------------- the bank's quick and own levels
# Every band's quick level and its own usual level: Smooth's hiss rule and the steady levels of its ceiling read them.
QUICK_BT      = 6.0         # the quick level: bandwidth x time constant, the same in every band
QUICK_MIN     = 0.001       #   (time constant = QUICK_BT * SM_Q / centre frequency, two poles), kept between these (s)
QUICK_MAX     = 0.020
WEIGHT_TAU    = 0.300       # the power added lately in each band (the held-back reading): this time constant (s)
OWN_TAU       = 1.000       # the band's own usual level: one pole on its quick level IN dB (s) ...
OWN_SNAP      = 0.150       #   ... except that once the band has stayed OWN_LO over it for this long (s) it is a
OWN_FAST      = 0.050       #   new level, not a peak, and the reference catches up with this time constant (s)
OWN_LO        = 8.0
OWN_ACQUIRE   = 0.030       # after silence (the programme under twice SM_FLOOR), or while the band was outside the lift
                            #   (BLIND), its own level follows it up at once for this long (s): a start, not a peak
BLIND         = 1.0e-3      # a band whose pink reference after the lift (SmoothDesign.lift) is under this fraction of
                            #   the largest band's (30 dB) is outside the lift: what it reads is not a level of the input

# sheen: second harmonics of the octave below the range, lifted by the same curve as everything else
SH_GAIN       = 0.0072      # level of the harmonic generator's output, relative to its input's envelope, at
                            #   Creme = 100 % (scaled by the amount)
SH_HP_RATIO   = 0.45        # the source band: 4th-order Butterworth high-pass at this x the low edge ...
SH_LP_HZ      = 10000.0     #   ... and a 2nd-order Butterworth low-pass at the low edge, or here if that is lower
SH_TOP_RATIO  = 0.45        # neither corner goes above this x the sample rate
SH_ENV_REL    = 0.100       # the envelope that normalises the drive: up at once, down with this time constant (s)
SH_FLOOR      = 1.0e-5      # added to the envelope (-100 dBFS): below it the sheen fades into silence
SH_OS_BELOW   = 80000.0     # the generator runs at twice the sample rate below this rate, else at the sample rate
SH_HB_N       = 7           # the half-band filters of the 2x stage: this many all-pass coefficients ...
SH_HB_TBW     = 0.02        #   ... transition band +- this fraction of the doubled rate around the old Nyquist
SH_HIL_N      = 7           # the 90-degree phase splitter: 2 * SH_HIL_N + 1 first-order all-pass sections ...
SH_HIL_LO     = 300.0       #   ... accurate from here ...
SH_HIL_HI     = 20000.0     #   ... to here (or SH_TOP_RATIO x the generator's rate)


# Delta: what is heard is kept to the range.  Output minus input also holds the small phase
# turn every equaliser gives the frequencies around its band; that is not a lift and is not
# heard in the output, so steep filters just outside the range take it out of what Delta plays.
AUD_LOW_RATIO  = 0.75       # 4th-order Butterworth high-pass at this x the low edge
AUD_HIGH_RATIO = 1.33       # 4th-order Butterworth low-pass at this x the high edge, blended in by the closure
AUD_TOP_RATIO  = 0.45       # neither corner goes above this x the sample rate
AUD_K          = (float(np.float32(1.8477590650225735)), float(np.float32(0.7653668647301796)))   # 1/Q of the two sections
AUD_K2         = float(np.float32(math.sqrt(2.0)))       # 1/Q of a 2nd-order Butterworth section


# ----------------------------------------------------------------------------- helpers
def constrain_range(low_hz, high_hz):
    lo = min(max(float(low_hz), LOW_MIN), LOW_MAX)
    hi = min(max(float(high_hz), HIGH_MIN), HIGH_MAX)
    hi = min(max(hi, lo * MIN_RATIO), HIGH_MAX)
    return lo, hi


def closure(high_hz):
    """0 at/above 20 kHz (open top) ... 1 at/below 18 kHz (closed top); C1-continuous."""
    u = math.log(F_OPEN_HZ / max(high_hz, 1.0)) / math.log(F_OPEN_HZ / F_CLOSED_HZ)
    u = min(max(u, 0.0), 1.0)
    return u * u * (3.0 - 2.0 * u)


def _eased_ramp(v, ease):
    """0 below 0, then v^2 / (2 ease) up to ease, then v - ease / 2: a ramp whose slope rises smoothly."""
    return 0.0 if v <= 0.0 else (0.5 * v * v / ease if v < ease else v - 0.5 * ease)


def lift_db_for(creme):
    """The plateau lift in dB at the knob's position (0..1)."""
    v = max(0.0, creme - LAW_KNEE)
    return LAW_BASE_DB * creme + LAW_EXTRA_DB * _eased_ramp(v, LAW_EASE) - LAW_BEND * v * v


def crush_depth_for(creme):
    """How much of its reduction (in dB) the crush takes at the knob's position."""
    given = _eased_ramp(creme - CRUSH_GIVE_FROM, CRUSH_GIVE_EASE) / (1.0 - CRUSH_GIVE_FROM - 0.5 * CRUSH_GIVE_EASE)
    return 1.0 - CRUSH_GIVE_BACK * given


def sheen_amount_for(creme):
    """The sheen's scale at the knob's position: the knob itself up to LAW_KNEE, growing with the extra lift above."""
    return creme + SH_EXTRA * _eased_ramp(creme - LAW_KNEE, LAW_EASE)


# ----------------------------------------------------------------------------- analog prototypes
# Every section is a "generalised high shelf":
#   H(s) = ((wp/wz)^2 s^2 + wp^2/(wz qz) s + wp^2) / (s^2 + (wp/qp) s + wp^2)
# DC gain exactly 1, HF gain (wp/wz)^2.  Described by the tuple (wz, qz, wp, qp)  [rad/s].

def analog_sections(g_db, low_hz, high_hz, t=None):
    """Returns the three analog sections for a total plateau gain g_db (dB).
    t = closure amount (0 open .. 1 closed); derived from high_hz when not given
    (the engine smooths t separately, so it passes it explicitly)."""
    if t is None:
        t = closure(high_hz)
    wl = 2.0 * math.pi * low_hz
    wh = 2.0 * math.pi * high_hz
    # --- S1: Butterworth high shelf, gain g1, midpoint at wl
    r1 = 10.0 ** ((1.0 - t) * g_db / 80.0)            # g1^(1/4)
    s1 = (wl / r1, Q_BW, wl * r1, Q_BW)
    # --- S2, S3: Butterworth band shelf, gain g2, midpoints at wl and wh
    r2 = 10.0 ** (t * g_db / 80.0)                    # g2^(1/4)
    w0sq = wl * wh
    bw = wh - wl
    def split(rho):
        # roots of s^2 - p*bw*s + w0^2 with p = rho * exp(j*3pi/4)
        e = rho * bw * Q_BW
        r = math.sqrt(16.0 * w0sq * w0sq + 4.0 * e ** 4)
        v = math.sqrt(0.5 * (r + 4.0 * w0sq))
        u = e * e / v
        w_up = 0.5 * math.hypot(e + u, e + v)
        q = w_up / (e + u)
        return w0sq / w_up, w_up, q
    zl, zu, qz = split(r2)            # zeros  (prototype radius g2^(+1/4))
    pl, pu, qp = split(1.0 / r2)      # poles  (prototype radius g2^(-1/4))
    s2 = (zl, qz, pl, qp)             # lower edge: boost section
    s3 = (zu, qz, pu, qp)             # upper edge: cut section
    return [s1, s2, s3]


def analog_mag2(sec, f):
    wz, qz, wp, qp = sec
    w = 2.0 * math.pi * np.asarray(f, dtype=float)
    num = (wp * wp - (wp / wz) ** 2 * w * w) ** 2 + (wp * wp * w / (wz * qz)) ** 2
    den = (wp * wp - w * w) ** 2 + (wp * w / qp) ** 2
    return num / den


def analog_response_db(creme, low_hz, high_hz, f):
    """Ideal (analog) small-signal magnitude response in dB."""
    lo, hi = constrain_range(low_hz, high_hz)
    m = np.ones_like(np.asarray(f, dtype=float))
    for sec in analog_sections(lift_db_for(creme), lo, hi):
        m = m * analog_mag2(sec, f)
    return 10.0 * np.log10(m)


# ----------------------------------------------------------------------------- matched digital design
class SectionDesigner:
    """Designs digital biquads whose magnitude matches the analog section up to
    FIT_FMAX * Nyquist, and returns them as TPT-SVF coefficients."""

    def __init__(self, sr):
        self.sr = float(sr)
        self.fmax = FIT_FMAX * 0.5 * self.sr
        k = np.arange(1, FIT_KLIN + 1)
        self.f = np.concatenate([[0.0, 0.0], k / FIT_KLIN * self.fmax])   # [fz, fp, linear grid]
        w = 2.0 * math.pi * self.f / self.sr
        self.u = np.cos(w) - 1.0                                # basis 1: cos w  - 1
        self.v = np.cos(2.0 * w) - 1.0                          # basis 2: cos 2w - 1
        self.w2 = (2.0 * math.pi * self.f) ** 2

    def design(self, sec):
        """sec = (wz, qz, wp, qp)  ->  dict(b, a, g, k, alpha, beta)"""
        wz, qz, wp, qp = sec
        T = 1.0 / self.sr
        # 1) reference denominator: impulse-invariant ("matched") poles
        sig = wp / (2.0 * qp)
        disc = 1.0 - 1.0 / (4.0 * qp * qp)
        if disc >= 0.0:
            a1 = -2.0 * math.exp(-sig * T) * math.cos(min(wp * math.sqrt(disc) * T, 0.98 * math.pi))
        else:
            a1 = -2.0 * math.exp(-sig * T) * math.cosh(wp * math.sqrt(-disc) * T)
        a2 = math.exp(-2.0 * sig * T)
        A0 = (1.0 + a1 + a2) ** 2
        ar1 = 2.0 * a1 * (1.0 + a2) / A0          # A(w)/A(0) = 1 + ar1*u + ar2*v
        ar2 = 2.0 * a2 / A0
        # 2) analog target |H|^2 on the grid: two feature points (zero and pole frequency,
        #    clamped to the top of the grid) followed by the fixed linear grid
        for i, wf in enumerate((wz, wp)):
            ff = min(wf / (2.0 * math.pi), self.fmax)
            cw = math.cos(2.0 * math.pi * ff / self.sr)
            self.u[i] = cw - 1.0
            self.v[i] = 2.0 * cw * cw - 2.0
            self.w2[i] = (2.0 * math.pi * ff) ** 2
        w2 = self.w2
        ratio = (wp / wz) ** 2
        num = (wp * wp - ratio * w2) ** 2 + (wp * wp / (wz * qz)) ** 2 * w2
        den = (wp * wp - w2) ** 2 + (wp / qp) ** 2 * w2
        Tg = num / den
        # 3) weighted linear least squares for  N(w) = 1 + c1 u + c2 v ,  A(w) = 1 + d1 u + d2 v
        #    residual_i = (N_i - T_i A_i) / (T_i Aref_i)      (relative error)
        #    + lambda*K * ((d1-ar1)^2 + (d2-ar2)^2)
        u, v = self.u, self.v
        wt = 1.0 / (Tg * (1.0 + ar1 * u + ar2 * v))
        M = np.stack([u * wt, v * wt, -Tg * u * wt, -Tg * v * wt], axis=1)
        rhs = (Tg - 1.0) * wt
        lam = FIT_LAMBDA * (FIT_KLIN + 2)
        MtM = M.T @ M
        Mtr = M.T @ rhs
        MtM[2, 2] += lam; MtM[3, 3] += lam
        Mtr[2] += lam * ar1; Mtr[3] += lam * ar2
        c1, c2, d1, d2 = np.linalg.solve(MtM, Mtr)
        # 4) spectral factorisation (minimum phase) of both polynomials, written directly
        #    in terms of the quantities the TPT-SVF needs:
        #       P(w) = 1 + p1 u + p2 v  ->  s = sqrt(P(pi)) , r = (leading coef - trailing coef)
        sn, rn = self._factor(c1, c2)
        sd, rd = self._factor(d1, d2)
        # 5) TPT-SVF realisation, delta form:  y = x + alpha*hp + beta*bp
        g = 1.0 / math.sqrt(sd)             # = tan(w_pole/2)-like integrator gain
        k = 2.0 * rd * g                    # damping (1/Q)
        alpha = sn / sd - 1.0               # (Nyquist gain) - 1
        beta = 2.0 * (rn - rd) * g
        # equivalent biquad (only used by the vectorised static path and for analysis)
        b = self._poly(sn, rn)
        a = self._poly(sd, rd)
        b = b / a[0]
        a = a / a[0]
        return dict(b=b, a=a, g=g, k=k, alpha=alpha, beta=beta)

    @staticmethod
    def _factor(c1, c2):
        """P(w) = 1 + c1 (cos w - 1) + c2 (cos 2w - 1) = |p0 + p1 z^-1 + p2 z^-2|^2 (min. phase).
        Returns s = p0 - p1 + p2 = sqrt(P(pi))  and  r = p0 - p2.   (p0 + p1 + p2 = 1.)"""
        s = math.sqrt(max(1.0 - 2.0 * c1, 1.0e-12))
        w = 0.5 * (1.0 + s)                               # p0 + p2
        r = math.sqrt(max(w * w - 2.0 * c2, 0.0))         # p0 - p2
        return s, r

    @staticmethod
    def _poly(s, r):
        w = 0.5 * (1.0 + s)
        return np.array([0.5 * (w + r), 0.5 * (1.0 - s), 0.5 * (w - r)])


def design_all(designer, g_db, low_hz, high_hz, t=None):
    """-> list of 3 section dicts.  Exactly-neutral sections get alpha = beta = 0."""
    out = []
    if t is None:
        t = closure(high_hz)
    gains = [(1.0 - t) * g_db, t * g_db, t * g_db]
    for sec, gd in zip(analog_sections(g_db, low_hz, high_hz, t), gains):
        d = designer.design(sec)
        if gd == 0.0:
            d['alpha'] = 0.0
            d['beta'] = 0.0
            d['b'] = d['a'].copy()
        out.append(d)
    return out


def digital_response(designer, creme, low_hz, high_hz, f):
    """Complex small-signal response of the digital chain (c = 1, mix = 1, 0 dB out)."""
    lo, hi = constrain_range(low_hz, high_hz)
    z = np.exp(-1j * 2.0 * math.pi * np.asarray(f, dtype=float) / designer.sr)
    h = np.ones_like(z)
    for d in design_all(designer, lift_db_for(creme), lo, hi):
        b, a = d['b'], d['a']
        h = h * (b[0] + b[1] * z + b[2] * z * z) / (a[0] + a[1] * z + a[2] * z * z)
    return h


# ----------------------------------------------------------------------------- smooth pieces
def _knee(value, low, high):
    """0 below low, 1 above high, a smooth step in between."""
    t = (value - low) / (high - low)
    t = min(max(t, 0.0), 1.0)
    return t * t * (3.0 - 2.0 * t)


def _deepest_cut(real, imag, floor=SM_DRY_FLOOR):
    """The deepest cut c of a band for which 1 + q (1 - c / (1 + ju)) never falls below SM_DRY_FLOOR in magnitude
    for any u: q = real + j imag is what is added on the band (relative to the dry signal, as the other bands'
    cuts leave it).  With v = 1 - c, D = |1 + q|^2 - floor^2 and G = 1 - floor^2, v is the root of
        (|q|^2 D - I^2) v^2 + 2 (I^2 + R D) v - (I^2 - G D) = 0"""
    size2 = real * real + imag * imag
    if not (size2 > 0.0) or not math.isfinite(size2):
        return 0.0
    i2 = imag * imag
    d = (1.0 + real) * (1.0 + real) + i2 - floor * floor
    rest = i2 - (1.0 - floor * floor) * d
    if d <= 0.0:
        return 0.0
    if rest <= 0.0:
        return 1.0
    qa = size2 * d - i2
    qb = i2 + real * d
    if abs(qa) > 1.0e-9 * abs(qb):
        disc = qb * qb + qa * rest
        if disc < 0.0:
            return 0.0
        v = (-qb + math.sqrt(disc)) / qa
        if v < 0.0:
            return 0.0
    else:
        v = 0.5 * rest / qb if qb > 0.0 else 1.0
    return min(max(1.0 - v, 0.0), 1.0)



def _gauss_jordan(a):
    """The inverse of a small square matrix, by Gauss-Jordan elimination with partial pivoting, exactly as
    the engine does it (so that both get the same numbers)."""
    n = len(a)
    a = [[float(a[i][j]) for j in range(n)] for i in range(n)]
    inv = [[1.0 if i == j else 0.0 for j in range(n)] for i in range(n)]
    for c in range(n):
        pivot = c
        for r in range(c + 1, n):
            if abs(a[r][c]) > abs(a[pivot][c]):
                pivot = r
        a[c], a[pivot] = a[pivot], a[c]
        inv[c], inv[pivot] = inv[pivot], inv[c]
        scale = 1.0 / a[c][c]
        a[c] = [v * scale for v in a[c]]
        inv[c] = [v * scale for v in inv[c]]
        for r in range(n):
            if r == c:
                continue
            factor = a[r][c]
            a[r] = [a[r][j] - factor * a[c][j] for j in range(n)]
            inv[r] = [inv[r][j] - factor * inv[c][j] for j in range(n)]
    return inv


def band_damping(f0, q, sr):
    """The damping k of a band's state-variable filter (see BandPass)."""
    g = math.tan(math.pi * f0 / sr)
    f1 = BAND_MATCH * f0
    t1 = math.tan(math.pi * f1 / sr)
    return (t1 / g - g / t1) / (q * (f1 / f0 - f0 / f1))


class BandPass:
    """One band of the Smooth stage: a trapezoidal state-variable filter with two outputs.

    held      k * bandpass: unity gain and zero phase on the centre f0 at every sample rate
              (g = tan(pi f0 / sr)).  This is the part of the added signal that can be
              withheld; 1 - w * held is the classic cut centred on f0.  The damping k makes
              the response equal to the analog band-pass  (s/q) / (s^2 + s/q + 1)  at one
              more frequency, BAND_MATCH x f0 below the centre.  Below the centre the band
              is then close to its analog shape; above it, it is narrower near Nyquist,
              as it must be for a filter with zero phase on its centre.

    heard     beta * bandpass + alpha * highpass: what the detector listens to.  alpha and
              beta are fitted (least squares on the relative error of |H|^2, at
              BAND_FIT_POINTS log-spaced frequencies from f0 / BAND_FIT_BELOW up to
              BAND_FIT_ABOVE x f0 or 0.9 x Nyquist) so that its MAGNITUDE follows the analog
              band-pass, skirts included, at every sample rate: the detector hears the same
              spectrum whatever the sample rate.  Its phase does not matter.

    Both are  c1 * v1 + c3 * v3  in the filter's own variables: v1 is the band-pass
    integrator's output and v3 the input minus the low-pass state, so the high-pass is
    v3 - (g + k) v1.
    """

    def __init__(self, f0, q, sr):
        self.f0, self.q, self.sr = float(f0), float(q), float(sr)
        g = math.tan(math.pi * f0 / sr)
        k = band_damping(f0, q, sr)
        g = min(max(g, 1.0e-4), 1.0e3)
        k = min(max(k, 0.02), 1.0e3)
        self.g, self.k = g, k
        # the detector's numerator:  |alpha s^2 + beta s|^2 = alpha^2 x^4 + beta^2 x^2  on s = jx
        top = min(FIT_FMAX * 0.5 * sr, BAND_FIT_ABOVE * f0)
        bottom = f0 / BAND_FIT_BELOW
        m11 = m12 = m22 = r1 = r2 = 0.0
        for i in range(BAND_FIT_POINTS):
            f = bottom * (top / bottom) ** (i / (BAND_FIT_POINTS - 1.0))
            x = math.tan(math.pi * f / sr) / g
            x2 = x * x
            den = (1.0 - x2) ** 2 + k * k * x2
            target = 1.0 / (1.0 + (q * (f / f0 - f0 / f)) ** 2)
            a = x2 * x2 / (den * target)
            b = x2 / (den * target)
            m11 += a * a; m12 += a * b; m22 += b * b
            r1 += a; r2 += b
        det = m11 * m22 - m12 * m12
        alpha2 = (r1 * m22 - r2 * m12) / det if det > 0.0 else 0.0
        beta2 = (m11 * r2 - m12 * r1) / det if det > 0.0 else k * k
        if not (alpha2 >= 0.0 and beta2 > 0.0):          # never seen: the plain band-pass
            alpha2, beta2 = 0.0, k * k
        alpha, beta = math.sqrt(alpha2), math.sqrt(beta2)
        self.heard = (beta - alpha * (g + k), alpha)             # coefficients of v1 and v3
        self.held = (k, 0.0)
        self._num_heard = (alpha, beta)
        self._num_held = (0.0, k)

    def _response(self, tans, num):
        s = 1j * np.asarray(tans, dtype=float) / self.g
        return (num[0] * s * s + num[1] * s) / (s * s + self.k * s + 1.0)

    def heard_response(self, tans):
        """Complex response of the detector's output at the frequencies whose tan(pi f / sr) are given."""
        return self._response(tans, self._num_heard)

    def held_response(self, tans):
        return self._response(tans, self._num_held)

    def _biquad(self, num):
        g, k = self.g, self.k
        a0 = 1.0 + g * k + g * g
        return (np.array([num[0] + g * num[1], -2.0 * num[0], num[0] - g * num[1]]) / a0,
                np.array([a0, 2.0 * (g * g - 1.0), 1.0 - g * k + g * g]) / a0)

    def heard_biquad(self):
        """The detector's output as a biquad (b, a), for the vectorised static path."""
        return self._biquad(self._num_heard)

    def held_biquad(self):
        return self._biquad(self._num_held)


class SmoothDesign:
    """Everything about the Smooth stage that depends only on the sample rate.

    The bank: SM_BANDS band-passes with fixed centres (see BandPass).  Each has two outputs:
    the part of the added signal that can be withheld, with unity gain and zero phase on the
    band's centre, and what the detector hears, whose magnitude follows the analog band-pass
    at every sample rate.

    The reference tables: what a pink spectrum (equal power per octave, up to SM_GRID_TOP)
    produces in each band after a given lift, so that band levels can be referred back to the
    input whatever the amount and range are doing; the same for the body filter; and how
    much of each band is heard at its neighbours' centres (the overlap matrix).
    """

    def __init__(self, sr):
        self.sr = sr = float(sr)
        n = SM_BANDS
        self.f0 = [SM_FIRST_HZ * 2.0 ** ((i - 1) / 3.0) for i in range(n - 1)] + [SM_TOP_HZ]
        self.on = [f <= SM_TOP_RATIO * sr for f in self.f0]
        self.centre_tan = [math.tan(math.pi * f / sr) if on else 1.0 for f, on in zip(self.f0, self.on)]
        self.band = [BandPass(f, SM_Q, sr) if on else None for f, on in zip(self.f0, self.on)]
        # the grid the lift is sampled on (log spaced, so a pink spectrum weighs every point alike)
        top = min(SM_GRID_TOP, 0.49 * sr)
        self.grid = [top * 2.0 ** (-m / SM_GRID_STEP) for m in range(SM_GRID_SIZE)]
        self.grid_tan = [math.tan(math.pi * f / sr) for f in self.grid]
        step = math.log(2.0) / SM_GRID_STEP
        ends = np.ones(SM_GRID_SIZE)
        ends[0] = ends[-1] = 0.5
        self.weights = np.zeros((n, SM_GRID_SIZE))            # band power = weights @ |lift - 1|^2 (pink in)
        for i in range(n):
            if self.on[i]:
                self.weights[i] = step * ends * np.abs(self.band[i].heard_response(self.grid_tan)) ** 2
        # body filter on the input, and its level for the same pink spectrum
        body_hz = min(SM_BODY_HZ, 0.1 * sr)
        self.body = BandPass(body_hz, SM_BODY_Q, sr)
        body_grid = [top * 2.0 ** (-m / SM_GRID_STEP) for m in range(SM_BODY_GRID)]
        body_ends = np.ones(SM_BODY_GRID)
        body_ends[0] = body_ends[-1] = 0.5
        self.body_ref = float(np.sum(step * body_ends * np.abs(self.body.heard_response(
            [math.tan(math.pi * f / sr) for f in body_grid])) ** 2))
        # control-rate coefficients
        self.K = K = max(1, int(round(sr / CTRL_HZ)))
        self.k_det = 1.0 - math.exp(-K / (SM_DET_TAU * sr))
        self.k_body_rel = 1.0 - math.exp(-K / (SM_BODY_REL * sr))
        # Smooth: what a unit pink spectrum leaves in each band without the lift
        self.pink = [0.0] * n
        for i in range(n):
            for m in range(SM_GRID_SIZE):
                self.pink[i] += float(self.weights[i, m])
        # The bank's cuts multiply: each band is solved on SC_POINTS frequencies around its centre, so here is every
        # band's held output on those; and for the partial fractions each band's pole (in its own variable), the
        # residue of its own unit cut there, and every other band's held output on that pole
        self.point_tan = [[0.0] * SC_POINTS for _ in range(n)]
        self.held_at = [[[0j] * SC_POINTS for _ in range(n)] for _ in range(n)]     # [i][k][m]: band k on band i's points
        self.damping = [1.0] * n
        self.pole = [0j] * n
        self.residue = [0j] * n
        self.pole_held = [[0j] * n for _ in range(n)]
        for i in range(n):
            for m in range(SC_POINTS):
                offset = SC_POINT_SPREAD * (2.0 * m / (SC_POINTS - 1.0) - 1.0)
                self.point_tan[i][m] = math.tan(math.pi * min(self.f0[i] * 2.0 ** offset, 0.47 * sr) / sr)
                for k in range(n):
                    if self.on[i] and self.on[k]:
                        self.held_at[i][k][m] = complex(self.band[k].held_response([self.point_tan[i][m]])[0])
            self.damping[i] = self.band[i].k if self.on[i] else 1.0
            kd = self.damping[i]
            self.pole[i] = complex(-0.5 * kd, math.sqrt(max(1.0 - 0.25 * kd * kd, 1.0e-4)))
            self.residue[i] = complex(-0.5 * kd, -0.25 * kd * kd / self.pole[i].imag)
            for j in range(n):
                if i == j or not (self.on[i] and self.on[j]):
                    continue
                sj = (self.band[i].g / self.band[j].g) * self.pole[i]      # band i's pole in band j's variable
                kj = self.band[j].k
                self.pole_held[i][j] = kj * sj / (sj * sj + kj * sj + 1.0)
        # What a unit pink level in each third octave (the lowest takes all below it, the highest all above) leaves
        # in each band's detector, and its inverse: what each third octave holds by itself, from the bands' readings
        mix = [[0.0] * n for _ in range(n)]
        points = max(1, int(math.ceil(math.log2(top / METER_BOTTOM) * SC_UNMIX_GRID)))
        ustep = math.log(top / METER_BOTTOM) / points
        for p in range(points):
            frequency = METER_BOTTOM * math.exp((p + 0.5) * ustep)
            tangent = math.tan(math.pi * frequency / sr)
            third = 0
            while third + 1 < n and self.on[third + 1] and frequency * frequency >= self.f0[third] * self.f0[third + 1]:
                third += 1
            for b in range(n):
                if self.on[b]:
                    mix[b][third] += ustep * float(abs(self.band[b].heard_response([tangent])[0]) ** 2)
        for b in range(n):
            if not self.on[b]:
                mix[b][b] = 1.0
        try:
            inverse = _gauss_jordan(mix)
            good = all(math.isfinite(v) for row in inverse for v in row)
        except ZeroDivisionError:
            good = False
        self.unmix_base = inverse if good else [[0.0] * n for _ in range(n)]      # (zeros: no sharpening)
        self.ceiling_ticks = max(1, int(math.floor(SC_CEILING_TAU * sr / K + 0.5)))
        self.moment_ticks = max(2, int(math.floor(SC_MOMENT_LONG * sr / K + 0.5)))
        self.k_hiss_shared_rel = 1.0 - math.exp(-K / (SC_HISS_SHARED_REL * sr))
        self.k_cut = 1.0 - math.exp(-K / (SC_CUT_TAU * sr))
        self.k_ceiling = 1.0 - math.exp(-K / (SC_CEILING_TAU * sr))
        self.k_middle = 1.0 - math.exp(-K / (SC_MIDDLE_TAU * sr))
        self.k_sc_att = 1.0 - math.exp(-K / (SC_ATT_TAU * sr))
        self.k_sc_rel = 1.0 - math.exp(-K / (SC_REL_TAU * sr))
        # Smooth's voicing: all of it up to SC_VOICING_FULL_HZ, none from SC_VOICING_END_HZ on
        self.voicing_shape = [1.0 - _knee(math.log(f / SC_VOICING_FULL_HZ) / math.log(SC_VOICING_END_HZ / SC_VOICING_FULL_HZ), 0.0, 1.0)
                              for f in self.f0]

    @staticmethod
    def added(coefs, tans):
        """What the lift given by the section coefficients adds, H - 1, at tan (pi f / sr), built up section by section
        without cancellation."""
        t = np.asarray(tans)
        total = np.zeros(len(t), dtype=complex)
        for q in range(3):
            g, k, al, be = coefs[4 * q: 4 * q + 4]
            s = 1j * t / g
            d = (al * s * s + be * s) / (s * s + k * s + 1.0)
            total = total + d + total * d
        return total

    def pink_added(self, coefs):
        """What a pink balance of unit level (equal power per octave) leaves in what the lift adds: the trapezoidal rule
        over the grid.  The crush hears its band in these units, so that a move of the knob or the range is not heard
        as a change of the music."""
        step = math.log(2.0) / SM_GRID_STEP
        a2 = np.abs(self.added(coefs, self.grid_tan)) ** 2
        return float(step * (np.sum(a2) - 0.5 * (a2[0] + a2[-1])))

    def lift(self, coefs, skirt_g=1.0):
        """What the lift given by the section coefficients (g, k, alpha, beta for each section, as the engine holds
        them) means for each band.  Returns the band's mean square for a unit pink spectrum after the lift (band
        levels divided by it are levels of the input), and keeps for Smooth:

        last_added        what the lift adds on each band's SC_POINTS frequencies (complex)
        last_point_real   the mean of its real part over those, last_point_power the mean of its power
        last_unmix        the sharpening of the ceiling's levels: a third octave's own level is the inverse of the
                          overlap on the bands' powers, over the same on what a pink balance leaves in them (so a
                          pink balance reads the same with it as without); not where the lift adds next to nothing
        """
        n = SM_BANDS
        grid = self.added(coefs, self.grid_tan)
        power = [float(v) for v in self.weights @ (np.abs(grid) ** 2)]
        self.last_added = [[0j] * SC_POINTS for _ in range(n)]
        self.last_point_real = [0.0] * n
        self.last_point_power = [0.0] * n
        for b in range(n):
            if not self.on[b]:
                continue
            values = self.added(coefs, self.point_tan[b])
            for m in range(SC_POINTS):
                a = complex(values[m])
                self.last_added[b][m] = a
                self.last_point_real[b] += a.real / SC_POINTS
                self.last_point_power[b] += (a.real * a.real + a.imag * a.imag) / SC_POINTS
        self.last_unmix = [[0.0] * n for _ in range(n)]
        for j in range(n):
            pink = 0.0
            for b in range(n):
                pink += self.unmix_base[j][b] * power[b]
            usable = (self.on[j] and self.pink[j] > 0.0 and pink * self.pink[j] > SC_UNMIX_BLIND * power[j]
                      and power[j] > 1.0e-30)
            for b in range(n):
                self.last_unmix[j][b] = self.unmix_base[j][b] * power[b] / pink if usable else (1.0 if j == b else 0.0)
        # the skirt: a one-pole low-pass, 1 / (1 + j t / g), on the sheen's high-pass corner as the lift stands; on every
        # band's frequencies, and on its own (SC_SKIRT_POINTS x its corner, where the lift's skirt is), with what the
        # lift adds there and every band's held output there
        self.skirt_g = skirt_g

        def low_pass(t):
            x = t / skirt_g
            scale = 1.0 / (1.0 + x * x)
            return complex(scale, -x * scale)

        self.skirt_at = [[low_pass(self.point_tan[b][m]) for m in range(SC_POINTS)] for b in range(n)]
        corner = math.atan(skirt_g)
        tans = [math.tan(min(r * corner, 0.47 * math.pi)) for r in SC_SKIRT_POINTS]
        self.skirt_low = [low_pass(t) for t in tans]
        self.skirt_added = [complex(v) for v in self.added(coefs, tans)]
        self.skirt_held = [[complex(self.band[k].held_response([t])[0]) if self.on[k] else 0j for t in tans]
                           for k in range(n)]
        return power, None


class SmoothControl:
    """The bank's band levels and the body: band powers in, levels referred to the input out."""

    def __init__(self, design):
        self.de = design
        self.reset()

    def reset(self):
        n = SM_BANDS
        self.level = [0.0] * n          # smoothed band power, referred to the input
        self.body_level = 0.0           # smoothed body power, in the same units
        self.body = 0.0                 # the body: follows its level up at once, falls slowly
        self.body_now = 0.0             # the body's power in the last control period, referred to pink

    def levels(self, power, body_power, lift):
        """The bank's detectors: power[i], the mean square of band i over the last control period (mean over
        channels); body_power: the same for the body filter; lift[i]: from SmoothDesign.lift()."""
        de = self.de
        n = SM_BANDS
        lev = self.level
        for i in range(n):
            if de.on[i]:
                target = power[i] / lift[i] if lift[i] > 1.0e-30 else 0.0
                lev[i] += de.k_det * (target - lev[i])
        self.body_now = body_power / de.body_ref
        self.body_level += de.k_det * (self.body_now - self.body_level)
        if self.body_level > self.body:
            self.body = self.body_level
        else:
            self.body += de.k_body_rel * (self.body_level - self.body)


# ----------------------------------------------------------------------------- the sheen (and the all-pass designs)
def halfband_coefs(count, tbw):
    """Coefficients of an elliptic half-band filter made of two all-pass chains (closed form):
    H(z) = (A0(z^2) + z^-1 A1(z^2)) / 2, A0 from the even-numbered coefficients, A1 from the odd,
    each section (c + z^-2) / (1 + c z^-2).  Pass band up to (1/4 - tbw) of the sample rate,
    stop band from (1/4 + tbw)."""
    k = math.tan((1.0 - 2.0 * tbw) * math.pi / 4.0) ** 2
    kk = (1.0 - k * k) ** 0.25
    e = 0.5 * (1.0 - kk) / (1.0 + kk)
    e4 = e ** 4
    q = e * (1.0 + e4 * (2.0 + e4 * (15.0 + 150.0 * e4)))
    order = 2 * count + 1
    out = []
    for index in range(count):
        c = index + 1
        num, i, sign = 0.0, 0, 1.0
        while True:
            term = q ** (i * (i + 1)) * math.sin((2 * i + 1) * c * math.pi / order) * sign
            num += term
            sign = -sign
            i += 1
            if abs(term) < 1.0e-100:
                break
        num *= q ** 0.25
        den, i, sign = 0.0, 1, -1.0
        while True:
            term = q ** (i * i) * math.cos(2 * i * c * math.pi / order) * sign
            den += term
            sign = -sign
            i += 1
            if abs(term) < 1.0e-100:
                break
        den += 0.5
        ww = (num / den) ** 2
        x = math.sqrt((1.0 - ww * k) * (1.0 - ww / k)) / (1.0 + ww)
        out.append((1.0 - x) / (1.0 + x))
    return out


def phase_splitter_poles(count, ratio):
    """Two chains of first-order all-pass sections (p - s) / (p + s) whose outputs are 90 degrees
    apart over a band of the given ratio (top / bottom), centred on 1 rad/s: the same elliptic
    design as halfband_coefs, moved to the analog axis.  Returns the pole frequencies of the two
    chains (count even: count and count + 1 poles; count odd: count + 1 and count)."""
    tbw = math.atan(ratio ** -0.5) / math.pi
    first, second = [], [1.0]
    for i, c in enumerate(halfband_coefs(count, tbw)):
        r = math.sqrt(c)
        pair = [(1.0 - r) / (1.0 + r), (1.0 + r) / (1.0 - r)]
        (first if i % 2 == 0 else second).extend(pair)
    return sorted(first), sorted(second)


class SheenDesign:
    """Everything about the sheen that depends only on the sample rate.

    Every all-pass section here, at whatever rate it runs, is  y[n] = c * (x[n] - y[n-1]) + x[n-1].
    """

    def __init__(self, sr):
        self.sr = sr = float(sr)
        self.os = 2 if sr < SH_OS_BELOW else 1
        self.rate = rate = sr * self.os                      # the rate the generator runs at
        hb = halfband_coefs(SH_HB_N, SH_HB_TBW) if self.os == 2 else []
        self.hb0 = hb[0::2]                                  # all-pass coefficients of the two half-band paths
        self.hb1 = hb[1::2]
        lo = min(SH_HIL_LO, 0.05 * rate)
        hi = min(SH_HIL_HI, SH_TOP_RATIO * rate)
        t_lo = math.tan(math.pi * lo / rate)
        t_hi = math.tan(math.pi * hi / rate)
        centre = math.sqrt(t_lo * t_hi)
        pa, pb = phase_splitter_poles(SH_HIL_N, t_hi / t_lo)
        # (p - s) / (p + s) with s = (1 - z^-1) / (1 + z^-1)  ->  (c + z^-1) / (1 + c z^-1),  c = (p - 1) / (p + 1)
        self.hil_a = [(centre * p - 1.0) / (centre * p + 1.0) for p in pa]
        self.hil_b = [(centre * p - 1.0) / (centre * p + 1.0) for p in pb]
        self.env_keep = math.exp(-2.0 / (SH_ENV_REL * rate))  # what is left of the squared envelope a sample later
        self.top = SH_TOP_RATIO * sr

    def corners(self, low_hz):
        """tan(pi f / sr) of the source band's high-pass and low-pass corners for a low edge."""
        hp = min(SH_HP_RATIO * low_hz, self.top)
        lp = min(low_hz, SH_LP_HZ, self.top)
        return math.tan(math.pi * hp / self.sr), math.tan(math.pi * lp / self.sr)


def _allpass_chain(coefs, x):
    for c in coefs:
        x = lfilter([c, 1.0], [1.0, c], x, axis=-1)
    return x


def _tpt_biquad(g, k, kind):
    """The transfer function of one trapezoidal state-variable section as a biquad (b, a)."""
    a0 = 1.0 + g * k + g * g
    a = np.array([a0, 2.0 * (g * g - 1.0), 1.0 - g * k + g * g]) / a0
    b = (np.array([1.0, -2.0, 1.0]) if kind == 'hp' else g * g * np.array([1.0, 2.0, 1.0])) / a0
    return b, a


def sheen_static(x, sr, low_hz, design=None, parts=False):
    """The sheen for a low edge that does not move: what is added to the INPUT OF THE LIFT (so the
    lift's own curve, amount and range shape it).  x: (channels, samples)."""
    de = design or SheenDesign(sr)
    g_hp, g_lp = de.corners(low_hz)
    u = x
    for k in AUD_K:                                          # 4th-order Butterworth high-pass
        b, a = _tpt_biquad(g_hp, k, 'hp')
        u = lfilter(b, a, u, axis=-1)
    b, a = _tpt_biquad(g_lp, math.sqrt(2.0), 'lp')           # 2nd-order Butterworth low-pass
    u = lfilter(b, a, u, axis=-1)
    if de.os == 2:
        v = np.empty(u.shape[:-1] + (2 * u.shape[-1],))
        v[..., 0::2] = _allpass_chain(de.hb0, u)
        v[..., 1::2] = _allpass_chain(de.hb1, u)
    else:
        v = u
    ra = _allpass_chain(de.hil_a, v)
    rb = _allpass_chain(de.hil_b, v)
    p = ra * ra + rb * rb
    # squared envelope: up at once, down exponentially:  e[n] = max(p[n], keep * e[n-1])
    n = p.shape[-1]
    decay = math.log(de.env_keep) * np.arange(n)
    with np.errstate(divide='ignore'):
        e = np.exp(np.maximum.accumulate(np.log(p) - decay, axis=-1) + decay)
    y = (ra * ra - rb * rb) / np.sqrt(e + SH_FLOOR * SH_FLOOR)
    if de.os == 2:
        # the later sample of each pair through the first path, the earlier through the second
        y = 0.5 * (_allpass_chain(de.hb0, y[..., 1::2]) + _allpass_chain(de.hb1, y[..., 0::2]))
    q = SH_GAIN * y
    return (q, dict(source=u, env=np.sqrt(e), raw=y)) if parts else q


class BankControl:
    """The control-rate part of the bank: band powers in, the bank's weights and Smooth's plain gain out.

    It owns a SmoothControl (band levels and the body), keeps every band's quick level and its own usual level, and
    runs Smooth's law.  Smooth's plain gain (shared) is one gain on everything added, and takes only what EVERY band
    of the range wants withheld; everything else is the bank's, band by band:

        air_out = shared * (air + sum_k (w_k * held_k(air) + wl_k * lowpass_k(air)))

    the partial fractions of  shared * prod_k (1 - cut_k held_k)(air).
    """

    def __init__(self, design):
        self.de = de = design
        self.sm = SmoothControl(de)
        n = SM_BANDS
        self.k_fast = [0.0] * n
        for i in range(n):
            tau = min(max(QUICK_BT * SM_Q / de.f0[i], QUICK_MIN), QUICK_MAX)
            self.k_fast[i] = 1.0 - math.exp(-de.K / (0.5 * tau * de.sr))     # two poles, half the time each
        self.k_weight = 1.0 - math.exp(-de.K / (WEIGHT_TAU * de.sr))
        self.silent_db = DB_PER_NEPER * math.log(2.0 * SM_FLOOR)       # the programme reads under this: silence
        self.acquire_ticks = int(round(OWN_ACQUIRE * de.sr / de.K))
        self.k_own = 1.0 - math.exp(-de.K / (OWN_TAU * de.sr))
        self.k_own_fast = 1.0 - math.exp(-de.K / (OWN_FAST * de.sr))
        self.snap_ticks = int(round(OWN_SNAP * de.sr / de.K))
        self.reset()

    def reset(self):
        n = SM_BANDS
        self.sm.reset()
        self.fast = [0.0] * n           # quickly smoothed band power, referred to the input (two poles:
        self.fast1 = [0.0] * n          #   this is the first)
        self.slow = [0.0] * n           # the power added in each band lately, as it is in the added signal
        self.acquire = [0] * n          # ticks left in which the own level follows the band up at once
        self.armed = [True] * n         # silence, or no lift in the band: the next sound starts an acquisition
        self.own = [DB_PER_NEPER * math.log(SM_FLOOR)] * n   # the band's own usual level: an average of its quick
                                        #   level IN dB (input-referred), so a peak does not raise it much
        self.risen = [0] * n            # control ticks the band has stayed OWN_LO over it
        self.ceiling = [0.0] * n        # the level the ceiling is judged on: the mean of the quick level since the
        self.ceiling_count = [0] * n    #   band last changed its level (control ticks in that mean)
        self.middle = [0.0] * n         # each band over SC_MIDDLE_TAU, of what it does steadily
        self.balance_level = 0.0        # the body over SC_CEILING_TAU ...
        self.balance_slow = 0.0         #   ... and over SM_BODY_REL ...
        self.balance = 0.0              #   ... and the larger of the two: the balance the ceiling is drawn through
        self.withheld = [0.0] * n       # how much of each band's lift Smooth withholds (smoothed)
        self.cut = [0.0] * n            # the bank's cuts (see _solve_cuts)
        self.shared = 1.0               # Smooth's plain gain on all that is added
        self.curve = [0.0] * n          # the part of each band's lift the ceiling alone wants withheld (smoothed)
        self.floor_for = [SM_DRY_FLOOR] * n   # how far each band's cut may take the output under the dry signal
        self.hiss_shared = 0.0          # what the plain gain withholds for a hard "s" below the range
        self.skirt_cut = 0.0            # the skirt's cut (see _solve_cuts)
        self.smooth_guard = 0.0         # Smooth at work (1) or idle near silence (0), from its law

    @staticmethod
    def _db(level):
        return DB_PER_NEPER * math.log(level + SM_FLOOR)

    def tick(self, power, body_power, lift, most, smooth_depth, drive=1.0, smooth_wanted=None, amount=0.0, low_hz=1000.0):
        """power, body_power, lift: as SmoothControl.levels and SmoothDesign.lift (most is not used); drive: the mix
        and what the crush leaves of the power added lately, as a gain (Smooth's ceiling is on what is heard);
        smooth_wanted: Smooth is on (its depth is on its way to 1; by default, when the depth is not 0).  Returns
        the weights on the bands' held outputs and those on their low-pass outputs."""
        de = self.de
        sm = self.sm
        n = SM_BANDS
        db = self._db
        sm.levels(power, body_power, lift)                  # band levels and the body
        # A band's own level is unknown after silence, and while the lift adds nothing in that band (Creme at 0, or
        # a band the lift does not reach): for the first OWN_ACQUIRE seconds after that it follows the band up at
        # once, so that the start of the music, or the knob coming up, is not taken for a run of loud peaks
        silent = DB_PER_NEPER * math.log(sm.body + SM_FLOOR) < self.silent_db
        blind = BLIND * max(lift[i] for i in range(n) if de.on[i])
        for i in range(n):
            if silent or lift[i] <= blind:
                self.armed[i] = True
                self.acquire[i] = 0
            elif self.armed[i]:
                self.armed[i] = False
                self.acquire[i] = self.acquire_ticks
            elif self.acquire[i] > 0:
                self.acquire[i] -= 1
        for i in range(n):
            if de.on[i]:
                target = power[i] / lift[i] if lift[i] > 1.0e-30 else 0.0
                self.fast1[i] += self.k_fast[i] * (target - self.fast1[i])
                self.fast[i] += self.k_fast[i] * (self.fast1[i] - self.fast[i])
                self.slow[i] += self.k_weight * (power[i] - self.slow[i])
                # resonance and presence: the band over 100 ms, of what it does steadily (a burst counts only as far
                # as SC_STEADY_DB over the band's own usual level, as it was after the last control tick)
                steady = min(target, math.exp((self.own[i] + SC_STEADY_DB) / DB_PER_NEPER))
                self.middle[i] += de.k_middle * (steady - self.middle[i])
                # the ceiling's level: the mean of the quick level since the band last changed its level (the quick
                # level SC_CEILING_SNAP_DB away from it), over SC_CEILING_TAU at most
                if self.ceiling_count[i] <= 0 or abs(db(self.fast[i]) - db(self.ceiling[i])) > SC_CEILING_SNAP_DB:
                    self.ceiling[i] = self.fast[i]
                    self.ceiling_count[i] = 1
                else:
                    self.ceiling_count[i] = min(self.ceiling_count[i] + 1, de.ceiling_ticks)
                    self.ceiling[i] += (self.fast[i] - self.ceiling[i]) / self.ceiling_count[i]
                    # a moment is over (SC_MOMENT_LONG): what is left of it is judged on its own, not on the mean
                    # that holds its spike
                    if self.ceiling_count[i] == de.moment_ticks and self.fast[i] < self.ceiling[i]:
                        self.ceiling[i] = self.fast[i]
                for name in ('fast1', 'fast', 'slow', 'ceiling', 'middle'):   # decayed under -300 dB: cleared, as the
                    if getattr(self, name)[i] < 1.0e-30:                    #   engine clears its state (no denormals)
                        getattr(self, name)[i] = 0.0
        # the balance the ceiling is drawn through: the body over 300 ms (as the meter has it), or over 1.5 s when
        # that is more (a breath between phrases is not judged against a body that has just gone)
        self.balance_level += de.k_ceiling * (sm.body_now - self.balance_level)
        self.balance_slow += de.k_body_rel * (sm.body_now - self.balance_slow)
        if self.balance_level < 1.0e-30:
            self.balance_level = 0.0
        if self.balance_slow < 1.0e-30:
            self.balance_slow = 0.0
        self.balance = max(self.balance_level, self.balance_slow)
        # every band's quick level in dB, and its own usual level: a one-second average of its quick level in dB,
        # which catches up quickly once the band has stayed OWN_LO over it for longer than a peak lasts (a new
        # level); after silence it follows the band up at once for OWN_ACQUIRE (the start of the music)
        quick = [0.0] * n
        for i in range(n):
            if de.on[i]:
                quick[i] = db(self.fast[i])
                if quick[i] > self.own[i] + OWN_LO:
                    self.risen[i] = min(self.risen[i] + 1, self.snap_ticks)
                else:
                    self.risen[i] = 0
                ko = self.k_own_fast if self.risen[i] >= self.snap_ticks else self.k_own
                self.own[i] += ko * (quick[i] - self.own[i])
                if self.acquire[i] > 0 and quick[i] > self.own[i]:
                    self.own[i] = quick[i]
        # Smooth: what it wants withheld on each band (its detectors run all the time, so it starts warm; its law
        # only while it is on or on its way).  Off, every kept part is exactly 1, the plain gain too, and the
        # weights are 0
        self._lift = lift
        if smooth_depth > 0.0 or (smooth_wanted if smooth_wanted is not None else False):
            self._smooth_law(quick, drive, amount, low_hz)
        else:
            self.smooth_guard = 0.0
            self.withheld = [0.0] * n
            self.curve = [0.0] * n
            self.hiss_shared = 0.0
        depth = smooth_depth
        kept = [1.0 - depth * self.withheld[i] for i in range(n)]
        self.kept_power = [1.0] * n
        holding = (any(kept[i] < 1.0 or self.cut[i] != 0.0 for i in range(n)) or self.hiss_shared > 0.0
                   or self.skirt_cut != 0.0)
        shared = 1.0
        if depth > 0.0 and holding:
            # the plain gain: what EVERY band of the range wants withheld; a band that wants nothing withheld
            # leaves it at 1
            reach = 0.0
            for i in range(1, n):
                if de.on[i]:
                    reach = max(reach, de.last_point_power[i])
            most_kept = -1.0
            for i in range(1, n):
                if de.on[i] and de.last_point_power[i] >= SC_SHARED_FRACTION * reach:
                    most_kept = max(most_kept, kept[i])
            # how far a band's cut may take the output under the dry signal beside it: not at all below the range
            # (there the lift adds next to no level, only phase) unless the band is held to the curve; SM_DRY_FLOOR_BESIDE inside
            # the range, and for a band that is over the curve
            for i in range(n):
                inside = _knee(de.last_point_power[i] / reach, SC_INSIDE_LO, SC_INSIDE_HI) if reach > 0.0 else 0.0
                self.floor_for[i] = SM_DRY_FLOOR - (SM_DRY_FLOOR - SM_DRY_FLOOR_BESIDE) * max(self.curve[i], inside)
            # ... and, for a hard "s" on bands whose own cut cannot take it (below the range, where what is added is
            # a quarter turn ahead of the dry signal), what the law leaves to the plain gain (hiss_shared)
            shared = min(max(min(1.0 if most_kept < 0.0 else most_kept, 1.0 - depth * self.hiss_shared), 1.0e-3), 1.0)
            self._solve_cuts(kept, shared, drive)
        else:
            self.cut = [0.0] * n
            self.skirt_cut = 0.0
        self.shared = shared
        # the cuts as the bank realises them: the partial fractions of their product, a weight on each band's held
        # output and one on its low-pass output
        held = [0.0] * n
        low = [0.0] * n
        cut = self.cut
        for b in range(n):
            if cut[b] != 0.0:
                r = cut[b] * de.residue[b]
                for other in range(1, n):
                    if other == b or cut[other] == 0.0:
                        continue
                    r = r * (1.0 - cut[other] * de.pole_held[b][other])
                held[b] = 2.0 * r.real / de.damping[b]
                low[b] = -2.0 * (r.real * de.pole[b].real + r.imag * de.pole[b].imag)
        return held, low

    def _solve_cuts(self, kept, shared, drive):
        """The bank's cuts for what Smooth wants kept.  kept[b]: the part of what is added that band b is to keep,
        as a plain gain on it would; shared: the plain gain; drive: the mix and the crush, as heard.  One
        Gauss-Seidel sweep from the cuts of the last control tick (see SMOOTH in the header).  Writes self.cut and
        self.kept_power (what each band keeps of the power added in it)."""
        de = self.de
        n = SM_BANDS
        cut = self.cut
        gain = drive * shared
        for b in range(n):
            self.kept_power[b] = shared * shared
            if not de.on[b]:
                cut[b] = 0.0
                continue
            # what the other bands' cuts leave on this band's frequencies
            # (the skirt's cut is one of them)
            z = [1.0 - self.skirt_cut * de.skirt_at[b][m] for m in range(SC_POINTS)]
            for other in range(1, n):
                if other == b or cut[other] == 0.0:
                    continue
                for m in range(SC_POINTS):
                    z[m] = z[m] * (1.0 - cut[other] * de.held_at[b][other][m])
            c = 0.0
            if b > 0:
                # out = e - c d on each frequency: e = 1 + a z, d = a z held (a: what is added, as heard)
                relative = min(1.0, kept[b] / shared)
                sum_x = sum_d = sum_e = target = 0.0
                most = SC_MOST
                for m in range(SC_POINTS):
                    a = gain * de.last_added[b][m]
                    p = a * z[m]
                    e = 1.0 + p
                    d = p * de.held_at[b][b][m]
                    sum_x += e.real * d.real + e.imag * d.imag
                    sum_d += d.real * d.real + d.imag * d.imag
                    sum_e += e.real * e.real + e.imag * e.imag
                    most = min(most, _deepest_cut(p.real, p.imag, self.floor_for[b]))
                    t = 1.0 + relative * a
                    target += t.real * t.real + t.imag * t.imag
                # (a band that is to keep all it has gets a cut only where its neighbours' cuts, which turn what is
                # added towards the dry signal's phase around the edges of the range, would leave it MORE than the
                # plain lift: nothing is added beyond the knob.  Its own cut is no cure for what they take from it)
                if sum_d > 1.0e-18:
                    disc = sum_x * sum_x - sum_d * (sum_e - target)
                    c = (sum_x - math.sqrt(disc)) / sum_d if disc > 0.0 else sum_x / sum_d
                    c = min(max(c, -SC_BOOST_MOST), most)
                # the cut moves towards that smoothly (the limit steps when a neighbour's cut moves), and stays
                # within the limit as it is now
                c = min(most, cut[b] + de.k_cut * (c - cut[b]))
                if abs(c) < 1.0e-6:
                    c = 0.0
            cut[b] = c
            power = 0.0
            for m in range(SC_POINTS):
                f = 1.0 - c * de.held_at[b][b][m]
                power += (z[m].real * z[m].real + z[m].imag * z[m].imag) * (f.real * f.real + f.imag * f.imag)
            self.kept_power[b] = shared * shared * power / SC_POINTS
        # the skirt: the cut of its low-pass that brings its own frequencies, below the range, back to what the plain
        # gain gives there (the bands' dips turn what is added there towards the dry signal's phase, and that would
        # add MORE than the plain lift; its low-pass cut turns it back, and takes a little of it).  Never a boost.
        sum_x = sum_d = sum_e = target = 0.0
        for m in range(len(SC_SKIRT_POINTS)):
            bk = 1.0 + 0j
            for k in range(1, n):
                if cut[k] != 0.0:
                    bk = bk * (1.0 - cut[k] * de.skirt_held[k][m])
            a = gain * de.skirt_added[m]
            p = a * bk
            e = 1.0 + p
            d = p * de.skirt_low[m]
            sum_x += e.real * d.real + e.imag * d.imag
            sum_d += d.real * d.real + d.imag * d.imag
            sum_e += e.real * e.real + e.imag * e.imag
            t = 1.0 + a
            target += t.real * t.real + t.imag * t.imag
        c = 0.0
        if sum_d > 1.0e-18:
            disc = sum_x * sum_x - sum_d * (sum_e - target)
            c = (sum_x - math.sqrt(disc)) / sum_d if disc > 0.0 else sum_x / sum_d
            c = min(max(c, 0.0), SC_SKIRT_MOST)
        self.skirt_cut += de.k_cut * (c - self.skirt_cut)
        if abs(self.skirt_cut) < 1.0e-6:
            self.skirt_cut = 0.0

    def _smooth_law(self, quick, drive, amount=0.0, low_hz=1000.0):
        """Smooth's law: how much of each band's lift to withhold, smoothed (quick up, slower down).  Bands 1 to
        SM_BANDS - 1: the top listener withholds too (an open top lifts everything above the bank).  quick: the
        bands' quick levels in dB; drive: the mix and what the crush leaves, as a gain."""
        de = self.de
        n = SM_BANDS
        db = self._db
        balance_db = db(self.balance)
        guard = _knee(balance_db - db(0.0), 0.0, SC_GUARD_DB)        # nothing to judge against near silence
        self.smooth_guard = guard
        middle = [db(self.middle[i]) if de.on[i] else 0.0 for i in range(n)]
        # Smooth's voicing: always a little less of what is added on the harsh region, deepening with the knob, only
        # on bands in the range
        voicing_db = SC_VOICING_LEAST_DB + (SC_VOICING_MOST_DB - SC_VOICING_LEAST_DB) * amount
        voicing = [1.0 - 10.0 ** (-0.05 * voicing_db * de.voicing_shape[i]
                                  * _knee(de.f0[i] / low_hz, SC_VOICING_INSIDE_LO, SC_VOICING_INSIDE_HI)) for i in range(n)]
        settled = [db(self.ceiling[i]) if de.on[i] else 0.0 for i in range(n)]
        # what each band's own third octave holds (the bands overlap: see the ceiling's sharpening)
        own_db = [0.0] * n
        for i in range(n):
            held = 0.0
            for other in range(n):
                held += de.last_unmix[i][other] * self.ceiling[other]
            if de.on[i]:
                own_db[i] = db(min(max(held, SC_UNMIX_LEAST * self.ceiling[i]), SC_UNMIX_MOST * self.ceiling[i]))
        hiss_most = hiss_power = hiss_left = 0.0
        for b in range(1, n):
            wanted = 0.0
            over_curve = 0.0
            if de.on[b] and de.pink[b] > 0.0:
                # The pink ceiling.  With what is added, a, kept to a fraction v, the band's power goes up by
                # 1 + 2 v g re(a) + v^2 g^2 |a|^2 (the mean over the band's frequencies); it may go up until the
                # band is SC_CEILING_DB over the pink balance and no further
                g = drive
                real = g * de.last_point_real[b]
                size2 = g * g * de.last_point_power[b]

                def withheld_for(level_db, allowance):
                    # (a band under the balance may go as far over it, and the allowance, as it was under it)
                    mirrored = SC_CEILING_MIRROR * max(0.0, balance_db - level_db)
                    room = math.exp((balance_db + allowance + mirrored - level_db) / DB_PER_NEPER) - 1.0
                    if not (size2 > 1.0e-12) or room >= 2.0 * real + size2:
                        return 0.0
                    if room <= 0.0:
                        return 1.0
                    return min(max(1.0 - (math.sqrt(real * real + size2 * room) - real) / size2, 0.0), 1.0)

                # ... judged on the band's level since it last changed, sharpened towards what its own third octave
                # holds (the bands overlap: a band next to a bump reads some of the bump)
                own3 = 0.0
                for other in range(n):
                    own3 += de.last_unmix[b][other] * self.ceiling[other]
                level = min(max(self.ceiling[b] + SC_UNMIX * (own3 - self.ceiling[b]), SC_UNMIX_LEAST * self.ceiling[b]),
                            SC_UNMIX_MOST * self.ceiling[b])
                # (a level that is new, a moment, may go SC_MOMENT_DB further for SC_MOMENT_SHORT: a hit)
                moment = SC_MOMENT_DB * (1.0 - _knee(self.ceiling_count[b] * de.K / de.sr, SC_MOMENT_SHORT, SC_MOMENT_LONG))
                wanted = withheld_for(db(level), SC_CEILING_DB + moment)
                curve_wanted = wanted
                # a hard "s" or a spitty transient: the band's level far over its own usual level, and further over
                # it than a band an octave away is over its own (a drum hit lifts them all); both read on the band's
                # level since it last changed (the quick level of a steady noise, a breath, wanders by a few dB)

                def rise(o):
                    return settled[o] - self.own[o] if 1 <= o < n and de.on[o] else 1.0e9

                onset = settled[b] - self.own[b]
                aside = min(rise(b - SC_HISS_REACH), rise(b + SC_HISS_REACH))
                hiss = (_knee(onset, SC_HISS_LO, SC_HISS_HI)
                        * _knee(onset - (aside if aside < 1.0e8 else onset), SC_HISS_ALONE_LO, SC_HISS_ALONE_HI)
                        * (1.0 - _knee(balance_db - settled[b], SC_HISS_GATE_LO, SC_HISS_GATE_HI)))
                wanted = max(wanted, hiss)
                if hiss > 0.0:
                    # where the band's own cut cannot take it (below the range what is added is a quarter turn ahead
                    # of the dry signal), the plain gain does: a hard "s" is broadband and over in a moment.  Weighed
                    # by the power each hissing band adds now
                    reach_cut = 1.0
                    for m in range(SC_POINTS):
                        a = de.last_added[b][m]
                        reach_cut = min(reach_cut, _deepest_cut(g * a.real, g * a.imag))
                    hp = hiss * self.ceiling[b] * self._lift[b]
                    hiss_most = max(hiss_most, guard * hiss)
                    hiss_power += hp
                    hiss_left += hp * (1.0 - _knee(reach_cut, SC_HISS_REACH_LO, SC_HISS_REACH_HI))
                if b < n - 1:
                    # both judge the band as it sounds now (what is left of a burst in a slower level is not a
                    # resonance)
                    here = min(middle[b], quick[b] + SC_SOUNDING_DB, self.own[b] + SC_USUAL_DB,
                               db(self.ceiling[b]) + SC_SETTLED_DB)
                    # a resonance: the band over the bands two places either side ...
                    below = max(b - SM_REACH, 0)
                    above = min(b + SM_REACH, n - 1)
                    envelope = 0.5 * (middle[below] + middle[above]) if de.on[above] else middle[below]
                    # ... and narrow: under a peak wider than a band or two (a region that stands out: the ceiling's
                    # business) those bands still stand well over the bands three places either side
                    far_below = max(b - SC_NARROW_REACH, 0)
                    far_above = min(b + SC_NARROW_REACH, n - 1)
                    if de.on[far_above]:
                        beyond = 0.5 * (middle[far_below] + middle[far_above])
                    elif de.on[above]:
                        beyond = 0.5 * (middle[far_below] + middle[above])
                    else:
                        beyond = middle[far_below]
                    spread = (envelope - beyond) / max(here - beyond, SC_NARROW_LEAST_DB)
                    # ... and a peak of its own, or half of one between two bands (a band beside a peak reads
                    # some of it)
                    next_to = max(own_db[b - 1], own_db[b + 1]) if de.on[b + 1] else own_db[b - 1]
                    wanted = max(wanted, _knee(here - envelope, SC_RING_LO, SC_RING_HI)
                                 * _knee(own_db[b] - next_to, SC_RING_PEAK_LO, SC_RING_PEAK_HI)
                                 * _knee(here - balance_db, SC_RING_GATE_LO, SC_RING_GATE_HI)
                                 * (1.0 - _knee(spread, SC_NARROW_LO, SC_NARROW_HI)))
                    # the presence zone standing out, over the line from the octave below (the body for the lowest
                    # bands) to the octave above: its ceiling is lower
                    up, down = b + 3, b - 3
                    if de.f0[b] <= SC_PRESENCE_TOP and up < n and de.on[up]:
                        low_db = middle[down] if down >= 0 else balance_db
                        low_hz = de.f0[down] if down >= 0 else SM_BODY_HZ
                        line = low_db + (middle[up] - low_db) * math.log(de.f0[b] / low_hz) / math.log(de.f0[up] / low_hz)
                        forward = (_knee(here - line, SC_PRESENCE_LO, SC_PRESENCE_HI)
                                   * _knee(here - balance_db, SC_PRESENCE_GATE_LO, SC_PRESENCE_GATE_HI))
                        if forward > 0.0:
                            curve_wanted = max(curve_wanted, withheld_for(db(level), SC_CEILING_DB + moment
                                                                          - SC_PRESENCE_DROP_DB * forward))
                            wanted = max(wanted, curve_wanted)
                # Smooth's voicing
                wanted = max(wanted, voicing[b])
                wanted *= guard
                over_curve = guard * curve_wanted
            w = self.withheld
            w[b] += (de.k_sc_att if wanted > w[b] else de.k_sc_rel) * (wanted - w[b])
            cv = self.curve
            cv[b] += (de.k_sc_att if over_curve > cv[b] else de.k_sc_rel) * (over_curve - cv[b])
            if cv[b] < 1.0e-7 and over_curve == 0.0:
                cv[b] = 0.0
            if w[b] < 1.0e-7 and wanted == 0.0:
                w[b] = 0.0
        hiss_wanted = hiss_most * hiss_left / hiss_power if hiss_power > 1.0e-30 else 0.0
        self.hiss_shared += ((de.k_sc_att if hiss_wanted > self.hiss_shared else de.k_hiss_shared_rel)
                             * (hiss_wanted - self.hiss_shared))
        if self.hiss_shared < 1.0e-7 and hiss_wanted == 0.0:
            self.hiss_shared = 0.0


class CrushDesign:
    """Everything about the crush that depends only on the sample rate: the band's 90-degree pair (at the sample
    rate: the square of the analytic signal has no ripple at twice the frequency, so nothing folds back) and the
    per-sample coefficients."""

    def __init__(self, sr):
        self.sr = sr = float(sr)
        lo = min(CRUSH_SPLIT_LO, 0.05 * sr)
        hi = min(CRUSH_SPLIT_HI, SH_TOP_RATIO * sr)
        t_lo = math.tan(math.pi * lo / sr)
        t_hi = math.tan(math.pi * hi / sr)
        centre = math.sqrt(t_lo * t_hi)
        pa, pb = phase_splitter_poles(CRUSH_SPLIT_N, t_hi / t_lo)
        # as the engine holds them: floats
        self.ap_a = [float(np.float32((centre * p - 1.0) / (centre * p + 1.0))) for p in pa]
        self.ap_b = [float(np.float32((centre * p - 1.0) / (centre * p + 1.0))) for p in pb]

        def per_sample(tau):
            return 1.0 - math.exp(-1.0 / (tau * sr))
        self.k_attack = per_sample(CRUSH_ATTACK)
        self.k_release = per_sample(CRUSH_RELEASE)
        self.k_gain = per_sample(CRUSH_GAIN_TAU)
        self.k_rise_loud = per_sample(CRUSH_RISE_LOUD)
        self.k_rise_quiet = per_sample(CRUSH_RISE_QUIET)
        self.k_fall = per_sample(CRUSH_FALL)
        self.k_steady = per_sample(CRUSH_STEADY)
        self.k_long = per_sample(CRUSH_LONG)
        self.k_smooth_release = per_sample(CRUSH_SMOOTH_RELEASE)
        self.makeup = 10.0 ** (CRUSH_MAKEUP_DB / 20.0)
        self.threshold = 10.0 ** (CRUSH_THRESHOLD_DB / 10.0)
        self.smooth_threshold = 10.0 ** (CRUSH_SMOOTH_THRESHOLD_DB / 10.0)
        self.knee_start = 10.0 ** (-0.05 * CRUSH_KNEE_DB)            # half the knee under the threshold, as a power
        self.quiet_span = 1.0 / (1.0 - CRUSH_QUIET)
        self.acquire_samples = int(round(CRUSH_ACQUIRE * sr))

    def for_range(self, low_hz, high_hz):
        """The quick level's averaging coefficient (each of its two poles) and the high-pass on what the crush takes
        away (tan (pi f / sr)), for a range.  The averaging: CRUSH_AVERAGE_BAND periods of the range's equivalent
        bandwidth for a pink spectrum, (ln (top / low))^2 / (1 / low - 1 / top)."""
        sr = self.sr
        top = max(min(high_hz, CRUSH_TOP_HZ, 0.45 * sr), MIN_RATIO * low_hz)
        ratio = math.log(top / low_hz)
        bandwidth = ratio * ratio / (1.0 / low_hz - 1.0 / top)
        time = min(max(CRUSH_AVERAGE_BAND / bandwidth, CRUSH_AVERAGE_MIN), CRUSH_AVERAGE_MAX)
        k_average = 1.0 - math.exp(-1.0 / (0.5 * time * sr))
        g_high_pass = float(np.float32(math.tan(math.pi * min(CRUSH_HIGH_PASS_RATIO * low_hz, 0.45 * sr) / sr)))
        return k_average, g_high_pass


# ----------------------------------------------------------------------------- the engine
class _Smooth2:
    """Two cascaded one-pole smoothers, run at the control rate; snaps when settled."""
    __slots__ = ('a', 'b', 'target', 'eps')

    def __init__(self, value, eps):
        self.a = self.b = self.target = float(value)
        self.eps = eps

    def snap(self, value):
        self.a = self.b = self.target = float(value)

    def moving(self):
        return self.b != self.target

    def tick(self, coef):
        if self.b == self.target and self.a == self.target:
            return self.b
        self.a += coef * (self.target - self.a)
        self.b += coef * (self.a - self.b)
        if abs(self.b - self.target) < self.eps and abs(self.a - self.target) < self.eps:
            self.a = self.b = self.target
        return self.b


class Engine:
    """Real-time algorithm.  process_block() may be called with any block size."""

    def __init__(self, sr, channels, dtype=np.float64):
        self.sr = float(sr)
        self.nch = int(channels)
        self.dtype = dtype
        self.K = max(1, int(round(self.sr / CTRL_HZ)))
        self.designer = SectionDesigner(self.sr)
        self.sm_coef = 1.0 - math.exp(-self.K / (SMOOTH_TAU * self.sr))
        # parameter smoothers (value domains: amount 0..1, log2 Hz, closure 0..1, mix 0..1, linear gain,
        # dry level 0 or 1)
        self.s_amt = _Smooth2(0.4, 1e-6)
        self.s_lo = _Smooth2(math.log2(6000.0), 1e-6)
        self.s_hi = _Smooth2(math.log2(20000.0), 1e-6)
        self.s_t = _Smooth2(0.0, 1e-6)            # closure amount, smoothed on its own
        self.s_mix = _Smooth2(1.0, 1e-6)
        self.s_out = _Smooth2(1.0, 1e-7)          # output gain, smoothed as a LINEAR gain
        self.s_dry = _Smooth2(1.0, 1e-6)          # level of the dry signal: 1, or 0 in Delta mode
        # Delta's range filters (see AUD_*): two high-pass, then two low-pass TPT sections per channel
        self.aud = [[0.0] * 8 for _ in range(self.nch)]
        self.aud_active = False
        self.aud_g_hp = self.aud_g_lp = self.aud_t = 0.0
        self.s_depth = _Smooth2(0.0, 1e-6)        # depth of the Smooth stage: 1 with Smooth on, else 0
        self.bypass_target = 0.0
        self.bypass_pos = 0.0
        self.bypass_step = 1.0 / max(1.0, BYPASS_MS * 0.001 * self.sr)
        # the bank (Smooth) and the sheen
        self.sm = SmoothDesign(self.sr)
        self.bank = BankControl(self.sm)
        self.sh = SheenDesign(self.sr)
        # the crush
        self.cr = CrushDesign(self.sr)
        self.reset()

    # -- parameters ---------------------------------------------------------
    def set_params(self, params, snap=False):
        lo, hi = constrain_range(params.get('lowHz', 6000.0), params.get('highHz', 20000.0))
        vals = (min(max(float(params.get('creme', 0.4)), 0.0), 1.0), math.log2(lo), math.log2(hi),
                closure(hi),
                min(max(float(params.get('mix', 1.0)), 0.0), 1.0), 10.0 ** (float(params.get('outputDb', 0.0)) / 20.0),
                0.0 if params.get('delta', False) else 1.0,
                1.0 if params.get('smooth', False) else 0.0)
        for s, v in zip((self.s_amt, self.s_lo, self.s_hi, self.s_t, self.s_mix, self.s_out, self.s_dry,
                         self.s_depth), vals):
            if snap:
                s.snap(v)
            else:
                s.target = v
        self.bypass_target = 1.0 if params.get('bypass', False) else 0.0
        if snap:
            self.bypass_pos = self.bypass_target
            self._load_coefs(first=True)

    def reset(self):
        n = self.nch
        self.ic1 = [[0.0] * n for _ in range(3)]
        self.ic2 = [[0.0] * n for _ in range(3)]
        self.count = 0                # samples until the next control tick
        self.aud = [[0.0] * 8 for _ in range(n)]
        self.aud_active = False
        self._crush_clear()
        self._bank_clear()
        self._sheen_clear()
        self._load_coefs(first=True)

    def _crush_clear(self):
        """The crush as it is before it has heard anything: no gain reduction, no levels."""
        n = self.nch
        self.cr_ap_a = [[0.0] * (2 * len(self.cr.ap_a)) for _ in range(n)]   # all-pass states: x[n-1], y[n-1] each
        self.cr_ap_b = [[0.0] * (2 * len(self.cr.ap_b)) for _ in range(n)]
        self.cr_hp = [[0.0, 0.0] for _ in range(n)]                          # the high-pass on what is taken away
        self.cr_average1 = self.cr_average = self.cr_quick = 0.0
        self.cr_steady1 = self.cr_steady = self.cr_recent = self.cr_long = 0.0
        self.cr_gain1 = self.cr_gain2 = 1.0
        self.cr_quick_smooth = 0.0              # Smooth's limiter: its quick level and its gain's two poles ...
        self.cr_smooth1 = self.cr_smooth2 = 1.0
        self.cr_smoothing = False               #   ... whether it runs in this control period ...
        self.cr_guard = self.cr_guard_tgt = self.cr_guard_inc = 0.0   # ... and Smooth's guard near silence, interpolated
        self.cr_sum = self.cr_heard_sum = 0.0
        self.cr_count = 0
        self.cr_in = self.cr_out = 0.0
        self.cr_listening = False
        self.cr_acquire = self.cr.acquire_samples
        self.cr_moving = 0
        self.cr_amount = -1.0
        self.cr_scale = 0.0
        self.cr_range = None            # the range the averaging and the high-pass were worked out for
        self.cr_k_average = 1.0
        self.cr_g_hp = 0.0

    def _sheen_clear(self):
        """The sheen's filters and envelope as they are before they have heard anything."""
        n = self.nch
        sh = self.sh
        self.sh_src = [[0.0] * 6 for _ in range(n)]                       # two high-pass sections, one low-pass
        self.sh_up = [[0.0] * (2 * SH_HB_N) for _ in range(n)]            # all-pass states: x[n-1], y[n-1] each
        self.sh_dn = [[0.0] * (2 * SH_HB_N) for _ in range(n)]
        self.sh_ha = [[0.0] * (2 * len(sh.hil_a)) for _ in range(n)]
        self.sh_hb = [[0.0] * (2 * len(sh.hil_b)) for _ in range(n)]
        self.sh_env = [0.0] * n                                           # squared envelope
        self.sh_ic1 = [[0.0] * n for _ in range(3)]                       # the sheen's own copy of the lift
        self.sh_ic2 = [[0.0] * n for _ in range(3)]

    def _bank_clear(self):
        """The bank and Smooth as they are before they have heard anything."""
        n = self.nch
        self.sm_ic1 = [[0.0] * n for _ in range(SM_BANDS)]
        self.sm_ic2 = [[0.0] * n for _ in range(SM_BANDS)]
        self.sm_acc = [[0.0] * SM_BANDS for _ in range(n)]     # sum of squares since the last tick
        self.sm_body1 = [0.0] * n
        self.sm_body2 = [0.0] * n
        self.sm_body_acc = [0.0] * n
        self.sm_w = [0.0] * SM_BANDS          # the weights on the bands' held outputs ...
        self.sm_w_inc = [0.0] * SM_BANDS
        self.sm_w_tgt = [0.0] * SM_BANDS
        self.sm_wl = [0.0] * SM_BANDS         # ... and on their low-pass outputs
        self.sm_wl_inc = [0.0] * SM_BANDS
        self.sm_wl_tgt = [0.0] * SM_BANDS
        self.sm_lift = None           # recomputed when the sections move
        self.sm_most = None
        self.bank.reset()
        self.sh_cur = self.sh_tgt = 1.0     # Smooth's plain gain, interpolated like the weights
        self.sh_inc = 0.0
        self.sk_st = [0.0] * n              # the skirt's low-pass, its weight (interpolated like the plain gain), and
        self.sk_cur = self.sk_tgt = 0.0     #   whether it runs (while Smooth is at all on)
        self.sk_inc = 0.0
        self.sk_running = False

    def _targets(self):
        g_db = lift_db_for(self.s_amt.b)
        lo = 2.0 ** self.s_lo.b
        hi = max(2.0 ** self.s_hi.b, MIN_RATIO * lo)
        secs = design_all(self.designer, g_db, lo, hi, self.s_t.b)
        flat = []
        for d in secs:
            flat += [d['g'], d['k'], d['alpha'], d['beta']]
        flat += [self.s_mix.b, self.s_out.b, self.s_dry.b, self.s_depth.b]
        flat += list(self.sh.corners(lo))        # [16], [17]: the sheen's source band follows the low edge
        flat += [float(np.float32(sheen_amount_for(self.s_amt.b)))]   # [18]: the sheen's scale (sheen_amount_for)
        flat += [float(np.float32(crush_depth_for(self.s_amt.b)))]    # [19]: how much of its reduction the crush takes
        return flat

    def _load_coefs(self, first=False):
        tgt = self._targets()
        self.sm_lift = None
        if first:
            self.cur = list(tgt)
            self.inc = [0.0] * len(tgt)
            self.ramping = False
            self.cr_pink_known = False
        else:
            self.inc = [(t - c) / self.K for t, c in zip(tgt, self.cur)]
            self.tgt = tgt
            self.ramping = True

    def _crush_control(self):
        """Once per control period: the averaging and the high-pass for the range, the band's scale for the coming
        period, and what the crush leaves of the power added lately (for Smooth)."""
        lo = 2.0 ** self.s_lo.b
        hi = max(2.0 ** self.s_hi.b, MIN_RATIO * lo)
        key = (self.s_lo.b, self.s_hi.b)
        if self.cr_range != key:        # the range moves: the band itself changes (see _crush_sample)
            self.cr_k_average, self.cr_g_hp = self.cr.for_range(lo, hi)
            self.cr_range = key
            self.cr_moving = self.cr.acquire_samples
        if self.s_amt.b != self.cr_amount:
            if not self.cr_listening:   # the knob comes up from 0: a start (a move of the knob alone changes nothing
                self.cr_acquire = self.cr.acquire_samples   # the crush hears)
            self.cr_amount = self.s_amt.b
        if self.cr_count > 0:
            self.cr_in += self.sm.k_ceiling * (self.cr_sum / self.cr_count - self.cr_in)
            self.cr_out += self.sm.k_ceiling * (self.cr_heard_sum / self.cr_count - self.cr_out)
        for name in ('cr_average1', 'cr_average', 'cr_quick', 'cr_quick_smooth', 'cr_steady1', 'cr_steady', 'cr_recent', 'cr_long',
                     'cr_in', 'cr_out'):
            if getattr(self, name) < 1.0e-30:
                setattr(self, name, 0.0)
        self.cr_sum = self.cr_heard_sum = 0.0
        self.cr_count = 0
        # the band in its own units: what is added over what a pink balance of unit level adds through the lift as it
        # stands at the end of the coming period (worked out again only while the sections move); with the knob at 0
        # there is no band to hear, and the levels wait as they are
        if self.ramping or not self.cr_pink_known:
            self.cr_pink = self.sm.pink_added(self.tgt[:12] if self.ramping else self.cur[:12])
            self.cr_pink_known = not self.ramping
        span = math.expm1((math.log(10.0) / 20.0) * lift_db_for(self.s_amt.b))
        self.cr_listening = span >= CRUSH_SPAN_LEAST and self.cr_pink > CRUSH_PINK_LEAST
        self.cr_scale = 1.0 / self.cr_pink if self.cr_listening else 0.0

    def _crush_power_gain(self):
        """What the crush leaves of the power added lately."""
        return self.cr_out / self.cr_in if self.cr_in > 1.0e-30 else self.cr.makeup * self.cr.makeup

    def _control_tick(self):
        # 1) parameter smoothing and (only if something moved) redesign
        was_ramping = self.ramping
        if was_ramping:                     # land exactly on the previous targets
            self.cur = list(self.tgt)
            self.inc = [0.0] * len(self.cur)
            self.ramping = False
            self.sm_lift = None
        smoothers = (self.s_amt, self.s_lo, self.s_hi, self.s_t, self.s_mix, self.s_out, self.s_dry, self.s_depth)
        lift_coefs = list(self.cur[:12])    # the sections as they were at the end of the last period
        skirt_g = float(np.float32(self.cur[16]))   # ... and the skirt's corner (the sheen's high-pass corner) then
        if any(s.moving() or s.a != s.target for s in smoothers):
            for s in smoothers:
                s.tick(self.sm_coef)
            self._load_coefs()
        # 2) the crush; Smooth's limiter runs in the coming period while Smooth is (at all) on or on its way
        self._crush_control()
        self.cr_smoothing = self.cur[15] > 0.0 or (self.ramping and self.tgt[15] > 0.0)
        # 3) Delta's range filters: awake while the dry level is not exactly 1, or is on its way down
        if self.cur[14] == 1.0 and not (self.ramping and self.tgt[14] != 1.0):
            if self.aud_active:
                self.aud = [[0.0] * 8 for _ in range(self.nch)]
                self.aud_active = False
        else:
            lo = 2.0 ** self.s_lo.b
            hi = max(2.0 ** self.s_hi.b, MIN_RATIO * lo)
            top = AUD_TOP_RATIO * self.sr
            self.aud_active = True
            self.aud_g_hp = float(np.float32(math.tan(math.pi * min(AUD_LOW_RATIO * lo, top) / self.sr)))
            self.aud_g_lp = float(np.float32(math.tan(math.pi * min(AUD_HIGH_RATIO * hi, top) / self.sr)))
            self.aud_t = float(np.float32(self.s_t.b))
        # 4) the bank: band powers in, weights and Smooth's plain gain for the coming period out.  The weights are
        #    those of  shared * (air + sum_k (w_k * held_k(air) + wl_k * lowpass_k(air)))
        if self.sm_lift is None:
            self.sm_lift, self.sm_most = self.sm.lift(lift_coefs, skirt_g)
        scale = 1.0 / (self.nch * self.K)
        power = [scale * sum(self.sm_acc[ch][i] for ch in range(self.nch)) for i in range(SM_BANDS)]
        body = scale * sum(self.sm_body_acc)
        for ch in range(self.nch):
            self.sm_acc[ch] = [0.0] * SM_BANDS
            self.sm_body_acc[ch] = 0.0
        drive = self.s_mix.b * math.sqrt(self._crush_power_gain())
        held, low = self.bank.tick(power, body, self.sm_lift, self.sm_most, self.s_depth.b, drive=drive,
                                   smooth_wanted=self.s_depth.target > 0.0, amount=self.s_amt.b, low_hz=2.0 ** self.s_lo.b)
        self.cr_guard_tgt = float(np.float32(self.bank.smooth_guard))      # Smooth's limiter idles near silence too
        self.cr_guard_inc = (self.cr_guard_tgt - self.cr_guard) / self.K
        self.sm_w_tgt = [float(np.float32(v)) for v in held]
        self.sm_wl_tgt = [float(np.float32(v)) for v in low]
        self.sm_w_inc = [(t - w) / self.K for t, w in zip(self.sm_w_tgt, self.sm_w)]
        self.sm_wl_inc = [(t - w) / self.K for t, w in zip(self.sm_wl_tgt, self.sm_wl)]
        self.sh_tgt = float(np.float32(self.bank.shared))
        self.sh_inc = (self.sh_tgt - self.sh_cur) / self.K
        # the skirt: its low-pass runs while Smooth is (at all) on, and takes its cut of what the bank lets through
        self.sk_tgt = float(np.float32(self.bank.skirt_cut))
        self.sk_inc = (self.sk_tgt - self.sk_cur) / self.K
        self.sk_running = self.s_depth.b > 0.0 or self.sk_cur != 0.0 or self.sk_tgt != 0.0
        if not self.sk_running:
            self.sk_st = [0.0] * self.nch

    # -- audio --------------------------------------------------------------
    def _sheen_sample(self, ch, xi, g_hp, g_lp, r32):
        """One sample of the sheen generator for one channel, before its scale."""
        sh = self.sh
        st = self.sh_src[ch]
        v = xi
        for q in range(2):                              # 4th-order Butterworth high-pass
            a1c = 1.0 / (1.0 + g_hp * (g_hp + AUD_K[q]))
            v3 = v - st[2 * q + 1]
            v1 = r32(a1c * st[2 * q] + g_hp * a1c * v3)
            v2 = r32(st[2 * q + 1] + g_hp * v1)
            st[2 * q] = r32(2.0 * v1 - st[2 * q])
            st[2 * q + 1] = r32(2.0 * v2 - st[2 * q + 1])
            v = r32(v - AUD_K[q] * v1 - v2)
        k = math.sqrt(2.0)                              # 2nd-order Butterworth low-pass
        a1c = 1.0 / (1.0 + g_lp * (g_lp + k))
        v3 = v - st[5]
        v1 = r32(a1c * st[4] + g_lp * a1c * v3)
        v2 = r32(st[5] + g_lp * v1)
        st[4] = r32(2.0 * v1 - st[4])
        st[5] = r32(2.0 * v2 - st[5])
        u = v2

        def chain(coefs, state, value):
            for j, c in enumerate(coefs):
                out = r32(c * (value - state[2 * j + 1]) + state[2 * j])
                state[2 * j] = value
                state[2 * j + 1] = out
                value = out
            return value

        def shape(value):
            ra = chain(sh.hil_a, self.sh_ha[ch], value)
            rb = chain(sh.hil_b, self.sh_hb[ch], value)
            p = ra * ra + rb * rb
            e = max(p, sh.env_keep * self.sh_env[ch])
            self.sh_env[ch] = e
            return r32((ra * ra - rb * rb) / math.sqrt(e + SH_FLOOR * SH_FLOOR))

        if sh.os == 2:
            n0 = len(sh.hb0)
            up, dn = self.sh_up[ch], self.sh_dn[ch]
            early = shape(chain(sh.hb0, up, u))                       # the two samples at the doubled rate
            seg = up[2 * n0:]                                         # (the second path's states)
            late = shape(chain(sh.hb1, seg, u))
            up[2 * n0:] = seg
            seg = dn[2 * n0:]
            y = 0.5 * (chain(sh.hb0, dn, late) + chain(sh.hb1, seg, early))
            dn[2 * n0:] = seg
        else:
            y = shape(u)
        return y

    def _crush_sample(self, bands, r32, depth=1.0, smooth_depth=0.0):
        """One sample of the crush's gain (the makeup included) from every channel's band: the square of its
        analytic signal, the mean over the channels, in the band's units; then the levels and the law.  depth: how
        much of its reduction it takes (crush_depth_for); smooth_depth: Smooth's, for its limiter."""
        cr = self.cr
        if not self.cr_listening:
            return r32(cr.makeup)

        def chain(coefs, state, value):
            for j, c in enumerate(coefs):
                out = r32(c * (value - state[2 * j + 1]) + state[2 * j])
                state[2 * j] = value
                state[2 * j + 1] = out
                value = out
            return value

        total = 0.0
        for ch in range(self.nch):
            a = chain(cr.ap_a, self.cr_ap_a[ch], bands[ch])
            b = chain(cr.ap_b, self.cr_ap_b[ch], bands[ch])
            total = r32(total + r32(r32(a * a) + r32(b * b)))
        p = total * (self.cr_scale / self.nch)
        # the quick level: averaged, then held (quickly up, slowly down)
        self.cr_average1 += self.cr_k_average * (p - self.cr_average1)
        self.cr_average += self.cr_k_average * (self.cr_average1 - self.cr_average)
        avg = self.cr_average
        self.cr_quick += (cr.k_attack if avg > self.cr_quick else cr.k_release) * (avg - self.cr_quick)
        # the steady level, its long-term level, and the recent level that follows it
        self.cr_steady1 += cr.k_steady * (p - self.cr_steady1)
        self.cr_steady += cr.k_steady * (self.cr_steady1 - self.cr_steady)
        steady = self.cr_steady
        self.cr_long += cr.k_long * (steady - self.cr_long)
        if self.cr_acquire > 0:             # a start: what the crush heard so far is not this band
            self.cr_acquire -= 1
            self.cr_recent = max(self.cr_recent, avg)
        moving = self.cr_moving > 0         # the range moves: up quickly, as for a quiet band
        if moving:
            self.cr_moving -= 1
        if steady > self.cr_recent:
            t = 0.0 if moving else min(max((steady / (self.cr_long + CRUSH_FLOOR) - CRUSH_QUIET) * cr.quiet_span, 0.0), 1.0)
            self.cr_recent += (cr.k_rise_quiet + t * t * (3.0 - 2.0 * t) * (cr.k_rise_loud - cr.k_rise_quiet)) * (steady - self.cr_recent)
        else:
            self.cr_recent += cr.k_fall * (steady - self.cr_recent)
        # the reduction: a limiter over the threshold, through the soft knee, of which the knob's depth is taken
        half = 0.5 * CRUSH_KNEE_DB

        def limited(over):
            return min((over + half) ** 2 / (2.0 * CRUSH_KNEE_DB) if over < half else over, CRUSH_MOST_DB)

        ratio = self.cr_quick / ((self.cr_recent + CRUSH_FLOOR) * cr.threshold)
        reduction = 0.0
        gain = 1.0
        if ratio > cr.knee_start:
            reduction = r32(depth) * limited(DB_PER_NEPER * math.log(ratio))
            gain = 10.0 ** (-0.05 * reduction)
        self.cr_gain1 += cr.k_gain * (gain - self.cr_gain1)
        self.cr_gain2 += cr.k_gain * (self.cr_gain1 - self.cr_gain2)
        heard = cr.makeup * self.cr_gain2
        if self.cr_smoothing:
            # Smooth's limiter: its own quick level, which lets go faster, limited from a lower threshold, never less
            # than the crush itself takes; blended in with Smooth's depth (and guard), never more than the crush gives
            self.cr_quick_smooth += (cr.k_attack if avg > self.cr_quick_smooth else cr.k_smooth_release) * (avg - self.cr_quick_smooth)
            ratio_smooth = self.cr_quick_smooth / ((self.cr_recent + CRUSH_FLOOR) * cr.smooth_threshold)
            most = reduction
            if ratio_smooth > cr.knee_start:
                most = max(most, CRUSH_SMOOTH_RATIO * limited(DB_PER_NEPER * math.log(ratio_smooth)))
            smooth_gain = 10.0 ** (-0.05 * most) if most > reduction else gain
            self.cr_smooth1 += cr.k_gain * (smooth_gain - self.cr_smooth1)
            self.cr_smooth2 += cr.k_gain * (self.cr_smooth1 - self.cr_smooth2)
            self.cr_guard = r32(self.cr_guard + self.cr_guard_inc)
            share = r32(smooth_depth) * self.cr_guard
            heard = cr.makeup * (self.cr_gain2 + share * (min(self.cr_smooth2, self.cr_gain2) - self.cr_gain2))
        else:                               # it waits on the crush's own levels and gain, so that it starts from them
            self.cr_quick_smooth = self.cr_quick
            self.cr_smooth1 = self.cr_gain1
            self.cr_smooth2 = self.cr_gain2
        self.cr_sum += p
        self.cr_heard_sum += p * heard * heard
        self.cr_count += 1
        return r32(heard)

    def process_block(self, x):
        x = np.asarray(x)
        nch, n = x.shape
        assert nch == self.nch
        ft = self.dtype
        xin = [list(map(float, x[c])) for c in range(nch)]
        out = [[0.0] * n for _ in range(nch)]
        K = self.K
        ic1, ic2 = self.ic1, self.ic2
        f32 = (ft == np.float32)
        r32 = (lambda z: float(np.float32(z))) if f32 else (lambda z: z)
        sheen_gain = r32(SH_GAIN)
        sm = self.sm
        for i in range(n):
            if self.count == 0:
                self.sm_w = list(self.sm_w_tgt)     # land exactly on the values the last ramps were heading for
                self.sm_wl = list(self.sm_wl_tgt)
                self.sh_cur = self.sh_tgt
                self.cr_guard = self.cr_guard_tgt
                self.sk_cur = self.sk_tgt
                self._control_tick()
                self.count = K
            self.count -= 1
            cur = self.cur
            if self.ramping:
                for j in range(len(cur)):
                    cur[j] += self.inc[j]
            mix = cur[12]
            og = cur[13]
            dry = cur[14]
            sw = self.sm_w
            swl = self.sm_wl
            for b in range(SM_BANDS):
                sw[b] += self.sm_w_inc[b]
                swl[b] += self.sm_wl_inc[b]
            self.sh_cur += self.sh_inc
            self.sk_cur += self.sk_inc
            sk_g = r32(self.sm.skirt_g) if self.sk_running else 0.0
            sk_a = r32(sk_g / r32(1.0 + sk_g))
            # bypass crossfade position (raised cosine)
            if self.bypass_pos != self.bypass_target:
                d = self.bypass_step if self.bypass_target > self.bypass_pos else -self.bypass_step
                self.bypass_pos = min(max(self.bypass_pos + d, 0.0), 1.0)
            bp = self.bypass_pos
            bm = 0.0 if bp <= 0.0 else (1.0 if bp >= 1.0 else 0.5 - 0.5 * math.cos(math.pi * bp))
            sheen_scale = r32(sheen_gain * cur[18])
            bands = [0.0] * nch
            added = [0.0] * nch
            for ch in range(nch):
                xi = xin[ch][i]
                # the band: what the lift adds to the input
                s = xi
                air = 0.0
                for q in range(3):
                    g = cur[4 * q]; k = cur[4 * q + 1]; al = cur[4 * q + 2]; be = cur[4 * q + 3]
                    a1c = 1.0 / (1.0 + g * (g + k))
                    a2c = g * a1c
                    v3 = s - ic2[q][ch]
                    v1 = r32(a1c * ic1[q][ch] + a2c * v3)
                    v2 = r32(ic2[q][ch] + g * v1)
                    ic1[q][ch] = r32(2.0 * v1 - ic1[q][ch])
                    ic2[q][ch] = r32(2.0 * v2 - ic2[q][ch])
                    dlt = r32(al * (s - k * v1 - v2) + be * v1)
                    air = r32(air + dlt)
                    s = r32(s + dlt)
                bands[ch] = air
                # the sheen, scaled by the amount, through its own copy of the lift (the lift is linear: this is
                # S(x + q) - (x + q) in two parts)
                sq = r32(sheen_scale * self._sheen_sample(ch, xi, cur[16], cur[17], r32))
                sic1, sic2 = self.sh_ic1, self.sh_ic2
                for q in range(3):
                    g = cur[4 * q]; k = cur[4 * q + 1]; al = cur[4 * q + 2]; be = cur[4 * q + 3]
                    a1c = 1.0 / (1.0 + g * (g + k))
                    a2c = g * a1c
                    v3 = sq - sic2[q][ch]
                    v1 = r32(a1c * sic1[q][ch] + a2c * v3)
                    v2 = r32(sic2[q][ch] + g * v1)
                    sic1[q][ch] = r32(2.0 * v1 - sic1[q][ch])
                    sic2[q][ch] = r32(2.0 * v2 - sic2[q][ch])
                    dlt = r32(al * (sq - k * v1 - v2) + be * v1)
                    air = r32(air + dlt)
                    sq = r32(sq + dlt)
                # the bank on everything added: band powers for the detector, and the weighted bands put back
                held = 0.0
                acc = self.sm_acc[ch]
                for b in range(SM_BANDS):
                    band = sm.band[b]
                    if band is None:
                        continue
                    g = band.g
                    a1c = 1.0 / (1.0 + g * (g + band.k))
                    v3 = air - self.sm_ic2[b][ch]
                    v1 = r32(a1c * self.sm_ic1[b][ch] + g * a1c * v3)
                    v2 = r32(self.sm_ic2[b][ch] + g * v1)
                    self.sm_ic1[b][ch] = r32(2.0 * v1 - self.sm_ic1[b][ch])
                    self.sm_ic2[b][ch] = r32(2.0 * v2 - self.sm_ic2[b][ch])
                    heard_band = r32(band.heard[0] * v1 + band.heard[1] * v3)
                    acc[b] += heard_band * heard_band
                    held += r32(sw[b] * r32(band.k * v1) + swl[b] * v2)
                # the body filter on the input
                body = sm.body
                g = body.g
                a1c = 1.0 / (1.0 + g * (g + body.k))
                v3 = xi - self.sm_body2[ch]
                v1 = r32(a1c * self.sm_body1[ch] + g * a1c * v3)
                v2 = r32(self.sm_body2[ch] + g * v1)
                self.sm_body1[ch] = r32(2.0 * v1 - self.sm_body1[ch])
                self.sm_body2[ch] = r32(2.0 * v2 - self.sm_body2[ch])
                heard_band = body.heard[0] * v1 + body.heard[1] * v3
                self.sm_body_acc[ch] += heard_band * heard_band
                added[ch] = r32(r32(self.sh_cur) * r32(air + held))   # with Smooth's plain gain
                if self.sk_running:
                    # the skirt: its cut of the one-pole low-pass of what the bank lets through
                    st = self.sk_st[ch]
                    v = r32(r32(added[ch] - st) * sk_a)
                    low = r32(v + st)
                    self.sk_st[ch] = r32(low + v)
                    added[ch] = r32(added[ch] - r32(r32(self.sk_cur) * low))
            # the crush's gain for this sample, from the bands of all the channels
            c = self._crush_sample(bands, r32, cur[19], cur[15])
            g_hp = self.cr_g_hp
            hp1 = 1.0 / (1.0 + g_hp * (g_hp + AUD_K2))
            for ch in range(nch):
                xi = xin[ch][i]
                # the crush on everything added: what it takes away is high-passed under the range first
                a = added[ch]
                st = self.cr_hp[ch]
                v3 = a - st[1]
                v1 = r32(hp1 * st[0] + g_hp * hp1 * v3)
                v2 = r32(st[1] + g_hp * v1)
                st[0] = r32(2.0 * v1 - st[0])
                st[1] = r32(2.0 * v2 - st[1])
                air = r32(a - (1.0 - c) * r32(a - AUD_K2 * v1 - v2))
                air_out = air
                if self.aud_active:
                    # Delta: as the dry signal fades out, what is added is heard more and more
                    # through the range filters; in full Delta, only through them
                    st = self.aud[ch]
                    v = air
                    for q in range(2):                      # 4th-order Butterworth high-pass
                        g = self.aud_g_hp
                        a1c = 1.0 / (1.0 + g * (g + AUD_K[q]))
                        v3 = v - st[2 * q + 1]
                        v1 = r32(a1c * st[2 * q] + g * a1c * v3)
                        v2 = r32(st[2 * q + 1] + g * v1)
                        st[2 * q] = r32(2.0 * v1 - st[2 * q])
                        st[2 * q + 1] = r32(2.0 * v2 - st[2 * q + 1])
                        v = r32(v - AUD_K[q] * v1 - v2)
                    high_passed = v
                    for q in range(2):                      # 4th-order Butterworth low-pass
                        g = self.aud_g_lp
                        a1c = 1.0 / (1.0 + g * (g + AUD_K[q]))
                        v3 = v - st[4 + 2 * q + 1]
                        v1 = r32(a1c * st[4 + 2 * q] + g * a1c * v3)
                        v2 = r32(st[4 + 2 * q + 1] + g * v1)
                        st[4 + 2 * q] = r32(2.0 * v1 - st[4 + 2 * q])
                        st[4 + 2 * q + 1] = r32(2.0 * v2 - st[4 + 2 * q + 1])
                        v = v2
                    in_range = r32(high_passed + self.aud_t * (v - high_passed))
                    air_out = r32(air + (1.0 - dry) * (in_range - air))
                y = r32((dry * xi + mix * air_out) * og)
                if bm >= 1.0:
                    y = xi                      # fully bypassed: bit-exact dry
                elif bm > 0.0:
                    y = r32(y + bm * (xi - y))
                out[ch][i] = y
        return np.array(out, dtype=np.float64)


def process(x, sr, params):
    """Whole chain, through the Engine.  x: (channels, samples).  Latency: 0 samples at every sample rate."""
    x = np.asarray(x, dtype=np.float64)
    mono = (x.ndim == 1)
    if mono:
        x = x[None, :]
    eng = Engine(sr, x.shape[0])
    eng.set_params(params, snap=True)
    y = eng.process_block(x)
    return y[0] if mono else y


LATENCY_SAMPLES = 0     # at every sample rate


if __name__ == "__main__":
    sr = 48000
    f = np.array([1000, 3000, 6000, 10000, 16000, 20000.0])
    des = SectionDesigner(sr)
    for cr in (0.25, 0.5, 0.75, 1.0):
        h = 20 * np.log10(np.abs(digital_response(des, cr, 6000, 20000, f)))
        print("creme %.2f :" % cr, " ".join("%7.2f" % v for v in h))
