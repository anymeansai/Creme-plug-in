#!/usr/bin/env python3
"""
Creme -- "mastering-grade transparency" DSP prototype  (design: transparent)
============================================================================

Self-contained reference implementation (numpy + scipy only).

    y = process(x, sr, params)

    x       float array, shape (channels, samples)   (a 1-D array is treated as mono)
    sr      sample rate in Hz (44.1 k .. 192 k)
    params  dict:  creme (0..1), lowHz, highHz, mix (0..1), outputDb
            optional: bypass (bool), delta (bool: output only what is added, without the dry signal),
                      smooth (bool: hold the lift back where the sound is already harsh)

LATENCY: 0 samples at every sample rate (LATENCY_SAMPLES).  The dry path needs no delay.

The chain (zero latency, minimum phase, everything in parallel with the dry signal):

    air   = S3(S2(S1(x))) - x          three analog-matched ("decramped") TPT-SVF sections,
                                        each computed in delta form (y = x + alpha*hp + beta*bp),
                                        so `air` is exactly 0 at Creme = 0 and never formed by
                                        subtracting two nearly equal signals
    c     = leveller(air)               slow, channel-linked, feed-forward soft 2:1 "air leveller"
                                        acting on the ADDED signal only (c = 1 below its knee,
                                        0.5 <= c <= 1 always)
    air_s = air - depth * sum_k w_k * BP_k(air)
                                        "Smooth": a bank of band-passes on the added signal; each
                                        band's share is withheld by w_k (0..1) where the input is
                                        harsh at that moment (see SMOOTH below).  depth = 1 with
                                        Smooth on, 0 with it off (smoothed like mix); at depth = 0
                                        the bank is not run and air_s is air, bit for bit
    y     = (dry * x + mix * c * air_s) * outGain
                                        dry = 1 normally, 0 in Delta mode (only the added signal is
                                        heard); smoothed like mix and outGain, so Delta switches
                                        without a click.  With dry = 1 this is (x + mix*c*air)*outGain
    out   = raised-cosine bypass crossfade (15 ms) between y and x (bypass wins over Delta)

S1            : 2nd-order Butterworth high shelf, gain G*(1-t) dB, midpoint at lowHz
S2 * S3       : 4th-order Butterworth band shelf, gain G*t dB, midpoints at lowHz and highHz
G  = 11 dB * creme                      (dB-linear amount law)
t  = smoothstep(log(20k/highHz) / log(20k/18k))      0 = open top (>= 20 k), 1 = closed (<= 18 k)

Every section is designed so that its magnitude equals the ANALOG prototype up to
0.9 * Nyquist at any sample rate: numerator AND denominator are found by a small weighted
linear least-squares fit in the cos(w) domain (16 frequencies, 4 unknowns), regularised
towards the impulse-invariant pole positions, then factored in closed form straight into
trapezoidal state-variable (TPT-SVF) coefficients.  The SVF stays well behaved when its
coefficients are modulated; all coefficients are interpolated per sample between control ticks.

SMOOTH.  A bank of twelve band-passes on the added signal, a third of an octave apart and about
half an octave wide (Q = 3): ten from 2 kHz to 16 kHz that can withhold, and a "listener" at each
end (1.6 kHz and 19.8 kHz) that is only ever a neighbour.  A band centred above 0.45 x the sample
rate is switched off.  Each band is ONE TPT-SVF with two outputs (see BandPass):

    held    k * bandpass: unity gain and zero phase on the band's centre at every sample rate,
            so 1 - w * held is the classic minimum-phase cut, exact on the centre
    heard   beta * bandpass + alpha * highpass, fitted so that its magnitude follows the analog
            band-pass: what the detector listens to

Once per control tick (SmoothControl.tick):

    level_k       = mean square of heard_k over the tick and over the channels (so the stage is
                    channel-linked), divided by what the lift as it stands does to a pink
                    spectrum in that band (SmoothDesign.lift): a band level of the INPUT, the
                    same number for a pink input whatever the amount and the range; smoothed
                    (one pole, 20 ms).  The body is the same for a wide band-pass around 800 Hz
                    on x; it follows its level up at once and falls slowly (1.5 s).
    prominence_k  = level_k over the mean (in dB) of the levels two bands below and two above:
                    a piercing peak or resonance, whatever the spectral tilt
    brightness_k  = level_k over the body, 0 dB for a pink spectrum: the whole top already loud
    wanted_k      = most_k * (1 - (1 - knee(prominence_k, 1.2, 3.3 dB))
                                 * (1 - 0.75 * knee(brightness_k, 2, 12 dB)))
                    most_k is 0.95, less where the added signal is out of phase with the dry one
                    (around the edges of the range): there a deep cut in what is added would push
                    the output below the dry signal next to the band
    depth_k       = wanted_k, smoothed: up in 5 ms, down in 40 ms
    w_k           = depth_k^2 / sum_j overlap_kj depth_j     neighbouring bands overlap; this keeps
                    what is withheld on each centre at depth_k for one band alone, for equal
                    neighbours and for all bands alike

Every level has a small floor added before it is compared with another (SM_FLOOR), so silence
and what is next to it read 0 dB on both counts and nothing is withheld.  Both measures are
ratios: scaling the input changes nothing.  w_k is interpolated per sample between ticks, and

    air_s = air - depth * sum_k w_k * held_k(air)

The leveller listens to air, not to air_s (SM_LEVELLER_HEARS_SMOOTHED = False).  Measured on pink
noise with a harsh band at 4.5 kHz, -40 to 0 dBFS: listening to air, the leveller's gain is the
same with Smooth on and off at every level and what Smooth withholds does not change with the
level (0.01 dB); listening to air_s, the leveller hands back up to 2.1 dB of what Smooth had just
withheld, to every band alike (the lift an octave and more from the harsh band rises by up to
1.8 dB), and what is withheld changes by 2 dB with the level.

Two code paths produce the same result:
  * Engine.process_block()  -- the real-time algorithm, sample by sample, with parameter
                               smoothing and per-sample coefficient interpolation
  * process()               -- uses the Engine for anything time-varying (or engine_path=True),
                               and an equivalent vectorised path (scipy lfilter) when all
                               parameters are static (agreement ~1e-13, see measure.py), Smooth
                               included when it is on from the start: its detector runs tick by
                               tick on vectorised band signals (_smooth_static)

creme_kernel.cpp next to this file is the same algorithm in C++17 / float32 (no JUCE), used for
the CPU figures and cross-checked against this prototype in measure.py (T14).

CREAM (density and sheen).  With the module-level switch CREAM = True (and CREAM_AMOUNT > 0) two
things are added to the chain above; with CREAM = False every function here does what it did before,
bit for bit (with one correction that is not part of the stage: below about 35.6 kHz the leveller's weighting
filter is matched at 0.45 x the sample rate instead of at 16 kHz, as the plug-in's engine has always done, so
the reference before the stage differs from this one at 8 - 32 kHz sample rates only).  Both act on the ADDED signal only, need no new control, and are exactly nothing at
Creme = 0.  The chain becomes (src/dsp/CremeEngine.cpp is the same chain in the plug-in; its notes give
every constant and why):

    air0  = S3(S2(S1(x))) - x           the lift of the input, as before; the leveller hears this (exactly as before)
    c     = leveller(air0)              as before
    q     = SH_GAIN * creme * sheen(x) / c
                                        second harmonics of the octave below the range (see SHEEN), scaled by the
                                        amount and divided by the leveller's gain (so the leveller does not move it)
    air   = air0 + (S3(S2(S1(q))) - q)  the sheen through its own copy of the lift: the lift's curve, range and
                                        amount, and 0 at Creme = 0 (the lift is linear: this is S(x+q) - (x+q))
    air_c = common * (air + sum_k w_k * BP_k(air))
                                        the bank is always on.  common and w_k carry the DENSITY and, with Smooth
                                        on, what Smooth withholds (Smooth acts on the sheen too)
    y     = (dry * x + mix * c * air_c) * outGain          and bypass, Delta, as before

SHEEN (SheenDesign, sheen_static, Engine._sheen_sample).  The input goes through a band-pass (4th-order
Butterworth high-pass at 0.45 x the low edge, 2nd-order low-pass at the low edge or 10 kHz), then, below
80 kHz sample rate, to twice the rate (elliptic half-band all-pass pair); two all-pass chains turn it into
a pair (a, b) 90 degrees apart (300 Hz .. 20 kHz), i.e. the analytic signal z = a + jb; then

    e2[n] = max(a^2 + b^2, keep * e2[n-1])      squared envelope: up at once, down in 100 ms
    y     = (a^2 - b^2) / sqrt(e2 + floor^2)    = |z| cos(2 arg z) * |z| / envelope

back to the sample rate (the same half-band pair).  Squaring the analytic signal gives sum frequencies only:
a sine becomes its second harmonic and nothing else (no third, no DC), two tones give 2 f1, f1 + f2 and 2 f2
and no difference tone; dividing by the envelope makes the ratio the same at any level; the doubled rate keeps
every product below the generator's Nyquist, so nothing aliases.

DENSITY (CreamControl).  Once per control tick, from the bank's band powers (Smooth's detectors, always
running now) and the body filter, all levels referred to the input and in dB:

    L_k     the band's level: the largest of its quick level (two poles, 18 / f_k s), its 20 ms level and the
            50 ms levels of the bands around it less 2 dB per band of distance (spill)
    Q_k     the quick level alone;  O_k its own usual level: a one-second average of Q_k in dB (faster once Q_k
            has stayed 8 dB over it for 150 ms; follows Q_k up at once for 30 ms after silence or after the band
            was outside the lift);  M_k its 20 ms level;  T_k its programme level (M_k, up at once, down in 1.5 s)
    P, N    the body: the programme (up at once, down in 1.5 s) and what sounds now (20 ms)
    loud    = knee(Q_k - O_k, 8, 14) * (1 - knee(P - Q_k, 15, 25))      a peak against the band's own level
    down    = max(6/11 knee(L_k - P, 1, 9), 4.5/11 loud)                 steadily bright, or a loud peak
    dark    = knee(N - L_k, 0, 10) * (1 - loud)
    exposed = knee(L_k - N, 6, 12) * knee(P - L_k, 6, 16) * knee((P - N) - (T_k - M_k), 3, 9) * (1 - loud) * recent
    up      = max(dark, exposed) * (1 - knee(P - Q_k, 30, 42))           (noise guard)
    conf    = 1 - knee(T_k - P, 8, 18)                                   little body: stand down to nominal
    wanted  = 1 + conf * (3/11 up - down)       m_k follows it: down in 1 ms; up in 60 ms, after an 8 ms hold
    gain_k  = (10^(G m_k / 20) - 1) / (10^(G / 20) - 1),  G = 11 dB * creme
    common  = sum_k S_k gain_k / sum_k S_k      S_k: the power added in band k lately (300 ms)
    e_k     = gain_k / common * kept_k / shared - 1
                                        above 0: at most 0.4, times (most_k / 0.95)^2;  below: >= -most_k
    w_k     = e_k |e_k| / sum_j overlap_kj |e_j|
                                        with Smooth off kept_k = shared = 1: the density alone, to the bit

"recent" is 1 until the body has been away (N more than 6 dB under P) for 1 s and 0 after 2 s.  A pink
input reads 0 dB on every comparison: m = 1, nothing changes.  Every measure is a ratio (the floor SM_FLOOR
aside), so the level does not matter.  A design review added O_k, loud, T_k / conf, the 300 ms weights, the
input-referred spill, the acquisition, and the sheen's routing and amount.  The verification of the port
added the third factor of exposed (DN_FELL_LO / _HI): a top-only moment is one where the body has fallen
further from its programme level than the band has from its own.  A breath or a tail drops the body and not
the top; a fade drops both alike, and without this factor the top of a bright track fading out read as
exposed detail and got up to 1.8 dB more than nominal (K7).

SMOOTH WITH THE CREAM STAGE (CreamControl._smooth_law and the end of CreamControl.tick; constants SC_*).  The
plug-in's Smooth: Creme does not add to what is already bright or harsh, judged against the rest of the track,
and a dull top keeps its lift.  Every control tick each band k from 2 kHz up to the top listener (which
withholds too: an open top lifts everything above the bank) gets a part W_k of its lift (as the density leaves
it) to withhold, the largest of:

    ceiling   C_k (the band over SC_CEILING_TAU) against the balance B (the body over SC_CEILING_TAU, or over
              SM_BODY_REL when that is more: a breath is not judged against a body that has just gone).
              With a fraction v of what is added kept, the band's power goes up by 1 + 2 v g re(a) + v^2 g^2 |a|^2
              (a: what the lift adds, averaged over the band for a pink spectrum, SmoothDesign.lift;
              g = gain_k * mix * leveller gain: the ceiling is on what is heard); v is the largest that leaves the
              band at most SC_CEILING_DB over B.  The slow levels count a burst only SC_STEADY_DB over the band's
              own usual level O_k (the density's); the same rule on the quick level Q_k, SC_QUICK_MARGIN higher,
              catches a sudden bright section
    hiss      knee(Q_k - O_k, 4, 10) knee((Q_k - O_k) - (Q_j - O_j), 4, 8) (1 - knee(B - Q_k, 18, 26)), j the band
              SC_HISS_REACH places away that rose least: a hard "s" or a spitty transient (a drum hit lifts all
              bands alike), not a breath far under the balance
    ring      knee(L_k - mean(L_k-2, L_k+2), 1, 2.5) knee(L_k - B, -36, -24), L the bands over SC_MIDDLE_TAU in dB
              (for the band itself at most SC_SOUNDING_DB over its quick level and SC_USUAL_DB over O_k: what is
              left of a burst is not a resonance)
    presence  2 to 6.4 kHz: knee(L_k - line, 1.5, 4.5) knee(L_k - B, -9, -3), line: from the octave below (or the
              body at 800 Hz) to the octave above

all times knee(B over SM_FLOOR, 0, 10 dB) (nothing to judge near silence).  W_k follows up in SC_ATT_TAU and down
in SC_REL_TAU; kept_k = 1 - depth W_k.  What a broad stretch shares is one plain gain on all that is added:

    could_k = kept_k / (1 - SC_BROAD_CUT)                           (bands within SC_SHARED_FRACTION of the most
    shared  = min_k max_{|j-k| <= SC_BROAD_REACH} could_j           lifted one)

so one or two bands (a resonance, an "s") are the bank's alone.  The bank takes the rest (e_k = min(gain_k / common,
1.4) kept_k / shared - 1: at most SC_MOST of it, less out of phase) and gives back at most SC_MORE (times the phase
factor; with Smooth on the density's own wish for more stays within its own 0.4).  With Smooth on, the weights move by the
depth towards overlap^-1 e, which gives every band's centre exactly its share.  The engine also measures, for
the interface, how much less is added in the range because of Smooth (CremeEngine.cpp; no part of the audio).
"""
import math
import numpy as np
from scipy.signal import lfilter

