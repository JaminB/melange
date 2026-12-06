# x86patch.py: the shared code-patch library of the 32-worm layer (Melange 0.20, src/teams/w32).
#
# A generator (gen_engine.py, gen_actors.py, gen_entities.py) describes edits to WormsMayhem.exe build #1077 and this
# library turns them into a C++ table (*.inc) that src/teams/w32/w32.cpp applies at run time. Lifted from the 32-worm
# live probe's gen.py.
#
# Edit kinds (one edit per instruction):
#   imm(a, new, old)          S: an immediate, always on.
#   disp(a, new, old)         S: a memory displacement, always on.
#   raw(a, new_hex, old_hex)  S: the instruction's bytes, same length.
#   bound(a, v16, v32, old, field='imm'|'disp')
#                             B: a per-match value: v16 in 16-mode (the installed state), v32 in 32-mode. Works for a
#                                field inside a code cave too (the entry records the cave and the offset).
#   reloc(a, table, old_base, field='imm'|'disp', add32=None)
#                             R: a 4-byte address that moves to a Melange table: the field becomes base(table) + (old -
#                                old_base). With add32, the field is mode dependent (base + add16 in 16-mode, base +
#                                add32 in 32-mode), for pointer-walk ends over a relocated table.
#   data_reloc(a, table, old) R: a 4-byte pointer in the image's data (not an instruction) that moves to a Melange table
#                                (its base): the static property table's value pointers (gen_budgets.py). Always on.
#   check(a, n)               an extra byte range verified at install (hook sites).
#
# An edit that keeps the instruction length is written in place. One that grows it goes into a code cave: the
# instruction and the ones after it (until 5 bytes are covered) are copied to the cave, relative branches are re-encoded
# rel32 with fix-ups, and the site becomes `jmp cave` + nops. A stolen range that contains the target of a direct branch
# (other than its start) or an aligned pointer into it (a jump table, a callback) is refused. A cave may start earlier
# than its edit (starts={site: start}) when the edit's own address would steal a branch target.
import os
import re
import struct
import sys

import capstone

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))


def default_re_dir():
    if os.environ.get('MELANGE_RE'):
        return os.environ['MELANGE_RE']
    return os.path.join(os.path.dirname(REPO), 'melange-private', 're')


class Exe:
    """WormsMayhem.exe #1077: bytes by virtual address, capstone decode, and the direct branch targets."""

    def __init__(self, path=None, index=None):
        self.re_dir = default_re_dir()
        self.path = path or os.environ.get('MELANGE_EXE') or os.path.join(self.re_dir, 'WormsMayhem.exe')
        self.data = open(self.path, 'rb').read()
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
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.md.detail = True
        self._targets = None
        self._index = index

    def off(self, v):
        for _, va, vs, ra, rs, _ in self.secs:
            if va <= v < va + rs:
                return ra + v - va
        raise ValueError('address %x is not in the file' % v)

    def rd(self, a, n):
        o = self.off(a)
        return self.data[o:o + n]

    def ins(self, a):
        return next(self.md.disasm(self.rd(a, 16), a))

    def code_ranges(self):
        return [(va, va + min(vs, rs)) for _, va, vs, ra, rs, ch in self.secs if ch & 0x20000000]

    def targets(self):
        """Every direct jmp/jcc/call/loop target, from an instruction index (ins.tsv: addr, func, text, ...) when one
        is given, else from a disassembly of every function in the Ghidra export (re/out/functions.tsv)."""
        if self._targets is not None:
            return self._targets
        t = set()
        idx = self._index or os.environ.get('MELANGE_W32_INDEX')
        if idx and os.path.exists(idx):
            for line in open(idx):
                p = line.split('\t')
                if len(p) < 3:
                    continue
                m = p[2]
                if m.startswith(('j', 'call', 'loop')):
                    mm = re.search(r' (0x[0-9a-f]+)$', m)
                    if mm:
                        t.add(int(mm.group(1), 16))
        else:
            fn = os.path.join(self.re_dir, 'out', 'functions.tsv')
            md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
            for line in open(fn):
                p = line.split('\t')
                try:
                    a, n = int(p[0], 16), int(p[3])
                except (ValueError, IndexError):
                    continue
                try:
                    code = self.rd(a, n)
                except ValueError:
                    continue
                for (addr, size, mn, op) in md.disasm_lite(code, a):
                    if (mn.startswith('j') or mn == 'call' or mn.startswith('loop')) and op.startswith('0x'):
                        t.add(int(op, 16))
        self._targets = t
        return t

    def pointers_into(self, lo, hi):
        """4-aligned dwords anywhere in the image whose value is in (lo, hi): jump tables, callbacks, vtables."""
        hits = []
        for v in range(lo + 1, hi):
            needle = struct.pack('<I', v)
            p = self.data.find(needle)
            while p >= 0:
                if p % 4 == 0:
                    hits.append((p, v))
                p = self.data.find(needle, p + 1)
        return hits


