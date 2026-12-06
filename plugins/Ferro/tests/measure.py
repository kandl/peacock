"""Ferro measurements through tools/render. Every number in README.md comes from here.

  .venv/bin/python -I plugins/Ferro/tests/measure.py <check> [...]

checks:
  thd         THD, H2, H3 of a 1 kHz sine (-12 dBFS) at Drive 0/12/24 x Bias -50/0/+50
  alias       aliasing of a 5 kHz sine (-12 dBFS) at Drive 30, per machine
  hfcomp      highs saturate earlier: compression of 1 kHz vs 10 kHz at Drive 12, per machine
  response    small-signal frequency response per machine (bump, dip, -3 dB point)
  wow         wow/flutter pitch deviation in cents (peak and RMS), per machine and setting
  autogain    loudness (K-weighted RMS) of drums vs input across Drive, Auto Gain on
  crest       crest factor of drums vs Drive (compression at high drive)
  age         dropout smoothness and HF-first loss on a two-tone input
  clicks      click energy around abrupt parameter jumps
  all         everything above
"""
import json, os, subprocess, sys, tempfile
import numpy as np
from scipy import signal
from scipy.io import wavfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Ferro", "build", "native", "ferro.dylib")
SR = 44100
TMP = tempfile.mkdtemp(prefix="ferro_")
MACHINES = ["30 IPS", "15 IPS", "7.5 IPS", "Cassette", "VHS"]
# Everything but the stage under test off, and the rest named, so no measurement depends on
# the defaults (Init): 15 IPS at Drive 6 with Auto Gain is the machine these numbers describe.
CLEAN = {"Wow": 0, "Flutter": 0, "Hiss": 0, "Age": 0, "Mix": 100, "Tone": 0, "Head Bump": 50, "Bias": 0,
         "Machine": "15 IPS", "Drive": 6, "Auto Gain": 1, "Output": 0}

sys.path.insert(0, HERE)
import analyse_alias  # noqa: E402


def render(settings, inp="drums", seconds=4.0, program=None, extra=(), name="out"):
    out = os.path.join(TMP, name + ".wav")
    args = [RENDER, LIB, "--in", inp, "--seconds", str(seconds), "--out", out]
    if program is not None:
        args += ["--program", str(program)]
    for k, v in settings.items():
        args += ["--set", "%s=%s" % (k, v)]
    args += list(extra)
    res = subprocess.run(args, capture_output=True, text=True, check=True)
    stats = json.loads(res.stdout.strip().splitlines()[-1])
    _, x = wavfile.read(out)
    return x.astype(np.float64), stats


def write_input(name, x):
    path = os.path.join(TMP, name + ".wav")
    st = np.stack([x, x], axis=1).astype(np.float32)
    wavfile.write(path, SR, st)
    return path


def db(x):
    return 20 * np.log10(max(x, 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(x ** 2)))


# ---------------------------------------------------------------------------------------------

def check_thd():
    print("THD of a 1 kHz sine at -12 dBFS, 15 IPS, wow/flutter/hiss/age off")
    print("  drive  bias   THD %    H2 dBc   H3 dBc   H2-H3 dB")
    rows = []
    for drive in (0, 12, 24):
        for bias in (-50, 0, 50):
            s = dict(CLEAN, Drive=drive, Bias=bias, Machine="15 IPS")
            render(s, "sine:1000", 2.0, name="thd")
            a = analyse_alias.analyse(os.path.join(TMP, "thd.wav"), 1000.0, skip=0.8)
            rows.append((drive, bias, a))
            print("  %5d  %4d  %6.2f   %7.1f  %7.1f   %+6.1f" % (drive, bias, a["thd_pct"], a["h2_dbc"], a["h3_dbc"], a["h2_dbc"] - a["h3_dbc"]))
    return rows


def check_alias():
    print("Aliasing: 5 kHz sine at -12 dBFS, Drive 30, wow/flutter/hiss/age off")
    print("  (energy of everything that is not a harmonic, 20 Hz..20 kHz, relative to the harmonics)")
    for m in MACHINES:
        for bias in (0, -100):
            s = dict(CLEAN, Drive=30, Machine=m, Bias=bias)
            render(s, "sine:5000", 2.0, name="alias")
            a = analyse_alias.analyse(os.path.join(TMP, "alias.wav"), 5000.0, skip=0.8)
            print("  %-9s bias %4d: aliases %6.1f dB rel. harmonics, worst component %6.1f dBc at %5.0f Hz, THD %5.1f %%"
                  % (m, bias, a["alias_db_rel_harmonics"], a["worst_alias_dbc"], a["worst_alias_hz"], a["thd_pct"]))


