#!/usr/bin/env python3
"""Rewrites the recompiled game's C (upstream's recomp_generated/funcs_*.c) so that it runs faster, and the same.

usage: arm9_opt.py GENERATED_DIR OUT_DIR

Upstream's code keeps the guest's registers, flags and cycle count in the NtrCpu in memory, and every guest store may
alias them, so the C compiler loads and stores them again at almost every instruction. Here, in each function:

- registers and flags become locals (r0-r14, fn fz fc fv). Before anything that looks at the NtrCpu (a call, a return, the
  runtime's services) those that may have changed are stored, and after a call those still needed are loaded again.
  Nobody looks at the flags across a call or a return, except where the analysis over the whole game finds it
  (survey, below): there they are stored too.
- the cycles gathered since the NtrCpu's count was last brought up to date are a local (cy).
- memory accesses go through src/arm9/fast.h: the page table's pointer in a local, the fast path in line, the slow one
  a call out of the way; pushes and pops (LDM, STM) look their page up once.

Any function with a shape not known here is an error: nothing is guessed.
"""
import glob
import multiprocessing
import os
import re
import sys

FLAG = {'n': 1 << 16, 'z': 1 << 17, 'c': 1 << 18, 'v': 1 << 19}
NZCV = 0xF << 16
REGS = 0x7FFF
ALL = REGS | NZCV
# helpers that are not the runtime's (they see no NtrCpu, or only through what fast.h makes of them)
PURE = {'ntr_rd32', 'ntr_rd16', 'ntr_rd8', 'ntr_ldr', 'ntr_wr32', 'ntr_wr16', 'ntr_wr8', 'ntr_sub_flags', 'ntr_add_flags',
        'ntr_adc_flags', 'ntr_sbc_flags', 'ntr_nz', 'ntr_add_q', 'ntr_qadd', 'ntr_qsub', 'ntr_clz', 'ntr_ror', 'ntr_lsl_reg',
        'ntr_lsr_reg', 'ntr_asr_reg', 'ntr_ror_reg'}
SETS_FLAGS = {'ntr_sub_flags': NZCV, 'ntr_add_flags': NZCV, 'ntr_adc_flags': NZCV, 'ntr_sbc_flags': NZCV,
              'ntr_nz': FLAG['n'] | FLAG['z']}

RE_REG = re.compile(r'\bR\((\d+)\)')
RE_REG_DEF = re.compile(r'\bR\((\d+)\)\s*=(?!=)')
RE_FLAG = re.compile(r'\bc->([nzcv])\b')
RE_FLAG_DEF = re.compile(r'\bc->([nzcv])\s*=(?!=)')
RE_CALL = re.compile(r'\b(\w+)\(c\b(?!->)')
RE_HEAD = re.compile(r'^void (fn_\w+)\(NtrCpu\* c\) \{$')


class Bad(Exception):
    pass


class Node:
    __slots__ = ('kind', 'text', 'use', 'defs', 'sync', 'pre', 'succ', 'body', 'other', 'dirty', 'live', 'din', 'lout', 'reload',
                 'preds', 'callee')

    def __init__(self, kind, text=''):
        self.kind, self.text = kind, text
        self.use = self.defs = 0
        self.sync = self.pre = False  # sync: the runtime or another function runs; pre: the NtrCpu brought up to date before
        self.succ, self.body, self.other = [], None, None
        self.din = self.live = self.lout = self.reload = self.dirty = 0
        self.callee = None


def effects(node, text):
    defs = use = 0
    for m in RE_REG_DEF.finditer(text):
        defs |= 1 << int(m.group(1))
    rest = RE_REG_DEF.sub('=', text)
    for m in RE_REG.finditer(rest):
        use |= 1 << int(m.group(1))
    for m in RE_FLAG_DEF.finditer(text):
        defs |= FLAG[m.group(1)]
    for m in RE_FLAG.finditer(RE_FLAG_DEF.sub('=', text)):
        use |= FLAG[m.group(1)]
    for m in RE_CALL.finditer(text):
        name = m.group(1)
        if name in SETS_FLAGS:
            defs |= SETS_FLAGS[name]
        elif name not in PURE:
            node.sync = True
            node.callee = name
    if (defs | use) & 0x8000:
        raise Bad('R(15): ' + text)
    node.defs, node.use = defs, use