def _field(i, field):
    if field == 'imm':
        if i.imm_size not in (1, 4):
            raise SystemExit('%x: no imm8/imm32 field (%s %s)' % (i.address, i.mnemonic, i.op_str))
        return i.imm_offset, i.imm_size
    if i.disp_size not in (1, 4):
        raise SystemExit('%x: no disp8/disp32 field (%s %s)' % (i.address, i.mnemonic, i.op_str))
    return i.disp_offset, i.disp_size


def _value(i, field):
    o, n = _field(i, field)
    return struct.unpack_from('<b' if n == 1 else '<i', i.bytes, o)[0]


def encode(i, field, v):
    """Instruction i with its imm or disp field set to v; grows imm8/disp8 to 32 bits when v does not fit."""
    b = bytearray(i.bytes)
    o, n = _field(i, field)
    if n == 4:
        struct.pack_into('<i' if v < 0x80000000 else '<I', b, o, v)
        return bytes(b)
    if -128 <= v <= 127:
        b[o] = v & 0xff
        return bytes(b)
    if field == 'disp':
        mo = i.modrm_offset
        assert (b[mo] >> 6) == 1, hex(i.address)
        b[mo] = (b[mo] & 0x3f) | 0x80
        return bytes(b[:o]) + struct.pack('<i', v) + bytes(b[o + 1:])
    # 83 /r ib -> 81 /r id (group-1 ALU ops); 6a ib -> 68 id
    if b[0] == 0x83 and o == len(b) - 1:
        return bytes([0x81]) + bytes(b[1:-1]) + struct.pack('<i', v)
    if b[0] == 0x6a and len(b) == 2:
        return bytes([0x68]) + struct.pack('<i', v)
    raise SystemExit('%x: cannot widen the immediate of %s %s' % (i.address, i.mnemonic, i.op_str))