def tone_level(x, hz):
    seg = x[int(0.8 * SR): int(1.8 * SR)].mean(axis=1)
    w = signal.windows.blackmanharris(len(seg))
    spec = np.abs(np.fft.rfft(seg * w))
    f = np.fft.rfftfreq(len(seg), 1 / SR)
    m = np.abs(f - hz) <= 8
    return 10 * np.log10(np.sum(spec[m] ** 2) + 1e-30)


def check_hfcomp():
    print("Highs saturate earlier: fundamental level at Drive 12 minus at Drive -12 (+24 dB expected if linear),")
    print("Auto Gain off, -12 dBFS sines, wow/flutter off")
    print("  machine     1 kHz   10 kHz   (10k compressed more by)")
    for m in MACHINES:
        r = {}
        for hz in (1000, 10000):
            lv = []
            for drive in (-12, 12):
                x, _ = render(dict(CLEAN, Drive=drive, Machine=m, **{"Auto Gain": 0}), "sine:%d" % hz, 2.0, name="hf")
                lv.append(tone_level(x, hz))
            r[hz] = lv[1] - lv[0]
        print("  %-9s  %+6.1f   %+6.1f   %5.1f dB" % (m, r[1000], r[10000], r[1000] - r[10000]))


def check_response():
    print("Small-signal response (white noise at -40 dBFS RMS, Drive 0, Auto Gain off), relative to 1 kHz")
    rng = np.random.default_rng(7)
    n = SR * 6
    x = rng.standard_normal(n) * 10 ** (-40 / 20)
    path = write_input("noise40", x)
    for m in MACHINES:
        y, _ = render(dict(CLEAN, Drive=0, Machine=m, **{"Auto Gain": 0}), path, 6.0, name="resp")
        y = y.mean(axis=1)
        # the wet path is delayed by a few samples: estimate H from the cross spectrum
        f, pxy = signal.csd(x[SR:], y[SR:], fs=SR, nperseg=16384)
        _, pxx = signal.welch(x[SR:], fs=SR, nperseg=16384)
        h = 20 * np.log10(np.abs(pxy / pxx) + 1e-12)
        h -= np.interp(1000, f, h)
        lo = (f > 20) & (f < 500)
        peak_i = np.argmax(np.where(lo, h, -99))
        dip_band = (f > f[peak_i] * 1.3) & (f < f[peak_i] * 4)
        dip_i = np.argmax(np.where(dip_band, -h, -99))
        hi = f > 2000
        m3 = f[hi][np.argmax(h[hi] < -3)] if np.any(h[hi] < -3) else float("nan")
        pts = {hz: float(np.interp(hz, f, h)) for hz in (30, 50, 100, 200, 5000, 10000, 15000, 18000, 20000)}
        print("  %-9s bump %+4.1f dB at %4.0f Hz, dip %+4.1f dB at %4.0f Hz, -3 dB at %5.0f Hz | %s"
              % (m, h[peak_i], f[peak_i], h[dip_i], f[dip_i], m3, " ".join("%gk:%+.1f" % (k / 1000, v) for k, v in pts.items())))


