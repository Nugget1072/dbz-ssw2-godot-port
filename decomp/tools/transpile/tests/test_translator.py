#!/usr/bin/env python3
"""Translator unit tests (part 47, audit 6.3 C-01..C-07).

Small functions in the form Ghidra's decompiler writes them go through the real translator (decomp/tools/ghidra2gd.py,
as the pipeline runs it); the GDScript it emits runs in Godot (tools/tt_runner.tscn, on a DSCoreBase like the game)
and every result is compared with what the ARM code would compute (the expected values below are worked out in
Python from ARM / C semantics, not from the translator).

usage (from the folder root):
    tools\\Python3.14.8\\python.exe decomp\\tools\\transpile\\tests\\test_translator.py [--translator PATH] [--keep]
--translator: another ghidra2gd.py (e.g. an older one, to see which cases it got wrong). Output in local/ttest/.
Exit 0 = every case passed.
"""
import argparse, json, os, subprocess, sys

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "..", ".."))
PROJ = os.path.join(REPO, "GodotGame", "new-game-project")
M32 = 0xFFFFFFFF


def s32(v):
    v &= M32
    return v - (1 << 32) if v & 0x80000000 else v


def s64(v):
    v &= (1 << 64) - 1
    return v - (1 << 64) if v >> 63 else v


# ---- ARM reference semantics (register shifts use the low byte of the count register) ---------------------------------
def lsl(a, r):
    n = r & 0xFF
    return 0 if n >= 32 else (a << n) & M32


def lsr(a, r):
    n = r & 0xFF
    return 0 if n >= 32 else (a & M32) >> n


def asr(a, r):
    n = min(r & 0xFF, 31)
    return s32(s32(a) >> n)


def F(addr, src):
    return (addr, "// ===== FUN_%08x @ %08x\n//@globals \n\n%s\n" % (addr, addr, src))


