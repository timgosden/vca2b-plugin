#!/usr/bin/env python3
"""Builds the re-amp test signal for measuring the LCA 2B.

Writes VCA2B-capture-signal.wav (48 kHz, 24-bit, mono) and VCA2B-capture-signal.json, which records
where each section sits so fit_profile.py can find them. Levels are in dBFS (sine peak); the fitter
turns them into dBu using your interface's level at 0 dBFS.
"""
import json, sys
import numpy as np
import soundfile as sf

SR = 48000

def tone(freq, dur, dbfs):
    t = np.arange(int(dur * SR)) / SR
    return (10 ** (dbfs / 20)) * np.sin(2 * np.pi * freq * t)

def fade(x, ms=3):
    n = int(ms * SR / 1000)
    w = 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, n))
    x = x.copy(); x[:n] *= w; x[-n:] *= w[::-1]
    return x

def silence(dur):
    return np.zeros(int(dur * SR))

def chirp(dur, f0, f1, dbfs):
    t = np.arange(int(dur * SR)) / SR
    k = np.log(f1 / f0) / dur
    return fade((10 ** (dbfs / 20)) * np.sin(2 * np.pi * f0 * (np.exp(k * t) - 1) / k))

def continuous_steps(freq, levels, step):
    """One unbroken sine whose level jumps at whole cycles (no clicks, no phase reset)."""
    n = int(step * SR)
    t = np.arange(n * len(levels)) / SR
    amp = np.repeat([10 ** (l / 20) for l in levels], n)
    return np.sin(2 * np.pi * freq * t) * amp

def main(out="VCA2B-capture-signal"):
    rng = np.random.default_rng(7)
    parts, sections = [], []
    def add(name, x, **meta):
        start = sum(len(p) for p in parts) / SR
        parts.append(x)
        if name:
            sections.append(dict(name=name, start=start, duration=len(x) / SR, **meta))

    add(None, silence(0.5))
    add("sync", chirp(0.25, 200, 8000, -45))   # quiet, so it never makes the unit compress
    add(None, silence(2.0))

    # Static curve: 1 kHz staircase, -48 to -2 dBFS in 2 dB steps, 1 s each.
    levels = list(range(-48, 0, 2))
    add("staircase", fade(continuous_steps(1000, levels, 1.0)), freq=1000, levels=levels, step=1.0)
    add(None, silence(2.0))

    # Time constants: quiet 1 kHz carrier with +30 dB bursts of growing length, each followed by 5 s of carrier
    # so the recovery (release) can be read off the carrier's level.
    base, lift, recover = -44, 30, 5.0
    bursts = [0.05, 0.3, 1.0, 3.0]
    seq, marks, t = [], [], 0.0
    for b in bursts:
        seq += [base] * int(round(0.5 * 1000)) ; t += 0.5
        marks.append(dict(start=t, length=b))
        seq += [base + lift] * int(round(b * 1000)); t += b
        seq += [base] * int(round(recover * 1000)); t += recover
    add("bursts", fade(continuous_steps(1000, seq, 0.001)), freq=1000, base=base, lift=lift, bursts=marks)
    add(None, silence(1.0))

    # Frequency response below threshold
    add("sweep", chirp(6.0, 20, 20000, -30), f0=20, f1=20000, dbfs=-30)
    add(None, silence(1.0))

    # Harmonics: low tone for the transformers, mid tone for the tubes
    add("tone100", fade(tone(100, 2.0, -12)), freq=100, dbfs=-12)
    add("tone1k", fade(tone(1000, 2.0, -6)), freq=1000, dbfs=-6)
    add(None, silence(1.0))

    # Programme-like material for checking the fit by ear and by numbers
    white = rng.standard_normal(int(4 * SR))
    pink = np.fft.irfft(np.fft.rfft(white) / np.sqrt(np.maximum(1, np.arange(len(white) // 2 + 1))), len(white))
    pink *= 10 ** (-24 / 20) / np.sqrt(np.mean(pink ** 2))
    add("pink", fade(pink), rms_dbfs=-24)
    hits = np.zeros(int(4 * SR))
    env = np.exp(-np.arange(int(0.25 * SR)) / (0.04 * SR))
    for i in range(8):
        s = int(i * 0.5 * SR)
        hits[s:s + len(env)] += rng.standard_normal(len(env)) * env * 10 ** ((-8 - 6 * (i % 2)) / 20)
    hits *= 10 ** (-3 / 20) / np.max(np.abs(hits))
    add("hits", hits, peak_dbfs=-3)
    add(None, silence(1.5))

    x = np.concatenate(parts).astype(np.float32)
    assert np.max(np.abs(x)) < 1.0
    sf.write(out + ".wav", x, SR, subtype="PCM_24")
    with open(out + ".json", "w") as f:
        json.dump(dict(sample_rate=SR, length=len(x) / SR, sections=sections), f, indent=1)
    print(f"{out}.wav  {len(x) / SR:.1f} s")

if __name__ == "__main__":
    main(*sys.argv[1:])
