// Runtime of the translated ARM7 sound driver's C++ build (part 46, audit phase 1.6): what
// scripts/core/ds_core7_base.gd (DSCore7Base) provides to the GDScript build, with the same results. The integer
// helpers are the ARM9 ones (ds_game_rt.h); the memory map is the ARM7's (DSCore7Base._ld / _st).
#pragma once

#include "ds_game_rt.h"

namespace godot { class DSSoundNative; }

namespace dsg7 {

namespace rt = dsg::rt;                  // the generated code's integer helpers (rt::add, ...) are the ARM9 ones

struct Ctx7 {
	uint8_t *M = nullptr;              // main RAM (DSCoreBase.M, shared with the ARM9)
	int64_t msize = 0;
	uint8_t *W7 = nullptr;             // DSCore7Base.W7: shared WRAM as mapped to the ARM7 + ARM7 WRAM
	int64_t w7size = 0;
	int64_t sp = 0;                    // DSCore7Base._sp while C++ code runs
	std::vector<uint8_t> hook;         // (no ARM7 function is overridden in GDScript; kept for the generated CALLF)
	godot::Variant *core = nullptr;    // the DSGame7 object
	godot::DSSoundNative *sound = nullptr;   // the native mixer DSSound uses (sound registers 0x04000400-0x0400051F)
	godot::Array *mref = nullptr;      // [DSCoreBase.M] for DSSoundNative.write
};

namespace rt7 {

using namespace dsg::rt;

static const int64_t W7_BASE = 0x037F8000;
static const int64_t W7_SIZE = 0x18000;

int64_t io_read(Ctx7 &c, int64_t a, int64_t size);
void io_write(Ctx7 &c, int64_t a, int64_t size, int64_t v);
int64_t icall(Ctx7 &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7);
int64_t hle(Ctx7 &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7);
int64_t missing(Ctx7 &c, int64_t addr);
int64_t gd_call(Ctx7 &c, int i, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7,
		int64_t a8, int64_t a9, int64_t a10, int64_t a11);
int64_t untranslated(Ctx7 &c, int i);

// DSCore7Base._mram: main-RAM offset of an ARM7 address in 0x02xxxxxx (4 MiB mirror; the shared area at 0x7FF000)
inline int64_t mram(int64_t a) {
	const int64_t p = a & 0x3FFFFF;
	return p >= 0x3FF000 ? 0x7FF000 + (p & 0xFFF) : p;
}
inline int64_t w7off(int64_t a) { return (a >= W7_BASE && a < W7_BASE + W7_SIZE) ? a - W7_BASE : 0x8000 + (a & 0xFFFF); }

// PackedByteArray decode / encode with Godot's bounds rule
inline int64_t dec(const uint8_t *b, int64_t n, int64_t o, int64_t size) {
	if (o < 0 || o + size > n) return 0;
	switch (size) {
		case 1: return b[o];
		case 2: { uint16_t v; memcpy(&v, b + o, 2); return v; }
		case 4: { uint32_t v; memcpy(&v, b + o, 4); return v; }
	}
	int64_t v;
	memcpy(&v, b + o, 8);
	return v;
}
inline void enc(uint8_t *b, int64_t n, int64_t o, int64_t size, int64_t v) {
	if (o < 0 || o + size > n) return;
	switch (size) {
		case 1: b[o] = (uint8_t)v; return;
		case 2: { uint16_t x = (uint16_t)v; memcpy(b + o, &x, 2); return; }
		case 4: { uint32_t x = (uint32_t)v; memcpy(b + o, &x, 4); return; }
	}
	memcpy(b + o, &v, 8);
}

// DSCore7Base._ld
inline int64_t ld(Ctx7 &c, int64_t a, int64_t size, int64_t sgn) {
	a &= 0xFFFFFFFFLL;
	int64_t v = 0;
	if (a >= 0x02000000 && a < 0x03000000) {
		if (size != 1 && size != 2 && size != 4) return dec(c.M, c.msize, mram(a), 8);
		v = dec(c.M, c.msize, mram(a), size);
	} else if (a >= 0x03000000 && a < 0x04000000) {
		if (size != 1 && size != 2 && size != 4) return dec(c.W7, c.w7size, w7off(a), 8);
		v = dec(c.W7, c.w7size, w7off(a), size);
	} else {
		v = io_read(c, a, size);
	}
	if (sgn && size < 8) {
		const int64_t h = shl(1, 8 * size - 1);
		v = sub(add(v, h) & sub(shl(h, 1), 1), h);
	}
	return v;
}

// DSCore7Base._st
inline void st(Ctx7 &c, int64_t a, int64_t size, int64_t v) {
	a &= 0xFFFFFFFFLL;
	if (a >= 0x02000000 && a < 0x03000000) {
		enc(c.M, c.msize, mram(a), (size == 1 || size == 2 || size == 4) ? size : 8, v);
	} else if (a >= 0x03000000 && a < 0x04000000) {
		enc(c.W7, c.w7size, w7off(a), (size == 1 || size == 2 || size == 4) ? size : 8, v);
	} else {
		io_write(c, a, size, v);
	}
}

} // namespace rt7
} // namespace dsg7