class Parser:
    """The few statement forms the recompiler writes."""

    def __init__(self, text):
        self.s, self.i = text, 0

    def ws(self):
        while self.i < len(self.s) and self.s[self.i].isspace():
            self.i += 1

    def paren(self):
        assert self.s[self.i] == '('
        depth, start = 0, self.i
        while True:
            ch = self.s[self.i]
            depth += (ch == '(') - (ch == ')')
            self.i += 1
            if depth == 0:
                return self.s[start + 1:self.i - 1]

    def block(self):
        out = []
        while True:
            self.ws()
            if self.i >= len(self.s):
                return out
            if self.s[self.i] == '}':
                self.i += 1
                return out
            out.append(self.stmt())

    def stmt(self):
        self.ws()
        s, i = self.s, self.i
        if s[i] == '{':
            self.i += 1
            n = Node('block')
            n.body = self.block()
            return n
        m = re.compile(r'(if|switch) \(').match(s, i)
        if m:
            self.i = m.end() - 1
            cond = self.paren()
            n = Node(m.group(1), cond)
            effects(n, cond)
            if n.kind == 'if':
                n.body = [self.stmt()]
                self.ws()
                if s.startswith('else', self.i):
                    raise Bad('else')
            else:
                self.ws()
                if s[self.i] != '{':
                    raise Bad('switch')
                self.i += 1
                n.body = self.block()
            return n
        m = re.compile(r'(L_\w+):;?').match(s, i)
        if m:
            self.i = m.end()
            return Node('label', m.group(1))
        m = re.compile(r'(case \w+|default):').match(s, i)
        if m:
            self.i = m.end()
            return Node('case', m.group(1))
        m = re.compile(r'(for|while|do|else)\b').match(s, i)
        if m:
            raise Bad(m.group(1))
        j = s.index(';', i)
        t = s[i:j].strip()
        self.i = j + 1
        m = re.fullmatch(r'goto (L_\w+)', t)
        if m:
            return Node('goto', m.group(1))
        if t == 'return':
            n = Node('return')
            n.pre = True
            return n
        if t.startswith('return'):
            raise Bad(t)
        m = re.fullmatch(r'c->cycles \+= (\d+)', t)
        if m:
            return Node('cycles', m.group(1))
        if t == 'POLL()':
            return Node('poll')
        n = Node('simple', t)
        if t.startswith('NTR_ENTER') or t in ('(void)entry_lr', ''):
            n.kind, n.text = 'none', ''
            return n
        if 'c->cycles' in t:
            raise Bad(t)
        effects(n, t)
        if n.callee == 'ntr_jump' or n.callee in ('ntr_undefined', 'ntr_bad_jump'):
            n.kind = 'jump'  # (a return follows)
        return n


def link(stmts, nxt, labels, nodes):
    """Successors, back to front; returns the first node of the sequence."""
    for n in reversed(stmts):
        if n.kind == 'block':
            nxt = link(n.body, nxt, labels, nodes)
            continue
        if n.kind == 'if':
            n.succ = [link(n.body, nxt, labels, nodes), nxt]
        elif n.kind == 'switch':
            inner = link(n.body, nxt, labels, nodes)
            n.succ = [x for x in n.body if x.kind == 'case']
            if not any(x.text == 'default' for x in n.succ):
                n.succ.append(nxt)
            del inner
        elif n.kind == 'goto':
            n.succ = [n.text]
        elif n.kind == 'return':
            n.succ = []
        else:
            n.succ = [nxt]
        if n.kind == 'label':
            labels[n.text] = n
        nodes.append(n)
        nxt = n
    return nxt


def analyse(body):
    labels, nodes = {}, []
    end = Node('return')
    end.pre = True
    entry = link(body, end, labels, nodes)
    nodes.append(end)
    for n in nodes:
        n.succ = [labels[x] if isinstance(x, str) else x for x in n.succ]
        n.preds = []
    for n in nodes:
        for x in n.succ:
            x.preds.append(n)
    # "if (t == entry_lr) return; ntr_jump(...)": brought up to date once, before both
    for n in nodes:
        if n.kind == 'if' and n.text == 't == entry_lr':
            n.pre = True
        if n.sync:
            n.pre = True
    # what may differ from the NtrCpu (forward)
    work = list(reversed(nodes))
    seen = set(map(id, work))
    while work:
        n = work.pop()
        seen.discard(id(n))
        d = 0 if n.pre else n.din
        d |= n.defs
        n.dirty = d
        for x in n.succ:
            if d & ~x.din:
                x.din |= d
                if id(x) not in seen:
                    seen.add(id(x))
                    work.append(x)
    return entry, nodes


