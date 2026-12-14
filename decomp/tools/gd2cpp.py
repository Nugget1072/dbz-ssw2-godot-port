#!/usr/bin/env python3
"""gd2cpp.py - the translated game (scripts/gen/ds_game.gd) as C++ for the native backend (part 46, audit phase 1).

The input is the generated GDScript subset ghidra2gd.py emits (the tested reference build); the output computes the
same values with the same 64-bit integer semantics, so the C++ build is state-identical to the GDScript build
(checked by `ssw2.py hashcheck`). Usage:
    python gd2cpp.py ds_game.gd OUTDIR [--chunks N]
writes OUTDIR/ds_game_gen_<k>.cpp (function bodies) + OUTDIR/ds_game_gen.h (prototypes, index) +
OUTDIR/ds_game_gen_table.cpp (address table, aliases) and scripts/gen/ds_game_native.gd is written by --stubs PATH.

Semantics mirrored (GDScript int = int64):
- + - * and unary - wrap in two's complement (done through unsigned arithmetic: no C++ undefined behaviour);
  << through uint64; >> arithmetic; & | ^ ~ as is; comparisons give bool; `x if c else y`; and / or / not.
- break inside `match` leaves the enclosing loop (GDScript), so it becomes a goto past that loop; continue continues it.
- M.decode_* / M.encode_* on the RAM buffer with PackedByteArray's bounds rule (out of range: 0 / no write).
- _ld / _st / io_read / io_write / _icall / _hle / _fast_call / _set_i / coprocessor_moveto: the runtime (ds_game_rt.h).
- calls f_X(...) go through the hook table: a function overridden in GDScript (QoL, fast paths, HLE) is called there.
"""
import os, re, sys

# ---------------------------------------------------------------------------------------------------------- lexer
TOK = re.compile(r"\s*(?:(0x[0-9A-Fa-f]+|\d+)|([A-Za-z_][A-Za-z_0-9]*)|(<<|>>|==|!=|<=|>=|&&|\|\||[-+*/%&|^~<>()\[\],.:=!]))")


def tokens(s):
    out = []
    i = 0
    s = s.rstrip()
    while i < len(s):
        m = TOK.match(s, i)
        if not m or m.end() == i:
            if s[i:].strip() == "":
                break
            raise SyntaxError("bad token at %r" % s[i:i + 30])
        i = m.end()
        if m.group(1) is not None:
            out.append(("num", int(m.group(1), 0)))
        elif m.group(2) is not None:
            out.append(("id", m.group(2)))
        else:
            out.append(("op", m.group(3)))
    return out


# --------------------------------------------------------------------------------------------- expression parser
# GDScript 4 precedence, lowest first: ternary < or < and < not < in < comparison < | < ^ < & < shift < + - < * / %
# < unary (- + ~) < call / attribute / subscript
BIN = [
    (("or", "||"), "or"),
    (("and", "&&"), "and"),
    ((), "not"),
    (("<", ">", "==", "!=", "<=", ">="), "cmp"),
    (("|",), "|"),
    (("^",), "^"),
    (("&",), "&"),
    (("<<", ">>"), "shift"),
    (("+", "-"), "add"),
    (("*", "/", "%"), "mul"),
]