# ----------------------------------------------------------------------------- constants
G_MAX_DB      = 11.0        # plateau lift at Creme = 100 %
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

# air leveller (acts on the added signal only)
LEV_WEIGHT_HZ = 6000.0      # one-pole "ear" weighting low-pass in the side chain
LEV_WEIGHT_FM = 16000.0     # frequency where the weighting filter is matched to analog
LEV_RMS_TAU   = 0.001       # three cascaded one-poles on the mean square (s)
LEV_THRESH_DB = -24.0       # dB re full-scale mean square 1.0 (weighted, added signal)
LEV_KNEE_DB   = 12.0
LEV_SLOPE     = 0.5         # dB of gain reduction per dB over threshold (2:1)
LEV_MAX_DB    = 6.0         # gain reduction saturates smoothly at this value
LEV_ATT_TAU   = 0.002       # attack of the gain-reduction smoother (s)
LEV_REL_TAU   = 0.120       # release (s)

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
SM_PROM_LO    = 1.2         # prominence (dB over the local envelope) where withholding starts ...
SM_PROM_HI    = 3.3         #   ... and where it is complete
SM_BRIGHT_LO  = 2.0         # brightness (dB over a pink spectrum with the same body) where it starts ...
SM_BRIGHT_HI  = 12.0        #   ... and where it reaches SM_BRIGHT_MAX
SM_BRIGHT_MAX = 0.75        # brightness alone withholds at most this fraction of SM_MAX
SM_MAX        = 0.95        # the largest fraction of the lift that is ever withheld; less where the
                            #   added signal is out of phase with the dry one (see SmoothDesign.lift)
SM_PHASE_MARGIN = 1.5       # safety factor on the out-of-phase part when that limit is worked out
SM_ATT_TAU    = 0.005       # the withheld amount rises quickly ... (s)
SM_REL_TAU    = 0.040       #   ... and falls more slowly (s)
SM_LEVELLER_HEARS_SMOOTHED = False   # the leveller's detector listens to air, not to air_s (see SMOOTH
                                     #   above; True is only there to measure the alternative)

# Smooth with the cream stage (the plug-in's Smooth; the SM_ constants above are its law on the engine before
# the stage, CREAM = False).  See SMOOTH WITH THE CREAM STAGE in the header.  Levels in dB, referred to the
# input and to a pink spectrum through the body, as above.
SC_CEILING_DB   = 0.75      # the pink ceiling: what is added may take a band this far over the pink balance, no
                            #   further (measured: bands land within +1.5 dB of the balance)
SC_CEILING_TAU  = 0.300     # judged on the band and the body over this long (s; the meter's time constant) ...
SC_QUICK_MARGIN = 7.5       #   ... and on the band's quick level (the density's), this much higher
SC_STEADY_DB    = 10.0      # those slow levels count a burst only this far over the band's own usual level
SC_GUARD_DB     = 10.0      # the balance this far over SM_FLOOR: Smooth fully at work (it fades in from SM_FLOOR)
SC_MIDDLE_TAU   = 0.100     # resonance and presence: the bands over this long (s), at most SC_SOUNDING_DB over
SC_SOUNDING_DB  = 1.5       #   the band's quick level (what is left of a burst is not a resonance) and SC_USUAL_DB
SC_USUAL_DB     = 3.0       #   over its own usual level
SC_RING_LO, SC_RING_HI = 1.0, 2.5             # resonance: over the mean of the bands two places either side
SC_RING_GATE_LO, SC_RING_GATE_HI = -36.0, -24.0   #   once within this much of the balance (dB)
SC_HISS_LO, SC_HISS_HI = 4.0, 10.0            # a hard "s", a spitty transient: quick level over its own usual level ...
SC_HISS_REACH   = 3                           #   ... and further over it than a band this many places away is over
SC_HISS_ALONE_LO, SC_HISS_ALONE_HI = 4.0, 8.0 #   its own (a drum hit lifts them all) ...
SC_HISS_GATE_LO, SC_HISS_GATE_HI = 18.0, 26.0 #   ... unless this far under the balance (counts less ... not at all)
SC_PRESENCE_TOP = 6400.0                      # presence: bands centred from 2 kHz up to here, over the line from the
SC_PRESENCE_LO, SC_PRESENCE_HI = 1.5, 4.5     #   octave below (or the body) to the octave above
SC_PRESENCE_GATE_LO, SC_PRESENCE_GATE_HI = -9.0, -3.0   #   once within this much of the balance
SC_ATT_TAU      = 0.001     # what is withheld rises quickly ... (s)
SC_REL_TAU      = 0.060     #   ... and falls more slowly (s)
SC_SHARED_FRACTION = 0.1    # bands whose pink power after the lift is this close to the largest's decide the plain
SC_BROAD_CUT    = 0.35      #   gain on all that is added, which leaves the bank at most this much to take from any
SC_BROAD_REACH  = 1         #   stretch of bands this many places either side of a band
SC_MOST         = 0.98      # the bank takes at most this much of a band's lift (less where out of phase) ...
SC_MORE         = 1.0       #   ... and gives a band at most this much more than the plain gain (times the phase factor)


# ----------------------------------------------------------------------------- cream: constants
# The "cream" stage: DENSITY and SHEEN (see the CREAM section of the header).  Both act on the added
# signal only and are exactly nothing at Creme = 0.
CREAM         = True        # module-level switch: False is the engine as it was before this stage, bit for bit
CREAM_AMOUNT  = 1.0         # internal amount of the stage: scales the density's reach and the sheen; at 0 the
                            #   engine takes the old code path (so CREAM_AMOUNT = 0 is CREAM = False)

