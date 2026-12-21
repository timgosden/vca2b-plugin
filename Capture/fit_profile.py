#!/usr/bin/env python3
"""Fits a VCA-2B profile (knob laws, timings, tube colour) to captures made with VCA2B Capture.

    python3 fit_profile.py "<capture folder>" [--out profile.json] [--render path/to/vca2b-render]

The capture folder holds pass-NN.wav, session.json, capture_passes.json and the test signal.
With --render, the fitted profile is checked (and the presets refined) by rendering every pass
through the plugin's own model and comparing gain reduction envelopes.
"""
import argparse, json, os, subprocess, sys, tempfile
import numpy as np
import soundfile as sf
from scipy.optimize import least_squares, minimize

# ----------------------------------------------------------------------------- helpers

# Side chain law from the TE151-44 schematic (same as Source/Vca2bModel.cpp):
#   control steps v = gain * (A / T0 - 1), clipped at 0;  GR dB = curve(v)
# with gain set by the ratio and T0 placed so the threshold reads the 1 dB GR point.
CONTROL_CURVE = [0.0, 0.5, 1.0, 1.5, 2.5, 3.5, 5.5, 8.0, 11.0, 15.0, 20.0]

def curve(v, cc=CONTROL_CURVE):
    v = np.asarray(v, float)
    last = len(cc) - 1
    ext = cc[-1] + (v - last) * (cc[-1] - cc[-2])
    return np.where(v <= 0, 0.0, np.where(v >= last, ext, np.interp(v, np.arange(len(cc)), cc)))

def steps_for_db(d, cc=CONTROL_CURVE):
    lo, hi = 0.0, 1.0
    while curve(hi, cc) < d and hi < 1000:
        hi *= 2
    for _ in range(40):
        mid = 0.5 * (lo + hi)
        if curve(mid, cc) < d: lo = mid
        else: hi = mid
    return 0.5 * (lo + hi)

def law_gr(lout_dbu, threshold_dbu, ratio, cc=CONTROL_CURVE):
    """Static gain reduction for an output (cell) level, by the side chain law."""
    gain = max(0.0, ratio - 1.0) / ((cc[1] - cc[0]) * 0.11512925)
    if gain <= 1e-6:
        return np.zeros_like(np.asarray(lout_dbu, float))
    t0 = threshold_dbu - 20 * np.log10(1 + steps_for_db(1.0, cc) / gain)
    return curve(gain * (10 ** ((np.asarray(lout_dbu, float) - t0) / 20) - 1), cc)

def tone_amp(x, sr, f, t0, t1):
    a, b = int(t0 * sr), int(t1 * sr)
    t = np.arange(a, b) / sr
    seg = x[a:b]
    return 2 * np.hypot(seg @ np.cos(2 * np.pi * f * t), seg @ np.sin(2 * np.pi * f * t)) / max(1, b - a)

def harmonics(x, sr, f, t0, t1, n=3):
    return [tone_amp(x, sr, f * k, t0, t1) for k in range(1, n + 1)]

def envelope(x, sr, f):
    """1 kHz carrier amplitude over time, one-cycle moving average after complex demodulation."""
    t = np.arange(len(x)) / sr
    z = x * np.exp(-2j * np.pi * f * t)
    w = int(round(sr / f))
    k = np.ones(w) / w
    return 2 * np.abs(np.convolve(z, k, mode="same"))

def db(x):
    return 20 * np.log10(np.maximum(np.abs(x), 1e-12))

def find_lag(take, dry, sync):
    s0, n = int(sync["start"] * SR), int(sync["duration"] * SR)
    ref = dry[s0:s0 + n]
    seg = take[:s0 + n + 2 * SR]
    N = 1 << int(np.ceil(np.log2(len(seg) + n)))
    c = np.fft.irfft(np.fft.rfft(seg, N) * np.conj(np.fft.rfft(ref, N)), N)[:len(seg)]
    return int(np.argmax(np.abs(c))) - s0

# ----------------------------------------------------------------------------- analysis of one pass

def section(meta, name):
    return next(s for s in meta["sections"] if s["name"] == name)