class P:
    def __init__(self, toks):
        self.t = toks
        self.i = 0

    def peek(self, k=0):
        return self.t[self.i + k] if self.i + k < len(self.t) else ("eof", None)

    def take(self):
        t = self.peek()
        self.i += 1
        return t

    def expect(self, kind, val=None):
        t = self.take()
        if t[0] != kind or (val is not None and t[1] != val):
            raise SyntaxError("expected %s %s got %s" % (kind, val, t))
        return t

    def is_(self, kind, val):
        t = self.peek()
        return t[0] == kind and t[1] == val

    def expr(self):
        e = self.level(0)
        if self.is_("id", "if"):                       # x if c else y
            self.take()
            c = self.level(0)
            self.expect("id", "else")
            f = self.expr()
            return ("?", c, e, f)
        return e

    def level(self, k):
        if k == len(BIN):
            return self.unary()
        ops, name = BIN[k]
        if name == "not":
            if self.is_("id", "not") or self.is_("op", "!"):
                self.take()
                return ("not", self.level(k))
            return self.level(k + 1)
        a = self.level(k + 1)
        while True:
            t = self.peek()
            hit = None
            if t[0] == "op" and t[1] in ops:
                hit = t[1]
            elif t[0] == "id" and t[1] in ops:
                hit = t[1]
            if hit is None:
                return a
            self.take()
            b = self.level(k + 1)
            if name == "cmp" and a[0] == "cmp":
                raise SyntaxError("chained comparison")
            a = (name, hit, a, b) if name in ("cmp", "shift", "add", "mul", "or", "and") else (hit, a, b)

    def unary(self):
        t = self.peek()
        if t == ("op", "-"):
            self.take()
            return ("neg", self.unary())
        if t == ("op", "+"):
            self.take()
            return self.unary()
        if t == ("op", "~"):
            self.take()
            return ("bnot", self.unary())
        return self.postfix()

    def postfix(self):
        e = self.atom()
        while True:
            if self.is_("op", "("):
                self.take()
                args = []
                if not self.is_("op", ")"):
                    while True:
                        args.append(self.expr())
                        if self.is_("op", ","):
                            self.take()
                            continue
                        break
                self.expect("op", ")")
                e = ("call", e, args)
            elif self.is_("op", "."):
                self.take()
                e = ("attr", e, self.expect("id")[1])
            elif self.is_("op", "["):
                self.take()
                i = self.expr()
                self.expect("op", "]")
                e = ("index", e, i)
            else:
                return e

    def atom(self):
        t = self.take()
        if t[0] == "num":
            return ("num", t[1])
        if t[0] == "id":
            if t[1] in ("true", "false"):
                return ("num", 1 if t[1] == "true" else 0)
            if t[1] == "null":
                return ("null",)
            return ("name", t[1])
        if t == ("op", "("):
            e = self.expr()
            self.expect("op", ")")
            return ("paren", e)
        raise SyntaxError("unexpected %s" % (t,))


def parse_expr(s):
    p = P(tokens(s))
    e = p.expr()
    if p.peek()[0] != "eof":
        raise SyntaxError("trailing tokens in %r: %s" % (s, p.t[p.i:]))
    return e


# ------------------------------------------------------------------------------------------------- C++ emission
DECODE = {"decode_u8": ("u8", 1), "decode_s8": ("s8", 1), "decode_u16": ("u16", 2), "decode_s16": ("s16", 2),
          "decode_u32": ("u32", 4), "decode_s32": ("s32", 4), "decode_s64": ("s64", 8), "decode_u64": ("s64", 8)}
ENCODE = {"encode_u8": 1, "encode_s8": 1, "encode_u16": 2, "encode_s16": 2, "encode_u32": 4, "encode_s32": 4,
          "encode_s64": 8, "encode_u64": 8}
RT_CALLS = {"_ld": 3, "_st": 3, "io_read": 2, "io_write": 3, "_div": 2, "clampi": 3, "mini": 2, "maxi": 2, "_set_i": 2,
            "coprocessor_moveto": None, "absi": 1}


def lit(v):
    if v > 0x7FFFFFFFFFFFFFFF:
        return "(int64_t)0x%XULL" % v
    if v > 0xFFFF:
        return "0x%XLL" % v
    return "%dLL" % v


