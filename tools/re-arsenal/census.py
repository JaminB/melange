#!/usr/bin/env python3
"""re-arsenal census: one row per id of the weapon name table 0x90c920 of WUM build #1077 -> docs/re/arsenal.json.

  python tools/re-arsenal/census.py --exe <WormsMayhem.exe> --game <game dir> [--recipes tools/re-arsenal/recipes.json]
                                    [-o docs/re/arsenal.json]

What it reads (nothing is written into the game):
  - the exe (#1077 only: the image base and section table are checked): the name table 0x90c920 (69 pointers to the
    "kWeapon..." / "kUtility..." / "kMystery..." names) and the weapon panel 0x920e58 (42 cells of {id, icon code}).
  - <game>/Data/Tweak/WEAPTWK.XOM: the XContainerResourceDetails "k..." -> container class and its aiming flags.
  - <game>/Data/Tweak/LOCAL.XOM: every SchemeData (WXD.DefaultSchemeData's and the named ones) -> ammo and crate odds.
  - recipes.json (this folder): the hand-written part, sourced in its own fields (family, owner, stock AI, recipe, human
    view, status with evidence). The script checks that every id has a row there and that every family is a known one.
The aim class follows sweep-plugin-api 4.1 from the container's own flags, so a mod's clone gets the same answer.
"""
import argparse
import json
import os
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
NAMES_VA, NAMES_N = 0x90C920, 69
PANEL_VA, PANEL_CELLS = 0x920E58, 42
FAMILIES = ["parabolic", "fuse/bounce", "hitscan", "melee", "placed", "cursor/strike", "homing", "walker/flyer",
            "girder", "rope", "flight", "turn utility", "sentinel"]
WEAPON_TYPES = ["kNoType", "kUtility", "kProjectile", "kTargetted", "kThrown", "kMelee", "kEnvironment", "kHitscan",
                "kAnimal", "kControlled", "kStrike", "kMovement"]   # WeaponTypeEnum, names at 0x81fb70.. (table 0x90ca04)


class Exe:
    def __init__(self, path):
        self.d = open(path, "rb").read()
        pe = struct.unpack_from("<I", self.d, 0x3C)[0]
        n = struct.unpack_from("<H", self.d, pe + 6)[0]
        osz = struct.unpack_from("<H", self.d, pe + 20)[0]
        self.base = struct.unpack_from("<I", self.d, pe + 24 + 28)[0]
        self.secs = []
        for i in range(n):
            o = pe + 24 + osz + 40 * i
            vs, va, rs, ra = struct.unpack_from("<IIII", self.d, o + 8)
            self.secs.append((va, max(vs, rs), ra))
        if self.base != 0x400000 or self.cstr(struct.unpack_from("<I", self.d, self.off(NAMES_VA + 4))[0]) != "kWeaponBazooka":
            sys.exit("not WUM build #1077 (the name table 0x90c920 does not start with kWeaponBazooka)")

    def off(self, va):
        r = va - self.base
        for sva, sz, ra in self.secs:
            if sva <= r < sva + sz:
                return ra + r - sva
        raise ValueError(hex(va))

    def u32(self, va):
        return struct.unpack_from("<I", self.d, self.off(va))[0]

    def cstr(self, va):
        o = self.off(va)
        return self.d[o:self.d.index(b"\0", o)].decode("latin1")


def unpack(xom, tmp):
    out = os.path.join(tmp, os.path.basename(xom) + ".json")
    subprocess.run([sys.executable, os.path.join(ROOT, "tools", "xom", "xomtool.py"), "unpack", xom, "-o", out], check=True,
                   stdout=subprocess.DEVNULL)
    return json.load(open(out, encoding="utf-8"))


FLAG_KEYS = ["WeaponType", "IsAimedWeapon", "IsPoweredWeapon", "IsTargetingWeapon", "IsBomberWeapon", "IsControlledBomber",
             "IsHoming", "HasAdjustableFuse", "HasAdjustableBounce", "HasAdjustableHerd", "DetonatesOnFirePress",
             "EndTurnImmediate", "MeleeType", "NumberOfBullets", "Sniper", "CanBeFiredWhenWormMoving", "NumBomblets",
             "BombletWeaponName", "NumStrikeBombs", "RetreatTimeOverride"]


def containers(weaptwk):
    o = weaptwk["objects"]
    out = {}
    for x in o:
        if x["type"] != "XContainerResourceDetails":
            continue
        name = x["fields"]["Name"]
        c = o[x["fields"]["Value"]["ref"] - 1]   # object refs are 1-based
        f = c["fields"]
        out[name] = {"class": c["type"], **{k: f[k] for k in FLAG_KEYS if k in f}}
    return out


