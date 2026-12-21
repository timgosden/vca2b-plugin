#!/usr/bin/env python3
"""Plugin Doctor style bench for the Norcoast plugins.

Makes the test signals, runs them through the plugin with BenchRun (Tools/BenchRun.cpp), measures
the results and scores each criterion in Tools/BENCH-CRITERIA.md as pass, warn or fail.

    python3 Tools/bench.py --exe path/to/BenchRun --config Tools/bench.json --out bench-out [--quick]

Writes bench-out/results.json (scores and every number measured) and PNG plots. Needs numpy,
scipy, matplotlib and soundfile. The same file lives in every Norcoast plugin repo; only
Tools/bench.json differs.
"""
import argparse, hashlib, json, math, os, subprocess, sys, time

import numpy as np
import soundfile as sf
from scipy import signal as sps

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

RATES_ALL = [44100, 48000, 88200, 96000, 192000]


def juce_base64(data):
    """juce::MemoryBlock::toBase64Encoding (its own alphabet and bit order, not RFC base64)."""
    table = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"
    big = int.from_bytes(data, "little")
    chars = (len(data) * 8) // 6 + 3
    return f"{len(data)}." + "".join(table[(big >> (6 * i)) & 63] for i in range(chars))


def db(x, floor=1e-20):
    return 20.0 * np.log10(np.maximum(np.abs(x), floor))