def staircase_points(dry, y, meta):
    st = section(meta, "staircase")
    out = []
    for i, lvl in enumerate(st["levels"]):
        t1 = st["start"] + (i + 1) * st["step"]
        t0 = t1 - 0.4
        ai = tone_amp(dry, SR, 1000, t0, t1)
        h = harmonics(y, SR, 1000, t0, t1)
        out.append(dict(in_dbfs=db(ai), out_dbfs=db(h[0]), h2=h[1] / max(h[0], 1e-12), h3=h[2] / max(h[0], 1e-12)))
    return out

def gr_envelope(dry, y, meta, ref_gain_db):
    b = section(meta, "bursts")
    a, e = int(b["start"] * SR), int((b["start"] + b["duration"]) * SR)
    ei, eo = envelope(dry[a:e], SR, 1000), envelope(y[a:e], SR, 1000)
    gr = ref_gain_db - (db(eo) - db(ei))
    return gr, b

def time_constants(gr, b):
    """Attack (63 % rise) from the 1 s burst, release (exponential fit) after the 3 s burst."""
    def at(t):
        return int(t * SR)
    res = {}
    m = next(x for x in b["bursts"] if abs(x["length"] - 1.0) < 1e-3)
    s, L = m["start"], m["length"]
    plateau = np.median(gr[at(s + L - 0.15):at(s + L - 0.02)])
    pre = np.median(gr[at(s - 0.3):at(s - 0.05)])
    rise = gr[at(s):at(s + L)] - pre
    target = 0.632 * (plateau - pre)
    idx = np.argmax(rise >= target) if plateau - pre > 0.5 else 0
    res["attack_ms"] = 1000 * idx / SR if idx > 0 else None
    res["plateau_db"] = float(plateau - pre)

    rel = []
    for m in b["bursts"]:
        end = m["start"] + m["length"]
        seg = gr[at(end + 0.002):at(end + 4.9)] - np.median(gr[at(end + 4.7):at(end + 4.95)])
        g0 = seg[0] if len(seg) else 0
        if g0 < 1.0:
            rel.append(None); continue
        mask = (seg < 0.85 * g0) & (seg > 0.15 * g0)
        if mask.sum() < 50:
            rel.append(None); continue
        t = np.arange(len(seg))[mask] / SR
        slope = np.polyfit(t, np.log(seg[mask]), 1)[0]
        rel.append(-1.0 / slope if slope < 0 else None)
    res["release_s_by_burst"] = rel
    good = [r for r in rel[-2:] if r]
    res["release_s"] = float(np.median(good)) if good else None
    return res

def fit_static(points, ref_gain_db, ratio_fixed=None):
    lin = np.array([p["in_dbfs"] for p in points]) + DBU
    gr = ref_gain_db - (np.array([p["out_dbfs"] for p in points]) - np.array([p["in_dbfs"] for p in points]))
    lout = lin - gr
    if gr.max() < 1.0:
        return None
    # ignore quiet steps still recovering from earlier gain reduction (only the top of the curve matters)
    keep = lin > lin[np.argmax(gr > 1.0)] - 15.0
    lin, gr, lout = lin[keep], gr[keep], lout[keep]
    t_start = float(lout[np.argmax(gr > 1.0)])
    if ratio_fixed is None:
        r = least_squares(lambda v: law_gr(lout, v[0], v[1]) - gr, [t_start, 3.0], bounds=([-40, 1.05], [40, 60]))
        t, ratio = r.x
    else:
        r = least_squares(lambda v: law_gr(lout, v[0], ratio_fixed) - gr, [t_start], bounds=([-40], [40]))
        t, ratio = r.x[0], ratio_fixed
    return dict(threshold_dbu=float(t), ratio=float(ratio), rms_error_db=float(np.sqrt(np.mean(r.fun ** 2))))

# ----------------------------------------------------------------------------- sanity checks