def aim_class(c):
    """sweep-plugin-api 4.1, in its order."""
    if not c:
        return None
    cls = c["class"]
    if cls.startswith("Melee"):
        return "melee"
    if cls.startswith("Gun"):
        return "hitscan"
    if c.get("IsTargetingWeapon") and c.get("IsHoming"):
        return "homing"
    if c.get("IsTargetingWeapon") and c.get("IsBomberWeapon"):
        return "target-line"
    if c.get("IsTargetingWeapon"):
        return "target-point"
    if cls.startswith("Jumping"):
        return "walker"
    if cls.startswith("Flying"):
        return "flyer"
    if c.get("IsAimedWeapon") and c.get("IsPoweredWeapon"):
        return "parabolic"
    if c.get("IsAimedWeapon"):
        return "fixed-throw"
    return "placed"


def default_style(local):
    """GS.DefaultScheme (an XStringResourceDetails, "Beginner" in #1077): the style a new player's games start with."""
    for x in local["objects"]:
        f = x.get("fields", {})
        if x["type"] == "XStringResourceDetails" and f.get("Name") == "GS.DefaultScheme":
            return f.get("Value")
    return None


def schemes(local):
    o = local["objects"]
    names = {}
    for x in o:   # SchemeData names come from the WXFE scheme list's string refs; fall back to the object index
        f = x.get("fields", {})
        if x["type"] == "SchemeData" and isinstance(f.get("Name"), str) and f["Name"]:
            names[id(x)] = f["Name"]
    out = {}
    for i, x in enumerate(o):
        if x["type"] != "SchemeData":
            continue
        nm = names.get(id(x)) or f"<default#{i}>"
        ws = {}
        for k, v in x["fields"].items():
            if isinstance(v, dict) and "ref" in v:
                w = o[v["ref"] - 1]
                if w["type"] == "WeaponSettingsData":
                    ws[k] = {"Ammo": w["fields"].get("Ammo"), "Crate": w["fields"].get("Crate"), "Delay": w["fields"].get("Delay")}
        if ws:
            out[nm] = ws
    return out


def scheme_key(name):
    if name.startswith("kMystery"):
        return name[len("kMystery"):] + "Mystery"
    base = name.replace("kWeapon", "").replace("kUtility", "")
    return {"FactoryWeapon": "WeaponFactoryWeapon", "ChangeWorm": "SelectWorm"}.get(base, base)


def md_table(rows):
    def sch(v):
        if not v:
            return ""
        a = v.get("Ammo")
        return f"{'inf' if a == -1 else a}/{v.get('Crate')}"
    out = ["| id | name | cell | class | aim class | family | stock AI | Beginner ammo/crate | in styles | availability | owner | status |",
           "|---:|---|---:|---|---|---|---|---|---:|---|---|---|"]
    for r in rows:
        if r["category"] == "sentinel":
            out.append(f"| {r['id']} | `{r['name']}` | | | | sentinel | | | | not an item | | |")
            continue
        ai = r.get("stockAI") or {}
        aitxt = (ai.get("planner") or "yes") + (" (cond.)" if ai.get("condition") else "") if ai.get("plans") else "no"
        cls = (r["class"] or "-").replace("WeaponPropertiesContainer", "").replace("Container", "") or "Payload"
        sub = f" (sub-munition of {r['subMunitionOf']})" if r.get("subMunitionOf") else ""
        out.append(f"| {r['id']} | `{r['name']}`{sub} | {'' if r['panelCell'] is None else r['panelCell']} | {cls} | {r['aimClass'] or '-'} | "
                   f"{r['family']} | {aitxt} | {sch(r['defaultScheme'])} | {r['schemesWithItem']}/{r['schemesTotal']} | "
                   f"{r['availability']} | {r['owner'] or ''} | {r['status'] or ''} |")
    return "\n".join(out) + "\n"


