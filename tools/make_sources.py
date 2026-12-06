#!/usr/bin/env python3
"""Generate Plume's eight factory source samples and their measurement sheet.

Everything is synthesised here (additive, formant, modal, FM and filtered-noise synthesis) with
fixed seeds, so a rerun writes byte-identical files. Each render returns a seamless loop:
event sources wrap their tails onto the start, sustained sources cross-fade their tail into the
head, and every effect after that (reverb, delay, EQ, high-pass) runs as a circular filter.

Run: .venv/bin/python -I tools/make_sources.py
"""

from pathlib import Path

import numpy as np
from scipy import signal
from scipy.io import wavfile

SR = 44100
PEAK_DBFS = -1.0
FULL_SCALE = 32768.0
C3 = 440.0 * 2.0 ** (-21 / 12)  # 130.81 Hz, Plume's root
CTRL = 32  # control-rate decimation for per-partial gains
WORKSPACE = Path(__file__).resolve().parents[1]
OUT_DIR = WORKSPACE / "plugins" / "Plume" / "Content" / "Sources"
AUDITION = WORKSPACE / "renders" / "sources-audition.wav"
NOTE_NAMES = ("C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B")


# ---------------------------------------------------------------- building blocks

def hz(note):
    """Plume's note numbers: 60 is C3 = 130.81 Hz."""
    return C3 * 2.0 ** ((np.asarray(note, dtype=float) - 60.0) / 12.0)


def cents(c):
    return 2.0 ** (np.asarray(c, dtype=float) / 1200.0)


def raised(u):
    return 0.5 - 0.5 * np.cos(np.pi * np.clip(u, 0.0, 1.0))


def keyframes(t, times, values):
    """Cosine-smoothed curve through (times, values); flat outside the keyframes."""
    times = np.asarray(times, dtype=float)
    values = np.asarray(values, dtype=float)
    i = np.clip(np.searchsorted(times, t, side="right") - 1, 0, len(times) - 2)
    u = (t - times[i]) / (times[i + 1] - times[i])
    return values[i] + (values[i + 1] - values[i]) * raised(u)


def wander(rng, t, rate):
    """Smooth random curve in -1..1 over the times t, with about `rate` turns per second."""
    k = int(np.ceil((t[-1] - t[0]) * rate)) + 2
    return keyframes((t - t[0]) * rate, np.arange(k), rng.uniform(-1.0, 1.0, k))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x))))


def lp(f, fc, order=1):
    return 1.0 / np.sqrt(1.0 + (f / fc) ** (2 * order))


def hp(f, fc, order=1):
    return 1.0 / np.sqrt(1.0 + (fc / np.maximum(f, 1e-3)) ** (2 * order))


def bandpass(f, fc, q):
    f = np.maximum(f, 1e-3)
    return 1.0 / np.sqrt(1.0 + (q * (f / fc - fc / f)) ** 2)


def ctrl_points(m):
    return np.unique(np.r_[np.arange(0, m, CTRL), m - 1])


def harmonics(freq, gain, fmax, rng):
    """Band-limited harmonic sum on the instantaneous fundamental `freq` (Hz per sample).

    gain(h, fh) gives harmonic h's amplitude at the control points, where fh is its frequency.
    Partials fade out between 0.8 and 1.0 x fmax, so nothing ever reaches Nyquist.
    """
    m = len(freq)
    ci = ctrl_points(m)
    fc = freq[ci]
    phase = 2.0 * np.pi * np.cumsum(freq) / SR
    idx = np.arange(m, dtype=float)
    out = np.zeros(m)
    for h in range(1, int(fmax / fc.min()) + 1):
        fh = h * fc
        g = np.broadcast_to(gain(h, fh) * (1.0 - raised((fh - 0.8 * fmax) / (0.2 * fmax))), fh.shape)
        if np.max(np.abs(g)) < 1e-6:
            continue
        out += np.interp(idx, ci, g) * np.sin(h * phase + rng.uniform(0.0, 2.0 * np.pi))
    return out


def decaying(t, f, tau, rng):
    return np.exp(-t / tau) * np.sin(2.0 * np.pi * f * t + rng.uniform(0.0, 2.0 * np.pi))


class Ring:
    """An n-sample loop: whatever is added past the end wraps to the start."""

    def __init__(self, n):
        self.buf = np.zeros(n)

    def add(self, x, start_s):
        n = len(self.buf)
        pos, at = 0, int(round(start_s * SR)) % n
        while pos < len(x):
            k = min(len(x) - pos, n - at)
            self.buf[at:at + k] += x[pos:pos + k]
            pos, at = pos + k, 0


def loop(x, n, xf):
    """n-sample loop from x (len >= n + xf): the xf samples past n cross-fade into the head."""
    u = np.arange(xf) / xf
    y = x[:n].copy()
    y[:xf] = x[:xf] * np.sin(0.5 * np.pi * u) + x[n:n + xf] * np.cos(0.5 * np.pi * u)
    return y


def bins(n):
    return np.fft.rfftfreq(n, 1.0 / SR)


def circ(x, response):
    """Steady-state output of a linear filter for the periodic signal x (exact for loops)."""
    return np.fft.irfft(np.fft.rfft(x) * response, len(x))


def sos_resp(sos, n):
    return signal.freqz_sos(sos, worN=bins(n), fs=SR)[1]


def peaking(fc, gain_db, q):
    a = 10.0 ** (gain_db / 40.0)
    w = 2.0 * np.pi * fc / SR
    alpha = np.sin(w) / (2.0 * q)
    b0, b1, b2 = 1.0 + alpha * a, -2.0 * np.cos(w), 1.0 - alpha * a
    a0, a1, a2 = 1.0 + alpha / a, -2.0 * np.cos(w), 1.0 - alpha / a
    return np.array([b0, b1, b2, a0, a1, a2]) / a0