def liveness(nodes, flags_at_sync):
    """What is needed of the locals (backward). flags_at_sync(node): the flags the callee or the caller looks at."""
    for n in nodes:
        n.live = n.lout = 0
    work = list(nodes)
    seen = set(map(id, work))
    while work:
        n = work.pop()
        seen.discard(id(n))
        out = 0
        for x in n.succ:
            out |= x.live
        n.lout = out
        need = n.use
        if n.pre:
            need |= n.din & (REGS | flags_at_sync(n))
        if n.kind == 'poll':
            need |= n.din & out
        live = need | (0 if n.sync else out & ~n.defs)
        if live != n.live:
            n.live = live
            for p in n.preds:
                if id(p) not in seen:
                    seen.add(id(p))
                    work.append(p)


def names(mask):
    return [f'r{i}' for i in range(15) if mask >> i & 1] + ['f' + k for k, b in FLAG.items() if mask & b]


def store(mask):
    return ''.join(f'R({i}) = r{i}; ' for i in range(15) if mask >> i & 1) + \
        ''.join(f'c->{k} = f{k}; ' for k, b in FLAG.items() if mask & b)


def load(mask):
    return ''.join(f'r{i} = R({i}); ' for i in range(15) if mask >> i & 1) + \
        ''.join(f'f{k} = c->{k}; ' for k, b in FLAG.items() if mask & b)


def locals_in(t):
    return RE_FLAG.sub(r'f\1', RE_REG.sub(r'r\1', t))


RE_NV = [(re.compile(r'c->n != c->v'), '(c->n ^ c->v)'), (re.compile(r'c->n == c->v'), '!(c->n ^ c->v)')]
# a push or a pop: words one after another at ea
RE_STM = re.compile(r'(?:ntr_wr32\(c, ea, R\(\d+\)\); ea \+= 4; ?){2,}')
RE_LDM = re.compile(r'(?:R\(\d+\) = ntr_rd32\(c, ea\); ea \+= 4; ?){2,}')


def blocks(src):
    src = RE_STM.sub(lambda m: 'STM%d(%s); ' % (m.group(0).count('ea +='), ', '.join(RE_REG.findall(m.group(0)))), src)
    return RE_LDM.sub(lambda m: 'LDM%d(%s); ' % (m.group(0).count('ea +='), ', '.join(RE_REG.findall(m.group(0)))), src)


def block_effects(n):
    m = re.fullmatch(r'(STM|LDM)\d+\(([\d, ]+)\)', n.text)
    if not m:
        return
    mask = 0
    for r in m.group(2).split(','):
        mask |= 1 << int(r)
    if m.group(1) == 'STM':
        n.use |= mask
    else:
        n.defs |= mask


