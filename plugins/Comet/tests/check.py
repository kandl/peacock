#!/usr/bin/env python3
"""Comet sound checks: renders scenarios through tools/render/render (and tests/fx_host.cpp) and
measures them.

Run from anywhere with the workspace venv:
    .venv/bin/python -I plugins/Comet/tests/check.py [--only name,name] [--keep DIR]

Each check prints one line: name, PASS/FAIL, the numbers. Exit code 1 if any check fails.

The checks, and what each one is really asking:

  head      Is the head a spherical head? At 0, 45, 90 and 135 degrees the interaural time
            difference must be Woodworth's (a / c)(theta + sin theta) within 20 us, and the
            level difference in five octave bands the Brown-Duda head-shadow model's within
            0.5 dB. The exact rigid sphere (Rayleigh's series, ears at +-90) is printed beside
            them for reference. Elevation and front/back: the pinna notch climbs with height,
            and a source behind is darker than its mirror image in front.
  doppler   A 1 kHz tone on a fly-by: the frequency heard at every moment equals
            f c / (c + v_r) for the radial speed at the time the sound left the source, within
            a cent on speakers. The textbook f c / (c - v) at the fastest approach is printed.
            Doppler is bounded: a jump across the room bends a tone at most +5 / -3.9 st.
  sync      A synced circle turns once per Division, locked to the bar: 1/1 at 120 bpm and
            1/2 at 90 bpm; it starts in phase mid-song; it free-runs at tempo when stopped.
  ripple    A source circling at constant distance keeps its loudness (K-weighted, both
            modes, standing and moving), and the mono sum of the headphone output over a circle.
  distance  Level follows the distance law with its near-field limit; air darkens far sounds;
            the direct-to-room ratio falls with distance; Room 0 is off.
  bounded   Room and Size at 100 for 20 s of noise: no runaway, no NaN, the tail dies.
  clicks    Path and Mode switches, jumps of every position control, Sync, Division, Phase,
            Rate and every colour control, program changes and the untouched paths: no clicks.
  spread    Spread 180 puts the input's left on the left and its right on the right; Spread 0
            makes them one source; a mono input works.
  latency   The reported latency is the real one, wet and dry.
  recall    Every program, dumped out of the plugin, equals the same values set by name, sample
            for sample; program 0 is Init and equals the defaults.
  names     Init, then category blocks of tagged names, 24 characters at most.
  distinct  Every pair of programs differs in at least two parameters.
  programs  Every program on a drum loop over a pad: finite, under 0 dBFS, not silent, no DC,
            inside the bank's loudness window; Init and one per category at blocks 32/128/512.
  cpu       Init, the costliest program and the worst settings within the budget.
  dice      Each Dice Mode moves only its group, never Output, Mix, Mode or Dice Mode, springs
            back, and every roll sounds within 10 dB of Init.
  dicemode  A program change leaves Dice Mode alone.
  dicereports  A roll reaches the host, within the 12-per-tick budget.

tests/fx_host.cpp (compiled on demand) plays a fixed input with a transport that can start
mid-song or stand still, and reads every parameter back, which the render harness cannot.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile

import numpy as np
from scipy.io import wavfile
from scipy.signal import butter, csd, hilbert, lfilter, sosfilt, sosfiltfilt, welch
from scipy.special import eval_legendre, spherical_jn, spherical_yn

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Comet", "build", "native",
                   "comet.dylib" if sys.platform == "darwin" else "comet.so")
SDK = os.path.join(ROOT, "vendor", "mpc-plugin-builder-sdk")
SR = 44100
BPM = 120.0
LATENCY = 16                     # PluginInfo.latencySamples

A_HEAD, C_SOUND = 0.0875, 343.0  # comet_dsp.h: kHeadRadius, kSoundSpeed

# The set's peak rule (docs/DESIGN.md): no program, roll or corner reaches -1 dBFS. The wet's
# knee (comet_dsp.h's kneeClip, on the wet alone) holds it at Mix 100 and the programs' levels
# hold the mixed sum, so the checks ask for the rule itself rather than for full scale.
PEAK_CEILING_DBFS = -1.0

OUT_DIR = None


def render(name, *args, seconds=8.0, block=128, base=()):
    """Render with the harness; returns (stats dict, stereo float array [n, 2])."""
    path = os.path.join(OUT_DIR, name + ".wav")
    cmd = [RENDER, LIB, "--seconds", str(seconds), "--block", str(block), "--out", path] + \
        sum((["--set", v] for v in base), []) + list(args)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("render failed: %s\n%s" % (" ".join(cmd), p.stderr))
    stats = json.loads(p.stdout.strip().splitlines()[-1])
    sr, x = wavfile.read(path)
    assert sr == SR
    return stats, x.astype(np.float64)


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def pdb(x):
    return 10.0 * np.log10(max(float(x), 1e-24))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


results = []


def report(name, ok, **numbers):
    results.append((name, ok, numbers))
    fmt = ", ".join("%s=%s" % (k, ("%.4g" % v) if isinstance(v, float) else v) for k, v in numbers.items())
    print("%-30s %s  %s" % (name, "PASS" if ok else "FAIL", fmt), flush=True)


def write_wav(name, y):
    path = os.path.join(OUT_DIR, name + ".wav")
    if y.ndim == 1:
        y = np.stack([y, y], axis=1)
    wavfile.write(path, SR, y.astype(np.float32))
    return path


def write_f32(name, y):
    path = os.path.join(OUT_DIR, name + ".f32")
    if y.ndim == 1:
        y = np.stack([y, y], axis=1)
    y.astype(np.float32).tofile(path)
    return path


# --------------------------------------------------------------------------- test signals

_SIGNALS = {}


def multisine(seconds=12.0):
    """A pink multisine on a 10 Hz grid, 20 Hz..20 kHz, random phases, the same in both channels:
    it repeats every 0.1 s, so its power over any whole number of periods is exactly constant
    and a level measured over 0.4 s has no noise in it. That is what lets a 0.1 dB ripple be
    seen at all."""
    key = ("ms", seconds)
    if key not in _SIGNALS:
        t = np.arange(int(seconds * SR)) / SR
        rng = np.random.default_rng(11)
        y = np.zeros_like(t)
        for k in range(2, 2001):
            f = 10.0 * k
            y += np.sin(2 * np.pi * f * t + rng.uniform(0, 2 * np.pi)) / np.sqrt(f)
        y *= 0.1 / rms(y)
        _SIGNALS[key] = write_wav("multisine_%d" % seconds, y)
    return _SIGNALS[key]


def pad_input():
    """A smooth chord: four sines (G3 B3 D4 G4), slowly swelling, 16 s, the right channel a few
    samples late. Nothing above 400 Hz, so anything a 9 kHz high pass finds was made by the
    plugin (Doppler at its bound lifts 400 Hz to 530)."""
    if "pad" not in _SIGNALS:
        t = np.arange(int(16 * SR)) / SR
        swell = 0.85 + 0.15 * np.sin(2 * np.pi * 0.3 * t)
        y = sum(0.07 * np.sin(2 * np.pi * f * t + k) for k, f in enumerate((196.0, 246.94, 293.66, 392.0)))
        y = y * swell
        st = np.stack([y, np.roll(y, 37)], axis=1)
        _SIGNALS["pad"] = write_wav("pad", st)
        _SIGNALS["pad_f32"] = write_f32("pad", st)
    return _SIGNALS["pad"]


def src(name):
    return pad_input() if name == "pad" else name


def kweight(x):
    """ITU-R BS.1770 K-weighting at 44.1 kHz (its pre-filter shelf and RLB high pass)."""
    f0, g, q = 1681.974450955533, 3.999843853973347, 0.7071752369554196
    k = np.tan(np.pi * f0 / SR)
    vh, vb = 10 ** (g / 20), (10 ** (g / 20)) ** 0.4996667741545416
    a0 = 1 + k / q + k * k
    b = [(vh + vb * k / q + k * k) / a0, 2 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0]
    a = [1, 2 * (k * k - 1) / a0, (1 - k / q + k * k) / a0]
    y = lfilter(b, a, x, axis=0)
    f0, q = 38.13547087602444, 0.5003270373238773
    k = np.tan(np.pi * f0 / SR)
    a0 = 1 + k / q + k * k
    return lfilter([1, -2, 1], [1, 2 * (k * k - 1) / a0, (1 - k / q + k * k) / a0], y, axis=0)


# --------------------------------------------------------------------------- the head


def sphere(f, cos_inc):
    """Rigid sphere, plane wave (Rayleigh): pressure at a surface point whose angle from the
    direction the sound comes from has cosine cos_inc, relative to the free field at the centre."""
    mu = 2 * np.pi * np.asarray(f, float) * A_HEAD / C_SOUND
    out = np.zeros(np.shape(mu), complex)
    for m in range(int(np.max(mu)) + 30):
        hp = spherical_jn(m, mu, derivative=True) + 1j * spherical_yn(m, mu, derivative=True)
        out += (2 * m + 1) * (1j) ** (m + 1) * eval_legendre(m, -cos_inc) / hp
    return out / mu ** 2


def woodworth_ms(az):
    lat = np.arcsin(abs(np.sin(np.radians(az))))
    return 1000.0 * A_HEAD / C_SOUND * (lat + np.sin(lat))


def brown_duda_power(f, c):
    """|H|^2 of the plugin's head-shadow shelf for an ear at cos c from its axis: Brown and
    Duda's single-pole shelf (alpha s + beta) / (s + beta), beta = 2c / a, with
    alpha(theta) = 1.05 + 0.95 cos(1.2 theta) normalised to 1 straight ahead, made digital as
    1 + (alpha - 1) x (one-pole high pass at beta / 2 pi)."""
    th = np.arccos(np.clip(c, -1, 1))
    alpha = (1.05 + 0.95 * np.cos(1.2 * th)) / (1.05 + 0.95 * np.cos(1.2 * np.pi / 2))
    g = 1 - np.exp(-2 * np.pi * (C_SOUND / (np.pi * A_HEAD)) / SR)
    z = np.exp(-2j * np.pi * np.asarray(f) / SR)
    hp = 1 - g / (1 - (1 - g) * z)
    return np.abs(1 + (alpha - 1) * hp) ** 2


def xcorr_lag_ms(l, r, maxlag=60):
    """Lag of r behind l at the peak of their cross-correlation, in ms (parabolic peak)."""
    n = len(l)
    cc = np.fft.irfft(np.fft.rfft(l, 2 * n) * np.conj(np.fft.rfft(r, 2 * n)))
    v = np.r_[cc[-maxlag:], cc[:maxlag + 1]]
    k = int(np.argmax(v))
    if 0 < k < len(v) - 1:
        k = k + 0.5 * (v[k - 1] - v[k + 1]) / (v[k - 1] - 2 * v[k] + v[k + 1])
    return -(k - maxlag) / SR * 1000.0


BANDS = (500, 1000, 2000, 4000, 8000)


def check_head():
    worst_itd, worst_ild, rows = 0.0, 0.0, []
    for az in (0, 45, 90, 135):
        _, x = render("head_%d" % az, "--in", "noise", "--set", "Path=Manual", "--set", "Azimuth=%d" % az,
                      "--set", "Room=0", "--set", "Distance=10", "--set", "Mode=Headphones", seconds=4.0)
        l, r = x[SR:, 0], x[SR:, 1]
        itd = xcorr_lag_ms(r, l)              # the left ear lags a source on the right
        wood = woodworth_ms(az)
        worst_itd = max(worst_itd, abs(itd - wood))
        # The low-frequency ITD (phase delay 150..700 Hz) beside the exact sphere's, which is
        # about 1.5 x Woodworth there: the shelf's phase adds some of that difference.
        f, prl = csd(r, l, fs=SR, nperseg=8192)
        m = (f > 150) & (f < 700)
        pd_plugin = float(np.median(-np.unwrap(np.angle(prl[(f > 20) & (f < 2000)]))[m[(f > 20) & (f < 2000)]]
                                    / (2 * np.pi * f[m]) * 1000))
        th = np.radians(az)
        hs = sphere(f[m], -np.sin(th)) / sphere(f[m], np.sin(th))      # left over right
        pd_sphere = float(np.median(np.angle(hs) / (2 * np.pi * f[m]) * 1000))
        _, pl = welch(l, fs=SR, nperseg=8192)
        _, pr = welch(r, fs=SR, nperseg=8192)
        lat = np.sin(th)
        d = 10.0
        px = d * np.sin(th)
        py = d * np.cos(th)
        prox_db = 20 * np.log10(np.hypot(px + A_HEAD, py) / np.hypot(px - A_HEAD, py))   # d / rR over d / rL
        ilds = []
        for fc in BANDS:
            band = (f > fc / np.sqrt(2)) & (f < fc * np.sqrt(2))
            got = pdb(pr[band].sum() / pl[band].sum())
            fs = np.geomspace(fc / np.sqrt(2), fc * np.sqrt(2), 60)
            model = pdb(brown_duda_power(fs, lat).mean() / brown_duda_power(fs, -lat).mean()) + prox_db
            exact = pdb((np.abs(sphere(fs, np.sin(th))) ** 2).mean() / (np.abs(sphere(fs, -np.sin(th))) ** 2).mean())
            worst_ild = max(worst_ild, abs(got - model))
            ilds.append("%d:%+.1f/%+.1f/%+.1f" % (fc, got, model, exact))
        rows.append("%d deg ITD %.3f ms (Woodworth %.3f; LF phase %.3f, sphere %.3f) ILD R-L plugin/model/sphere %s"
                    % (az, itd, wood, pd_plugin, pd_sphere, " ".join(ilds)))
    for row in rows:
        print("    " + row)
    report("head_itd_woodworth", worst_itd < 0.02, worst_error_ms=worst_itd)
    report("head_ild_brown_duda", worst_ild < 0.5, worst_error_db=worst_ild)

    # Height: the notch climbs with elevation and is at least 6 dB deep at ear level.
    notches = []
    flat_in = None
    for el in (-30, 0, 30, 60):
        _, x = render("elev_%d" % el, "--in", "noise", "--set", "Path=Manual", "--set", "Elevation=%d" % el,
                      "--set", "Room=0", "--set", "Distance=2", seconds=4.0)
        f, p = welch(x[SR:, 0], fs=SR, nperseg=4096)
        if flat_in is None:
            _, dry = render("elev_dry", "--in", "noise", "--set", "Mix=0", seconds=4.0)
            _, flat_in = welch(dry[SR:, 0], fs=SR, nperseg=4096)
        h = 10 * np.log10(p / flat_in)
        m = (f > 3500) & (f < 16000)
        # The notch against the response's own trend (a straight line in log f over the band).
        lf = np.log(f[m])
        trend = np.polyval(np.polyfit(lf, h[m], 1), lf)
        k = int(np.argmin(h[m] - trend))
        notches.append((el, float(f[m][k]), float(trend[k] - h[m][k])))
    rising = all(b[1] > a[1] for a, b in zip(notches, notches[1:]))
    report("head_pinna_notch_climbs", rising and notches[1][2] > 6.0,
           notch_hz_by_elevation=" ".join("%+d:%.0f" % (e, hz) for e, hz, _ in notches),
           depth_db_at_0=notches[1][2])

    # Behind: 30 and 150 degrees have the same angle from the ears (same ITD and ILD); only the
    # back shelf tells them apart. 5..10 kHz against 300..800 Hz, back minus front.
    tilt = {}
    for az in (30, 150):
        _, x = render("fb_%d" % az, "--in", "noise", "--set", "Path=Manual", "--set", "Azimuth=%d" % az,
                      "--set", "Room=0", "--set", "Distance=2", seconds=4.0)
        f, p = welch(x[SR:].sum(axis=1), fs=SR, nperseg=4096)
        tilt[az] = pdb(p[(f > 5000) & (f < 10000)].mean()) - pdb(p[(f > 300) & (f < 800)].mean())
    darker = tilt[30] - tilt[150]
    report("head_behind_is_darker", 3.0 < darker < 9.0, back_vs_front_high_band_db=-darker)


# --------------------------------------------------------------------------- Doppler


def inst_freq(sig, lo=600, hi=1700):
    sos = butter(4, [lo, hi], "band", fs=SR, output="sos")
    a = hilbert(sosfiltfilt(sos, sig))
    return np.gradient(np.unwrap(np.angle(a))) * SR / (2 * np.pi), np.abs(a)


def check_doppler():
    rate, f0 = 0.25, 1000.0
    for mode, tol in (("Speakers", 1.0), ("Headphones", 8.0)):
        for D, W, dop in ((5, 100, 100), (2, 50, 100), (2, 50, 200)):
            _, x = render("dop_%s_%g_%d_%d" % (mode, D, W, dop), "--in", "sine:1000", "--set", "Path=Fly-by",
                          "--set", "Sync=0", "--set", "Rate=%g" % rate, "--set", "Distance=%g" % D,
                          "--set", "Width=%d" % W, "--set", "Room=0", "--set", "Mode=" + mode,
                          "--set", "Doppler=%d" % dop, seconds=9.0)
            sig = x[:, 0] if mode == "Speakers" else x.mean(axis=1)
            fi, _ = inst_freq(sig)
            k = dop / 100.0
            # Comet.cpp flybyHalfLength: the run is Distance x (1.5 + 8.5 Width), no faster than
            # a fifth of the speed of sound, no longer than 60 m each way.
            X = min(D * (1.5 + 8.5 * W / 100.0), 0.2 * C_SOUND / max(k, 0.25) / rate * 0.5, 60.0)
            v = 2 * X * rate
            t = np.arange(len(sig)) / SR
            tau = np.zeros_like(t)
            for _ in range(8):                      # emission time: t_e = t - tau(t_e)
                fe = (rate * (t - tau)) % 1.0
                tau = k * (np.hypot(X * (2 * fe - 1), D) - D) / C_SOUND
            fe = (rate * (t - tau)) % 1.0
            xe = X * (2 * fe - 1)
            vr = k * v * xe / np.hypot(xe, D)        # radial speed, + receding, Doppler-scaled
            pred = f0 * C_SOUND / (C_SOUND + vr)
            m = (t > 4.0 + 0.15 / rate) & (t < 4.0 + 0.85 / rate)
            err = 1200 * np.log2(fi[m] / pred[m])
            i = int(np.argmin(vr[m]))               # fastest approach in the window
            report("doppler_%s_D%g_W%d_k%d" % (mode.lower(), D, W, dop),
                   float(np.percentile(np.abs(err), 99)) < tol,
                   speed_ms=v, err_cents_p99=float(np.percentile(np.abs(err), 99)),
                   measured_hz="%.1f..%.1f" % (np.percentile(fi[m], 0.5), np.percentile(fi[m], 99.5)),
                   at_fastest_approach="%.1f Hz vs f c/(c - v_r) %.1f (v_r %.1f m/s)"
                   % (fi[m][i], f0 * C_SOUND / (C_SOUND + vr[m][i]), -vr[m][i]))

    # Bounded: Manual, the tone jumps across the room and back at Doppler 200 %. The delay may
    # change by at most 0.25 sample per sample: 1 / 0.75 = +4.98 st, 1 / 1.25 = -3.86 st.
    _, x = render("dop_jumps", "--in", "sine:1000", "--set", "Path=Manual", "--set", "Mode=Speakers",
                  "--set", "Room=0", "--set", "Doppler=200", "--set", "Distance=0.5",
                  "--at", "2:Distance=30", "--at", "4:Distance=0.5", "--at", "6:Azimuth=180",
                  "--at", "7:Path=Fly-by", "--at", "8:Path=Manual", seconds=10.0)
    fi, env = inst_freq(x[:, 0], 500, 2000)
    m = (np.arange(len(fi)) > SR) & (env > 0.05 * env.max())
    st = 12 * np.log2(fi[m] / 1000.0)
    report("doppler_bounded_on_jumps", st.max() < 5.05 and st.min() > -3.95,
           semitones="%.2f..%.2f" % (st.min(), st.max()), bound="-3.86..+4.98")


# --------------------------------------------------------------------------- sync


def balance(x, win=441):
    """(R^2 - L^2) / (R^2 + L^2) in 10 ms windows: sin(pi/2 sin az) for the speakers' pan."""
    n = len(x) // win
    e = np.square(x[: n * win]).reshape(n, win, 2).mean(axis=1)
    return (e[:, 1] - e[:, 0]) / (e[:, 1] + e[:, 0] + 1e-20), win / SR