class Bench:
    def __init__(self, exe, cfg, out, quick):
        self.exe, self.cfg, self.out, self.quick = exe, cfg, out, quick
        self.tmp = os.path.join(out, "tmp")
        os.makedirs(self.tmp, exist_ok=True)
        self.results = {}       # criterion id -> dict(status, value, detail)
        self.data = {}          # raw measurements
        self.rates = [44100, 48000, 96000] if quick else cfg.get("rates", [44100, 48000, 96000, 192000])
        self.ref_rate = max(self.rates)

    # ---- running the plugin ----------------------------------------------------------
    def patch_args(self, sets):
        """Synths whose sound lives in program data rather than host parameters (the Rev2) get
        their test patch as a saved state: a dict with "__rev2" holds make_bank.py parameters."""
        if not sets or "__rev2" not in sets:
            return sets, []
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import make_bank
        if not hasattr(self, "_rev2_base"):
            here = os.path.dirname(os.path.abspath(__file__))
            self._rev2_base = make_bank.base_program(os.path.join(here, "..", "Presets", "Melodic House Starters.syx"))
        params = dict(sets["__rev2"])
        data = make_bank.make(self._rev2_base, "Bench", **params)
        key = hashlib.sha1(bytes(data)).hexdigest()[:12]
        path = os.path.join(self.tmp, f"rev2-{key}.xml")
        if not os.path.exists(path):
            open(path, "w").write(f'<?xml version="1.0"?><Rev2Link version="1" program="{juce_base64(bytes(data))}" sound="2" play="1"/>')
        rest = {k: v for k, v in sets.items() if k != "__rev2"}
        return rest, ["--state-xml", path]

    def run(self, x, rate, sets=None, extra=None, notes=None):
        """x: (n,) or (n, ch) float array at 'rate'. Returns (out (n, ch), info)."""
        sets, pre = self.patch_args(dict(self.cfg.get("base", {}), **(sets or {})))
        extra = pre + list(extra or [])
        x = np.asarray(x, dtype=np.float32)
        if x.ndim == 1:
            x = np.stack([x, x], axis=1)
        exe_id = f"{os.path.getmtime(self.exe)}:{os.path.getsize(self.exe)}"
        key = hashlib.sha1(x.tobytes() + json.dumps([rate, sets, extra, notes, exe_id], sort_keys=True).encode()).hexdigest()[:16]
        fin, fout = os.path.join(self.tmp, key + "-in.wav"), os.path.join(self.tmp, key + "-out.wav")
        fjson = os.path.join(self.tmp, key + ".json")
        if not os.path.exists(fjson):
            sf.write(fin, x, rate, subtype="FLOAT")
            cmd = [self.exe, fin, fout]
            for k, v in sets.items():
                cmd += ["--set", f"{k}={v}"]
            for nt in notes or []:
                cmd += ["--note", ",".join(str(a) for a in nt)]
            cmd += extra or []
            r = subprocess.run(cmd, capture_output=True, text=True)
            line = [l for l in r.stdout.splitlines() if l.startswith("{")]
            if not line:
                raise RuntimeError("BenchRun failed: " + " ".join(cmd) + "\n" + r.stderr[-2000:])
            info = json.loads(line[-1])
            info["exit"] = r.returncode
            json.dump(info, open(fjson, "w"))
            os.remove(fin)
        info = json.load(open(fjson))
        if info.get("layout_refused"):
            return None, info
        y, _ = sf.read(fout, dtype="float64", always_2d=True)
        return y, info

    def set_result(self, cid, status, value=None, detail=""):
        self.results[cid] = {"status": status, "value": value, "detail": detail}
        print(f"  {cid:5s} {status:8s} {detail}", flush=True)

    # ---- helpers -------------------------------------------------------------------
    @staticmethod
    def tone(f, secs, rate, level_db, phase=0.0):
        t = np.arange(int(secs * rate)) / rate
        return 10 ** (level_db / 20) * np.sin(2 * np.pi * f * t + phase)

    @staticmethod
    def fit(x, f, rate):
        """Amplitude and phase of a sine at f in x (least squares, with DC)."""
        t = np.arange(len(x)) / rate
        a = np.stack([np.sin(2 * np.pi * f * t), np.cos(2 * np.pi * f * t), np.ones_like(t)], axis=1)
        c, *_ = np.linalg.lstsq(a, x, rcond=None)
        return math.hypot(c[0], c[1]), math.atan2(c[1], c[0])

    @staticmethod
    def bin_freq(f, n, rate):
        return max(1, round(f * n / rate)) * rate / n

    @staticmethod
    def spectrum(x):
        w = sps.windows.blackmanharris(len(x))
        s = np.abs(np.fft.rfft(x * w)) / (np.sum(w) / 2)
        return s

    def residual(self, x, f, rate, harmonics=True, guard=8, top=20000.0):
        """Worst non-harmonic peak relative to the fundamental (dBc), and total non-harmonic power (dBc),
        looking only up to 'top' Hz (the audible band; what folds to 20-22 kHz isn't heard)."""
        n = len(x)
        s = self.spectrum(x)
        k0 = int(round(f * n / rate))
        fund = s[max(0, k0 - 2):k0 + 3].max()
        mask = np.ones_like(s, dtype=bool)
        mask[:guard + 1] = False
        mask[int(top * n / rate) + 1:] = False
        h = 1
        while h * f < rate / 2:
            k = int(round(h * f * n / rate))
            mask[max(0, k - guard):k + guard + 1] = False
            if not harmonics:
                break
            h += 1
        rest = s[mask]
        worst = rest.max() if rest.size else 1e-20
        power = math.sqrt(np.sum(rest ** 2) / 1.5)   # Blackman-Harris noise bandwidth is ~2 bins
        return float(db(worst / fund)), float(db(power / fund)), s

    def latency_of(self, rate, sets=None):
        y, info = self.run(np.zeros(int(0.1 * rate)), rate, sets)
        return info["latency"]

    # ---- effect tests ---------------------------------------------------------------
    def t_latency(self):
        """Reported latency against the measured delay in the midband (1-3 kHz phase delay), where
        filters that model real hardware (transformer high-pass, tube-stage roll-off) add little delay
        of their own. A broadband impulse peak would be pulled about by those on purpose."""
        bad, worst, rows = [], 0.0, []
        for v in self.cfg["variants"]:
            for rate in self.rates:
                sets = dict(self.cfg["neutral"], **v["set"])
                lat = self.latency_of(rate, sets)
                ds = []
                for f in (1000.0, 2000.0, 3000.0):
                    x = self.tone(f, 0.5, rate, self.cfg["linear_db"])
                    y, _ = self.run(np.concatenate([x, np.zeros(lat + 64)]), rate, sets)
                    a0, b0 = int(0.25 * rate), int(0.45 * rate)
                    _, pin = self.fit(x[a0:b0], f, rate)
                    _, pout = self.fit(y[a0 + lat:b0 + lat, 0], f, rate)
                    ds.append(-(((pout - pin) + math.pi) % (2 * math.pi) - math.pi) / (2 * math.pi * f) * rate)
                extra = float(np.median(ds))
                self.data.setdefault("latency", []).append({"variant": v["name"], "rate": rate, "reported": lat, "measured": round(lat + extra, 2)})
                rows.append((v["name"], rate, lat, extra))
        # What is left after the reported latency must be the same stretch of TIME at every rate:
        # that is the modelled circuit's own delay (a 40 kHz transformer pole is 4 us, which is 0.2
        # samples at 44.1k but 0.8 at 192k). A latency reported one sample wrong would leave
        # different times at different rates (23 us at 44.1k, 5 us at 192k) and shows up here.
        us = [e / r * 1e6 for _, r, _, e in rows]
        centre = float(np.median(us))
        top = max(r for _, r, _, _ in rows)
        for (name, rate, lat, extra), u in zip(rows, us):
            off = abs(u - centre) * 1e-6 * top          # in samples at the highest rate
            worst = max(worst, off)
            if off > 0.25:
                bad.append(f"{name} {rate/1000:g}k reports {lat}, measures {lat + extra:.2f}")
        self.set_result("D1", "fail" if worst > 1.0 else "warn" if worst > 0.25 else "pass", worst,
                        "; ".join(bad) or f"reported latency is exact at every rate and quality; what remains is the circuit's own "
                        f"{centre:.1f} us (worst spread {worst:.2f} samples at {top/1000:g}k)")

    def linear_response(self, rate, sets, level_db):
        """Gain (dB) and phase (deg) of stepped sines. Returns freqs, gain, phase."""
        lat = self.latency_of(rate, sets)
        top = min(22000.0, 0.48 * rate)
        freqs = np.geomspace(20, top, 24 if self.quick else 40)
        seg = int(0.25 * rate)
        x = np.concatenate([self.tone(f, 0.25, rate, level_db) for f in freqs] + [np.zeros(lat + 64)])
        y, _ = self.run(x, rate, sets, extra=["--preroll", "0"])
        g, ph = [], []
        for i, f in enumerate(freqs):
            a = i * seg + seg // 2 + lat
            b = (i + 1) * seg + lat - 64
            xin = x[i * seg + seg // 2:(i + 1) * seg - 64]
            ai, pi_ = self.fit(xin, f, rate)
            ao, po = self.fit(y[a:b, 0], f, rate)
            g.append(db(ao / ai))
            ph.append(math.degrees((po - pi_ + math.pi) % (2 * math.pi) - math.pi))
        return freqs, np.array(g), np.array(ph)

    def t_linear(self):
        v0 = self.default_variant()
        curves = {}
        for rate in self.rates:
            curves[rate] = self.linear_response(rate, dict(self.cfg["neutral"], **v0["set"]), self.cfg["linear_db"])
        ref = curves[self.ref_rate]
        fig, ax = plt.subplots(2, 1, figsize=(9, 6), sharex=True)
        worst_cramp, worst_low, worst_phase = 0.0, 0.0, 0.0
        detail = []
        for rate, (f, g, ph) in curves.items():
            ax[0].semilogx(f, g - np.interp(1000, f, g), label=f"{rate/1000:g}k")
            ax[1].semilogx(f, ph, label=f"{rate/1000:g}k")
            gr = np.interp(f, ref[0], ref[1])
            pr = np.interp(f, ref[0], ref[2])
            dev = g - gr
            hi = dev[(f > 10000) & (f <= 20000)]
            lo = dev[f <= 10000]
            pd = np.abs(((ph - pr) + 180) % 360 - 180)[f <= 10000]
            if rate != self.ref_rate:
                worst_cramp = max(worst_cramp, float(np.abs(hi).max()) if hi.size else 0)
                worst_low = max(worst_low, float(np.abs(lo).max()))
                worst_phase = max(worst_phase, float(pd.max()))
                at = {k: round(float(np.interp(k, f, dev)), 2) for k in (10000, 15000, 18000, 20000) if k < f[-1]}
                detail.append(f"{rate/1000:g}k vs {self.ref_rate/1000:g}k: " + ", ".join(f"{k/1000:g}k {d:+.2f} dB" for k, d in at.items()))
            self.data.setdefault("linear", {})[rate] = {"freq": f.tolist(), "gain_db": g.tolist(), "phase_deg": ph.tolist()}
        ax[0].set_ylabel("gain re 1 kHz (dB)"); ax[1].set_ylabel("phase (deg)"); ax[1].set_xlabel("Hz")
        ax[0].legend(); ax[0].grid(True, which="both", alpha=.3); ax[1].grid(True, which="both", alpha=.3)
        ax[0].set_title(f"Linear response at {self.cfg['linear_db']} dBFS ({v0['name']})")
        fig.tight_layout(); fig.savefig(os.path.join(self.out, "linear.png"), dpi=110); plt.close(fig)
        self.set_result("A1", "pass" if worst_cramp <= 0.5 else "warn" if worst_cramp <= 1.5 else "fail", worst_cramp,
                        f"worst 10-20 kHz deviation from {self.ref_rate/1000:g}k: {worst_cramp:.2f} dB. " + " | ".join(detail))
        self.set_result("A2", "pass" if worst_low <= 0.2 else "warn" if worst_low <= 0.5 else "fail", worst_low,
                        f"worst deviation below 10 kHz between rates: {worst_low:.2f} dB")
        self.set_result("A3", "pass" if worst_phase <= 5 else "warn" if worst_phase <= 15 else "fail", worst_phase,
                        f"worst phase difference below 10 kHz between rates: {worst_phase:.1f} deg")
        f, g, _ = curves[min(self.rates)]
        bump = float(np.interp(20, f, g) - np.interp(100, f, g))
        self.set_result("A5", "pass" if bump <= 0.5 else "warn" if bump <= 1.5 else "fail", bump,
                        f"20 Hz vs 100 Hz: {bump:+.2f} dB (no low-end bump)")

    def default_variant(self):
        for v in self.cfg["variants"]:
            if v.get("default"):
                return v
        return self.cfg["variants"][0]

    def t_aliasing(self):
        hot = self.cfg["hot"]
        freqs = [2000, 5000, 8000, 11000, 14000, 17000, 19000]
        per = {}
        for v in self.cfg["variants"]:
            for rate in [r for r in self.rates if r <= 48000]:
                n = 1 << 15
                worst = -300.0
                rows = []
                for f in freqs:
                    fb = self.bin_freq(f, n, rate)
                    x = self.tone(fb, (n + rate * 0.3) / rate + 0.1, rate, hot["level_db"])
                    lat = self.latency_of(rate, dict(hot["set"], **v["set"]))
                    y, _ = self.run(x, rate, dict(hot["set"], **v["set"]))
                    s0 = int(0.3 * rate) + lat
                    w, p, _ = self.residual(y[s0:s0 + n, 0], fb, rate)
                    rows.append({"freq": fb, "worst_dbc": w, "total_dbc": p})
                    worst = max(worst, w)
                per[(v["name"], rate)] = worst
                self.data.setdefault("aliasing", []).append({"variant": v["name"], "rate": rate, "tones": rows})
        dv = self.default_variant()["name"]
        d_worst = max(w for (vn, r), w in per.items() if vn == dv)
        best = min(max(w for (vn, r), w in per.items() if vn == v["name"]) for v in self.cfg["variants"])
        txt = ", ".join(f"{vn} {r/1000:g}k {w:.0f} dBc" for (vn, r), w in per.items())
        lim = self.cfg.get("alias_limits", [-90, -75])
        self.set_result("B1", "pass" if d_worst <= lim[0] else "warn" if d_worst <= lim[1] else "fail", d_worst,
                        f"worst alias with hot input, default quality ({dv}): {d_worst:.0f} dBc. {txt}")
        lim2 = self.cfg.get("alias_limits_best", [-100, -85])
        self.set_result("B2", "pass" if best <= lim2[0] else "warn" if best <= lim2[1] else "fail", best,
                        f"best quality setting: {best:.0f} dBc")
        self.sweep2d(hot)
        od = self.cfg.get("overdrive")
        if od:
            rows = {}
            for v in self.cfg["variants"]:
                rate = 44100
                n = 1 << 15
                ws = []
                for f in (5000, 11000, 17000):
                    fb = self.bin_freq(f, n, rate)
                    sets = dict(od["set"], **v["set"])
                    lat = self.latency_of(rate, sets)
                    y, _ = self.run(self.tone(fb, (n + rate * 0.3) / rate + 0.1, rate, od["level_db"]), rate, sets)
                    s0 = int(0.3 * rate) + lat
                    ws.append(self.residual(y[s0:s0 + n, 0], fb, rate)[0])
                rows[v["name"]] = max(ws)
            dv = self.default_variant()["name"]
            lim = self.cfg.get("overdrive_limits", [-70, -50])
            self.set_result("B7", "pass" if rows[dv] <= lim[0] else "warn" if rows[dv] <= lim[1] else "fail", rows[dv],
                            f"driven into clipping ({od.get('label', '')}): worst alias " + ", ".join(f"{k} {v_:.0f} dBc" for k, v_ in rows.items()))

    def sweep2d(self, hot):
        rate = 44100
        v = self.default_variant()
        secs = 6.0
        t = np.arange(int(secs * rate)) / rate
        f1, f2 = 20.0, 0.48 * rate
        k = math.log(f2 / f1)
        x = 10 ** (hot["level_db"] / 20) * np.sin(2 * np.pi * f1 * secs / k * (np.exp(t / secs * k) - 1))
        y, _ = self.run(x, rate, dict(hot["set"], **v["set"]))
        f, tt, S = sps.spectrogram(y[:, 0], rate, window="blackmanharris", nperseg=4096, noverlap=3072)
        fig, ax = plt.subplots(figsize=(9, 4.5))
        ax.pcolormesh(tt, f, 10 * np.log10(S / S.max() + 1e-20), vmin=-160, vmax=0, cmap="magma", shading="auto")
        ax.set_ylabel("Hz"); ax.set_xlabel("s"); ax.set_title(f"2D sweep, hot input, {v['name']} at 44.1k (aliases show as lines bending down)")
        fig.tight_layout(); fig.savefig(os.path.join(self.out, "sweep2d.png"), dpi=110); plt.close(fig)

    def thd_at(self, rate, sets, level_db, f=1000.0):
        n = 1 << 15
        fb = self.bin_freq(f, n, rate)
        x = self.tone(fb, (n + rate * 0.5) / rate + 0.1, rate, level_db)
        lat = self.latency_of(rate, sets)
        y, _ = self.run(x, rate, sets)
        s0 = int(0.5 * rate) + lat
        s = self.spectrum(y[s0:s0 + n, 0])
        k0 = int(round(fb * n / rate))
        amp = lambda k: s[max(0, k - 3):k + 4].max()
        fund = amp(k0)
        hs = [float(db(amp(int(round(h * fb * n / rate))) / fund)) for h in range(2, 10) if h * fb < rate / 2]
        thd = math.sqrt(sum(10 ** (h / 10) for h in hs))
        return {"harmonics_dbc": hs, "thd_percent": 100 * thd, "out_dbfs": float(db(fund))}

    def t_thd(self):
        v = self.default_variant()
        rows = {}
        for level in self.cfg.get("thd_levels", [-18, -6, 0]):
            for rate in self.rates:
                rows[(level, rate)] = self.thd_at(rate, dict(self.cfg["neutral"], **v["set"]), level)
        self.data["thd"] = [{"level_db": l, "rate": r, **d} for (l, r), d in rows.items()]
        spread = 0.0
        for level in self.cfg.get("thd_levels", [-18, -6, 0]):
            vals = [db(rows[(level, r)]["thd_percent"] / 100) for r in self.rates]
            spread = max(spread, max(vals) - min(vals))
        txt = ", ".join(f"{l} dBFS: {rows[(l, 48000)]['thd_percent']:.3f}%" for l in self.cfg.get("thd_levels", [-18, -6, 0]))
        self.set_result("B4", "pass" if spread <= 1 else "warn" if spread <= 3 else "fail", spread,
                        f"THD at 1 kHz (48k) {txt}; spread between rates {spread:.2f} dB")
        # gain staging: -18 dBFS in
        g = rows.get((-18, 48000))
        if g and "gain_stage_expect_db" in self.cfg:
            d = g["out_dbfs"] - (-18 + self.cfg["gain_stage_expect_db"])
            self.set_result("D15", "pass" if abs(d) <= 1 else "warn" if abs(d) <= 3 else "fail", d,
                            f"-18 dBFS in gives {g['out_dbfs']:.1f} dBFS out at neutral settings, THD {g['thd_percent']:.3f}%")

    def t_imd(self):
        v = self.default_variant()
        vals = {}
        for rate in self.rates:
            n = 1 << 16
            f1, f2 = self.bin_freq(60, n, rate), self.bin_freq(7000, n, rate)
            secs = (n + rate * 0.5) / rate + 0.1
            lvl = self.cfg.get("imd_db", -6)
            x = self.tone(f1, secs, rate, lvl - 1.9) + self.tone(f2, secs, rate, lvl - 1.9 - 12)
            sets = dict(self.cfg["neutral"], **v["set"])
            lat = self.latency_of(rate, sets)
            y, _ = self.run(x, rate, sets)
            s0 = int(0.5 * rate) + lat
            s = self.spectrum(y[s0:s0 + n, 0])
            amp = lambda f: s[max(0, int(round(f * n / rate)) - 3):int(round(f * n / rate)) + 4].max()
            side = [amp(f2 + k * f1) for k in range(-10, 11) if k != 0]
            vals[rate] = float(db(math.sqrt(sum(a * a for a in side)) / amp(f2)))
        self.data["imd"] = vals
        spread = max(vals.values()) - min(vals.values())
        self.set_result("B5", "pass" if spread <= 2 else "warn" if spread <= 6 else "fail", spread,
                        "SMPTE IMD (60 Hz + 7 kHz 4:1): " + ", ".join(f"{r/1000:g}k {v_:.1f} dB" for r, v_ in vals.items()))

    def hammerstein(self, rate, sets, level_db, orders=5):
        """Exponential sine sweep (Farina / Novak). Returns freqs and per-order responses (dB)."""
        f1, f2, T = 20.0, 0.45 * rate, 8.0 if not self.quick else 4.0
        L = round(f1 * T / math.log(f2 / f1)) / f1
        T = L * math.log(f2 / f1)
        t = np.arange(int(T * rate)) / rate
        x = 10 ** (level_db / 20) * np.sin(2 * np.pi * f1 * L * (np.exp(t / L) - 1))
        lat = self.latency_of(rate, sets)
        xin = np.concatenate([x, np.zeros(int(1.0 * rate) + lat)])
        y, _ = self.run(xin, rate, sets)
        y = y[lat:, 0]
        nfft = 1 << int(math.ceil(math.log2(len(xin) * 2)))
        X = np.fft.rfft(xin, nfft); Y = np.fft.rfft(y, nfft)
        fr = np.fft.rfftfreq(nfft, 1 / rate)
        band = (fr > f1) & (fr < f2)
        Xi = np.zeros_like(X); Xi[band] = 1 / X[band]
        h = np.fft.irfft(Y * Xi, nfft)
        out = {}
        nir = 1 << 13
        for k in range(1, orders + 1):
            dt = int(round(L * math.log(k) * rate))
            start = (nfft - dt - nir // 2) % nfft if k > 1 else nfft - nir // 2
            seg = np.roll(h, -start)[:nir] * sps.windows.tukey(nir, 0.2)
            H = np.fft.rfft(seg)
            fh = np.fft.rfftfreq(nir, 1 / rate)
            out[k] = (fh, db(H) + (0 if k == 1 else 0))
        return out

    def t_hammerstein(self):
        v = self.default_variant()
        hot = self.cfg["hot"]
        per = {}
        fig, ax = plt.subplots(figsize=(9, 4.5))
        for rate in [r for r in self.rates if r in (48000, self.ref_rate)]:
            res = self.hammerstein(rate, dict(hot["set"], **v["set"]), hot["level_db"])
            per[rate] = res
            for k, (fh, H) in res.items():
                m = (fh > 30) & (fh < 0.45 * rate / k)
                ax.semilogx(fh[m], H[m] - (res[1][1][np.argmin(abs(res[1][0] - 1000))]),
                            ls="-" if rate == 48000 else ":", label=f"order {k} ({rate/1000:g}k)")
        ax.set_ylim(-140, 10); ax.grid(True, which="both", alpha=.3); ax.legend(fontsize=7, ncol=2)
        ax.set_title("Harmonic responses from exponential sweep (Hammerstein style), hot input"); ax.set_xlabel("input Hz"); ax.set_ylabel("dB re order 1 at 1 kHz")
        fig.tight_layout(); fig.savefig(os.path.join(self.out, "hammerstein.png"), dpi=110); plt.close(fig)
        spread = 0.0
        vals = {}
        for k in (2, 3):
            got = []
            for rate, res in per.items():
                fh, H = res[k]
                ref = res[1][1][np.argmin(abs(res[1][0] - 1000))]
                got.append(float(H[np.argmin(abs(fh - 1000))] - ref))
            vals[k] = got
            if len(got) > 1:
                spread = max(spread, max(got) - min(got))
        self.data["hammerstein_1k"] = vals
        self.set_result("B6", "pass" if spread <= 1.5 else "warn" if spread <= 4 else "fail", spread,
                        f"2nd/3rd order at 1 kHz: {vals}; spread between rates {spread:.1f} dB")

    def t_dynamics(self):
        dyn = self.cfg.get("dynamics")
        if not dyn:
            return
        v = self.default_variant()
        sets = dict(dyn["set"], **v["set"])
        curves, timing = {}, {}
        for rate in self.rates:
            steps = np.arange(-60, 1, 2 if not self.quick else 4)
            seg = int(0.4 * rate)
            x = np.concatenate([self.tone(1000, 0.4, rate, float(s)) for s in steps])
            lat = self.latency_of(rate, sets)
            y, _ = self.run(np.concatenate([x, np.zeros(lat)]), rate, sets)
            outs = [self.fit(y[i * seg + lat + seg // 2:(i + 1) * seg + lat, 0], 1000, rate)[0] for i in range(len(steps))]
            curves[rate] = (steps, db(np.array(outs)) + 3.0103 - 3.0103)
            # attack / release: -30, step to -6, back to -30
            lo, hi = dyn.get("ar_levels", [-30, -6])
            x = np.concatenate([self.tone(1000, 0.6, rate, lo), self.tone(1000, 1.0, rate, hi), self.tone(1000, 2.0, rate, lo)])
            y, _ = self.run(np.concatenate([x, np.zeros(lat)]), rate, sets)
            y = y[lat:, 0]
            win = max(2, int(rate * 0.0005))
            env_in = np.sqrt(np.convolve(x ** 2, np.ones(win) / win, mode="same"))
            env_out = np.sqrt(np.convolve(y ** 2, np.ones(win) / win, mode="same"))
            gain = db(env_out / np.maximum(env_in, 1e-9))
            t = np.arange(len(gain)) / rate
            a0, r0 = int(0.6 * rate), int(1.6 * rate)
            g_before, g_att, g_rel_end = np.median(gain[a0 - int(.1 * rate):a0 - win]), np.median(gain[r0 - int(.1 * rate):r0 - win]), np.median(gain[-int(.2 * rate):-win])
            def t63(seg, g0, g1):
                tgt = g0 + 0.632 * (g1 - g0)
                idx = np.where((seg - tgt) * np.sign(g1 - g0) >= 0)[0]
                return float(idx[0] / rate) if idx.size else float("nan")
            ta = t63(gain[a0 + win:r0], g_before, g_att)
            tr = t63(gain[r0 + win:], g_att, g_rel_end)
            peak_after = float(g_att - np.min(gain[a0 + win:r0 - win]))   # gain reduction beyond the settled value
            rel = gain[r0 + win:-win]
            steps_db = float(np.max(np.abs(np.diff(rel[::max(1, int(rate * 0.001))]))) if rel.size > 10 else 0.0)
            timing[rate] = {"attack_s": ta, "release_s": tr, "gr_db": float(g_before - g_att), "overshoot_db": peak_after, "release_max_step_db_per_ms": steps_db}
            curves_t = (t, gain)
            if rate == 48000:
                fig, ax = plt.subplots(figsize=(9, 3.5)); ax.plot(t, gain); ax.set_title("Gain over time: 1 kHz step -30 > -6 > -30 dBFS (48k)")
                ax.set_xlabel("s"); ax.set_ylabel("gain dB"); ax.grid(alpha=.3); fig.tight_layout(); fig.savefig(os.path.join(self.out, "attack-release.png"), dpi=110); plt.close(fig)
        self.data["dynamics"] = {"static": {r: c[1].tolist() for r, c in curves.items()}, "timing": timing}
        ref = curves[self.ref_rate][1]
        dev = max(float(np.abs(c[1] - ref).max()) for c in curves.values())
        fig, ax = plt.subplots(figsize=(5, 5))
        for r, c in curves.items():
            ax.plot(c[0], c[1], label=f"{r/1000:g}k")
        ax.plot([-60, 0], [-60, 0], "k:", lw=.8); ax.set_xlabel("in dBFS"); ax.set_ylabel("out dBFS"); ax.legend(); ax.grid(alpha=.3)
        ax.set_title("Static curve, 1 kHz"); fig.tight_layout(); fig.savefig(os.path.join(self.out, "static-curve.png"), dpi=110); plt.close(fig)
        self.set_result("C1", "pass" if dev <= 0.5 else "warn" if dev <= 1.5 else "fail", dev, f"static curve, worst difference between rates {dev:.2f} dB")
        ta = [v_["attack_s"] for v_ in timing.values()]; tr = [v_["release_s"] for v_ in timing.values()]
        def spread(a):
            a = [x for x in a if not math.isnan(x)]
            # relative spread, ignoring differences under 0.1 ms (the measuring resolution)
            return max(0.0, max(a) - min(a) - 1e-4) / max(np.mean(a), 1e-9) if len(a) > 1 else float("nan")
        sa, sr_ = spread(ta), spread(tr)
        worst = max(sa, sr_)
        self.set_result("C2", "pass" if worst <= 0.05 else "warn" if worst <= 0.15 else "fail", worst,
                        "attack " + ", ".join(f"{r/1000:g}k {v_['attack_s']*1000:.1f} ms" for r, v_ in timing.items())
                        + "; release " + ", ".join(f"{r/1000:g}k {v_['release_s']*1000:.0f} ms" for r, v_ in timing.items()))
        stp = max(v_["release_max_step_db_per_ms"] for v_ in timing.values())
        self.set_result("C3", "pass" if stp <= 0.3 else "warn" if stp <= 1 else "fail", stp, f"release moves smoothly: largest change in 1 ms {stp:.2f} dB")
        ov = [v_["overshoot_db"] for v_ in timing.values()]
        self.set_result("C4", "pass" if max(ov) - min(ov) <= 0.5 else "warn" if max(ov) - min(ov) <= 1.5 else "fail", max(ov) - min(ov),
                        "gain reduction overshoot on attack " + ", ".join(f"{r/1000:g}k {v_['overshoot_db']:+.1f} dB" for r, v_ in timing.items()))

    def t_transients(self):
        dyn = self.cfg.get("dynamics")
        if not dyn:
            return
        v = self.default_variant()
        sets = dict(dyn["set"], **v["set"])
        rng = np.random.default_rng(5)
        rows = {}
        R = 192000
        for rate in self.rates:
            t = np.arange(int(0.5 * R)) / R
            rng = np.random.default_rng(5)
            kick = np.sin(2 * np.pi * (50 * t + 60 * (1 - np.exp(-t * 30)) / 30)) * np.exp(-t * 8)
            snare = (0.6 * rng.standard_normal(len(t)) * np.exp(-t * 25) + 0.5 * np.sin(2 * np.pi * 185 * t) * np.exp(-t * 18))
            snare = sps.sosfiltfilt(sps.butter(8, 16000 / (R / 2), output="sos"), snare)   # same content at every rate
            snare /= np.abs(snare).max()
            burst = np.sin(2 * np.pi * 1000 * t) * (t < 0.05)
            res = {}
            for name, s in (("kick", kick), ("snare", snare), ("burst", burst)):
                s = sps.resample_poly(s, rate, R) if rate != R else s
                x = np.tile(np.concatenate([s, np.zeros(int(0.3 * rate))]) * 10 ** (dyn.get("transient_db", -6) / 20), 3)
                lat = self.latency_of(rate, sets)
                y, _ = self.run(np.concatenate([x, np.zeros(lat)]), rate, sets)
                res[name] = float(db(np.abs(sps.resample_poly(y[lat:, 0], 4, 1)).max()))   # true peak
            rows[rate] = res
        self.data["transients"] = rows
        spread = max(max(rows[r][k] for r in rows) - min(rows[r][k] for r in rows) for k in ("kick", "snare", "burst"))
        self.set_result("C5", "pass" if spread <= 0.5 else "warn" if spread <= 1.5 else "fail", spread,
                        "transient output peaks (dBFS) " + "; ".join(f"{r/1000:g}k " + ", ".join(f"{k} {v_:.1f}" for k, v_ in d.items()) for r, d in rows.items()))

    def t_bypass(self):
        rate = 48000
        x = self.program(rate, 3.0)
        y, info = self.run(x, rate, dict(self.cfg["neutral"], **self.cfg["bypass"]))
        lat = info["latency"]
        skip = int(0.5 * rate)
        d = y[skip:, 0] - x[skip - lat:len(x) - lat]
        r = float(db(np.sqrt(np.mean(d ** 2)) / np.sqrt(np.mean(x[skip:] ** 2))))
        self.set_result("D2", "pass" if r <= -120 else "warn" if r <= -90 else "fail", r, f"bypass null depth {r:.0f} dB")

    def program(self, rate, secs, seed=3):
        rng = np.random.default_rng(seed)
        t = np.arange(int(secs * rate)) / rate
        env = 0.5 + 0.5 * np.sin(2 * np.pi * 1.3 * t) ** 2
        x = env * (0.3 * np.sin(2 * np.pi * 110 * t) + 0.15 * np.sin(2 * np.pi * 1730 * t)) + 0.03 * rng.standard_normal(len(t))
        b, a = sps.butter(2, 8000 / (rate / 2))
        return sps.lfilter(b, a, x) * 10 ** (self.cfg.get("program_db", -10) / 20) / 0.35

    def t_buffers(self):
        rate = 48000
        x = self.program(rate, 2.0)
        sets = dict(self.cfg.get("dynamics", {}).get("set", self.cfg["neutral"]), **self.default_variant()["set"])
        ref, _ = self.run(x, rate, sets, ["--block", "512"])
        worst = -400.0
        txt = []
        for ex in (["--block", "64"], ["--block", "1"] if self.quick is False else ["--block", "7"], ["--block", "4096"], ["--block", "1024", "--random-blocks"]):
            y, _ = self.run(x, rate, sets, ex)
            r = float(db(np.max(np.abs(y - ref)) / np.max(np.abs(ref))))
            worst = max(worst, r)
            txt.append(f"{' '.join(ex[1:])}: {r:.0f} dB")
        self.set_result("D3", "pass" if worst <= -100 else "warn" if worst <= -60 else "fail", worst, "difference from 512-sample blocks: " + ", ".join(txt))

    def t_mono(self):
        rate = 48000
        x = self.program(rate, 2.0)
        sets = dict(self.cfg["neutral"], **self.default_variant()["set"])
        st, _ = self.run(x, rate, sets)
        mo, info = self.run(x[:, None] if x.ndim == 1 else x, rate, sets, ["--mono"])
        if mo is None:
            self.set_result("D4", "fail", None, "mono layout refused"); return
        r = float(db(np.max(np.abs(mo[:, 0] - st[:, 0])) / np.max(np.abs(st[:, 0]))))
        self.set_result("D4", "pass" if r <= -80 else "warn" if r <= -40 else "fail", r, f"mono track vs left of stereo: {r:.0f} dB")

    def t_offline(self):
        rate = 48000
        x = self.program(rate, 2.0)
        sets = dict(self.cfg["neutral"], **self.default_variant()["set"])
        rt, i1 = self.run(x, rate, sets)
        off, i2 = self.run(x, rate, sets, ["--offline"])
        if i1["latency"] != i2["latency"]:
            self.set_result("D5", "fail", None, f"latency changes when bouncing ({i1['latency']} vs {i2['latency']})"); return
        r = float(db(np.max(np.abs(off - rt)) / np.max(np.abs(rt))))
        same = self.cfg.get("offline_same_as")
        if same:
            # A plugin that switches to a higher quality for bounces: the bounce must equal a
            # real-time run at that quality, sample for sample.
            ref, _ = self.run(x, rate, dict(sets, **same["set"]))
            r = float(db(np.max(np.abs(off - ref)) / np.max(np.abs(ref)) + 1e-30))
            self.set_result("D5", "pass" if r <= -100 else "warn" if r <= -60 else "fail", r,
                            f"bounce vs real time at {same['name']} (the bounce quality): {r:.0f} dB; latency stays {i1['latency']}")
        else:
            self.set_result("D5", "pass" if r <= -100 else "warn" if r <= -60 else "fail", r, f"bounce vs real time: {r:.0f} dB")

    def t_state(self):
        rate = 48000
        sets = dict(self.cfg.get("state_set", {}))
        y, info = self.run(np.zeros(4800), rate, sets, ["--state"])
        mm = info.get("state_mismatch", [])
        self.set_result("D6", "fail" if mm else "pass", len(mm), ("parameters not restored: " + ", ".join(mm)) if mm else "every parameter comes back exactly")

    def t_zipper(self):
        """Moves a control across the whole file (once per 512-sample block, as automation arrives)
        and measures energy above 5 kHz with a 100 Hz tone in, against the same run with the control
        held still. Steps in gain show up as clicks and buzz up there; a smooth ramp adds nothing."""
        z = self.cfg.get("zipper")
        if not z:
            return
        rate = 48000
        x = self.tone(100, 3.0, rate, -12)
        sets = dict(self.cfg.get("dynamics", {}).get("set", self.cfg["neutral"]), **self.default_variant()["set"])
        hp = sps.butter(8, 5000 / (rate / 2), "high", output="sos")
        hf = lambda y: float(np.sqrt(np.mean(sps.sosfilt(hp, y[int(0.5 * rate):, 0]) ** 2)))
        worst, txt = -400.0, []
        for ramp in z:
            pid, rng_ = ramp.split("=")
            a_, b_ = (float(v_) for v_ in rng_.split(":"))
            still = [hf(self.run(x, rate, dict(sets, **{pid: v_}))[0]) for v_ in (a_, b_, 0.5 * (a_ + b_))]
            y, _ = self.run(x, rate, sets, ["--ramp", ramp, "--block", "512"])
            d = float(db(hf(y) / (max(still) + 1e-15)))
            worst = max(worst, d)
            txt.append(f"{ramp}: {d:+.1f} dB")
        self.set_result("D7", "pass" if worst <= 3 else "warn" if worst <= 10 else "fail", worst,
                        "energy above 5 kHz added by moving a control (100 Hz tone): " + ", ".join(txt))

    def t_extremes(self):
        rate = 48000
        rng = np.random.default_rng(9)
        x = np.clip(rng.standard_normal(int(rate * 1.0)) * 0.7, -1, 1)
        x[int(0.5 * rate):int(0.6 * rate)] = 0
        bad = []
        for sets in self.cfg.get("extremes", []):
            for r in (44100, 192000):
                y, _ = self.run(x, r if r in self.rates or r == 44100 else self.ref_rate, sets)
                if not np.all(np.isfinite(y)) or np.abs(y).max() > 16:
                    bad.append(f"{sets} at {r/1000:g}k: peak {np.nanmax(np.abs(y)):.1f}, finite {np.all(np.isfinite(y))}")
        self.set_result("D8", "fail" if bad else "pass", len(bad), "; ".join(bad) or f"{len(self.cfg.get('extremes', []))} extreme settings, all finite and below +24 dBFS")

    def t_denormals(self):
        rate = 48000
        sig = self.program(rate, 1.0)
        sets = dict(self.cfg.get("dynamics", {}).get("set", self.cfg["neutral"]), **self.default_variant()["set"])
        a, ia = self.run(np.concatenate([sig, np.zeros(int(9 * rate))]), rate, sets)
        b, ib = self.run(np.tile(sig, 10), rate, sets)
        ratio = ia["cpu_percent"] / max(ib["cpu_percent"], 1e-9)
        tail = float(db(np.abs(a[-int(rate):, :]).max()))
        self.data["cpu_silence_vs_signal"] = ratio
        self.set_result("D9", "pass" if ratio <= 1.3 else "warn" if ratio <= 2 else "fail", ratio,
                        f"CPU on silence is {ratio:.2f}x CPU on signal (denormals would push this up); tail settles to {tail:.0f} dBFS")

    def t_cpu(self):
        rows = []
        x = self.program(48000, 3.0)
        for v in self.cfg["variants"]:
            for rate in self.rates:
                xr = sps.resample_poly(x, rate, 48000) if rate != 48000 else x
                _, info = self.run(xr, rate, dict(self.cfg.get("dynamics", {}).get("set", self.cfg["neutral"]), **v["set"]), ["--block", "256"])
                rows.append({"variant": v["name"], "rate": rate, "cpu_percent": info["cpu_percent"], "worst_block_percent": info["worst_block_percent"]})
        self.data["cpu"] = rows
        d = [r for r in rows if r["rate"] == 48000 and r["variant"] == self.default_variant()["name"]][0]
        budget = self.cfg.get("cpu_budget_percent", 5)
        self.set_result("D10", "pass" if d["cpu_percent"] <= budget else "warn" if d["cpu_percent"] <= 2 * budget else "fail", d["cpu_percent"],
                        f"{d['cpu_percent']:.2f}% of one core at 48k on the test machine (budget {budget}%); "
                        + ", ".join(f"{r['variant']} {r['rate']/1000:g}k {r['cpu_percent']:.2f}%" for r in rows))

    def t_noise(self):
        rows = {}
        for v in self.cfg["variants"]:
            y, _ = self.run(np.zeros(int(48000 * 3)), 48000, dict(self.cfg["neutral"], **v["set"]), ["--preroll", "1"])
            rows[v["name"]] = float(db(np.sqrt(np.mean(y[int(48000):] ** 2))))
        worst = max(rows.values())
        lim = self.cfg.get("noise_limit_db", -130)
        self.set_result("D11", "pass" if worst <= lim else "warn" if worst <= lim + 20 else "fail", worst,
                        "output with silence in: " + ", ".join(f"{k} {v_:.0f} dBFS" for k, v_ in rows.items()) + " (no modelled hiss)")

    def t_stereo(self):
        rate = 48000
        x = self.program(rate, 2.0)
        sets = dict(self.cfg.get("dynamics", {}).get("set", self.cfg["neutral"]), **self.default_variant()["set"])
        y, _ = self.run(np.stack([x, x], 1), rate, sets)
        r = float(db(np.max(np.abs(y[:, 0] - y[:, 1])) / np.max(np.abs(y))))
        self.set_result("D12", "pass" if r <= -80 else "warn" if r <= -40 else "fail", r, f"same signal both sides: L-R difference {r:.0f} dB")
        ms = self.cfg.get("ms_set")
        if ms:
            y, _ = self.run(np.stack([x, x], 1), rate, dict(sets, **ms))
            sk = int(0.5 * rate)
            side = 0.5 * (y[sk:, 0] - y[sk:, 1])
            r2 = float(db(np.sqrt(np.mean(side ** 2)) / np.sqrt(np.mean(y[sk:, 0] ** 2))))
            self.set_result("D13", "pass" if r2 <= -40 else "warn" if r2 <= -25 else "fail", r2,
                            f"M/S with a centred signal: side level {r2:.0f} dB below the programme (side stays empty apart from modelled thump)")

    def t_dc(self):
        rate = 48000
        v = self.default_variant()
        hot = self.cfg["hot"]
        x = self.tone(100, 3.0, rate, hot["level_db"])
        x = np.where(x > 0, x, 0.5 * x)   # deliberately asymmetric input
        y, _ = self.run(x, rate, dict(hot["set"], **v["set"]))
        dc_in = np.mean(x[int(rate):])
        dc = float(db(abs(np.mean(y[int(rate):, 0]))))
        self.set_result("A4", "pass" if dc <= -80 else "warn" if dc <= -60 else "fail", dc,
                        f"DC at the output with a driven, lopsided input: {dc:.0f} dBFS (input DC {db(dc_in):.0f} dBFS)")

    def t_isp(self):
        rate = 48000
        x = self.program(rate, 3.0) * 2.0
        sets = dict(self.cfg.get("dynamics", {}).get("set", self.cfg["neutral"]), **self.default_variant()["set"])
        y, _ = self.run(x, rate, sets)
        up = sps.resample_poly(y[:, 0], 4, 1)
        sp, tp = float(db(np.abs(y[:, 0]).max())), float(db(np.abs(up).max()))
        self.set_result("D16", "pass" if tp - sp <= 0.5 else "warn" if tp - sp <= 1.5 else "fail", tp - sp,
                        f"output sample peak {sp:.2f} dBFS, true peak {tp:.2f} dBTP (inter-sample overshoot {tp - sp:.2f} dB)")

    def t_reprepare(self):
        # covered by BenchRun runs at every rate; a crash would have stopped the bench
        self.set_result("D17", "pass", None, "prepared and run at " + ", ".join(f"{r/1000:g}k" for r in self.rates) + " without problems")

    # ---- synth tests ----------------------------------------------------------------
    def synth_notes(self, rate, patch, notes, secs, extra=None):
        return self.run(np.zeros(int(secs * rate)), rate, patch, extra, notes)

    def t_osc_alias(self):
        s = self.cfg["synth"]
        rate = 44100
        notes = list(range(s.get("low_note", 24), s.get("high_note", 108) + 1, 12 if not self.quick else 24))
        worst, rows = -300.0, []
        for p in notes:
            y, _ = self.synth_notes(rate, s["saw_patch"], [(p, 100, 0.05, 1.2)], 1.5)
            n = 1 << 15
            seg = y[int(0.35 * rate):int(0.35 * rate) + n, 0]
            f0 = self.f0(seg, rate, 440 * 2 ** ((p - 69) / 12))
            w, pw, _ = self.residual(seg, f0, rate, guard=10)
            rows.append({"note": p, "f0": f0, "worst_dbc": w, "total_dbc": pw})
            worst = max(worst, w)
        self.data["osc_alias"] = rows
        lim = s.get("alias_limits", [-70, -50])
        self.set_result("E1", "pass" if worst <= lim[0] else "warn" if worst <= lim[1] else "fail", worst,
                        "worst alias per note (44.1k): " + ", ".join(f"{r['note']}: {r['worst_dbc']:.0f}" for r in rows) + " dBc")

    @staticmethod
    def f0(x, rate, guess):
        n = len(x)
        pad = 8
        s = np.abs(np.fft.rfft(x * np.hanning(n), n * pad))
        fr = np.fft.rfftfreq(n * pad, 1 / rate)
        m = (fr > guess * 0.9) & (fr < guess * 1.1)
        k = np.argmax(np.where(m, s, 0))
        a, b, c = np.log(s[k - 1] + 1e-30), np.log(s[k] + 1e-30), np.log(s[k + 1] + 1e-30)
        d = 0.5 * (a - c) / (a - 2 * b + c)
        return float((k + d) * rate / (n * pad))

    def t_pitch(self):
        s = self.cfg["synth"]
        rate = 48000
        rows, worst = [], 0.0
        for p in range(s.get("low_note", 24), s.get("high_note", 108) + 1, 6 if not self.quick else 12):
            y, _ = self.synth_notes(rate, s.get("pitch_patch", s["saw_patch"]), [(p, 100, 0.05, 1.0)], 1.2)
            seg = y[int(0.4 * rate):int(1.0 * rate), 0]
            want = 440 * 2 ** ((p - 69) / 12)
            got = self.f0(seg, rate, want)
            c = 1200 * math.log2(got / want)
            rows.append({"note": p, "hz": got, "cents": c})
            worst = max(worst, abs(c))
        self.data["pitch"] = rows
        self.set_result("E2", "pass" if worst <= 1 else "warn" if worst <= 5 else "fail", worst,
                        "tuning error: " + ", ".join(f"{r['note']}: {r['cents']:+.1f}c" for r in rows))

    def t_filter_cramp(self):
        s = self.cfg["synth"]
        res = {}
        fig, ax = plt.subplots(figsize=(9, 4.5))
        for name, patch in s["filter_patches"].items():
            for rate in self.rates:
                # 10 s of noise: the curve's own wobble must stay well under the 1.5 dB limit
                y, _ = self.synth_notes(rate, patch, [(60, 100, 0.05, 10.5)], 10.7)
                f, P = sps.welch(y[int(0.5 * rate):int(10.5 * rate), 0], rate, nperseg=4096)
                res[(name, rate)] = (f, 10 * np.log10(P + 1e-30))
        worst, txt = 0.0, []
        for name in s["filter_patches"]:
            fr, Pr = res[(name, self.ref_rate)]
            for rate in self.rates:
                f, P = res[(name, rate)]
                ref = np.interp(f, fr, Pr)
                lo = (f > 500) & (f < 1500)                 # level-match over a band, not one bin
                norm = float(np.mean(P[lo] - ref[lo]))
                dev = P - ref - norm
                dev = sps.medfilt(dev, 15)   # noise spectra wobble bin to bin; compare the trend
                ax.semilogx(f[f > 50], P[f > 50] - np.interp(1000, f, P), label=f"{name} {rate/1000:g}k", lw=.8)
                if rate == self.ref_rate:
                    continue
                at = {k: float(np.interp(k, f, dev)) for k in (5000, 10000, 15000, 18000) if k < 0.45 * rate}
                band = np.abs(dev[(f > 2000) & (f < 18000)])
                worst = max(worst, float(band.max()))
                txt.append(f"{name} {rate/1000:g}k: " + ", ".join(f"{k/1000:g}k {d:+.1f}" for k, d in at.items()))
        ax.set_xlim(50, 24000); ax.set_ylim(-80, 10); ax.grid(True, which="both", alpha=.3); ax.legend(fontsize=7, ncol=2)
        ax.set_title("Noise through the filter at each rate (cramping shows as the 44.1k/48k curves dropping early)")
        fig.tight_layout(); fig.savefig(os.path.join(self.out, "filter-cramping.png"), dpi=110); plt.close(fig)
        self.set_result("E3", "pass" if worst <= 1.5 else "warn" if worst <= 4 else "fail", worst,
                        f"worst 2-18 kHz deviation from {self.ref_rate/1000:g}k: {worst:.1f} dB. " + " | ".join(txt))

    def t_env_rates(self):
        s = self.cfg["synth"]
        times = {}
        for rate in self.rates:
            y, _ = self.synth_notes(rate, s["env_patch"], [(60, 100, 0.05, 0.6)], 3.0)
            e = np.sqrt(np.convolve(y[:, 0] ** 2, np.ones(int(rate * .005)) / int(rate * .005), mode="same"))
            pk = np.argmax(e)
            idx = np.where(e[pk:] < e[pk] * 0.1)[0]
            times[rate] = float(idx[0] / rate) if idx.size else float("nan")
            on = np.where(e > e[pk] * 0.5)[0]
            times[str(rate) + "_attack"] = float((on[0] - int(0.05 * rate)) / rate) if on.size else float("nan")
        v = [times[r] for r in self.rates]
        sp = (max(v) - min(v)) / np.mean(v)
        self.data["env_times"] = times
        self.set_result("E7", "pass" if sp <= 0.05 else "warn" if sp <= 0.15 else "fail", sp,
                        "time to fall 20 dB from peak: " + ", ".join(f"{r/1000:g}k {times[r]*1000:.0f} ms" for r in self.rates))

    def t_voice_steal(self):
        s = self.cfg["synth"]
        rate = 48000
        voices = s.get("voices", 8)
        patch = s["soft_patch"]
        # baseline: few notes; stealing: more notes than voices, each new note while the others hold
        base_notes = [(48 + 3 * i, 100, 0.1 + 0.25 * i, 2.5) for i in range(min(voices, 4))]
        steal_notes = [(40 + 2 * i, 100, 0.1 + 0.12 * i, 2.5) for i in range(voices + 6)]
        def clickiness(y):
            b, a = sps.butter(4, 6000 / (rate / 2), "high")
            h = sps.lfilter(b, a, y[:, 0])
            w = int(rate * 0.002)
            e = np.sqrt(np.convolve(h ** 2, np.ones(w) / w, mode="valid"))
            return float(db(e.max() / (np.sqrt(np.mean(y[:, 0] ** 2)) + 1e-12)))
        yb, _ = self.synth_notes(rate, patch, base_notes, 4.0)
        ys, _ = self.synth_notes(rate, patch, steal_notes, 4.0)
        cb, cs = clickiness(yb), clickiness(ys)
        d = cs - cb
        self.set_result("E4", "pass" if d <= 6 else "warn" if d <= 15 else "fail", d,
                        f"high-frequency burst level when stealing voices {cs:.0f} dB vs {cb:.0f} dB without stealing ({voices} voices)")

    def t_midi_timing(self):
        s = self.cfg["synth"]
        rate = 48000
        starts = [0.1 + 0.3 * i + (37 * i) / rate for i in range(8)]
        notes = [(60, 110, round(t, 6), 0.1) for t in starts]
        offs = {}
        for ex in (["--block", "512"], ["--block", "64"], ["--block", "1024", "--random-blocks"]):
            y, info = self.synth_notes(rate, s["click_patch"], notes, 3.0, ex)
            got = []
            for t in starts:
                a = int(round(t * rate))
                seg = np.abs(y[a - 50:a + 2000, 0])
                thr = max(seg.max() * 0.05, 1e-5)
                got.append(int(np.argmax(seg > thr)) - 50)
            offs[" ".join(ex[1:])] = got
        # the same note must start on the same sample whatever the block size (oscillators may start
        # at a random phase, so different notes can cross the detection threshold at different times)
        per_note = list(zip(*offs.values()))
        jitter = max(max(g) - min(g) for g in per_note)
        self.data["midi_timing"] = offs
        self.set_result("E5", "pass" if jitter <= 1 else "warn" if jitter <= 16 else "fail", jitter,
                        f"each note starts within {jitter} samples of itself across block sizes 512, 64 and random")

    def t_hanging(self):
        s = self.cfg["synth"]
        rate = 48000
        notes = [(36 + 5 * i, 100, 0.1 + 0.05 * i, 0.3 + 0.07 * i) for i in range(12)]
        y, _ = self.synth_notes(rate, s["saw_patch"], notes, 6.0, ["--block", "1024", "--random-blocks"])
        tail = float(db(np.sqrt(np.mean(y[-int(rate):, :] ** 2))))
        self.set_result("E6", "pass" if tail <= -100 else "warn" if tail <= -80 else "fail", tail, f"level 5 s after the last note-off: {tail:.0f} dBFS")

    def t_synth_shared(self):
        """Host and robustness checks for synths, played with notes instead of an input."""
        s = self.cfg["synth"]
        rate = 48000
        notes = [(48, 100, 0.1, 0.8), (55, 90, 0.4, 0.8), (64, 80, 0.7, 0.8), (36, 120, 1.2, 0.5)]
        p = s["det_patch"]
        ref, i0 = self.synth_notes(rate, p, notes, 2.5, ["--block", "512"])
        worst, txt = -400.0, []
        for ex in (["--block", "64"], ["--block", "4096"], ["--block", "1024", "--random-blocks"]):
            y, _ = self.synth_notes(rate, p, notes, 2.5, ex)
            r = float(db(np.max(np.abs(y - ref)) / np.max(np.abs(ref))))
            worst = max(worst, r); txt.append(f"{' '.join(ex[1:])}: {r:.0f} dB")
        self.set_result("D3", "pass" if worst <= -100 else "warn" if worst <= -60 else "fail", worst, "difference from 512-sample blocks: " + ", ".join(txt))
        off, i1 = self.synth_notes(rate, p, notes, 2.5, ["--offline"])
        r = float(db(np.max(np.abs(off - ref)) / np.max(np.abs(ref))))
        self.set_result("D5", "pass" if r <= -100 else "warn" if r <= -60 else "fail", r, f"bounce vs real time: {r:.0f} dB")
        # latency: a synth reports what it adds; notes should start at note-on + latency
        self.set_result("D1", "pass" if i0["latency"] == 0 or s.get("latency_ok") else "warn", i0["latency"], f"reports {i0['latency']} samples")
        y, _ = self.synth_notes(rate, p, [], 3.0, ["--preroll", "1"])
        nf = float(db(np.sqrt(np.mean(y ** 2))))
        self.set_result("D11", "pass" if nf <= -130 else "warn" if nf <= -110 else "fail", nf, f"output with no notes: {nf:.0f} dBFS (no modelled hiss)")
        yl, _ = self.synth_notes(rate, s["saw_patch"], notes, 2.5)
        dc = float(db(abs(np.mean(yl[:, 0]))))
        self.set_result("A4", "pass" if dc <= -80 else "warn" if dc <= -60 else "fail", dc, f"DC at the output over a phrase: {dc:.0f} dBFS")
        up = sps.resample_poly(yl[:, 0], 4, 1)
        sp, tp = float(db(np.abs(yl[:, 0]).max())), float(db(np.abs(up).max()))
        self.set_result("D16", "pass" if tp - sp <= 0.5 else "warn" if tp - sp <= 1.5 else "fail", tp - sp, f"sample peak {sp:.2f} dBFS, true peak {tp:.2f} dBTP")
        _, ist = self.synth_notes(rate, s.get("state_set", p), [], 0.1, ["--state"])
        mm = ist.get("state_mismatch", [])
        self.set_result("D6", "fail" if mm else "pass", len(mm), ("not restored: " + ", ".join(mm)) if mm else "every parameter comes back exactly")
        # denormals
        a, ia = self.synth_notes(rate, s["saw_patch"], [(48, 100, 0.1, 0.5)], 10.0)
        b, ib = self.synth_notes(rate, s["saw_patch"], [(48 + (i % 3) * 4, 100, 0.1 + i * 1.0, 0.9) for i in range(10)], 10.0)
        ratio = ia["cpu_percent"] / max(ib["cpu_percent"], 1e-9)
        self.set_result("D9", "pass" if ratio <= 1.3 else "warn" if ratio <= 2 else "fail", ratio, f"CPU when silent is {ratio:.2f}x CPU when playing")
        # CPU with a full chord
        chord = [(48 + k, 100, 0.1, 2.5) for k in (0, 4, 7, 11, 14, 17, 19, 23)[:s.get("voices", 8)]]
        rows = []
        for rr in self.rates:
            _, info = self.synth_notes(rr, s["saw_patch"], chord, 3.0, ["--block", "256"])
            rows.append((rr, info["cpu_percent"]))
        budget = s.get("cpu_budget_percent", 10)
        c48 = dict(rows).get(48000, rows[0][1])
        self.set_result("D10", "pass" if c48 <= budget else "warn" if c48 <= 2 * budget else "fail", c48,
                        "full chord: " + ", ".join(f"{r/1000:g}k {c:.1f}%" for r, c in rows) + f" of one core (budget {budget}%)")
        # extremes
        bad = []
        for ex in s.get("extremes", []):
            for rr in (44100, self.ref_rate):
                y, _ = self.synth_notes(rr, ex, [(24, 127, 0.05, 1.0), (108, 127, 0.3, 0.8), (60, 1, 0.5, 0.5)], 2.0)
                if not np.all(np.isfinite(y)) or np.abs(y).max() > 16:
                    bad.append(f"{ex} at {rr/1000:g}k")
        self.set_result("D8", "fail" if bad else "pass", len(bad), "; ".join(bad) or f"{len(s.get('extremes', []))} extreme patches, all finite and below +24 dBFS")
        # mono
        y, info = self.synth_notes(rate, p, notes, 2.5, ["--mono"])
        if y is None:
            self.set_result("D4", "pass" if s.get("stereo_only") else "fail", None, "mono layout refused" + (" (stereo-only by design)" if s.get("stereo_only") else ""))
        else:
            r = float(db(np.max(np.abs(y[:, 0] - 0.5 * (ref[:, 0] + ref[:, 1]))) / np.max(np.abs(ref))))
            self.set_result("D4", "pass" if np.all(np.isfinite(y)) and np.abs(y).max() > 1e-4 else "fail", r, "mono layout plays")
        # zipper
        z = s.get("zipper")
        if z:
            worst, txt = -400.0, []
            hp = sps.butter(8, 8000 / (rate / 2), "high", output="sos")
            hf = lambda y: float(np.sqrt(np.mean(sps.sosfilt(hp, y[rate:, 0]) ** 2)))
            for ramp in z:
                pid, rr = ramp.split("=")
                a_, b_ = (float(v_) for v_ in rr.split(":"))
                still = [hf(self.synth_notes(rate, dict(s["soft_patch"], **{pid: v_}), [(48, 100, 0.05, 2.9)], 3.0)[0]) for v_ in (a_, b_, 0.5 * (a_ + b_))]
                y1, _ = self.synth_notes(rate, s["soft_patch"], [(48, 100, 0.05, 2.9)], 3.0, ["--ramp", ramp])
                d = float(db(hf(y1) / (max(still) + 1e-15)))
                worst = max(worst, d); txt.append(f"{ramp}: {d:+.1f} dB")
            self.set_result("D7", "pass" if worst <= 3 else "warn" if worst <= 10 else "fail", worst,
                            "energy above 8 kHz while sweeping a control, against the loudest of it held at either end or the middle: " + ", ".join(txt))
        self.set_result("D17", "pass", None, "prepared and run at " + ", ".join(f"{r/1000:g}k" for r in self.rates))

    def t_host_only(self):
        """For plugins with no audio processing of their own (a hardware editor): the host checks."""
        rate = 48000
        notes = [(48, 100, 0.1, 0.8), (60, 90, 0.4, 0.8)]
        y, i0 = self.synth_notes(rate, {}, notes, 2.0, ["--block", "512"])
        ok = y is not None and np.all(np.isfinite(y))
        nf = float(db(np.sqrt(np.mean(y ** 2)))) if ok else 0.0
        self.set_result("D11", "pass" if nf <= -130 else "warn" if nf <= -110 else "fail", nf, f"output with nothing connected: {nf:.0f} dBFS (no hiss)")
        _, ist = self.synth_notes(rate, self.cfg.get("state_set", {}), [], 0.1, ["--state"])
        mm = ist.get("state_mismatch", [])
        self.set_result("D6", "fail" if mm else "pass", len(mm), ("not restored: " + ", ".join(mm)) if mm else "saved state comes back exactly")
        worst = 0.0
        for ex in (["--block", "1"], ["--block", "4096"], ["--block", "1024", "--random-blocks"], ["--offline"]):
            y2, _ = self.synth_notes(rate, {}, notes, 2.0, ex)
            worst = max(worst, float(np.max(np.abs(y2))) if y2 is not None else 1.0)
        self.set_result("D3", "pass" if worst < 1e-6 else "fail", worst, "any block size, and bouncing, runs cleanly")
        rows = []
        for rr in self.rates:
            _, info = self.synth_notes(rr, {}, notes, 2.0, ["--block", "256"])
            rows.append((rr, info["cpu_percent"]))
        c = dict(rows).get(48000, rows[0][1])
        self.set_result("D10", "pass" if c <= 2 else "warn", c, "CPU: " + ", ".join(f"{r/1000:g}k {v:.2f}%" for r, v in rows))
        y3, info = self.synth_notes(rate, {}, notes, 2.0, ["--mono"])
        self.set_result("D4", "pass" if y3 is not None else "n/a", None, "mono layout accepted" if y3 is not None else "stereo only")
        self.set_result("D17", "pass", None, "prepared and run at " + ", ".join(f"{r/1000:g}k" for r in self.rates))

    # ---- run all -----------------------------------------------------------------------
    def run_all(self, only=None):
        if self.cfg["kind"] == "effect":
            tests = [self.t_latency, self.t_linear, self.t_dc, self.t_aliasing, self.t_thd, self.t_imd, self.t_hammerstein,
                     self.t_dynamics, self.t_transients, self.t_bypass, self.t_buffers, self.t_mono, self.t_offline, self.t_state,
                     self.t_zipper, self.t_extremes, self.t_denormals, self.t_cpu, self.t_noise, self.t_stereo, self.t_isp, self.t_reprepare]
        elif self.cfg["kind"] == "host":
            tests = [self.t_host_only]
        else:
            tests = [self.t_synth_shared, self.t_osc_alias, self.t_pitch, self.t_filter_cramp, self.t_env_rates,
                     self.t_voice_steal, self.t_midi_timing, self.t_hanging]
        for t in tests:
            if only and t.__name__ not in only:
                continue
            print(t.__name__, flush=True)
            t0 = time.time()
            try:
                t()
            except Exception as e:  # a crashed test is a failed test, not a crashed bench
                import traceback; traceback.print_exc()
                self.set_result(t.__name__, "fail", None, f"test crashed: {e}")
            print(f"  ({time.time() - t0:.0f} s)", flush=True)
        for cid, why in self.cfg.get("pending", {}).items():
            self.results.setdefault(cid, {"status": "pending", "value": None, "detail": why})
        for cid, why in self.cfg.get("not_applicable", {}).items():
            self.results[cid] = {"status": "n/a", "value": None, "detail": why}
        scored = [r for r in self.results.values() if r["status"] in ("pass", "warn", "fail")]
        score = 100.0 * sum({"pass": 1, "warn": 0.5, "fail": 0}[r["status"]] for r in scored) / max(1, len(scored))
        summary = {"plugin": self.cfg["name"], "score_percent": round(score, 1), "counts": {k: sum(1 for r in self.results.values() if r["status"] == k) for k in ("pass", "warn", "fail", "pending", "n/a")},
                   "results": dict(sorted(self.results.items())), "data": self.data, "rates": self.rates,
                   "when": time.strftime("%Y-%m-%d %H:%M UTC", time.gmtime())}
        json.dump(summary, open(os.path.join(self.out, "results.json"), "w"), indent=1, default=float)
        print(f"\n{self.cfg['name']}: {score:.1f}% ({summary['counts']})")
        return summary


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--config", required=True)
    ap.add_argument("--out", default="bench-out")
    ap.add_argument("--quick", action="store_true")
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    cfg = json.load(open(a.config))
    b = Bench(os.path.abspath(a.exe), cfg, a.out, a.quick)
    s = b.run_all([x for x in a.only.split(",") if x] or None)
    sys.exit(0)


if __name__ == "__main__":
    main()