class Fn:
    def __init__(self, conv, name, params, lines):
        self.conv = conv
        self.name = name
        self.params = params
        self.lines = lines          # [(indent, text)]
        self.out = []
        self.nlabel = 0
        self.locals = set(params)

    def x(self, e):                 # expression -> C++ (int64_t or bool valued)
        k = e[0]
        if k == "num":
            return lit(e[1])
        if k == "null":
            raise SyntaxError("null outside the _fast_call pattern")
        if k == "name":
            n = e[1]
            if n in self.locals:
                return n
            if n == "_sp":
                return "c.sp"
            if n == "_fast_on":
                return "c.fast_on"
            raise SyntaxError("unknown name %s in %s" % (n, self.name))
        if k == "paren":
            return self.x(e[1])
        if k == "neg":
            return "rt::neg(%s)" % self.x(e[1])
        if k == "bnot":
            return "(~%s)" % self.i(e[1])
        if k == "not":
            return "(!%s)" % self.b(e[1])
        if k == "add":
            return "rt::%s(%s, %s)" % ("add" if e[1] == "+" else "sub", self.i(e[2]), self.i(e[3]))
        if k == "mul":
            if e[1] != "*":
                raise SyntaxError("operator %s" % e[1])
            return "rt::mul(%s, %s)" % (self.i(e[2]), self.i(e[3]))
        if k == "shift":
            return "rt::%s(%s, %s)" % ("shl" if e[1] == "<<" else "shr", self.i(e[2]), self.i(e[3]))
        if k in ("&", "|", "^"):
            return "(%s %s %s)" % (self.i(e[1]), k, self.i(e[2]))
        if k == "cmp":
            return "(%s %s %s)" % (self.i(e[2]), e[1], self.i(e[3]))
        if k == "and":
            return "(%s && %s)" % (self.b(e[2]), self.b(e[3]))
        if k == "or":
            return "(%s || %s)" % (self.b(e[2]), self.b(e[3]))
        if k == "?":
            return "(%s ? %s : %s)" % (self.b(e[1]), self.i(e[2]), self.i(e[3]))
        if k == "call":
            return self.call(e)
        raise SyntaxError("expression %s" % (k,))

    def i(self, e):                 # int64 context (bools convert to 0 / 1, as GDScript does in int operations)
        s = self.x(e)
        return "(int64_t)%s" % s if e[0] in ("cmp", "and", "or", "not") else s

    def b(self, e):                 # condition context: GDScript truthiness of an int
        return self.x(e)

    def args(self, a, n=None):
        return ", ".join(self.i(v) for v in a)

    def call(self, e):
        f, a = e[1], e[2]
        if f[0] == "attr" and f[1] == ("name", "M"):
            m = f[2]
            if m in DECODE:
                t, _ = DECODE[m]
                return "rt::rd_%s(c, %s)" % (t, self.i(a[0]))
            raise SyntaxError("M.%s as a value" % m)
        if f[0] != "name":
            raise SyntaxError("call of %s" % (f,))
        n = f[1]
        if n.startswith("f_"):
            addr = int(n[2:], 16)
            idx = self.conv.index.get(addr)
            if idx is None:
                raise SyntaxError("call of unknown %s" % n)
            if len(a) > 12:
                raise SyntaxError("too many arguments")
            vals = [self.i(v) for v in a] + ["0"] * (12 - len(a))
            return "CALLF(%d, %s, %s)" % (idx, n, ", ".join(vals))
        if n == "_ld":
            return "rt::ld(c, %s, %s, %s)" % (self.i(a[0]), self.i(a[1]), self.i(a[2]))
        if n == "io_read":
            return "rt::io_read(c, %s, %s)" % (self.i(a[0]), self.i(a[1]))
        if n == "_div":
            return "rt::div(%s, %s)" % (self.i(a[0]), self.i(a[1]))
        if n in ("clampi", "mini", "maxi", "absi", "CONCAT11", "CONCAT22", "CONCAT31", "CONCAT44", "CARRY4", "SCARRY4",
                 "SBORROW4", "LZCOUNT"):
            return "rt::%s(%s)" % (n, self.args(a))
        if n in ("__swi", "software_interrupt", "coprocessor_movefrom"):
            return "0LL"            # DSCoreBase: return 0, no effect
        if n == "_set_i":
            return "rt::set_i(c, %s)" % self.args(a)
        if n in ("_icall", "_hle"):
            vals = [self.i(v) for v in a[1:]] + ["0"] * (8 - (len(a) - 1))
            return "rt::%s(c, %s, %s)" % (n[1:], self.i(a[0]), ", ".join(vals))
        if n == "coprocessor_moveto":
            return "0LL"            # DSCoreBase.coprocessor_moveto returns 0 and does nothing
        raise SyntaxError("call of %s in %s" % (n, self.name))

    def stmt_call(self, s):         # a call as a statement
        e = parse_expr(s)
        if e[0] in ("num", "name"):
            return ";"              # a bare value (Ghidra's discarded expression): no effect
        if e[0] != "call":
            raise SyntaxError("statement %r" % s)
        f, a = e[1], e[2]
        if f[0] == "attr" and f[1] == ("name", "M") and f[2] in ENCODE:
            return "rt::wr%d(c, %s, %s);" % (ENCODE[f[2]] * 8, self.i(a[0]), self.i(a[1]))
        if f == ("name", "_st"):
            return "rt::st(c, %s, %s, %s);" % (self.i(a[0]), self.i(a[1]), self.i(a[2]))
        if f == ("name", "io_write"):
            return "rt::io_write(c, %s, %s, %s);" % (self.i(a[0]), self.i(a[1]), self.i(a[2]))
        return "(void)%s;" % self.x(e)

    def label(self):
        self.nlabel += 1
        return "L%d" % self.nlabel

    def emit(self, ind, s):
        self.out.append("\t" * ind + s)

    def block(self, k, ind, cind, stack):
        """translate lines[k:] at indent `ind` (C++ indent cind); stack = enclosing constructs; returns next k"""
        L = self.lines
        while k < len(L):
            lind, s = L[k]
            if lind < ind:
                return k
            if lind > ind:
                raise SyntaxError("unexpected indent in %s: %r" % (self.name, s))
            m = re.match(r"var (\w+): (\w+) = (.*)$", s)
            if m:
                nm, ty, val = m.groups()
                if ty == "Variant":
                    # var _fr: Variant = _fast_call(ADDR, a, b, c) / if _fr != null: / return _fr
                    fc = parse_expr(val)
                    assert fc[0] == "call" and fc[1] == ("name", "_fast_call"), s
                    assert L[k + 1][1] == "if %s != null:" % nm and L[k + 2][1] == "return %s" % nm, (s, L[k + 1], L[k + 2])
                    av = [self.i(v) for v in fc[2]]
                    self.emit(cind, "{ int64_t %s; if (rt::fast_call(c, %s, &%s)) return %s; }" % (nm, ", ".join(av), nm, nm))
                    k += 3
                    continue
                if ty != "int":
                    raise SyntaxError("var type %s" % ty)
                self.locals.add(nm)
                self.emit(cind, "int64_t %s = %s;" % (nm, self.i(parse_expr(val))))
                k += 1
                continue
            m = re.match(r"(\w+) (=|\+=|-=) (.*)$", s)
            if m and not s.startswith(("if ", "elif ", "while ", "return ")):
                nm, op, val = m.groups()
                tgt = "c.sp" if nm == "_sp" else nm
                if nm != "_sp" and nm not in self.locals:
                    raise SyntaxError("assignment to unknown %s" % nm)
                v = self.i(parse_expr(val))
                if op == "=":
                    self.emit(cind, "%s = %s;" % (tgt, v))
                else:
                    self.emit(cind, "%s = rt::%s(%s, %s);" % (tgt, "add" if op == "+=" else "sub", tgt, v))
                k += 1
                continue
            if s.startswith("if ") or s.startswith("elif ") or s == "else:":
                kw = "if" if s.startswith("if ") else ("else if" if s.startswith("elif ") else "else")
                if kw == "else":
                    self.emit(cind, "else {")
                else:
                    cond = s[len("if "):-1] if kw == "if" else s[len("elif "):-1]
                    self.emit(cind, "%s (%s) {" % (kw, self.b(parse_expr(cond))))
                k = self.block(k + 1, ind + 1, cind + 1, stack + [("if",)])
                self.emit(cind, "}")
                continue
            if s.startswith("while "):
                cond = s[len("while "):-1]
                brk = self.label()
                c = "true" if cond == "true" else self.b(parse_expr(cond))
                self.emit(cind, "while (%s) {" % c)
                k = self.block(k + 1, ind + 1, cind + 1, stack + [("while", brk)])
                self.emit(cind, "}")
                if any(x == brk for x in self.used_labels):
                    self.emit(cind, "%s:;" % brk)
                continue
            if s.startswith("match "):
                subj = self.i(parse_expr(s[len("match "):-1]))
                self.emit(cind, "switch (%s) {" % subj)
                k += 1
                while k < len(L) and L[k][0] == ind + 1:
                    cs = L[k][1]
                    mm = re.match(r"(0x[0-9A-Fa-f]+|-?\d+|_):$", cs)
                    if not mm:
                        raise SyntaxError("match case %r" % cs)
                    if mm.group(1) == "_":
                        self.emit(cind + 1, "default: {")
                    else:
                        self.emit(cind + 1, "case %s: {" % lit(int(mm.group(1), 0)))
                    k = self.block(k + 1, ind + 2, cind + 2, stack + [("match",)])
                    self.emit(cind + 2, "break;")
                    self.emit(cind + 1, "}")
                self.emit(cind, "}")
                continue
            if s == "break":
                inner = next(x for x in reversed(stack) if x[0] in ("while", "match"))
                if inner[0] == "while":
                    self.emit(cind, "break;")
                else:
                    loop = next(x for x in reversed(stack) if x[0] == "while")
                    self.used_labels.add(loop[1])
                    self.emit(cind, "goto %s;" % loop[1])
                k += 1
                continue
            if s == "continue":
                self.emit(cind, "continue;")
                k += 1
                continue
            if s == "pass":
                k += 1
                continue
            if s.startswith("return"):
                v = s[len("return"):].strip()
                self.emit(cind, "return %s;" % (self.i(parse_expr(v)) if v else "0"))
                k += 1
                continue
            self.emit(cind, self.stmt_call(s))
            k += 1
        return k

    def translate(self):
        self.used_labels = set()
        sig = ", ".join("int64_t %s" % p for p in self.params)
        body_start = len(self.out)
        self.block(0, 1, 1, [])
        # labels are known only after the body: a second pass places them
        if self.used_labels:
            self.out = []
            self.nlabel = 0
            self.locals = set(self.params)
            self.block(0, 1, 1, [])
        return ["int64_t %s(Ctx &c, %s) {" % (self.name, sig)] + self.out + ["\treturn 0;", "}"]