def recipe_table(rows):
    out = ["| id | name | recipe | what a human sees | status, evidence |", "|---:|---|---|---|---|"]
    for r in rows:
        if r["owner"] != "re-arsenal":
            continue
        ev = r["evidence"] if isinstance(r["evidence"], list) else [r["evidence"]]
        out.append(f"| {r['id']} | `{r['name']}` | {r['recipe']} | {r['humanVisible']} | **{r['status']}**: {'; '.join(ev)} |")
    return chr(10).join(out) + chr(10)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--game", required=True, help="the game folder (Data/Tweak/WEAPTWK.XOM, LOCAL.XOM)")
    ap.add_argument("--recipes", default=os.path.join(HERE, "recipes.json"))
    ap.add_argument("--default-scheme", default=None, help="the SchemeData that WXD.DefaultSchemeData names (auto)")
    ap.add_argument("-o", "--out", default=os.path.join(ROOT, "docs", "re", "arsenal.json"))
    ap.add_argument("--md", default=os.path.join(ROOT, "docs", "re", "arsenal.md"),
                    help="rewrite the census table between its markers in this page (skipped when the page has none)")
    a = ap.parse_args()

    exe = Exe(a.exe)
    names = [exe.cstr(exe.u32(NAMES_VA + 4 * i)) for i in range(NAMES_N)]
    panel = [(exe.u32(PANEL_VA + 8 * i), exe.u32(PANEL_VA + 8 * i + 4)) for i in range(PANEL_CELLS)]
    cell_of = {pid: i for i, (pid, _) in enumerate(panel) if pid != 67}
    with tempfile.TemporaryDirectory() as tmp:
        cons = containers(unpack(os.path.join(a.game, "Data", "Tweak", "WEAPTWK.XOM"), tmp))
        local = unpack(os.path.join(a.game, "Data", "Tweak", "LOCAL.XOM"), tmp)
        sch = schemes(local)
        style = default_style(local)
    rec = json.load(open(a.recipes, encoding="utf-8"))
    rows_hand = {r["id"]: r for r in rec["items"]}
    template_name = next((n for n in sch if n.startswith("<default#")), None)   # WXD.DefaultSchemeData: all ammo 0
    named = [n for n in sch if not n.startswith("<default#")]
    default_name = a.default_scheme or next((n for n in named if style and n.endswith("." + style)), None)
    quick_name = next((n for n in named if n == "FETXT.Scheme.QuickGame"), None)

    rows, problems = [], []
    for i, nm in enumerate(names):
        h = rows_hand.get(i)
        if not h:
            problems.append(f"id {i} {nm}: no row in recipes.json")
            continue
        if h.get("name") != nm:
            problems.append(f"id {i}: recipes.json says {h.get('name')}, the exe says {nm}")
        if h.get("family") not in FAMILIES:
            problems.append(f"id {i} {nm}: unknown family {h.get('family')!r}")
        c = cons.get(nm)
        key = scheme_key(nm)
        d = sch.get(default_name, {}).get(key)
        std = next((sch[n].get(key) for n in named if n.endswith(".Standard")), None)
        present = [n for n in named if (sch[n].get(key) or {}).get("Ammo") not in (None, 0) or (sch[n].get(key) or {}).get("Crate") not in (None, 0)]
        row = {
            "id": i, "name": nm, "category": h["category"],
            "panelCell": cell_of.get(i), "panelIcon": (hex(panel[cell_of[i]][1]) if i in cell_of else None),
            "panelItem": i in cell_of,
            "container": nm if c else None, "class": c["class"] if c else None,
            "weaponType": (WEAPON_TYPES[c["WeaponType"]] if c and isinstance(c.get("WeaponType"), int) and c["WeaponType"] < len(WEAPON_TYPES) else None),
            "flags": {k: v for k, v in (c or {}).items() if k not in ("class", "WeaponType")},
            "aimClass": aim_class(c), "family": h["family"],
            "subMunitionOf": h.get("subMunitionOf"),
            "schemeKey": key if d is not None or std is not None else None,
            "defaultScheme": d, "standardScheme": std,
            "quickGameScheme": sch.get(quick_name, {}).get(key),
            "templateScheme": sch.get(template_name, {}).get(key),
            "schemesWithItem": len(present), "schemesTotal": len(named),
            "stockAIPlans": h.get("stockAI", {}).get("plans", False),
            "stockAI": h.get("stockAI"),
            "availability": h["availability"], "owner": h["owner"],
            "recipe": h.get("recipe"), "humanVisible": h.get("humanView"),
            "status": h.get("status"), "evidence": h.get("evidence"),
        }
        if h.get("notes"):
            row["notes"] = h["notes"]
        rows.append(row)
    extra = sorted(k for k in cons if k not in names)
    out = {
        "build": 1077, "nameTable": hex(NAMES_VA), "panelTable": hex(PANEL_VA),
        "generatedBy": "tools/re-arsenal/census.py",
        "defaultScheme": {"style": default_name, "from": f"GS.DefaultScheme = {style!r} (LOCAL.XOM)"},
        "templateScheme": {"object": template_name, "from": "WXD.DefaultSchemeData (LOCAL.XOM): the blank style a new one starts from"},
        "schemes": named,
        "families": FAMILIES[:-1],
        "items": rows,
        "containersWithoutId": [{"container": k, "class": cons[k]["class"], "aimClass": aim_class(cons[k]),
                                 **rec.get("containersWithoutId", {}).get(k, {})} for k in extra],
        "notInWum": rec.get("notInWum", []),
    }
    for k in extra:
        if k not in rec.get("containersWithoutId", {}):
            problems.append(f"container {k} has no id and no note in recipes.json")
    os.makedirs(os.path.dirname(a.out), exist_ok=True)
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        json.dump(out, f, indent=1)
        f.write("\n")
    if a.md and os.path.exists(a.md):
        page = open(a.md, encoding="utf-8").read()
        for mark, text in (("census", md_table(rows)), ("recipes", recipe_table(rows))):
            b, e = f"<!-- {mark}:begin -->", f"<!-- {mark}:end -->"
            if b in page and e in page:
                page = page[:page.index(b) + len(b)] + chr(10) + text + page[page.index(e):]
        with open(a.md, "w", encoding="utf-8", newline=chr(10)) as f:
            f.write(page)
    print(json.dumps({"ok": not problems, "rows": len(rows), "problems": problems, "out": a.out}))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