class Patch:
    """One patch set. Add edits, then build() and emit()."""

    def __init__(self, exe, name, starts=None):
        self.exe = exe
        self.name = name
        self.edits = {}          # addr -> dict
        self.checks = []         # (addr, n, why)
        self.starts = dict(starts or {})
        self.tables = []         # relocation table names, in id order
        self.notes = {}          # addr -> text (report)

    def _add(self, a, e, note):
        if a in self.edits:
            raise SystemExit('%x: two edits on one instruction' % a)
        self.edits[a] = e
        if note:
            self.notes[a] = note

    def _expect(self, a, field, old):
        i = self.exe.ins(a)
        if old is not None and _value(i, field) != old:
            raise SystemExit('%x: %s is %#x, expected %#x (%s %s)' % (a, field, _value(i, field) & 0xffffffff, old & 0xffffffff, i.mnemonic, i.op_str))
        return i

    def imm(self, a, new, old, note=None):
        self._expect(a, 'imm', old)
        self._add(a, dict(kind='S', field='imm', v=new), note)

    def disp(self, a, new, old, note=None):
        self._expect(a, 'disp', old)
        self._add(a, dict(kind='S', field='disp', v=new), note)

    def raw(self, a, new_hex, old_hex, note=None):
        i = self.exe.ins(a)
        if i.bytes.hex() != old_hex.replace(' ', ''):
            raise SystemExit('%x: bytes %s, expected %s' % (a, i.bytes.hex(), old_hex))
        nb = bytes.fromhex(new_hex.replace(' ', ''))
        if len(nb) != i.size:
            raise SystemExit('%x: raw edit changes the length' % a)
        self._add(a, dict(kind='S', field='raw', v=nb), note)

    def code(self, a, new_hex, old_hex, note=None, table=None, roff=0, add=0):
        i = self.exe.ins(a)
        if i.bytes.hex() != old_hex.replace(' ', ''):
            raise SystemExit('%x: bytes %s, expected %s' % (a, i.bytes.hex(), old_hex))
        nb = bytes.fromhex(new_hex.replace(' ', ''))
        n = 0
        for j in self.exe.md.disasm(nb, a):
            n += j.size
            if j.mnemonic.startswith(('j', 'call', 'loop')) or 'ip' in j.op_str:
                raise SystemExit('%x: code edit is not position independent (%s %s)' % (a, j.mnemonic, j.op_str))
        if n != len(nb):
            raise SystemExit('%x: code edit does not decode' % a)
        e = dict(kind='S', field='code', v=nb)
        if table is not None:
            if roff < 1 or roff + 4 > len(nb):
                raise SystemExit('%x: relocation offset outside the code' % a)
            if table not in self.tables:
                self.tables.append(table)
            e.update(rtable=self.tables.index(table), roff=roff, radd=add)
        self._add(a, e, note)

    def bound(self, a, v16, v32, old, field='imm', note=None):
        self._expect(a, field, old)
        self._add(a, dict(kind='B', field=field, v16=v16, v32=v32, old=old), note)

    def reloc(self, a, table, old_base, field='disp', add32=None, note=None):
        i = self.exe.ins(a)
        o, n = _field(i, field)
        if n != 4:
            raise SystemExit('%x: a relocation needs a 32-bit field' % a)
        if table not in self.tables:
            self.tables.append(table)
        add16 = (_value(i, field) & 0xffffffff) - old_base
        self._add(a, dict(kind='R', field=field, table=self.tables.index(table), add16=add16,
                          add32=add16 if add32 is None else add32, old_base=old_base), note)

    def data_reloc(self, a, table, old, note=None):
        """A data dword (not code) that points at `old` and becomes base(table): written once at apply."""
        if any(lo <= a < hi for lo, hi in self.exe.code_ranges()):
            raise SystemExit('%x: data_reloc on a code address' % a)
        if a % 4:
            raise SystemExit('%x: data_reloc needs an aligned dword' % a)
        cur = struct.unpack('<I', self.exe.rd(a, 4))[0]
        if cur != old:
            raise SystemExit('%x: data is %#x, expected %#x' % (a, cur, old))
        if table not in self.tables:
            self.tables.append(table)
        self._add(a, dict(kind='R', field='data', table=self.tables.index(table), add16=0, add32=0, old_base=old), note)

    def check(self, a, n, why):
        self.checks.append((a, n, why))

    # ------------------------------------------------------------------------------------------------------- build
    def _new_bytes(self, i, e, mode16=True):
        if e['field'] in ('raw', 'code'):
            return e['v']
        if e['kind'] == 'S':
            return encode(i, e['field'], e['v'])
        if e['kind'] == 'B':
            # Both values must encode to the same length: widen the 16 value with the 32 one when needed.
            b16, b32 = encode(i, e['field'], e['v16']), encode(i, e['field'], e['v32'])
            if len(b16) != len(b32):
                o, n = _field(i, e['field'])
                if n == 1:
                    big = b16 if len(b16) > len(b32) else b32
                    # re-encode the small one in the wide form
                    j = self.exe.md.disasm(big, i.address).__next__()
                    b16, b32 = encode(j, e['field'], e['v16']), encode(j, e['field'], e['v32'])
            return b16 if mode16 else b32
        if e['kind'] == 'R':
            return bytes(i.bytes)    # the field is written at run time
        raise ValueError(e)

    def build(self):
        exe = self.exe
        targets = exe.targets()
        self.inplace = []    # (addr, orig, new)  S writes
        self.caves = []      # dict(site, orig, body, fix, back)
        self.bounds = []     # dict(addr, cave, off, n, v16, v32, ins)
        self.relocs = []     # dict(addr, cave, off, table, add16, add32, ins)
        self.all_checks = [] # (addr, orig)
        self.report = []
        done = set()

        def field_entries(i, e, nb, where_addr, cave, off_in_body):
            if e['kind'] == 'B':
                b16 = self._new_bytes(i, e, True)
                b32 = self._new_bytes(i, e, False)
                j16 = exe.md.disasm(b16, i.address).__next__()
                fo, fn = _field(j16, e['field'])
                self.bounds.append(dict(addr=i.address, field_addr=(where_addr + fo) if cave < 0 else 0, cave=cave,
                                        off=off_in_body + fo, n=fn, v16=b16[fo:fo + fn], v32=b32[fo:fo + fn],
                                        txt=i.mnemonic + ' ' + i.op_str))
            elif e['kind'] == 'R':
                fo, fn = _field(i, e['field'])
                self.relocs.append(dict(addr=i.address, field_addr=(where_addr + fo) if cave < 0 else 0, cave=cave,
                                        off=off_in_body + fo, table=e['table'], add16=e['add16'], add32=e['add32'],
                                        txt=i.mnemonic + ' ' + i.op_str))

        for a in sorted(self.edits):
            if a in done:
                continue
            e = self.edits[a]
            if e.get('field') == 'data':
                orig = bytes(exe.rd(a, 4))
                self.all_checks.append((a, orig))
                self.relocs.append(dict(addr=a, field_addr=a, cave=-1, off=0, table=e['table'], add16=0, add32=0,
                                        txt='data pointer %#x -> %s' % (e['old_base'], self.tables[e['table']])))
                done.add(a)
                self.report.append('%x  R     %-16s %-40s -> &%s' % (a, orig.hex(), 'data pointer', self.tables[e['table']]))
                continue
            i = exe.ins(a)
            e = self.edits[a]
            nb = self._new_bytes(i, e)
            if len(nb) == i.size:
                self.all_checks.append((a, bytes(i.bytes)))
                if e['kind'] == 'S':
                    self.inplace.append((a, bytes(i.bytes), nb))
                    if 'rtable' in e:
                        self.relocs.append(dict(addr=a, field_addr=a + e['roff'], cave=-1, off=0, table=e['rtable'],
                                                add16=e['radd'], add32=e['radd'], txt='code reloc'))
                else:
                    if e['kind'] == 'B' and nb != bytes(i.bytes):
                        raise SystemExit('%x: an in-place bound must keep the vanilla bytes in 16-mode' % a)
                    field_entries(i, e, nb, a, -1, 0)
                done.add(a)
                self.report.append('%x  %-5s %-16s %-40s -> %s' % (a, e['kind'], i.bytes.hex(), i.mnemonic + ' ' + i.op_str, nb.hex()))
                continue
            # code cave
            site = self.starts.get(a, a)
            stolen = []
            p = site
            while p - site < 5 or p <= a:
                j = exe.ins(p)
                stolen.append(j)
                p += j.size
            for t in range(site + 1, p):
                if t in targets:
                    raise SystemExit('%x: branch target %x inside the stolen range %x..%x' % (a, t, site, p))
            ptrs = exe.pointers_into(site, p)
            if ptrs:
                raise SystemExit('%x: pointers into the stolen range %x..%x: %s' % (a, site, p, ptrs[:4]))
            ci = len(self.caves)
            body = bytearray()
            fix = []
            for j in stolen:
                if j.address in self.edits and j.address not in done:
                    ee = self.edits[j.address]
                    jb = self._new_bytes(j, ee)
                    if ee['kind'] in ('B', 'R'):
                        field_entries(j, ee, jb, 0, ci, len(body))
                    if 'rtable' in ee:
                        self.relocs.append(dict(addr=j.address, field_addr=0, cave=ci, off=len(body) + ee['roff'],
                                                table=ee['rtable'], add16=ee['radd'], add32=ee['radd'], txt='code reloc'))
                    done.add(j.address)
                    self.report.append('%x  %-5s %-16s %-40s -> %s (cave %x)' % (j.address, ee['kind'], j.bytes.hex(), j.mnemonic + ' ' + j.op_str, jb.hex(), site))
                    if 'ip' in j.op_str:
                        raise SystemExit('%x: eip-relative operand in a cave' % j.address)
                    if j.mnemonic.startswith(('j', 'call', 'loop')):
                        raise SystemExit('%x: an edited branch' % j.address)
                    body += jb
                    continue
                jb = bytes(j.bytes)
                op = jb[0]
                if j.mnemonic.startswith('j') or j.mnemonic == 'call':
                    if not j.op_str.startswith('0x'):
                        body += jb      # indirect: position independent
                        continue
                    tgt = int(j.op_str, 16)
                    if op in (0xeb, 0xe9):
                        body += b'\xe9'
                    elif op == 0xe8:
                        body += b'\xe8'
                    elif 0x70 <= op <= 0x7f:
                        body += bytes([0x0f, 0x80 + (op - 0x70)])
                    elif op == 0x0f and 0x80 <= jb[1] <= 0x8f:
                        body += jb[:2]
                    else:
                        raise SystemExit('unhandled branch at %x' % j.address)
                    fix.append((len(body), tgt))
                    body += b'\0\0\0\0'
                elif j.mnemonic.startswith('loop') or j.mnemonic == 'jecxz':
                    raise SystemExit('%x: loop/jecxz in a cave' % j.address)
                else:
                    if 'ip' in j.op_str:
                        raise SystemExit('%x: eip-relative operand in a cave' % j.address)
                    body += jb
            orig = bytes(exe.rd(site, p - site))
            self.caves.append(dict(site=site, orig=orig, body=bytes(body), fix=fix, back=p))
            self.all_checks.append((site, orig))
        for a, n, why in self.checks:
            self.all_checks.append((a, bytes(exe.rd(a, n))))
        # overlap check: no byte is checked or written twice
        spans = sorted((a, a + len(o)) for a, o in self.all_checks)
        for (a0, e0), (a1, e1) in zip(spans, spans[1:]):
            if a1 < e0:
                raise SystemExit('overlapping sites %x..%x and %x..%x' % (a0, e0, a1, e1))
        return self

    def counts(self):
        s = sum(1 for e in self.edits.values() if e['kind'] == 'S')
        b = sum(1 for e in self.edits.values() if e['kind'] == 'B')
        r = sum(1 for e in self.edits.values() if e['kind'] == 'R' or 'rtable' in e)
        return dict(s=s, b=b, r=r, caves=len(self.caves), checks=len(self.checks))

    # ------------------------------------------------------------------------------------------------------- emit
    def emit(self, path, header):
        P = self.name
        maxbody = max([len(c['body']) for c in self.caves] or [1])
        maxorig = max([len(c['orig']) for c in self.caves] + [len(o) for _, o in self.all_checks] or [1])
        maxfix = max([len(c['fix']) for c in self.caves] or [1])

        def arr(b):
            return '{' + ','.join('0x%02x' % x for x in b) + '}'

        def s32(v):
            v &= 0xffffffff
            return '%d' % (v - (1 << 32) if v >= 0x80000000 else v)

        out = ['// %s' % header,
               '// %s: %d S, %d B, %d R edits; %d caves; %d checked ranges.' % (
                   P, self.counts()['s'], self.counts()['b'], self.counts()['r'], len(self.caves), len(self.all_checks)),
               '// Types: src/teams/w32/patch_types.h. Tables: ' + ', '.join('%d = %s' % (k, t) for k, t in enumerate(self.tables)),
               '#pragma once',
               'static_assert(kW32MaxOrig >= %d && kW32MaxBody >= %d && kW32MaxFix >= %d, "patch_types.h is too small");' % (maxorig, maxbody, maxfix)]
        out.append('static const W32Check k%sChecks[] = {' % P)
        for a, o in sorted(self.all_checks):
            out.append('    {0x%x, %d, %s},' % (a, len(o), arr(o)))
        out.append('};')
        out.append('static const W32Put k%sPuts[] = {' % P)
        for a, o, n in self.inplace:
            out.append('    {0x%x, %d, %s},%s' % (a, len(n), arr(n), ('  // ' + self.notes[a]) if a in self.notes else ''))
        if not self.inplace:
            out.append('    {0, 0, {0}},')
        out.append('};')
        out.append('static const W32Cave k%sCaves[] = {' % P)
        for c in self.caves:
            fx = ','.join('{%d,0x%x}' % f for f in c['fix']) or '{0,0}'
            out.append('    {0x%x, %d, %d, %s, %d, {%s}, 0x%x},' % (c['site'], len(c['orig']), len(c['body']), arr(c['body']), len(c['fix']), fx, c['back']))
        if not self.caves:
            out.append('    {0, 0, 0, {0}, 0, {{0,0}}, 0},')
        out.append('};')
        out.append('static const W32Bound k%sBounds[] = {' % P)
        for b in self.bounds:
            out.append('    {0x%x, 0x%x, %d, %d, %d, %s, %s},  // %s%s' % (b['addr'], b['field_addr'], b['cave'], b['off'], b['n'], arr(b['v16']), arr(b['v32']), b['txt'], '; ' + self.notes[b['addr']] if b['addr'] in self.notes else ''))
        if not self.bounds:
            out.append('    {0, 0, -1, 0, 0, {0}, {0}},')
        out.append('};')
        out.append('static const W32Reloc k%sRelocs[] = {' % P)
        for r in self.relocs:
            out.append('    {0x%x, 0x%x, %d, %d, %d, %s, %s},  // %s' % (r['addr'], r['field_addr'], r['cave'], r['off'], r['table'], s32(r['add16']), s32(r['add32']), r['txt']))
        if not self.relocs:
            out.append('    {0, 0, -1, 0, 0, 0, 0},')
        out.append('};')
        out.append('constexpr size_t k%sNumPuts = %d, k%sNumCaves = %d, k%sNumBounds = %d, k%sNumRelocs = %d;' % (
            P, len(self.inplace), P, len(self.caves), P, len(self.bounds), P, len(self.relocs)))
        text = '\n'.join(out) + '\n'
        return text


def lint_folded(exe, addrs, report):
    """After `cmp r,16` + jne/ja/jb-not-taken paths the compiler may fold r == 16 into a later constant (lea r2,[r-0xe]).
    Lists every use of the compared register within 12 instructions on the fall-through of a jne/jnz."""
    for a in addrs:
        i = exe.ins(a)
        if i.mnemonic != 'cmp' or not i.op_str.split(',')[0].strip() in ('eax', 'ebx', 'ecx', 'edx', 'esi', 'edi', 'ebp'):
            continue
        reg = i.op_str.split(',')[0].strip()
        j = exe.ins(a + i.size)
        if j.mnemonic not in ('jne', 'jnz'):
            continue
        p = j.address + j.size
        for _ in range(12):
            k = exe.ins(p)
            ops = k.op_str
            if re.search(r'\b%s\b' % reg, ops):
                report.append('folded? %x after %x: %s %s' % (k.address, a, k.mnemonic, ops))
                if ops.startswith(reg + ',') and k.mnemonic in ('mov', 'xor', 'lea', 'pop') and reg not in ops.split(',', 1)[1]:
                    break
            if k.mnemonic in ('ret', 'jmp') or k.mnemonic.startswith('j'):
                break
            p += k.size
