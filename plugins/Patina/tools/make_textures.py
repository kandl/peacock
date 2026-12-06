#!/usr/bin/env python3
"""Generate Patina's twenty factory textures and their measurement sheet.

Everything is synthesised or physically modelled here (bubbles after Minnaert, modal impacts,
filtered and shaped noise, additive tones) with fixed seeds, so a rerun writes byte-identical
files. Every texture is a seamless loop: events wrap their tails onto the start, control curves
are periodic (random Fourier series over the loop), every filter is circular (FFT or a circular
short-time filter), and tones have a whole number of cycles in the loop.

Each texture is levelled to a weighted loudness of -20 dB (a K-weighting-like curve: a 60 Hz
high pass and a +4 dB shelf above 1.5 kHz), with its peaks held under -1 dBFS by a circular
peak limiter that reduces no peak by more than 9 dB; a texture whose peaks need more sits lower.
The sheet lists what each one reached.

Run: .venv/bin/python -I plugins/Patina/tools/make_textures.py
"""

from pathlib import Path

import numpy as np
from scipy.io import wavfile
from scipy.ndimage import minimum_filter1d, uniform_filter1d

SR = 44100
TARGET_DB = -20.0
CEILING = 10.0 ** (-1.0 / 20.0)
MAX_LIMIT_DB = 9.0
CONTENT_BUDGET = 10_000_000
PLUGIN = Path(__file__).resolve().parents[1]
OUT_DIR = PLUGIN / "Content" / "Textures"


# ---------------------------------------------------------------- building blocks

def frames(seconds):
    """Loop length in samples: a multiple of 4 (TextureBank takes such a file as already a loop)."""
    return int(round(seconds * SR / 4.0)) * 4


def freqs(n):
    return np.fft.rfftfreq(n, 1.0 / SR)


def spectral(x, mag):
    """Circular filter: multiply the spectrum by mag(f)."""
    return np.fft.irfft(np.fft.rfft(x) * mag(freqs(len(x))), len(x))


def lp(f, fc, order=1):
    return 1.0 / np.sqrt(1.0 + (f / fc) ** (2 * order))


def hp(f, fc, order=1):
    return 1.0 / np.sqrt(1.0 + (fc / np.maximum(f, 1e-3)) ** (2 * order))


def bp(f, fc, q):
    f = np.maximum(f, 1e-3)
    return 1.0 / np.sqrt(1.0 + (q * (f / fc - fc / f)) ** 2)


def pink(f, corner=20.0):
    return 1.0 / np.sqrt(np.maximum(f, corner) / corner)


def bell(f, fc, gain_db, octaves):
    """Smooth boost or cut around fc, `octaves` wide (Gaussian in log frequency)."""
    d = np.log2(np.maximum(f, 1e-3) / fc) / octaves
    return 10.0 ** (gain_db * np.exp(-d * d) / 20.0)


