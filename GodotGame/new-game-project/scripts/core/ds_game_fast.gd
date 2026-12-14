class_name DSGameFast
extends DSGame
## Runtime fast paths over the translated game (part 46, the round-2 audit's phase 0). The layer between the
## generated DSGame (scripts/gen, never hand-edited) and QoLGame: it overrides translated functions whose whole call
## tree can be done in one step, and falls back to the translated body (super) for anything unusual.
## Rule (CLAUDE.md rule 6, part 46): every override here is STATE-IDENTICAL - the same RAM, I/O registers, VRAM,
## sound registers, 3D command log and audio as the translated code, proven by `ssw2.py hashcheck` (whole-machine
## state hash over the recorded scenarios) and `offcheck`. Each has its own switch (flag) for A/B and lockstep runs;
## `fast=0` turns them all off.

var _fast_all: bool = Game.flag("fast", "1") != "0"
var _fast_dma: bool = _fast_all and Game.flag("fastdma", "1") != "0"   ## display-list send (f_01ff8308)


# ------------------------------------------------------------------------------------------------ display lists
## 0x01FF8308 (ITCM): MI DMA copy of a 3D display list to GXFIFO (0x04000400) on channel 1-3, in chunks of 0x1D8 bytes
## through 0x01FF82B8 (OS_DisableInterrupts; DMAxSAD = src; DMAxDAD = GXFIFO; DMAxCNT = 0x84400000 | words: 32-bit,
## immediate, destination fixed -> DSHardware._dma_run_inner logs [-1, src, n, words] for the 3D renderer, advances
## SAD, clears the enable bit; OS_RestoreInterrupts). ~180 chunks per battle frame: 1.0 ms of translated calls and
## dynamic I/O writes per frame (audit P-01). Here: the same register values, the same gx_cmds entries, the same
## interrupt enable points, per chunk. 0x020AB614 (MIi_CheckDma0SourceAddress) returns at once for channels 1-3; the
## two busy-wait reads of DMAxCNT (enable bit already clear) only count in the _spin debug counter.
## Falls back for channel 0, unaligned or out-of-RAM sources, a running channel, I/O hooks, WATCH, tracing, profiling.
func f_01ff8308(param_1: int = 0, param_2: int = 0, param_3: int = 0, _x3: int = 0, _x4: int = 0, _x5: int = 0, _x6: int = 0, _x7: int = 0, _x8: int = 0, _x9: int = 0, _x10: int = 0, _x11: int = 0) -> int:
	var ch := ((param_1 + 0x80000000) & 0xFFFFFFFF) - 0x80000000
	var src := param_2 & 0xFFFFFFFF
	var left := param_3 & 0xFFFFFFFF
	var base := 0xB0 + 12 * ch
	if not _fast_dma or left == 0 or ch < 1 or ch > 3 or (left & 3) != 0 or (src & 3) != 0 \
			or src < 0x02000000 or src + left > 0x02800000 or _io_hooked or not watch.is_empty() or _tracing \
			or prof_on or (IO.decode_u32(base + 8) & 0x80000000) != 0:
		return super.f_01ff8308(param_1, param_2, param_3)
	_spin += 1                                  # the busy-wait read of DMAxCNT before the loop
	while left != 0:
		var c := mini(left, 0x1D8)
		var n := c >> 2
		var old := _set_i(0x80, 0x80)           # 0x01FF82B8: OS_DisableInterrupts
		IO.encode_u32(base, src)                # DMAxSAD
		IO.encode_u32(base + 4, 0x4000400)      # DMAxDAD = GXFIFO
		var so := src - 0x02000000              # DMAxCNT = 0x84400000 | n: runs at once (DSHardware._dma_run_inner)
		gx_cmds.append([-1, src, n, M.slice(so, so + n * 4).to_int32_array()])
		IO.encode_u32(base, src + 4 * n)        # SAD after the transfer
		IO.encode_u32(base + 8, 0x04400000 | n) # DMAxCNT, enable bit cleared
		_set_i(old & 0x80, 0x80)                # OS_RestoreInterrupts (pending IRQs are delivered here, as before)
		left -= c
		src += c
	_spin += 1                                  # the busy-wait read after the loop
	return 0