def up_crossings(b, dt):
    """Times where the balance crosses zero upwards (the source passing the front, to the right)."""
    out = []
    for i in range(1, len(b)):
        if b[i - 1] < 0 <= b[i]:
            out.append((i - 1 + b[i - 1] / (b[i - 1] - b[i])) * dt + dt / 2)
    return np.array(out)


def noise_f32():
    if "noise_f32" not in _SIGNALS:
        rng = np.random.default_rng(5)
        _SIGNALS["noise_f32"] = write_f32("noise", 0.2 * rng.uniform(-1, 1, int(12 * SR)))
    return _SIGNALS["noise_f32"]


def check_sync():
    base = ["--set", "Path=Circle", "--set", "Mode=Speakers", "--set", "Room=0", "--set", "Sync=1"]
    lat = LATENCY / SR
    for bpm, div, period in ((120, "1/1", 2.0), (90, "1/2", 4.0 / 3.0), (120, "1/8T", 1.0 / 6.0)):
        _, x = render("sync_%d_%s" % (bpm, div.replace("/", "_").replace(" ", "")), "--in", "noise", *base,
                      "--set", "Division=" + div, "--bpm", str(bpm), seconds=8.0)
        win = 441 if period > 1 else 147
        b, dt = balance(x, win)
        ups = up_crossings(b, dt)
        ups = ups[ups > 0.5]
        per = float(np.mean(np.diff(ups)))
        # Bar-locked: the front crossing lands on a whole number of periods from the downbeat.
        ph = (ups - lat) / period
        ph_err_ms = float(np.max(np.abs(ph - np.round(ph)))) * period * 1000
        report("sync_%dbpm_%s" % (bpm, div.replace(" ", "")), abs(per / period - 1) < 0.002 and ph_err_ms < 6.0,
               period_s=per, expected_s=period, worst_phase_error_ms=ph_err_ms)

    # Free rate: 0.5 Hz is 2 s.
    _, x = render("sync_free", "--in", "noise", *base, "--set", "Sync=0", "--set", "Rate=0.5", seconds=8.0)
    ups = up_crossings(*balance(x))
    per = float(np.mean(np.diff(ups[ups > 0.5])))
    report("sync_free_rate_0.5hz", abs(per / 2.0 - 1) < 0.002, period_s=per)

    # Mid-song: the song is 1.5 bars in at the first sample, so the circle is half way round
    # (behind) and passes the front half a bar later, at 1.0 s.
    stats, x, _, _ = host("sync_midsong", "--start-ppq", "6", sets=["Path=Circle", "Mode=Speakers", "Room=0"],
                          inp=noise_f32(), seconds=6.0)
    ups = up_crossings(*balance(x))
    first = float(ups[0]) if len(ups) else -1.0
    report("sync_starts_in_phase_mid_song", abs(first - 1.0 - lat) < 0.006, first_front_pass_s=first,
           expected_s=1.0 + lat)

    # Stopped: no bar to lock to, so it runs freely at the tempo's rate.
    stats, x, _, _ = host("sync_stopped", "--stopped", sets=["Path=Circle", "Mode=Speakers", "Room=0"],
                          inp=noise_f32(), seconds=8.0)
    ups = up_crossings(*balance(x))
    per = float(np.mean(np.diff(ups))) if len(ups) > 1 else 0.0
    report("sync_stopped_free_runs_at_tempo", abs(per / 2.0 - 1) < 0.002, period_s=per)