# What the schematic and manual allow, with generous margins for part tolerances.
LIMITS = {"threshold_dbu": (-32.0, 26.0), "ratio": (1.2, 40.0), "attack_ms": (0.05, 300.0), "release_s": (0.02, 12.0)}
ORDER = {"threshold": ("threshold_dbu", -1), "ratio": ("ratio", +1), "attack": ("attack_ms", +1),
         "release": ("release_s", +1), "limiter": ("threshold_dbu", -1)}

def value_of(q, key):
    if key in ("threshold_dbu", "ratio"):
        return (q.get("static") or {}).get(key)
    return (q.get("times") or {}).get(key)

def drop(q, key):
    if key in ("threshold_dbu", "ratio"):
        q["static"] = None
    elif q.get("times"):
        q["times"][key] = None

def sanity_checks(passes, dry, meta, unit_db, loop_db=None):
    """Takes out anything a correct take couldn't produce, and says which pass to redo."""
    w = []
    if loop_db is not None and abs(loop_db) > 3.0:
        w.append(f"pass 00: the loopback gain is {loop_db:+.1f} dB. Check the interface gain knob is at its usual mark.")
    off = next((q for q in passes if q["id"] == "01"), None)
    if off is not None:
        pts = staircase_points(dry, off["y"], meta)
        g = np.array([p["out_dbfs"] - p["in_dbfs"] for p in pts])
        if g[:15].max() - g.min() > 0.5:
            w.append("pass 01: shows gain reduction. Both thresholds must be fully anticlockwise (OFF). Redo pass 01.")
    lags = [q["lag"] for q in passes]
    med = np.median(lags)
    for q in passes:
        if abs(q["lag"] - med) > 0.002 * SR:
            w.append(f"pass {q['id']}: the round trip delay changed ({q['lag']} vs {int(med)} samples). Was the buffer size changed?")
    for q in passes:
        if q["loopback"] or q["id"] == "01" or "channel2" in q["sweep"] or "points" not in q:
            continue
        compressing = float(q["settings"]["threshold"]) > 0 or float(q["settings"]["limiter"]) > 0
        if compressing and q.get("static") is None:
            w.append(f"pass {q['id']}: no gain reduction at all. Check the threshold knob and that the unit isn't bypassed. Redo it.")
        for key, (lo, hi) in LIMITS.items():
            v = value_of(q, key)
            if v is not None and not lo <= v <= hi:
                w.append(f"pass {q['id']}: {key} came out at {v:.3g}, outside what the circuit can do. Left out; redo it.")
                drop(q, key)
    # each knob's values must move one way along the dial; a pass out of order had a knob set wrong
    for sweep, (key, sign) in ORDER.items():
        pts = sorted([(float(q["settings"][sweep]), q) for q in passes
                      if sweep in q["sweep"].split(",") and q["settings"]["mode"] == "manual" and value_of(q, key) is not None],
                     key=lambda t: t[0])
        changed = True
        while changed and len(pts) >= 3:
            changed = False
            vals = [sign * value_of(q, key) for _, q in pts]
            bad = [i for i in range(len(vals) - 1) if vals[i + 1] < vals[i] - 1e-6]
            if not bad:
                break
            # take out the point whose removal leaves the rest in order with the least disturbance
            cands = {bad[0], bad[0] + 1}
            def ok_without(i):
                v = vals[:i] + vals[i + 1:]
                return all(v[k + 1] >= v[k] - 1e-6 for k in range(len(v) - 1))
            i = next((c for c in sorted(cands) if ok_without(c)), bad[0] + 1)
            dial, q = pts.pop(i)
            w.append(f"pass {q['id']}: {sweep} at {dial:g} doesn't fit between its neighbours, so a knob was probably "
                     "set differently. Left out; redo it.")
            drop(q, key)
            changed = True
        # neighbouring dial positions must actually differ: two passes giving the same answer
        # means one of them had the knob somewhere else
        pts = [(d, q) for d, q in pts if value_of(q, key) is not None]
        for (d0, q0), (d1, q1) in zip(pts, pts[1:]):
            v0, v1 = value_of(q0, key), value_of(q1, key)
            if v0 is None or v1 is None:
                continue
            same = abs(v1 - v0) < 0.8 if key == "threshold_dbu" else abs(np.log(v1 / v0)) < 0.05
            if same and d1 - d0 >= 2.0:
                bad = q1 if q1.get("full") and not q0.get("full") else q0 if q0.get("full") else q1
                w.append(f"passes {q0['id']} and {q1['id']}: {sweep} at {d0:g} and {d1:g} gave the same result, so one "
                         f"knob was set wrong. Pass {bad['id']} left out; redo both to be sure.")
                drop(bad, key)
    return w

