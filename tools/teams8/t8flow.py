# t8flow.py: the 8-team data-flow sweep over every function of WormsMayhem.exe #1077 (task re-t8; the team-index twin
# of the 32-worm spike's q4flow.py, docs/w32-re.md Q4.4).
#
# A value known to be a TEAM INDEX (T), an ALLIANCE INDEX (A) or a TEAM COUNT (N) is followed through registers, stack
# slots and one level of callee arguments, and every place it is used as an array index, a jump-table selector, a
# compare operand, a shift count, or stored into an object or a global is reported.
#
# Sources
#   s   mov/movzx r, byte [x+0x127]            the worm's team byte (Worm.Data +0x127)
#   m   cmp byte [x+0x127], imm                 the same, compared in memory
#   a   a register pushed as the team argument of a team accessor (0x50bf60, 0x50bff0, 0x50c0d0, 0x50c160, 0x50c520,
#       0x50c5b0, 0x50cae0, 0x50cb90): that register is a team index in the whole function
#   g   mov/movzx r, byte [p+0x6c] where p came back from a Team.Data accessor: the team's AlliedGroup (A)
#   l   a register pushed to an alliance accessor (0x50c690, 0x50c720) (A)
#   n   the out value of a GetData of a named value: CurrentTeamIndex, SurvivingTeamIndex, ... (NAMES below)
#   r   the return value of a function that returns a team index (found by a first pass; RETURNS below adds the
#       WormManager / GameLogic getters read by hand)
#   (a also covers the stack slot or the member the register was loaded from: MEMBER lines name the member)
#   p   one level into callees: a tainted register pushed as stack argument k, or left in ecx (thiscall), taints the
#       callee's loads of that argument
#
# Sinks (one line each in out/t8flow.txt)
#   IDX     the value is the index of a memory operand: [esp+r*4+d] (stack array), [obj+r*4+d] (member array),
#           [r*4+abs] (static table), [x+r+d] (byte array)
#   SWITCH  jmp [r*4+table]
#   CMP     cmp r, imm (bounds, asserts, if-chains: an unrolled switch shows as CMP 1 / CMP 2 / CMP 3)
#   SHIFT   the value is a shift count (1 << team: a bit mask)
#   FIELD   the value is stored into [reg+disp] (a member that carries the team index to other functions)
#   GLOBAL  the value is stored into a static
#   ARG     the value is passed on to a callee (followed one level)
#
# The scan is linear (no control-flow merge): a register keeps its tag until it is overwritten; eax/ecx/edx lose it at a
# call. That over-reports a little and can miss a value that only one branch carries; the page-guard probe
# (docs/teams8-re.md "Probe") is the safety net for what a static sweep cannot prove.
#
#   python tools/teams8/t8flow.py            writes tools/teams8/out/t8flow.txt and t8flow.tsv
import collections
import os
import re
import sys

from t8lib import Db, OUT, header

TEAM_ACC = {  # accessor -> index (0 = last pushed) of its team argument
    0x50bf60: 0, 0x50bff0: 0, 0x50c0d0: 0, 0x50c160: 0, 0x50c520: 0, 0x50c5b0: 0, 0x50cae0: 1, 0x50cb90: 0,
}
TEAMPTR_ACC = {0x50bf60, 0x50bff0}          # return a TeamDataContainer*
ALLY_ACC = {0x50c690: 0, 0x50c720: 0}
NAMES = {
    0x83604c: ('T', 'CurrentTeamIndex'), 0x860010: ('T', 'SurvivingTeamIndex'),
    0x836b38: ('N', 'AllianceCount'), 0x86a90c: ('N', 'WXFE.NumTeamsInMatch'),
    0x82a080: ('T', 'WXFE.NetLocalTeamIndex'), 0x8299f4: ('A', 'WXFE.TeamSelectedAlliedGroup'),
}
GID_STRS = {0x8297c0, 0x8290c8, 0x8365e0}   # "...IsKindOf( (&GameInitData::c_class) )" assert strings
# Functions that return a team index (or count), read by hand; the first pass adds the small getters it can prove.
RETURNS = {}

REG8 = {'al': 'eax', 'bl': 'ebx', 'cl': 'ecx', 'dl': 'edx', 'ah': 'eax', 'bh': 'ebx', 'ch': 'ecx', 'dh': 'edx',
        'ax': 'eax', 'bx': 'ebx', 'cx': 'ecx', 'dx': 'edx', 'si': 'esi', 'di': 'edi', 'bp': 'ebp'}
