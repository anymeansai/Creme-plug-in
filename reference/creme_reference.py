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
    wm = 2.0 * math.pi * LEV_WEIGHT_FM / sr
    n_dc = (1.0 - p) ** 2
    ha2 = 1.0 / (1.0 + (LEV_WEIGHT_FM / LEV_WEIGHT_HZ) ** 2)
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
        power = self.weights @ (np.abs(added(self.grid_tan)) ** 2)
        most = [0.0] * SM_BANDS
        for i, a in enumerate(added(self.centre_tan)):
            if self.on[i]:
                most[i] = min(SM_MAX, _most_withheld(abs(a), a.real, a.imag))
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
        self.depth = [0.0] * n          # how much of the lift to withhold on each band's centre
        self.prominence = [0.0] * n     # diagnostics
        self.brightness = [0.0] * n

    def tick(self, power, body_power, lift, most):
        """power[i]: mean square of band i over the last control period (mean over channels);
        body_power: the same for the body filter; lift[i], most[i]: from SmoothDesign.lift().
        Returns the withheld amounts w[i] for the coming period."""
        de = self.de
        n = SM_BANDS
        lev = self.level
        for i in range(n):
            if de.on[i]:
                target = power[i] / lift[i] if lift[i] > 1.0e-30 else 0.0
                lev[i] += de.k_det * (target - lev[i])
        self.body_level += de.k_det * (body_power / de.body_ref - self.body_level)
        if self.body_level > self.body:
            self.body = self.body_level
        else:
            self.body += de.k_body_rel * (self.body_level - self.body)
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
        self._load_coefs(first=True)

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

    def _targets(self):
        g_db = G_MAX_DB * self.s_amt.b
        lo = 2.0 ** self.s_lo.b
        hi = max(2.0 ** self.s_hi.b, MIN_RATIO * lo)
        secs = design_all(self.designer, g_db, lo, hi, self.s_t.b)
        flat = []
        for d in secs:
            flat += [d['g'], d['k'], d['alpha'], d['beta']]
        flat += [self.s_mix.b, self.s_out.b, self.s_dry.b, self.s_depth.b]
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
        # 3) smooth: awake while its depth is not exactly zero, or is on its way up from zero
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
    air = np.zeros_like(x)
    s = x.copy()
    for d in secs:
        if d['alpha'] == 0.0 and d['beta'] == 0.0:
            continue
        # delta filter: (B - A) / A
        dl = lfilter(d['b'] - d['a'], d['a'], s, axis=1)
        air += dl
        s = s + dl
    heard = air
    smooth_info = None
    if params.get('smooth', False):
        air, smooth_info = _smooth_static(x, air, sr, secs, K)
        if SM_LEVELLER_HEARS_SMOOTHED:
            heard = air
    # side chain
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
    y = (dry * x + mix * c * air) * og
    info = dict(min_c=float(np.min(c)) if n else 1.0, c=c, air=air)
    if smooth_info is not None:
        info.update(smooth_info)
    return y, info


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