class Conv:
    def __init__(self, src):
        self.src = src
        self.funcs = []             # (addr, name, params, lines)
        self.aliases = {}           # _fn address -> function address
        self.index = {}             # address -> function index
        lines = src.split("\n")
        k = 0
        while k < len(lines):
            m = re.match(r"func (f_([0-9a-f]{8}))\((.*)\) -> int:$", lines[k])
            if m:
                params = [p.split(":")[0].strip() for p in m.group(3).split(",")]
                body = []
                k += 1
                while k < len(lines) and (lines[k].startswith("\t") or lines[k].strip() == ""):
                    if lines[k].strip():
                        ind = len(lines[k]) - len(lines[k].lstrip("\t"))
                        body.append((ind, lines[k].strip()))
                    k += 1
                self.funcs.append((int(m.group(2), 16), m.group(1), params, body))
                continue
            if lines[k].startswith("func _register_all"):
                k += 1
                while k < len(lines) and (lines[k].startswith("\t") or lines[k].strip() == ""):
                    mm = re.match(r"\t_fn\[(0x[0-9A-Fa-f]+)\] = f_([0-9a-f]{8})", lines[k])
                    if mm:
                        self.aliases[int(mm.group(1), 16)] = int(mm.group(2), 16)
                    k += 1
                continue
            k += 1
        self.funcs.sort()
        for i, f in enumerate(self.funcs):
            self.index[f[0]] = i