def compare_passes(passes, w):
    """Checks that need two passes: output knob outside the loop, channel 2 against channel 1."""
    by = {q["id"]: q for q in passes}
    centre = next((q for q in passes if q["sweep"] == "threshold,ratio,attack,release"), None)
    if centre is None or "gr" not in centre:
        return
    for q in passes:
        if "gr" not in q or q is centre:
            continue
        same_knobs = all(q["settings"][k] == centre["settings"][k] for k in ("threshold", "ratio", "attack", "release", "mode", "limiter"))
        if not same_knobs:
            continue
        d = float(np.sqrt(np.mean((q["gr"] - centre["gr"]) ** 2)))
        if q["sweep"] == "output" and d > 0.5:
            w.append(f"pass {q['id']}: turning the output up changed the compression by {d:.1f} dB. On the schematic the "
                     "output knob is outside the loop, so either a knob moved or this unit differs. Tell Claude.")
        if "channel2" in q["sweep"]:
            note = f"channel 2 matches channel 1 within {d:.2f} dB" if d <= 0.5 else \
                   f"channel 2 compresses {d:.1f} dB differently from channel 1 (worth a service check, or a separate channel 2 profile)"
            w.append(f"pass {q['id']}: {note}.")

# ----------------------------------------------------------------------------- main

def load_mono(path):
    x, sr = sf.read(path, always_2d=True)
    assert sr == SR, f"{path}: {sr} Hz, expected {SR}"
    return x[:, 0].astype(np.float64)

