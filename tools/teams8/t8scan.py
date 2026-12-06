# t8scan.py: the structural scans of the 8-team sweep (task re-t8) that a data-flow pass cannot see: unrolled loops,
# arrays of 4 objects, the GameInitData readers and the x4 resource names. Writes tools/teams8/out/t8scan.txt.
#
#   A  team/alliance accessor calls with a CONSTANT index (an unrolled loop shows as calls with 0, 1, 2, 3)
#   B  eh vector constructor / destructor iterators (0x6fe913 / 0x6fe8b0) over exactly 4 elements: arrays of 4 objects
#      inside classes and on the stack (the per-team and per-alliance std::vector arrays of the WormManager are here)
#   C  GameInitData readers: every function that checks GameInitData::c_class (0x969228 or its assert strings), with
#      the team-block offsets it reads, and whether it reads NumberOfTeams (+0x14)
#   D  code references to the resource names that exist once per team (Team00..03, Team0..3, Team%d, Inventory%d...)
#   E  the AI team arrays (asserts "uTeamIndex < 10"): compare sites against 10
#   F  functions that reference a 4-entry jump table right after a compare with 3 (all 4-case switches, any selector)
import collections
import os
import re
import struct

from t8lib import Db, OUT, header

TEAM_ACC = {0x50bf60: 0, 0x50bff0: 0, 0x50c0d0: 0, 0x50c160: 0, 0x50c520: 0, 0x50c5b0: 0, 0x50cae0: 1, 0x50cb90: 0,
            0x50c690: 0, 0x50c720: 0}
GID_CLASS = 0x969228
GID_STRS = (0x8297c0, 0x8290c8, 0x8365e0)
# GameInitData (0x190): the per-team fields, by block (melange-private gamestate-m3.md appendix A)
GID_BLOCKS = ((0x2c, 0x90), (0x94, 0xf0), (0xf0, 0x148), (0x148, 0x18c))
NUM = r'(?:0x[0-9a-f]+|\d+)'


def pushes_before(f, i, n=7):
    out = []
    j = i - 1
    while j >= 0 and len(out) < n and f.ins[j][2] != 'call':
        if f.ins[j][2] == 'push':
            out.append(f.ins[j])
        elif f.ins[j][2] in ('jmp', 'ret') or f.ins[j][2].startswith('j'):
            break
        j -= 1
    return out


