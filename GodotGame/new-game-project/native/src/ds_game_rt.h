// Runtime of the translated game's C++ build (part 46, audit phase 1): what scripts/core/ds_core_base.gd provides to
// the GDScript build, with the same results. The generated code (native/src/gen, decomp/tools/gd2cpp.py) calls these.
// Integer model = GDScript's: int64, + - * << wrap in two's complement (done in uint64: no undefined behaviour),
// >> arithmetic; shift counts as the x86 instructions Godot's own int operators compile to (low 6 bits).
#pragma once

#include <godot_cpp/classes/object.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/string_name.hpp>
#include <godot_cpp/variant/variant.hpp>

#include <cstdint>
#include <cstring>
#include <vector>

namespace dsg {

struct Ctx {
	uint8_t *M = nullptr;              // main RAM image (DSCoreBase.M, the GDScript build's own buffer)
	int64_t msize = 0;                 // M.size()
	int64_t sp = 0;                    // DSCoreBase._sp while C++ code runs (handed over at every callback)
	bool fast_on = false;              // DSCoreBase._fast_on
	bool watch_on = false;             // DSCoreBase.watch is not empty: every store goes through GDScript _st
	std::vector<uint8_t> hook;         // function index -> 1: overridden in GDScript (QoL / fast paths): call it there
	godot::Variant *core = nullptr;    // the DSGame object (QoLGame), called through Variant::call (no C++ wrapper needed)
	int64_t calls_gd = 0;              // statistics: callbacks into GDScript
	uint8_t *IO = nullptr;             // DSCoreBase.IO (0x04000000-0x040010FF), shared
	int64_t iosize = 0;
	int64_t *cpu = nullptr;            // DSCoreBase._cpu: [0] CPSR I/F bits, [1] in IRQ (shared)
	godot::Array *gx = nullptr;        // DSCoreBase.gx_cmds (the 3D command log; the same Array)
	bool io_hooked = true;             // DSCoreBase._io_hooked (debug I/O hook: every write through GDScript)
	bool os_native = false;            // OS_RescheduleThread / the IRQ-exit reschedule in C++ (DSMachine.native_os)
	bool fs_native = false;            // FSi_FindPath in C++ (DSFSNative), DSCoreBase.fs_native
	bool dl_native = false;            // DSGameFast.f_01ff8308 in C++ (ds_game_cpp.cpp display_list)
	bool mem_native = false;           // DSCoreBase._fast_call's main-RAM cases in C++
	int dl_index = -1;                 // function index of 0x01FF8308
};

namespace rt {

static const int64_t BASE = 0x02000000;
static const int64_t SIZE = 0x800000;  // DSCoreBase.SIZE: 0x02000000-0x027FFFFF

inline int64_t add(int64_t a, int64_t b) { return (int64_t)((uint64_t)a + (uint64_t)b); }
inline int64_t sub(int64_t a, int64_t b) { return (int64_t)((uint64_t)a - (uint64_t)b); }
inline int64_t mul(int64_t a, int64_t b) { return (int64_t)((uint64_t)a * (uint64_t)b); }
inline int64_t neg(int64_t a) { return (int64_t)(0 - (uint64_t)a); }
inline int64_t shl(int64_t a, int64_t n) { return (int64_t)((uint64_t)a << (n & 63)); }
inline int64_t shr(int64_t a, int64_t n) { return a >> (n & 63); }
inline int64_t absi(int64_t a) { return a < 0 ? neg(a) : a; }
inline int64_t mini(int64_t a, int64_t b) { return a < b ? a : b; }
inline int64_t maxi(int64_t a, int64_t b) { return a > b ? a : b; }
inline int64_t clampi(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : (v > hi ? hi : v); }   // Godot CLAMP

// DSCoreBase._div: magnitudes, the sign of a mixed-sign quotient negative, 0 for b == 0
inline int64_t div(int64_t a, int64_t b) {
	if (b == 0) return 0;
	const int64_t q = absi(a) / absi(b);   // GDScript int division: truncation (same values)
	return ((a < 0) != (b < 0)) ? neg(q) : q;
}
// DSCoreBase._mod (part 47: the translator may emit it)
inline int64_t mod(int64_t a, int64_t b) { return b == 0 ? a : sub(a, mul(div(a, b), b)); }

// part 47 (audit C-07): unsigned 64-bit helpers (DSCoreBase._ucmp64 / _lsr64 / _udiv64q / _umod64r)
inline int64_t ucmp64(int64_t a, int64_t b) { return (uint64_t)a == (uint64_t)b ? 0 : ((uint64_t)a < (uint64_t)b ? -1 : 1); }
inline int64_t lsr64(int64_t a, int64_t n) { return (int64_t)((uint64_t)a >> (n & 63)); }
inline int64_t udiv64q(int64_t a, int64_t b) { return b == 0 ? 0 : (int64_t)((uint64_t)a / (uint64_t)b); }
inline int64_t umod64r(int64_t a, int64_t b) { return b == 0 ? a : (int64_t)((uint64_t)a % (uint64_t)b); }

inline int64_t CONCAT11(int64_t a, int64_t b) { return shl(a & 0xFF, 8) | (b & 0xFF); }
inline int64_t CONCAT22(int64_t a, int64_t b) { return shl(a & 0xFFFF, 16) | (b & 0xFFFF); }
inline int64_t CONCAT31(int64_t a, int64_t b) { return shl(a & 0xFFFFFF, 8) | (b & 0xFF); }
inline int64_t CONCAT44(int64_t a, int64_t b) { return shl(a & 0xFFFFFFFFLL, 32) | (b & 0xFFFFFFFFLL); }
inline int64_t CARRY4(int64_t a, int64_t b) { return add(a & 0xFFFFFFFFLL, b & 0xFFFFFFFFLL) > 0xFFFFFFFFLL ? 1 : 0; }
inline int64_t SCARRY4(int64_t a, int64_t b) {
	const int64_t r = sub((add(add(a, b), 0x80000000LL) & 0xFFFFFFFFLL), 0x80000000LL);
	return r != add(a, b) ? 1 : 0;
}
inline int64_t SBORROW4(int64_t a, int64_t b) {
	const int64_t r = sub((add(sub(a, b), 0x80000000LL) & 0xFFFFFFFFLL), 0x80000000LL);
	return r != sub(a, b) ? 1 : 0;
}
inline int64_t LZCOUNT(int64_t a) {
	a &= 0xFFFFFFFFLL;
	int64_t n = 0;
	while (n < 32 && (a & 0x80000000LL) == 0) { a = shl(a, 1); n++; }
	return n;
}

// PackedByteArray.decode_* / encode_* on M (out of range: 0 / no write, like Godot's bounds checks)
inline bool in(const Ctx &c, int64_t off, int64_t n) { return off >= 0 && off + n <= c.msize; }
inline int64_t rd_u8(Ctx &c, int64_t o) { return in(c, o, 1) ? (int64_t)c.M[o] : 0; }
inline int64_t rd_s8(Ctx &c, int64_t o) { return in(c, o, 1) ? (int64_t)(int8_t)c.M[o] : 0; }
inline int64_t rd_u16(Ctx &c, int64_t o) { uint16_t v = 0; if (in(c, o, 2)) memcpy(&v, c.M + o, 2); return v; }
inline int64_t rd_s16(Ctx &c, int64_t o) { int16_t v = 0; if (in(c, o, 2)) memcpy(&v, c.M + o, 2); return v; }
inline int64_t rd_u32(Ctx &c, int64_t o) { uint32_t v = 0; if (in(c, o, 4)) memcpy(&v, c.M + o, 4); return v; }
inline int64_t rd_s32(Ctx &c, int64_t o) { int32_t v = 0; if (in(c, o, 4)) memcpy(&v, c.M + o, 4); return v; }
inline int64_t rd_s64(Ctx &c, int64_t o) { int64_t v = 0; if (in(c, o, 8)) memcpy(&v, c.M + o, 8); return v; }
inline void wr8(Ctx &c, int64_t o, int64_t v) { if (in(c, o, 1)) c.M[o] = (uint8_t)v; }
inline void wr16(Ctx &c, int64_t o, int64_t v) { uint16_t x = (uint16_t)v; if (in(c, o, 2)) memcpy(c.M + o, &x, 2); }
inline void wr32(Ctx &c, int64_t o, int64_t v) { uint32_t x = (uint32_t)v; if (in(c, o, 4)) memcpy(c.M + o, &x, 4); }
inline void wr64(Ctx &c, int64_t o, int64_t v) { if (in(c, o, 8)) memcpy(c.M + o, &v, 8); }

// callbacks into the GDScript runtime (ds_game_cpp.cpp): the stack pointer is handed over first and restored after
// (every callback leaves _sp as it found it: frames are balanced, a DS thread switch inside resumes this thread's)
int64_t io_read(Ctx &c, int64_t a, int64_t size);
void io_write(Ctx &c, int64_t a, int64_t size, int64_t v);
void st_gd(Ctx &c, int64_t a, int64_t size, int64_t v);
int64_t set_i(Ctx &c, int64_t bits, int64_t mask);
int64_t icall(Ctx &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7);
int64_t hle(Ctx &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7);
bool fast_call(Ctx &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t *out);
int64_t gd_call(Ctx &c, int i, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7,
		int64_t a8, int64_t a9, int64_t a10, int64_t a11);
int64_t untranslated(Ctx &c, int i);

// DSCoreBase._ld: RAM, else I/O (0x04xxxxxx and up) / 0 for the rest of 0x02xxxxxx's 32-bit wrap; sign-extended
inline int64_t ld(Ctx &c, int64_t a, int64_t size, int64_t sgn) {
	a &= 0xFFFFFFFFLL;
	const int64_t o = a - BASE;
	if (o < 0 || o >= SIZE) {
		int64_t v = ((a >> 24) != 0x02) ? io_read(c, a, size) : 0;
		if (sgn) {
			const int64_t h = shl(1, 8 * size - 1);
			v = sub(add(v, h) & sub(shl(h, 1), 1), h);
		}
		return v;
	}
	switch (size) {
		case 1: return sgn ? rd_s8(c, o) : rd_u8(c, o);
		case 2: return sgn ? rd_s16(c, o) : rd_u16(c, o);
		case 4: return sgn ? rd_s32(c, o) : rd_u32(c, o);
	}
	return rd_s64(c, o);
}
// DSCoreBase._ldr32 (part 47, audit C-02): an ARM946E-S LDR at any address = the aligned word rotated right
inline int64_t ldr32(Ctx &c, int64_t a) {
	const int r = (int)(a & 3);
	const uint32_t w = (uint32_t)ld(c, a & 0xFFFFFFFCLL, 4, 0);
	return r == 0 ? (int64_t)w : (int64_t)((w >> (8 * r)) | (w << (32 - 8 * r)));
}

// DSCoreBase._st
inline void st(Ctx &c, int64_t a, int64_t size, int64_t v) {
	if (c.watch_on) { st_gd(c, a, size, v); return; }
	a &= 0xFFFFFFFFLL;
	const int64_t o = a - BASE;
	if (o < 0 || o >= SIZE) {
		io_write(c, a & 0xFFFFFFFFLL, size, size < 8 ? (v & sub(shl(1, 8 * size), 1)) : v);
		return;
	}
	switch (size) {
		case 1: wr8(c, o, v); return;
		case 2: wr16(c, o, v); return;
		case 4: wr32(c, o, v); return;
	}
	wr64(c, o, v);
}

} // namespace rt
} // namespace dsg