def main():
    global SR, DBU
    ap = argparse.ArgumentParser()
    ap.add_argument("folder")
    ap.add_argument("--out", default=None)
    ap.add_argument("--render", default=None)
    args = ap.parse_args()
    F = args.folder

    meta = json.load(open(os.path.join(F, "VCA2B-capture-signal.json")))
    SR = meta["sample_rate"]
    plan = json.load(open(os.path.join(F, "capture_passes.json")))
    session = json.load(open(os.path.join(F, "session.json")))
    DBU = float(session.get("interface_dbu_at_0dbfs", 18.0))
    dry = load_mono(os.path.join(F, "VCA2B-capture-signal.flac"))
    sync = section(meta, "sync")

    defaults = plan["defaults"]
    passes = []
    for p in plan["passes"]:
        if p.get("nam"):
            continue   # the NAM pass plays the NAM trainer's own file; train it with the NAM trainer
        path = os.path.join(F, f"pass-{p['id']}.wav")
        if not os.path.exists(path):
            print(f"pass {p['id']}: missing, skipped")
            continue
        take = load_mono(path)
        lag = find_lag(take, dry, sync)
        y = take[max(0, lag):max(0, lag) + len(dry)]
        if len(y) < len(dry):
            y = np.pad(y, (0, len(dry) - len(y)))
        s = {k: p.get(k, v) for k, v in defaults.items()}
        # channel 2 passes only check the match between the two sides, they don't feed the tables
        sweep = "channel2" if int(p.get("channel", 1)) != 1 else p.get("sweep", "")
        passes.append(dict(id=p["id"], full=p.get("set") == "full", sweep=sweep, loopback=p.get("loopback", False), settings=s, y=y, lag=lag))
        print(f"pass {p['id']}: latency {lag} samples")

    # Interface correction from the loopback, unit's own gain from the compressor-off pass
    loop = next((q for q in passes if q["loopback"]), None)
    iface_db = 0.0
    if loop is not None:
        pts = staircase_points(dry, loop["y"], meta)
        iface_db = float(np.median([q["out_dbfs"] - q["in_dbfs"] for q in pts[:15]]))
        for q in passes:
            q["y"] = q["y"] * 10 ** (-iface_db / 20)
        print(f"interface loop gain {iface_db:+.2f} dB (removed)")
    off = next((q for q in passes if q["id"] == "01"), None)
    unit_db = 0.0
    if off is not None:
        pts = staircase_points(dry, off["y"], meta)
        unit_db = float(np.median([q["out_dbfs"] - q["in_dbfs"] for q in pts[:15]]))
        print(f"unit gain at the 0 dB output mark, compressor off: {unit_db:+.2f} dB")

    report = {"interface_dbu_at_0dbfs": DBU, "unit_gain_db": unit_db, "passes": {}}
    for q in passes:
        if q["loopback"] or q["id"] == "01":
            continue
        pts = staircase_points(dry, q["y"], meta)
        lim_only = "limiter" in q["sweep"]
        ref = unit_db + float(q["settings"]["output"])   # the output knob is plain gain after the loop
        st = fit_static(pts, ref, ratio_fixed=20.0 if lim_only else None)
        gr, b = gr_envelope(dry, q["y"], meta, ref)
        tc = time_constants(gr, b)
        q.update(points=pts, static=st, times=tc, gr=gr)
        report["passes"][q["id"]] = dict(settings=q["settings"], static=st, times=tc)
        if st:
            print(f"pass {q['id']}: T {st['threshold_dbu']:+.1f} dBu  R {st['ratio']:.2f}  "
                  f"att {tc['attack_ms']}  rel {tc['release_s']}")

    warnings = sanity_checks(passes, dry, meta, unit_db, loop_db=iface_db if loop is not None else None)

    # ------------------------------------------------------------------ build the profile
    prof = {"name": "Measured " + os.path.basename(os.path.normpath(F))}
    def table(sweep, key, value_fn, extra=()):
        pts = list(extra)
        for q in passes:
            if sweep in q["sweep"].split(",") and q.get("static"):
                v = value_fn(q)
                if v is not None:
                    pts.append([float(q["settings"][key]), float(v)])
        pts.sort()
        return pts if len(pts) >= 2 else None

    def with_bottom(t):
        """Threshold-style table: dial 0 is OFF. If the lowest measured point is above the bottom,
        extend the line through the two lowest points down to dial 0.01 (the scale is linear in dB)."""
        t = [[max(0.01, d), v] for d, v in t]
        if t[0][0] > 0.5:
            (d0, v0), (d1, v1) = t[0], t[1]
            t.insert(0, [0.01, float(np.clip(v0 + (v0 - v1) / (d1 - d0) * (d0 - 0.01), -40, 30))])
        return [[0.0, 40.0]] + t
    t = table("threshold", "threshold", lambda q: q["static"]["threshold_dbu"])
    if t: prof["threshold_dbu"] = with_bottom(t)
    t = table("ratio", "ratio", lambda q: q["static"]["ratio"])
    if t: prof["ratio"] = t
    t = table("attack", "attack", lambda q: q["times"]["attack_ms"])
    if t: prof["attack_ms"] = t
    t = table("release", "release", lambda q: q["times"]["release_s"])
    if t: prof["release_s"] = t
    t = table("limiter", "limiter", lambda q: q["static"]["threshold_dbu"])
    if t: prof["limiter_threshold_dbu"] = with_bottom(t)
    lims = [q for q in passes if q.get("static") and "limiter" in q["sweep"]]
    if lims:
        prof["limiter"] = {
            "attack_ms": float(np.median([q["times"]["attack_ms"] for q in lims if q["times"]["attack_ms"]] or [0.6])),
            "release_s": float(np.median([q["times"]["release_s"] for q in lims if q["times"]["release_s"]] or [0.5])),
        }

    # Presets: attack and release per preset; programme-dependent ones refined with the model if available
    presets = []
    for n in range(1, 7):
        q = next((x for x in passes if x["settings"].get("mode") == "preset" and int(x["settings"]["preset"]) == n and x.get("times")), None)
        if q is None:
            presets.append({}); continue
        rel = [r for r in q["times"]["release_s_by_burst"] if r]
        presets.append({"attack_ms": q["times"]["attack_ms"] or 1.5, "release_s": [float(np.median(rel))] if rel else [0.5],
                        "_measured_by_burst": q["times"]["release_s_by_burst"]})
    if any(presets):
        prof["presets"] = [{k: v for k, v in p.items() if not k.startswith("_")} for p in presets]

    if args.render:
        # The measured 63 % attack is the closed loop's, a few times faster than the RC network.
        if "attack_ms" in prof:
            prof["attack_ms"] = [[d, 2.5 * v] for d, v in prof["attack_ms"]]
        # Each stage leans on the others (heavy gain reduction distorts, the attack shapes the
        # release tails), so go round twice: colour, static curves, then the timings.
        for rnd in (1, 2):
            print(f"--- model fit, round {rnd}")
            refine_colour(args.render, prof, passes, dry, meta, unit_db)
            refine_static(args.render, prof, passes, dry, meta, unit_db)
            refine_times(args.render, prof, passes, dry, meta, unit_db, narrow=rnd > 1)
        refine_presets(args.render, prof, passes, dry, meta, unit_db)
        report["model_check"] = model_check(args.render, prof, passes, dry, meta, unit_db)
        errs = {k: v for k, v in report["model_check"].items()}
        if errs:
            med = float(np.median(list(errs.values())))
            for k, v in errs.items():
                if v > max(0.5, 3 * med):
                    warnings.append(f"pass {k}: the model can't match this take well ({v:.1f} dB rms vs {med:.1f} typical). "
                                    "Check the knobs were as shown, and redo it if unsure.")
        compare_passes(passes, warnings)

    report["warnings"] = warnings
    print("\n".join(["", "Checks:"] + (warnings or ["all passes look consistent"])))
    with open(os.path.join(F, "VCA2B-fit-checks.txt"), "w") as fh:
        fh.write("\n".join(warnings or ["All passes look consistent."]) + "\n")

    out = args.out or os.path.join(F, "VCA2B-profile.json")
    for p in prof.get("presets", []):
        p.setdefault("charge_s", [1.0] * (len(p.get("release_s", [1])) - 1))
    json.dump(prof, open(out, "w"), indent=2)
    json.dump(report, open(os.path.splitext(out)[0] + "-report.json", "w"), indent=1, default=float)
    print("wrote", out)