# --------------------------------------------------------------------------- loudness over a circle


def check_ripple():
    inp = multisine(20.0)
    worst = {}
    for mode in ("Headphones", "Speakers"):
        lv, mono = [], []
        for az in range(-180, 180, 15):
            _, x = render("rip_%s_%d" % (mode, az), "--in", inp, "--set", "Path=Manual", "--set", "Azimuth=%d" % az,
                          "--set", "Room=0", "--set", "Mode=" + mode, "--set", "Distance=2", seconds=2.0)
            y = kweight(x)[SR:]
            lv.append(pdb(np.mean(np.sum(y ** 2, axis=1))))
            mono.append(pdb(np.mean(kweight(x.mean(axis=1))[SR:] ** 2)))
        lv, mono = np.array(lv), np.array(mono)
        front = 12                                    # index of 0 degrees
        rip = float(lv.max() - lv.min())
        worst[mode] = rip
        report("ripple_standing_%s" % mode.lower(), rip < 0.6, ripple_db=rip,
               sides_db=float(lv[6] - lv[front]), back_db=float(lv[0] - lv[front]))
        msum = mono - mono[front]
        report("mono_sum_%s" % mode.lower(), msum.min() > -4.5, worst_db=float(msum.min()),
               at_deg=int(-180 + 15 * int(np.argmin(msum))), back_db=float(msum[0]))

        # Moving: Circle at 0.125 Hz, two turns, in 20 bins of 0.4 s (18 degrees), each bin the
        # mean of the two turns.
        _, x = render("rip_moving_%s" % mode, "--in", inp, "--set", "Path=Circle", "--set", "Sync=0",
                      "--set", "Rate=0.125", "--set", "Room=0", "--set", "Mode=" + mode, seconds=18.0)
        y = np.sum(kweight(x) ** 2, axis=1)
        a = int(1.0 * SR) + LATENCY
        bins = y[a: a + 2 * 8 * SR].reshape(2, 20, -1).mean(axis=(0, 2))
        mr = float(pdb(bins.max()) - pdb(bins.min()))
        report("ripple_moving_%s" % mode.lower(), mr < 0.6, ripple_db=mr)


