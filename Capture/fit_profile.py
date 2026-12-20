#!/usr/bin/env python3
"""Fits a VCA-2B profile (knob laws, knee, timings, tube colour) to captures made with VCA2B Capture.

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

def knee_curve(over, knee, slope):
    over = np.asarray(over, float)
    if knee <= 0.01:
        return np.where(over > 0, slope * over, 0.0)
    h = 0.5 * knee
    return np.where(over <= -h, 0.0, np.where(over < h, slope * (over + h) ** 2 / (2 * knee), slope * over))

def one_db_point(slope, knee):
    if slope <= 1e-4:
        return 0.0
    if knee > 0.01 and slope * knee * 0.5 >= 1.0:
        return np.sqrt(2 * knee / slope) - 0.5 * knee
    return 1.0 / slope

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

def fit_static(points, ref_gain_db, slope_fixed=None, knee_fixed=None):
    lin = np.array([p["in_dbfs"] for p in points]) + DBU
    gr = ref_gain_db - (np.array([p["out_dbfs"] for p in points]) - np.array([p["in_dbfs"] for p in points]))
    lout = lin - gr
    if gr.max() < 1.0:
        return None
    # ignore quiet steps still recovering from earlier gain reduction (only the top of the curve matters)
    keep = lin > lin[np.argmax(gr > 1.0)] - 15.0 if (gr > 1.0).any() else np.ones_like(lin, bool)
    lin, gr, lout = lin[keep], gr[keep], lout[keep]
    if knee_fixed is not None and slope_fixed is None:
        def r2(v):
            return knee_curve(lout - v[0], knee_fixed, abs(v[1])) - gr
        r = least_squares(r2, [lout[np.argmax(gr > 1.0)], 3.0], bounds=([-40, 0.2], [40, 40]))
        tc, s = r.x
        return dict(threshold_dbu=float(tc + one_db_point(s, knee_fixed)), ratio=float(s + 1), knee_db=float(knee_fixed),
                    rms_error_db=float(np.sqrt(np.mean(r.fun ** 2))))
    def resid(v):
        tc, s, w = v if slope_fixed is None else (v[0], slope_fixed, v[1])
        return knee_curve(lout - tc, abs(w), abs(s)) - gr
    if slope_fixed is None:
        x0 = [lout[np.argmax(gr > 1.0)], 3.0, 4.0]
        r = least_squares(resid, x0, bounds=([-40, 0.2, 0.0], [40, 40, 20]))
        tc, s, w = r.x
    else:
        x0 = [lout[np.argmax(gr > 1.0)], 2.0]
        r = least_squares(resid, x0, bounds=([-40, 0.0], [40, 20]))
        (tc, w), s = r.x, slope_fixed
    return dict(threshold_dbu=float(tc + one_db_point(s, w)), ratio=float(s + 1), knee_db=float(w),
                rms_error_db=float(np.sqrt(np.mean(r.fun ** 2))))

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
        passes.append(dict(id=p["id"], sweep=p.get("sweep", ""), loopback=p.get("loopback", False), settings=s, y=y, lag=lag))
        print(f"pass {p['id']}: latency {lag} samples")

    # Interface correction from the loopback, unit's own gain from the compressor-off pass
    loop = next((q for q in passes if q["loopback"]), None)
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
        st = fit_static(pts, unit_db, slope_fixed=19.0 if lim_only else None)
        gr, b = gr_envelope(dry, q["y"], meta, unit_db)
        tc = time_constants(gr, b)
        q.update(points=pts, static=st, times=tc, gr=gr)
        report["passes"][q["id"]] = dict(settings=q["settings"], static=st, times=tc)
        if st:
            print(f"pass {q['id']}: T {st['threshold_dbu']:+.1f} dBu  R {st['ratio']:.2f}  knee {st['knee_db']:.1f}  "
                  f"att {tc['attack_ms']}  rel {tc['release_s']}")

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

    # The knee is only well defined at higher ratios; take it from those passes, then refit every
    # compressor pass with that knee so the threshold and ratio laws are consistent.
    knees = [q["static"]["knee_db"] for q in passes if q.get("static") and "limiter" not in q["sweep"]
             and float(q["settings"]["ratio"]) >= 5 and q["settings"].get("mode") == "manual"]
    if knees:
        prof["knee_db"] = float(np.median(knees))
        for q in passes:
            if q.get("static") and "limiter" not in q["sweep"]:
                q["static"] = fit_static(q["points"], unit_db, knee_fixed=prof["knee_db"])
                report["passes"][q["id"]]["static"] = q["static"]
    t = table("threshold", "threshold", lambda q: q["static"]["threshold_dbu"])
    if t: prof["threshold_dbu"] = [[0.0, 40.0]] + [[max(0.01, d), v] for d, v in t]
    t = table("ratio", "ratio", lambda q: q["static"]["ratio"])
    if t: prof["ratio"] = t
    t = table("attack", "attack", lambda q: q["times"]["attack_ms"])
    if t: prof["attack_ms"] = t
    t = table("release", "release", lambda q: q["times"]["release_s"])
    if t: prof["release_s"] = t
    t = table("limiter", "limiter", lambda q: q["static"]["threshold_dbu"])
    if t: prof["limiter_threshold_dbu"] = [[0.0, 40.0]] + [[max(0.01, d), v] for d, v in t]
    lims = [q for q in passes if q.get("static") and "limiter" in q["sweep"]]
    if lims:
        prof["limiter"] = {
            "knee_db": float(np.median([q["static"]["knee_db"] for q in lims])),
            "attack_ms": float(np.median([q["times"]["attack_ms"] for q in lims if q["times"]["attack_ms"]] or [0.6])),
            "release_s": float(np.median([q["times"]["release_s"] for q in lims if q["times"]["release_s"]] or [0.5])),
        }

    # Tube colour: 2nd harmonic of the gain cell against gain reduction, from every compressing step
    xs, ys = [], []
    for q in passes:
        for p in q.get("points", []):
            lout = p["out_dbfs"] + DBU - unit_db
            g = unit_db - (p["out_dbfs"] - p["in_dbfs"])
            if -12 < lout < 16 and p["h2"] > 1e-5:
                xs.append(max(0.0, g)); ys.append(2 * p["h2"] / 10 ** (lout / 20))
    if len(xs) > 10:
        k, c = np.polyfit(xs, ys, 1)
        prof["colour"] = {"cell_h2": float(max(0.0, c)), "cell_h2_per_db": float(max(0.0, k))}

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
        refine_times(args.render, prof, passes, dry, meta, unit_db)
        refine_presets(args.render, prof, passes, dry, meta, unit_db)
        report["model_check"] = model_check(args.render, prof, passes, dry, meta, unit_db)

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
            gm, _ = gr_envelope(dry, y, meta, unit_db)
            res[q["id"]] = float(np.sqrt(np.mean((gm - q["gr"]) ** 2)))
            print(f"model check pass {q['id']}: GR envelope error {res[q['id']]:.2f} dB rms")
    return res

def refine_times(binary, prof, passes, dry, meta, unit_db):
    """Adjusts each measured attack and release table point so the model's envelope matches the take."""
    from scipy.optimize import minimize_scalar
    with tempfile.TemporaryDirectory() as tmp:
        dp = os.path.join(tmp, "dry.wav"); sf.write(dp, dry, SR, subtype="FLOAT")
        for key, sweep in (("attack_ms", "attack"), ("release_s", "release")):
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
                    gm, _ = gr_envelope(dry, y, meta, unit_db)
                    return float(np.mean((gm - q["gr"]) ** 2))
                lv = np.log(val)
                r = minimize_scalar(cost, bounds=(lv - 0.7, lv + 0.7), method="bounded", options={"xatol": 0.02, "maxiter": 14})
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
            if stages == 1:
                x0 = np.log([p0["release_s"][0], p0["attack_ms"]])
            else:
                x0 = np.log([0.5, 4.0, 20.0][:stages] + [1.0, 4.0][:stages - 1] + [p0["attack_ms"]])
            def cost(v):
                v = np.exp(v)
                trial = json.loads(json.dumps(prof))
                trial["presets"][n - 1] = {"attack_ms": float(v[-1]), "release_s": list(v[:stages]), "charge_s": list(v[stages:-1])}
                y = render(binary, trial, q["settings"], dp, tmp) * 10 ** (unit_db / 20)
                gm, _ = gr_envelope(dry, y, meta, unit_db)
                return float(np.mean((gm - q["gr"]) ** 2))
            r = minimize(cost, x0, method="Nelder-Mead", options={"maxfev": 25 + 25 * stages, "xatol": 0.03, "fatol": 0.005})
            v = np.exp(r.x)
            prof["presets"][n - 1] = {"attack_ms": float(v[-1]), "release_s": [float(a) for a in v[:stages]], "charge_s": [float(a) for a in v[stages:-1]]}
            print(f"preset {n}: attack {v[-1]:.2f} ms, release {np.round(v[:stages], 2)} charge {np.round(v[stages:-1], 2)} (err {np.sqrt(r.fun):.2f} dB)")

SR, DBU = 48000, 18.0
if __name__ == "__main__":
    main()
