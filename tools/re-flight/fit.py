#!/usr/bin/env python3
"""re-flight: the jetpack and parachute models (docs/re/hands-flight.md), fitted and scored on fly.mjs runs.

usage: python fit.py --run <Melange.log> <runs.jsonl> [--run ...] --ground <ground.json> [--out fit.json] [--dump id]

Each fly.mjs line names the log byte range that holds its recorder lines (fl) and TestInput posts. A prediction is open
loop: it takes the start state (the recorder's rest row), the posted presses (name, logic time) and the turn's wind, and
never reads the flight. One tick is 20 ms; velocities are world units per ms, as wum.sim.worm:vel reports them.

The update rules are the engine's (jetpack 0x562810, parachute 0x578a40 and 0x5792a0). The fit's free numbers are the
constants; '-fit' experiments train them, '-hold' ones are only predicted. Error = 3D distance of the rest positions.
"""
import argparse
import json
import math
import re
import sys

import numpy as np
from scipy.optimize import least_squares

FL = re.compile(r"va-kit @\d+: fl (.*)$")
FLW = re.compile(r"va-kit @\d+: flw (\d+) turn (\d+) slot (-?\d+) wind (\S+) (\S+) grav (\S+) lowg (\S+) water (\S+)")
SEQ = re.compile(r"\[testinput\] seq \d+ (\S+?)(Pressed|Released) -> posted at t=(\d+) \(due (\d+)\)")
TICK = 20.0


