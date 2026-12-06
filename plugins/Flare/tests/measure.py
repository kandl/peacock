"""Flare measurements through tools/render. Every number in README.md comes from here.

  .venv/bin/python -I plugins/Flare/tests/measure.py <check> [...]

checks:
  alias     aliasing of a 3 kHz sine at Drive 40, per circuit and Character
  thd       THD, H2, H3 of a 1 kHz sine (-12 dBFS) per circuit at Drive 0 / 12 / 24
  align     dry against wet at Drive 0 on quiet noise: the residual delay, and the Mix 50 comb
  autogain  loudness of drums and of a chord, output minus input, across Drive, per circuit
  clicks    click energy around abrupt parameter jumps
  feedback  Fb Tune pitch against Fb Note, and the loop's level at Feedback +-100 %
  sync      LFO Sync: the modulation's period against the host tempo
  all       everything above
"""
import json, os, subprocess, sys, tempfile
import numpy as np
from scipy import signal
from scipy.io import wavfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RENDER = os.path.join(ROOT, "tools", "render", "render")
LIB = os.path.join(ROOT, "plugins", "Flare", "build", "native", "flare.dylib")
SR = 44100
TMP = tempfile.mkdtemp(prefix="flare_")
CIRCUITS = ["Tube", "Fuzz", "Fold", "Rectify", "Shred", "Slew"]
# Everything named, so no measurement depends on the defaults: Init without its Drive.
CLEAN = {"Drive": 0, "Bias": 0, "Character": 30, "Low Cut": 20, "Emphasis": 0, "Tone": 0, "Band": "Full",
         "Mix": 100, "Auto Gain": 1, "Feedback": 0, "Fb Tune": 0, "Output": 0, "Stereo": 0, "Circuit": "Tube",
         "LFO>Drive": 0, "LFO>Bias": 0, "LFO>Char": 0, "LFO>Tone": 0,
         "Env>Drive": 0, "Env>Bias": 0, "Env>Char": 0, "Env>Tone": 0}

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
    """x: mono (n,) or stereo (n, 2), float."""
    path = os.path.join(TMP, name + ".wav")
    st = x if x.ndim == 2 else np.stack([x, x], axis=1)
    wavfile.write(path, SR, st.astype(np.float32))
    return path


def db(x):
    return 20 * np.log10(max(x, 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(x ** 2)))


# ---------------------------------------------------------------------------------------------

def alias_numbers(path, hz):
    """Alias energy against the harmonics' energy, and the strongest alias component against the
    strongest harmonic (not the fundamental: a full-wave rectifier has none)."""
    sr, x = analyse_alias.load(path)
    n = sr
    seg = x[int(0.5 * sr): int(0.5 * sr) + n]
    w = signal.windows.blackmanharris(n)
    spec = np.abs(np.fft.rfft(seg * w)) ** 2
    f = np.fft.rfftfreq(n, 1.0 / sr)
    band = (f >= 20) & (f <= 20000)
    harm = np.zeros_like(band)
    hmax = 0.0
    k = 1
    while k * hz < sr / 2:
        m = np.abs(f - k * hz) <= 8.0
        harm |= m
        hmax = max(hmax, spec[m].max())
        k += 1
    harm |= f < 15.0   # DC
    alias = band & ~harm
    a_spec = np.where(alias, spec, 0.0)
    i = int(np.argmax(a_spec))
    return (10 * np.log10(spec[alias].sum() / spec[band & harm].sum()), 10 * np.log10(a_spec[i] / hmax), float(f[i]))


def check_alias(chars=(0, 30, 70, 100)):
    print("Aliasing of a 3 kHz sine (render sine:3000) at Drive 40, Bias 0, Auto Gain on, 20 Hz..20 kHz:")
    print("alias energy vs harmonic energy / strongest alias component vs strongest harmonic")
    worst = {}
    for c in CIRCUITS:
        cells = []
        for ch in chars:
            render(dict(CLEAN, Drive=40, Circuit=c, Character=ch), "sine:3000", 2.0, name="alias")
            e, comp, hz = alias_numbers(os.path.join(TMP, "alias.wav"), 3000.0)
            cells.append("%3d%%: %6.1f / %6.1f dB @%5.0f Hz" % (ch, e, comp, hz))
            worst[c] = max(worst.get(c, -999), comp)
        print("  %-8s %s" % (c, " | ".join(cells)))
    print("  worst component per circuit: " + ", ".join("%s %.1f dB" % (c, v) for c, v in worst.items()))
    return worst


