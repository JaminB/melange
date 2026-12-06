#!/usr/bin/env python3
"""Dump the 18 built-in game styles of a LOCAL.XOM to the compact JSON the rules selftest reads.

Usage: python -I scripts/rules-dump-schemes.py <LOCAL.XOM> <out.json>

The output holds numbers only (scalars, and [ammo, crate, delay] per weapon), no game assets.
Reads through tools/xom (stdlib only).
"""
import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "xom"))
import xom  # noqa: E402


def main():
    doc = xom.load(sys.argv[1]) if hasattr(xom, "load") else None
    j = xom.to_json(doc)
    if isinstance(j, str):
        j = json.loads(j)
    objs = j["objects"]
    coll = [o for o in objs if o["type"] == "SchemeColective"]
    assert len(coll) == 1
    out = []
    for r in coll[0]["fields"]["Schemes"]:
        f = objs[r["ref"] - 1]["fields"]
        s = {"name": f["Name"], "lock": f["Lock"], "scalars": {}, "weapons": {}}
        for k, v in f.items():
            if k in ("Name", "Permanent", "Lock", "AssistedShotSettings"):
                continue
            if isinstance(v, dict) and "ref" in v:
                w = objs[v["ref"] - 1]["fields"]
                s["weapons"][k] = [w["Ammo"], w["Crate"], w["Delay"]]
            else:
                s["scalars"][k] = v
        out.append(s)
    with open(sys.argv[2], "w", newline="\n") as fh:
        json.dump(out, fh, indent=1, sort_keys=False)
        fh.write("\n")
    print(len(out), "schemes")


if __name__ == "__main__":
    main()
