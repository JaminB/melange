# t8raw.py: every instruction that names a static address in a range (operand text) plus raw 4-byte hits in the image
# that no decoded instruction covers. usage: t8raw.py lo hi [lo hi ...]   (hex, hi exclusive)
import struct
import sys

from t8lib import Db


def scan(db, lo, hi):
    out = []
    seen = set()
    for a in db.order:
        f = db.fns[a]
        for t in f.ins:
            if '0x9' not in t[3] and '0x8' not in t[3]:
                continue
            for tok in t[3].replace('[', ' ').replace(']', ' ').replace(',', ' ').split():
                if tok.startswith('0x'):
                    try:
                        v = int(tok, 16)
                    except ValueError:
                        continue
                    if lo <= v < hi:
                        out.append((v, t[0], a, '%s %s' % (t[2], t[3])))
                        for k in range(t[1]):
                            seen.add(t[0] + k)
    raw = []
    d = db.img.data
    for name, va, vs, ra, rs, ch in db.img.secs:
        blob = d[ra:ra + rs]
        for v in range(lo, hi):
            p = blob.find(struct.pack('<I', v))
            while p >= 0:
                if va + p not in seen:
                    raw.append((v, va + p, name))
                p = blob.find(struct.pack('<I', v), p + 1)
    return sorted(out), sorted(raw)


if __name__ == '__main__':
    db = Db()
    args = [int(x, 16) for x in sys.argv[1:]]
    for lo, hi in zip(args[::2], args[1::2]):
        out, raw = scan(db, lo, hi)
        print('## %x..%x: %d instructions, %d raw hits outside them' % (lo, hi, len(out), len(raw)))
        for v, at, fn, txt in out:
            print('   %x  %x in %x  %s' % (v, at, fn, txt))
        for v, at, sec in raw:
            f = db.fof(at)
            print('   %x  raw @%x (%s)%s' % (v, at, sec, ' inside fn %x' % f.addr if f else ''))