def check_thd():
    print("THD of a 1 kHz sine at -12 dBFS, Bias 0, Character 30 %, Auto Gain on")
    t = np.arange(SR * 2) / SR
    path = write_input("sine1k", 0.25 * np.sin(2 * np.pi * 1000 * t))
    print("  circuit   drive   THD %    H2 dBc   H3 dBc")
    for c in CIRCUITS:
        for d in (0, 12, 24):
            render(dict(CLEAN, Drive=d, Circuit=c), path, 2.0, name="thd")
            a = analyse_alias.analyse(os.path.join(TMP, "thd.wav"), 1000.0, skip=0.8)
            print("  %-8s  %5d  %7.2f  %7.1f  %7.1f" % (c, d, a["thd_pct"], a["h2_dbc"], a["h3_dbc"]))


def transfer(x, y, nper=4096):
    f, pxy = signal.csd(x, y, fs=SR, nperseg=nper)
    _, pxx = signal.welch(x, fs=SR, nperseg=nper)
    return f, pxy / pxx


def check_align():
    print("Dry against wet at Drive 0 on noise at -40 dBFS (Auto Gain off, the curves near linear):")
    print("residual delay wet - dry fitted on 100 Hz..4 kHz, and the Mix 50 response vs Mix 0 (comb)")
    rng = np.random.default_rng(3)
    x = 0.01 * rng.standard_normal((SR * 4, 2))
    path = write_input("noise", x)
    out = {}
    for c in CIRCUITS:
        if c in ("Shred",):   # a quantiser has no linear region to align
            continue
        s = dict(CLEAN, Drive=0, Circuit=c, Character=0, **{"Auto Gain": 0})
        dry, _ = render(dict(s, Mix=0), path, 4.0, name="al_dry")
        wet, _ = render(dict(s, Mix=100), path, 4.0, name="al_wet")
        half, _ = render(dict(s, Mix=50), path, 4.0, name="al_half")
        a, b = dry[SR:, 0], wet[SR:, 0]
        f, h = transfer(a, b)
        sel = (f >= 100) & (f <= 4000)
        ph = np.unwrap(np.angle(h[sel]))
        slope = np.polyfit(2 * np.pi * f[sel], ph, 1)[0]
        f2, h2 = transfer(a, half[SR:, 0])
        mag = 20 * np.log10(np.abs(h2) + 1e-12)
        at = {hz: float(np.interp(hz, f2, mag)) for hz in (1000, 5000, 10000, 15000)}
        out[c] = -slope * SR
        print("  %-8s residual %+6.3f samples | Mix 50 vs dry: %s" % (c, -slope * SR, ", ".join("%d Hz %+.2f dB" % kv for kv in at.items())))
    return out


def k_weight(x):
    # ITU-R BS.1770 K-weighting at 44.1 kHz (pre-filter shelf + RLB high pass)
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


def check_autogain(drives=(0, 8, 16, 24, 32, 40), chars=(0, 50, 100), inputs=("drums", "chord")):
    print("Auto Gain: output loudness minus input loudness (K-weighted, LU), Bias 0")
    worst = 0.0
    for inp in inputs:
        ref, _ = render(dict(CLEAN, Mix=0), inp, 6.0, name="ag_ref")
        lin = loudness(ref)
        print("  input %s (%.1f LUFS):" % (inp, lin))
        for c in CIRCUITS:
            for ch in chars:
                row = []
                for d in drives:
                    y, _ = render(dict(CLEAN, Drive=d, Circuit=c, Character=ch), inp, 6.0, name="ag")
                    row.append(loudness(y) - lin)
                worst = max(worst, max(abs(v) for v in row))
                print("    %-8s char %3d: %s | spread %.1f" % (c, ch, " ".join("%d:%+.1f" % (d, v) for d, v in zip(drives, row)),
                                                         max(row) - min(row)))
    print("  worst |difference|: %.1f LU" % worst)
    return worst