# density: each band behaves as if the Creme knob stood at m x its setting, 1 - DN_DOWN <= m <= 1 + DN_UP
DN_UP_DB      = 3.0         # the most the plateau lift grows in a band, in dB at Creme = 100 % ...
DN_DOWN_DB    = 6.0         #   ... and the most it shrinks; both in proportion at lower settings
DN_PEAK_DB    = 4.5         # the most a loud PEAK (a band over its own recent level) loses, in dB at 100 % (critique:
                            #   gentler than for a steadily bright band; a sibilant still loses 5-7 dB of added energy)
DN_BRIGHT_LO  = 1.0         # band level, in dB over the pink balance of the programme's body, where the
DN_BRIGHT_HI  = 9.0         #   lift starts to shrink ... and where it has shrunk all the way
DN_DARK_HI    = 10.0        # band level, in dB under the pink balance of the body that sounds NOW, where
                            #   the lift has grown all the way (it starts to grow at 0 dB)
DN_EXPOSED_LO = 6.0         # a moment counts as "top end only" when the band is this far over the pink
DN_EXPOSED_HI = 12.0        #   balance of the body that sounds now ... and fully so here (dB)
DN_QUIET_LO   = 6.0         # ... and such a moment is quiet detail when the band is this far under the pink
DN_QUIET_HI   = 16.0        #   balance of the programme's body ... and fully so here (dB)
DN_FELL_LO    = 3.0         # ... and only while the body has fallen this much further under its programme level than the
DN_FELL_HI    = 9.0         #   band has under its own (P - N against T_k - M_k) ... and fully so here (dB): a breath or a
                            #   tail drops the body and leaves the top, a fade (or any steady spectrum) moves both alike
DN_GAP_DB     = 6.0         # the body "has gone away" when what sounds now is this far under the programme's ...
DN_GAP_LO     = 1.0         # ... and top-end-only moments stop counting as detail from this long after it went ...
DN_GAP_HI     = 2.0         #   ... to this long (s): after that, what is left is taken for the noise floor
DN_FLOOR_LO   = 30.0        # noise guard: a band this far under the programme's pink balance starts to lose
DN_FLOOR_HI   = 42.0        #   its extra lift ... and here it has none: that is a noise floor, not detail (dB)
DN_SPREAD_DB  = 2.0         # a band counts as at least as loud as its neighbour less this much (dB per band)
DN_LEVEL_BT   = 6.0         # the level detector for "loud": bandwidth x time constant, the same in every band
DN_LEVEL_MIN  = 0.001       #   (time constant = DN_LEVEL_BT * SM_Q / centre frequency), kept between these (s)
DN_LEVEL_MAX  = 0.020
DN_SPILL_TAU  = 0.050       # what a band spills into its neighbours: its power referred to the input, this time constant (s)
DN_WEIGHT_TAU = 0.300       # the common gain weighs the bands by the power added in them lately: this time constant (s)
                            #   (critique: 50 ms let 10 Hz bursts next to a steady tone modulate it through the common gain)
DN_MORE_MAX   = 0.4         # a band gets at most this much more than the common gain (as a fraction of it)
DN_ATT_TAU    = 0.001       # the amount m moves down quickly ... (s)
DN_HOLD       = 0.008       #   ... waits this long after it last had to move down ... (s)
DN_REL_TAU    = 0.060       #   ... and then moves up slowly (s)
# the band against ITS OWN recent level (critique, second yardstick): a real "s" on a real voice sits under the
# pink balance of the vowel's body, so the body alone takes it for quiet detail and lifts it
DN_OWN_TAU    = 1.000       # the band's own usual level: one pole on its quick level IN dB (s) ...
DN_OWN_SNAP   = 0.150       #   ... except that once the band has stayed DN_OWN_LO over it for this long (s) it is a
DN_OWN_FAST   = 0.050       #   new level, not a peak, and the reference catches up with this time constant (s)
DN_OWN_ACQUIRE = 0.030      # after silence (the programme under twice SM_FLOOR), or while the band was outside the lift
                            #   (DN_BLIND), its own level follows it up at once for this long (s): a start, not a peak
DN_BLIND      = 1.0e-3      # a band whose pink reference after the lift (SmoothDesign.lift) is under this fraction of
                            #   the largest band's (30 dB) is outside the lift: what it reads is not a level of the input
DN_OWN_LO     = 8.0         # a band this far over its own recent level starts to count as a loud peak ...
DN_OWN_HI     = 14.0        #   ... and fully so here (dB) ...
DN_PEAK_LO    = 15.0        #   ... unless it is this far under the programme's pink balance (then it counts less) ...
DN_PEAK_HI    = 25.0        #   ... or this far (then not at all): a breath is the loudest thing in its band, not a peak
DN_BODY_LO    = 8.0         # confidence in the body: a band whose programme level (20 ms level, up at once, down in
DN_BODY_HI    = 18.0        #   SM_BODY_REL) is this far over the programme's pink balance starts to be judged as a
                            #   track with little body ... and here the
                            #   density stands down altogether (hats, a lone sine, a bright synth: nominal lift)

# sheen: second harmonics of the octave below the range, lifted by the same curve as everything else
SH_GAIN       = 0.0145      # level of the harmonic generator's output, relative to its input's envelope, at
                            #   Creme = 100 % (critique: it is now also scaled by the amount; was 0.0075)
SH_HP_RATIO   = 0.45        # the source band: 4th-order Butterworth high-pass at this x the low edge ...
SH_LP_HZ      = 10000.0     #   ... and a 2nd-order Butterworth low-pass at the low edge, or here if that is lower
SH_TOP_RATIO  = 0.45        # neither corner goes above this x the sample rate
SH_ENV_REL    = 0.100       # the envelope that normalises the drive: up at once, down with this time constant (s)
SH_FLOOR      = 1.0e-5      # added to the envelope (-100 dBFS): below it the sheen fades into silence
SH_OS_BELOW   = 80000.0     # the generator runs at twice the sample rate below this rate, else at the sample rate
SH_HB_N       = 7           # the half-band filters of the 2x stage: this many all-pass coefficients ...
SH_HB_TBW     = 0.02        #   ... transition band +- this fraction of the doubled rate around the old Nyquist
SH_HIL_N      = 5           # the 90-degree phase splitter: 2 * SH_HIL_N + 1 first-order all-pass sections ...
SH_HIL_LO     = 300.0       #   ... accurate from here ...
SH_HIL_HI     = 20000.0     #   ... to here (or SH_TOP_RATIO x the generator's rate)


# Delta: what is heard is kept to the range.  Output minus input also holds the small phase
# turn every equaliser gives the frequencies around its band; that is not a lift and is not
# heard in the output, so steep filters just outside the range take it out of what Delta plays.
AUD_LOW_RATIO  = 0.75       # 4th-order Butterworth high-pass at this x the low edge
AUD_HIGH_RATIO = 1.33       # 4th-order Butterworth low-pass at this x the high edge, blended in by the closure
AUD_TOP_RATIO  = 0.45       # neither corner goes above this x the sample rate
AUD_K          = (float(np.float32(1.8477590650225735)), float(np.float32(0.7653668647301796)))   # 1/Q of the two sections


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
    for sec in analog_sections(G_MAX_DB * creme, lo, hi):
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
    for d in design_all(designer, G_MAX_DB * creme, lo, hi):
        b, a = d['b'], d['a']
        h = h * (b[0] + b[1] * z + b[2] * z * z) / (a[0] + a[1] * z + a[2] * z * z)
    return h


# ----------------------------------------------------------------------------- leveller pieces
def weighting_coeffs(sr):
    """One-pole 6 kHz low-pass, matched to the analog magnitude at DC and at 16 kHz."""
    p = math.exp(-2.0 * math.pi * LEV_WEIGHT_HZ / sr)
    fm = min(LEV_WEIGHT_FM, 0.45 * sr)          # as the plug-in's engine: 16 kHz at 44.1 kHz and above
    wm = 2.0 * math.pi * fm / sr
    n_dc = (1.0 - p) ** 2
    ha2 = 1.0 / (1.0 + (fm / LEV_WEIGHT_HZ) ** 2)
    n_m = ha2 * (1.0 + p * p - 2.0 * p * math.cos(wm))
    c1 = (n_dc - n_m) / (1.0 - math.cos(wm))
    n_pi = max(n_dc - 2.0 * c1, 0.0)
    b0 = 0.5 * (math.sqrt(n_dc) + math.sqrt(n_pi))
    b1 = 0.5 * (math.sqrt(n_dc) - math.sqrt(n_pi))
    return b0, b1, p            # y[n] = b0 x[n] + b1 x[n-1] + p y[n-1]


def leveller_static(level_db):
    """Gain reduction (dB, >= 0) for a detector level in dB."""
    over = level_db - LEV_THRESH_DB
    hk = 0.5 * LEV_KNEE_DB
    if over <= -hk:
        return 0.0
    f = over if over >= hk else (over + hk) ** 2 / (2.0 * LEV_KNEE_DB)
    return LEV_MAX_DB * math.tanh(LEV_SLOPE * f / LEV_MAX_DB)


# ----------------------------------------------------------------------------- smooth pieces
def _knee(value, low, high):
    """0 below low, 1 above high, a smooth step in between."""
    t = (value - low) / (high - low)
    t = min(max(t, 0.0), 1.0)
    return t * t * (3.0 - 2.0 * t)