GP = ('eax', 'ebx', 'ecx', 'edx', 'esi', 'edi', 'ebp')
MEM = re.compile(r'\[([^\]]*)\]')
NUM = r'(?:0x[0-9a-f]+|\d+)'


def full(r):
    return REG8.get(r, r)


def parse_mem(e):
    """'esp + esi*4 + 0x14' -> (base, index, scale, disp)."""
    base = index = None
    scale = 1
    disp = 0
    sign = 1
    for tok in re.findall(r'[+-]|[^\s+-]+', e):
        if tok in '+-':
            sign = 1 if tok == '+' else -1
            continue
        if '*' in tok:
            r, s = tok.split('*')
            index, scale = r, int(s, 0)
        elif re.fullmatch(NUM, tok):
            disp += sign * int(tok, 0)
        elif base is None:
            base = tok
        else:
            index = tok
    return base, index, scale, disp


class Scan:
    def __init__(self, db):
        self.db = db
        self.hits = collections.OrderedDict()      # (addr, kind) -> record
        self.returns = dict(RETURNS)
        self.done_callee = set()
        self.tagged = collections.defaultdict(set)  # fn -> source kinds
        self.retcand = collections.defaultdict(set)  # callee whose eax was pushed as a team argument

    def hit(self, f, t, kind, tag, origin, detail=''):
        k = (t[0], kind)
        if k not in self.hits:
            self.hits[k] = (f.addr, t, kind, tag, origin, detail)

    def scan(self, f, init=None, depth=0, collect=True):
        db = self.db
        ins = f.ins
        taint = {}          # reg -> (tag, origin)
        slots = {}          # ('esp', off-from-entry) / ('ebp', disp) -> (tag, origin)
        teamptr = set()     # regs holding a TeamDataContainer*
        args = (init or {}).get('args', {})
        if init and 'ecx' in init:
            taint['ecx'] = init['ecx']
        delta = 0
        pushed = []         # (reg or None, taint) since the last call
        ebp_frame = len(ins) > 2 and ins[0][2] == 'push' and ins[0][3] == 'ebp' and ins[1][3] == 'ebp, esp'
        gid = any(('0x%x' % s) in t[3] for t in ins for s in GID_STRS)
        # the 'a' rule, position aware: the register pushed as an accessor's team argument is a team index from the
        # instruction that defined it; a stack slot or member it was loaded from holds a team index too.
        accdef = {}       # instruction index -> [(reg, tag, origin)]
        accslot = {}      # stack slot -> (tag, origin)
        if depth == 0:
            deltas = []
            dl = 0
            for t in ins:
                deltas.append(dl)
                if t[2] == 'push':
                    dl += 4
                elif t[2] == 'pop':
                    dl -= 4
                elif t[2] in ('sub', 'add') and t[3].startswith('esp, ') and re.fullmatch(NUM, t[3][5:]):
                    dl += int(t[3][5:], 0) * (1 if t[2] == 'sub' else -1)
            for i, t in enumerate(ins):
                if t[2] != 'call' or not t[3].startswith('0x'):
                    continue
                tgt = int(t[3], 16)
                pos = TEAM_ACC.get(tgt, ALLY_ACC.get(tgt))
                if pos is None:
                    continue
                tag = 'T' if tgt in TEAM_ACC else 'A'
                org = 'acc@%x' % t[0]
                seen = 0
                j = i - 1
                while j >= 0 and j >= i - 10 and ins[j][2] != 'call':
                    if ins[j][2] == 'push':
                        if seen == pos:
                            break
                        seen += 1
                    j -= 1
                else:
                    continue
                if ins[j][2] != 'push':
                    continue
                r = ins[j][3]
                if '[' in r:
                    mm = MEM.search(r)
                    b_, ix_, sc_, d_ = parse_mem(mm.group(1))
                    if b_ in GP and ix_ is None and collect:
                        self.hit(f, ins[j], 'MEMBER', tag, org, mm.group(1))
                    continue
                if r not in GP:
                    continue
                k = j - 1
                steps = 0
                while k >= 0 and steps < 400:
                    u = ins[k]
                    steps += 1
                    pp = [x.strip() for x in u[3].split(',', 1)] if u[3] else []
                    ud = full(pp[0]) if pp else ''
                    us = pp[1] if len(pp) > 1 else ''
                    if u[2] == 'call' and r in ('eax', 'ecx', 'edx'):
                        if r == 'eax' and u[3].startswith('0x') and collect:
                            self.retcand[int(u[3], 16)].add((tag, t[0]))
                        break
                    if ud == r and u[2] in ('mov', 'movzx', 'movsx', 'lea', 'pop', 'xor', 'sub', 'or', 'and', 'add', 'inc', 'dec', 'shr', 'sar', 'imul', 'neg', 'sbb', 'setne', 'sete'):
                        if u[2] in ('inc', 'dec', 'add') or (u[2] in ('and',) and re.fullmatch(NUM, us or '')):
                            k -= 1
                            continue
                        if u[2] in ('xor', 'sub') and full(us) == r:
                            accdef.setdefault(k, []).append((r, tag, org))
                            break
                        if u[2] in ('mov', 'movzx', 'movsx') and full(us) in GP:
                            accdef.setdefault(k, []).append((r, tag, org))
                            r = full(us)
                            k -= 1
                            continue
                        if u[2] in ('mov', 'movzx', 'movsx') and '[' in us:
                            accdef.setdefault(k, []).append((r, tag, org))
                            mm = MEM.search(us)
                            b_, ix_, sc_, d_ = parse_mem(mm.group(1))
                            if ix_ is None and b_ == 'esp':
                                accslot[('esp', d_ - deltas[k])] = (tag, org)
                            elif ix_ is None and b_ == 'ebp' and ebp_frame:
                                accslot[('ebp', d_)] = (tag, org)
                            elif ix_ is None and b_ in GP and collect and not (d_ == 0x127 or d_ == 0x6c):
                                self.hit(f, u, 'MEMBER', tag, org, mm.group(1))
                            break
                        if u[2] == 'mov' and re.fullmatch(NUM, us or ''):
                            break      # a constant team index: reported by t8const.py
                        accdef.setdefault(k, []).append((r, tag, org))
                        break
                    k -= 1
        accreg = {}
        pending = None
        after_call = 0
        last_call_teamptr = False
        ret_tag = None
        for i, t in enumerate(ins):
            a, sz, op, ops = t[0], t[1], t[2], t[3]
            parts = [x.strip() for x in ops.split(',', 1)] if ops else []
            dst = parts[0] if parts else ''
            src = parts[1] if len(parts) > 1 else ''
            fd, fs = full(dst), full(src)

            def cur(r):
                r = full(r)
                if r in taint:
                    return taint[r]
                if r in accreg:
                    return accreg[r]
                return None

            new = None
            # ---- sources
            if op in ('mov', 'movzx', 'movsx') and fd in GP:
                m = re.fullmatch(r'byte ptr \[(e[a-z]{2}) \+ 0x127\]', src)
                if m:
                    new = ('T', 's@%x' % a)
                m = re.fullmatch(r'byte ptr \[(e[a-z]{2}) \+ 0x6c\]', src)
                if m and m.group(1) in teamptr:
                    new = ('A', 'g@%x' % a)
                if pending and after_call and 'esp' in src:
                    new = (pending[0], 'n:%s@%x' % (pending[1], a))
                    pending = None
                    after_call = 0
                m = MEM.search(src)
                if m and new is None:
                    b, ix, sc, d = parse_mem(m.group(1))
                    if ix is None and b == 'esp':
                        key = ('esp', d - delta)
                        if key in slots:
                            new = slots[key]
                        elif key in accslot:
                            new = accslot[key]
                        elif (d - delta) in args and d - delta >= 4:
                            new = (args[d - delta][0], 'p:arg%d<%s' % ((d - delta) // 4 - 1, args[d - delta][1]))
                    elif ix is None and b == 'ebp' and ebp_frame:
                        key = ('ebp', d)
                        if key in slots:
                            new = slots[key]
                        elif key in accslot:
                            new = accslot[key]
                        elif d >= 8 and (d - 4) in args:
                            new = (args[d - 4][0], 'p:arg%d<%s' % ((d - 8) // 4, args[d - 4][1]))
            if op == 'cmp':
                m = re.fullmatch(r'byte ptr \[(e[a-z]{2}) \+ 0x127\]', dst)
                if m and re.fullmatch(NUM, src) and collect:
                    self.hit(f, t, 'CMP', 'T', 'm@%x' % a, src)
                    self.tagged[f.addr].add('m')
            for v, nm in NAMES.items():
                if ('0x%x' % v) in ops:
                    pending = nm
            # ---- sinks
            if collect:
                for m in MEM.finditer(ops):
                    b, ix, sc, d = parse_mem(m.group(1))
                    for r, role in ((ix, 'index'), (b, 'base')):
                        if not r or r not in GP:
                            continue
                        tg = cur(r)
                        if not tg:
                            continue
                        if op == 'lea' and not (b == 'esp' or (ebp_frame and b == 'ebp')) and abs(d) < 0x10000:
                            continue      # arithmetic, handled as propagation
                        if role == 'index':
                            kind = 'SWITCH' if op == 'jmp' else 'IDX'
                        elif ix is not None and ix != r:
                            kind = 'IDX'     # [x + T*?...] handled above; here T is the base beside another reg
                            if ix in GP and b == r and sc > 1:
                                continue     # T used as a pointer base with a scaled other index: not a team index
                        elif d >= 0x10000 and ix is None:
                            kind = 'IDX'     # [T + abs]
                        elif tg[0].endswith('*'):
                            kind = 'IDX'     # a scaled copy used as the whole address
                        else:
                            continue
                        self.hit(f, t, kind, tg[0], tg[1], m.group(1))
                if op == 'cmp' and cur(dst) and re.fullmatch(NUM, src) and fd in GP:
                    self.hit(f, t, 'CMP', cur(dst)[0], cur(dst)[1], src)
                if op in ('shl', 'shr', 'sar', 'rol', 'bt', 'bts', 'btr') and src in ('cl',) and cur('ecx'):
                    self.hit(f, t, 'SHIFT', cur('ecx')[0], cur('ecx')[1], ops)
                if op in ('bt', 'bts', 'btr') and src in GP and cur(src):
                    self.hit(f, t, 'SHIFT', cur(src)[0], cur(src)[1], ops)
                if op == 'mov' and fs in GP and cur(src) and src == fs or (op == 'mov' and src in REG8 and cur(src)):
                    m = MEM.fullmatch(dst.split('ptr ')[-1]) if '[' in dst else None
                    if m:
                        b, ix, sc, d = parse_mem(m.group(1))
                        tg = cur(src)
                        if b is None or (b not in GP and b != 'esp'):
                            self.hit(f, t, 'GLOBAL', tg[0], tg[1], m.group(1))
                        elif b not in ('esp',) and not (ebp_frame and b == 'ebp') and ix is None:
                            self.hit(f, t, 'FIELD', tg[0], tg[1], m.group(1))
            # ---- stack slots written
            if op == 'mov' and '[' in dst:
                m = MEM.search(dst)
                b, ix, sc, d = parse_mem(m.group(1))
                key = None
                if ix is None and b == 'esp':
                    key = ('esp', d - delta)
                elif ix is None and b == 'ebp' and ebp_frame:
                    key = ('ebp', d)
                if key:
                    tg = cur(src) if (fs in GP) else None
                    if tg:
                        slots[key] = tg
                    else:
                        slots.pop(key, None)
            # ---- calls
            post = accdef.get(i)
            if op == 'call':
                tgt = int(ops, 16) if ops.startswith('0x') else None
                last_call_teamptr = tgt in TEAMPTR_ACC
                if tgt is not None and tgt not in TEAM_ACC and tgt not in ALLY_ACC and depth < 1 and tgt in db.fns:
                    targ = {}
                    for k, (r, tg) in enumerate(reversed(pushed)):
                        if tg:
                            targ[4 * (k + 1)] = tg
                    init2 = {}
                    if targ:
                        init2['args'] = targ
                    if cur('ecx') and cur('ecx')[1].split('@')[0] in ('s', 'n', 'p', 'r') and False:
                        init2['ecx'] = cur('ecx')
                    if init2:
                        if collect:
                            self.hit(f, t, 'ARG', '/'.join(sorted({v[0] for v in targ.values()})),
                                     ';'.join(v[1] for v in targ.values()),
                                     '%x args %s' % (tgt, ','.join(str(k // 4 - 1) for k in sorted(targ))))
                        key = (tgt, tuple(sorted((k, v[0]) for k, v in targ.items())))
                        if collect and key not in self.done_callee:
                            self.done_callee.add(key)
                            self.scan(db.fns[tgt], init2, depth + 1)
                for r in ('eax', 'ecx', 'edx'):
                    taint.pop(r, None)
                    teamptr.discard(r)
                    accreg.pop(r, None) if False else None
                if last_call_teamptr:
                    teamptr.add('eax')
                if tgt in self.returns:
                    taint['eax'] = (self.returns[tgt], 'r:%x@%x' % (tgt, a))
                if pending:
                    after_call = 5
                pushed = []
                continue
            if after_call:
                after_call -= 1
            if op == 'push':
                delta += 4
                pushed.append((dst if dst in GP else None, cur(dst) if dst in GP else None))
            elif op == 'pop':
                delta -= 4
                if dst in GP:
                    taint.pop(dst, None)
                    teamptr.discard(dst)
            elif op == 'sub' and dst == 'esp' and re.fullmatch(NUM, src):
                delta += int(src, 0)
            elif op == 'add' and dst == 'esp' and re.fullmatch(NUM, src):
                delta -= int(src, 0)
            elif op in ('ret', 'retn'):
                if cur('eax') and 'eax' in taint:
                    ret_tag = taint['eax'][0]
            # ---- propagation
            if fd in GP and op not in ('cmp', 'test', 'push', 'pop', 'call'):
                if new is None and op in ('mov', 'movzx', 'movsx') and fs in GP and cur(src):
                    new = cur(src)
                if new is None and op == 'lea':
                    m = MEM.search(src)
                    b, ix, sc, d = parse_mem(m.group(1))
                    for r in (ix, b):
                        if r in GP and cur(r) and b != 'esp':
                            tg = cur(r)
                            scaled = sc > 1 or (b in GP and ix in GP)
                            new = (tg[0].rstrip('*') + ('*' if scaled or tg[0].endswith('*') else ''), tg[1])
                            break
                if new is None and op == 'imul' and len(parts) > 1:
                    r = full(src.split(',')[0].strip())
                    if r in GP and cur(r):
                        new = (cur(r)[0].rstrip('*') + '*', cur(r)[1])
                if new is not None:
                    taint[fd] = new
                    if op in ('mov',) and fs in teamptr:
                        teamptr.add(fd)
                    else:
                        teamptr.discard(fd)
                elif op in ('inc', 'dec', 'and', 'add', 'sub') and (fd in taint):
                    pass
                elif op in ('shl', 'sal') and fd in taint:
                    taint[fd] = (taint[fd][0].rstrip('*') + '*', taint[fd][1])
                elif op == 'add' and fs in GP and cur(src) and fd not in taint:
                    # ptr += team*k : the sum is an indexed address
                    if cur(src)[0].endswith('*'):
                        taint[fd] = cur(src)
                else:
                    taint.pop(fd, None)
                    accreg.pop(fd, None) if op in ('xor', 'mov', 'movzx', 'movsx', 'lea', 'pop') and False else None
                    if op == 'mov' and fs in teamptr:
                        teamptr.add(fd)
                    else:
                        teamptr.discard(fd)
            if post:
                for r, tag, org in post:
                    taint.setdefault(r, (tag, org))
        return ret_tag


def main():
    db = Db()
    sc = Scan(db)
    # pass 1: small functions that return a team index
    for a in db.order:
        f = db.fns[a]
        if f.size <= 48 and f.ins:
            tag = sc.scan(f, collect=False)
            if tag in ('T',):
                sc.returns[a] = tag
    for a in db.order:
        f = db.fns[a]
        if f.ins:
            sc.scan(f)
    byfn = collections.defaultdict(list)
    for (a, kind), rec in sc.hits.items():
        byfn[rec[0]].append(rec)
    lines = header(db, 't8flow: team-index data flow (tools/teams8/t8flow.py)')
    lines.append('# returns-team getters found by pass 1: %s' % ' '.join('%x' % a for a in sorted(sc.returns)))
    lines.append('# callees whose return value is pushed as a team/alliance argument: %s' % ' '.join('%x(%s x%d)' % (a, '/'.join(sorted({x[0] for x in v})), len(v)) for a, v in sorted(sc.retcand.items())))
    cnt = collections.Counter()
    tsv = ['fn\taddr\tkind\ttag\tinsn\tdetail\torigin']
    for fa in sorted(byfn):
        f = db.fns[fa]
        lines.append('== %x (%d bytes, %d callers)' % (fa, f.size, len(f.callers)))
        for rec in sorted(byfn[fa], key=lambda r: r[1][0]):
            _, t, kind, tag, origin, detail = rec
            cnt[kind] += 1
            if kind == 'ARG':
                continue
            lines.append('   %-6s %-2s %x  %-48s %-22s <- %s' % (kind, tag, t[0], ('%s %s' % (t[2], t[3]))[:48], detail[:22], origin))
            tsv.append('%x\t%x\t%s\t%s\t%s %s\t%s\t%s' % (fa, t[0], kind, tag, t[2], t[3], detail, origin))
    lines.insert(3, '# %d functions, hits: %s' % (len(byfn), ', '.join('%s %d' % kv for kv in sorted(cnt.items()))))
    os.makedirs(OUT, exist_ok=True)
    open(os.path.join(OUT, 't8flow.txt'), 'w', newline='\n').write('\n'.join(lines) + '\n')
    open(os.path.join(OUT, 't8flow.tsv'), 'w', newline='\n').write('\n'.join(tsv) + '\n')
    print(lines[3])


if __name__ == '__main__':
    main()
