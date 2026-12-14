"""DSSampler report (part 46 debug tool): where the game threads spend their time.

usage: sampler_report.py SAMPLES.txt DLL_WITH_DEBUG_INFO [--top N] [--thread TID]

SAMPLES.txt comes from the GameDS flag `sample=FILE` (native/src/ds_sampler.cpp); the DLL must be the one that ran,
built with debug info (`PROF=1 OUT=... bash native/build.sh`). Samples whose innermost frame is a Windows wait
(ntdll NtWait* / NtDelayExecution ...) are counted as idle and left out of the rest.
Sections: per thread; leaf module; innermost function of this library (self, split by where the leaf is: here,
in Godot = the GDScript VM / engine called from there, in Windows); inclusive per function of this library.
"""
import collections
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
SYMBOLIZER = os.path.join(REPO, "tools", "llvm-mingw-20260922-ucrt-x86_64", "bin", "llvm-symbolizer.exe")


def pe_info(path):
    """(image base, sorted [(rva, export name)])"""
    d = open(path, "rb").read()
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    opt = pe + 24
    magic = struct.unpack_from("<H", d, opt)[0]
    base = struct.unpack_from("<Q", d, opt + 24)[0] if magic == 0x20B else struct.unpack_from("<I", d, opt + 28)[0]
    ddir = opt + (112 if magic == 0x20B else 96)
    exp_rva, exp_size = struct.unpack_from("<II", d, ddir)
    nsec = struct.unpack_from("<H", d, pe + 6)[0]
    sec0 = opt + struct.unpack_from("<H", d, pe + 20)[0]
    secs = [struct.unpack_from("<8sIIII", d, sec0 + 40 * i) for i in range(nsec)]

    def off(rva):
        for _n, vsize, va, rsize, rptr in secs:
            if va <= rva < va + max(vsize, rsize):
                return rva - va + rptr
        return None

    exports = []
    if exp_rva:
        o = off(exp_rva)
        if o is not None:
            nfun, nnames, afun, anames, aords = struct.unpack_from("<IIIII", d, o + 20)
            funcs = [struct.unpack_from("<I", d, off(afun) + 4 * i)[0] for i in range(nfun)]
            for i in range(nnames):
                nrva = struct.unpack_from("<I", d, off(anames) + 4 * i)[0]
                ordi = struct.unpack_from("<H", d, off(aords) + 2 * i)[0]
                no = off(nrva)
                name = d[no:d.index(b"\0", no)].decode("ascii", "replace")
                exports.append((funcs[ordi], name))
    exports.sort()
    return base, exports


def nearest_export(exports, rva):
    lo, hi = 0, len(exports)
    while lo < hi:
        m = (lo + hi) // 2
        if exports[m][0] <= rva:
            lo = m + 1
        else:
            hi = m
    return exports[lo - 1][1] if lo > 0 else "?"


def symbolize(dll, base, rvas):
    names = {}
    rvas = sorted(rvas)
    for i in range(0, len(rvas), 4000):
        chunk = rvas[i:i + 4000]
        inp = "\n".join("0x%x" % (base + r) for r in chunk) + "\n"
        out = subprocess.run([SYMBOLIZER, "--obj=" + dll, "--functions=short", "--inlines", "--demangle"],
                             input=inp, capture_output=True, text=True).stdout
        blocks = [b for b in out.split("\n\n") if b.strip()]
        for r, b in zip(chunk, blocks):
            ls = b.strip().split("\n")
            names[r] = ls[-2] if len(ls) >= 2 else ls[0]   # the outermost entry: the function the code is in
    return names


def main():
    a = sys.argv[1:]
    top = int(a[a.index("--top") + 1]) if "--top" in a else 40
    only = a[a.index("--thread") + 1] if "--thread" in a else None
    samples_p, dll = a[0], a[1]
    mods = {}
    samples = []
    for line in open(samples_p, encoding="utf-8", errors="replace"):
        p = line.split()
        if not p:
            continue
        if p[0] == "M":
            mods[int(p[1])] = " ".join(p[2:])
        elif p[0] == "S":
            if only and p[1] != only:
                continue
            fr = []
            for f in p[2:]:
                if f == "?":
                    fr.append((-1, 0))
                else:
                    m, r = f.split(":")
                    fr.append((int(m), int(r, 16)))
            samples.append((p[1], fr))
    ours = [i for i, n in mods.items() if os.path.basename(n).lower().startswith("libdsnative")]
    ours = ours[0] if ours else -2
    exps = {}
    for i, n in mods.items():
        b = os.path.basename(n).lower()
        if b in ("ntdll.dll", "kernelbase.dll", "kernel32.dll") and os.path.exists(n):
            exps[i] = pe_info(n)[1]

    def leafname(m, r):
        if m in exps:
            return os.path.basename(mods[m]) + "!" + nearest_export(exps[m], r)
        return os.path.basename(mods.get(m, "?"))

    busy = []
    idle = collections.Counter()
    for t, fr in samples:
        m, r = fr[0]
        ln = leafname(m, r)
        if m in exps and ("Wait" in ln or "Delay" in ln or "RemoveIoCompletion" in ln or "Alert" in ln):
            idle[t] += 1
            continue
        busy.append((t, fr))
    base, _ = pe_info(dll)
    rv = {r for _t, fr in busy for m, r in fr if m == ours}
    names = symbolize(dll, base, rv)
    n = len(busy)
    print("samples %d, busy %d (idle: Windows waits %d)" % (len(samples), n, sum(idle.values())))
    per_t = collections.Counter(t for t, _ in busy)
    print("\n== busy samples per thread")
    for t, c in per_t.most_common():
        print("  thread %s: %d busy, %d idle" % (t, c, idle[t]))
    leafm = collections.Counter()
    for _t, fr in busy:
        m, r = fr[0]
        leafm[leafname(m, r) if m in exps else os.path.basename(mods.get(m, "?"))] += 1
    print("\n== leaf module")
    for k, c in leafm.most_common(15):
        print("  %5.1f%%  %s" % (100.0 * c / n, k))
    selfc = collections.Counter()
    split = collections.defaultdict(collections.Counter)
    incl = collections.Counter()
    nodll = collections.Counter()
    for _t, fr in busy:
        inner = next((r for m, r in fr if m == ours), None)
        if inner is None:
            nodll[os.path.basename(mods.get(fr[0][0], "?"))] += 1
            continue
        f = names.get(inner, "?")
        selfc[f] += 1
        where = "here" if fr[0][0] == ours else ("godot" if "godot" in mods.get(fr[0][0], "").lower() else "windows")
        split[f][where] += 1
        for fn in {names.get(r, "?") for m, r in fr if m == ours}:
            incl[fn] += 1
    print("\n== no frame of this library (GDScript / engine only): %.1f%%" % (100.0 * sum(nodll.values()) / max(n, 1)))
    print("\n== innermost function of this library (self; leaf here / in Godot / in Windows)")
    for f, c in selfc.most_common(top):
        s = split[f]
        print("  %5.1f%%  %-60s here %d godot %d win %d" % (100.0 * c / n, f[:60], s["here"], s["godot"], s["windows"]))
    print("\n== inclusive (functions of this library on the stack)")
    for f, c in incl.most_common(top):
        print("  %5.1f%%  %s" % (100.0 * c / n, f[:90]))


main()
