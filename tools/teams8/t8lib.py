# t8lib.py: shared loader for the 8-team RE sweeps (Melange 0.21, task re-t8) over WormsMayhem.exe build #1077.
#
# Inputs (the same as tools/w32): the exe ($MELANGE_EXE, or ../melange-private/re/WormsMayhem.exe next to the repo) and
# Ghidra's function list re/out/functions.tsv (addr, name, namespace, size, callers, callees).
# Every function is disassembled once with capstone and cached in the system temp dir (never in the repo).
#
#   python tools/teams8/t8lib.py 50bf65:6        print 6 instructions around an address
import bisect
import hashlib
import os
import pickle
import struct
import sys
import tempfile

import capstone

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(HERE, 'out')
PAD = bytes([0xcc, 0x00, 0x90])


def re_dir():
    return os.environ.get('MELANGE_RE') or os.path.join(os.path.dirname(REPO), 'melange-private', 're')


class Image:
    def __init__(self, path=None):
        self.path = path or os.environ.get('MELANGE_EXE') or os.path.join(re_dir(), 'WormsMayhem.exe')
        self.data = open(self.path, 'rb').read()
        self.sha1 = hashlib.sha1(self.data).hexdigest()
        d = self.data
        pe = struct.unpack_from('<I', d, 0x3c)[0]
        nsec = struct.unpack_from('<H', d, pe + 6)[0]
        osz = struct.unpack_from('<H', d, pe + 20)[0]
        self.base = struct.unpack_from('<I', d, pe + 24 + 28)[0]
        self.secs = []
        for i in range(nsec):
            o = pe + 24 + osz + 40 * i
            name = d[o:o + 8].rstrip(b'\0').decode('latin-1')
            vs, va, rs, ra = struct.unpack_from('<IIII', d, o + 8)
            ch = struct.unpack_from('<I', d, o + 36)[0]
            self.secs.append((name, va + self.base, vs, ra, rs, ch))

    def off(self, v):
        for _, va, vs, ra, rs, _ in self.secs:
            if va <= v < va + rs:
                return ra + v - va
        return None

    def rd(self, a, n):
        o = self.off(a)
        if o is None:
            return b''
        return self.data[o:o + n]

    def u32(self, a):
        b = self.rd(a, 4)
        return struct.unpack('<I', b)[0] if len(b) == 4 else None

    def cstr(self, a, limit=200):
        b = self.rd(a, limit)
        if not b:
            return None
        s = b.split(b'\0')[0]
        if len(s) < 3 or any(c < 0x20 or c > 0x7e for c in s):
            return None
        return s.decode('latin-1')

    def is_code(self, a):
        for _, va, vs, ra, rs, ch in self.secs:
            if va <= a < va + min(vs, rs):
                return bool(ch & 0x20000000)
        return False


class Fn:
    __slots__ = ('addr', 'size', 'name', 'callers', 'callees', 'ins')

    def __init__(self, addr, size, name, callers, callees):
        self.addr, self.size, self.name, self.callers, self.callees = addr, size, name, callers, callees
        self.ins = None  # list of (addr, size, mnemonic, op_str, bytes)


def _hexlist(s):
    return [int(x, 16) for x in s.split(',') if x and ':' not in x]


class Db:
    """Functions by address, each with its instruction list; fof(a) = the function that holds address a."""

    def __init__(self, exe=None):
        self.img = Image(exe)
        self.fns = {}
        fn = os.path.join(re_dir(), 'out', 'functions.tsv')
        for line in open(fn):
            p = line.rstrip('\n').split('\t')
            try:
                a, n = int(p[0], 16), int(p[3])
            except (ValueError, IndexError):
                continue
            self.fns[a] = Fn(a, n, p[1], _hexlist(p[4]) if len(p) > 4 else [], _hexlist(p[5]) if len(p) > 5 else [])
        # Code outside Ghidra's functions (static initialisers, EH funclets, library code it never reached: about 10 %
        # of .text) is added as pseudo-functions 'gap_<addr>', decoded linearly, so no sweep skips it. Jump tables
        # decode as garbage there, which is harmless for the sweeps.
        self.gaps = []
        for name, va, vs, ra, rs, ch in self.img.secs:
            if not ch & 0x20000000:
                continue
            end = va + min(vs, rs)
            cur = va
            for a in sorted(self.fns) + [end]:
                if a < va or a > end:
                    continue
                if a > cur:
                    blob = self.img.rd(cur, a - cur)
                    lead = len(blob) - len(blob.lstrip(PAD))
                    body = blob.strip(PAD)
                    if body:
                        self.gaps.append((cur + lead, len(body)))
                if a in self.fns:
                    cur = max(cur, a + self.fns[a].size)
        for a, n in self.gaps:
            self.fns[a] = Fn(a, n, 'gap_%x' % a, [], [])
        self.order = sorted(self.fns)
        cache = os.path.join(tempfile.gettempdir(), 't8lib2-%s.pkl' % self.img.sha1[:12])
        if os.path.exists(cache):
            blob = pickle.load(open(cache, 'rb'))
        else:
            md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
            md.skipdata = True
            blob = {}
            for a in self.order:
                f = self.fns[a]
                code = self.img.rd(a, f.size)
                out = []
                for (addr, size, mn, op) in md.disasm_lite(code, a):
                    out.append((addr, size, mn, op, code[addr - a:addr - a + size]))
                blob[a] = out
            pickle.dump(blob, open(cache, 'wb'))
        for a, l in blob.items():
            self.fns[a].ins = l

    def fof(self, a):
        k = bisect.bisect_right(self.order, a) - 1
        if k >= 0:
            f = self.fns[self.order[k]]
            if f.addr <= a < f.addr + max(f.size, 1):
                return f
        return None

    def at(self, a):
        """(function, index of the instruction at a) or (function, -1)."""
        f = self.fof(a)
        if not f:
            return None, -1
        for k, t in enumerate(f.ins):
            if t[0] == a:
                return f, k
        return f, -1

    def ctx(self, a, before=8, after=8):
        f, k = self.at(a)
        if k < 0:
            return []
        return f.ins[max(0, k - before):k + after + 1]

    def fmt(self, t, mark=None):
        note = ''
        for tok in t[3].replace('[', ' ').replace(']', ' ').replace(',', ' ').split():
            if tok.startswith('0x'):
                try:
                    v = int(tok, 16)
                except ValueError:
                    continue
                if 0x800000 <= v < 0xa00000:
                    c = self.img.cstr(v)
                    if c:
                        note = '   ; "%s"' % c[:70]
        return '%s%x  %-7s %s%s' % ('>' if mark == t[0] else ' ', t[0], t[2], t[3], note)


def header(db, title):
    return ['# %s' % title,
            '# WormsMayhem.exe sha1 %s (#1077), functions.tsv %d functions + %d gap regions (%d bytes) decoded linearly'
            % (db.img.sha1, len(db.fns) - len(db.gaps), len(db.gaps), sum(n for _, n in db.gaps)), '']


if __name__ == '__main__':
    db = Db()
    for arg in sys.argv[1:]:
        a = int(arg.split(':')[0], 16)
        n = int(arg.split(':')[1]) if ':' in arg else 14
        f = db.fof(a)
        print('== %x in %x (%s, %d bytes)' % (a, f.addr if f else 0, f.name if f else '?', f.size if f else 0))
        for t in db.ctx(a, n, n):
            print(db.fmt(t, a))