def load(log_path, runs_path):
    raw = open(log_path, "rb").read()
    out = []
    for line in open(runs_path, encoding="utf8"):
        if not line.strip():
            continue
        ex = json.loads(line)
        rows, posts = [], []
        wind = FLW.findall(raw[:ex["from"]].decode("utf8", "replace"))
        for l in raw[ex["from"]:ex["to"]].decode("utf8", "replace").splitlines():
            w = FLW.findall(l)
            if w:
                wind += w
            m = FL.search(l)
            if m and "#" not in m.group(1):
                f = m.group(1).split()
                if int(f[1]) == ex["slot"]:
                    rows.append(dict(tick=int(f[0]), st=int(f[2]), p=np.array([float(x) for x in f[3:6]]),
                                     v=np.array([float(x) for x in f[6:9]]), yaw=float(f[9]), fuel=int(f[10]),
                                     weapon=int(f[11]), hp=int(f[12])))
                continue
            m = SEQ.search(l)
            if m:
                # posted at logic time t: stamped for, and seen by the sim in, the next 20 ms step
                posts.append((int(m.group(3)) // 20 + 1, m.group(1), m.group(2) == "Pressed"))
        ex.update(rows=rows, posts=posts)
        if wind:
            w = wind[-1]
            ex["wind"] = dict(speed=float(w[3]), dir=float(w[4]), g=float(w[5]) * float(w[6]), water=float(w[7]))
        if ex.get("windSet"):
            ex["wind"]["speed"], ex["wind"]["dir"] = ex["windSet"]
        out.append(ex)
    return out


class Ground:
    def __init__(self, path):
        d = json.load(open(path, encoding="utf8"))
        self.x0, self.z0, self.step = d["x0"], d["z0"], d["step"]
        self.g = np.array(d["h"], dtype=float)  # [iz][ix]

    def __call__(self, x, z):
        fx, fz = (x - self.x0) / self.step, (z - self.z0) / self.step
        g = self.g
        ix = min(max(int(math.floor(fx)), 0), g.shape[1] - 2)
        iz = min(max(int(math.floor(fz)), 0), g.shape[0] - 2)
        ax, az = min(max(fx - ix, 0), 1), min(max(fz - iz, 0), 1)
        return (g[iz, ix] * (1 - ax) * (1 - az) + g[iz, ix + 1] * ax * (1 - az) + g[iz + 1, ix] * (1 - ax) * az +
                g[iz + 1, ix + 1] * ax * az)


class Held:
    """The inputs held at a tick, from (tick, name, down) posts."""

    def __init__(self, posts):
        self.ev = sorted(posts, key=lambda e: e[0])

    def at(self, k):
        h = {}
        for (t, n, on) in self.ev:
            if t <= k:
                h[n] = on
        return h

    def pressed(self, k, name):
        return any(t == k and n == name and on for (t, n, on) in self.ev)


NAMES = ["thrust", "tilt", "res", "resFwd", "turn", "ceil"]
X0 = [0.008, 0.3, 0.95, 0.999, 0.0184, 2000.0]  # the game's own Jetpack.* data (the flc log line)
LO = [0.004, 0.0, 0.5, 0.5, 0.0, 800.0]
HI = [0.016, 1.2, 1.0, 1.0, 0.2, 6000.0]


def rot(yaw):
    return np.array([math.sin(yaw), 0.0, math.cos(yaw)])


def sim_jet(P, ex, ground, dump=None):
    """thrust: units/ms per tick (2 x Jetpack.ThrustScale); tilt: Jetpack.FwdThrustRotation; res / resFwd:
    Jetpack.XZWindResNoThrust / XZWindResThrust; turn: rad per tick (2 x Jetpack.TurnRotationSpeed)."""
    T, tilt, res, resf, turn, ceil = P
    r0 = ex["rows"][0]
    p, v, yaw, fuel = r0["p"].copy(), np.zeros(3), r0["yaw"], r0["fuel"]
    cam = yaw
    held = Held(ex["posts"])
    g = ex["wind"]["g"] * TICK
    water = ex["wind"]["water"]
    fires = [t for (t, n, on) in ex["posts"] if n == "Input.FireUtil" and on]
    k0 = min(fires)
    traj = {}
    base = ground(p[0], p[2])
    off = min(max(p[1] - base, -1.0), 1.0)
    for k in range(k0, k0 + 1500):
        h = held.at(k)
        fire = h.get("Input.FireUtil", False) and fuel > 20
        # the walk inputs steer against the camera, which stays behind the worm: forward / a turn at a constant rate
        fx = (1 if h.get("Input.MoveForward") else 0) - (1 if h.get("Input.MoveBackward") else 0)
        sx = (1 if h.get("Input.MoveLeft") else 0) - (1 if h.get("Input.MoveRight") else 0)
        walk = fx > 0
        if sx:
            yaw += turn * sx
        d = rot(yaw)
        jf = h.get("Input.Jetpack.Forward", False)
        a = np.zeros(3)
        thrustres = walk and float(v @ d) > 0
        if fire:
            fuel -= 20
            t = T
            hh = p[1] - water
            if hh < ceil:
                t *= math.sin((1 - hh / ceil) * math.pi / 2)
            else:
                t *= 0.0
            a = (t * math.cos(tilt) * np.array([0, 1.0, 0]) + t * math.sin(tilt) * d) if (jf or walk) else np.array([0, t, 0])
        r = resf if thrustres else res
        v = np.array([v[0] * r + a[0], v[1] + a[1] + g, v[2] * r + a[2]])
        p = p + v * TICK
        traj[k] = (p.copy(), v.copy(), yaw, fuel)
        gy = ground(p[0], p[2]) + off
        if p[1] <= gy and v[1] < 0:
            p[1] = gy
            traj[k] = (p.copy(), v.copy(), yaw, fuel)
            break
    return traj


def end_of(traj):
    return traj[max(traj)][0]


def res_jet(P, exs, ground):
    out = []
    for ex in exs:
        tr = sim_jet(P, ex, ground)
        rec = {r["tick"]: r["p"] for r in ex["rows"]}
        last = max(tr)
        for k in list(tr)[::5]:
            if k in rec:
                out.append(tr[k][0] - rec[k])
        for k in range(last - last % 5, max(rec), 5):
            pass
        out.append((tr[last][0] - ex["rows"][-1]["p"]) * 3)
        # pad to a constant length
        while len(out) % 400:
            out.append(np.zeros(3))
    return np.concatenate(out)


def walk(h, cam):
    """The 0x5ab3d0 move vector (0.05 long) of the held walk keys, for a camera that looks along yaw cam."""
    fx = (1 if h.get("Input.MoveForward") else 0) - (1 if h.get("Input.MoveBackward") else 0)
    sx = (1 if h.get("Input.MoveLeft") else 0) - (1 if h.get("Input.MoveRight") else 0)
    if not (fx or sx):
        return None
    d = fx * rot(cam) + sx * rot(cam + math.pi / 2)
    return 0.05 * d / np.linalg.norm(d)


def sim_para(ex, ground, start=None, speed=0.06, yawrate=0.02):
    """From the first ballistic row (the fall) to the ground. The canopy opens at a FireUtil press in the air or at
    vy < -0.225, and closes at the first contact."""
    rows = ex["rows"]
    i0 = next(i for i, r in enumerate(rows) if r["st"] in (2, 5))
    r0 = rows[i0]
    p, v, yaw = r0["p"].copy(), r0["v"].copy(), r0["yaw"]
    cam = ex.get("cam0")
    if cam is None:
        cam = yaw
    held = Held(ex["posts"])
    w = ex["wind"]
    g = w["g"]
    wind = np.array([math.cos(w["dir"]) * w["speed"], g, math.sin(w["dir"]) * w["speed"]]) * 70
    opened, om, th, c0, lift, c4 = False, 0.0, 0.0, 0.0, 0.0, 0.0
    C = None
    tr = {}
    openAt = None
    for k in range(r0["tick"] + 1, r0["tick"] + 3000):
        press = held.pressed(k, "Input.FireUtil")
        if not opened and (press or v[1] < -0.2251):
            opened, openAt = True, k
            C = p + np.array([0, 40.0, 0])
            continue  # the opening tick does not move the worm
        elif opened and press:
            opened, C = None, None  # closed: never reopened in one use
        if opened:
            h = held.at(k)
            # 0x578a40: the walk keys give a world direction (against the camera); the canopy turns towards it
            mv = walk(h, cam)
            if mv is not None:
                f = rot(yaw)
                front, side = float(mv @ f), float(mv @ np.array([f[2], 0, -f[0]]))
                sx = (1 if side > 0.01 else -1 if side < -0.01 else 0) if front > 0 else (1 if side >= 0 else -1)
                yaw += yawrate * sx - c4
                om -= 0.001 * sx
            om = (om - 0.003 * math.sin(th)) * 0.99
            th += om
            s, c = math.sin(th), math.cos(th)
            if c < 0.4:
                lift -= 2 * (c - 0.4) * g
            else:
                o = lift
                lift = 2 * lift / 3
                c0 += lift - o
            d = c0 * 6 / 7 - c0
            c0 += max(-0.001, min(0.001, d))
            tgt = rot(yaw) * (c0 + speed) + wind
            c4 = s * 0.01
            dv = (v + tgt) / 2 - v
            n = np.linalg.norm(dv)
            if n > 0.05:
                dv *= 0.05 / n
            v = v + dv
            v[1] += lift
            C = C + v * TICK
            f = rot(yaw)
            p = C + np.array([f[2] * 40 * s, -40 * c, -f[0] * 40 * s])
        else:
            p = p + v * TICK + np.array([0, g, 0]) * TICK * TICK / 2
            v = v + np.array([0, g * TICK, 0])
        tr[k] = (p.copy(), v.copy(), yaw, 0)
        gy = ground(p[0], p[2])
        if p[1] <= gy and v[1] < 0:
            p[1] = gy
            tr[k] = (p.copy(), v.copy(), yaw, 0)
            break
    return tr, openAt


def trim(ex):
    fires = [t for (t, n, on) in ex["posts"] if n == "Input.FireUtil" and on]
    if fires:
        k = min(fires)
        before = [r for r in ex["rows"] if r["tick"] < k]
        ex["rows"] = ([before[-1]] if before else [dict(ex["rows"][0])]) + [r for r in ex["rows"] if r["tick"] >= k]
    return ex


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--run", nargs=2, action="append", metavar=("LOG", "JSONL"), required=True)
    ap.add_argument("--ground", required=True)
    ap.add_argument("--out")
    ap.add_argument("--dump")
    a = ap.parse_args()
    ground = Ground(a.ground)
    exs = [e for log, runs in a.run for e in load(log, runs)]
    if a.dump:
        for e in exs:
            if e["id"] == a.dump:
                tr = sim_jet(X0, trim(e), ground) if "Jetpack" in (e.get("item") or "") else sim_para(e, ground)[0]
                for r in e["rows"]:
                    m = tr.get(r["tick"])
                    print(r["tick"], r["st"], np.round(r["p"], 2), np.round(r["v"], 5), round(r["yaw"], 4), r["fuel"],
                          "| model", None if m is None else (np.round(m[0], 2), np.round(m[1], 5), round(m[2], 4)))
        return 0
    jets = [trim(e) for e in exs if "Jetpack" in (e.get("item") or "") and e["posts"] and re.search("-(fit|hold)", e["id"])]
    fit, hold = [e for e in jets if "-fit" in e["id"]], [e for e in jets if "-hold" in e["id"]]
    rep = {}
    if fit:
        P = least_squares(res_jet, X0, args=(fit, ground), x_scale=[.001, .05, .01, .01, .01, 500], bounds=(LO, HI),
                          diff_step=1e-3, loss="soft_l1", max_nfev=300).x
        rep["jet"] = {"params": dict(zip(NAMES, map(float, P)))}
        for name, grp in (("fit", fit), ("hold", hold)):
            rep["jet"][name] = []
            for e in grp:
                tr = sim_jet(P, e, ground)
                rec = e["rows"][-1]["p"]
                rep["jet"][name].append(dict(id=e["id"], pred=np.round(end_of(tr), 2).tolist(), rec=np.round(rec, 2).tolist(),
                                             err=round(float(np.linalg.norm(end_of(tr) - rec)), 2),
                                             fuel=[tr[max(tr)][3], e["rows"][-1]["fuel"]]))
    rep["para"] = []
    for e in exs:
        if "Parachute" in (e.get("item") or "") and any(r["st"] == 5 for r in e["rows"]):
            tr, at = sim_para(e, ground)
            rec = e["rows"][-1]["p"]
            rep["para"].append(dict(id=e["id"], pred=np.round(end_of(tr), 2).tolist(), rec=np.round(rec, 2).tolist(),
                                    err=round(float(np.linalg.norm(end_of(tr) - rec)), 2), openAt=at,
                                    hp=[e["rows"][0]["hp"], e["rows"][-1]["hp"]], wind=e["wind"]))
    s = json.dumps(rep, indent=1)
    print(s)
    if a.out:
        open(a.out, "w", encoding="utf8").write(s)
    return 0


if __name__ == "__main__":
    sys.exit(main())
