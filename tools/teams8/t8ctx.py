# t8ctx.py: print a loop body (back-edge target .. compare) or a forward compare's context. usage: t8ctx.py L:addr F:addr ...
import sys
from t8lib import Db

db = Db()
for arg in sys.argv[1:]:
    kind, a = arg.split(':')
    a = int(a, 16)
    f, k = db.at(a)
    print('== %s %x in %x (%d bytes, %d callers)' % (kind, a, f.addr, f.size, len(f.callers)))
    if kind == 'L':
        j = f.ins[k + 1]
        tgt = int(j[3], 16)
        k0 = next(i for i, t in enumerate(f.ins) if t[0] >= tgt)
        body = f.ins[max(0, k0 - 6):k + 4]
        if len(body) > 70:
            body = body[:36] + [None] + body[-22:]
        for t in body:
            print(db.fmt(t, a) if t else '   ...')
    else:
        for t in db.ctx(a, 12, 9):
            print(db.fmt(t, a))