def _most_withheld(size, real, imag):
    """The largest w for which 1 + a (1 - w / (1 + ju)) never falls below 1 in magnitude,
    for a = real + j imag of magnitude size.  See SmoothDesign.lift."""
    if size <= 0.0:
        return 0.0
    c = real / size
    s2 = (SM_PHASE_MARGIN * imag / size) ** 2
    lead = 2.0 * c + size
    if lead <= 0.0:
        return 0.0
    qa = lead * size - s2
    qb = 2.0 * c * lead + 2.0 * s2
    if abs(qa) > 1.0e-9 * qb:
        disc = qb * qb + 4.0 * qa * s2
        if disc < 0.0:
            return 0.0
        v = (-qb + math.sqrt(disc)) / (2.0 * qa)
    else:
        v = s2 / qb if qb > 0.0 else 1.0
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
        # overlap: the real part of what band j withholds, on the centre of band i
        self.overlap = np.zeros((n, n))
        for i in range(n):
            for j in range(n):
                if self.on[i] and self.on[j]:
                    self.overlap[i, j] = 1.0 if i == j else float(
                        np.real(self.band[j].held_response([self.centre_tan[i]])[0]))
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
        self.k_att = 1.0 - math.exp(-K / (SM_ATT_TAU * sr))
        self.k_rel = 1.0 - math.exp(-K / (SM_REL_TAU * sr))
        # Smooth with the cream stage: what a unit pink spectrum leaves in each band without the lift, and the
        # inverse of the overlap between the bands that can withhold (1 and up; a band that is off is a row and
        # a column of the identity): the weights that give every centre exactly its share
        self.pink = [0.0] * n
        for i in range(n):
            for m in range(SM_GRID_SIZE):
                self.pink[i] += float(self.weights[i, m])
        a = np.eye(n)
        for i in range(1, n):
            for j in range(1, n):
                if self.on[i] and self.on[j]:
                    a[i, j] = self.overlap[i, j]
        inverse = _gauss_jordan(a)
        self.overlap_inverse = np.zeros((n, n))
        for i in range(1, n):
            for j in range(1, n):
                if self.on[i] and self.on[j] and math.isfinite(inverse[i][j]):
                    self.overlap_inverse[i, j] = inverse[i][j]
        self.k_ceiling = 1.0 - math.exp(-K / (SC_CEILING_TAU * sr))
        self.k_middle = 1.0 - math.exp(-K / (SC_MIDDLE_TAU * sr))
        self.k_sc_att = 1.0 - math.exp(-K / (SC_ATT_TAU * sr))
        self.k_sc_rel = 1.0 - math.exp(-K / (SC_REL_TAU * sr))

    def lift(self, coefs):
        """What the lift given by the section coefficients (g, k, alpha, beta for each section,
        as the engine holds them) means for each band.  Returns two lists:

        power   the band's mean square for a unit pink spectrum after the lift: band levels
                divided by it are levels of the input
        most    the largest part of the lift the band may withhold.  Withholding w on a band
                turns the added signal a (relative to the dry one) into a (1 - w BP), which
                also turns its phase.  Where a is in phase with the dry signal that only ever
                lowers the output, but where a leads or lags (around the edges of the range)
                a deep cut would push the output BELOW the dry signal next to the band.  The
                limit is the largest w for which |1 + a (1 - w BP)| >= 1 at every frequency,
                taking a as it is on the band's centre: with A = |a|, c = cos(arg a),
                s = sin(arg a) and v = 1 - w, the root of
                    ((2c + A) A - s^2) v^2 + (2c (2c + A) + 2 s^2) v - s^2 = 0
        """
        def added(tans):
            t = np.asarray(tans)
            total = np.zeros(len(t), dtype=complex)          # H - 1, built up without cancellation
            for q in range(3):
                g, k, al, be = coefs[4 * q: 4 * q + 4]
                s = 1j * t / g
                d = (al * s * s + be * s) / (s * s + k * s + 1.0)
                total = total + d + total * d
            return total
        grid = added(self.grid_tan)
        power = self.weights @ (np.abs(grid) ** 2)
        most = [0.0] * SM_BANDS
        self.last_real = [0.0] * SM_BANDS           # with the cream stage, Smooth also needs these: the in-phase part
        self.last_smooth_most = [0.0] * SM_BANDS    #   of what is added (as power has its power), and its own limit
        for i in range(SM_BANDS):
            for m in range(SM_GRID_SIZE):
                self.last_real[i] += self.weights[i, m] * grid[m].real
        for i, a in enumerate(added(self.centre_tan)):
            if self.on[i]:
                limit = _most_withheld(abs(a), a.real, a.imag)
                most[i] = min(SM_MAX, limit)
                self.last_smooth_most[i] = min(SC_MOST, limit)
        return power, most


class SmoothControl:
    """The control-rate part of Smooth: band powers in, withheld amounts out."""

    def __init__(self, design):
        self.de = design
        self.reset()

    def reset(self):
        n = SM_BANDS
        self.level = [0.0] * n          # smoothed band power, referred to the input
        self.body_level = 0.0           # smoothed body power, in the same units
        self.body = 0.0                 # the body: follows its level up at once, falls slowly
        self.body_now = 0.0             # the body's power in the last control period, referred to pink
        self.depth = [0.0] * n          # how much of the lift to withhold on each band's centre
        self.prominence = [0.0] * n     # diagnostics
        self.brightness = [0.0] * n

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

    def tick(self, power, body_power, lift, most):
        """Smooth on the engine before the cream stage.  power, body_power, lift: as levels(); most[i]: from
        SmoothDesign.lift().  Returns the withheld amounts w[i] for the coming period."""
        de = self.de
        n = SM_BANDS
        lev = self.level
        self.levels(power, body_power, lift)
        db = [DB_PER_NEPER * math.log(lev[i] + SM_FLOOR) for i in range(n)]
        body_db = DB_PER_NEPER * math.log(self.body + SM_FLOOR)
        dep = self.depth
        for i in range(1, n - 1):
            if not de.on[i]:
                continue
            below = max(i - SM_REACH, 0)
            above = min(i + SM_REACH, n - 1)
            if de.on[above]:
                envelope = 0.5 * (db[below] + db[above])
            else:                           # at low sample rates: nothing up there to compare with
                envelope = db[below]
            prominence = db[i] - envelope
            brightness = db[i] - body_db
            self.prominence[i] = prominence
            self.brightness[i] = brightness
            wanted = most[i] * (1.0 - (1.0 - _knee(prominence, SM_PROM_LO, SM_PROM_HI))
                                * (1.0 - SM_BRIGHT_MAX * _knee(brightness, SM_BRIGHT_LO, SM_BRIGHT_HI)))
            dep[i] += (de.k_att if wanted > dep[i] else de.k_rel) * (wanted - dep[i])
            if dep[i] < 1.0e-7 and wanted == 0.0:
                dep[i] = 0.0
        # Neighbouring bands overlap.  Dividing each band's share by what all of them together
        # would do on its centre keeps the total at the wanted depth: exact for one band alone,
        # for equal neighbours and for all bands alike, and never more than the largest wanted.
        w = [0.0] * n
        for i in range(1, n - 1):
            if dep[i] > 0.0:
                total = 0.0
                for j in range(1, n - 1):
                    total += de.overlap[i, j] * dep[j]
                w[i] = dep[i] * dep[i] / total
        return w


# ----------------------------------------------------------------------------- cream pieces
def cream_on():
    """True when the cream stage is part of the chain."""
    return bool(CREAM) and CREAM_AMOUNT > 0.0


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
    q = (SH_GAIN * CREAM_AMOUNT) * y
    return (q, dict(source=u, env=np.sqrt(e), raw=y)) if parts else q


def density_gain(m, creme):
    """The gain on a band's added signal that turns the plateau lift G * creme dB into G * creme * m dB."""
    span = (math.log(10.0) / 20.0) * G_MAX_DB * creme
    if span < 1.0e-6:
        return m
    return math.expm1(span * m) / math.expm1(span)


