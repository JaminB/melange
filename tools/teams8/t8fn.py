# t8fn.py: print whole functions. usage: t8fn.py addr[:from[:to]] ...
import sys
from t8lib import Db
db = Db()
for arg in sys.argv[1:]:
    p = arg.split(':')
    f = db.fof(int(p[0], 16))
    lo = int(p[1], 16) if len(p) > 1 else 0
    hi = int(p[2], 16) if len(p) > 2 else 0xffffffff
    print('== %x (%d bytes) callers: %s' % (f.addr, f.size, ' '.join('%x' % c for c in f.callers[:24])))
    for t in f.ins:
        if lo <= t[0] <= hi:
            print(db.fmt(t))
