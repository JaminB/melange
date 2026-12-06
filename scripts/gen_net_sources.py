"""Generates src/netfeed/sources_table.h and docs/net-sources.json from src/netfeed/sources.json (the netfeed source
registry, Melange 0.18.0). docs/net-sources.json is the published list a plugin author reads: the sources a mod may
declare in spice.json network.sources (internal ones are left out), with what each one needs and its terms.

Usage: python scripts/gen_net_sources.py [--check]
The output is committed, so builds never need Python. netfeed_selftest recomputes the sha256 of sources.json (line ends
normalised to LF) and fails when the header was generated from another version; --check does the same here and exits 1.

The JSON is validated before anything is written: unique ids of 2-32 characters [a-z0-9-], a plain host name (or, for
an internal source only, a *.host pattern plus a discovery host), at least one path pattern starting with ^/ and ending
with $, query patterns anchored the same way, a key slot with a parameter name and an anchored pattern, rate and size
limits in range, decoders from json/csv/rss/text, risk low/medium/high and https terms links.
"""
import argparse
import hashlib
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src", "netfeed", "sources.json")
OUT = os.path.join(ROOT, "src", "netfeed", "sources_table.h")
DOC_OUT = os.path.join(ROOT, "docs", "net-sources.json")

ID_RE = re.compile(r"^[a-z0-9][a-z0-9-]{1,31}$")
HOST_RE = re.compile(r"^(?=.{4,253}$)([a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z]{2,24}$")
PARAM_RE = re.compile(r"^[A-Za-z0-9_\[\]]{1,40}$")
DECODERS = {"json": 1, "csv": 2, "rss": 4, "text": 8}
RISKS = {"low": "Low", "medium": "Medium", "high": "High"}
KNOWN = {"id", "name", "host", "hostPattern", "discover", "paths", "query", "key", "contact", "rate", "maxBytes",
         "minTtl", "decode", "attribution", "tos", "risk", "since", "internal", "timeoutSec"}


def fail(msg):
    sys.stderr.write("gen_net_sources: %s\n" % msg)
    sys.exit(1)


def normalised_bytes(path):
    with open(path, "rb") as f:
        return f.read().replace(b"\r\n", b"\n")


def anchored(p):
    return isinstance(p, str) and p.startswith("^") and p.endswith("$") and len(p) <= 400


def c_str(s):
    out = []
    for ch in s:
        o = ord(ch)
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "?":
            out.append("\\?")  # no trigraphs
        elif 0x20 <= o < 0x7F:
            out.append(ch)
        else:
            fail("non-ASCII or control character in %r" % s)
    return '"' + "".join(out) + '"'