def main():
    db = Db()
    img = db.img
    L = header(db, 't8scan: structural scans (tools/teams8/t8scan.py)')

    # ---- A
    L.append('## A. accessor calls with a constant index')
    for a in db.order:
        f = db.fns[a]
        rows = []
        for i, t in enumerate(f.ins):
            if t[2] == 'call' and t[3].startswith('0x') and int(t[3], 16) in TEAM_ACC:
                tgt = int(t[3], 16)
                ps = pushes_before(f, i)
                pos = TEAM_ACC[tgt]
                if len(ps) > pos and re.fullmatch(NUM, ps[pos][3]):
                    rows.append('   %x  call %x(%s)' % (t[0], tgt, ps[pos][3]))
        if rows:
            L.append('== %x (%d bytes)' % (a, f.size))
            L += rows

    # ---- B
    L.append('')
    L.append('## B. vector iterators over 4 elements (ptr, element size, count)')
    for a in db.order:
        f = db.fns[a]
        rows = []
        for i, t in enumerate(f.ins):
            if t[2] == 'call' and t[3] in ('0x6fe913', '0x6fe8b0'):
                ps = pushes_before(f, i)
                if len(ps) >= 3 and ps[2][3] == '4':
                    # the pointer: the nearest lea/mov that set the pushed register
                    ptr = ps[0][3]
                    for u in reversed(f.ins[max(0, i - 12):i]):
                        if u[2] in ('lea', 'mov') and u[3].startswith(ptr + ','):
                            ptr = u[3].split(',', 1)[1].strip()
                            break
                    rows.append('   %x  %s  size %s x4  ptr %s  fn %s' % (
                        t[0], 'ctor' if t[3] == '0x6fe913' else 'dtor', ps[1][3], ptr, ps[3][3] if len(ps) > 3 else '?'))
        if rows:
            L.append('== %x (%d bytes)' % (a, f.size))
            L += rows

    # ---- C
    L.append('')
    L.append('## C. GameInitData readers (class 0x969228 / assert strings): offsets inside the team blocks')
    keys = ['0x%x' % GID_CLASS] + ['0x%x' % s for s in GID_STRS]
    n = 0
    for a in db.order:
        f = db.fns[a]
        if not any(k in t[3] for t in f.ins for k in keys):
            continue
        n += 1
        offs = collections.Counter()
        nt = []
        for t in f.ins:
            for m in re.finditer(r'\[(e[a-z]{2}) \+ (0x[0-9a-f]+)\]', t[3]):
                if m.group(1) in ('esp', 'ebp'):
                    continue
                d = int(m.group(2), 16)
                if d == 0x14 and t[2] in ('mov', 'cmp') and 'dword' in t[3]:
                    nt.append(t[0])
                for k, (lo, hi) in enumerate(GID_BLOCKS):
                    if lo <= d < hi:
                        offs[(k, d)] += 1
                if 0x18c <= d <= 0x18f:
                    offs[(4, d)] += 1
                if 0x18 <= d <= 0x28 and t[2] in ('mov', 'cmp', 'lea'):
                    offs[(5, d)] += 1
        blocks = sorted({k for k, _ in offs if k < 4})
        L.append('== %x (%d bytes)  team blocks read: %s%s%s' % (
            a, f.size, ''.join('T%d ' % (k + 1) for k in blocks) or '- ',
            ' IsLocal' if any(k == 4 for k, _ in offs) else '',
            ' Ally/+0x18..0x28' if any(k == 5 for k, _ in offs) else ''))
        if offs:
            L.append('   offsets: %s' % ' '.join('+%x' % d for _, d in sorted(offs)))
        if nt:
            L.append('   +0x14 loads/compares (NumberOfTeams candidates): %s' % ' '.join('%x' % x for x in nt[:12]))
    L.append('# %d functions' % n)

    # ---- D
    L.append('')
    L.append('## D. code references to per-team resource names')
    pat = re.compile(rb'(Team0?[0-4](?![0-9])|Team%|Inventory%d|Inventory[0-3]\.|Alliance%|TEAMBASE|Team [1-4]$|PodiumPosition|TeamInfo0|%\.2d|DestructionTeamDied|HandicapAllies)')
    strs = {}
    data = img.data
    for m in re.finditer(rb'[\x20-\x7e]{5,}', data):
        s = m.group()
        if pat.search(s):
            for name, va, vs, ra, rs, ch in img.secs:
                if ra <= m.start() < ra + rs:
                    strs[va + m.start() - ra] = s.decode('latin-1')
    refs = collections.defaultdict(list)
    for a in db.order:
        f = db.fns[a]
        for t in f.ins:
            for tok in re.findall(r'0x[0-9a-f]{6}', t[3]):
                v = int(tok, 16)
                if v in strs:
                    refs[v].append((a, t[0]))
    # pointers to these strings in data (tables)
    tabs = collections.defaultdict(list)
    for name, va, vs, ra, rs, ch in img.secs:
        if ch & 0x20000000:
            continue
        blob = data[ra:ra + rs]
        for o in range(0, len(blob) - 3, 4):
            v = struct.unpack_from('<I', blob, o)[0]
            if v in strs:
                tabs[v].append(va + o)
    for v in sorted(strs):
        L.append('%x "%s"  code: %s%s' % (v, strs[v][:60], ' '.join('%x@%x' % (fa, at) for fa, at in refs[v]) or '-',
                                         ('  data ptr: ' + ' '.join('%x' % x for x in tabs[v])) if tabs[v] else ''))

    # ---- E
    L.append('')
    L.append('## E. compares against 10 next to the AI "uTeamIndex < 10" asserts')
    for a in db.order:
        f = db.fns[a]
        if any(('0x824628' in t[3] or '0x8247bc' in t[3] or '0x824798' in t[3]) for t in f.ins):
            L.append('== %x (%d bytes)' % (a, f.size))
            for t in f.ins:
                if t[2] == 'cmp' and re.search(r', (0xa|0x64)$', t[3]):
                    L.append('   ' + db.fmt(t).strip())
                if re.search(r'\*[1248] \+ 0x9[0-9a-f]{5}\]', t[3]) or re.search(r'\[e.. \+ 0x9[0-9a-f]{5}\]', t[3]):
                    L.append('   ' + db.fmt(t).strip())

    # ---- F
    L.append('')
    L.append('## F. every 4-case jump table (cmp r,3; ja; jmp [r*4+table]) and its selector')
    n = 0
    for a in db.order:
        f = db.fns[a]
        for i, t in enumerate(f.ins):
            if t[2] == 'jmp' and re.fullmatch(r'dword ptr \[(e..)\*4 \+ 0x[0-9a-f]+\]', t[3]) and i >= 2:
                c = f.ins[i - 2]
                if c[2] == 'cmp' and c[3].endswith(', 3') and f.ins[i - 1][2] == 'ja':
                    sel = ''
                    for u in reversed(f.ins[max(0, i - 8):i - 2]):
                        if u[3].startswith(c[3].split(',')[0] + ',') or (u[2] == 'call'):
                            sel = '%s %s' % (u[2], u[3])
                            break
                    n += 1
                    L.append('%x in %x  %s   <- %s' % (t[0], a, t[3], sel))
    L.append('# %d switches' % n)

    # ---- G
    L.append('')
    L.append('## G. count-down loops of 3 or 4 (mov r,N ... dec r / sub r,1; jne back)')
    L.append('#    * = the function is team-tagged (calls a team accessor, reads worm+0x127 or checks GameInitData)')
    accs = set(TEAM_ACC)
    n = 0
    for a in db.order:
        f = db.fns[a]
        tagged = any((t[2] == 'call' and t[3].startswith('0x') and int(t[3], 16) in accs) or '+ 0x127]' in t[3]
                     or ('0x%x' % GID_CLASS) in t[3] for t in f.ins)
        idx = {t[0]: i for i, t in enumerate(f.ins)}
        for i, t in enumerate(f.ins):
            if t[2] in ('jne', 'jg', 'ja', 'jns', 'jge') and t[3].startswith('0x') and i >= 1:
                tgt = int(t[3], 16)
                if tgt > t[0] or tgt not in idx:
                    continue
                # a decrement of one register anywhere in the loop body (the bottom form 'dec r; jne' and the top
                # form 'head: dec r ... test r,r; ja head')
                body = f.ins[idx[tgt]:i]
                if len(body) > 120:
                    continue
                regs = []
                for p in body:
                    m = re.fullmatch(r'(e..|[a-d]l)(?:, 1)?', p[3]) if p[2] in ('dec', 'sub') else None
                    if m and not (p[2] == 'sub' and not p[3].endswith(', 1')) and m.group(1) not in ('esp',):
                        regs.append((m.group(1), p))
                for r, p in regs:
                    # the initial value: the nearest 'mov r, imm' before the loop head
                    for u in reversed(f.ins[max(0, idx[tgt] - 12):idx[tgt]]):
                        if u[2] == 'mov' and u[3].startswith(r + ', '):
                            if u[3] in (r + ', 4', r + ', 3'):
                                n += 1
                                L.append('%s %x in %x  %s %s ... %x %s %s; %x %s back to %x' % (
                                    '*' if tagged else ' ', u[0], a, u[2], u[3], p[0], p[2], p[3], t[0], t[2], tgt))
                            break
    L.append('# %d count-down loops' % n)

    # ---- H
    L.append('')
    L.append('## H. every count-up loop bounded by 3 or 4 in the whole image (cmp x,4; jb/jl/jne back - cmp x,3; jbe/jle back)')
    L.append('#    with what the loop body touches: accessor calls, indexed operands, strings')
    n = 0
    for a in db.order:
        f = db.fns[a]
        if f.name.startswith('gap_'):
            continue
        idx = {t[0]: i for i, t in enumerate(f.ins)}
        for i, t in enumerate(f.ins[:-1]):
            if t[2] != 'cmp' or not re.search(r', (4|3)$', t[3]) or t[3].startswith('dword ptr [0x'):
                continue
            j = f.ins[i + 1]
            if not (j[2].startswith('j') and j[3].startswith('0x')):
                continue
            tgt = int(j[3], 16)
            if tgt > t[0] or tgt not in idx:
                continue
            v = int(t[3].rsplit(',', 1)[1])
            if not ((v == 4 and j[2] in ('jb', 'jl', 'jne')) or (v == 3 and j[2] in ('jbe', 'jle', 'jb', 'jl'))):
                continue
            body = f.ins[idx[tgt]:i]
            notes = []
            for u in body:
                if u[2] == 'call' and u[3].startswith('0x') and int(u[3], 16) in TEAM_ACC:
                    notes.append('acc %s' % u[3][2:])
                m = re.search(r'\[[^\]]*\*[1248][^\]]*\]|\[e.. \+ e.. \+ 0x[0-9a-f]+\]', u[3])
                if m and 'esp' in m.group(0):
                    notes.append('stack' + m.group(0).replace(' ', ''))
                elif m:
                    notes.append(m.group(0).replace(' ', ''))
                for tok in re.findall(r'0x8[0-9a-f]{5}', u[3]):
                    c = img.cstr(int(tok, 16))
                    if c and not c.startswith(('E:', 'e:', 'Required', '.')) and len(c) > 4:
                        notes.append('"%s"' % c[:28])
            seen = []
            for x in notes:
                if x not in seen:
                    seen.append(x)
            n += 1
            L.append('%x in %x  cmp %s; %s  (%d insns)  %s' % (t[0], a, t[3], j[2], len(body), ' '.join(seen[:7])))
    L.append('# %d loops' % n)
    open(os.path.join(OUT, 't8scan.txt'), 'w', newline='\n').write('\n'.join(L) + '\n')
    print('wrote', len(L), 'lines')


if __name__ == '__main__':
    main()