class CreamControl:
    """The control-rate part of the cream stage: band powers in, band weights out.

    It owns a SmoothControl (band levels, the body, and what Smooth wants withheld) and adds the
    density: for each band an amount m (1 = nominal) and from it the gain that band's part of the
    added signal should get.  What the bands have in common is applied as one plain gain to the
    whole added signal (no filter, so no phase: it acts like the Creme knob); only what differs
    from band to band, and Smooth's share, goes through the bank:

        air_out = common * (air + sum_k w_k * held_k(air))
    """

    def __init__(self, design):
        self.de = de = design
        self.sm = SmoothControl(de)
        n = SM_BANDS
        self.k_fast = [0.0] * n
        for i in range(n):
            tau = min(max(DN_LEVEL_BT * SM_Q / de.f0[i], DN_LEVEL_MIN), DN_LEVEL_MAX)
            self.k_fast[i] = 1.0 - math.exp(-de.K / (0.5 * tau * de.sr))     # two poles, half the time each
        self.k_att = 1.0 - math.exp(-de.K / (DN_ATT_TAU * de.sr))
        self.k_rel = 1.0 - math.exp(-de.K / (DN_REL_TAU * de.sr))
        self.hold_ticks = int(round(DN_HOLD * de.sr / de.K))
        self.k_weight = 1.0 - math.exp(-de.K / (DN_WEIGHT_TAU * de.sr))
        self.k_spill = 1.0 - math.exp(-de.K / (DN_SPILL_TAU * de.sr))
        self.silent_db = DB_PER_NEPER * math.log(2.0 * SM_FLOOR)       # the programme reads under this: silence
        self.acquire_ticks = int(round(DN_OWN_ACQUIRE * de.sr / de.K))
        self.k_own = 1.0 - math.exp(-de.K / (DN_OWN_TAU * de.sr))
        self.k_own_fast = 1.0 - math.exp(-de.K / (DN_OWN_FAST * de.sr))
        self.snap_ticks = int(round(DN_OWN_SNAP * de.sr / de.K))
        self.up_most = CREAM_AMOUNT * DN_UP_DB / G_MAX_DB
        self.down_most = CREAM_AMOUNT * DN_DOWN_DB / G_MAX_DB
        self.peak_most = CREAM_AMOUNT * DN_PEAK_DB / G_MAX_DB
        self.reset()

    def reset(self):
        n = SM_BANDS
        self.sm.reset()
        self.fast = [0.0] * n           # quickly smoothed band power, referred to the input (two poles:
        self.fast1 = [0.0] * n          #   this is the first)
        self.slow = [0.0] * n           # slowly smoothed band power, as it is in the added signal (weights)
        self.late = [0.0] * n           # band power referred to the input, 50 ms (spill; critique: referred to the
                                        #   input before smoothing, so that a moving range is not misread)
        self.top = [0.0] * n            # the band's programme level: its 20 ms level followed up at once, down
                                        #   in SM_BODY_REL, exactly as the body's programme level
        self.acquire = [0] * n          # ticks left in which the own level follows the band up at once
        self.armed = [True] * n         # silence, or no lift in the band: the next sound starts an acquisition
        self.own = [DB_PER_NEPER * math.log(SM_FLOOR)] * n   # the band's own usual level: an average of its quick
                                        #   level IN dB (input-referred), so a peak does not raise it much
        self.risen = [0] * n            # control ticks the band has stayed DN_OWN_LO over it
        self.conf = [1.0] * n           # diagnostics: confidence in the body (1 = judge against it, 0 = nominal)
        self.above_own = [0.0] * n      #   dB over the band's own recent level
        self.m = [1.0] * n             # the amount each band gets, as a multiple of the Creme setting
        self.hold = [0] * n             # control ticks before m may move up again
        self.common = 1.0               # the gain all of the added signal gets
        self.gap = 0.0                  # how long the body has been away (s)
        self.gain = [1.0] * n           # diagnostics: the gain wanted on each band's added signal
        self.over = [0.0] * n           #   dB over the programme's pink balance (quick level)
        self.under_now = [0.0] * n      #   dB under the pink balance of the body that sounds now
        self.under_prog = [0.0] * n     #   dB under the programme's pink balance
        # Smooth with the cream stage (see SMOOTH WITH THE CREAM STAGE in the header)
        self.ceiling = [0.0] * n        # each band over SC_CEILING_TAU, referred to the input, of what it does steadily
        self.middle = [0.0] * n         # the same over SC_MIDDLE_TAU
        self.balance_level = 0.0        # the body over SC_CEILING_TAU ...
        self.balance_slow = 0.0         #   ... and over SM_BODY_REL ...
        self.balance = 0.0              #   ... and the larger of the two: the balance the ceiling is drawn through
        self.withheld = [0.0] * n       # how much of each band's lift Smooth withholds (smoothed)
        self.shared = 1.0               # diagnostics: the plain gain Smooth puts on all that is added

    def tick(self, power, body_power, lift, most, creme, smooth_depth, mix=1.0, level=1.0, smooth_wanted=None):
        """mix: the mix as it stands; level: the leveller's gain for the coming period (Smooth's ceiling
        is on what is heard); smooth_wanted: Smooth is on (its depth is on its way to 1; by default, when the
        depth is not 0).  The design's last lift() also gives the in-phase part of what is added."""
        de = self.de
        sm = self.sm
        n = SM_BANDS
        sm.levels(power, body_power, lift)                  # band levels and the body
        # A band's own level is unknown after silence, and while the lift adds nothing in that band (Creme at 0, or
        # a band the lift does not reach): for the first DN_OWN_ACQUIRE seconds after that it follows the band up at
        # once, so that the start of the music, or the knob coming up, is not taken for a run of loud peaks
        silent = DB_PER_NEPER * math.log(sm.body + SM_FLOOR) < self.silent_db
        blind = DN_BLIND * max(lift[i] for i in range(n) if de.on[i])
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
                self.late[i] += self.k_spill * (target - self.late[i])
                if sm.level[i] > self.top[i]:
                    self.top[i] = sm.level[i]
                else:
                    self.top[i] += de.k_body_rel * (sm.level[i] - self.top[i])
                # Smooth's: the band over 300 ms and over 100 ms, of what it does steadily (a burst counts only as
                # far as SC_STEADY_DB over the band's own usual level, as it was after the last control tick)
                steady = min(target, math.exp((self.own[i] + SC_STEADY_DB) / DB_PER_NEPER))
                self.ceiling[i] += de.k_ceiling * (steady - self.ceiling[i])
                self.middle[i] += de.k_middle * (steady - self.middle[i])
                for name in ('fast1', 'fast', 'slow', 'late', 'top', 'ceiling', 'middle'):   # decayed under -300 dB:
                    if getattr(self, name)[i] < 1.0e-30:                    #   cleared, as the engine clears its
                        getattr(self, name)[i] = 0.0                        #   state (no denormals)
        # the balance the ceiling is drawn through: the body over 300 ms (as the meter has it), or over 1.5 s when
        # that is more (a breath between phrases is not judged against a body that has just gone)
        self.balance_level += de.k_ceiling * (sm.body_now - self.balance_level)
        self.balance_slow += de.k_body_rel * (sm.body_now - self.balance_slow)
        if self.balance_level < 1.0e-30:
            self.balance_level = 0.0
        if self.balance_slow < 1.0e-30:
            self.balance_slow = 0.0
        self.balance = max(self.balance_level, self.balance_slow)
        body_db = DB_PER_NEPER * math.log(sm.body + SM_FLOOR)            # the programme: up at once, down slowly
        now_db = DB_PER_NEPER * math.log(sm.body_level + SM_FLOOR)       # the body that sounds now
        # The level of each band, in dB: the larger of its quick level (so a rising edge counts at
        # once), its steadier level (which moves like the body's, so a fade leaves the comparison
        # with the body alone) and the levels of late in the bands around it, less DN_SPREAD_DB per
        # band of distance: what a loud neighbour spills into a band is not that band's own quiet
        # detail, and a loud steady sound keeps the bands around it steady.
        # Only the noise guard looks at the quick level alone: it is the first to know that a
        # band has fallen to its floor, while the slower readings are still on their way down.
        lev = [0.0] * n
        quick = [0.0] * n
        spill = [-1.0e9] * n
        for i in range(n):
            if de.on[i]:
                lev[i] = DB_PER_NEPER * math.log(max(self.fast[i], sm.level[i]) + SM_FLOOR)
                quick[i] = DB_PER_NEPER * math.log(self.fast[i] + SM_FLOOR)
                # the band's own usual level: a one-second average of its quick level in dB, which catches up
                # quickly once the band has stayed DN_OWN_LO over it for longer than a peak lasts (a new level);
                # after silence it follows the band up at once for DN_OWN_ACQUIRE (the start of the music)
                if quick[i] > self.own[i] + DN_OWN_LO:
                    self.risen[i] = min(self.risen[i] + 1, self.snap_ticks)
                else:
                    self.risen[i] = 0
                ko = self.k_own_fast if self.risen[i] >= self.snap_ticks else self.k_own
                self.own[i] += ko * (quick[i] - self.own[i])
                if self.acquire[i] > 0 and quick[i] > self.own[i]:
                    self.own[i] = quick[i]
                spill[i] = DB_PER_NEPER * math.log(self.late[i] + SM_FLOOR)
        for i in range(1, n):                           # spilling upwards ...
            if spill[i - 1] - DN_SPREAD_DB > spill[i]:
                spill[i] = spill[i - 1] - DN_SPREAD_DB
        for i in range(n - 2, -1, -1):                  # ... and downwards
            if spill[i + 1] - DN_SPREAD_DB > spill[i]:
                spill[i] = spill[i + 1] - DN_SPREAD_DB
        if body_db - now_db > DN_GAP_DB:
            self.gap = min(self.gap + de.K / de.sr, DN_GAP_HI)
        else:
            self.gap = 0.0
        recent = 1.0 - _knee(self.gap, DN_GAP_LO, DN_GAP_HI)
        gain = self.gain
        total = common = 0.0
        for i in range(1, n - 1):
            if not de.on[i]:
                continue
            level_db = max(lev[i], spill[i])
            over = level_db - body_db
            under_prog = -over
            under_now = now_db - level_db
            own_db = self.own[i]
            above_own = quick[i] - own_db                   # the band against its own recent level
            loud = _knee(above_own, DN_OWN_LO, DN_OWN_HI) * (1.0 - _knee(body_db - quick[i], DN_PEAK_LO, DN_PEAK_HI))
            down = max(self.down_most * _knee(over, DN_BRIGHT_LO, DN_BRIGHT_HI), self.peak_most * loud)
            dark = _knee(under_now, 0.0, DN_DARK_HI) * (1.0 - loud)
            top_db = DB_PER_NEPER * math.log(self.top[i] + SM_FLOOR)
            fell = (body_db - now_db) - (top_db - DB_PER_NEPER * math.log(sm.level[i] + SM_FLOOR))
            exposed = (_knee(-under_now, DN_EXPOSED_LO, DN_EXPOSED_HI) * _knee(under_prog, DN_QUIET_LO, DN_QUIET_HI)
                       * _knee(fell, DN_FELL_LO, DN_FELL_HI) * (1.0 - loud) * recent)
            up = max(dark, exposed) * (1.0 - _knee(body_db - quick[i], DN_FLOOR_LO, DN_FLOOR_HI))
            # confidence in the body: the band's programme level (followed like the body's: up at once, down in
            # 1.5 s) against the programme's pink balance; far over it, the track has little body to judge against
            conf = 1.0 - _knee(top_db - body_db, DN_BODY_LO, DN_BODY_HI)
            self.conf[i] = conf
            self.above_own[i] = above_own
            wanted = 1.0 + conf * (self.up_most * up - down)
            # down at once; up only after the wanted amount has stayed above m for the hold time, so
            # an envelope that beats faster than that (two close tones) leaves m where its troughs put it
            if wanted < self.m[i]:
                self.m[i] += self.k_att * (wanted - self.m[i])
                self.hold[i] = self.hold_ticks
            elif self.hold[i] > 0:
                self.hold[i] -= 1
            else:
                self.m[i] += self.k_rel * (wanted - self.m[i])
            gain[i] = density_gain(self.m[i], creme)
            self.over[i] = over
            self.under_now[i] = under_now
            self.under_prog[i] = under_prog
            weight = self.slow[i] + lift[i] * SM_FLOOR
            total += weight
            common += weight * gain[i]
        # the common gain: the mean of the bands' gains, each weighted by the power that has been
        # added in it lately (in silence: by what the lift would add to a pink spectrum)
        common = common / total if total > 1.0e-30 else 1.0
        self.common = common
        # Smooth: what it wants withheld on each band (worked out while it is off as well, so that it starts warm).
        # With it on, part of it is one plain gain on all that is added (like the common gain) and the bank takes
        # the rest from each band; off, every kept part is exactly 1 and this is the density alone.
        # (its detectors run all the time, so it starts warm; its law only while it is on or on its way)
        if smooth_depth > 0.0 or (smooth_wanted if smooth_wanted is not None else False):
            self._smooth_law(gain, common, quick, lift, mix * level)
        else:
            self.withheld = [0.0] * n
        depth = smooth_depth
        kept = [1.0 - depth * self.withheld[i] for i in range(n)]
        lift_most = max(lift[i] for i in range(n) if de.on[i])
        smooth_most = de.last_smooth_most
        shared = 1.0
        if depth > 0.0:
            # what each band that matters could keep with the bank taking no more than SC_BROAD_CUT of it; a band
            # pulls the plain gain down only together with a neighbour (a broad stretch of the spectrum)
            could = [-1.0] * n
            for i in range(1, n):
                if de.on[i] and lift[i] >= SC_SHARED_FRACTION * lift_most:
                    could[i] = kept[i] / (1.0 - SC_BROAD_CUT)
            for i in range(1, n):
                if could[i] < 0.0:
                    continue
                m = could[i]
                for j in range(max(1, i - SC_BROAD_REACH), min(n - 1, i + SC_BROAD_REACH) + 1):
                    m = max(m, could[j])
                shared = min(shared, m)
            shared = min(max(shared, 1.0e-3), 1.0)
        self.shared = shared
        e = [0.0] * n
        for i in range(1, n):
            if not de.on[i]:
                continue
            # Smooth withholds its share of whatever the density leaves (the top listener has no density).  A band
            # that wants more than the common gain gets it only as far as its added signal is in phase with the dry
            # one (elsewhere a band-pass gain would turn the phase, not raise the level); a band that wants less may
            # lose no more than it can without the output falling below the dry signal
            more = DN_MORE_MAX + depth * (SC_MORE - DN_MORE_MAX)
            least = most[i] + depth * (smooth_most[i] - most[i])
            # (with Smooth on, the density's own wish for more stays within its own limit: Smooth's larger one is
            # for what Smooth takes away from the plain gain and hands back here)
            if i == n - 1:
                density = 1.0
            elif depth > 0.0:
                density = min(gain[i] / common, 1.0 + DN_MORE_MAX)
            else:
                density = gain[i] / common
            v = density * (kept[i] / shared) - 1.0
            if v > 0.0:
                phase = most[i] / SM_MAX
                v = min(v, more) * phase * phase
            else:
                v = max(v, -least)
            e[i] = v
        # Neighbouring bands overlap: each band's share is divided by what all of them together
        # would do on its centre (exact for one band alone, for equal neighbours, for all alike).  With Smooth
        # on, the weights move towards those that give every centre exactly its share (the overlap's inverse)
        w = [0.0] * n
        for i in range(n):
            if e[i] != 0.0:
                total = 0.0
                for j in range(1, n):
                    total += de.overlap[i, j] * abs(e[j])
                w[i] = e[i] * abs(e[i]) / total
        if depth > 0.0:
            for i in range(1, n):
                exact = 0.0
                for j in range(1, n):
                    exact += de.overlap_inverse[i, j] * e[j]
                w[i] += depth * (exact - w[i])
        self.common = common * shared
        return w

    def _smooth_law(self, gain, common, quick, lift, drive):
        """Smooth with the cream stage: how much of each band's lift (as the density leaves it) to withhold,
        smoothed (quick up, slower down).  Bands 1 to SM_BANDS - 1: the top listener withholds too (an open top
        lifts everything above the bank).  quick: the bands' quick levels in dB; drive: mix x the leveller's gain."""
        de = self.de
        n = SM_BANDS

        def db(level):
            return DB_PER_NEPER * math.log(level + SM_FLOOR)

        balance_db = db(self.balance)
        guard = _knee(balance_db - db(0.0), 0.0, SC_GUARD_DB)        # nothing to judge against near silence
        middle = [db(self.middle[i]) if de.on[i] else 0.0 for i in range(n)]
        for b in range(1, n):
            wanted = 0.0
            if de.on[b] and de.pink[b] > 0.0:
                # The pink ceiling.  With what is added, a, kept to a fraction v, the band's power goes up by
                # 1 + 2 v g re(a) + v^2 g^2 |a|^2 (averaged over the band for a pink spectrum); it may go up until the
                # band is SC_CEILING_DB over the pink balance and no further
                g = drive * (gain[b] if b < n - 1 else common)
                real = g * de.last_real[b] / de.pink[b]
                size2 = g * g * lift[b] / de.pink[b]

                def withheld_for(level_db, allowance):
                    room = math.exp((balance_db + allowance - level_db) / DB_PER_NEPER) - 1.0
                    if not (size2 > 1.0e-12) or room >= 2.0 * real + size2:
                        return 0.0
                    if room <= 0.0:
                        return 1.0
                    return min(max(1.0 - (math.sqrt(real * real + size2 * room) - real) / size2, 0.0), 1.0)

                wanted = max(withheld_for(db(self.ceiling[b]), SC_CEILING_DB),
                             withheld_for(quick[b], SC_CEILING_DB + SC_QUICK_MARGIN))
                # a hard "s" or a spitty transient: the band's quick level far over its own usual level, and further
                # over it than a band an octave away is over its own (a drum hit lifts them all)

                def rise(o):
                    return quick[o] - self.own[o] if 1 <= o < n and de.on[o] else 1.0e9

                onset = quick[b] - self.own[b]
                aside = min(rise(b - SC_HISS_REACH), rise(b + SC_HISS_REACH))
                wanted = max(wanted, _knee(onset, SC_HISS_LO, SC_HISS_HI)
                             * _knee(onset - (aside if aside < 1.0e8 else onset), SC_HISS_ALONE_LO, SC_HISS_ALONE_HI)
                             * (1.0 - _knee(balance_db - quick[b], SC_HISS_GATE_LO, SC_HISS_GATE_HI)))
                if b < n - 1:
                    # both judge the band as it sounds now (what is left of a burst in a slower level is not a resonance)
                    here = min(middle[b], quick[b] + SC_SOUNDING_DB, self.own[b] + SC_USUAL_DB)
                    # a resonance: the band over the bands two places either side
                    below = max(b - SM_REACH, 0)
                    above = min(b + SM_REACH, n - 1)
                    envelope = 0.5 * (middle[below] + middle[above]) if de.on[above] else middle[below]
                    wanted = max(wanted, _knee(here - envelope, SC_RING_LO, SC_RING_HI)
                                 * _knee(here - balance_db, SC_RING_GATE_LO, SC_RING_GATE_HI))
                    # the presence zone standing out: over the line from the octave below (the body for the lowest
                    # bands) to the octave above
                    up, down = b + 3, b - 3
                    if de.f0[b] <= SC_PRESENCE_TOP and up < n and de.on[up]:
                        low_db = middle[down] if down >= 0 else balance_db
                        low_hz = de.f0[down] if down >= 0 else SM_BODY_HZ
                        line = low_db + (middle[up] - low_db) * math.log(de.f0[b] / low_hz) / math.log(de.f0[up] / low_hz)
                        wanted = max(wanted, _knee(here - line, SC_PRESENCE_LO, SC_PRESENCE_HI)
                                     * _knee(here - balance_db, SC_PRESENCE_GATE_LO, SC_PRESENCE_GATE_HI))
                wanted *= guard
            w = self.withheld
            w[b] += (de.k_sc_att if wanted > w[b] else de.k_sc_rel) * (wanted - w[b])
            if w[b] < 1.0e-7 and wanted == 0.0:
                w[b] = 0.0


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
        # leveller
        self.wb0, self.wb1, self.wp = weighting_coeffs(self.sr)
        self.k_rms = 1.0 - math.exp(-1.0 / (LEV_RMS_TAU * self.sr))
        self.k_att = 1.0 - math.exp(-self.K / (LEV_ATT_TAU * self.sr))
        self.k_rel = 1.0 - math.exp(-self.K / (LEV_REL_TAU * self.sr))
        # smooth
        self.sm = SmoothDesign(self.sr)
        self.sm_ctl = SmoothControl(self.sm)
        # cream: the density shares Smooth's bank and detectors; the sheen has its own small chain
        self.cream = cream_on()
        self.cream_ctl = CreamControl(self.sm) if self.cream else None
        self.sh = SheenDesign(self.sr) if self.cream else None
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
        self.wx1 = [0.0] * n          # weighting filter state (previous input)
        self.wy1 = [0.0] * n          # weighting filter state (previous output)
        self.e1 = self.e2 = self.e3 = 0.0
        self.gr_db = 0.0
        self.c_cur = 1.0
        self.c_inc = 0.0
        self.count = 0                # samples until the next control tick
        self.min_c = 1.0              # diagnostics
        self.aud = [[0.0] * 8 for _ in range(n)]
        self.aud_active = False
        self._smooth_clear()
        self._sheen_clear()
        self._load_coefs(first=True)

    def _sheen_clear(self):
        """The sheen's filters and envelope as they are before they have heard anything."""
        if not self.cream:
            return
        n = self.nch
        sh = self.sh
        self.sh_src = [[0.0] * 6 for _ in range(n)]                       # two high-pass sections, one low-pass
        self.sh_up = [[0.0] * (2 * SH_HB_N) for _ in range(n)]            # all-pass states: x[n-1], y[n-1] each
        self.sh_dn = [[0.0] * (2 * SH_HB_N) for _ in range(n)]
        self.sh_ha = [[0.0] * (2 * len(sh.hil_a)) for _ in range(n)]
        self.sh_hb = [[0.0] * (2 * len(sh.hil_b)) for _ in range(n)]
        self.sh_env = [0.0] * n                                           # squared envelope
        self.sh_ic1 = [[0.0] * n for _ in range(3)]                       # the sheen's own copy of the lift (critique)
        self.sh_ic2 = [[0.0] * n for _ in range(3)]

    def _smooth_clear(self):
        """The Smooth stage as it is before it has heard anything."""
        n = self.nch
        self.sm_ic1 = [[0.0] * n for _ in range(SM_BANDS)]
        self.sm_ic2 = [[0.0] * n for _ in range(SM_BANDS)]
        self.sm_acc = [[0.0] * SM_BANDS for _ in range(n)]     # sum of squares since the last tick
        self.sm_body1 = [0.0] * n
        self.sm_body2 = [0.0] * n
        self.sm_body_acc = [0.0] * n
        self.sm_w = [0.0] * SM_BANDS
        self.sm_w_inc = [0.0] * SM_BANDS
        self.sm_w_tgt = [0.0] * SM_BANDS
        self.sm_active = False
        self.sm_lift = None           # recomputed when the stage wakes up or the sections move
        self.sm_most = None
        self.sm_ctl.reset()
        self.dn_cur = self.dn_tgt = 1.0     # the density's common gain, interpolated like the weights
        self.dn_inc = 0.0
        if self.cream:
            self.cream_ctl.reset()

    def _targets(self):
        g_db = G_MAX_DB * self.s_amt.b
        lo = 2.0 ** self.s_lo.b
        hi = max(2.0 ** self.s_hi.b, MIN_RATIO * lo)
        secs = design_all(self.designer, g_db, lo, hi, self.s_t.b)
        flat = []
        for d in secs:
            flat += [d['g'], d['k'], d['alpha'], d['beta']]
        flat += [self.s_mix.b, self.s_out.b, self.s_dry.b, self.s_depth.b]
        if self.cream:
            flat += list(self.sh.corners(lo))        # [16], [17]: the sheen's source band follows the low edge
            flat += [self.s_amt.b]                   # [18]: the amount, which also scales the sheen (critique)
        return flat

    def _load_coefs(self, first=False):
        tgt = self._targets()
        self.sm_lift = None
        if first:
            self.cur = list(tgt)
            self.inc = [0.0] * len(tgt)
            self.ramping = False
        else:
            self.inc = [(t - c) / self.K for t, c in zip(tgt, self.cur)]
            self.tgt = tgt
            self.ramping = True

    def _control_tick(self):
        # 1) parameter smoothing and (only if something moved) redesign
        was_ramping = self.ramping
        if was_ramping:                     # land exactly on the previous targets
            self.cur = list(self.tgt)
            self.inc = [0.0] * len(self.cur)
            self.ramping = False
        if was_ramping:
            self.sm_lift = None
        smoothers = (self.s_amt, self.s_lo, self.s_hi, self.s_t, self.s_mix, self.s_out, self.s_dry, self.s_depth)
        lift_coefs = list(self.cur[:12])    # the sections as they were at the end of the last period
        if any(s.moving() or s.a != s.target for s in smoothers):
            for s in smoothers:
                s.tick(self.sm_coef)
            self._load_coefs()
        # 2) leveller gain for the next K samples
        level_db = 10.0 * math.log10(self.e3 + 1.0e-20)
        tgt = leveller_static(level_db)
        kk = self.k_att if tgt > self.gr_db else self.k_rel
        self.gr_db += kk * (tgt - self.gr_db)
        if self.gr_db < 1.0e-7 and tgt == 0.0:
            self.gr_db = 0.0
        c_tgt = 10.0 ** (-self.gr_db / 20.0)
        self.c_inc = (c_tgt - self.c_cur) / self.K
        self.c_tgt = c_tgt
        # 2b) Delta's range filters: awake while the dry level is not exactly 1, or is on its way down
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
        # 3) the bank.  With the cream stage it is always awake: the density needs it, and Smooth's
        #    share is scaled by its depth.  The weights are those of  air + sum_k w_k * held_k(air).
        if self.cream:
            self.sm_active = True
            if self.sm_lift is None:
                self.sm_lift, self.sm_most = self.sm.lift(lift_coefs)
                self.sm_lift = [float(v) for v in self.sm_lift]
            scale = 1.0 / (self.nch * self.K)
            power = [scale * sum(self.sm_acc[ch][i] for ch in range(self.nch)) for i in range(SM_BANDS)]
            body = scale * sum(self.sm_body_acc)
            for ch in range(self.nch):
                self.sm_acc[ch] = [0.0] * SM_BANDS
                self.sm_body_acc[ch] = 0.0
            self.sm_w_tgt = self.cream_ctl.tick(power, body, self.sm_lift, self.sm_most, self.s_amt.b, self.s_depth.b,
                                                mix=self.s_mix.b, level=float(np.float32(self.c_tgt)),
                                                smooth_wanted=self.s_depth.target > 0.0)
            self.sm_w_inc = [(t - w) / self.K for t, w in zip(self.sm_w_tgt, self.sm_w)]
            self.dn_tgt = self.cream_ctl.common
            self.dn_inc = (self.dn_tgt - self.dn_cur) / self.K
            return
        # 3') smooth alone: awake while its depth is not exactly zero, or is on its way up from zero
        active = self.cur[15] != 0.0 or (self.ramping and self.tgt[15] != 0.0)
        if not active:
            if self.sm_active:
                self._smooth_clear()
            return
        self.sm_active = True
        if self.sm_lift is None:
            self.sm_lift, self.sm_most = self.sm.lift(lift_coefs)
        scale = 1.0 / (self.nch * self.K)
        power = [scale * sum(self.sm_acc[ch][i] for ch in range(self.nch)) for i in range(SM_BANDS)]
        body = scale * sum(self.sm_body_acc)
        for ch in range(self.nch):
            self.sm_acc[ch] = [0.0] * SM_BANDS
            self.sm_body_acc[ch] = 0.0
        self.sm_w_tgt = self.sm_ctl.tick(power, body, self.sm_lift, self.sm_most)
        self.sm_w_inc = [(t - w) / self.K for t, w in zip(self.sm_w_tgt, self.sm_w)]

    # -- audio --------------------------------------------------------------
    def _sheen_sample(self, ch, xi, g_hp, g_lp, r32):
        """One sample of the sheen for one channel: what is added to the input of the lift."""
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
        return (SH_GAIN * CREAM_AMOUNT) * y

    def process_block(self, x):
        x = np.asarray(x)
        nch, n = x.shape
        assert nch == self.nch
        ft = self.dtype
        xin = [list(map(float, x[c])) for c in range(nch)]
        out = [[0.0] * n for _ in range(nch)]
        K = self.K
        cur = self.cur
        inc = self.inc
        ic1, ic2 = self.ic1, self.ic2
        wb0, wb1, wp = self.wb0, self.wb1, self.wp
        k_rms = self.k_rms
        inv_n = 1.0 / nch
        f32 = (ft == np.float32)
        r32 = (lambda z: float(np.float32(z))) if f32 else (lambda z: z)
        for i in range(n):
            if self.count == 0:
                if self.c_inc != 0.0:
                    self.c_cur = self.c_tgt
                if self.sm_active:
                    self.sm_w = list(self.sm_w_tgt)
                    self.dn_cur = self.dn_tgt
                self._control_tick()
                cur = self.cur
                inc = self.inc
                self.count = K
            self.count -= 1
            if self.ramping:
                for j in range(len(cur)):
                    cur[j] += inc[j]
            self.c_cur += self.c_inc
            c = self.c_cur
            if c < self.min_c:
                self.min_c = c
            mix = cur[12]
            og = cur[13]
            dry = cur[14]
            depth = cur[15]
            if self.sm_active:
                sm = self.sm
                sw = self.sm_w
                for b in range(SM_BANDS):
                    sw[b] += self.sm_w_inc[b]
                self.dn_cur += self.dn_inc
            # bypass crossfade position (raised cosine)
            if self.bypass_pos != self.bypass_target:
                d = self.bypass_step if self.bypass_target > self.bypass_pos else -self.bypass_step
                self.bypass_pos = min(max(self.bypass_pos + d, 0.0), 1.0)
            bp = self.bypass_pos
            bm = 0.0 if bp <= 0.0 else (1.0 if bp >= 1.0 else 0.5 - 0.5 * math.cos(math.pi * bp))
            psum = 0.0
            for ch in range(nch):
                xi = xin[ch][i]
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
                heard = air
                if self.cream:
                    # the sheen: scaled by the amount and divided by the leveller's gain (so that the leveller,
                    # which hears only the lift of the input as today, does not move its level), then through
                    # its own copy of the lift (the lift is linear: this is S(x + q) - (x + q) in two parts)
                    sq = r32(self._sheen_sample(ch, xi, cur[16], cur[17], r32) * cur[18] / c)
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
                if self.sm_active:
                    # the bank on the added signal: band powers for the detector, and the
                    # weighted sum of the bands that is withheld
                    held = 0.0
                    acc = self.sm_acc[ch]
                    for b in range(SM_BANDS):
                        bp = sm.band[b]
                        if bp is None:
                            continue
                        g = bp.g
                        a1c = 1.0 / (1.0 + g * (g + bp.k))
                        v3 = air - self.sm_ic2[b][ch]
                        v1 = r32(a1c * self.sm_ic1[b][ch] + g * a1c * v3)
                        v2 = r32(self.sm_ic2[b][ch] + g * v1)
                        self.sm_ic1[b][ch] = r32(2.0 * v1 - self.sm_ic1[b][ch])
                        self.sm_ic2[b][ch] = r32(2.0 * v2 - self.sm_ic2[b][ch])
                        heard_band = r32(bp.heard[0] * v1 + bp.heard[1] * v3)
                        acc[b] += heard_band * heard_band
                        held += sw[b] * r32(bp.k * v1)
                    # the body filter on the input
                    bp = sm.body
                    g = bp.g
                    a1c = 1.0 / (1.0 + g * (g + bp.k))
                    v3 = xi - self.sm_body2[ch]
                    v1 = r32(a1c * self.sm_body1[ch] + g * a1c * v3)
                    v2 = r32(self.sm_body2[ch] + g * v1)
                    self.sm_body1[ch] = r32(2.0 * v1 - self.sm_body1[ch])
                    self.sm_body2[ch] = r32(2.0 * v2 - self.sm_body2[ch])
                    heard_band = bp.heard[0] * v1 + bp.heard[1] * v3
                    self.sm_body_acc[ch] += heard_band * heard_band
                    if self.cream:
                        air = r32(self.dn_cur * (air + held))   # the weights carry the density and Smooth's depth
                    else:
                        air = r32(air - depth * held)
                        if SM_LEVELLER_HEARS_SMOOTHED:
                            heard = air
                # side chain: weighting, mean square, 3 x one-pole
                wv = wb0 * heard + wb1 * self.wx1[ch] + wp * self.wy1[ch]
                self.wx1[ch] = heard
                self.wy1[ch] = wv
                psum += wv * wv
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
                y = r32((dry * xi + mix * c * air_out) * og)
                if bm >= 1.0:
                    y = xi                      # fully bypassed: bit-exact dry
                elif bm > 0.0:
                    y = r32(y + bm * (xi - y))
                out[ch][i] = y
            p = psum * inv_n
            self.e1 += k_rms * (p - self.e1)
            self.e2 += k_rms * (self.e1 - self.e2)
            self.e3 += k_rms * (self.e2 - self.e3)
        return np.array(out, dtype=np.float64)


