#!/usr/bin/env python3
"""
Creme -- "mastering-grade transparency" DSP prototype  (design: transparent)
============================================================================

Self-contained reference implementation (numpy + scipy only).

    y = process(x, sr, params)

    x       float array, shape (channels, samples)   (a 1-D array is treated as mono)
    sr      sample rate in Hz (44.1 k .. 192 k)
    params  dict:  creme (0..1), lowHz, highHz, mix (0..1), outputDb
            optional: bypass (bool), delta (bool: output only what is added, without the dry signal)

LATENCY: 0 samples at every sample rate (LATENCY_SAMPLES).  The dry path needs no delay.

The chain (zero latency, minimum phase, everything in parallel with the dry signal):

    air   = S3(S2(S1(x))) - x          three analog-matched ("decramped") TPT-SVF sections,
                                        each computed in delta form (y = x + alpha*hp + beta*bp),
                                        so `air` is exactly 0 at Creme = 0 and never formed by
                                        subtracting two nearly equal signals
    c     = leveller(air)               slow, channel-linked, feed-forward soft 2:1 "air leveller"
                                        acting on the ADDED signal only (c = 1 below its knee,
                                        0.5 <= c <= 1 always)
    y     = (dry * x + mix * c * air) * outGain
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

Two code paths produce the same result:
  * Engine.process_block()  -- the real-time algorithm, sample by sample, with parameter
                               smoothing and per-sample coefficient interpolation
  * process()               -- uses the Engine for anything time-varying (or engine_path=True),
                               and an equivalent vectorised path (scipy lfilter) when all
                               parameters are static (agreement ~1e-13, see measure.py)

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
        self.bypass_target = 0.0
        self.bypass_pos = 0.0
        self.bypass_step = 1.0 / max(1.0, BYPASS_MS * 0.001 * self.sr)
        # leveller
        self.wb0, self.wb1, self.wp = weighting_coeffs(self.sr)
        self.k_rms = 1.0 - math.exp(-1.0 / (LEV_RMS_TAU * self.sr))
        self.k_att = 1.0 - math.exp(-self.K / (LEV_ATT_TAU * self.sr))
        self.k_rel = 1.0 - math.exp(-self.K / (LEV_REL_TAU * self.sr))
        self.reset()

    # -- parameters ---------------------------------------------------------
    def set_params(self, params, snap=False):
        lo, hi = constrain_range(params.get('lowHz', 6000.0), params.get('highHz', 20000.0))
        vals = (min(max(float(params.get('creme', 0.4)), 0.0), 1.0), math.log2(lo), math.log2(hi),
                closure(hi),
                min(max(float(params.get('mix', 1.0)), 0.0), 1.0), 10.0 ** (float(params.get('outputDb', 0.0)) / 20.0),
                0.0 if params.get('delta', False) else 1.0)
        for s, v in zip((self.s_amt, self.s_lo, self.s_hi, self.s_t, self.s_mix, self.s_out, self.s_dry), vals):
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
        self._load_coefs(first=True)

    def _targets(self):
        g_db = G_MAX_DB * self.s_amt.b
        lo = 2.0 ** self.s_lo.b
        hi = max(2.0 ** self.s_hi.b, MIN_RATIO * lo)
        secs = design_all(self.designer, g_db, lo, hi, self.s_t.b)
        flat = []
        for d in secs:
            flat += [d['g'], d['k'], d['alpha'], d['beta']]
        flat += [self.s_mix.b, self.s_out.b, self.s_dry.b]
        return flat

    def _load_coefs(self, first=False):
        tgt = self._targets()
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
        smoothers = (self.s_amt, self.s_lo, self.s_hi, self.s_t, self.s_mix, self.s_out, self.s_dry)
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
                # side chain: weighting, mean square, 3 x one-pole
                wv = wb0 * air + wb1 * self.wx1[ch] + wp * self.wy1[ch]
                self.wx1[ch] = air
                self.wy1[ch] = wv
                psum += wv * wv
                y = r32((dry * xi + mix * c * air) * og)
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
    # side chain
    wb0, wb1, wp = weighting_coeffs(sr)
    wv = lfilter([wb0, wb1], [1.0, -wp], air, axis=1)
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
    return y, dict(min_c=float(np.min(c)) if n else 1.0, c=c, air=air)


def process(x, sr, params, engine_path=False, return_info=False):
    """Whole chain.  x: (channels, samples).  Latency: 0 samples at every sample rate."""
    x = np.asarray(x, dtype=np.float64)
    mono = (x.ndim == 1)
    if mono:
        x = x[None, :]
    if engine_path or params.get('bypass', False):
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