# ----------------------------------------------------------------------------- model in the loop

def render(binary, prof, settings, dry_path, tmp):
    pj = os.path.join(tmp, "p.json"); json.dump(prof, open(pj, "w"))
    out = os.path.join(tmp, "r.wav")
    cmd = [binary, dry_path, out, "--profile", pj, "--dbu", str(DBU)]
    for k in ("threshold", "ratio", "attack", "release", "output", "preset", "limiter"):
        cmd += ["--set", f"{k}={settings[k]}"]
    cmd += ["--set", f"mode={1 if settings['mode'] == 'preset' else 0}"]
    subprocess.run(cmd, check=True)
    return sf.read(out)[0]

def model_check(binary, prof, passes, dry, meta, unit_db):
    res = {}
    with tempfile.TemporaryDirectory() as tmp:
        dp = os.path.join(tmp, "dry.wav"); sf.write(dp, dry, SR, subtype="FLOAT")
        for q in passes:
            if "gr" not in q:
                continue
            y = render(binary, prof, q["settings"], dp, tmp) * 10 ** (unit_db / 20)
            gm, _ = gr_envelope(dry, y, meta, unit_db + float(q["settings"]["output"]))
            res[q["id"]] = float(np.sqrt(np.mean((gm - q["gr"]) ** 2)))
            print(f"model check pass {q['id']}: GR envelope error {res[q['id']]:.2f} dB rms")
    return res