HEADER = """// AUTO-GENERATED by decomp/tools/gd2cpp.py from scripts/gen/ds_game.gd - do not edit by hand.
#pragma once
#include "ds_game_rt.h"
namespace dsg {
constexpr int NFUNC = %d;
%s
extern const int64_t FUNC_ADDR[NFUNC];
extern const char *const FUNC_NAME[NFUNC];
typedef int64_t (*Body)(Ctx &, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t);
extern const Body FUNC_BODY[NFUNC];
extern const int64_t ALIAS_FROM[%d];
extern const int32_t ALIAS_TO[%d];
}
"""


def main():
    src_p, out = sys.argv[1], sys.argv[2]
    chunks = 16
    if "--chunks" in sys.argv:
        chunks = int(sys.argv[sys.argv.index("--chunks") + 1])
    stubs = sys.argv[sys.argv.index("--stubs") + 1] if "--stubs" in sys.argv else None
    refs = sys.argv[sys.argv.index("--refs") + 1].split(",") if "--refs" in sys.argv else []
    hookf = sys.argv[sys.argv.index("--hooks") + 1].split(",") if "--hooks" in sys.argv else []
    conv = Conv(open(src_p, encoding="utf-8").read())
    os.makedirs(out, exist_ok=True)
    protos = []
    for addr, name, params, body in conv.funcs:
        protos.append("int64_t %s(Ctx &c, %s);" % (name, ", ".join("int64_t" for _ in params)))
    aliases = sorted(conv.aliases.items())
    open(os.path.join(out, "ds_game_gen.h"), "w", newline="\n").write(HEADER % (len(conv.funcs), "\n".join(protos), len(aliases), len(aliases)))
    bodies = []
    fails = 0
    for addr, name, params, body in conv.funcs:
        try:
            if len(params) != 12:
                raise SyntaxError("%d parameters" % len(params))
            bodies.append("\n".join(Fn(conv, name, params, body).translate()))
        except SyntaxError as ex:
            fails += 1
            print("FAIL %s: %s" % (name, ex))
            bodies.append("int64_t %s(Ctx &c, %s) { return rt::untranslated(c, %d); }" % (
                name, ", ".join("int64_t" for _ in params), conv.index[addr]))
    per = (len(bodies) + chunks - 1) // chunks
    for ch in range(chunks):
        part = bodies[ch * per:(ch + 1) * per]
        open(os.path.join(out, "ds_game_gen_%02d.cpp" % ch), "w", newline="\n").write(
            "// AUTO-GENERATED by decomp/tools/gd2cpp.py - do not edit by hand.\n#include \"ds_game_gen.h\"\nnamespace dsg {\n#define CALLF(i, f, ...) (c.hook[i] ? rt::gd_call(c, i, __VA_ARGS__) : f(c, __VA_ARGS__))\n\n"
            + "\n\n".join(part) + "\n}\n")
    tab = ["// AUTO-GENERATED by decomp/tools/gd2cpp.py - do not edit by hand.", '#include "ds_game_gen.h"', "namespace dsg {",
           "const int64_t FUNC_ADDR[NFUNC] = {%s};" % ", ".join("0x%XLL" % f[0] for f in conv.funcs),
           "const char *const FUNC_NAME[NFUNC] = {%s};" % ", ".join('"%s"' % f[1] for f in conv.funcs),
           "const Body FUNC_BODY[NFUNC] = {%s};" % ", ".join(f[1] for f in conv.funcs),
           "const int64_t ALIAS_FROM[%d] = {%s};" % (len(aliases), ", ".join("0x%XLL" % a for a, _ in aliases)),
           "const int32_t ALIAS_TO[%d] = {%s};" % (len(aliases), ", ".join(str(conv.index[t]) for _, t in aliases)),
           "}"]
    open(os.path.join(out, "ds_game_gen_table.cpp"), "w", newline="\n").write("\n".join(tab) + "\n")
    print("functions %d, failed %d, aliases %d" % (len(conv.funcs), fails, len(aliases)))
    if stubs:
        write_stubs(conv, stubs, refs, hookf)