def emit(stmts, flags, out, ind, waits):
    pad = '    ' * ind
    for n in stmts:
        k = n.kind
        if k == 'none':
            continue
        if k == 'block':
            out.append(pad + '{')
            emit(n.body, flags, out, ind + 1, waits)
            out.append(pad + '}')
            continue
        if k == 'label':
            out.append(f'{n.text}:;')
            continue
        if k == 'case':
            out.append(f'{pad}{n.text}:')
            continue
        if k == 'goto':
            out.append(f'{pad}goto {n.text};')
            continue
        if k == 'cycles':
            out.append(f'{pad}cy += {n.text};')
            continue
        if k == 'poll':
            out.append(f'{pad}FAST_POLL({store(n.din & n.lout)});')
            continue
        if n.pre:
            s = store(n.din & (REGS | flags(n)))
            # (two returns in a row: the second has nothing left to do)
            out.append(f'{pad}{s}SYNC();')
        if k == 'return':
            out.append(pad + 'return;')
            continue
        t = n.text
        for a, b in RE_NV:
            t = a.sub(b, t)
        if re.fullmatch(r'(STM|LDM)\d+\(.*\)', t):
            t = re.sub(r'\d+(?=[,)])', lambda m: 'r' + m.group(0), t)
            t = t.replace('(', '(c, ea, ', 1)
        t = locals_in(t)
        if waits:  # (a loop that may be waiting for the hardware: the bus looks at the registers, src/gx/bus.cpp)
            t = re.sub(r'\bntr_(ldr|rd32|rd16)\(c, ', lambda m: f'WAIT_{m.group(1)}(({{ {store(n.din & REGS)}}}), ', t)
        else:
            t = re.sub(r'\bntr_(ldr|rd32|rd16|rd8|wr32|wr16|wr8)\(c, ', r'FAST_\1(', t)
        t = re.sub(r'\bntr_(rd8|wr32|wr16|wr8)\(c, ', r'FAST_\1(', t)
        t = re.sub(r'\bntr_(sub_flags|add_flags|adc_flags|sbc_flags|nz)\(c, ', r'FAST_\1(', t)
        reload = load(n.lout & ~n.defs & ALL) if n.sync else ''
        if k == 'if':
            if n.sync:
                out.append(f'{pad}{{ const int hooked = ({t}); {reload}')
                out.append(f'{pad}if (hooked) {{')
            else:
                out.append(f'{pad}if ({t}) {{')
            emit(n.body, flags, out, ind + 1, waits)
            out.append(pad + ('}}' if n.sync else '}'))
        elif k == 'switch':
            if n.sync:
                raise Bad('switch on a call')
            out.append(f'{pad}switch ({t}) {{')
            emit(n.body, flags, out, ind + 1, waits)
            out.append(pad + '}')
        else:
            out.append(f'{pad}{t};{" " + reload if reload else ""}')


def waits_in(nodes_in_order):
    """Whether a short loop (the bus skips turns of up to 32 cycles) reads memory."""
    at, cyc, reads, loops = {}, 0, 0, False
    for n in nodes_in_order:
        if n.kind == 'label':
            at[n.text] = (cyc, reads)
        elif n.kind == 'cycles':
            cyc += int(n.text)
        elif n.kind == 'goto' and n.text in at:
            c0, r0 = at[n.text]
            loops |= cyc - c0 <= 64 and reads > r0
        elif re.search(r'ntr_(ldr|rd32|rd16)\(', n.text) or n.sync:
            reads += 1
    return loops


def flat(stmts):
    for n in stmts:
        yield n
        if n.body:
            yield from flat(n.body)


def functions(path):
    """(name, body text) of each, and the text before the first."""
    name, body, head = None, [], []
    for line in open(path):
        if name is None:
            m = RE_HEAD.match(line.rstrip('\n'))
            if m:
                name, body = m.group(1), []
            elif line.strip():
                yield None, line
        elif line.startswith('}'):
            yield name, ours(name, ''.join(body))
            name = None
        else:
            body.append(line)
    if name:
        raise Bad('unfinished ' + name)


# Our own functions put into the game's, by function: (a piece of its text, what goes after it). Here the sea's mesh
# (src/arm9/waves.cpp): the turn of the loop for a strip, with r0 the strip; done, r0 is all ones and the turn is over.
OURS = {
    'fn_ov015_0212a700': (
        '    if (c->c) { goto L_0212accc; }\n    c->cycles += 22;\n',
        '    ph_sea_strip(c);\n    { ntr_sub_flags(c, R(0), 0xFFFFFFFFu); }\n    if (c->z) { goto L_0212accc; }\n'),
}


def ours(name, body):
    if name in OURS:
        at, put = OURS[name]
        if body.count(at) != 1:
            raise Bad(f'{name}: not as it was: where does our part go?')
        body = body.replace(at, at + put)
    return body


def prepare(text):
    text = re.sub(r'/\*.*?\*/', '', text)
    text = text.replace('const uint32_t entry_lr = R(14);', '')
    # uses of the carry that are none: kept as it is, or given to a shift whose carry goes nowhere
    text = text.replace('c->c = c->c;', '')
    text = re.sub(r'uint32_t sc = c->c;(?!.*c->c = sc)', 'uint32_t sc = 0;', text)
    # the stack pointer is always a multiple of 4: no rotation of what is read there
    text = re.sub(r'(uint32_t base = R\(13\); uint32_t moved = base \+ (\d+)u; uint32_t ea = moved; uint32_t v = )ntr_ldr',
                  lambda m: m.group(1) + ('ntr_rd32' if int(m.group(2)) % 4 == 0 else 'ntr_ldr'), text)
    body = Parser(blocks(text)).block()
    for n in flat(body):
        if n.kind == 'simple':
            block_effects(n)
    return body