def spectral_shape(x, gain, nper=2048):
    """Time-varying EQ: gain(frame_times_s, freqs_hz) -> (freqs, frames) magnitude."""
    f, t, z = signal.stft(x, SR, nperseg=nper, noverlap=nper * 3 // 4)
    return signal.istft(z * gain(t, f), SR, nperseg=nper, noverlap=nper * 3 // 4)[1][:len(x)]


def shaped_noise(rng, m, gain, nper=2048):
    return spectral_shape(rng.standard_normal(m), gain, nper)


def room(rng, rt_low, rt_high, predelay=0.015, lowcut=180.0):
    """Unit-energy room impulse response: noise with a frequency-dependent exponential decay."""
    m = int(1.3 * max(rt_low, rt_high) * SR)
    f, t, z = signal.stft(rng.standard_normal(m), SR, nperseg=1024, noverlap=768)
    w = np.clip(np.log(np.maximum(f, 1.0) / 300.0) / np.log(12000.0 / 300.0), 0.0, 1.0)
    rt = rt_low * (rt_high / rt_low) ** w
    g = np.exp(-6.908 * t[None, :] / rt[:, None]) * hp(f, lowcut, 2)[:, None]
    ir = signal.istft(z * g, SR, nperseg=1024, noverlap=768)[1][:m]
    ir = np.r_[np.zeros(int(predelay * SR)), ir * raised(np.arange(m) / (0.012 * SR))]
    return ir / np.sqrt(np.sum(ir ** 2))


def reverb(x, rng, rt_low, rt_high, wet):
    n = len(x)
    ir = room(rng, rt_low, rt_high)
    folded = np.zeros(n)
    for i in range(0, len(ir), n):
        seg = ir[i:i + n]
        folded[:len(seg)] += seg
    return x + wet * circ(x, np.fft.rfft(folded))


# ---------------------------------------------------------------- aurora: formant choir

VOWELS = {  # vowel -> (formant Hz, bandwidth Hz), five formants
    "tenor": {
        "a": ((650, 1080, 2650, 2900, 3250), (80, 90, 120, 130, 140)),
        "e": ((400, 1700, 2600, 3200, 3580), (70, 80, 100, 120, 120)),
        "o": ((400, 800, 2600, 2800, 3000), (40, 80, 100, 120, 120)),
        "u": ((350, 600, 2700, 2900, 3300), (40, 60, 100, 120, 120)),
    },
    "alto": {
        "a": ((800, 1150, 2800, 3500, 4950), (80, 90, 120, 130, 140)),
        "e": ((400, 1600, 2700, 3300, 4950), (60, 80, 120, 150, 200)),
        "o": ((450, 800, 2830, 3500, 4950), (70, 80, 100, 130, 135)),
        "u": ((325, 700, 2530, 3500, 4950), (50, 60, 170, 180, 200)),
    },
}
VOWEL_PATH = "oaeaouoao"
CHOIR = ((60, "tenor", 1.0), (67, "tenor", 0.75), (74, "alto", 0.5), (76, "alto", 0.55), (83, "alto", 0.35))


def vowel_track(times, table, key_t):
    vowels = [VOWELS[table][v] for v in VOWEL_PATH]
    formants = [np.exp(keyframes(times, key_t, np.log([v[0][k] for v in vowels]))) for k in range(5)]
    widths = [keyframes(times, key_t, [1.6 * v[1][k] for v in vowels]) for k in range(5)]
    return formants, widths


def tract(f, formants, widths):
    """Cascade (all-pole) vocal tract magnitude: unity at DC, a resonance per formant."""
    g = 1.0
    for fk, bk in zip(formants, widths):
        r = f / fk
        g = g / np.sqrt((1.0 - r * r) ** 2 + (r * bk / fk) ** 2)
    return g


def render_aurora(rng, n):
    pre, xf = int(2.0 * SR), int(2.0 * SR)
    m = n + pre + xf
    t = np.arange(m) / SR - pre / SR
    tc = t[ctrl_points(m)]
    key_t = np.linspace(t[0], t[-1], len(VOWEL_PATH))
    voiced = np.zeros(m)
    for s, (note, table, level) in enumerate(CHOIR):
        formants, widths = vowel_track(tc, table, key_t + 0.45 * s - 0.9)
        for singer in range(3):
            fv = [fk * (1.0 + 0.035 * (singer - 1)) for fk in formants]
            tilt = 1.05 + 0.15 * wander(rng, tc, 0.12)
            rate = rng.uniform(4.7, 5.6) * (1.0 + 0.06 * wander(rng, t, 0.3))
            vibrato = rng.uniform(10, 20) * np.sin(2 * np.pi * np.cumsum(rate) / SR + rng.uniform(0, 2 * np.pi))
            pitch = rng.normal(0, 7) + vibrato + 4 * wander(rng, t, 0.25) + 2 * wander(rng, t, 15)
            amp = level * (0.72 + 0.28 * wander(rng, t, 0.15))

            def gain(h, fh, fv=fv, widths=widths, tilt=tilt):
                return h ** -tilt * tract(fh, fv, widths)

            voiced += amp * harmonics(hz(note) * cents(pitch), gain, 9000, rng)

    def breath_gain(tf, f):
        formants, widths = vowel_track(tf + t[0], "alto", key_t)
        g = tract(f[:, None], [fk[None, :] for fk in formants], [bk[None, :] for bk in widths])
        air = 0.05 * hp(f, 4000, 2) * lp(f, 10000, 2)
        return (g * hp(f, 400)[:, None] + air[:, None]) * (0.75 + 0.25 * wander(rng, tf, 0.3))[None, :]

    breath = shaped_noise(rng, m, breath_gain)
    x = voiced + 0.12 * rms(voiced) / rms(breath) * breath
    return reverb(loop(x[pre:], n, xf), rng, 3.4, 1.8, 0.55)


# ---------------------------------------------------------------- glass: bowed and struck glass

GLOCK = ((1.0, 1.0), (2.756, 0.35), (5.404, 0.12), (8.933, 0.05))
WINE = ((1.0, 1.0), (2.32, 0.3), (4.25, 0.1), (6.63, 0.04))
BELL = ((0.5, 0.45), (1.0, 0.7), (1.19, 0.45), (1.5, 0.25), (2.0, 1.0), (2.51, 0.3), (2.66, 0.25),
        (3.01, 0.2), (4.17, 0.12), (5.43, 0.06))
STRIKE_KINDS = {"glock": (GLOCK, 9000.0), "wine": (WINE, 7000.0), "bell": (BELL, 5000.0)}
BOWED = ((0.0, 72, 6.0, 0.8), (0.5, 79, 5.2, 0.55), (1.5, 88, 4.5, 0.32), (3.4, 86, 4.0, 0.25),
         (4.9, 84, 5.5, 0.45), (5.6, 76, 5.0, 0.4), (7.2, 72, 5.4, 0.8), (8.1, 91, 4.2, 0.22))
STRIKES = ((0.9, 72, "bell", 0.35, 3.5), (3.0, 96, "glock", 0.5, 2.5), (3.22, 91, "glock", 0.4, 2.5),
           (3.45, 100, "glock", 0.35, 2.2), (3.85, 98, "glock", 0.32, 2.2), (4.25, 96, "wine", 0.45, 3.5),
           (4.5, 93, "wine", 0.32, 3.5), (5.0, 72, "bell", 0.55, 3.8), (5.55, 103, "glock", 0.22, 2.0),
           (8.6, 79, "bell", 0.4, 3.5), (9.3, 88, "wine", 0.3, 3.5))
TICK_HP = signal.butter(2, 3000, btype="highpass", fs=SR, output="sos")


def struck(rng, f0, modes, tau0, corner):
    """Modal strike: each mode is a slightly split doublet, so it shimmers as it decays."""
    dur = min(7.5 * tau0, 9.0)
    m = int(dur * SR)
    t = np.arange(m) / SR
    out = np.zeros(m)
    for ratio, amp in modes:
        f = f0 * ratio
        if f > 16000:
            continue
        tau = tau0 * ratio ** -0.6
        split = rng.uniform(0.3, 2.0) * np.sqrt(ratio)
        bal = rng.uniform(0.3, 0.7)
        a = amp / (1.0 + (f / corner) ** 2)
        out += a * (bal * decaying(t, f - split / 2, tau, rng) + (1 - bal) * decaying(t, f + split / 2, tau, rng))
    k = int(0.004 * SR)
    out[:k] += 0.08 * signal.sosfilt(TICK_HP, rng.standard_normal(k)) * np.hanning(k)
    return out * raised(t / 0.0015) * raised((dur - t) / 1.5)


def bowed(rng, f0, dur, amp):
    """Glass harmonica: near-pure tone, beating mode doublets, friction flutter and a little rub noise."""
    m = int(dur * SR)
    t = np.arange(m) / SR
    env = raised(t / rng.uniform(0.5, 1.0)) * raised((dur - t) / rng.uniform(1.2, 2.0))
    env *= 1.0 + 0.1 * wander(rng, t, 1.7)
    phase = 2 * np.pi * np.cumsum(f0 * cents(2.0 * wander(rng, t, 0.3))) / SR
    tone = np.zeros(m)
    for ratio, a in ((1.0, 1.0), (2.0, 0.05), (2.32, 0.04), (3.0, 0.02), (4.25, 0.012)):
        if f0 * ratio > 16000:
            continue
        beat = 0.75 + 0.25 * np.cos(2 * np.pi * rng.uniform(0.4, 1.6) * np.sqrt(ratio) * t + rng.uniform(0, 2 * np.pi))
        tone += a * beat * np.sin(ratio * phase + rng.uniform(0, 2 * np.pi))

    def rub_gain(tf, f):
        return np.repeat((bandpass(f, f0, 25) + 0.15 * bandpass(f, 4 * f0, 3))[:, None], len(tf), axis=1)

    rub = shaped_noise(rng, m, rub_gain)
    return amp * env * (tone + 0.03 * rms(tone) / rms(rub) * rub)


def render_glass(rng, n):
    ring = Ring(n)
    for start, note, dur, amp in BOWED:
        ring.add(bowed(rng, hz(note), dur, amp), start)
    for start, note, kind, amp, tau0 in STRIKES:
        modes, corner = STRIKE_KINDS[kind]
        ring.add(amp * struck(rng, hz(note), modes, tau0, corner), start)
    return reverb(ring.buf, rng, 4.0, 2.4, 0.6)


# ---------------------------------------------------------------- strings: ensemble swell

STRING_VOICES = ((60, 60, 1.0), (67, 68, 0.8), (72, 72, 0.7), (76, 75, 0.65), (79, 80, 0.6))  # C -> Ab/C
BODY = np.array([peaking(250, 4.0, 1.4), peaking(480, 2.5, 2.0), peaking(1100, -2.0, 1.5),
                 peaking(2600, 3.5, 1.2), peaking(5000, -3.0, 0.8)])


def render_strings(rng, n):
    pre, xf = int(1.0 * SR), int(1.5 * SR)
    m = n + pre + xf
    t = np.arange(m) / SR - pre / SR
    T = n / SR
    tc = t[ctrl_points(m)]
    arc = ((0.0, 0.86 * T, T), (0.0, 1.0, 0.0))
    swell = keyframes(t, *arc)
    bright = 650.0 * (8000.0 / 650.0) ** keyframes(tc, *arc)
    change = T / 2
    out = np.zeros(m)
    for low, high, level in STRING_VOICES:
        for _ in range(4):
            start, glide = change + rng.uniform(-0.05, 0.1), rng.uniform(0.15, 0.3)
            note = low + (high - low) * raised((t - start) / glide)
            rate = rng.uniform(5.0, 6.0) * (1.0 + 0.05 * wander(rng, t, 0.4))
            depth = (5.0 + 13.0 * swell) * rng.uniform(0.7, 1.2)
            vibrato = depth * np.sin(2 * np.pi * np.cumsum(rate) / SR + rng.uniform(0, 2 * np.pi))
            pitch = rng.normal(0, 7) + vibrato + 3 * wander(rng, t, 0.3)
            bow = (1.0 + 0.06 * wander(rng, t, 7)) * (1.0 - 0.3 * np.exp(-(((t - start) / 0.09) ** 2)))

            def gain(h, fh):
                return lp(fh, bright, 2) / h

            out += level * bow * harmonics(hz(note) * cents(pitch), gain, 12000, rng)
    out *= 10.0 ** ((-12.0 + 12.0 * swell) / 20.0)

    def rosin_gain(tf, f):
        level = keyframes(tf + t[0], *arc)
        cut = 650.0 * (8000.0 / 650.0) ** level
        return hp(f, 1500, 2)[:, None] * lp(f[:, None], 1.2 * cut[None, :], 2) * level[None, :]

    rosin = shaped_noise(rng, m, rosin_gain)
    x = out + 0.04 * rms(out) / rms(rosin) * rosin
    x = loop(x[pre:], n, xf)
    x = circ(x, sos_resp(BODY, n) * sos_resp(signal.butter(2, 10000, fs=SR, output="sos"), n))
    return reverb(x, rng, 2.8, 1.5, 0.4)


# ---------------------------------------------------------------- mallets: marimba and kalimba

PENTATONIC = (60, 62, 64, 67, 69, 72, 74, 76, 79, 81, 84)  # C3..C5
HIT_PROB = (1.0, 0.35, 0.7, 0.45, 0.9, 0.35, 0.75, 0.5, 0.95, 0.4, 0.7, 0.45, 0.85, 0.5, 0.7, 0.6)
KNOCK_BP = signal.butter(2, (600, 3000), btype="bandpass", fs=SR, output="sos")


def marimba(rng, f0, vel):
    """Tuned bar: modes at 1 : 4 : 9.2 with mallet-hardness roll-off and a wooden knock."""
    tau1 = 0.22 + 0.8 * C3 / f0
    dur = min(5.0 * tau1 + 0.05, 4.0)
    m = int(dur * SR)
    t = np.arange(m) / SR
    corner = 2500.0 + 7000.0 * vel
    out = np.zeros(m)
    for ratio, amp, life in ((1.0, 1.0, 1.0), (3.99, 0.45, 0.22), (9.15, 0.18, 0.08)):
        f = f0 * ratio
        if f < 16000:
            out += amp / (1.0 + (f / corner) ** 2) * np.exp(-t / (tau1 * life)) * np.sin(2 * np.pi * f * t)
    k = int(0.005 * SR)
    out[:k] += 0.12 * vel * signal.sosfilt(KNOCK_BP, rng.standard_normal(k)) * np.hanning(k)
    return vel * out * raised(t / 0.0006) * raised((dur - t) / 0.02)


def kalimba(rng, f0, vel):
    """Steel tine: long fundamental, a bright 5.9x overtone, small pitch drop and a box thump."""
    tau1 = 1.3 * (2 * C3 / f0) ** 0.5
    dur = min(5.0 * tau1, 6.0)
    m = int(dur * SR)
    t = np.arange(m) / SR
    phase = 2 * np.pi * np.cumsum(f0 * (1.0 + 0.006 * np.exp(-t / 0.03))) / SR
    out = np.sin(phase) * np.exp(-t / tau1)
    out += 0.28 * vel * np.sin(5.93 * phase) * np.exp(-t / 0.18)
    out += 0.06 * vel * np.sin(13.4 * phase) * np.exp(-t / 0.05) * (13.4 * f0 < 16000)
    out += 0.25 * np.sin(2 * np.pi * 190.0 * t) * np.exp(-t / 0.06)
    return vel * out * raised(t / 0.0008) * raised((dur - t) / 0.05)


def render_mallets(rng, n):
    ring = Ring(n)
    step = 0.125  # 16ths at 120 bpm; the loop is 4 bars
    idx = 5
    for s in range(64):
        pos, bar = s % 16, s // 16
        t0 = s * step
        if pos == 0 and bar % 2 == 0:
            idx = int(rng.choice((0, 5)))
        if rng.random() < HIT_PROB[pos]:
            idx = int(np.clip(idx + rng.choice((-3, -2, -1, -1, 1, 1, 2, 3)), 0, len(PENTATONIC) - 1))
            vel = (1.0 if pos % 4 == 0 else 0.72) * rng.uniform(0.82, 1.0)
            ring.add(marimba(rng, hz(PENTATONIC[idx]), vel), t0 + rng.normal(0, 0.003))
            if rng.random() < 0.12:
                ring.add(marimba(rng, hz(PENTATONIC[idx]), 0.6 * vel), t0 + step / 2)
        if pos == 14 and bar % 2 == 1:
            run = range(idx, min(idx + 4, len(PENTATONIC))) if idx < 6 else range(idx, max(idx - 4, -1), -1)
            for j, k in enumerate(run):
                ring.add(marimba(rng, hz(PENTATONIC[k]), 0.55 + 0.1 * j), t0 + j * step / 2)
    for s in range(2, 64, 4):
        if rng.random() < 0.65:
            note = PENTATONIC[int(rng.integers(5, len(PENTATONIC)))]
            ring.add(kalimba(rng, hz(note), rng.uniform(0.35, 0.55)), s * step + rng.normal(0, 0.004))
    return reverb(ring.buf, rng, 1.1, 0.6, 0.3)


# ---------------------------------------------------------------- breath: wind, pipe and flute

def render_breath(rng, n):
    pre, xf = int(1.0 * SR), int(2.0 * SR)
    m = n + pre + xf
    t = np.arange(m) / SR - pre / SR
    times = np.cumsum(rng.uniform(1.3, 1.9, 16)) - 2.0
    breath_curve = keyframes(t, times, [rng.uniform(0.85, 1.0) if i % 2 else rng.uniform(0.35, 0.5) for i in range(16)])
    sweep_t = np.linspace(t[0], t[-1], 8)
    sweeps = (((600, 900, 1500, 800, 1900, 1200, 700, 600), 7.0, 1.6),
              ((1800, 2500, 3800, 2200, 4400, 3000, 2000, 1800), 9.0, 0.9))

    def air_gain(tf, f):
        tt = tf + t[0]
        g = 0.12 * np.ones((len(f), len(tf)))
        for path, q, amp in sweeps:
            centre = np.exp(keyframes(tt, sweep_t, np.log(path)) + 0.15 * wander(rng, tt, 0.6))
            level = amp * (0.7 + 0.3 * wander(rng, tt, 0.25))
            g += level[None, :] * bandpass(f[:, None], centre[None, :], q)
        base = (np.maximum(f, 1.0) / 800.0) ** -0.8 * hp(f, 180, 2) * lp(f, 7000, 2)
        return base[:, None] * g * np.interp(tt, t, breath_curve)[None, :]

    air = shaped_noise(rng, m, air_gain)

    def select_gain(tf, f):
        harmonic = np.exp(np.log(2.0) + np.log(6.0) * (0.5 + 0.5 * wander(rng, tf, 0.2)))
        return bandpass(f[:, None], C3 * harmonic[None, :], 3.0) * hp(f, 100, 2)[:, None]

    delay = SR / C3
    d = int(delay)
    frac = delay - d
    comb = np.zeros(d + 2)
    comb[0], comb[d], comb[d + 1] = 1.0, -0.94 * (1 - frac), -0.94 * frac
    pipe = signal.lfilter([1.0], comb, shaped_noise(rng, m, select_gain))
    pipe_level = keyframes(t, (-1.0, 1.5, 3.5, 6.0, 8.0, 11.0), (0.4, 0.45, 1.0, 0.9, 0.45, 0.4))

    flute_env, vib = np.zeros(m), np.zeros(m)
    flute_freq = np.full(m, 2 * C3)
    for start, end, octave in ((1.2, 4.6, 1), (6.2, 8.6, 2)):
        flute_env += raised((t - start) / 0.35) * raised((end - t) / 0.7)
        vib += 9.0 * raised((t - start - 0.4) / 0.6) * raised((end - t) / 0.7)
        flute_freq = np.where((t > start - 0.5) & (t < end + 0.5), 2 * C3 * octave, flute_freq)
    vib *= np.sin(2 * np.pi * 4.6 * t)
    flute_core = harmonics(flute_freq * cents(vib), lambda h, fh: (1.0, 0.22, 0.09, 0.035, 0.015, 0.0)[min(h, 6) - 1], 6000, rng)
    flute = flute_env * flute_core / rms(flute_core) * (1.0 + 0.12 * wander(rng, t, 11))

    x = air / rms(air) + 0.9 * pipe_level * pipe / rms(pipe) + 0.4 * flute
    return reverb(loop(x[pre:], n, xf), rng, 2.4, 1.2, 0.35)


# ---------------------------------------------------------------- drone: tanpura

TANPURA = ((0.0, 55, -0.1), (1.15, 60, 0.2), (2.3, 60, -0.18), (3.45, 48, 0.05))  # Pa, Sa, Sa, low Sa
RASP_BP = signal.butter(2, (1500, 5000), btype="bandpass", fs=SR, output="sos")


def tanpura(rng, f0, vel, jaw, dur):
    """Plucked string with a jawari bridge: a band of boosted harmonics sweeps down after the pluck
    and a pitch-synchronous rasp rides on it. Partials beat slowly (two polarisations)."""
    m = int(dur * SR)
    t = np.arange(m) / SR
    ci = ctrl_points(m)
    tc = t[ci]
    p = 0.12
    tau0 = 5.0 * (C3 / f0) ** 0.3
    centre = 700.0 / f0 + (2800.0 / f0 - 700.0 / f0) * np.exp(-tc / 0.9)
    jawari = jaw * (1.0 - np.exp(-tc / 0.08)) * np.exp(-tc / 3.0)

    def gain(h, fh):
        base = abs(np.sin(np.pi * h * p)) / (h ** 1.1 * np.sin(np.pi * p)) + 0.03 / h
        decay = np.exp(-tc * (1.0 + (h / 30.0) ** 1.2) / tau0)
        bump = 0.12 * jawari * np.exp(-0.5 * (np.log(h / centre) / 0.45) ** 2)
        beat = 0.75 + 0.25 * np.cos(2 * np.pi * (0.07 + 0.03 * np.sqrt(h)) * tc + 1.7 * h)
        return vel * (base * decay + bump) * beat

    tone = harmonics(np.full(m, f0), gain, 6000, rng)
    pulses = (0.5 + 0.5 * np.cos(2 * np.pi * f0 * t)) ** 16
    rasp = signal.sosfilt(RASP_BP, rng.standard_normal(m) * pulses * np.interp(t, tc, jawari))
    out = tone + 0.1 * rms(tone) / rms(rasp) * rasp
    return out * raised(t / 0.004) * raised((dur - t) / 0.08)


def render_drone(rng, n):
    ring = Ring(n)
    cycle = n / SR / 2
    for c, jaw in enumerate((0.6, 1.6)):
        for offset, note, detune in TANPURA:
            ring.add(tanpura(rng, hz(note) + detune, rng.uniform(0.85, 1.0), jaw, cycle + 0.08), c * cycle + offset)
    x = circ(ring.buf, sos_resp(signal.butter(1, 3000, fs=SR, output="sos"), n))
    return reverb(x, rng, 2.6, 1.2, 0.4)


# ---------------------------------------------------------------- pulse: analog arpeggio

ARP_BARS = (
    ((60, 63, 67, 70, 74, 75, 79, 82, 86), (0, 2, 4, 2, 1, 3, 5, 3, 0, 2, 4, 6, 5, 3, 4, 2)),  # Cm9
    ((60, 63, 67, 70, 74, 75, 79, 82, 86), (0, 4, 2, 5, 1, 4, 3, 6, 0, 2, 4, 7, 6, 4, 5, 8)),
    ((60, 63, 67, 68, 72, 75, 79, 80, 84), (0, 2, 3, 5, 1, 3, 4, 6, 2, 4, 5, 7, 6, 5, 3, 4)),  # Ab/C
    ((62, 65, 70, 72, 74, 77, 82, 84, 86), (0, 2, 3, 5, 1, 3, 4, 6, 3, 5, 6, 7, 5, 6, 7, 8)),  # Bb add9
)
ACCENTS = (0, 3, 6, 10, 13)


def ladder(f, fc, k):
    g = 1.0 / (1.0 + 1j * f / fc)
    return np.abs(g ** 4 / (1.0 + k * g ** 4)) * (1.0 + 0.5 * k)


def analog_note(rng, f0, gate, vel, cutoff, env_oct, k):
    """Two detuned saws and a square sub through a resonant 4-pole low-pass, all additive."""
    dur = gate + 0.045
    m = int(dur * SR)
    t = np.arange(m) / SR
    tc = t[ctrl_points(m)]
    fc = np.minimum(cutoff * 2.0 ** (env_oct * vel * np.exp(-tc / (0.07 + 0.1 * (1.0 - vel)))), 9000.0)
    drift = cents(rng.normal(0, 3))
    out = np.zeros(m)
    for detune, ratio, level, odd_only in ((6, 1.0, 0.5, False), (-6, 1.0, 0.5, False), (0, 0.5, 0.45, True)):
        def gain(h, fh, level=level, odd_only=odd_only):
            return 0.0 if odd_only and h % 2 == 0 else level / h * ladder(fh, fc, k)

        out += harmonics(np.full(m, f0 * ratio * drift * cents(detune)), gain, 16000, rng)
    amp = raised(t / 0.0015) * np.where(t < gate, 1.0, raised(1.0 - (t - gate) / 0.04))
    return out * amp * (0.85 + 0.15 * np.exp(-t / 0.2))


def echo_resp(n, delay_s, feedback, lp_hz, wet):
    w = 2 * np.pi * bins(n) / SR
    a = np.exp(-2 * np.pi * lp_hz / SR)
    damp = (1 - a) / (1 - a * np.exp(-1j * w))
    z = np.exp(-1j * w * delay_s * SR)
    return 1.0 + wet * damp * z / (1.0 - feedback * damp * z)


def render_pulse(rng, n):
    ring = Ring(n)
    T = n / SR
    step = 0.125
    for bar, (pool, pattern) in enumerate(ARP_BARS):
        for pos, i in enumerate(pattern):
            t0 = (bar * 16 + pos) * step
            u = t0 / T
            accent = pos in ACCENTS
            vel = (1.0 if accent else 0.72) * rng.uniform(0.95, 1.05)
            gate = step * (0.7 if accent else float(rng.choice((0.35, 0.5, 0.6))))
            cutoff = 200.0 * 30.0 ** u
            ring.add(analog_note(rng, hz(pool[i]), gate, vel, cutoff, 3.2 - 1.6 * u, 2.0 + 1.2 * u), t0)
    x = circ(ring.buf, echo_resp(n, 0.375, 0.4, 2500.0, 0.35))
    return reverb(x, rng, 1.4, 0.8, 0.2)


# ---------------------------------------------------------------- metal: FM, clangs and scrapes

MEMBRANE = (1.0, 1.594, 2.136, 2.296, 2.653, 2.918, 3.156, 3.501, 3.6, 3.652, 4.06, 4.154, 4.601, 4.832)
CLANGS = ((2.4, 65.41, 1.414, 6.0, 1.0, 1.0), (5.2, 261.63, 1.73, 2.5, 0.35, 0.3), (6.3, 130.81, 3.5, 3.0, 0.6, 0.6),
          (6.55, 98.0, 2.41, 4.0, 0.45, 0.7), (9.0, 65.41, 2.76, 3.5, 0.55, 0.9))
SCRAPES = ((3.0, 2.6, 70, 240, 900, 3000, 1.0), (6.9, 2.8, 260, 90, 2500, 700, 0.8), (0.6, 1.2, 140, 120, 1500, 1800, 0.4))
HIT_HP = signal.butter(2, 1500, btype="highpass", fs=SR, output="sos")


def clang(rng, f0, ratio, index, size):
    """FM strike (index decays, so the attack is brightest) over a ringing plate of beating modes."""
    dur = 7.0
    m = int(dur * SR)
    t = np.arange(m) / SR
    assert f0 + (index + 3.6) * f0 * ratio < 16000, "FM sidebands would alias"
    mod = (index * np.exp(-t / (0.25 + 0.3 * size)) + 0.6) * np.sin(2 * np.pi * f0 * ratio * t)
    out = 0.5 * np.sin(2 * np.pi * f0 * t + mod) * np.exp(-t / (1.2 + 2.5 * size))
    for r in MEMBRANE:
        f = 2.03 * f0 * r
        if f > 12000:
            continue
        tau = (1.0 + 2.5 * size) * r ** -0.5
        split = rng.uniform(0.5, 3.0)
        a = 0.8 * rng.uniform(0.25, 1.0) / np.sqrt(r)
        out += 0.5 * a * (decaying(t, f - split / 2, tau, rng) + decaying(t, f + split / 2, tau, rng))
    k = int(0.012 * SR)
    out[:k] += 0.3 * signal.sosfilt(HIT_HP, rng.standard_normal(k)) * np.hanning(k)
    return out * raised(t / 0.001) * raised((dur - t) / 1.0)


def scrape(rng, dur, rate0, rate1, bright0, bright1):
    """Stick-slip excitation: noise gated by a jittery pulse train, its band sliding with the gesture."""
    m = int(dur * SR)
    t = np.arange(m) / SR
    env = raised(t / 0.3) * raised((dur - t) / 0.5) * (0.55 + 0.45 * (0.5 + 0.5 * wander(rng, t, 5)))
    rate = rate0 * (rate1 / rate0) ** (t / dur) * (1.0 + 0.2 * wander(rng, t, 9))
    pulses = (0.5 + 0.5 * np.cos(2 * np.pi * np.cumsum(rate) / SR)) ** 10
    raw = rng.standard_normal(m) * (0.25 + pulses)

    def gain(tf, f):
        centre = bright0 * (bright1 / bright0) ** np.clip(tf / dur, 0.0, 1.0)
        return bandpass(f[:, None], centre[None, :], 0.8)

    return spectral_shape(raw, gain) * env


def saturate(x, drive):
    """tanh at 4x oversampling; FFT resampling treats x as periodic, so the loop stays seamless."""
    up = signal.resample(x / np.max(np.abs(x)), 4 * len(x))
    return signal.resample(np.tanh(drive * up) / np.tanh(drive), len(x))


def render_metal(rng, n):
    T = n / SR
    t = np.arange(n) / SR

    def osc(f):  # frequency snapped to whole cycles per loop, so the bed is exactly periodic
        return 2 * np.pi * round(f * T) / T * t

    def lfo(k, phase):
        return np.sin(2 * np.pi * k * t / T + phase)

    bed = (0.5 + 0.25 * lfo(1, 0.4)) * np.sin(osc(65.41) + (2.0 + 1.3 * lfo(1, 2.0) + 0.4 * lfo(3, 0.0)) * np.sin(osc(92.5)))
    bed += (0.28 + 0.18 * lfo(2, 1.0)) * np.sin(osc(130.81) + (1.4 + 1.1 * lfo(1, 4.0)) * np.sin(osc(361.0)))
    bed += (0.22 + 0.15 * lfo(1, 5.0)) * np.sin(osc(131.21) + (1.2 + 1.0 * lfo(2, 3.0)) * np.sin(osc(362.1) + 1.0))

    clangs = Ring(n)
    for start, f0, ratio, index, amp, size in CLANGS:
        clangs.add(amp * clang(rng, f0, ratio, index, size), start)

    excitation = Ring(n)
    for start, dur, r0, r1, b0, b1, amp in SCRAPES:
        excitation.add(amp * scrape(rng, dur, r0, r1, b0, b1), start)
    f = np.maximum(bins(n), 1e-3)
    bank = np.zeros(len(f), dtype=complex)
    for fm in [173.0 * r for r in MEMBRANE] + [173.0 * 6.3 * r for r in MEMBRANE[:8]]:
        q = rng.uniform(120, 400)
        bank += rng.uniform(0.3, 1.0) / (1.0 + 1j * q * (f / fm - fm / f))
    rung = circ(excitation.buf, bank)
    scrapes = saturate(0.65 * rung / rms(rung) + 0.35 * excitation.buf / rms(excitation.buf), 3.0)

    squeal = Ring(n)
    m = int(2.2 * SR)
    ts = np.arange(m) / SR
    freq = 1850.0 * (2450.0 / 1850.0) ** (ts / 2.2) * (1.0 + 0.01 * wander(rng, ts, 6))
    ph = 2 * np.pi * np.cumsum(freq) / SR
    squeal.add(np.sin(ph + 0.5 * np.sin(ph)) * raised(ts / 0.4) * raised((2.2 - ts) / 0.6) * (0.6 + 0.4 * wander(rng, ts, 4)), 7.1)

    def norm(x):
        return x / np.max(np.abs(x))

    x = 0.35 * norm(bed) + norm(clangs.buf) + 0.75 * norm(scrapes) + 0.2 * norm(squeal.buf)
    x = circ(x, sos_resp(signal.butter(2, 5000, fs=SR, output="sos"), n))
    return reverb(x, rng, 3.0, 1.4, 0.45)


# ---------------------------------------------------------------- the set, output and proof

SOURCES = (  # name, seconds, pitched, seed, render, description
    ("aurora", 12.0, True, 1101, render_aurora,
     "Airy formant choir on C maj9 (C3 G3 D4 E4 B4), vowels morphing o-a-e-a-o-u, breath and hall."),
    ("glass", 10.0, True, 1202, render_glass,
     "Bowed glass harmonica tones and struck glass bells in C, beating inharmonic modes, large room."),
    ("strings", 12.0, True, 1303, render_strings,
     "Detuned string ensemble swelling from soft to bright with vibrato; C major moves to Ab/C halfway."),
    ("mallets", 8.0, True, 1404, render_mallets,
     "Marimba and kalimba phrase, 16ths at 120 bpm, C major pentatonic C3 to C5, modal synthesis."),
    ("breath", 10.0, True, 1505, render_breath,
     "Breathy wind with sweeping resonances, a whistling pipe tuned to C3 and faint flute C4 and C5."),
    ("drone", 10.0, True, 1606, render_drone,
     "Dark tanpura drone (G2 C3 C3 C2) with jawari buzz sweeping through the harmonics, slow beating."),
    ("pulse", 8.0, True, 1707, render_pulse,
     "Analog arpeggio, 16ths at 120 bpm over Cm9, Ab/C and Bb, ladder filter opening, dotted-8th echo."),
    ("metal", 10.0, False, 1808, render_metal,
     "Dark FM metal: bowed-gong bed, resonant clangs, gritty scrapes and a squeal; inharmonic, C-centred."),
)
HPF = signal.butter(4, 30.0, btype="highpass", fs=SR, output="sos")
CENTROID_POINTS = (0.125, 0.375, 0.625, 0.875)


def finish(x, rng):
    """High-pass at 30 Hz (removes DC), normalise to -1 dBFS peak, TPDF-dither to 16-bit."""
    x = circ(x, sos_resp(HPF, len(x)))
    limit = np.floor(10.0 ** (PEAK_DBFS / 20.0) * FULL_SCALE)
    y = x * (limit / np.max(np.abs(x)))
    y = np.round(y + rng.random(len(y)) - rng.random(len(y)))
    return np.clip(y, -limit, limit).astype(np.int16)


def db(v):
    return 20.0 * np.log10(max(v, 1e-12))


def centroid(x, centre):
    seg = x[max(0, centre - SR // 2):centre + SR // 2]
    f, p = signal.welch(seg, SR, nperseg=4096)
    mag = np.sqrt(p)
    return float(np.sum(f * mag) / np.sum(mag))


def fundamental(x):
    """Lowest spectral peak within 24 dB of the strongest one (50 Hz to 1.1 kHz). A peak within a
    semitone of one 10 dB stronger is a vibrato sideband and is skipped. The pick is refined to the
    power-weighted mean frequency within +-50 cents."""
    f, p = signal.welch(x, SR, nperseg=1 << 15)
    level = 10.0 * np.log10(p + 1e-20)
    peaks = signal.find_peaks(level, prominence=10.0)[0]
    peaks = peaks[(f[peaks] >= 50.0) & (f[peaks] <= 1100.0)]
    peaks = peaks[level[peaks] >= level[peaks].max() - 24.0]
    apart = np.abs(1200.0 * np.log2(f[peaks][:, None] / f[peaks][None, :]))
    masked = np.any((apart < 100.0) & (level[peaks][None, :] > level[peaks][:, None] + 10.0), axis=1)
    pick = f[peaks[~masked].min()]
    near = np.abs(1200.0 * np.log2(np.maximum(f, 1.0) / pick)) <= 50.0
    return float(np.sum(f[near] * p[near]) / np.sum(p[near]))


def note_name(f):
    midi = 69.0 + 12.0 * np.log2(f / 440.0)
    k = int(round(midi))
    return f"{NOTE_NAMES[k % 12]}{k // 12 - 1} {100 * (midi - k):+.0f}c"


def longest_run(mask):
    best = run = 0
    for quiet in np.r_[mask, mask]:  # twice round, because the file loops
        run = run + 1 if quiet else 0
        best = max(best, run)
    return min(best, len(mask))


def measure(pcm, pitched):
    x = pcm.astype(float) / FULL_SCALE
    level = rms(x)
    frames = x[:len(x) // 441 * 441].reshape(-1, 441)
    quiet = np.sqrt(np.mean(frames ** 2, axis=1)) < 10.0 ** (-50.0 / 20.0)
    return {
        "dur": len(x) / SR,
        "peak": db(np.max(np.abs(x))),
        "rms": db(level),
        "centroid": [centroid(x, int(len(x) * p)) for p in CENTROID_POINTS],
        "f0": fundamental(x) if pitched else None,
        "silence": 10 * longest_run(quiet),
        "click": float(np.max(np.abs(np.diff(x)))) / level,
        "seam": abs(x[0] - x[-1]) / level,
    }


HEADER = ("| Source | Dur s | Peak dBFS | RMS dBFS | Centroid Hz at 12.5 / 37.5 / 62.5 / 87.5 % "
          "| Fundamental | Longest silence ms | Click | Seam |")


def table_row(name, s):
    f0 = f"{s['f0']:.2f} Hz ({note_name(s['f0'])})" if s["f0"] else "n/a (inharmonic)"
    cen = " / ".join(f"{c:.0f}" for c in s["centroid"])
    return (f"| {name} | {s['dur']:.2f} | {s['peak']:.2f} | {s['rms']:.1f} | {cen} | {f0} "
            f"| {s['silence']} | {s['click']:.2f} | {s['seam']:.3f} |")


def write_sheet(rows):
    lines = [
        "# Plume factory sources",
        "",
        "Generated by tools/make_sources.py, Peacock, MIT",
        "",
        "Every sound is synthesised from scratch by the script (no recorded or downloaded audio).",
        "Mono, 44.1 kHz, 16-bit PCM, peak -1 dBFS, root C3 = 130.81 Hz. Each file is a seamless loop.",
        "Regenerate with `.venv/bin/python -I tools/make_sources.py`; fixed seeds give identical files.",
        "",
        "| Source | What it is |",
        "|---|---|",
        *[f"| {name}.wav | {about} |" for name, about, _ in rows],
        "",
        "## Measurements",
        "",
        HEADER,
        "|---|---|---|---|---|---|---|---|---|",
        *[table_row(name, stats) for name, _, stats in rows],
        "",
        "Measured on the written files. Centroid: magnitude-weighted mean frequency of a 1 s window",
        "centred at each point. Fundamental: lowest spectral peak within 24 dB of the strongest one",
        "(50 Hz to 1.1 kHz, long-term spectrum), skipping peaks within a semitone of one 10 dB stronger",
        "(vibrato sidebands), refined to the power-weighted mean within +-50 cents. Silence: longest",
        "run of 10 ms frames below -50 dBFS, counted across the loop point. Click: max |first",
        "difference| / RMS. Seam: |last sample - first sample| / RMS, the jump a grain sees when the",
        "playhead wraps.",
        "",
    ]
    (OUT_DIR / "SOURCES.md").write_text("\n".join(lines))


def main():
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    AUDITION.parent.mkdir(parents=True, exist_ok=True)
    rows, audition = [], []
    print(HEADER)
    for name, seconds, pitched, seed, render, about in SOURCES:
        rng = np.random.default_rng(seed)
        n = int(round(seconds * SR))
        path = OUT_DIR / f"{name}.wav"
        wavfile.write(path, SR, finish(render(rng, n), rng))
        rate, pcm = wavfile.read(path)
        assert rate == SR and pcm.dtype == np.int16 and pcm.ndim == 1 and len(pcm) == n
        stats = measure(pcm, pitched)
        rows.append((name, about, stats))
        print(table_row(name, stats), flush=True)
        seg = pcm[n // 4:n // 4 + 3 * SR].astype(float)
        i = np.arange(len(seg))
        fade = raised(i / (0.015 * SR)) * raised((len(seg) - 1 - i) / (0.015 * SR))
        audition += [np.round(seg * fade).astype(np.int16), np.zeros(int(0.3 * SR), dtype=np.int16)]
    wavfile.write(AUDITION, SR, np.concatenate(audition))
    write_sheet(rows)
    print(f"wrote {len(rows)} sources to {OUT_DIR} and {AUDITION}")


if __name__ == "__main__":
    main()