# ----------------------------------------------------------------------------- vectorised static path
def _process_static(x, sr, params):
    """Same algorithm as Engine for parameters that do not change (and no bypass)."""
    nch, n = x.shape
    lo, hi = constrain_range(params.get('lowHz', 6000.0), params.get('highHz', 20000.0))
    creme = min(max(float(params.get('creme', 0.4)), 0.0), 1.0)
    mix = min(max(float(params.get('mix', 1.0)), 0.0), 1.0)
    og = 10.0 ** (float(params.get('outputDb', 0.0)) / 20.0)
    dry = 0.0 if params.get('delta', False) else 1.0
    designer = SectionDesigner(sr)
    secs = design_all(designer, G_MAX_DB * creme, lo, hi)
    K = max(1, int(round(sr / CTRL_HZ)))
    cream = cream_on()

    def lift(sig):
        added = np.zeros_like(sig)
        s = sig.copy()
        for d in secs:
            if d['alpha'] == 0.0 and d['beta'] == 0.0:
                continue
            # delta filter: (B - A) / A
            dl = lfilter(d['b'] - d['a'], d['a'], s, axis=1)
            added += dl
            s = s + dl
        return added

    air = lift(x)
    heard = air
    smooth_info = None
    if cream:
        # the leveller hears the lift of the input alone, exactly as without the stage
        c, c_ticks = _leveller_static(heard, sr, K, n, ticks=True)
        # the sheen: scaled by the amount, divided by the leveller's gain (so that the leveller does not move
        # its level) and lifted by the same curve as everything else; at Creme = 0 nothing of it is added
        sheen = sheen_static(x, sr, lo) * (creme / c)
        air = air + lift(sheen)
        air, smooth_info = _cream_static(x, air, sr, secs, K, creme, 1.0 if params.get('smooth', False) else 0.0,
                                         mix=mix, c_ticks=c_ticks)
        smooth_info['sheen'] = sheen
    else:
        if params.get('smooth', False):
            air, smooth_info = _smooth_static(x, air, sr, secs, K)
            if SM_LEVELLER_HEARS_SMOOTHED:
                heard = air
        c = _leveller_static(heard, sr, K, n)
    y = (dry * x + mix * c * air) * og
    info = dict(min_c=float(np.min(c)) if n else 1.0, c=c, air=air)
    if smooth_info is not None:
        info.update(smooth_info)
    return y, info