# --------------------------------------------------------------------------- distance and room


def check_distance():
    inp = multisine(12.0)
    dists = (0.5, 1, 2, 4, 8, 16, 30)
    lo, hi = {}, {}
    for d in dists:
        _, x = render("dist_%g" % d, "--in", inp, "--set", "Path=Manual", "--set", "Room=0", "--set", "Mode=Speakers",
                      "--set", "Distance=%g" % d, seconds=2.0)
        f, p = welch(x[SR:, 0], fs=SR, nperseg=8820)
        lo[d] = pdb(p[(f > 100) & (f < 1000)].sum())
        hi[d] = pdb(p[(f > 4000) & (f < 8000)].sum())
    law = {d: 20 * np.log10(np.hypot(2, 0.5) / np.hypot(d, 0.5)) for d in dists}
    err = max(abs((lo[d] - lo[2]) - law[d]) for d in dists)
    report("distance_law", err < 0.3, worst_error_db=err,
           level_db=" ".join("%gm:%+.1f" % (d, lo[d] - lo[2]) for d in dists),
           near_field_limit_db=float(law[0.5]))
    air = [(hi[d] - lo[d]) - (hi[2] - lo[2]) for d in dists]
    report("distance_air_darkens", all(b < a + 0.05 for a, b in zip(air, air[1:])) and air[-1] < -6.0,
           high_vs_low_db=" ".join("%gm:%+.1f" % (d, a) for d, a in zip(dists, air)))

    # Direct-to-room: an impulse, Room 50. Direct = the first 2.5 ms after arrival; the early
    # reflections start 3.4 ms after it at Size 40.
    drr = []
    for d in (1, 2, 4, 8, 16, 30):
        _, x = render("drr_%g" % d, "--in", "click", "--set", "Path=Manual", "--set", "Room=50",
                      "--set", "Distance=%g" % d, seconds=2.0)
        e = np.sum(x ** 2, axis=1)
        a = int(0.1 * SR)
        k = a + LATENCY + int(0.0025 * SR)
        drr.append(pdb(e[a:k].sum() / e[k:].sum()))
    report("distance_direct_to_room_falls", all(b < a for a, b in zip(drr, drr[1:])),
           drr_db=" ".join("%gm:%+.1f" % (d, v) for d, v in zip((1, 2, 4, 8, 16, 30), drr)))
    _, x = render("drr_off", "--in", "click", "--set", "Path=Manual", "--set", "Room=0", seconds=2.0)
    e = np.sum(x ** 2, axis=1)
    a = int(0.1 * SR)
    k = a + LATENCY + int(0.0025 * SR)
    off = pdb(e[k:].sum() / e[a:k].sum())
    report("room_0_is_off", off < -90.0, after_direct_db=off)