def refine_static(binary, prof, passes, dry, meta, unit_db):
    """Moves each threshold and ratio table point so the model's staircase matches the take.
    The detector averages the rectified signal through the attack/release network, so the
    analytic fit (which assumes a peak detector) is only the starting point."""
    from scipy.optimize import minimize_scalar
    with tempfile.TemporaryDirectory() as tmp:
        dp = os.path.join(tmp, "dry.wav"); sf.write(dp, dry, SR, subtype="FLOAT")
        for key, sweep, log in (("threshold_dbu", "threshold", False), ("ratio", "ratio", True), ("limiter_threshold_dbu", "limiter", False)):
            if key not in prof:
                continue
            for i, (dial, val) in enumerate(prof[key]):
                q = next((x for x in passes if sweep in x["sweep"].split(",") and x.get("points") and x.get("static")
                          and abs((float(x["settings"][sweep]) if key == "ratio" else max(0.01, float(x["settings"][sweep]))) - dial) < 1e-6
                          and x["settings"]["mode"] == "manual"), None)
                if q is None:
                    continue
                want = np.array([p["out_dbfs"] for p in q["points"]])
                def cost(u):
                    trial = json.loads(json.dumps(prof)); trial[key][i][1] = float(np.exp(u) if log else u)
                    y = render(binary, trial, q["settings"], dp, tmp) * 10 ** (unit_db / 20)
                    got = np.array([p["out_dbfs"] for p in staircase_points(dry, y, meta)])
                    return float(np.mean((got - want) ** 2))
                u0 = np.log(val) if log else val
                span = 0.4 if log else 4.0
                r = minimize_scalar(cost, bounds=(u0 - span, u0 + span), method="bounded", options={"xatol": 0.01 if log else 0.05, "maxiter": 14})
                prof[key][i][1] = float(np.exp(r.x) if log else r.x)
                print(f"{key} dial {dial}: {val:.3g} -> {prof[key][i][1]:.3g} (err {np.sqrt(r.fun):.2f} dB)")

def refine_colour(binary, prof, passes, dry, meta, unit_db):
    """Tube colour from the harmonics on the staircases. The ECC81 cell's 3rd harmonic grows with
    gain reduction at a rate set by the grid drive (the input transformer ratio); its 2nd comes
    from the imbalance left after trimming. Fitted with the component model itself."""
    from scipy.optimize import minimize_scalar
    qs = [q for q in passes if q.get("points") and q.get("static") and "channel2" not in q["sweep"]
          and q["settings"]["mode"] == "manual" and float(q["settings"]["ratio"]) >= 5][:2]
    if not qs:
        return
    prof.setdefault("colour", {})
    def harmonics_db(points, key):
        return np.array([20 * np.log10(max(p[key], 1e-7)) for p in points])
    with tempfile.TemporaryDirectory() as tmp:
        dp = os.path.join(tmp, "dry.wav"); sf.write(dp, dry, SR, subtype="FLOAT")
        def cost(key, field, value):
            trial = json.loads(json.dumps(prof)); trial["colour"][field] = float(value)
            err = []
            for q in qs:
                y = render(binary, trial, q["settings"], dp, tmp) * 10 ** (unit_db / 20)
                got, want = harmonics_db(staircase_points(dry, y, meta), key), harmonics_db(q["points"], key)
                use = want > -105   # below that it's the noise floor of the take
                err.extend((got - want)[use])
            return float(np.mean(np.square(err))) if err else 0.0
        r = minimize_scalar(lambda lv: cost("h3", "cell_drive", np.exp(lv)), bounds=(np.log(0.002), np.log(0.08)),
                            method="bounded", options={"xatol": 0.02, "maxiter": 16})
        prof["colour"]["cell_drive"] = float(np.exp(r.x))
        print(f"cell drive {prof['colour']['cell_drive']:.4f} V per dBu volt (H3 err {np.sqrt(r.fun):.1f} dB)")
        r = minimize_scalar(lambda v: cost("h2", "cell_imbalance", v), bounds=(0.0, 0.04),
                            method="bounded", options={"xatol": 2e-4, "maxiter": 16})
        prof["colour"]["cell_imbalance"] = float(r.x)
        print(f"cell imbalance {100 * r.x:.2f} % (H2 err {np.sqrt(r.fun):.1f} dB)")

