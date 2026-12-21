#!/usr/bin/env python3
"""re-flight: writes a fly.mjs plan: the start, six parks and a set of experiments.
usage: plan.py <ground.json> <out plan.json> <jet|para|weapon> [only-id,only-id...]"""
import json
import sys
import numpy as np

g = json.load(open(sys.argv[1]))
H = np.array(g["h"], float)
x0, z0, st = g["x0"], g["z0"], g["step"]
# DinerMight's lawn: every flight starts at START (open for 150 u around); the idle worms wait on the parks
START = [-50.0, -250.0]
PARKS = [[-150, -60], [-110, -10], [-60, -60], [-10, -10], [-100, -100], [-20, -110]]


def at(x, z):
    return [x, round(float(H[int((z - z0) / st), int((x - x0) / st)]) + 3, 1), z]


parks = [at(*p) for p in PARKS]
F, JF, MF, ML, MR, MB = "Input.FireUtil", "Input.Jetpack.Forward", "Input.MoveForward", "Input.MoveLeft", "Input.MoveRight", "Input.MoveBackward"


def ex(i, item, *pr, **kw):
    return dict(id=i, item=item, press=[{"in": n, "at": a, "ms": m} for (n, a, m) in pr], **kw)


J, P = "kUtilityJetpack", "kUtilityParachute"
SETS = {
    "jet": [
        ex("j01-fit", J, (F, 0, 1200)),
        ex("j02-fit", J, (F, 0, 1600), (MF, 200, 1100), grabAfter=True),
        ex("j03-fit", J, (F, 0, 1600), (JF, 0, 1600)),
        ex("j04-fit", J, (F, 0, 2000), (ML, 400, 700)),
        ex("j05-fit", J, (F, 0, 1800), (MR, 300, 600), (MF, 900, 1200)),
        ex("j06-fit", J, (F, 0, 800), (MF, 100, 1500), (F, 1300, 600)),
        ex("j07-fit", J, (F, 0, 2000), (JF, 400, 1200)),
        ex("j11-hold", J, (F, 0, 1400), (MF, 100, 1500)),
        ex("j12-hold", J, (F, 0, 1800), (JF, 200, 1400)),
        ex("j13-hold", J, (F, 0, 1900), (ML, 300, 500), (MF, 800, 1300)),
        ex("j14-hold", J, (F, 0, 900), (F, 1300, 700), (MF, 0, 1500)),
        ex("j15-hold", J, (F, 0, 1800), (MR, 400, 800)),
        ex("j16-hold", J, (F, 0, 1500)),
    ],
    "para": [
        ex("p01-auto", P, (MF, 0, 200), up=200, restSec=40),
        ex("p02-press", P, (MF, 0, 200), (F, 700, 100), (ML, 3000, 8000), up=200, restSec=40),
        ex("p03-left", P, (MF, 0, 200), (ML, 2500, 1500), (MR, 5000, 1500), up=200, restSec=40),
        ex("p04-right", P, (MF, 0, 200), (MR, 2500, 3000), up=200, restSec=40),
        ex("p05-wind", P, (MF, 0, 200), up=200, restSec=40, windSet=[8.5e-5, 0.5], pre='SetData("Wind.Speed", 0.000085) SetData("Wind.Direction", 0.5) return "wind"'),
        ex("p06-close", P, (MF, 0, 200), (F, 800, 100), (F, 3300, 100), (F, 3800, 100), up=200, restSec=40),
        ex("p07-jump", P, ("Input.Jump", 0, 100), (F, 600, 100), restSec=15),
        ex("p08-right", P, (MF, 0, 200), (MR, 1500, 2200), up=200, restSec=40),
    ],
    "weapon": [
        ex("w01-fuel", J, (F, 0, 1500), grabAt=1600),
        ex("w02-fire", J, (F, 0, 1800), ("Input.Fire", 800, 300)),
        ex("w04-chute", J, (F, 0, 2500), (F, 3200, 100), rpcAt=[dict(at=2400, m="level.test.selectWeapon", p=dict(weapon="kUtilityParachute"))], restSec=40),
        ex("w05-lr", J, (F, 0, 1500), ("Input.Jetpack.Left", 200, 800), ("Input.Jetpack.Right", 1100, 300), ("Input.Jetpack.Back", 1000, 400)),
        ex("w06-back", J, (F, 0, 1800), (MB, 300, 1000)),
        ex("w07-again", J, (F, 0, 500), (F, 5000, 700)),
        ex("w03-drop", J, (F, 0, 2500), ("Input.Fire", 2000, 300), rpcAt=[dict(at=900, m="level.test.selectWeapon", p=dict(weapon="kWeaponDynamite"))]),
        ex("w08-drop", J, (F, 0, 900), ("Input.Fire", 1300, 300), (F, 1400, 900), grabAt=1900, restSec=12, rpcAt=[dict(at=500, m="level.test.selectWeapon", p=dict(weapon="kWeaponDynamite"))]),
        ex("w10-picks", J, (F, 0, 4000), restSec=12, rpcAt=[dict(at=600 + 500 * i, m="level.test.selectWeapon", p=dict(weapon=w)) for i, w in enumerate(("kWeaponLandmine", "kWeaponSheep", "kWeaponDynamite", "kWeaponGrenade"))]),
        ex("w09-bazooka", J, (F, 0, 2000), ("Input.Fire", 1500, 400), grabAt=1500, restSec=12, rpcAt=[dict(at=500, m="level.test.selectWeapon", p=dict(weapon="kWeaponBazooka"))]),
    ],
}
name = sys.argv[3]
exps = sum(SETS.values(), []) if name == "all" else SETS[name]
if len(sys.argv) > 4:
    ids = sys.argv[4].split(",")
    exps = [e for e in exps if e["id"] in ids]
json.dump(dict(parks=parks, give=True, start=at(*START), experiments=exps), open(sys.argv[2], "w"), indent=1)
print(len(exps), "experiments")
