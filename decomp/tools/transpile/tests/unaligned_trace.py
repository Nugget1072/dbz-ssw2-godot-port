#!/usr/bin/env python3
"""Part 47 (audit C-02): finds the translated game's 32- / 16-bit reads at misaligned addresses.

Every M.decode_u32 / decode_s32 / decode_u16 / decode_s16 of scripts/gen/ds_game.gd gets an alignment check; the
first 12 misaligned reads of each site print
    C02 <function> site <n> addr <address> width <bits> port <plain read> arm <what an ARM946E-S LDR reads> [DIFF]
(the ARM9 rotates the aligned word; 16-bit misaligned reads are unpredictable on ARM and never seen). f_020abff0's
byte-copy artefact (audit P-05) is skipped.
    py decomp\tools\transpile\tests\unaligned_trace.py <proj>\scripts\gen\ds_game.gd local\c02\ds_game_c02.gd
then copy the output over scripts/gen/ds_game.gd (keep the original!), run the GDScript build (`cpp=0`) through the
scenes to check, grep "^C02" in the log, and copy the original back (cmp it). Results: DATA_NOTES "Unaligned LDR".
New sites go into ghidra2gd.py ROT_LDR.
"""
import re, sys
src, dst = sys.argv[1], sys.argv[2]
out, fn, site = [], "?", 0
sites = {}
pat = re.compile(r"M\.decode_([us])(32|16)\(")
for line in open(src, encoding="utf-8"):
    m = re.match(r"^func (f_[0-9a-f]{8})\(", line)
    if m:
        fn = m.group(1)
    def rep(mm):
        global site
        site += 1
        sites[site] = fn
        return "_c02_%s%s(%d, " % (mm.group(1), mm.group(2), site)
    if not line.startswith("func "):
        line = pat.sub(rep, line)
    out.append(line)
helpers = '''
var _c02_seen := {}
func _c02_hit(s: int, a: int, w: int) -> void:
	if s in _C02_SKIP or _c02_seen.get(s, 0) >= 12:
		return
	_c02_seen[s] = _c02_seen.get(s, 0) + 1
	var port := M.decode_u32(a) if w == 32 else M.decode_u16(a)
	var al := a & ~3
	var arm := ((M.decode_u32(al) >> (8 * (a & 3))) | (M.decode_u32(al) << (32 - 8 * (a & 3)))) & 0xFFFFFFFF if w == 32 else -1
	print("C02 %s site %d addr 0x%08X width %d port 0x%08X arm 0x%08X%s" % [_C02_FN[s], s, (a + 0x2000000) & 0xFFFFFFFF, w, port, arm, "" if port == arm else " DIFF"])
func _c02_u32(s: int, o: int) -> int:
	if o & 3: _c02_hit(s, o, 32)
	return M.decode_u32(o)
func _c02_s32(s: int, o: int) -> int:
	if o & 3: _c02_hit(s, o, 32)
	return M.decode_s32(o)
func _c02_u16(s: int, o: int) -> int:
	if o & 1: _c02_hit(s, o, 16)
	return M.decode_u16(o)
func _c02_s16(s: int, o: int) -> int:
	if o & 1: _c02_hit(s, o, 16)
	return M.decode_s16(o)
'''
skip = [s for s, f in sites.items() if f == "f_020abff0"]   # the known byte-copy artefact (audit P-05)
fnmap = "const _C02_FN := {" + ", ".join('%d: "%s"' % kv for kv in sites.items()) + "}\n"
helpers += fnmap + "const _C02_SKIP := " + str(skip) + "\n"
i = next(i for i, l in enumerate(out) if l.startswith("extends "))
out.insert(i + 1, helpers)
open(dst, "w", encoding="utf-8", newline="\n").write("".join(out))
print("sites", len(sites), "skipped", len(skip))