def check_bounded():
    stats, x = render("bounded", "--in", "noise", "--in-len", "20", "--set", "Room=100", "--set", "Size=100",
                      "--set", "Path=Wander", "--set", "Drift=100", "--set", "Tone=100", seconds=30.0)
    early = rms(x[5 * SR:10 * SR].ravel())
    late = rms(x[15 * SR:20 * SR].ravel())
    tail = rms(x[25 * SR:].ravel())
    report("bounded_room_100", stats["nonfinite"] == 0 and stats["peak_db"] <= PEAK_CEILING_DBFS
           and db(late) - db(early) < 1.0
           and db(tail) - db(late) < -60.0, peak_dbfs=stats["peak_db"], growth_db=db(late) - db(early),
           tail_5s_after_db=db(tail) - db(late))


# --------------------------------------------------------------------------- clicks


def click_metric(x, t_from, max_hz):
    """Click detector for smooth test signals (Helix's): the output high passed at 9 kHz in 1 ms
    frames, each frame's peak against the 90th percentile within +-250 ms; frames 70 dB under
    the signal RMS ignored. Returns (worst ratio, its time, its level re RMS, jump ratio)."""
    sos = butter(4, 9000, "hp", fs=SR, output="sos")
    a = int(t_from * SR)
    seg = x[a:]
    hp = np.abs(sosfilt(sos, x, axis=0)[a:]).max(axis=1)
    frame = SR // 1000
    n = len(hp) // frame
    f = hp[: n * frame].reshape(n, frame).max(axis=1)
    half = 250
    window = np.lib.stride_tricks.sliding_window_view(np.pad(f, half, mode="edge"), 2 * half + 1)[:n]
    ref = np.percentile(window, 90.0, axis=1)
    sig = rms(seg)
    floor = sig * 10 ** (-70 / 20)
    ratio = np.where(f > floor, f / np.maximum(ref, floor), 0.0)
    i = int(np.argmax(ratio))
    peak = np.abs(seg).max()
    jump = np.abs(np.diff(seg, axis=0)).max() / (2 * np.pi * max_hz / SR * peak)
    return float(ratio[i]), t_from + i / 1000.0, db(f[i] / sig), float(jump)


def at(*pairs):
    return sum((["--at", "%g:%s" % (t, v)] for t, v in pairs), [])


SCENARIOS = {
    "path": (["Sync=0", "Rate=0.5"],
             at((2, "Path=Figure 8"), (3.5, "Path=Swing"), (5, "Path=Fly-by"), (6.5, "Path=Wander"),
                (8, "Path=Manual"), (9.5, "Path=Circle"), (11, "Path=Fly-by"), (12.5, "Path=Swing"))),
    "mode": (["Sync=0", "Rate=0.5"],
             at((2, "Mode=Speakers"), (3.3, "Mode=Headphones"), (4.6, "Path=Fly-by"), (5.5, "Mode=Speakers"),
                (7, "Mode=Headphones"), (8.5, "Path=Swing"), (9.5, "Mode=Speakers"))),
    "place": (["Path=Manual"],
              at((2, "Azimuth=90"), (3, "Azimuth=-90"), (4, "Azimuth=180"), (5, "Elevation=60"),
                 (6, "Elevation=-45"), (7, "Distance=0.5"), (8, "Distance=30"), (9.5, "Distance=2"),
                 (10.5, "Spread=180"), (11.5, "Spread=0"), (12.5, "Azimuth=0"))),
    "motion": (["Sync=1"],
               at((2, "Division=1/16"), (3, "Division=4/1"), (4, "Phase=180"), (5, "Phase=90"), (6, "Sync=0"),
                  (7, "Rate=8"), (8, "Rate=0.1"), (9, "Sync=1"), (10, "Division=1/8T"), (11, "Division=1/1"),
                  (12, "Width=100"), (12.5, "Tilt=90"), (13, "Tilt=-90"))),
    "colour": (["Sync=0", "Rate=0.25"],
               at((2, "Room=100"), (3, "Size=100"), (4, "Size=0"), (5, "Room=0"), (6, "Tone=-100"), (7, "Tone=100"),
                  (8, "Tone=0"), (9, "Doppler=200"), (9.5, "Doppler=0"), (10, "Mix=0"), (11, "Mix=100"),
                  (11.5, "Drift=100"), (12.5, "Output=-24"), (13, "Output=12"), (13.5, "Output=0"))),
}


def check_clicks():
    control = None
    for name, (sets, moves) in SCENARIOS.items():
        for inp, hz in (("sine:220", 400.0), ("pad", 800.0)):
            _, x = render("clicks_%s_%s" % (name, inp.replace(":", "")), "--in", src(inp),
                          *sum((["--set", s] for s in sets), []), *moves, seconds=14.0)
            r, t, lvl, jump = click_metric(x, 1.9, hz)
            report("clicks_%s_%s" % (name, inp.replace(":", "")), r < 4.0, worst_ratio=r, at_s=t,
                   level_db_re_rms=lvl, jump_vs_slope=jump)
            if name == "colour" and inp == "pad":
                control = x

    # Program changes, through one program of each category and back to Init.
    names = params_meta()["programs"]
    firsts = {}
    for i, n in enumerate(names):
        firsts.setdefault(n.split(" ")[0], i)
    picks = sorted(set(firsts.values()) | {len(names) - 1})[1:] + [0]
    events = ["%g:prog:%d" % (1.5 + 0.9 * k, p) for k, p in enumerate(picks)]
    pad_input()
    _, x, _, _ = host("clicks_programs", *events, inp=_SIGNALS["pad_f32"], seconds=min(15.5, 2.5 + 0.9 * len(picks)))
    r, t, lvl, jump = click_metric(x, 1.4, 800.0)
    report("clicks_program_changes", r < 4.0, programs=len(picks), worst_ratio=r, at_s=t, level_db_re_rms=lvl)

    # Positive control (Helix's): a 0.04 dB gain step and a -66 dBFS one-sample tick must be seen.
    at_s = int(5.5 * SR)
    stepped = control.copy()
    stepped[at_s:] *= 0.995
    ticked = control.copy()
    ticked[at_s, 0] += 1e-3
    for label, x in (("gain_step_0.04dB", stepped), ("one_sample_1e-3", ticked)):
        r, t, lvl, jump = click_metric(x, 1.9, 800.0)
        report("clicks_detects_" + label, r > 5.0 and abs(t - 5.5) < 0.05, worst_ratio=r, at_s=t)

    # Untouched: the paths running on their own, the fly-by's retrigger included.
    for path in ("Fly-by", "Wander", "Figure 8", "Swing"):
        _, x = render("clicks_idle_%s" % path.replace(" ", "").replace("-", ""), "--in", src("pad"),
                      "--set", "Path=" + path, "--set", "Sync=1", "--set", "Division=1/2", "--set", "Drift=50",
                      seconds=12.0)
        r, t, lvl, jump = click_metric(x, 1.0, 800.0)
        report("clicks_idle_" + path.replace(" ", "").replace("-", "").lower(), r < 4.0, worst_ratio=r, at_s=t,
               level_db_re_rms=lvl)


# --------------------------------------------------------------------------- spread, mono, latency