FUNCS = [
    # C-03: shift counts from a register
    F(0x02001000, "uint FUN_02001000(uint param_1,int param_2)\n\n{\n  return param_1 << param_2;\n}"),
    F(0x02001010, "uint FUN_02001010(uint param_1,int param_2)\n\n{\n  return param_1 >> param_2;\n}"),
    F(0x02001020, "int FUN_02001020(int param_1,int param_2)\n\n{\n  return param_1 >> param_2;\n}"),
    # C-04: comparisons used as values (int vs uint compares unsigned in C)
    F(0x02001030, "uint FUN_02001030(int param_1,uint param_2)\n\n{\n  uint uVar1;\n  \n  uVar1 = (uint)(param_1 < param_2);\n"
                  "  return uVar1;\n}"),
    F(0x02001034, "uint FUN_02001034(int param_1,uint param_2)\n\n{\n  bool bVar1;\n  \n  bVar1 = param_2 <= param_1;\n"
                  "  return (uint)bVar1;\n}"),
    # C-05: a goto-function that ends in a tail call: r0 is the callee's result
    F(0x02001040, "void FUN_02001040(int param_1)\n\n{\n  if (param_1 == 0) goto LAB_02001048;\n  param_1 = param_1 + 1;\n"
                  "LAB_02001048:\n  FUN_02001050(param_1);\n}"),
    F(0x02001050, "int FUN_02001050(int param_1)\n\n{\n  return param_1 * 2;\n}"),
    F(0x02001054, "uint FUN_02001054(int param_1)\n\n{\n  uint uVar1;\n  \n  uVar1 = FUN_02001040(param_1);\n  return uVar1;\n}"),
    # C-06: division / modulo in the common type
    F(0x02001060, "uint FUN_02001060(int param_1,uint param_2)\n\n{\n  return param_1 / param_2;\n}"),
    F(0x02001064, "uint FUN_02001064(int param_1,uint param_2)\n\n{\n  return param_1 % param_2;\n}"),
    F(0x02001068, "int FUN_02001068(int param_1,int param_2)\n\n{\n  return param_1 / param_2;\n}"),
    F(0x0200106c, "int FUN_0200106c(int param_1,int param_2)\n\n{\n  return param_1 % param_2;\n}"),
    # C-07: unsigned 64-bit values
    F(0x02001080, "uint FUN_02001080(uint param_1,uint param_2)\n\n{\n  ulonglong uVar1;\n  \n"
                  "  uVar1 = (ulonglong)param_1 * (ulonglong)param_2;\n  return (uint)(uVar1 >> 0x22);\n}"),
    F(0x02001084, "uint FUN_02001084(uint param_1,uint param_2)\n\n{\n  ulonglong uVar1;\n  ulonglong uVar2;\n  \n"
                  "  uVar1 = (ulonglong)param_1 << 0x20;\n  uVar2 = (ulonglong)param_2 << 0x20;\n  return (uint)(uVar1 < uVar2);\n}"),
    F(0x02001088, "uint FUN_02001088(uint param_1,uint param_2)\n\n{\n  ulonglong uVar1;\n  ulonglong uVar2;\n  \n"
                  "  uVar1 = (ulonglong)param_1 << 0x20;\n  uVar2 = (ulonglong)param_2 << 0x20;\n"
                  "  if (uVar2 < uVar1) {\n    return 1;\n  }\n  return 0;\n}"),
    F(0x0200108c, "uint FUN_0200108c(uint param_1,int param_2)\n\n{\n  ulonglong uVar1;\n  \n"
                  "  uVar1 = (ulonglong)param_1 << 0x20;\n  return (uint)(uVar1 >> param_2);\n}"),
    F(0x02001090, "uint FUN_02001090(uint param_1,uint param_2)\n\n{\n  ulonglong uVar1;\n  \n"
                  "  uVar1 = (ulonglong)param_1 << 0x20;\n  return (uint)((uVar1 / (ulonglong)param_2) >> 0x20);\n}"),
    # C-01: a signed caller value arriving at an unsigned parameter
    F(0x020010a0, "uint FUN_020010a0(uint param_1)\n\n{\n  return param_1 >> 1;\n}"),
    F(0x020010a4, "uint FUN_020010a4(int param_1)\n\n{\n  uint uVar1;\n  \n  uVar1 = FUN_020010a0(param_1);\n  return uVar1;\n}"),
    F(0x020010a8, "uint FUN_020010a8(uint param_1,uint param_2)\n\n{\n  if (param_1 < param_2) {\n    return 1;\n  }\n  return 0;\n}"),
    F(0x020010ac, "uint FUN_020010ac(int param_1)\n\n{\n  uint uVar1;\n  \n  uVar1 = FUN_020010a8(param_1,5);\n  return uVar1;\n}"),
    # C-02: a 32-bit LDR at a halfword-aligned address (ROT_LDR site): the ARM9 rotates the aligned word
    F(0x0201e9ec, "int FUN_0201e9ec(int param_1)\n\n{\n  *(int *)(param_1 + 0x118) = 0x2100006;\n"
                  "  *(int *)0x2100004 = 0x11223344;\n  *(int *)0x2100008 = 0x55667788;\n"
                  "  return **(int **)(param_1 + 0x118);\n}"),
    # basics: wrap-around and narrow types, memory round trip
    F(0x020010c0, "int FUN_020010c0(int param_1,int param_2)\n\n{\n  return param_1 + param_2;\n}"),
    F(0x020010c4, "uint FUN_020010c4(uint param_1,uint param_2)\n\n{\n  return param_1 - param_2;\n}"),
    F(0x020010c8, "byte FUN_020010c8(int param_1)\n\n{\n  return (byte)param_1;\n}"),
    F(0x020010cc, "short FUN_020010cc(int param_1)\n\n{\n  return (short)param_1;\n}"),
    F(0x020010d0, "int FUN_020010d0(int param_1)\n\n{\n  *(short *)0x02100000 = (short)param_1;\n  return (int)*(short *)0x02100000;\n}"),
    F(0x020010d4, "uint FUN_020010d4(int param_1)\n\n{\n  *(ushort *)0x02100004 = (ushort)param_1;\n  return (uint)*(ushort *)0x02100004;\n}"),
    F(0x020010d8, "int FUN_020010d8(int param_1,int param_2)\n\n{\n  return param_1 * param_2;\n}"),
]