def refine_times(binary, prof, passes, dry, meta, unit_db, narrow=False):
    """Adjusts each measured attack and release table point so the model's envelope matches the take."""
    from scipy.optimize import minimize_scalar
    with tempfile.TemporaryDirectory() as tmp:
        dp = os.path.join(tmp, "dry.wav"); sf.write(dp, dry, SR, subtype="FLOAT")
        # release first: it shows on its own in the recovery tails, and a wrong release would
        # otherwise be soaked up by the attack
        for key, sweep in (("release_s", "release"), ("attack_ms", "attack")):
            if key not in prof:
                continue
            for i, (dial, val) in enumerate(prof[key]):
                q = next((x for x in passes if sweep in x["sweep"].split(",") and "gr" in x
                          and float(x["settings"][sweep]) == dial and x["settings"]["mode"] == "manual"), None)
                if q is None:
                    continue
                def cost(lv):
                    trial = json.loads(json.dumps(prof)); trial[key][i][1] = float(np.exp(lv))
                    y = render(binary, trial, q["settings"], dp, tmp) * 10 ** (unit_db / 20)
                    gm, _ = gr_envelope(dry, y, meta, unit_db + float(q["settings"]["output"]))
                    return float(np.mean((gm - q["gr"]) ** 2))
                # The feedback loop closes faster than the RC itself, so the measured attack can be a
                # few times shorter than the network's time constant: search wide, upwards for attack.
                lv = np.log(val)
                span = 0.35 if narrow else 1.0
                lo, hi = lv - span, lv + span
                r = minimize_scalar(cost, bounds=(lo, hi), method="bounded", options={"xatol": 0.02, "maxiter": 18})
                prof[key][i][1] = float(np.exp(r.x))
                print(f"{key} dial {dial}: {val:.3g} -> {prof[key][i][1]:.3g}")

def refine_presets(binary, prof, passes, dry, meta, unit_db):
    with tempfile.TemporaryDirectory() as tmp:
        dp = os.path.join(tmp, "dry.wav"); sf.write(dp, dry, SR, subtype="FLOAT")
        for n in (1, 2, 3, 4, 5, 6):
            q = next((x for x in passes if x["settings"].get("mode") == "preset" and int(x["settings"]["preset"]) == n and "gr" in x), None)
            if q is None:
                continue
            stages = {5: 2, 6: 3}.get(n, 1)
            p0 = prof["presets"][n - 1]
            # the measured attack is the closed loop's, a few times faster than the network itself
            if stages == 1:
                x0 = np.log([p0["release_s"][0], 2.5 * p0["attack_ms"]])
            else:
                x0 = np.log([0.5, 4.0, 20.0][:stages] + [1.0, 4.0][:stages - 1] + [2.5 * p0["attack_ms"]])
            simplex = np.vstack([x0] + [x0 + 0.5 * np.eye(len(x0))[i] for i in range(len(x0))])
            def cost(v):
                v = np.exp(v)
                trial = json.loads(json.dumps(prof))
                trial["presets"][n - 1] = {"attack_ms": float(v[-1]), "release_s": list(v[:stages]), "charge_s": list(v[stages:-1])}
                y = render(binary, trial, q["settings"], dp, tmp) * 10 ** (unit_db / 20)
                gm, _ = gr_envelope(dry, y, meta, unit_db + float(q["settings"]["output"]))
                return float(np.mean((gm - q["gr"]) ** 2))
            r = minimize(cost, x0, method="Nelder-Mead", options={"maxfev": 40 + 30 * stages, "xatol": 0.03, "fatol": 0.002, "initial_simplex": simplex})
            v = np.exp(r.x)
            prof["presets"][n - 1] = {"attack_ms": float(v[-1]), "release_s": [float(a) for a in v[:stages]], "charge_s": [float(a) for a in v[stages:-1]]}
            print(f"preset {n}: attack {v[-1]:.2f} ms, release {np.round(v[:stages], 2)} charge {np.round(v[stages:-1], 2)} (err {np.sqrt(r.fun):.2f} dB)")

SR, DBU = 48000, 18.0
if __name__ == "__main__":
    main()
