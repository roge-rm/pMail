#!/usr/bin/env python3
"""Turns preprocessed C99 (gcc -E output) into C89 that SHCL 11 builds, for
mbedTLS on Windows CE 2.0.

  c99to89.py IN.i OUT.c

What it changes:
- a declaration after a statement: a '{' goes before it and a '}' at the
  end of its block, so the scope and initialisers are as they were
- for (int i = 0; ...) S: { int i = 0; for (; ...) S }
- designated initialisers: written out in member order, with 0 for the
  members not named
- long long to __int64, the LL and ULL suffixes to i64 and ui64, inline to
  __inline, restrict dropped
- gcc's line markers to #line
It works on tokens and knows the typedef names, so it only follows C as
mbedTLS writes it; anything it can't place stops it with an error.
"""
import re
import sys

TOKEN = re.compile(r'''
  (?P<dir>(?m:^[ \t]*\#[^\n]*))
 |(?P<ws>[ \t\r\n]+)
 |(?P<id>[A-Za-z_]\w*)
 |(?P<num>\.?\d(?:[eEpP][+-]|[\w.])*)
 |(?P<str>L?"(?:\\.|[^"\\\n])*")
 |(?P<chr>L?'(?:\\.|[^'\\\n])*')
 |(?P<punct>\.\.\.|<<=|>>=|->|\+\+|--|<<|>>|<=|>=|==|!=|&&|\|\||[*/%+\-&^|]=|\#\#|[^\s])
''', re.X)

TYPE_KW = {'void', 'char', 'short', 'int', 'long', 'float', 'double', 'signed',
           'unsigned', '_Bool', '__int64', 'struct', 'union', 'enum', 'const',
           'volatile', 'static', 'extern', 'register', 'auto', 'typedef',
           '__inline', 'inline'}
KEYWORDS = TYPE_KW | {'if', 'else', 'for', 'while', 'do', 'switch', 'case',
                      'default', 'return', 'goto', 'break', 'continue', 'sizeof'}


class Fail(Exception):
    pass


