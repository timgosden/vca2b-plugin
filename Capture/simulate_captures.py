#!/usr/bin/env python3
"""Makes a fake capture folder by rendering every pass through the model with a known 'truth' profile,
plus interface latency, gain and noise. Used to check fit_profile.py gets the truth back.

    python3 simulate_captures.py <vca2b-render> <truth.json> <out folder>
"""
import json, os, shutil, subprocess, sys
import numpy as np
import soundfile as sf

render, truth, out = sys.argv[1:4]
here = os.path.dirname(os.path.abspath(__file__))
os.makedirs(out, exist_ok=True)
for f in ("VCA2B-capture-signal.flac", "VCA2B-capture-signal.json", "capture_passes.json"):
    shutil.copy(os.path.join(here, f), out)
dry, sr = sf.read(os.path.join(here, "VCA2B-capture-signal.flac"))
dp = os.path.join(out, "_dry.wav"); sf.write(dp, dry, sr, subtype="FLOAT")
plan = json.load(open(os.path.join(here, "capture_passes.json")))
rng = np.random.default_rng(1)
lat, iface = 211, 10 ** (-0.6 / 20)
for p in plan["passes"]:
    if p.get("nam"):
        continue
    s = {k: p.get(k, v) for k, v in plan["defaults"].items()}
    if p.get("loopback"):
        y = dry.copy()
    else:
        cmd = [render, dp, os.path.join(out, "_r.wav"), "--profile", truth, "--dbu", "18"]
        for k in ("threshold", "ratio", "attack", "release", "output", "preset", "limiter"):
            cmd += ["--set", f"{k}={s[k]}"]
        cmd += ["--set", f"mode={1 if s['mode'] == 'preset' else 0}"]
        subprocess.run(cmd, check=True)
        y = sf.read(os.path.join(out, "_r.wav"))[0]
    y = np.concatenate([np.zeros(lat), y * iface, np.zeros(int(1.5 * sr) - lat)])
    y += rng.standard_normal(len(y)) * 10 ** (-95 / 20)
    sf.write(os.path.join(out, f"pass-{p['id']}.wav"), y, sr, subtype="PCM_24")
    print("pass", p["id"])
json.dump({"interface_dbu_at_0dbfs": 18.0}, open(os.path.join(out, "session.json"), "w"))
os.remove(dp); os.remove(os.path.join(out, "_r.wav"))