def inst_cents(y, hz):
    b, a = signal.butter(4, [hz * 0.5, hz * 2.0], btype="band", fs=SR)
    z = signal.hilbert(signal.filtfilt(b, a, y))
    ph = np.unwrap(np.angle(z))
    f = np.diff(ph) * SR / (2 * np.pi)
    f = np.convolve(f, np.ones(88) / 88, mode="same")   # 2 ms: removes amplitude-noise jitter
    f = f[SR: -SR // 4]
    c = 1200 * np.log2(np.maximum(f, 1) / hz)
    return c - np.median(c)


def check_wow():
    print("Pitch deviation of a 1 kHz sine (Drive 0): peak = max |cents| over 6 s, rms = RMS cents")
    cases = [("Wow 10 / Flutter 10", 10, 10), ("Wow 100 / Flutter 0", 100, 0), ("Wow 0 / Flutter 100", 0, 100),
             ("Wow 100 / Flutter 100", 100, 100)]
    for m in MACHINES:
        out = []
        for label, w, fl in cases:
            y, _ = render(dict(CLEAN, Drive=0, Machine=m, Wow=w, Flutter=fl), "sine:1000", 8.0, name="wow")
            c = inst_cents(y[:, 0], 1000.0)
            cr = inst_cents(y[:, 1], 1000.0)
            out.append("%s: peak %5.1f rms %4.1f (L-R rms %4.2f)" % (label, np.max(np.abs(c)), np.sqrt(np.mean(c ** 2)), np.sqrt(np.mean((c - cr) ** 2))))
        print("  %-9s %s" % (m, "\n            ".join(out)))
    # zipper: Wow swept 0 -> 100 -> 0 by abrupt jumps; the pitch track must stay smooth
    y, _ = render(dict(CLEAN, Drive=0, Machine="Cassette", Wow=0, Flutter=0), "sine:1000", 8.0, name="wowz",
                  extra=["--at", "2:Wow=100", "--at", "4:Wow=0", "--at", "5:Flutter=100", "--at", "6:Flutter=0"])
    c = inst_cents(y[:, 0], 1000.0)
    step = np.max(np.abs(np.diff(c[::44])))   # change per 1 ms
    print("  zipper test (Cassette, Wow and Flutter jumped 0<->100): largest pitch change in 1 ms = %.2f cents" % step)
    y, _ = render(dict(CLEAN, Drive=0, Machine="Cassette", Wow=100, Flutter=100), "sine:1000", 6.0, name="wowref")
    c = inst_cents(y[SR:, 0], 1000.0)
    print("  reference, steady Cassette Wow 100 / Flutter 100: largest pitch change in 1 ms = %.2f cents"
          % np.max(np.abs(np.diff(c[::44]))))


def k_weight(x):
    # ITU-R BS.1770 K-weighting at 44.1 kHz (pre-filter shelf + RLB high pass, same analog design as at 48 kHz)
    def shelf():
        G, Q, fc = 3.99984385397, 0.7071752369554193, 1681.9744509555319
        K = np.tan(np.pi * fc / SR); Vh = 10 ** (G / 20); Vb = Vh ** 0.499666774155
        a0 = 1 + K / Q + K * K
        b = [(Vh + Vb * K / Q + K * K) / a0, 2 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0]
        a = [1, 2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0]
        return b, a
    def hp():
        Q, fc = 0.5003270373253953, 38.13547087613982
        K = np.tan(np.pi * fc / SR)
        a0 = 1 + K / Q + K * K
        return [1, -2, 1], [1, 2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0]
    b, a = shelf(); x = signal.lfilter(b, a, x, axis=0)
    b, a = hp(); return signal.lfilter(b, a, x, axis=0)


def loudness(x):
    k = k_weight(x[SR // 2:])
    return 10 * np.log10(np.mean(np.sum(k ** 2, axis=1)) + 1e-20) - 0.691


def check_autogain(cases=None, drives=range(-12, 31, 3)):
    cases = cases or [(mm, 0) for mm in MACHINES] + [("15 IPS", -100), ("15 IPS", 100), ("Cassette", -100), ("Cassette", 100)]
    ref, _ = render(dict(CLEAN, Mix=0), "drums", 6.0, name="ag_ref")   # Mix 0 = the (delayed) dry input
    lin = loudness(ref)
    print("Auto Gain on drums (tools/render --in drums): output loudness minus input loudness (K-weighted, LU)")
    table = {}
    for m, bias in cases:
        row = []
        for d in drives:
            y, st = render(dict(CLEAN, Drive=d, Machine=m, Bias=bias), "drums", 6.0, name="ag")
            row.append(loudness(y) - lin)
        table[(m, bias)] = row
        print("  %-9s bias %+4d: %s | worst %.2f, spread %.2f LU" % (m, bias, " ".join("%+d:%+.1f" % (d, v) for d, v in zip(drives, row)),
                                                             max(abs(v) for v in row), max(row) - min(row)))
    return table


def check_crest():
    print("Crest factor (peak/RMS) of drums vs Drive, 15 IPS: falls steadily = progressive compression")
    ref, _ = render(dict(CLEAN, Mix=0), "drums", 6.0, name="cr_ref")
    r = ref[SR // 2:]
    print("  input: %.1f dB" % (db(np.max(np.abs(r))) - db(rms(r))))
    for d in (-12, 0, 6, 12, 18, 24, 30):
        y, _ = render(dict(CLEAN, Drive=d), "drums", 6.0, name="cr")
        y = y[SR // 2:]
        print("  drive %+3d: crest %.1f dB" % (d, db(np.max(np.abs(y))) - db(rms(y))))


def check_age():
    print("Age on a 1 kHz + 8 kHz two-tone (-18 dBFS each), Cassette, Drive 0, 20 s")
    t = np.arange(SR * 20) / SR
    x = 0.125 * np.sin(2 * np.pi * 1000 * t) + 0.125 * np.sin(2 * np.pi * 8000 * t)
    path = write_input("twotone", x)
    def env(y, hz):
        b, a = signal.butter(4, [hz / 1.3, hz * 1.3], btype="band", fs=SR)
        e = np.abs(signal.hilbert(signal.filtfilt(b, a, y)))
        return 20 * np.log10(np.convolve(e, np.ones(44) / 44, mode="same") + 1e-9)
    base, _ = render(dict(CLEAN, Drive=0, Machine="Cassette"), path, 20.0, name="age0")
    e1b, e8b = np.median(env(base[:, 0], 1000)[SR:]), np.median(env(base[:, 0], 8000)[SR:])
    for age in (30, 60, 100):
        y, _ = render(dict(CLEAN, Drive=0, Machine="Cassette", Age=age), path, 20.0, name="age")
        e1 = env(y[:, 0], 1000)[SR:-SR // 4] - e1b
        e8 = env(y[:, 0], 8000)[SR:-SR // 4] - e8b
        dips = e1 < -1.0
        n_events = int(np.sum(np.diff(dips.astype(int)) == 1))
        slope = np.max(np.abs(np.diff(e1[::44])))   # dB per ms
        hf_first = np.median(e8[dips] - e1[dips]) if np.any(dips) else float("nan")
        print("  age %3d: static loss 1k %+.1f dB, 8k %+.1f dB | %d dips > 1 dB in 19 s, deepest 1k %.1f dB, "
              "8k at the same time %.1f dB more | fastest level change %.2f dB/ms"
              % (age, np.median(e1), np.median(e8), n_events, np.min(e1), hf_first, slope))


def click_energy(y, at_s):
    """HF (> 12 kHz) energy in 1 ms windows from 5 ms before to 100 ms after a jump (the
    machine glide and smoothers settle within that), against the steady state before (0.4 s)
    and after (0.5..0.9 s later). A click or zipper shows as a peak above both."""
    b, a = signal.butter(4, 12000, btype="high", fs=SR)
    h = signal.filtfilt(b, a, y.mean(axis=1))
    w = int(0.001 * SR)
    def e(t0, t1):
        return db(rms(h[int(t0 * SR): int(t1 * SR)]))
    peak = max(e(at_s + k * 0.001, at_s + k * 0.001 + 0.001) for k in range(-5, 100))
    return peak, e(at_s - 0.4, at_s - 0.01), e(at_s + 0.5, at_s + 0.9)


def check_clicks():
    print("Clicks: HF (> 12 kHz) energy, loudest 1 ms within 100 ms of an abrupt parameter jump,")
    print("vs. the steady state before and after (1 kHz sine at -12 dBFS, Cassette, Drive 6)")
    jumps = [("Machine 15 IPS -> VHS", "Machine", "15 IPS", "VHS"), ("Machine 30 IPS -> VHS", "Machine", "30 IPS", "VHS"),
             ("Drive 6 -> 30", "Drive", 6, 30), ("Bias -100 -> +100", "Bias", -100, 100),
             ("Head Bump 0 -> 100", "Head Bump", 0, 100), ("Mix 100 -> 0", "Mix", 100, 0), ("Tone -100 -> 100", "Tone", -100, 100),
             ("Wow 0 -> 100", "Wow", 0, 100), ("Output -24 -> +12", "Output", -24, 12), ("Auto Gain On -> Off", "Auto Gain", 1, 0),
             ("Age 0 -> 100", "Age", 0, 100)]
    for label, name, a, b in jumps:
        s = dict(CLEAN, Drive=6, Machine="Cassette")
        s[name] = a
        y, _ = render(s, "sine:1000", 3.0, name="click", extra=["--at", "2:%s=%s" % (name, b)])
        peak, before, after = click_energy(y, 2.0)
        print("  %-22s peak %6.1f dBFS | before %6.1f, after %6.1f | above both %+5.1f dB" % (label, peak, before, after, peak - max(before, after)))


CHECKS = {"thd": check_thd, "alias": check_alias, "hfcomp": check_hfcomp, "response": check_response, "wow": check_wow,
          "autogain": check_autogain, "crest": check_crest, "age": check_age, "clicks": check_clicks}

if __name__ == "__main__":
    which = sys.argv[1:] or ["all"]
    if which == ["all"]:
        which = list(CHECKS)
    for w in which:
        CHECKS[w]()
        print()