class Conv:
    def __init__(self, text):
        self.toks = []  # [kind, text]
        pos = 0
        while pos < len(text):
            m = TOKEN.match(text, pos)
            if not m:
                raise Fail('bad character at %d' % pos)
            self.toks.append([m.lastgroup, m.group()])
            pos = m.end()
        self.sig = [i for i, t in enumerate(self.toks) if t[0] not in ('ws', 'dir')]
        self.before = {}
        self.after = {}
        self.dropped = set()
        self.typedefs = set()
        self.structs = {}    # 'struct tag' -> [(member, type tokens)]
        self.tdtype = {}     # typedef name -> base type tokens
        self.enums = {}      # enum constant -> value, None if not worked out
        self.fixups()

    # token helpers over the significant tokens; k indexes self.sig
    def t(self, k):
        return self.toks[self.sig[k]][1] if k < len(self.sig) else ''

    def kind(self, k):
        return self.toks[self.sig[k]][0] if k < len(self.sig) else ''

    def where(self, k):
        i = self.sig[min(k, len(self.sig) - 1)]
        line, name = 0, '?'
        for j in range(i, -1, -1):
            if self.toks[j][0] == 'dir':
                m = re.match(r'\s*#\s*(?:line\s+)?(\d+)\s+"([^"]*)"', self.toks[j][1])
                if m:
                    nl = sum(self.toks[x][1].count('\n') for x in range(j + 1, i))
                    return '%s:%d' % (m.group(2), int(m.group(1)) + nl - 1)
        return '%s:%d' % (name, line)

    def fail(self, k, msg):
        raise Fail('%s: %s (at %r)' % (self.where(k), msg, ' '.join(self.t(x) for x in range(k, k + 8))))

    def ins_before(self, k, s):
        self.before.setdefault(self.sig[k], []).append(s)

    def ins_after(self, k, s):
        self.after.setdefault(self.sig[k], []).append(s)

    def fixups(self):
        # __attribute__ (( ... )) goes
        k = 0
        sig = self.sig
        while k < len(sig):
            if self.toks[sig[k]][1] == '__attribute__':
                d = 0
                j = k + 1
                while True:
                    x = self.toks[sig[j]][1]
                    if x == '(':
                        d += 1
                    elif x == ')':
                        d -= 1
                        if d == 0:
                            break
                    j += 1
                for y in range(k, j + 1):
                    self.dropped.add(sig[y])
                k = j
            k += 1
        self.sig = [i for i in self.sig if i not in self.dropped]
        prev = None
        for i in self.sig:
            kind, text = self.toks[i]
            if kind == 'num':
                m = re.match(r'(?i)(.*?)(ull|llu|ll)$', text)
                if m and not re.match(r'(?i)0x[0-9a-f]*$', text):
                    self.toks[i][1] = m.group(1) + ('ui64' if 'u' in m.group(2).lower() else 'i64')
                elif m:
                    self.toks[i][1] = m.group(1) + ('ui64' if 'u' in m.group(2).lower() else 'i64')
            elif kind == 'id':
                if text == 'long' and prev is not None and self.toks[prev][1] == 'long':
                    self.toks[prev][1] = '__int64'
                    self.dropped.add(i)
                    continue
                if text == 'inline' or text == '__inline__':
                    self.toks[i][1] = '__inline'
                elif text in ('restrict', '__restrict', '__restrict__'):
                    self.dropped.add(i)
                    continue
            prev = i
        self.sig = [i for i in self.sig if i not in self.dropped]

    # matching close for the open at k
    def match(self, k):
        o = self.t(k)
        c = {'(': ')', '[': ']', '{': '}'}[o]
        d = 0
        while k < len(self.sig):
            x = self.t(k)
            if x == o:
                d += 1
            elif x == c:
                d -= 1
                if d == 0:
                    return k
            k += 1
        self.fail(k, 'no match for ' + o)

    def is_type_start(self, k):
        x = self.t(k)
        if x in TYPE_KW:
            return True
        if x in self.typedefs:
            n = self.t(k + 1)
            return self.kind(k + 1) == 'id' or n in ('*', '(')
        return False

    # ---- declarations ----
    def decl(self, k, file_scope=False):
        """Declaration or function definition from k; returns index after it."""
        start = k
        is_td = False
        names = []
        base = []         # base type tokens of the first declarator
        in_base = True
        got_name = False
        depth = 0
        while True:
            x = self.t(k)
            if x == '':
                self.fail(start, 'end of file in a declaration')
            if x == 'typedef' and depth == 0:
                is_td = True
            if x in ('struct', 'union', 'enum') and depth == 0:
                tag = None
                j = k + 1
                if self.kind(j) == 'id':
                    tag = self.t(j)
                    j += 1
                if in_base:
                    base.append(x)
                    if tag:
                        base.append(tag)
                if self.t(j) == '{':
                    e = self.match(j)
                    if x == 'enum':
                        self.enum_body(j + 1, e)
                    else:
                        mem = self.members(j + 1, e)
                        if tag:
                            self.structs[x + ' ' + tag] = mem
                        if in_base:
                            base.append(('body', mem))
                    k = e + 1
                else:
                    k = j
                continue
            if depth == 0 and x == '=':
                # initialiser: to the next ',' or ';' at depth 0
                arr = self.t(k - 1) == ']'
                k += 1
                if self.t(k) == '{':
                    e = self.match(k)
                    ty = self.decl_type(base, start)
                    self.init(k, e, ['@array', ty] if arr else ty)
                    k = e + 1
                else:
                    e = self.expr_end(k, (',', ';'))
                    cl = self.literal(k, e)
                    if cl:
                        # T x = ((T){...}): keep only the braces
                        c0, c1, b0, b1 = cl
                        for y in range(k, e):
                            if not b0 <= y <= b1:
                                self.dropped.add(self.sig[y])
                        self.init(b0, b1, self.cast_type(c0, c1))
                    k = e
                continue
            if depth == 0 and x == '{':
                if not file_scope:
                    self.fail(k, 'function body in a block')
                return self.block(k)
            if x == '(':
                depth += 1
            elif x == ')':
                depth -= 1
            elif x == '[':
                depth += 1
            elif x == ']':
                depth -= 1
            elif depth == 0 and x == ',':
                got_name = False
                in_base = False
            elif depth == 0 and x == ';':
                if is_td:
                    for n in names:
                        self.typedefs.add(n)
                        self.tdtype[n] = base
                return k + 1
            if self.kind(k) == 'id' and x not in KEYWORDS:
                if x in self.typedefs and not got_name and in_base and not any(
                        isinstance(b, str) and b not in ('const', 'volatile', 'static', 'extern', 'typedef', 'register')
                        for b in base):
                    base.append(x)
                elif not got_name and self.t(k - 1) not in ('struct', 'union', 'enum'):
                    got_name = True
                    in_base = False
                    names.append(x)
            elif x in TYPE_KW and in_base:
                base.append(x)
            k += 1

    def enum_body(self, k, end):
        v = -1
        while k < end:
            name = self.t(k)
            e = self.expr_end(k, (',',), end)
            if self.t(k + 1) == '=':
                v = self.value(k + 2, e)
            elif v is not None:
                v = v + 1
            self.enums[name] = v
            k = e + 1

    def value(self, a, b):
        """Value of a constant expression of numbers and enum constants, or None."""
        parts = []
        for x in range(a, b):
            t = self.t(x)
            if self.kind(x) == 'num':
                t = re.sub(r'(?i)(ui64|i64|[ul]+)$', '', t)
                if re.match(r'0[0-7]+$', t):
                    t = '0o' + t[1:]
            elif self.kind(x) == 'id':
                if self.enums.get(t) is None:
                    return None
                t = str(self.enums[t])
            elif t not in ('+', '-', '*', '<<', '>>', '|', '&', '(', ')', '~'):
                return None
            parts.append(t)
        try:
            return int(eval(' '.join(parts), {'__builtins__': {}}))
        except Exception:
            return None

    def decl_type(self, base, k):
        return [b for b in base if b not in ('const', 'volatile', 'static', 'extern', 'register', 'typedef')]

    def members(self, k, end):
        """Member names and type tokens of a struct body from k to end."""
        mem = []
        while k < end:
            base = []
            got = []
            depth = 0
            while k < end and not (depth == 0 and self.t(k) == ';'):
                x = self.t(k)
                if x in ('struct', 'union', 'enum'):
                    tag = None
                    j = k + 1
                    if self.kind(j) == 'id':
                        tag = self.t(j)
                        j += 1
                    base += [x] + ([tag] if tag else [])
                    if self.t(j) == '{':
                        e = self.match(j)
                        if x != 'enum':
                            sub = self.members(j + 1, e)
                            if tag:
                                self.structs[x + ' ' + tag] = sub
                            base.append(('body', sub))
                        k = e + 1
                    else:
                        k = j
                    continue
                if x in '([':
                    depth += 1
                elif x in ')]':
                    depth -= 1
                elif depth == 0 and x == ',':
                    pass
                elif self.kind(k) == 'id' and x not in KEYWORDS:
                    if x in self.typedefs and not got and not [b for b in base if b not in ('const', 'volatile')]:
                        base.append(x)
                    elif (not got and depth <= 1) or (depth == 0 and self.t(k - 1) == ','):
                        got.append(x)
                elif x in TYPE_KW:
                    base.append(x)
                if depth == 0 and x == ':':
                    # bit field width
                    while k < end and self.t(k) not in (',', ';'):
                        k += 1
                    continue
                k += 1
            # anonymous struct or union member: its members are this one's
            for g in got:
                mem.append((g, base))
            if not got and base and isinstance(base[-1], tuple):
                mem.append((None, base))
            k += 1
        return mem

    def resolve(self, ty):
        """Member list for a type's tokens, or None if it isn't a struct."""
        for _ in range(20):
            body = [b for b in ty if isinstance(b, tuple)]
            if body:
                return body[0][1]
            names = [b for b in ty if isinstance(b, str) and b not in
                     ('const', 'volatile', 'static', 'extern', 'register', 'typedef')]
            if len(names) >= 2 and names[0] in ('struct', 'union'):
                return self.structs.get(names[0] + ' ' + names[1])
            if len(names) == 1 and names[0] in self.tdtype:
                ty = self.tdtype[names[0]]
                continue
            return None
        return None

    def init(self, k, end, ty):
        """Initialiser braces from k to end for a value of type ty."""
        # elements at this level
        elems = []
        j = k + 1
        while j < end:
            e = self.expr_end(j, (',',), end)
            elems.append((j, e))
            j = e + 1
        desig = [(a, b) for a, b in elems if self.t(a) in ('.', '[')]
        # an array's elements all have its element type
        arr = ty[1] if ty and ty[0] == '@array' else None
        if not desig:
            # recurse into nested braces positionally, with what we know
            mem = self.resolve(ty) if ty and arr is None else None
            for n, (a, b) in enumerate(elems):
                if self.t(a) == '{':
                    sub = arr
                    if mem is not None and n < len(mem):
                        sub = mem[n][1]
                    self.init(a, self.match(a), sub)
            return
        if self.t(desig[0][0]) == '[':
            if len(desig) != len(elems):
                self.fail(k, 'designated and positional mixed')
            vals = {}
            for a, b in elems:
                if self.t(a) != '[':
                    self.fail(a, 'designator not understood')
                c = self.match(a)
                n = self.value(a + 1, c)
                if n is None or self.t(c + 1) != '=':
                    self.fail(a, 'array index not worked out')
                v0 = c + 2
                if self.t(v0) == '{':
                    self.init(v0, self.match(v0), arr)
                vals[n] = (v0, b)
            parts = []
            for n in range(max(vals) + 1):
                parts.append(self.text_range(*vals[n]) if n in vals else '0')
            self.replace_inside(k, end, parts)
            return
        mem = self.resolve(ty) if ty and arr is None else None
        if mem is None:
            self.fail(k, 'designated initialiser for a type not known')
        names = [m[0] for m in mem]
        if None in names:
            self.fail(k, 'designated initialiser with an anonymous member')
        if len(desig) != len(elems):
            self.fail(k, 'designated and positional mixed')
        vals = {}
        for a, b in elems:
            if self.t(a + 1) not in names or self.t(a + 2) != '=':
                self.fail(a, 'designator not understood')
            name = self.t(a + 1)
            v0 = a + 3
            if self.t(v0) == '{':
                self.init(v0, self.match(v0), dict(mem)[name])
            vals[name] = (v0, b)
        last = max(names.index(n) for n in vals)
        # rebuild: drop everything inside the braces, then write it out in order
        parts = []
        for n in names[:last + 1]:
            if n in vals:
                a, b = vals[n]
                parts.append(self.text_range(a, b))
            else:
                parts.append('0')
        self.replace_inside(k, end, parts)

    def replace_inside(self, k, end, parts):
        for x in range(k + 1, end):
            self.dropped.add(self.sig[x])
            self.before.pop(self.sig[x], None)
            self.after.pop(self.sig[x], None)
        self.ins_after(k, ' ' + ', '.join(parts) + ' ')

    def literal(self, a, b):
        """A compound literal making up all of a..b (in parens or not):
        (cast open, cast close, brace open, brace close), or None."""
        n = 0
        while self.t(a + n) == '(' and self.match(a + n) == b - 1 - n:
            if (self.is_type_start(a + n + 1) or self.t(a + n + 1) in self.typedefs) and \
                    self.t(self.match(a + n) + 1) == '{':
                break
            n += 1
        c0 = a + n
        if self.t(c0) != '(' or not (self.is_type_start(c0 + 1) or self.t(c0 + 1) in self.typedefs):
            return None
        c1 = self.match(c0)
        if self.t(c1 + 1) != '{':
            return None
        b1 = self.match(c1 + 1)
        if b1 != b - 1 - n:
            return None
        return c0, c1, c1 + 1, b1

    def cast_type(self, c0, c1):
        return [self.t(x) for x in range(c0 + 1, c1) if self.t(x) not in ('const', 'volatile')]

    def text_range(self, a, b):
        out = []
        for x in range(a, b):
            i = self.sig[x]
            out += self.before.get(i, [])
            if i not in self.dropped:
                out.append(self.toks[i][1])
            out += self.after.get(i, [])
        return ' '.join(out)

    def expr_end(self, k, stops, limit=None):
        """Index of the first stop token at depth 0 from k."""
        while True:
            if limit is not None and k >= limit:
                return limit
            x = self.t(k)
            if x == '':
                self.fail(k, 'end of file in an expression')
            if x in stops:
                return k
            if x in '([{':
                k = self.match(k)
            k += 1

    # ---- statements ----
    def block(self, k):
        """Compound statement at k ('{'); returns index after its '}'."""
        k += 1
        extra = 0
        seen = False
        while self.t(k) != '}':
            if self.t(k) == '':
                self.fail(k, 'end of file in a block')
            if self.is_type_start(k):
                if seen:
                    self.ins_before(k, '{ ')
                    extra += 1
                    seen = False
                k = self.decl(k)
            else:
                k = self.stmt(k)
                seen = True
        if extra:
            self.ins_before(k, '}' * extra + ' ')
        return k + 1

    def paren(self, k):
        if self.t(k) != '(':
            self.fail(k, 'expected (')
        self.scan_expr(k + 1, self.match(k))
        return self.match(k) + 1

    def scan_expr(self, a, b):
        for x in range(a, b):
            if self.t(x) == '{':
                self.fail(x, 'braces in an expression (compound literal?)')

    def stmt(self, k):
        x = self.t(k)
        if x == '{':
            return self.block(k)
        if x == ';':
            return k + 1
        if x == 'if':
            k = self.stmt(self.paren(k + 1))
            if self.t(k) == 'else':
                k = self.stmt(k + 1)
            return k
        if x in ('while', 'switch'):
            return self.stmt(self.paren(k + 1))
        if x == 'do':
            k = self.stmt(k + 1)
            if self.t(k) != 'while':
                self.fail(k, 'do without while')
            k = self.paren(k + 1)
            return k + 1
        if x == 'for':
            p = k + 1
            if self.t(p) != '(':
                self.fail(p, 'for without (')
            close = self.match(p)
            if self.is_type_start(p + 1):
                semi = self.expr_end(p + 1, (';',))
                moved = self.text_range(p + 1, semi)
                for y in range(p + 1, semi):
                    self.dropped.add(self.sig[y])
                self.ins_before(k, '{ ' + moved + '; ')
                end = self.stmt(close + 1)
                self.ins_after(end - 1, ' }')
                return end
            self.scan_expr(p + 1, close)
            return self.stmt(close + 1)
        if x == 'case':
            e = self.expr_end(k + 1, (':',))
            return e + 1
        if x == 'default' and self.t(k + 1) == ':':
            return k + 2
        if self.kind(k) == 'id' and self.t(k + 1) == ':' and x not in KEYWORDS:
            return k + 2
        e = self.expr_end(k, (';',))
        eq = self.expr_end(k, ('=',), e)
        cl = self.literal(eq + 1, e) if eq < e else None
        if cl:
            # lhs = (T){...}; becomes { T pm_cl = {...}; lhs = pm_cl; }
            c0, c1, b0, b1 = cl
            self.init(b0, b1, self.cast_type(c0, c1))
            ty = self.text_range(c0 + 1, c1)
            br = self.text_range(b0, b1 + 1)
            lhs = self.text_range(k, eq)
            for y in range(k, e):
                self.dropped.add(self.sig[y])
            self.ins_before(k, '{ %s pm_cl = %s; %s = pm_cl' % (ty, br, lhs))
            self.ins_after(e, ' }')
            return e + 1
        self.scan_expr(k, e)
        return e + 1

    def run(self):
        k = 0
        while k < len(self.sig):
            if self.t(k) == ';':
                k += 1
                continue
            k = self.decl(k, file_scope=True)

    def output(self):
        out = []
        for i, (kind, text) in enumerate(self.toks):
            out += self.before.get(i, [])
            if kind == 'dir':
                m = re.match(r'\s*#\s*(\d+)\s+("[^"]*")', text)
                if m:
                    text = '#line %s %s' % (m.group(1), m.group(2))
                elif re.match(r'\s*#\s*pragma\b', text):
                    text = ''
            if i not in self.dropped:
                out.append(text)
            out += self.after.get(i, [])
        return ''.join(out)


def main():
    src, dst = sys.argv[1], sys.argv[2]
    with open(src) as f:
        c = Conv(f.read())
    try:
        c.run()
    except Fail as e:
        sys.stderr.write('c99to89: %s: %s\n' % (src, e))
        sys.exit(1)
    with open(dst, 'w') as f:
        f.write(c.output())


if __name__ == '__main__':
    main()