def wander(rng, n, turns):
    """Periodic smooth random curve in -1..1 with about `turns` turns over the loop."""
    k = max(1, int(round(turns)))
    spec = np.zeros(n // 2 + 1, dtype=complex)
    amp = rng.standard_normal(k) / np.sqrt(np.arange(1, k + 1))
    spec[1:k + 1] = amp * np.exp(2j * np.pi * rng.uniform(0, 1, k))
    w = np.fft.irfft(spec, n)
    return w / np.max(np.abs(w))


def turns(n, per_second):
    return per_second * n / SR


def cycles(freq, n):
    """The nearest frequency with a whole number of cycles in the loop."""
    return max(1, round(freq * n / SR)) * SR / n


def place(n, times, make):
    """Adds make(i) at each time (samples), wrapping tails onto the start."""
    out = np.zeros(n + 2 * SR)
    for i, t in enumerate(times):
        e = make(i)
        s = int(t) % n
        out[s:s + len(e)] += e
    head = out[:n].copy()
    rest = out[n:]
    for k in range(0, len(rest), n):
        head[:min(n, len(rest) - k)] += rest[k:k + n]
    return head


def poisson_times(rng, n, rate):
    count = rng.poisson(rate * n / SR)
    return np.sort(rng.uniform(0, n, count))


def pareto(rng, alpha, cap):
    return min(cap, rng.pareto(alpha) + 1.0) / cap


def bubble(f0, tau, rise, amp):
    """A Minnaert bubble: a decaying sine whose pitch rises as it nears the surface."""
    t = np.arange(int(5.0 * tau * SR) + 8) / SR
    f = f0 * (1.0 + rise * t)
    ph = 2.0 * np.pi * np.cumsum(f) / SR
    return amp * np.sin(ph) * np.exp(-t / tau) * (1.0 - np.exp(-t / 0.0004))


def modal(rng, modes, amp, click=0.0, click_ms=0.6):
    """An impact: decaying sines (freq Hz, tau s, gain), random phases, plus an optional noise click."""
    longest = max(tau for _, tau, _ in modes)
    t = np.arange(int(5.0 * longest * SR) + 8) / SR
    y = np.zeros(len(t))
    for f, tau, g in modes:
        if f < 0.45 * SR:
            y += g * np.sin(2.0 * np.pi * f * t + rng.uniform(0, 2 * np.pi)) * np.exp(-t / tau)
    y *= 1.0 - np.exp(-t / 0.00015)
    if click > 0.0:
        m = int(click_ms * 1e-3 * SR) + 2
        y[:m] += click * rng.standard_normal(m) * np.exp(-np.arange(m) / (0.25 * m))
    return amp * y


def burst(rng, ms, decay_ms, amp):
    m = int(ms * 1e-3 * SR) + 2
    return amp * rng.standard_normal(m) * np.exp(-np.arange(m) / (decay_ms * 1e-3 * SR))


def reverb(rng, x, rt, wet, lowcut=200.0, highcut=6000.0, predelay=0.012):
    """Circular convolution with an exponentially decaying, band-limited noise tail."""
    n = len(x)
    m = min(n - 1, int((rt * 1.2 + predelay) * SR))
    t = np.arange(m) / SR
    ir = rng.standard_normal(m) * np.exp(-6.91 * t / rt)
    ir[:int(predelay * SR)] = 0.0
    h = np.zeros(n)
    h[:m] = ir
    tail = np.fft.irfft(np.fft.rfft(x) * np.fft.rfft(h), n)
    tail = spectral(tail, lambda f: hp(f, lowcut, 1) * lp(f, highcut, 1))
    tail *= rms(x) / max(rms(tail), 1e-12)
    return (1.0 - wet) * x + wet * tail


def stft_filter(x, gain_at, nfft=2048, hop=256):
    """Circular time-varying filter: each frame's spectrum times gain_at(sample, f)."""
    n = len(x)
    w = 0.5 - 0.5 * np.cos(2.0 * np.pi * np.arange(nfft) / nfft)
    f = np.fft.rfftfreq(nfft, 1.0 / SR)
    out = np.zeros(n)
    wsum = np.zeros(n)
    for c in range(0, n, hop):
        idx = (c - nfft // 2 + np.arange(nfft)) % n
        seg = np.fft.irfft(np.fft.rfft(x[idx] * w) * gain_at(c, f), nfft)
        np.add.at(out, idx, seg)
        np.add.at(wsum, idx, w)
    return out / wsum


def additive(n, partials):
    """Sum of sines (freq, amp curve or scalar, phase), each freq moved to whole cycles."""
    t = np.arange(n) / SR
    y = np.zeros(n)
    for f, a, ph in partials:
        if f < 0.45 * SR:
            y += a * np.sin(2.0 * np.pi * cycles(f, n) * t + ph)
    return y


def add(*xs):
    """Sum of arrays of different lengths, aligned at the start."""
    y = np.zeros(max(len(x) for x in xs))
    for x in xs:
        y[:len(x)] += x
    return y


def rms(x):
    return float(np.sqrt(np.mean(np.square(x))))


def norm(x):
    return x / max(rms(x), 1e-12)


# ---------------------------------------------------------------- organic

def render_rain(rng, n):
    """Steady rain on leaves and stone: a hiss bed, thousands of small impacts, some bubbles."""
    bed = spectral(rng.standard_normal(n), lambda f: pink(f) * hp(f, 350, 2) * lp(f, 9000, 2) * bell(f, 3500, 4, 1.2))
    bed *= 1.0 + 0.18 * wander(rng, n, turns(n, 0.6))
    hits = place(n, poisson_times(rng, n, 380), lambda i: burst(rng, 3.0, rng.uniform(0.3, 1.2), pareto(rng, 2.2, 8)))
    hits = spectral(hits, lambda f: hp(f, 1200, 2) * lp(f, 11000, 1))
    drops = place(n, poisson_times(rng, n, 55), lambda i: bubble(
        np.exp(rng.uniform(np.log(1800), np.log(4800))), rng.uniform(0.003, 0.008), rng.uniform(80, 260),
        pareto(rng, 2.5, 6)))
    return 0.55 * norm(bed) + 0.6 * norm(hits) + 0.32 * norm(drops)


def render_drips(rng, n):
    """Water dripping in a cave: sparse bubbles of various sizes, a long dark tail."""
    times = poisson_times(rng, n, 5.0)
    drops = place(n, times, lambda i: add(
        bubble(np.exp(rng.uniform(np.log(380), np.log(1500))), rng.uniform(0.012, 0.045), rng.uniform(40, 220),
               rng.uniform(0.35, 1.0)),
        modal(rng, [(rng.uniform(2500, 5000), 0.002, 1.0)], rng.uniform(0.04, 0.16))))
    floor = 0.04 * norm(spectral(rng.standard_normal(n), lambda f: pink(f) * bp(f, 900, 0.7)))
    wet = reverb(rng, drops, 1.4, 0.38, lowcut=250, highcut=4000, predelay=0.02)
    return norm(wet) + floor


def render_stream(rng, n):
    """A brook: a dense babble of bubbles over the low rush of moving water."""
    gurgle = 0.6 + 0.4 * wander(rng, n, turns(n, 2.5))
    times = poisson_times(rng, n, 1100)
    bub = place(n, times, lambda i: bubble(
        np.exp(rng.uniform(np.log(280), np.log(2600))), np.exp(rng.uniform(np.log(0.002), np.log(0.012))),
        rng.uniform(30, 200), np.exp(rng.normal(0, 0.6)) * 0.3))
    bub *= gurgle
    rush = spectral(rng.standard_normal(n), lambda f: pink(f) * hp(f, 60, 2) * lp(f, 1600, 2))
    rush *= 0.8 + 0.2 * wander(rng, n, turns(n, 0.8))
    spray = spectral(rng.standard_normal(n), lambda f: hp(f, 3000, 2) * lp(f, 10000, 1))
    return norm(bub) + 0.55 * norm(rush) + 0.12 * norm(spray) * gurgle


def render_wind(rng, n):
    """Gusting wind: noise through two wandering resonances, a low rumble, gusts that whistle."""
    gust = 0.5 + 0.5 * wander(rng, n, turns(n, 0.35))
    w1 = wander(rng, n, turns(n, 0.5))
    w2 = wander(rng, n, turns(n, 0.7))
    x = rng.standard_normal(n)

    def gain(c, f):
        g = gust[c]
        f1 = 320.0 * 2.0 ** (1.1 * w1[c] + 0.6 * g)
        f2 = 1100.0 * 2.0 ** (0.9 * w2[c] + 0.5 * g)
        body = pink(f) * hp(f, 80, 2) * lp(f, 2500 + 2500 * g, 2)
        return body * (0.35 + 0.65 * g) + (1.3 * g) * bp(f, f1, 5.0) + (0.6 * g * g) * bp(f, f2, 9.0)

    y = stft_filter(x, gain)
    rumble = spectral(rng.standard_normal(n), lambda f: hp(f, 25, 2) * lp(f, 120, 2))
    return norm(y) + 0.25 * norm(rumble) * (0.5 + 0.5 * gust)


def render_fire(rng, n):
    """A wood fire: a low roar, a hiss that flares, crackles and sputtering pops."""
    roar = spectral(rng.standard_normal(n), lambda f: hp(f, 40, 2) * lp(f, 260, 2))
    roar *= 0.65 + 0.35 * wander(rng, n, turns(n, 1.2))
    flare = (0.5 + 0.5 * wander(rng, n, turns(n, 3.0))) ** 2
    hiss = spectral(rng.standard_normal(n), lambda f: hp(f, 2500, 2) * lp(f, 12000, 1)) * flare
    base = list(poisson_times(rng, n, 18))
    for t0 in poisson_times(rng, n, 2.5):   # sputters: a quick run of small pops
        base += list(t0 + np.cumsum(rng.uniform(0.002, 0.012, rng.integers(3, 9)) * SR))

    def crackle(i):
        f = np.exp(rng.uniform(np.log(1200), np.log(5500)))
        return modal(rng, [(f, rng.uniform(0.0008, 0.003), 1.0), (f * rng.uniform(1.6, 2.4), 0.0006, 0.5)],
                     pareto(rng, 1.6, 12), click=0.8, click_ms=0.4)

    pops = place(n, np.array(base), crackle)
    return 0.45 * norm(roar) + 0.2 * norm(hiss) + 0.9 * norm(pops)


# ---------------------------------------------------------------- foley

def render_paper(rng, n):
    """Paper being crumpled and smoothed out: gestures of crinkles over a soft rustle."""
    env = np.zeros(n)
    crinkles = []
    t0 = 0.0
    while t0 < n:
        dur = rng.uniform(0.25, 0.7) * SR
        shape = np.sin(np.pi * np.clip(((np.arange(n) - t0) % n) / dur, 0, 1)) ** 0.7
        env = np.maximum(env, shape * rng.uniform(0.5, 1.0))
        count = int(rng.uniform(120, 260) * dur / SR)
        crinkles += list(t0 + np.sort(rng.beta(1.6, 1.6, count)) * dur)
        t0 += rng.uniform(0.3, 0.55) * SR

    def crinkle(i):
        fc = np.exp(rng.uniform(np.log(1800), np.log(7500)))
        b = burst(rng, rng.uniform(2, 14), rng.uniform(0.4, 3.0), pareto(rng, 1.8, 10))
        return spectral(np.r_[b, np.zeros(64)], lambda f: bp(f, fc, 1.4))

    crk = place(n, np.array(crinkles) % n, crinkle)
    rustle = spectral(rng.standard_normal(n), lambda f: hp(f, 900, 2) * lp(f, 9000, 1)) * (0.15 + env)
    return norm(crk) + 0.35 * norm(rustle)


def render_sand(rng, n):
    """Sand poured and shuffled: dense grain friction, swelling and thinning."""
    pour = 0.45 + 0.55 * (0.5 + 0.5 * wander(rng, n, turns(n, 1.1))) ** 1.5
    imp = np.zeros(n)
    times = poisson_times(rng, n, 4200).astype(int) % n
    np.add.at(imp, times, np.exp(rng.normal(0, 0.7, len(times))) * rng.choice([-1.0, 1.0], len(times)))
    imp *= pour
    grains = spectral(imp, lambda f: hp(f, 1500, 2) * lp(f, 9500, 2) * bell(f, 4500, 3, 1.0))
    swish = spectral(rng.standard_normal(n), lambda f: bp(f, 3500, 0.8)) * pour
    return norm(grains) + 0.3 * norm(swish)


def render_gravel(rng, n):
    """Footsteps on gravel: each step a crunch of dozens of stones knocking, with a soft thud."""
    steps = []
    t = 0.0
    while t < n:
        steps.append(t)
        t += rng.uniform(0.5, 0.62) * SR
    stones, amps = [], []
    for k, s in enumerate(steps):
        dur = rng.uniform(0.12, 0.24) * SR
        count = int(rng.uniform(45, 90))
        stones += list(s + rng.beta(1.3, 3.0, count) * dur)
        amps += [0.65 if k % 2 else 1.0] * count

    def stone(i):
        f = np.exp(rng.uniform(np.log(1300), np.log(6500)))
        return modal(rng, [(f, rng.uniform(0.003, 0.010), 1.0), (f * rng.uniform(1.4, 2.1), 0.003, 0.6),
                           (f * rng.uniform(2.3, 3.2), 0.002, 0.4)], amps[i] * pareto(rng, 2.0, 6), click=0.5)

    crunch = place(n, np.array(stones), stone)
    thud = place(n, np.array(steps), lambda i: burst(rng, 60, 18, 1.0 if i % 2 == 0 else 0.7))
    thud = spectral(thud, lambda f: lp(f, 180, 2) * hp(f, 40, 1))
    grit = spectral(place(n, np.array(steps), lambda i: burst(rng, 200, 50, 1.0)), lambda f: bp(f, 2500, 0.6))
    settle = place(n, poisson_times(rng, n, 50), lambda i: modal(
        rng, [(np.exp(rng.uniform(np.log(1800), np.log(7000))), rng.uniform(0.002, 0.006), 1.0)], rng.uniform(0.2, 1.0)))
    return norm(crunch) + 0.35 * norm(thud) + 0.25 * norm(grit) + 0.08 * norm(settle)


def render_glass(rng, n):
    """Glass shards and chimes clinking: bright inharmonic rings, in ones, twos and threes."""
    ratios = [1.0, 2.32, 4.25, 6.63, 9.38]
    hits = []
    for t0 in poisson_times(rng, n, 6.0):
        for k in range(rng.integers(1, 4)):
            hits.append(t0 + k * rng.uniform(0.015, 0.06) * SR)

    def clink(i):
        f0 = np.exp(rng.uniform(np.log(1600), np.log(4200)))
        tau = rng.uniform(0.08, 0.28)
        modes = [(f0 * r * rng.uniform(0.99, 1.01), tau / (1.0 + 0.7 * j), 1.0 / (1.0 + 0.6 * j))
                 for j, r in enumerate(ratios)]
        return modal(rng, modes, rng.uniform(0.25, 1.0), click=0.4, click_ms=0.3)

    ring = place(n, np.array(hits), clink)
    return norm(reverb(rng, ring, 0.9, 0.25, lowcut=600, highcut=9000))


# ---------------------------------------------------------------- noise

def render_vinyl(rng, n):
    """A worn record between tracks: surface hiss, rumble, crackle, pops, a scratch every turn."""
    turn = int(1.8 * SR)   # 33 1/3 rpm; the loop is three turns
    hiss = spectral(rng.standard_normal(n), lambda f: hp(f, 900, 1) * lp(f, 9000, 2))
    rumble = spectral(rng.standard_normal(n), lambda f: hp(f, 12, 2) * lp(f, 45, 2))
    crackle = place(n, poisson_times(rng, n, 45), lambda i: burst(rng, 0.6, 0.12, pareto(rng, 1.5, 20)))
    crackle = spectral(crackle, lambda f: hp(f, 700, 1) * lp(f, 9000, 1))
    pops = place(n, poisson_times(rng, n, 1.4), lambda i: burst(rng, 3.0, 0.6, rng.uniform(0.5, 1.0)))
    pops = spectral(pops, lambda f: hp(f, 150, 1) * lp(f, 3500, 1))
    scratch = burst(np.random.default_rng(7), 4.0, 1.0, 1.0)
    tick = spectral(place(n, np.arange(0, n, turn) + 0.37 * turn, lambda i: scratch), lambda f: bp(f, 1800, 0.8))
    return 0.22 * norm(hiss) + 0.25 * norm(rumble) + norm(crackle) + 0.5 * norm(pops) + 0.35 * norm(tick)


def render_tape(rng, n):
    """Cassette hiss: bright noise with modulation noise, flutter and a couple of dropouts."""
    hiss = spectral(rng.standard_normal(n), lambda f: hp(f, 250, 1) * lp(f, 13000, 2) * bell(f, 6000, 5, 1.5))
    flutter = 1.0 + 0.04 * np.sin(2.0 * np.pi * cycles(6.3, n) * np.arange(n) / SR) + 0.06 * wander(rng, n, turns(n, 4))
    drop = np.ones(n)
    for t0 in rng.uniform(0, n, 2).astype(int):
        i = np.arange(int(0.12 * SR))
        drop[(t0 + i) % n] *= 1.0 - 0.55 * np.sin(np.pi * i / len(i)) ** 2
    hum = additive(n, [(50.0 * k, 1.0 / k, 0.0) for k in (1, 2, 3, 5)])
    return norm(hiss) * flutter * drop + 0.05 * norm(hum)


def render_radio(rng, n):
    """Shortwave between stations: band-limited static that fades, a drifting whistle, sferics."""
    fade = 10.0 ** ((-9.0 + 9.0 * (0.5 + 0.5 * wander(rng, n, turns(n, 0.6)))) / 20.0)
    static = spectral(rng.standard_normal(n), lambda f: hp(f, 280, 2) * lp(f, 3200, 3) * bell(f, 1200, 3, 1.0))
    t = np.arange(n) / SR
    glide = 1150.0 * 2.0 ** (0.55 * wander(rng, n, turns(n, 0.25)))
    ph = 2.0 * np.pi * np.cumsum(glide) / SR
    ph *= np.round(ph[-1] / (2 * np.pi)) * 2 * np.pi / ph[-1]   # a whole number of cycles
    whistle = np.sin(ph) * (0.5 + 0.5 * wander(rng, n, turns(n, 0.4))) ** 2
    sferics = place(n, poisson_times(rng, n, 14), lambda i: burst(rng, 1.5, 0.3, pareto(rng, 1.7, 10)))
    sferics = spectral(sferics, lambda f: hp(f, 200, 1) * lp(f, 4000, 2))
    buzz = additive(n, [(cycles(60.0, n) * k, 1.0 / k, 0.0) for k in range(1, 30, 2)])
    gate = (np.sin(2.0 * np.pi * cycles(0.4, n) * t) > 0.6).astype(float)
    gate = uniform_filter1d(gate, int(0.02 * SR), mode="wrap")
    buzz = spectral(buzz * gate, lambda f: bp(f, 900, 0.7))
    return norm(static) * fade + 0.3 * whistle + 0.7 * norm(sferics) + 0.12 * norm(buzz)


def render_crackle(rng, n):
    """An electrical fizz: irregular crackle that bursts into an arcing buzz and dies back."""
    t = np.arange(n) / SR
    env = np.zeros(n)
    for t0 in poisson_times(rng, n, 2.2):
        dur = rng.uniform(0.05, 0.4) * SR
        i = np.arange(int(dur))
        env[(int(t0) + i) % n] = np.maximum(env[(int(t0) + i) % n], np.sin(np.pi * i / dur) ** 0.5 * rng.uniform(0.4, 1.0))
    rate = 140.0 + 2600.0 * env
    hits = rng.uniform(0, 1, n) < rate / SR
    imp = hits * np.minimum(30.0, rng.pareto(1.4, n) + 1.0) / 30.0 * rng.choice([-1.0, 1.0], n)
    fizz = spectral(imp, lambda f: hp(f, 1500, 2) * lp(f, 12000, 1) * bell(f, 3500, 4, 1.0))
    arc = additive(n, [(100.0 * k, 1.0 / k ** 0.7, rng.uniform(0, 6.3)) for k in range(1, 40)])
    arc = spectral(arc, lambda f: hp(f, 300, 1) * lp(f, 5000, 1)) * env ** 2
    return norm(fizz) + 0.4 * norm(arc)


# ---------------------------------------------------------------- machine

def render_hum(rng, n):
    """A mains transformer: 50 Hz hum and its 100 Hz buzz, harmonics that wander in level."""
    t = np.arange(n) / SR
    base = np.tanh(2.2 * np.sin(2.0 * np.pi * 50.0 * t))
    buzz = np.abs(np.sin(2.0 * np.pi * 50.0 * t)) ** 6
    buzz = spectral(buzz - buzz.mean(), lambda f: lp(f, 2500, 2) * bell(f, 600, 6, 1.0))
    swell = 0.7 + 0.3 * wander(rng, n, turns(n, 0.4))
    air = spectral(rng.standard_normal(n), lambda f: pink(f) * hp(f, 200, 1) * lp(f, 6000, 1))
    y = 0.6 * norm(spectral(base, lambda f: hp(f, 40, 1))) + norm(buzz) * swell + 0.08 * norm(air)
    return y


def render_motor(rng, n):
    """A small motor and fan: rotation harmonics, a blade-pass whine and gear mesh, wobbling."""
    fr = cycles(46.0, n)
    wob = 0.006 * wander(rng, n, turns(n, 0.8))
    ph = 2.0 * np.pi * np.cumsum(fr * (1.0 + wob)) / SR
    ph *= np.round(ph[-1] / (2 * np.pi)) * 2 * np.pi / ph[-1]
    y = np.zeros(n)
    for k, a in [(1, 0.5), (2, 0.4), (3, 0.2), (7, 1.0), (14, 0.35), (21, 0.15), (23, 0.3), (46, 0.12)]:
        if k * fr < 0.45 * SR:
            y += a * np.sin(k * ph + rng.uniform(0, 6.3))
    air = spectral(rng.standard_normal(n), lambda f: pink(f) * hp(f, 150, 1) * lp(f, 7000, 1))
    air *= 1.0 + 0.5 * np.sin(7 * ph)
    return norm(y) + 0.45 * norm(air)


def render_clock(rng, n):
    """A mechanical clock: tick and tock at four a second, the escapement's whir, a small room."""
    period = SR / 4.0
    times = np.arange(0, n, period) + 0.3 * period

    def tick(i):
        lo = i % 2 == 1
        base = [1600, 2900, 4800] if lo else [2100, 3400, 5700]
        modes = [(f * rng.uniform(0.98, 1.02), rng.uniform(0.006, 0.016), 1.0 / (1 + j)) for j, f in enumerate(base)]
        modes.append((620.0, 0.014, 0.5))
        return modal(rng, modes, (0.8 if lo else 1.0) * rng.uniform(0.9, 1.0), click=0.6, click_ms=0.5)

    ticks = place(n, times, tick)
    whir = spectral(rng.standard_normal(n), lambda f: bp(f, 1100, 1.2))
    whir *= 0.4 + 0.6 * (0.5 + 0.5 * np.cos(2.0 * np.pi * 4.0 * np.arange(n) / SR)) ** 4
    return norm(reverb(rng, ticks, 0.45, 0.18, lowcut=300, highcut=7000)) + 0.08 * norm(whir)


def render_data(rng, n):
    """Machines talking: modem chirps, bit-rate noise, beeps and a disk seeking, cut together."""
    y = np.zeros(n)
    t0 = 0
    while t0 < n:
        m = int(rng.uniform(0.03, 0.22) * SR)
        kind = rng.integers(0, 4)
        i = np.arange(m)
        if kind == 0:   # FSK: a band-limited square between two tones at a bit rate
            baud = rng.choice([300, 600, 1200])
            bits = rng.integers(0, 2, m // int(SR / baud) + 2)
            f = np.where(bits[i // int(SR / baud)] == 1, rng.uniform(1100, 1400), rng.uniform(2000, 2400))
            ph = 2.0 * np.pi * np.cumsum(f) / SR
            seg = sum(np.sin(k * ph) / k for k in (1, 3, 5, 7) if k * 2400 < 18000) * 0.5
        elif kind == 1:   # sample-and-hold noise, a low bit rate
            hold = int(SR / rng.uniform(1500, 7000))
            seg = np.repeat(rng.uniform(-1, 1, m // hold + 1), hold)[:m] * 0.5
            seg = spectral(np.r_[seg, np.zeros(256)], lambda f: lp(f, 9000, 2))[:m]
        elif kind == 2:   # a beep or two
            f = rng.choice([1000.0, 1500.0, 2000.0, 2800.0, 3300.0])
            seg = 0.35 * np.sin(2.0 * np.pi * f * i / SR) * (np.sin(2 * np.pi * rng.uniform(15, 40) * i / SR) > -0.2)
        else:   # a head seeking: rapid clicks
            seg = np.zeros(m)
            seg[::int(SR / rng.uniform(80, 400))] = 1.0
            seg = spectral(np.r_[seg, np.zeros(256)], lambda f: bp(f, 2500, 1.5))[:m] * 3.0
        fade = np.minimum(1.0, np.minimum(i, m - 1 - i) / (0.002 * SR))
        idx = (t0 + i) % n
        y[idx] += seg * fade
        t0 += m + int(rng.uniform(0.0, 0.05) * SR)
    floor = spectral(rng.standard_normal(n), lambda f: hp(f, 2000, 1) * lp(f, 10000, 1))
    return norm(spectral(y, lambda f: hp(f, 120, 1) * lp(f, 12000, 2))) + 0.08 * norm(floor)


# ---------------------------------------------------------------- tonal

C3 = 130.8128


def render_drone(rng, n):
    """A dark tonal drone on C: two slightly detuned saws and a fifth through a slow filter sweep."""
    partials = []
    for root, detune, amp in [(C3 / 2, 0.0, 1.0), (C3 / 2, 0.35, 0.9), (C3, -0.5, 0.6), (C3 * 1.5, 0.25, 0.35)]:
        for k in range(1, 60):
            f = (root + detune) * k
            if f > 9000:
                break
            partials.append((f, amp / k, rng.uniform(0, 6.3)))
    y = additive(n, partials)
    sweep = wander(rng, n, turns(n, 0.3))

    def gain(c, f):
        return lp(f, 500.0 * 2.0 ** (1.2 * sweep[c]), 2) * bell(f, 1200.0 * 2.0 ** sweep[c], 4, 0.6)

    y = stft_filter(y, gain)
    air = spectral(rng.standard_normal(n), lambda f: bp(f, 800, 0.9))
    return norm(y) + 0.05 * norm(air)


def render_shimmer(rng, n):
    """A high glassy shimmer on C: harmonics of C5 and C6 twinkling in and out, slightly detuned."""
    t = np.arange(n) / SR
    y = np.zeros(n)
    for root in (C3 * 4, C3 * 8):
        for k in (1, 2, 3, 4, 5, 6, 8):
            for d in (-0.5, 0.5):
                f = cycles(root * k + d * (1.0 + 0.3 * k), n)
                if f > 15000:
                    continue
                twinkle = (0.5 + 0.5 * wander(rng, n, turns(n, rng.uniform(0.4, 1.6)))) ** 3
                y += twinkle * np.sin(2.0 * np.pi * f * t + rng.uniform(0, 6.3)) / k ** 0.8
    air = spectral(rng.standard_normal(n), lambda f: hp(f, 6000, 2) * lp(f, 14000, 1))
    return norm(reverb(rng, y, 1.8, 0.35, lowcut=800, highcut=12000)) + 0.04 * norm(air)


def render_bowl(rng, n):
    """A singing bowl on C, rubbed: inharmonic modes in beating pairs, swelling with the stroke."""
    f0 = C3
    t = np.arange(n) / SR
    y = np.zeros(n)
    stroke = 0.75 + 0.25 * wander(rng, n, turns(n, 0.5))
    for j, (r, a) in enumerate([(1.0, 1.0), (2.76, 0.7), (5.40, 0.4), (8.93, 0.22), (13.34, 0.12), (18.64, 0.06)]):
        split = (0.7 + 0.5 * j) * rng.uniform(0.8, 1.2)
        for s in (-0.5, 0.5):
            f = cycles(f0 * r + s * split, n)
            y += a * np.sin(2.0 * np.pi * f * t + rng.uniform(0, 6.3))
    y *= stroke
    rub = spectral(rng.standard_normal(n), lambda f: bp(f, f0 * 2.76, 6.0) + 0.5 * bp(f, f0, 8.0)) * stroke
    return norm(y) + 0.06 * norm(rub)


# ---------------------------------------------------------------- levelling and measurement

def weighting(f):
    return hp(f, 60, 2) * (1.0 + (10.0 ** (4.0 / 20.0) - 1.0) * f * f / (f * f + 1500.0 ** 2))


def loudness_db(x):
    return 20.0 * np.log10(max(rms(spectral(x, weighting)), 1e-12))


def limit(x, ceiling):
    """Circular peak limiter: a gain curve that is at most ceiling/|x| everywhere, smoothed over
    1.5 ms (a moving average of a moving minimum over the same span never exceeds it)."""
    need = np.minimum(1.0, ceiling / np.maximum(np.abs(x), 1e-12))
    span = int(0.0015 * SR) | 1
    g = uniform_filter1d(minimum_filter1d(need, span, mode="wrap"), span, mode="wrap")
    return x * g, float(np.min(need))


def finish(x):
    """Level to TARGET_DB weighted loudness, peaks under the ceiling. Returns int16."""
    x = x - x.mean()
    for _ in range(6):
        x = x * 10.0 ** ((TARGET_DB - loudness_db(x)) / 20.0)
        over = np.max(np.abs(x)) / CEILING
        if over > 10.0 ** (MAX_LIMIT_DB / 20.0):   # too peaky to reach the target: sit lower
            x = x * 10.0 ** (MAX_LIMIT_DB / 20.0) / over
        x, _ = limit(x, CEILING * 0.999)
    x = x * 10.0 ** (min(0.0, TARGET_DB - loudness_db(x)) / 20.0)
    pcm = np.round(x * 32767.0)
    return np.clip(pcm, -32768, 32767).astype(np.int16)


def longest_run(mask):
    """Longest run of True, counted across the loop point."""
    if mask.all():
        return len(mask)
    m = np.roll(mask, -int(np.argmin(mask)))
    best = run = 0
    for v in m:
        run = run + 1 if v else 0
        best = max(best, run)
    return best


def measure(pcm):
    x = pcm.astype(float) / 32768.0
    n = len(x)
    level = rms(x)
    frame = int(0.01 * SR)
    fr = x[:n - n % frame].reshape(-1, frame)
    quiet = 20.0 * np.log10(np.sqrt(np.mean(fr ** 2, axis=1)) + 1e-12) < -50.0
    spec = np.abs(np.fft.rfft(x)) ** 2
    f = freqs(n)
    return {
        "dur": n / SR,
        "peak": 20.0 * np.log10(np.max(np.abs(x))),
        "rms": 20.0 * np.log10(level),
        "loud": loudness_db(x),
        "centroid": float(np.sum(f * spec) / np.sum(spec)),
        "silence": 10 * longest_run(quiet),
        "seam": abs(x[0] - x[-1]) / level,
        "step": float(np.max(np.abs(np.diff(x)))) / level,
    }


TEXTURES = [
    # name, category, seconds, seed, render
    ("Rain", "organic", 5.0, 101, render_rain),
    ("Drips", "organic", 6.0, 102, render_drips),
    ("Stream", "organic", 5.0, 103, render_stream),
    ("Wind", "organic", 6.0, 104, render_wind),
    ("Fire", "organic", 5.0, 105, render_fire),
    ("Paper", "foley", 5.0, 201, render_paper),
    ("Sand", "foley", 4.5, 202, render_sand),
    ("Gravel", "foley", 5.5, 203, render_gravel),
    ("Glass", "foley", 5.0, 204, render_glass),
    ("Vinyl", "noise", 5.4, 301, render_vinyl),
    ("Tape", "noise", 4.5, 302, render_tape),
    ("Radio", "noise", 5.0, 303, render_radio),
    ("Crackle", "noise", 4.5, 304, render_crackle),
    ("Hum", "machine", 5.0, 401, render_hum),
    ("Motor", "machine", 4.5, 402, render_motor),
    ("Clock", "machine", 5.0, 403, render_clock),
    ("Data", "machine", 5.0, 404, render_data),
    ("Drone", "tonal", 6.0, 501, render_drone),
    ("Shimmer", "tonal", 6.0, 502, render_shimmer),
    ("Bowl", "tonal", 6.0, 503, render_bowl),
]

HEADER = ("| Texture | Category | Dur s | Peak dBFS | RMS dBFS | Loudness dB | Centroid Hz "
          "| Longest silence ms | Seam | Max step |")


def table_row(name, cat, s):
    return (f"| {name} | {cat} | {s['dur']:.2f} | {s['peak']:.2f} | {s['rms']:.1f} | {s['loud']:.1f} "
            f"| {s['centroid']:.0f} | {s['silence']} | {s['seam']:.3f} | {s['step']:.2f} |")


def write_sheet(rows, total):
    lines = [
        "# Patina factory textures",
        "",
        "Generated by plugins/Patina/tools/make_textures.py, Peacock, MIT",
        "",
        "Every sound is synthesised or physically modelled from scratch by the script (no recorded",
        "or downloaded audio). Mono, 44.1 kHz, 16-bit PCM, each file a seamless loop, levelled to a",
        f"weighted loudness of {TARGET_DB:.0f} dB with peaks under -1 dBFS (a texture whose peaks would need",
        f"more than {MAX_LIMIT_DB:.0f} dB of limiting sits lower). The tonal ones are on C.",
        "Regenerate with `.venv/bin/python -I plugins/Patina/tools/make_textures.py`; fixed seeds",
        "give identical files.",
        "",
        "| Texture | What it is |",
        "|---|---|",
        *[f"| {name.lower()}.wav | {about} |" for name, _, about, _ in rows],
        "",
        "## Measurements",
        "",
        HEADER,
        "|---|---|---|---|---|---|---|---|---|---|",
        *[table_row(name, cat, s) for name, cat, _, s in rows],
        "",
        f"Total {total / 1e6:.2f} MB. Loudness: RMS after a 60 Hz high pass and a +4 dB shelf above",
        "1.5 kHz. Centroid: power-weighted mean frequency. Silence: longest run of 10 ms frames under",
        "-50 dBFS, across the loop point. Seam: |last sample - first sample| / RMS, the jump at the",
        "loop point. Max step: the largest |first difference| / RMS anywhere.",
        "",
    ]
    (OUT_DIR / "TEXTURES.md").write_text("\n".join(lines))


def main():
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    rows = []
    total = 0
    print(HEADER)
    for name, cat, seconds, seed, render in TEXTURES:
        rng = np.random.default_rng(seed)
        n = frames(seconds)
        x = render(rng, n)
        assert len(x) == n and np.all(np.isfinite(x)), name
        path = OUT_DIR / f"{name.lower()}.wav"
        wavfile.write(path, SR, finish(x))
        rate, pcm = wavfile.read(path)
        assert rate == SR and pcm.dtype == np.int16 and pcm.ndim == 1 and len(pcm) == n
        total += path.stat().st_size
        s = measure(pcm)
        rows.append((name, cat, render.__doc__.strip(), s))
        print(table_row(name, cat, s), flush=True)
    assert total < CONTENT_BUDGET, f"textures take {total} bytes, over the {CONTENT_BUDGET} budget"
    write_sheet(rows, total)
    print(f"wrote {len(rows)} textures to {OUT_DIR}, {total / 1e6:.2f} MB")


if __name__ == "__main__":
    main()