def _leveller_static(heard, sr, K, n, ticks=False):
    """The leveller's gain per sample for the vectorised path (the same numbers as Engine).  With ticks, also
    the gain each control tick ramps to (tick j: c_t[j + 1])."""
    wb0, wb1, wp = weighting_coeffs(sr)
    wv = lfilter([wb0, wb1], [1.0, -wp], heard, axis=1)
    p = np.mean(wv * wv, axis=0)
    k_rms = 1.0 - math.exp(-1.0 / (LEV_RMS_TAU * sr))
    e = p
    for _ in range(3):
        e = lfilter([k_rms], [1.0, -(1.0 - k_rms)], e)
    k_att = 1.0 - math.exp(-K / (LEV_ATT_TAU * sr))
    k_rel = 1.0 - math.exp(-K / (LEV_REL_TAU * sr))
    nt = (n + K - 1) // K
    c_t = np.ones(nt + 1)
    if np.max(e) > 10.0 ** ((LEV_THRESH_DB - 0.5 * LEV_KNEE_DB) / 10.0):
        gr = 0.0
        for j in range(nt):
            env = e[j * K - 1] if j > 0 else 0.0
            tgt = leveller_static(10.0 * math.log10(env + 1.0e-20))
            gr += (k_att if tgt > gr else k_rel) * (tgt - gr)
            if gr < 1.0e-7 and tgt == 0.0:
                gr = 0.0
            c_t[j + 1] = 10.0 ** (-gr / 20.0)
    idx = np.arange(n)
    j = idx // K
    frac = (idx % K + 1) / K
    c = c_t[j] + (c_t[j + 1] - c_t[j]) * frac
    return (c, c_t) if ticks else c