def check_spread():
    rng = np.random.default_rng(3)
    n = int(4 * SR)
    noise = 0.2 * rng.uniform(-1, 1, n)
    zero = np.zeros(n)
    only_l = write_wav("only_l", np.stack([noise, zero], 1))
    only_r = write_wav("only_r", np.stack([zero, noise], 1))
    base = ["--set", "Path=Manual", "--set", "Room=0"]
    bal = {}
    for spread in (0, 180):
        for side, inp in (("L", only_l), ("R", only_r)):
            _, x = render("spread_%d_%s" % (spread, side), "--in", inp, *base, "--set", "Spread=%d" % spread,
                          seconds=3.0)
            bal[spread, side] = (db(rms(x[SR:, 1])) - db(rms(x[SR:, 0])), x[SR:])
    same = float(np.abs(bal[0, "L"][1] - bal[0, "R"][1]).max())
    report("spread_0_is_one_source", same < 1e-6, max_diff_l_vs_r_input=same)
    report("spread_180_left_and_right", bal[180, "L"][0] < -6.0 and bal[180, "R"][0] > 6.0,
           left_input_r_minus_l_db=bal[180, "L"][0], right_input_r_minus_l_db=bal[180, "R"][0])

    # Level: as Spread opens, the level holds within 1.5 dB for a mono input (whose sources add
    # in amplitude at Spread 0) and for an uncorrelated stereo one (which add in power).
    lv = {}
    for inp in ("noise", "mono"):
        path = "noise" if inp == "noise" else write_wav("mono_noise", noise)
        for spread in (0, 45, 90, 180):
            stats, _ = render("spread_level_%s_%d" % (inp, spread), "--in", path, "--set", "Spread=%d" % spread,
                              "--set", "Room=0", seconds=4.0)
            lv[inp, spread] = stats["rms_db"]
    span = {inp: max(v for k, v in lv.items() if k[0] == inp) - min(v for k, v in lv.items() if k[0] == inp)
            for inp in ("noise", "mono")}
    report("spread_keeps_level", max(span.values()) < 1.6, stereo_noise_span_db=span["noise"],
           mono_span_db=span["mono"], rms_db=" ".join("%s%d:%.1f" % (k[0], k[1], v) for k, v in lv.items()))

    # Mono input: a centred source in front is centred.
    _, x = render("mono_front", "--in", "sine:440", *base, seconds=3.0)
    b = db(rms(x[SR:, 1])) - db(rms(x[SR:, 0]))
    stats, _ = render("mono_init", "--in", "sine:440", seconds=6.0)
    report("mono_input_works", abs(b) < 0.1 and stats["rms_db"] > -30.0, front_balance_db=b,
           init_rms_db=stats["rms_db"])


def check_latency():
    peaks = {}
    for mix in (0, 100):
        for mode in ("Speakers", "Headphones"):
            _, x = render("lat_%d_%s" % (mix, mode), "--in", "click", "--set", "Path=Manual", "--set", "Room=0",
                          "--set", "Mode=" + mode, "--set", "Mix=%d" % mix, seconds=0.5)
            peaks[mix, mode] = int(np.argmax(np.abs(x[:, 0]))) - int(0.1 * SR)
    ok = all(v == LATENCY for v in peaks.values())
    report("latency_is_reported", ok, reported=LATENCY,
           peaks=" ".join("mix%d/%s:%d" % (k[0], k[1][:4], v) for k, v in peaks.items()))


# --------------------------------------------------------------------------- the bank


FX_HOST_SRC = os.path.join(HERE, "fx_host.cpp")
PARAMS_JSON = os.path.join(ROOT, "plugins", "Comet", "build", "params.json")
IN_SECONDS = 8.0


def params_meta():
    with open(PARAMS_JSON) as f:
        return json.load(f)


def program_index(name):
    return params_meta()["programs"].index(name)


def is_viz(p):
    return not p["automatable"]          # the Viz parameters are the only ones a host cannot automate


def build_fx_host():
    path = os.path.join(OUT_DIR, "fx_host")
    if not os.path.exists(path):
        subprocess.run(["clang++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-I" + os.path.join(SDK, "framework"),
                        FX_HOST_SRC, "-o", path], check=True)
    return path


def test_input():
    """The fixed input of the bank and Dice checks, written once as interleaved float32: a drum
    loop (kick, snare, closed hats) over a sustained Cmaj7 saw pad, 120 bpm, deterministic."""
    path = os.path.join(OUT_DIR, "input.f32")
    if os.path.exists(path):
        return path
    n = int(IN_SECONDS * SR)
    rng = np.random.default_rng(7)
    step = 60.0 / BPM / 4.0
    drums = np.zeros(n)
    for s in range(int(IN_SECONDS / step) + 1):
        a, k = int(round(s * step * SR)), s % 16
        m = min(n - a, int(0.4 * SR))
        if m <= 0:
            break
        t = np.arange(m) / SR
        v = 0.18 * np.diff(rng.uniform(-1, 1, m + 1)) * np.exp(-t * 60.0) * (1.0 if k % 2 == 0 else 0.6)
        if k in (0, 6, 8):
            v += 0.9 * np.sin(2 * np.pi * (45.0 * t + 3.0 * (1.0 - np.exp(-30.0 * t)))) * np.exp(-t * 7.0)
        if k in (4, 12, 15):
            v += 0.35 * rng.uniform(-1, 1, m) * np.exp(-t * 18.0)
            v += 0.3 * np.sin(2 * np.pi * 185.0 * t) * np.exp(-t * 25.0)
        drums[a:a + m] += v
    t = np.arange(n) / SR
    pad = np.zeros((n, 2))
    for f in (130.81, 164.81, 196.0, 246.94):
        for c, detune in ((0, 1.003), (1, 0.997)):
            pad[:, c] += 2.0 * ((f * detune * t) % 1.0) - 1.0
    pad = lfilter([0.08], [1.0, -0.92], pad, axis=0) * 0.12
    (0.5 * drums[:, None] + pad).astype(np.float32).tofile(path)
    return path


def input_rms_db():
    x = np.fromfile(test_input(), dtype=np.float32).reshape(-1, 2).astype(np.float64)
    return db(rms(x.ravel()))


