#!/usr/bin/env python3
"""Pins the published media-v2 into src/media/pack_manifest.h (the follow-up after the owner pushes the tag media-v2).

It runs only after the media-pack workflow has published the release media-v2 (melange-media-2.zip and
media-v2-helper.zip). It:
  1. downloads both zips with `gh release download media-v2` (or takes local copies with --zip/--helper-zip);
  2. runs scripts/gen-media-manifest.py on them (the same checks melange.asi applies, and the helper zip cross-checked
     against the full zip), writing the generated files to a temporary folder, never over the real header;
  3. checks that the reused libmpv-2.dll and deno.exe are byte-identical to the frozen media-v1 table (namespace v1);
  4. when the release carries pack_v2_values.txt (the workflow uploads it), checks that CI computed the same values;
  5. replaces the body of `namespace v2 { ... }` in src/media/pack_manifest.h with those values (kPublished = true) and
     leaves everything else in the header as it is.

Usage (from the repo root):
    py -3 scripts/pin-media-v2.py                     # download with gh, pin, print a summary
    py -3 scripts/pin-media-v2.py --check             # the same checks, but write nothing (exit 1 if not pinned yet)
    py -3 scripts/pin-media-v2.py --zip melange-media-2.zip --helper-zip media-v2-helper.zip [--values pack_v2_values.txt]
Then rebuild, run the media selftest, and commit src/media/pack_manifest.h. Standard library only (plus gh to download).
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile

REPO = "JaminB/melange"
TAG = "media-v2"
BASE = f"https://github.com/{REPO}/releases/download/{TAG}/"
ZIP = "melange-media-2.zip"
HELPER = "media-v2-helper.zip"
VALUES = "pack_v2_values.txt"
REUSE = ("libmpv-2.dll", "deno.exe")
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HEADER = os.path.join(ROOT, "src", "media", "pack_manifest.h")
GEN = os.path.join(ROOT, "scripts", "gen-media-manifest.py")

V2_OPEN = "namespace v2 {\n"
V2_CLOSE = "}  // namespace v2"
V1 = re.compile(r"namespace v1 \{(.*?)\}  // namespace v1", re.S)
ROW = re.compile(r'\{"([^"]+)", (\d+)ull, "([0-9a-f]{64})"\}')
# The comment block right above `namespace v2 {` while it holds placeholders.
PLACEHOLDER_NOTE = re.compile(r"// media-v2: the protocol 2 helper beside the same libmpv and deno\. PLACEHOLDERS.*?\n(?=namespace v2 \{)", re.S)
PINNED_NOTE = ("// media-v2: the protocol 2 helper beside the same libmpv and deno, pinned from the published release media-v2 by\n"
               "// scripts/pin-media-v2.py (gen-media-manifest.py --v2-out values). libmpv and deno are reused from the media-v1 folder.\n")


def fail(msg):
    sys.exit(f"pin-media-v2: {msg}")


def norm(text):
    return text.replace("\r\n", "\n")


def download(dest):
    gh = shutil.which("gh") or shutil.which("gh.exe")
    if not gh:
        fail("gh is not on PATH: install the GitHub CLI or pass --zip and --helper-zip")
    names = [ZIP, HELPER, VALUES]
    cmd = [gh, "release", "download", TAG, "-R", REPO, "-D", dest, "--clobber"]
    for n in names:
        cmd += ["-p", n]
    r = subprocess.run(cmd)
    if r.returncode:
        fail(f"gh release download {TAG} failed ({r.returncode}); has the owner published {TAG}?")
    got = {n: os.path.join(dest, n) for n in names if os.path.exists(os.path.join(dest, n))}
    for n in (ZIP, HELPER):
        if n not in got:
            fail(f"the release {TAG} has no {n}")
    return got[ZIP], got[HELPER], got.get(VALUES)


def values_body(text):
    """The `namespace v2` body from gen-media-manifest.py --v2-out (its first comment line dropped)."""
    lines = norm(text).split("\n")
    if lines and lines[0].startswith("//"):
        lines = lines[1:]
    body = "\n".join(lines).strip("\n") + "\n"
    if "inline constexpr bool kPublished = true;" not in body:
        fail("the generated values do not set kPublished = true")
    return body


def v1_rows(header):
    m = V1.search(header)
    if not m:
        fail("pack_manifest.h has no namespace v1 table")
    return {p: (int(s), h) for p, s, h in ROW.findall(m.group(1))}


def splice(header, body):
    a = header.find(V2_OPEN)
    b = header.find(V2_CLOSE)
    if a < 0 or b < 0 or b < a or header.count(V2_OPEN) != 1:
        fail("pack_manifest.h: cannot find exactly one `namespace v2 { ... }  // namespace v2` block")
    out = header[: a + len(V2_OPEN)] + body + header[b:]
    return PLACEHOLDER_NOTE.sub(PINNED_NOTE, out, count=1)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--zip", help=f"a local {ZIP} (default: download the release {TAG} with gh)")
    ap.add_argument("--helper-zip", help=f"a local {HELPER}")
    ap.add_argument("--values", help=f"the release's {VALUES}, compared with the values computed here")
    ap.add_argument("--header", default=HEADER, help="the header to pin (default src/media/pack_manifest.h)")
    ap.add_argument("--check", action="store_true", help="check only: exit 0 when the header already holds these values")
    a = ap.parse_args()
    if bool(a.zip) != bool(a.helper_zip):
        fail("pass both --zip and --helper-zip, or neither")

    tmp = tempfile.mkdtemp(prefix="pin-media-v2-")
    try:
        if a.zip:
            zip_path, helper_path, values_path = a.zip, a.helper_zip, a.values
        else:
            zip_path, helper_path, values_path = download(tmp)
            values_path = a.values or values_path
        v2_out = os.path.join(tmp, "v2.txt")
        gen = [sys.executable, GEN, "--zip", zip_path, "--url", BASE + ZIP, "--out", os.path.join(tmp, "unused_manifest.h"),
               "--helper-zip", helper_path, "--helper-url", BASE + HELPER, "--reuse-from", "1", "--reuse", ",".join(REUSE),
               "--v2-out", v2_out]
        r = subprocess.run(gen)
        if r.returncode:
            fail("gen-media-manifest.py refused the zips")
        with open(v2_out, encoding="utf-8") as f:
            body = values_body(f.read())
        if 'inline constexpr const char kVersion[] = "2";' not in body:
            fail("the zip's pack.json is not version 2")

        with open(a.header, encoding="utf-8", newline="") as f:
            raw = f.read()
        header = norm(raw)
        old = v1_rows(header)
        new = {p: (int(s), h) for p, s, h in ROW.findall(body)}
        for name in REUSE:
            if name not in new:
                fail(f"media-v2 has no {name}")
            if old.get(name) != new[name]:
                fail(f"{name} differs from media-v1's ({old.get(name)} vs {new[name]}): it cannot be reused")

        if values_path:
            with open(values_path, encoding="utf-8") as f:
                ci = values_body(f.read())
            if ci != body:
                fail(f"{values_path} (CI's values) differs from the values computed from the zips")
            print(f"CI's {os.path.basename(values_path)} matches")
        else:
            print(f"no {VALUES} to compare (the release has none, or local zips were given without --values)")

        pinned = splice(header, body)
        if a.check:
            if pinned == header:
                print(f"{a.header} already pins these media-v2 values")
                return
            fail(f"{a.header} does not pin these media-v2 values yet (run without --check)")
        nl = "\r\n" if "\r\n" in raw else "\n"
        with open(a.header, "w", encoding="utf-8", newline="") as f:
            f.write(pinned.replace("\n", nl))
        print(f"pinned media-v2 into {a.header}: {len(new)} files; reused {', '.join(REUSE)} match media-v1")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