def click_energy(y, at_s):
    """HF (> 12 kHz) energy in 1 ms windows from 5 ms before to 100 ms after a jump, against the
    steady state before (0.4 s) and after (0.5..0.9 s later). A click shows as a peak above both."""
    b, a = signal.butter(4, 12000, btype="high", fs=SR)
    h = signal.filtfilt(b, a, y.mean(axis=1))
    def e(t0, t1):
        return db(rms(h[int(t0 * SR): int(t1 * SR)]))
    peak = max(e(at_s + k * 0.001, at_s + k * 0.001 + 0.001) for k in range(-5, 100))
    return peak, e(at_s - 0.4, at_s - 0.01), e(at_s + 0.5, at_s + 0.9)


JUMPS = [("Circuit Tube -> Fuzz", "Circuit", "Tube", "Fuzz", {}), ("Circuit Fold -> Shred", "Circuit", "Fold", "Shred", {}),
         ("Circuit Rectify -> Slew", "Circuit", "Rectify", "Slew", {}),
         ("Drive 0 -> 40", "Drive", 0, 40, {}), ("Bias -100 -> +100", "Bias", -100, 100, {}),
         ("Character 0 -> 100", "Character", 0, 100, {"Circuit": "Fuzz"}), ("Character Fold 0 -> 100", "Character", 0, 100, {"Circuit": "Fold"}),
         ("Band Full -> Low", "Band", "Full", "Low", {}), ("Band Low -> High", "Band", "Low", "High", {}),
         ("Low Cut 20 -> 1000", "Low Cut", 20, 1000, {}), ("Crossover 80 -> 6000", "Crossover", 80, 6000, {"Band": "High"}),
         ("Emphasis -100 -> 100", "Emphasis", -100, 100, {}), ("Tone -100 -> 100", "Tone", -100, 100, {}),
         ("Mix 100 -> 0", "Mix", 100, 0, {}), ("Output -24 -> +12", "Output", -24, 12, {}),
         ("Auto Gain On -> Off", "Auto Gain", 1, 0, {}), ("Feedback 0 -> 90", "Feedback", 0, 90, {}),
         ("Fb Time 1 -> 50", "Fb Time", 1, 50, {"Feedback": 60}), ("Fb Tune Off -> On", "Fb Tune", 0, 1, {"Feedback": 60}),
         ("LFO>Drive 0 -> 100", "LFO>Drive", 0, 100, {"LFO Rate": 5}), ("LFO Shape Sine -> Square", "LFO Shape", "Sine", "Square", {"LFO>Drive": 100, "LFO Rate": 2}),
         ("Env>Drive 0 -> -100", "Env>Drive", 0, -100, {}), ("Stereo 0 -> 100", "Stereo", 0, 100, {"LFO>Drive": 60})]


def check_clicks(jumps=JUMPS):
    print("Clicks: HF (> 12 kHz) energy, loudest 1 ms within 100 ms of an abrupt parameter jump,")
    print("vs. the steady state before and after (1 kHz sine at -12 dBFS, Tube at Drive 12)")
    t = np.arange(SR * 3) / SR
    path = write_input("click_in", 0.25 * np.sin(2 * np.pi * 1000 * t))
    worst = -99.0
    rows = []
    for label, name, a, b, more in jumps:
        s = dict(CLEAN, Drive=12, **more)
        s[name] = a
        y, _ = render(s, path, 3.0, name="click", extra=["--at", "2:%s=%s" % (name, b)])
        peak, before, after = click_energy(y, 2.0)
        above = peak - max(before, after)
        worst = max(worst, above)
        rows.append((label, above))
        print("  %-26s peak %6.1f dBFS | before %6.1f, after %6.1f | above both %+5.1f dB" % (label, peak, before, after, above))
    return rows


