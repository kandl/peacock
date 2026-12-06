"""Harmonic / aliasing analysis of a sine rendered through a nonlinearity.

  analyse_alias.py <hz> <file.wav> [file.wav ...] [--skip s] [--band lo hi]

For each file (first channel, or the mean of both): Blackman-Harris FFT over 1 s after `skip`,
then sorts the energy between `lo` and `hi` Hz into
  - harmonics: bins within +-8 Hz of k * hz (k >= 1, below Nyquist),
  - everything else: aliases (and noise).
Prints one JSON line per file: fundamental level, THD, H2/H3 in dB below the fundamental,
alias energy relative to the harmonic energy, and the strongest alias component.
"""
import json, sys
import numpy as np
from scipy.io import wavfile
from scipy.signal.windows import blackmanharris


def load(path):
    sr, x = wavfile.read(path)
    x = x.astype(np.float64)
    if x.dtype.kind == "i":
        x /= 32768.0
    if x.ndim == 2:
        x = x.mean(axis=1)
    return sr, x


def analyse(path, hz, skip=0.5, lo=20.0, hi=20000.0):
    sr, x = load(path)
    n = sr  # 1 s, 1 Hz bins
    seg = x[int(skip * sr): int(skip * sr) + n]
    w = blackmanharris(n)
    spec = np.abs(np.fft.rfft(seg * w)) ** 2
    freqs = np.fft.rfftfreq(n, 1.0 / sr)
    band = (freqs >= lo) & (freqs <= hi)
    harm = np.zeros_like(band)
    levels = {}
    k = 1
    while k * hz < sr / 2:
        m = np.abs(freqs - k * hz) <= 8.0
        harm |= m
        levels[k] = spec[m].sum()
        k += 1
    alias = band & ~harm
    harm_e = spec[band & harm].sum()
    alias_e = spec[alias].sum()
    fund = levels[1]
    db = lambda e: 10 * np.log10(max(e, 1e-30))
    # strongest alias component: peak bin among alias bins, as a level relative to the fundamental
    a_spec = np.where(alias, spec, 0.0)
    i = int(np.argmax(a_spec))
    # amplitude of the fundamental (window-normalised): sum of bins == power * sum(w^2) * n/2 ... use ratio only
    thd = sum(v for kk, v in levels.items() if kk >= 2)
    return {
        "file": path.split("/")[-1],
        "fund_rms_db": round(db(fund / (np.sum(w ** 2) * n / 2)) , 2),
        "thd_pct": round(100 * np.sqrt(thd / fund), 3),
        "h2_dbc": round(db(levels.get(2, 0) / fund), 1),
        "h3_dbc": round(db(levels.get(3, 0) / fund), 1),
        "alias_db_rel_harmonics": round(db(alias_e / harm_e), 1),
        "worst_alias_dbc": round(db(a_spec[i] / spec[np.abs(freqs - hz) <= 8.0].max()), 1),
        "worst_alias_hz": float(freqs[i]),
    }


if __name__ == "__main__":
    args = sys.argv[1:]
    skip, lo, hi = 0.5, 20.0, 20000.0
    if "--skip" in args:
        i = args.index("--skip"); skip = float(args[i + 1]); del args[i:i + 2]
    if "--band" in args:
        i = args.index("--band"); lo, hi = float(args[i + 1]), float(args[i + 2]); del args[i:i + 3]
    hz = float(args[0])
    for p in args[1:]:
        print(json.dumps(analyse(p, hz, skip, lo, hi)))