def validate(doc):
    if doc.get("format") != "melange-net-sources-1":
        fail("format must be melange-net-sources-1")
    seen = set()
    for s in doc.get("sources", []):
        sid = s.get("id")
        where = "source %r" % sid
        if not isinstance(sid, str) or not ID_RE.match(sid):
            fail("%s: bad id" % where)
        if sid in seen:
            fail("%s: duplicate id" % where)
        seen.add(sid)
        unknown = set(s) - KNOWN
        if unknown:
            fail("%s: unknown fields %s" % (where, sorted(unknown)))
        for f in ("name", "attribution"):
            if not isinstance(s.get(f), str) or not 1 <= len(s[f]) <= 120:
                fail("%s: %s must be 1-120 characters" % (where, f))
        if not isinstance(s.get("host"), str) or not HOST_RE.match(s["host"]):
            fail("%s: host must be a plain lower-case host name" % where)
        internal = s.get("internal", False)
        if not isinstance(internal, bool):
            fail("%s: internal must be a boolean" % where)
        if "hostPattern" in s or "discover" in s:
            hp = s.get("hostPattern", "")
            if not internal:
                fail("%s: only an internal source may use hostPattern/discover" % where)
            if not (hp.startswith("*.") and HOST_RE.match(hp[2:])):
                fail("%s: hostPattern must be *.<host>" % where)
            if not HOST_RE.match(s.get("discover", "")) or not s["discover"].endswith(hp[1:]):
                fail("%s: discover must be a host under hostPattern" % where)
            if not s["host"].endswith(hp[1:]):
                fail("%s: host must match hostPattern" % where)
        paths = s.get("paths")
        if not isinstance(paths, list) or not 1 <= len(paths) <= 16 or not all(anchored(p) and p.startswith("^/") for p in paths):
            fail("%s: paths must be 1-16 patterns of the form ^/...$" % where)
        q = s.get("query", {})
        if not isinstance(q, dict) or len(q) > 24:
            fail("%s: query must be an object of at most 24 keys" % where)
        for k, p in q.items():
            if not PARAM_RE.match(k) or not anchored(p):
                fail("%s: query key %r needs a name [A-Za-z0-9_[]] and an anchored pattern" % (where, k))
        key = s.get("key")
        if key is not None:
            if set(key) != {"param", "pattern", "required"} or not PARAM_RE.match(key["param"]) or not anchored(key["pattern"]) \
                    or not isinstance(key["required"], bool):
                fail("%s: key must be {param, pattern (anchored), required}" % where)
            if key["param"] in q:
                fail("%s: the key parameter %r must not also be a query key" % (where, key["param"]))
        contact = s.get("contact", "")
        if contact not in ("", "sec"):
            fail("%s: contact must be \"sec\" or absent" % where)
        if contact == "sec" and not (s["host"] == "sec.gov" or s["host"].endswith(".sec.gov")):
            fail("%s: the SEC contact may only go to *.sec.gov" % where)
        rate = s.get("rate", {})
        if set(rate) - {"perMin", "burst", "perDay", "perDayKeyed"}:
            fail("%s: unknown rate fields" % where)
        if not (isinstance(rate.get("perMin"), int) and 1 <= rate["perMin"] <= 600):
            fail("%s: rate.perMin must be 1-600" % where)
        if not (isinstance(rate.get("burst"), int) and 1 <= rate["burst"] <= 16):
            fail("%s: rate.burst must be 1-16" % where)
        for f in ("perDay", "perDayKeyed"):
            if f in rate and not (isinstance(rate[f], int) and 1 <= rate[f] <= 100000):
                fail("%s: rate.%s must be 1-100000" % (where, f))
        if not (isinstance(s.get("maxBytes"), int) and 1024 <= s["maxBytes"] <= 8 * 1048576):
            fail("%s: maxBytes must be 1 KB-8 MB" % where)
        if not (isinstance(s.get("minTtl"), int) and 0 <= s["minTtl"] <= 86400):
            fail("%s: minTtl must be 0-86400 s" % where)
        if "timeoutSec" in s and not (isinstance(s["timeoutSec"], int) and 5 <= s["timeoutSec"] <= 60):
            fail("%s: timeoutSec must be 5-60 s" % where)
        dec = s.get("decode")
        if not isinstance(dec, list) or not dec or any(d not in DECODERS for d in dec) or len(set(dec)) != len(dec):
            fail("%s: decode must be a non-empty unique list of %s" % (where, sorted(DECODERS)))
        if s.get("risk") not in RISKS:
            fail("%s: risk must be low, medium or high" % where)
        if not isinstance(s.get("tos"), str) or not s["tos"].startswith("https://"):
            fail("%s: tos must be an https link" % where)
        if not isinstance(s.get("since"), str) or not re.match(r"^\d+\.\d+\.\d+$", s["since"]):
            fail("%s: since must be a version" % where)