U64 = (1 << 64) - 1
CASES = [   # (name, audit item, function, args, expected)
    ("lsl by 0", "C-03", 0x02001000, [1, 0], 1),
    ("lsl by 31", "C-03", 0x02001000, [1, 31], 0x80000000),
    ("lsl by 32", "C-03", 0x02001000, [1, 32], lsl(1, 32)),
    ("lsl by 255", "C-03", 0x02001000, [1, 255], lsl(1, 255)),
    ("lsl by 256 (low byte 0)", "C-03", 0x02001000, [1, 256], lsl(1, 256)),
    ("lsl by -1 (low byte 255)", "C-03", 0x02001000, [1, -1], lsl(1, -1)),
    ("lsr by 33", "C-03", 0x02001010, [0x80000000, 33], lsr(0x80000000, 33)),
    ("lsr by 257 (low byte 1)", "C-03", 0x02001010, [0x80000000, 257], lsr(0x80000000, 257)),
    ("lsr by -1", "C-03", 0x02001010, [0x80000000, -1], lsr(0x80000000, -1)),
    ("asr by 40", "C-03", 0x02001020, [-8, 40], asr(-8, 40)),
    ("asr by 257 (low byte 1)", "C-03", 0x02001020, [-8, 257], asr(-8, 257)),
    ("asr by -2 (low byte 254)", "C-03", 0x02001020, [-8, -2], asr(-8, -2)),
    ("int < uint as value: -1 < 1", "C-04", 0x02001030, [-1, 1], int((-1 & M32) < 1)),
    ("int < uint as value: 1 < 2", "C-04", 0x02001030, [1, 2], 1),
    ("uint <= int as bool: 1 <= -1", "C-04", 0x02001034, [-1, 1], int(1 <= (-1 & M32))),
    ("goto function ends in a tail call", "C-05", 0x02001054, [5], 12),
    ("goto function, other branch", "C-05", 0x02001054, [0], 0),
    ("int / uint: -4 / 2", "C-06", 0x02001060, [-4, 2], ((-4) & M32) // 2),
    ("int % uint: -5 % 3", "C-06", 0x02001064, [-5, 3], ((-5) & M32) % 3),
    ("int / int: -7 / 2 truncates", "C-06", 0x02001068, [-7, 2], -3),
    ("int % int: -7 % 2", "C-06", 0x0200106c, [-7, 2], -1),
    ("u64 product >> 34 (product >= 2^63)", "C-07", 0x02001080, [0xCCCCCCCD, 0xFFFFFFFF],
     (((0xCCCCCCCD * 0xFFFFFFFF) & U64) >> 0x22) & M32),
    ("u64 < as value (top bit set)", "C-07", 0x02001084, [0x80000000, 1], int((0x80000000 << 32) < (1 << 32))),
    ("u64 < in a condition (top bit set)", "C-07", 0x02001088, [0x80000000, 1], int((1 << 32) < (0x80000000 << 32))),
    ("u64 >> register (top bit set)", "C-07", 0x0200108c, [0x80000000, 33], ((0x80000000 << 32) >> 33) & M32),
    ("u64 / (top bit set), high word", "C-07", 0x02001090, [0xFFFFFFFF, 3], ((0xFFFFFFFF << 32) // 3) >> 32),
    ("negative int into a uint parameter", "C-01", 0x020010a4, [-2], ((-2) & M32) >> 1),
    ("negative int compared as uint by the callee", "C-01", 0x020010ac, [-1], int(((-1) & M32) < 5)),
    ("LDR at a halfword-aligned address rotates", "C-02", 0x0201e9ec, [0x02100100], s32(0x33441122)),
    ("int add wraps", "basic", 0x020010c0, [0x7FFFFFFF, 1], s32(0x80000000)),
    ("uint sub wraps", "basic", 0x020010c4, [0, 1], M32),
    ("byte truncation", "basic", 0x020010c8, [0x1FF], 0xFF),
    ("short sign", "basic", 0x020010cc, [0xFFFF], -1),
    ("s16 memory round trip", "basic", 0x020010d0, [0x18000], -0x8000),
    ("u16 memory round trip", "basic", 0x020010d4, [-1], 0xFFFF),
    ("int multiply wraps", "basic", 0x020010d8, [0x10000, 0x10000], 0),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--translator", default=os.path.join(REPO, "decomp", "tools", "ghidra2gd.py"))
    ap.add_argument("--godot", default=os.path.join(REPO, "tools", "Godot_v4.7.2-stable_win64.exe",
                                                    "Godot_v4.7.2-stable_win64_console.exe"))
    a = ap.parse_args()
    out = os.path.join(REPO, "local", "ttest")
    os.makedirs(out, exist_ok=True)
    funcs = {"%08x" % ad: src for ad, src in FUNCS}
    fj = os.path.join(out, "funcs.json")
    json.dump(funcs, open(fj, "w"))
    lst = os.path.join(out, "list.txt")
    open(lst, "w").write("\n".join(sorted(funcs)))
    gd = os.path.join(out, "tt_gen.gd")
    env = dict(os.environ)
    env.pop("HLE_LIST", None)
    env["TARGET"] = "arm9"
    r = subprocess.run([sys.executable, a.translator, fj, "-", gd, "--list", lst], env=env, capture_output=True, text=True)
    print(r.stdout.strip())
    if r.returncode != 0:
        print(r.stderr)
        sys.exit("translator failed")
    calls = [{"name": n, "fn": "f_%08x" % fn, "args": args} for n, _, fn, args, _ in CASES]
    cj = os.path.join(out, "calls.json")
    json.dump(calls, open(cj, "w"))
    g = subprocess.run([a.godot, "--headless", "--path", PROJ, "res://tools/tt_runner.tscn", "--",
                        "ttgen=" + gd, "ttcalls=" + cj], capture_output=True, text=True, timeout=600)
    got = {}
    for line in g.stdout.splitlines():
        if line.startswith("TT\t"):
            _, name, v = line.split("\t", 2)
            got[name] = v
    if not got:
        print(g.stdout[-3000:], g.stderr[-3000:])
        sys.exit("no results from Godot")
    fails = 0
    for name, item, fn, args, exp in CASES:
        v = got.get(name)
        ok = v is not None and v != "ERR" and int(v) == exp
        fails += not ok
        print("%s  %-5s %-45s got %-22s expected %d" % ("ok  " if ok else "FAIL", item, name, v, exp))
    print("TRANSLATOR TESTS %s: %d of %d passed" % ("PASS" if fails == 0 else "FAIL", len(CASES) - fails, len(CASES)))
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
