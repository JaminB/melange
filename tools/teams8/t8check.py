# t8check.py: checks tools/teams8/t8sites.tsv against the exe and against sweep-teams8's lists.
#   - every address is an instruction boundary inside a known function (or a function start)
#   - every one of the 30 loops (sweep-teams8 1.5) and 53 compares (its appendix) is classified exactly once
#   - L and C rows are compares against 3 or 4
# Writes out/t8sites.txt (each site with its instruction) and prints the counts. Exit code 1 on any error.
import collections
import os
import re
import sys

from t8lib import Db, HERE, OUT, header

LOOPS = """4ebfd2 4f524d 4f52a9 4f5fca 4f6115 4f61b5 59b0ff 5b40d7 5b4579 5b54d1 5b557a 5b55da 5d63d6 5d66a9 5e98a8 5e99a6
5e99b1 5e9ac7 5e9b1a 5e9c0d 5ea306 5ea311 5eae93 61e7f3 62ff0e 70651e 708fb6 7b8be1 7b8c49 7b8cc8""".split()
CMPS = """493dda 4cb1e8 4fc096 55a450 58efa5 59035d 597fd9 5985e4 5988f5 5aa3e1 5aa4b2 5abac0 5abad4 5abd35 5abdce 5ad827
5b3e75 5b4673 5b46b6 5b50b8 5b54fb 5b5596 5c8581 5c8871 5ca383 5ca4aa 5ca7fb 5ca8af 5e0c5a 5e7c43 5e982b 5e9a43 5e9f9b
5eb6b7 5f697f 5f7e37 5f808c 5fde6e 600b95 600f08 603797 61358d 6135ac 618760 61877e 6188ff 618aed 61b5dc 61e10e 62fe3d
635181 706523 7b8c2c""".split()
CLASSES = {'BOUND', 'ASSERT', 'SWITCH', 'ARRAY', 'STORAGE', 'ALLIANCE', 'HUD', 'GID', 'NET', 'OTHER'}
ACTS = {'S', 'R', 'B', 'H', 'G', 'KEEP', 'NONE'}


def main():
    db = Db()
    errs, rows, seen = [], [], set()
    for ln, line in enumerate(open(os.path.join(HERE, 't8sites.tsv'), encoding='utf-8'), 1):
        if line.startswith('#') or not line.strip():
            continue
        p = line.rstrip('\n').split('\t')
        if len(p) != 7:
            errs.append('line %d: %d fields' % (ln, len(p)))
            continue
        a = int(p[0], 16)
        if a in seen:
            errs.append('%x: listed twice' % a)
        seen.add(a)
        if p[2] not in CLASSES or p[3] not in ACTS or p[1] not in 'LCN' or p[4] not in 'Yn':
            errs.append('%x: bad class/act/src/must' % a)
        f, k = db.at(a)
        if not f or k < 0:
            errs.append('%x: not an instruction boundary' % a)
            continue
        t = f.ins[k]
        if p[1] in 'LC' and not (t[2] == 'cmp' and re.search(r', (3|4)$', t[3])):
            errs.append('%x: %s %s is not a compare against 3 or 4' % (a, t[2], t[3]))
        if p[4] == 'Y' and p[3] == 'NONE':
            errs.append('%x: a MUST site with no action' % a)
        rows.append((a, f.addr, p, '%s %s' % (t[2], t[3])))
    for name, lst, src in (('loop', LOOPS, 'L'), ('compare', CMPS, 'C')):
        want = set(int(x, 16) for x in lst)
        have = set(r[0] for r in rows if r[2][1] == src)
        for a in sorted(want - have):
            errs.append('%x: sweep %s not classified' % (a, name))
        for a in sorted(have - want):
            errs.append('%x: marked %s but not in the sweep list' % (a, src))
    L = header(db, 't8sites: the classified site list, with the instruction at each address')
    L.append('addr\tfn\tsrc\tclass\tact\tmust\tset\tinsn\tnote')
    for a, fa, p, ins in sorted(rows):
        L.append('%x\t%x\t%s\t%s\t%s\t%s\t%s\t%s\t%s' % (a, fa, p[1], p[2], p[3], p[4], p[5], ins, p[6]))
    L.append('')
    for title, key in (('by src', 1), ('by class', 2), ('by act', 3), ('by set', 5)):
        c = collections.Counter(r[2][key] for r in rows)
        L.append('# %s: %s' % (title, ', '.join('%s %d' % kv for kv in sorted(c.items()))))
    must = [r for r in rows if r[2][4] == 'Y']
    c = collections.Counter(r[2][3] for r in must)
    L.append('# MUST sites: %d (%s)' % (len(must), ', '.join('%s %d' % kv for kv in sorted(c.items()))))
    open(os.path.join(OUT, 't8sites.txt'), 'w', newline='\n', encoding='utf-8').write('\n'.join(L) + '\n')
    for x in L[-5:]:
        print(x)
    for e in errs:
        print('ERROR', e)
    print('%d sites, %d errors' % (len(rows), len(errs)))
    return 1 if errs else 0


if __name__ == '__main__':
    sys.exit(main())