def host(name, *args, program=None, sets=(), block=128, dump_end=False, reports=False, seconds=IN_SECONDS,
         inp=None):
    """fx_host on the fixed input (or `inp`). Returns (stats, stereo float64 [n, 2], params after
    the render or None, automation reports or None)."""
    out = os.path.join(OUT_DIR, name + ".f32")
    cmd = [build_fx_host(), LIB, "--in", inp or test_input(), "--seconds", str(seconds), "--block", str(block),
           "--out", out]
    if program is not None:
        cmd += ["--program", str(program)]
    for v in sets:
        cmd += ["--set", v]
    if dump_end:
        cmd.append("--dump-end")
    if reports:
        cmd.append("--reports")
    p = subprocess.run(cmd + list(args), stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("fx_host failed: %s\n%s" % (" ".join(cmd), p.stderr))
    lines = p.stdout.strip().splitlines()
    stats = json.loads(lines[-1])
    rest = [json.loads(l) for l in lines[:-1]]
    params = rest.pop(0) if dump_end else None
    reps = rest.pop(0) if reports else None
    x = np.fromfile(out, dtype=np.float32).reshape(-1, 2).astype(np.float64)
    return stats, x, params, reps


def dump(sets=(), program=None):
    cmd = [build_fx_host(), LIB, "--dump"]
    if program is not None:
        cmd += ["--program", str(program)]
    for v in sets:
        cmd += ["--set", v]
    return json.loads(subprocess.run(cmd, stdout=subprocess.PIPE, text=True, check=True).stdout)


def as_sets(values):
    """Every non-viz parameter of a dump, set by name to its normalized value."""
    meta = params_meta()["params"]
    return ["%s=@%.9g" % (d["name"], d["value"]) for d, p in zip(values, meta) if not is_viz(p)]


def nonviz_diff(a, b):
    meta = params_meta()["params"]
    return [x["name"] for x, y, p in zip(a, b, meta) if not is_viz(p) and abs(x["value"] - y["value"]) > 1e-6]


def check_recall():
    """Every program traced out of the plugin equals the same values set by name, value for
    value and sample for sample; program 0 is Init and equals the defaults."""
    names = params_meta()["programs"]
    bad_values, bad_audio, worst = [], [], 0.0
    for i, name in enumerate(names):
        a = dump(program=i)
        diff = nonviz_diff(a, dump(as_sets(a)))
        if diff:
            bad_values.append("%d %s: %s" % (i, name, diff[:3]))
        _, xa, _, _ = host("recall_%d_prog" % i, program=i, seconds=2.0)
        _, xb, _, _ = host("recall_%d_set" % i, sets=as_sets(a), seconds=2.0)
        d = float(np.abs(xa - xb).max())
        worst = max(worst, d)
        if d != 0.0:
            bad_audio.append("%d %s" % (i, name))
    report("recall_all_programs", not bad_values and not bad_audio, programs=len(names),
           value_mismatch=bad_values or 0, audio_mismatch=bad_audio or 0, max_sample_diff=worst)

    off = nonviz_diff(dump(), dump(program=0))
    report("program_0_init_equals_defaults", names[0] == "Init" and not off, program_name=names[0],
           differing=off or 0)
    init = {d["name"]: d["display"] for d in dump(program=0)}
    want = {"Path": "Circle", "Sync": "On", "Division": "1/1", "Room": "20%", "Mix": "100%", "Mode": "Headphones"}
    off = {k: init[k] for k, v in want.items() if init[k] != v}
    report("init_is_the_brief", not off, distance=init["Distance"], differing=off or 0)


def check_names():
    """Init, then category blocks: a caps tag, a space and a name, 24 characters at most, each
    tag in one contiguous block."""
    names = params_meta()["programs"]
    tags = [n.split(" ")[0] for n in names[1:]]
    blocks = [t for k, t in enumerate(tags) if k == 0 or tags[k - 1] != t]
    well_formed = all(re.fullmatch(r"[A-Z]+ \S.*", n) for n in names[1:])
    ok = names[0] == "Init" and well_formed and len(blocks) == len(set(blocks)) and \
        max(len(n) for n in names) <= 24 and 5 <= len(blocks) <= 9 and len(set(names)) == len(names) and \
        len(names) >= 65
    report("program_names", ok, programs=len(names), longest=max(len(n) for n in names),
           categories=", ".join("%s %d" % (t, tags.count(t)) for t in blocks))


def check_distinct():
    """Every pair of programs differs in at least two parameters."""
    names = params_meta()["programs"]
    meta = [p for p in params_meta()["params"] if not is_viz(p)]
    vals = [np.array([d["value"] for d in dump(program=i) if not is_viz(params_meta()["params"][d["index"]])])
            for i in range(len(names))]
    worst = (99, "")
    for i in range(len(vals)):
        for j in range(i):
            apart = [p["name"] for p, a, b in zip(meta, vals[i], vals[j]) if abs(a - b) > 1e-6]
            if len(apart) < worst[0]:
                worst = (len(apart), "%s / %s" % (names[j], names[i]))
    report("programs_distinct", worst[0] >= 2, closest_pair=worst[1], params_apart=worst[0])


# A program sits within this many dB of the bank's median level on the fixed input. A far
# fly-by is quieter than a near circle by design (distance is level), so the window leaves it
# some of that, and the programs' Output trims do the rest.
LOUDNESS_WINDOW_DB = 6.0


def check_programs():
    """Every program on the fixed input at a 128 block: finite, at or under -1 dBFS, not silent, no DC,
    inside the bank's loudness window. Init and one program per category also at 32 and 512."""
    names = params_meta()["programs"]
    ref = input_rms_db()
    levels, bad = [], []
    for i, name in enumerate(names):
        stats, x, _, _ = host("prog_%d" % i, program=i)
        dc = db(np.abs(x.mean(axis=0)).max())
        levels.append(stats["rms_db"] - ref)
        if not (stats["nonfinite"] == 0 and stats["peak_db"] <= PEAK_CEILING_DBFS and stats["rms_db"] > -60.0
                and dc < -45.0):
            bad.append("%s peak %.1f rms %.1f dc %.1f" % (name, stats["peak_db"], stats["rms_db"], dc))
    med = float(np.median(levels))
    out = [(round(l - med, 1), n) for l, n in zip(levels, names) if abs(l - med) > LOUDNESS_WINDOW_DB]
    order = np.argsort(levels)
    report("programs_all_sound", not bad, programs=len(names), problems=bad or 0)
    report("programs_loudness_window", not out, median_vs_input_db=med, window_db=LOUDNESS_WINDOW_DB,
           quietest="%s %.1f" % (names[order[0]], levels[order[0]] - med),
           loudest="%s %+.1f" % (names[order[-1]], levels[order[-1]] - med), outside=out or 0,
           init_vs_median_db=round(levels[0] - med, 1))

    firsts = {}
    for i, n in enumerate(names):
        firsts.setdefault(n.split(" ")[0], i)
    picks = sorted(set(firsts.values()))
    bad = []
    for i in picks:
        for block in (32, 512):
            stats, _, _, _ = host("matrix_%d_b%d" % (i, block), program=i, block=block)
            if not (stats["nonfinite"] == 0 and stats["peak_db"] <= PEAK_CEILING_DBFS and stats["rms_db"] > -60.0):
                bad.append("%s b%d peak %.1f" % (names[i], block, stats["peak_db"]))
    report("programs_block_matrix", not bad, programs=[names[i] for i in picks], problems=bad or 0)


def check_cpu():
    """The render harness's CPU figure for every program on drums at a 128 block, and for the
    heaviest settings the plugin allows (two sources, the biggest room, a fly-by with Drift)."""
    names = params_meta()["programs"]

    # On a machine shared with other renders one run can read several times high, so a figure
    # over its budget is measured again up to three times and the lowest kept: the quiet figure.
    def cpu(name, budget, *args):
        best = 1e9
        for k in range(4):
            stats, _ = render(name, *args, "--in", "drums", seconds=8.0)
            best = min(best, stats["cpu_pct"])
            if best < budget:
                break
        return best

    cpus = [(cpu("cpu_%d" % i, 0.30 if i == 0 else 0.60, "--program", str(i)), i) for i in range(len(names))]
    worst = max(cpus)
    worst_settings = cpu("worst_case", 0.60, "--set", "Spread=180", "--set", "Room=100", "--set", "Size=100",
                         "--set", "Path=Fly-by", "--set", "Drift=100", "--set", "Tone=-100", "--set", "Sync=0",
                         "--set", "Rate=8", "--set", "Doppler=200")
    init = cpus[0][0]
    report("cpu_budget", init < 0.30 and worst[0] < 0.60 and worst_settings < 0.60, init_pct=init,
           worst_program_pct=worst[0], worst_program=names[worst[1]], worst_settings_pct=worst_settings)


# --------------------------------------------------------------------------- dice

DICE_KEEP = ("Output", "Mix", "Mode", "Dice Mode")
MOTION = ("Sync", "Division", "Rate", "Phase", "Drift")
# Sound always moves Path, Distance, Width, Room and Size (Path may land where it was); Motion
# always moves Rate.
MIN_MOVED = {"All": 5, "Sound": 4, "Motion": 1, "Nudge": 4}


def check_dice():
    """Dice pressed on Init, at eight different sample positions per mode: the patch changes
    where the mode says and nowhere else, the button springs back, every roll is distinct, sounds,
    stays finite and under 0 dBFS, and its level stays within 10 dB of Init's on the same input."""
    meta = params_meta()["params"]
    params = [p for p in meta if not is_viz(p)]
    init_stats, _, _, _ = host("dice_init")
    for mode in ("All", "Sound", "Motion", "Nudge"):
        start = {d["name"]: d for d in dump(["Dice Mode=" + mode])}
        worst, quiet, nonfinite, kept, wrong, spring, moved, step = -240.0, 0.0, 0, [], [], [], [], (0.0, "")
        levels, patches = [], set()
        for k in range(8):
            stats, x, after, _ = host("dice_%s_%d" % (mode.lower(), k), "%g:set:Dice=@1" % (0.05 + 0.0113 * k),
                                      sets=["Dice Mode=" + mode], dump_end=True)
            after = {d["name"]: d for d in after}
            worst = max(worst, stats["peak_db"])
            nonfinite += stats["nonfinite"]
            quiet = min(quiet, stats["rms_db"])
            levels.append(stats["rms_db"] - init_stats["rms_db"])
            changed = [p["name"] for p in params if abs(after[p["name"]]["value"] - start[p["name"]]["value"]) > 1e-6]
            kept += [n for n in changed if n in DICE_KEEP]
            if mode == "Sound":
                wrong += [n for n in changed if n in MOTION]
            if mode == "Motion":
                wrong += [n for n in changed if n not in MOTION]
            if after["Dice"]["value"] != 0.0:
                spring.append(k)
            moved.append(len(changed))
            if mode == "Nudge":
                step = max([step] + [(abs(after[n]["value"] - start[n]["value"]), n)
                                     for n in changed if meta[after[n]["index"]]["kind"] == "float"])
            patches.add(tuple(round(after[p["name"]]["value"], 6) for p in params))
        ok = nonfinite == 0 and worst <= PEAK_CEILING_DBFS and quiet > -50 and not kept and not wrong \
            and not spring and \
            len(patches) == 8 and min(moved) >= MIN_MOVED[mode] and max(abs(l) for l in levels) <= 10.0
        if mode == "Nudge":
            ok = ok and step[0] <= 0.25
        report("dice_" + mode.lower(), ok, worst_peak_dbfs=worst, quietest_rms_dbfs=quiet,
               level_vs_init_db=[round(min(levels), 1), round(max(levels), 1)], nonfinite=nonfinite,
               params_moved=[min(moved), max(moved)], distinct=len(patches), kept_moved=sorted(set(kept)) or 0,
               outside_mode=sorted(set(wrong))[:6] or 0,
               **({"largest_knob_step": "%.3f %s" % step} if mode == "Nudge" else {}))

    # Many more All rolls: the level stays bounded whatever the path and room land on, and the
    # paths it lands on cover the set.
    levels, paths = [], set()
    for k in range(40):
        stats, _, after, _ = host("dice_wide_%d" % k, "%g:set:Dice=@1" % (0.05 + 0.0113 * k), dump_end=True)
        levels.append((stats["rms_db"] - init_stats["rms_db"], stats["peak_db"]))
        paths.add(next(d["display"] for d in after if d["name"] == "Path"))
    report("dice_all_40_rolls", max(l for l, _ in levels) <= 10.0 and min(l for l, _ in levels) >= -10.0 and
           max(p for _, p in levels) <= PEAK_CEILING_DBFS and len(paths) >= 5,
           level_vs_init_db=[round(min(l for l, _ in levels), 1), round(max(l for l, _ in levels), 1)],
           worst_peak_dbfs=max(p for _, p in levels), paths=sorted(paths))


def check_program_keeps_dice_mode():
    """A program change leaves Dice Mode where the player put it: programs stop before Dice."""
    names = params_meta()["programs"]
    bad = []
    for mode in ("Nudge", "Motion"):
        for target in (1, len(names) - 1, 0):
            _, _, after, _ = host("keep_mode_%s_%d" % (mode, target), "0.2:prog:%d" % target,
                                  sets=["Dice Mode=" + mode], dump_end=True, seconds=0.5)
            got = next(d for d in after if d["name"] == "Dice Mode")
            if got["display"] != mode:
                bad.append("%s -> %s: %s" % (mode, names[target], got["display"]))
    report("program_change_keeps_dice_mode", not bad, problems=bad or 0)


def check_dice_reports():
    """A roll reaches the host: every parameter it changed is reported with its final value, the
    button's return to Off included, never more than 12 in one 1/30 s tick."""
    meta = params_meta()["params"]
    start = {d["name"]: d["value"] for d in dump()}
    _, _, after, reps = host("dice_reports", "0.5:set:Dice=@1", dump_end=True, reports=True, seconds=1.5)
    changed = {d["index"] for d in after if not is_viz(meta[d["index"]]) and abs(d["value"] - start[d["name"]]) > 1e-6}
    got = [(f, i) for f, i, _ in reps if f >= int(0.5 * SR) and not is_viz(meta[i])]
    seen = {i for _, i in got}
    ticks = {}
    for f, _ in got:
        ticks[f] = ticks.get(f, 0) + 1
    names = {p["index"]: p["name"] for p in meta}
    dice = next(p["index"] for p in meta if p["name"] == "Dice")
    last = {}
    for _, i, v in reps:
        last[i] = v
    missing = sorted(names[i] for i in (changed | {dice}) - seen)
    stale = [names[i] for i in changed if abs(last.get(i, -1.0) - after[i]["value"]) > 1e-6]
    report("dice_reaches_host", not missing and not stale and max(ticks.values()) <= 12, changed=len(changed),
           reported=len(seen), ticks=len(ticks), max_per_tick=max(ticks.values()), missing=missing or 0,
           stale=stale or 0)


CHECKS = {
    "head": check_head,
    "doppler": check_doppler,
    "sync": check_sync,
    "ripple": check_ripple,
    "distance": check_distance,
    "bounded": check_bounded,
    "clicks": check_clicks,
    "spread": check_spread,
    "latency": check_latency,
    "recall": check_recall,
    "names": check_names,
    "distinct": check_distinct,
    "programs": check_programs,
    "cpu": check_cpu,
    "dice": check_dice,
    "dicemode": check_program_keeps_dice_mode,
    "dicereports": check_dice_reports,
}


def main():
    global OUT_DIR
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--keep", default="")
    a = ap.parse_args()
    OUT_DIR = a.keep or tempfile.mkdtemp(prefix="comet_check_")
    os.makedirs(OUT_DIR, exist_ok=True)
    names = [n for n in a.only.split(",") if n] or list(CHECKS)
    for n in names:
        CHECKS[n]()
    fails = [r for r in results if not r[1]]
    print("\n%d checks, %d failed. Renders in %s" % (len(results), len(fails), OUT_DIR))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