def pitch_of(y, lo=20.0, hi=2000.0):
    """Fundamental of a periodic signal by autocorrelation (parabolic peak)."""
    y = y - np.mean(y)
    n = len(y)
    r = np.fft.irfft(np.abs(np.fft.rfft(y, 2 * n)) ** 2)[:n]
    r /= r[0] + 1e-20
    a, b = int(SR / hi), int(SR / lo)
    seg = r[a:b]
    # the first peak that is nearly as high as the highest: not an octave below
    top = seg.max()
    i = next((j for j in range(1, len(seg) - 1) if seg[j] >= 0.9 * top and seg[j] >= seg[j - 1] and seg[j] >= seg[j + 1]), None)
    if i is None or top < 0.3:   # nothing periodic
        return float("nan")
    p = 0.5 * (seg[i - 1] - seg[i + 1]) / (seg[i - 1] - 2 * seg[i] + seg[i + 1])
    return SR / (a + i + p)


def check_feedback():
    print("Feedback, Fb Tune on: the pitch the loop rings at against Fb Note (a click into Feedback 95 %)")
    errs = []
    notes =[("A0", 33), ("A1", 45), ("E2", 52), ("A2", 57), ("A3", 69), ("A4", 81)]
    for circuit in ("Tube", "Fuzz", "Fold", "Slew"):
        cells = []
        for name, midi in notes:
            # C3 = MIDI 60 (the MPC's naming), so A1 = MIDI 45 = 110 Hz.
            hz = 440.0 * 2 ** ((midi - 69) / 12.0)
            s = dict(CLEAN, Drive=6, Circuit=circuit, Character=0, Feedback=95, **{"Fb Tune": 1, "Fb Note": name})
            y, _ = render(s, "click", 2.0, name="fb")
            got = pitch_of(y[int(0.4 * SR): int(1.4 * SR), 0], lo=25, hi=1500)
            cents = 1200 * np.log2(got / hz)
            errs.append(abs(cents))
            cells.append("%s %+.0f c" % (name, cents))
        print("  %-6s %s" % (circuit, ", ".join(cells)))
    print("  worst pitch error %.0f cents" % max(errs))
    print("Loop level: drums, then silence; Feedback +-100 %, Fb Time 1/12/50 ms; peak and the last second")
    worst = -99.0
    for circuit in CIRCUITS:
        cells = []
        for fb in (100, -100):
            for ms in (1, 12, 50):
                s = dict(CLEAN, Drive=24, Circuit=circuit, Feedback=fb, **{"Fb Time": ms})
                _, st = render(s, "drums", 6.0, name="fbl", extra=["--in-len", "3"])
                worst = max(worst, st["peak_db"])
                cells.append("%+d/%d: %.1f/%.0f" % (fb, ms, st["peak_db"], st["tail_rms_db"]))
        print("  %-8s %s" % (circuit, " ".join(cells)))
    print("  loudest peak %.1f dBFS" % worst)
    return max(errs), worst


def check_sync():
    print("LFO Sync at 120 BPM (render's transport): the period of Drive's motion against the division")
    out = []
    for div, beats in (("1/4", 1.0), ("1/2", 2.0), ("1/1", 4.0)):
        s = dict(CLEAN, Drive=12, **{"LFO>Drive": 100, "LFO Sync": 1, "LFO Div": div, "LFO Shape": "Sine"})
        y, _ = render(s, "sine:200", 9.0, name="sync")
        e = np.abs(signal.hilbert(y[:, 0]))
        e = signal.decimate(signal.decimate(e, 10), 10)   # 441 Hz
        e = e[441:] - np.mean(e[441:])
        n = len(e)
        r = np.fft.irfft(np.abs(np.fft.rfft(e, 2 * n)) ** 2)[:n]
        want = beats * 0.5 * 441.0
        lo, hi = int(want * 0.6), int(want * 1.6)
        i = lo + int(np.argmax(r[lo:hi]))
        got = i / 441.0
        out.append(abs(got / (beats * 0.5) - 1))
        print("  %-6s period %.3f s, expected %.3f s" % (div, got, beats * 0.5))
    return max(out)


CHECKS = {"alias": check_alias, "thd": check_thd, "align": check_align, "autogain": check_autogain,
          "clicks": check_clicks, "feedback": check_feedback, "sync": check_sync}

if __name__ == "__main__":
    which = sys.argv[1:] or ["all"]
    if which == ["all"]:
        which = list(CHECKS)
    for w in which:
        CHECKS[w]()
        print()