def generate(doc, digest):
    lines = [
        "// Generated by scripts/gen_net_sources.py from src/netfeed/sources.json (sha256 %s, LF line ends). Do not edit." % digest,
        "// The netfeed source registry as constant data (netfeed/registry.h declares the types and the lookups).",
        "#pragma once",
        '#include "netfeed/registry_types.h"',
        "",
        "namespace melange::netfeed::table {",
        "inline constexpr const char kSourcesJsonSha256[] = %s;" % c_str(digest),
    ]
    rows = []
    for i, s in enumerate(doc["sources"]):
        lines.append("inline constexpr const char* const kPaths%d[] = {%s, nullptr};" % (i, ", ".join(c_str(p) for p in s["paths"])))
        q = s.get("query", {})
        items = "".join("{%s, %s}, " % (c_str(k), c_str(v)) for k, v in q.items())
        lines.append("inline constexpr QueryKey kQuery%d[] = {%s{nullptr, nullptr}};" % (i, items))
        key = s.get("key")
        rate = s["rate"]
        mask = 0
        for d in s["decode"]:
            mask |= DECODERS[d]
        rows.append(
            "    {%s, %s, %s, %s, %s,\n     kPaths%d, kQuery%d, %s, %s, %s, %s,\n     %d, %d, %d, %d, %du, %d, %du,\n     %s, %s, Risk::%s, %s, %s, %d},"
            % (c_str(s["id"]), c_str(s["name"]), c_str(s["host"]), c_str(s.get("hostPattern", "")), c_str(s.get("discover", "")),
               i, i,
               c_str(key["param"]) if key else "nullptr", c_str(key["pattern"]) if key else "nullptr",
               "true" if key and key["required"] else "false", c_str(s.get("contact", "")),
               rate["perMin"], rate["burst"], rate.get("perDay", 0), rate.get("perDayKeyed", 0), s["maxBytes"], s["minTtl"], mask,
               c_str(s["attribution"]), c_str(s["tos"]), RISKS[s["risk"]], c_str(s["since"]),
               "true" if s.get("internal", False) else "false", s.get("timeoutSec", 20)))
    lines.append("inline constexpr Source kSources[] = {")
    lines.extend(rows)
    lines.append("};")
    lines.append("inline constexpr int kSourceCount = %d;" % len(doc["sources"]))
    lines.append("}  // namespace melange::netfeed::table")
    lines.append("")
    return "\n".join(lines)


def public_doc(doc, digest):
    """The declarable sources, trimmed to what an author and a reviewer need (no path or query patterns)."""
    out = []
    for s in doc["sources"]:
        if s.get("internal", False):
            continue
        row = {"id": s["id"], "name": s["name"], "host": s["host"], "risk": s["risk"], "since": s["since"],
               "needsKey": bool(s.get("key") and s["key"]["required"]), "acceptsKey": bool(s.get("key")),
               "needsContact": s.get("contact", "") == "sec", "decode": s["decode"],
               "rate": s["rate"], "maxBytes": s["maxBytes"], "minTtl": s["minTtl"],
               "attribution": s["attribution"], "tos": s["tos"]}
        out.append(row)
    return {"format": "melange-net-sources-doc-1", "melange": "0.18.0", "registrySha256": digest,
            "note": "Generated by scripts/gen_net_sources.py from src/netfeed/sources.json. A plugin lists ids in spice.json "
                    "network.sources and never a host. risk high: off until each player enables it.",
            "sources": out}


def doc_text(doc, digest):
    return json.dumps(public_doc(doc, digest), indent=1, ensure_ascii=True) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true", help="exit 1 if sources_table.h is stale")
    args = ap.parse_args()
    raw = normalised_bytes(SRC)
    digest = hashlib.sha256(raw).hexdigest()
    doc = json.loads(raw.decode("utf-8"))
    validate(doc)
    text = generate(doc, digest)
    if args.check:
        try:
            current = normalised_bytes(OUT).decode("utf-8")
        except OSError:
            current = ""
        if current != text:
            fail("src/netfeed/sources_table.h is stale: run python scripts/gen_net_sources.py")
        try:
            current_doc = normalised_bytes(DOC_OUT).decode("utf-8")
        except OSError:
            current_doc = ""
        if current_doc != doc_text(doc, digest):
            fail("docs/net-sources.json is stale: run python scripts/gen_net_sources.py")
        print("sources_table.h and docs/net-sources.json are up to date (%d sources)" % len(doc["sources"]))
        return
    with open(DOC_OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write(doc_text(doc, digest))
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("wrote %s (%d sources, sha256 %s)" % (os.path.relpath(OUT, ROOT), len(doc["sources"]), digest))


if __name__ == "__main__":
    main()