def survey(args):
    """Which functions look at the flags they are entered with, and after which calls the flags are looked at: in
    `only` (None: every function), with the functions of `returning` giving their flags back."""
    path, only, returning = args
    entries, after = [], []
    for name, body in functions(path):
        if name is None or (only is not None and name not in only):
            continue
        try:
            entry, nodes = analyse(prepare(body))
        except Bad as e:
            raise Bad(f'{path}: {name}: {e}')
        out = NZCV if name in returning else 0
        liveness(nodes, lambda n: out if n.kind in ('return', 'if') else 0)
        if entry.live & NZCV:
            entries.append((name, entry.live & NZCV))
        for n in nodes:
            if n.sync and n.kind != 'jump' and n.lout & NZCV and n.callee != 'ntr_get_cpsr':
                after.append((name, n.callee, n.lout & NZCV))
    return entries, after


def rewrite(args):
    path, out_dir, flags_in, returning = args
    out, flags_out = [], 0

    def flags(n):
        if n.kind in ('return', 'if'):
            return flags_out
        if n.callee in ('ntr_get_cpsr', 'ntr_set_cpsr') or n.callee.startswith('ph_'):
            return NZCV  # (these look at them, or leave them as they were)
        return flags_in.get(n.callee, 0)

    for name, body in functions(path):
        if name is None:
            out.append(body.rstrip('\n').replace('#include "funcs.h"', '#include "funcs.h"\n#include "fast.h"'))
            continue
        tree = prepare(body)
        entry, nodes = analyse(tree)
        flags_out = NZCV if name in returning else 0
        liveness(nodes, flags)
        used = 0
        for n in nodes:
            used |= n.use | n.defs | n.live | n.lout
        out.append(f'void {name}(NtrCpu* c) {{')
        out.append('    FAST_ENTER();')
        # (the locals with what the function needs of the registers it is entered with)
        regs = [f'r{i}' + (f' = R({i})' if entry.live >> i & 1 else '') for i in range(15) if used >> i & 1]
        regs += [f'f{k}' + (f' = c->{k}' if entry.live & b else '') for k, b in FLAG.items() if used & b]
        # (upstream polls first, with nothing changed yet)
        first = [n for n in tree if n.kind != 'none']
        if first and first[0].kind == 'poll':
            out.append('    POLL();')
            tree = tree[tree.index(first[0]) + 1:]
        if regs:
            out.append('    uint32_t ' + ', '.join(regs) + ';')
        emit(tree, flags, out, 1, waits_in(flat(tree)))
        out.append('    ' + store((nodes[-1].din if nodes[-1].preds else 0) & (REGS | flags_out)) + 'SYNC();')
        out.append('}')
        out.append('')
    text = '\n'.join(out) + '\n'
    dst = os.path.join(out_dir, os.path.basename(path))
    open(dst, 'w', newline='\n').write(text)  # (the same file on Windows too)
    return len(out)


def main():
    src, dst = sys.argv[1], sys.argv[2]
    os.makedirs(dst, exist_ok=True)
    paths = sorted(glob.glob(os.path.join(src, 'funcs_*.c')))
    with multiprocessing.Pool() as pool:
        surveys = pool.map(survey, [(p, None, ()) for p in paths], 1)
        entries = {n: f for e, _ in surveys for n, f in e}
        after = {a for _, s in surveys for a in s}
        # the functions whose flags the caller looks at, and those they end in
        returning = {a[1] for a in after if a[1].startswith('fn_')}
        while True:
            more = {a for _, s in pool.map(survey, [(p, returning, returning) for p in paths], 1) for a in s}
            after |= more
            grown = returning | {a[1] for a in more if a[1].startswith('fn_')}
            if grown == returning:
                break
            returning = grown
        # (after a computed call the flags mean nothing to a compiler: taken not to be looked at)
        computed = sorted(a for a in after if not a[1].startswith('fn_') and not a[1].startswith('ph_'))
        print(f'arm9_opt: {len(paths)} files; {len(entries)} functions look at the flags they are entered with, '
              f'{len(returning)} return theirs to a caller that looks at them')
        for name, callee, f in computed:
            print(f'arm9_opt: {name}: looks at flags {f >> 16:x} after {callee}')
        pool.map(rewrite, [(p, dst, entries, returning) for p in paths], 1)


if __name__ == '__main__':
    main()