def referenced(conv, dirs):
    """translated functions hand-written GDScript calls or overrides (f_XXXXXXXX anywhere outside scripts/gen)"""
    names = set()
    for d in dirs:
        for root, _, files in os.walk(d):
            if os.sep + "gen" in root or "/gen" in root:
                continue
            for fn in files:
                if fn.endswith(".gd"):
                    names |= set(re.findall(r"\bf_[0-9a-f]{8}\b", open(os.path.join(root, fn), encoding="utf-8").read()))
    known = set(f[1] for f in conv.funcs)
    return sorted(names & known)


def hooked(conv, files):
    known = set(f[1] for f in conv.funcs)
    names = set()
    for fn in files:
        names |= set(re.findall(r"(?m)^func (f_[0-9a-f]{8})\(", open(fn, encoding="utf-8").read()))
    return sorted(names & known)


def write_stubs(conv, path, refs, hookf):
    """the GDScript layer between DSGame and DSGameFast: every translated function dispatches to the C++ body
    (when the native backend is on), so GDScript callers and QoL's super calls reach the native code"""
    out = ["# AUTO-GENERATED by decomp/tools/gd2cpp.py - do not edit by hand.",
           "class_name DSGameNative",
           "extends DSGame",
           "## Part 46: the translated game's functions in C++ (GDExtension DSGameCpp, native/src/gen/). Each f_X below calls",
           "## the C++ body when `_cpp` is set (DSGameFast.cpp_start), else the GDScript body in DSGame (the reference).",
           "## Only the functions hand-written GDScript calls or overrides are here (gd2cpp --refs): the C++ code calls the",
           "## others directly.",
           "",
           "var _cpp = null                         ## DSGameCpp while the C++ build runs",
           "## the translated functions the GDScript layers above this one override (gd2cpp --hooks: DSGameFast, QoLGame):",
           "## the C++ code calls them through GDScript",
           "const HOOKED: PackedStringArray = [%s]" % ", ".join('"%s"' % n for n in hooked(conv, hookf)),
           ""]
    want = set(referenced(conv, refs)) if refs else None
    for addr, name, params, body in conv.funcs:
        if want is not None and name not in want:
            continue
        ps = ", ".join("%s: int = 0" % p for p in params)
        out.append("func %s(%s) -> int:" % (name, ps))
        out.append("\tif _cpp:")
        out.append("\t\tvar s := _sp")
        out.append("\t\tvar r: int = _cpp.body(%d, s, %s)" % (conv.index[addr], ", ".join(params)))
        out.append("\t\t_sp = s                              # balanced, as after the GDScript body (callbacks set _sp)")
        out.append("\t\treturn r")
        out.append("\treturn super.%s(%s)" % (name, ", ".join(params)))
        out.append("")
    open(path, "w", encoding="utf-8", newline="\n").write("\n".join(out))


if __name__ == "__main__":
    main()