def _smooth_static(x, air, sr, secs, K):
    """The Smooth stage for parameters that do not change, with Smooth on from the start:
    the same numbers as Engine, with the filters vectorised.  Returns the smoothed added
    signal and what the stage did (band signals, w per tick and per sample)."""
    nch, n = air.shape
    de = SmoothDesign(sr)
    ctl = SmoothControl(de)
    coefs = []
    for d in secs:
        coefs += [d['g'], d['k'], d['alpha'], d['beta']]
    lift, most = de.lift(coefs)
    bands = np.zeros((SM_BANDS, nch, n))            # what could be withheld
    heard = np.zeros((SM_BANDS, nch, n))            # what the detector hears
    for i in range(SM_BANDS):
        if de.on[i]:
            b, a = de.band[i].held_biquad()
            bands[i] = lfilter(b, a, air, axis=1)
            b, a = de.band[i].heard_biquad()
            heard[i] = lfilter(b, a, air, axis=1)
    b, a = de.body.heard_biquad()
    body = lfilter(b, a, x, axis=1)
    nt = (n + K - 1) // K                       # control ticks at samples 0, K, 2K, ...
    whole = (n // K) * K
    # mean square over each control period and over the channels; tick j hears period j - 1
    power = np.zeros((nt + 1, SM_BANDS))
    body_power = np.zeros(nt + 1)
    if whole:
        periods = (heard[:, :, :whole] ** 2).reshape(SM_BANDS, nch, whole // K, K)
        power[1:1 + whole // K] = periods.mean(axis=(1, 3)).T
        body_power[1:1 + whole // K] = (body[:, :whole] ** 2).reshape(nch, whole // K, K).mean(axis=(0, 2))
    w_t = np.zeros((nt + 1, SM_BANDS))
    prominence = np.zeros((nt, SM_BANDS))
    brightness = np.zeros((nt, SM_BANDS))
    wanted = np.zeros((nt, SM_BANDS))
    for j in range(nt):
        w_t[j + 1] = ctl.tick(power[j], body_power[j], lift, most)
        prominence[j] = ctl.prominence
        brightness[j] = ctl.brightness
        wanted[j] = ctl.depth
    idx = np.arange(n)
    j = idx // K
    frac = (idx % K + 1) / K
    w = w_t[j] + (w_t[j + 1] - w_t[j]) * frac[:, None]        # (n, bands)
    held = np.einsum('nb,bcn->cn', w, bands)
    return air - held, dict(bands=bands, heard=heard, w=w, w_ticks=w_t[1:], prominence=prominence, brightness=brightness,
                            depth=wanted, lift=lift, most=most, raw_air=air, design=de)


def _cream_static(x, air, sr, secs, K, creme, smooth_depth, mix=1.0, c_ticks=None):
    """The cream stage's bank for parameters that do not change: the same numbers as Engine, with
    the filters vectorised.  air already holds the sheen.  Returns the added signal after the
    density (and Smooth, when smooth_depth is 1) and what the stage did."""
    nch, n = air.shape
    de = SmoothDesign(sr)
    ctl = CreamControl(de)
    coefs = []
    for d in secs:
        coefs += [d['g'], d['k'], d['alpha'], d['beta']]
    lift, most = de.lift(coefs)
    bands = np.zeros((SM_BANDS, nch, n))            # each band's part of the added signal
    heard = np.zeros((SM_BANDS, nch, n))            # what the detector hears
    for i in range(SM_BANDS):
        if de.on[i]:
            b, a = de.band[i].held_biquad()
            bands[i] = lfilter(b, a, air, axis=1)
            b, a = de.band[i].heard_biquad()
            heard[i] = lfilter(b, a, air, axis=1)
    b, a = de.body.heard_biquad()
    body = lfilter(b, a, x, axis=1)
    nt = (n + K - 1) // K                       # control ticks at samples 0, K, 2K, ...
    whole = (n // K) * K
    power = np.zeros((nt + 1, SM_BANDS))
    body_power = np.zeros(nt + 1)
    if whole:
        periods = (heard[:, :, :whole] ** 2).reshape(SM_BANDS, nch, whole // K, K)
        power[1:1 + whole // K] = periods.mean(axis=(1, 3)).T
        body_power[1:1 + whole // K] = (body[:, :whole] ** 2).reshape(nch, whole // K, K).mean(axis=(0, 2))
    w_t = np.zeros((nt + 1, SM_BANDS))
    c_t = np.ones(nt + 1)
    m_t = np.ones((nt, SM_BANDS))
    gain_t = np.ones((nt, SM_BANDS))
    over = np.zeros((nt, SM_BANDS))
    under_now = np.zeros((nt, SM_BANDS))
    under_prog = np.zeros((nt, SM_BANDS))
    depth = np.zeros((nt, SM_BANDS))
    conf = np.ones((nt, SM_BANDS))
    above_own = np.zeros((nt, SM_BANDS))
    power_l = power.tolist()
    body_l = body_power.tolist()
    lift_l = [float(v) for v in lift]
    for j in range(nt):
        level = float(np.float32(c_ticks[j + 1])) if c_ticks is not None else 1.0
        w_t[j + 1] = ctl.tick(power_l[j], body_l[j], lift_l, most, creme, smooth_depth, mix=mix, level=level)
        c_t[j + 1] = ctl.common
        m_t[j] = ctl.m
        gain_t[j] = ctl.gain
        over[j] = ctl.over
        under_now[j] = ctl.under_now
        under_prog[j] = ctl.under_prog
        depth[j] = ctl.withheld
        conf[j] = ctl.conf
        above_own[j] = ctl.above_own
    idx = np.arange(n)
    j = idx // K
    frac = (idx % K + 1) / K
    w = w_t[j] + (w_t[j + 1] - w_t[j]) * frac[:, None]        # (n, bands)
    common = c_t[j] + (c_t[j + 1] - c_t[j]) * frac
    extra = np.einsum('nb,bcn->cn', w, bands)
    return common * (air + extra), dict(bands=bands, heard=heard, w=w, w_ticks=w_t[1:], common=c_t[1:], m=m_t, gain=gain_t, over=over,
                             under_now=under_now, under_prog=under_prog, depth=depth, lift=lift, most=most,
                             raw_air=air, design=de, conf=conf, above_own=above_own)


def process(x, sr, params, engine_path=False, return_info=False):
    """Whole chain.  x: (channels, samples).  Latency: 0 samples at every sample rate."""
    x = np.asarray(x, dtype=np.float64)
    mono = (x.ndim == 1)
    if mono:
        x = x[None, :]
    if engine_path or params.get('bypass', False) or params.get('delta', False):   # Delta's range filters live in the Engine
        eng = Engine(sr, x.shape[0])
        eng.set_params(params, snap=True)
        y = eng.process_block(x)
        info = dict(min_c=eng.min_c)
    else:
        y, info = _process_static(x, sr, params)
    if mono:
        y = y[0]
    return (y, info) if return_info else y


LATENCY_SAMPLES = 0     # at every sample rate


if __name__ == "__main__":
    sr = 48000
    f = np.array([1000, 3000, 6000, 10000, 16000, 20000.0])
    des = SectionDesigner(sr)
    for cr in (0.25, 0.5, 0.75, 1.0):
        h = 20 * np.log10(np.abs(digital_response(des, cr, 6000, 20000, f)))
        print("creme %.2f :" % cr, " ".join("%7.2f" % v for v in h))
