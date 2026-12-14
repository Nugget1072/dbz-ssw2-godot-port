#include "ds_game_cpp.h"

#include "gen/ds_game_gen.h"
#include "ds_game7_cpp.h"
#include "ds_sampler.h"
#include "ds_mem_native.h"

#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/variant_internal.hpp>

#include <algorithm>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <x86intrin.h>
#endif
#include <array>
#include <chrono>
#include <cmath>

using namespace godot;

namespace {

dsg::Ctx g_ctx;                                   // one game per process (the GDScript build has one DSGame too)
std::unordered_map<int64_t, int32_t> g_index;     // function / alias address -> function index
std::unordered_set<int64_t> g_hle;                // DSCoreBase.hle addresses (runtime HLE: _icall goes to GDScript)
Variant *g_mref = nullptr;                        // keeps the [M] array (and so the RAM buffer) referenced (created in
                                                  // start: a global Variant would run Godot code before the library is set up)
std::vector<StringName> g_names;

struct SN {
	StringName io_read{ "_ncb_io_read" }, io_write{ "_ncb_io_write" }, st{ "_ncb_st" }, set_i{ "_ncb_set_i" },
			hle{ "_ncb_hle" }, deliver{ "_ncb_deliver" }, hle_icall{ "_ncb_hle_icall" }, missing{ "_ncb_missing" }, fast{ "_ncb_fast" }, f{ "_ncb_f" },
			irq_exit{ "_ncb_irq_exit" };
};
SN *g_sn = nullptr;
int64_t g_cnt[10] = {0};                          // callbacks per kind (stats): io_read io_write st set_i hle hle_icall missing fast f
std::unordered_map<int64_t, int64_t> g_io_hist;   // (stats) I/O register -> callbacks
std::vector<int64_t> g_f_hist;                    // (stats) hooked function index -> callbacks
bool g_stats = false;

// (stats) exclusive thread CPU time of each callback into GDScript: the GDScript part only (native code it calls
// back into and nested callbacks are subtracted; thread waits do not count: QueryThreadCycleTime)
inline uint64_t tcycles() {
#ifdef _WIN32
	ULONG64 v = 0;
	QueryThreadCycleTime(GetCurrentThread(), &v);
	return v;
#else
	return 0;
#endif
}
struct CbFrame {
	int64_t key;
	uint64_t t0, child;
};
thread_local std::vector<CbFrame> t_cb;
std::unordered_map<int64_t, std::pair<int64_t, uint64_t>> g_cb_time;   // key -> (calls, exclusive cycles)
struct CbTime {                       // around one callback (key: function index, or kind << 28 | address)
	bool on;
	explicit CbTime(int64_t key) : on(g_stats) {
		if (on) t_cb.push_back({ key, tcycles(), 0 });
	}
	~CbTime() {
		if (!on || t_cb.empty()) return;
		const CbFrame f = t_cb.back();
		t_cb.pop_back();
		const uint64_t dt = tcycles() - f.t0;
		auto &e = g_cb_time[f.key];
		e.first++;
		e.second += dt > f.child ? dt - f.child : 0;
		if (!t_cb.empty()) t_cb.back().child += dt;
	}
};
struct NativeTime {                   // around native code GDScript calls (stubs, _icall, the line loop)
	bool on;
	uint64_t t0;
	NativeTime() : on(g_stats && !t_cb.empty()), t0(on ? tcycles() : 0) {}
	~NativeTime() {
		if (on && !t_cb.empty()) t_cb.back().child += tcycles() - t0;
	}
};

inline int64_t as_int(const Variant &v) { return v.get_type() == Variant::INT ? (int64_t)v : (int64_t)(double)v; }

// ---- part 46 (phase 1.6b): DSMachine's scanline loop, DSTimers and the IRQ dispatch in C++ (same steps as GDScript)
// _cpu slots shared with DSCoreBase: 0 CPSR I/F, 1 in IRQ, 2 irq_count, 3 vcount, 4 disp_dirty, 5 card IRQ pending
// (DSHardware.card_irq_pending), 6 quit (DSMachine.stop)
const int64_t LINE_CYCLES = 2130;
const int64_t OS_INFO = 0x020E31BC;
struct Timers {
	bool on = false;                  // native (DSTimers delegates here)
	int32_t counter[4] = {0, 0, 0, 0}, reload[4] = {0, 0, 0, 0}, control[4] = {0, 0, 0, 0}, sub[4] = {0, 0, 0, 0};
	int run = 0;                      // DSTimers._on
};
Timers g_tmr;
using Regs = std::array<uint8_t, 128>;
struct Lines {
	bool on = false;
	int64_t line = 192;
	bool hb = false;                  // DSMachine._hb_latched
	int64_t spin_acc = 0;
	std::vector<std::pair<int, Regs>> runs[2], done[2];
	Regs cap[2];
	bool cache_ok[2] = {false, false};
	PackedByteArray *cache[2] = {nullptr, nullptr};
	bool prof = false;
	int64_t t_lines = 0, t_tmr = 0, t_cap = 0, t_irq = 0;
};
Lines g_ln;

inline int64_t usec() {
	return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline uint32_t io32(const dsg::Ctx &c, int o) { uint32_t v; memcpy(&v, c.IO + o, 4); return v; }
inline uint16_t io16(const dsg::Ctx &c, int o) { uint16_t v; memcpy(&v, c.IO + o, 2); return v; }
inline void io32w(dsg::Ctx &c, int o, uint32_t v) { memcpy(c.IO + o, &v, 4); }
inline int64_t m32(const dsg::Ctx &c, int64_t a) {        // DSCoreBase.r32
	const int64_t o = a - 0x02000000LL;
	if (o < 0 || o + 4 > c.msize) return 0;
	uint32_t v;
	memcpy(&v, c.M + o, 4);
	return v;
}
inline int64_t m16(const dsg::Ctx &c, int64_t a) {
	const int64_t o = a - 0x02000000LL;
	if (o < 0 || o + 2 > c.msize) return 0;
	uint16_t v;
	memcpy(&v, c.M + o, 2);
	return v;
}

} // namespace

namespace dsg {
namespace rt {

static inline int64_t sx32(int64_t v) { return (int64_t)(int32_t)(uint32_t)v; }
void raise_irq(Ctx &c, int bit);
void deliver(Ctx &c);
int64_t tmr_read(Ctx &c, int64_t o, int64_t size);
void tmr_write(Ctx &c, int64_t o, int64_t size, int64_t v);
static inline int64_t io_get(Ctx &c, int64_t o, int64_t size) {
	switch (size) {
		case 1: return c.IO[o];
		case 2: { uint16_t v; memcpy(&v, c.IO + o, 2); return v; }
		case 8: { int64_t v; memcpy(&v, c.IO + o, 8); return v; }
	}
	uint32_t v;
	memcpy(&v, c.IO + o, 4);
	return v;
}
static inline void io_put(Ctx &c, int64_t o, int64_t size, int64_t v) {
	switch (size) {
		case 1: c.IO[o] = (uint8_t)v; return;
		case 2: { uint16_t x = (uint16_t)v; memcpy(c.IO + o, &x, 2); return; }
		case 8: memcpy(c.IO + o, &v, 8); return;
	}
	uint32_t x = (uint32_t)v;
	memcpy(c.IO + o, &x, 4);
}

// DSCoreBase._do_div (DIVCNT 0x280, numerator 0x290, denominator 0x298, quotient 0x2A0, remainder 0x2A8)
static void do_div(Ctx &c) {
	const int64_t mode = io_get(c, 0x280, 2) & 3;
	int64_t n, d;
	if (mode == 0) { n = sx32(io_get(c, 0x290, 4)); d = sx32(io_get(c, 0x298, 4)); }
	else if (mode == 1) { n = io_get(c, 0x290, 8); d = sx32(io_get(c, 0x298, 4)); }
	else { n = io_get(c, 0x290, 8); d = io_get(c, 0x298, 8); }
	int64_t q, r;
	if (d == 0) {
		q = n >= 0 ? -1 : 1;
		r = n;
		io_put(c, 0x280, 2, io_get(c, 0x280, 2) | 0x4000);
	} else {
		q = div(n, d);
		r = sub(n, mul(q, d));
		io_put(c, 0x280, 2, io_get(c, 0x280, 2) & ~0x4000LL);
	}
	if (mode == 0) { q = sx32(q); r = sx32(r); }
	io_put(c, 0x2A0, 8, q);
	io_put(c, 0x2A8, 8, r);
}

// DSCoreBase._do_sqrt (SQRTCNT 0x2B0, SQRT_RESULT 0x2B4, SQRT_PARAM 0x2B8): the same double operations
static void do_sqrt(Ctx &c) {
	const int64_t p = (io_get(c, 0x2B0, 2) & 1) == 0 ? io_get(c, 0x2B8, 4) : io_get(c, 0x2B8, 8);
	if (p < 0) {
		const double hi = sqrt((double)p + 18446744073709551616.0);
		io_put(c, 0x2B4, 4, (int64_t)hi);
		return;
	}
	int64_t res = (int64_t)floor(sqrt((double)p));
	while (mul(res, res) > p) res--;
	while (mul(res + 1, res + 1) <= p) res++;
	io_put(c, 0x2B4, 4, res);
}

int64_t io_read(Ctx &c, int64_t a, int64_t size) {
	// DSCoreBase.io_read for a plain register (no timer, DISPSTAT / VCOUNT, IPC, GXSTAT): the stored value (its _spin
	// busy-wait counter is a debug message only)
	const int64_t o = a - 0x04000000LL;
	if (c.IO != nullptr && o >= 0 && o + size <= c.iosize && !(o >= 0x100 && o < 0x110) && o != 0x004 && o != 0x006 &&
			o != 0x184 && o != 0x180 && o != 0x600 && o != 0x602)
		return io_get(c, o, size);
	if (c.IO != nullptr && c.cpu != nullptr && o >= 0 && o + size <= c.iosize) {
		if (o >= 0x100 && o < 0x110 && g_tmr.on) return tmr_read(c, o, size);
		if (o == 0x004) {                  // DISPSTAT (+ VCOUNT): DSCoreBase.io_read
			const int64_t vc = c.cpu[3];
			const int64_t d4 = io16(c, 4);
			int64_t ds = d4 & ~7LL;
			ds |= ((vc >= 192 && vc < 262) ? 1 : 0) | 2;
			if (vc == ((d4 >> 8) | ((d4 & 0x80) << 1))) ds |= 4;
			return size == 4 ? (ds | shl(vc, 16)) : ds;
		}
		if (o == 0x006) return c.cpu[3];
		if (o == 0x600 || o == 0x602) {   // GXSTAT: never busy, FIFO empty
			const int64_t gs = (io32(c, 0x600) & ~0x0FFF0000LL & ~(1LL << 27)) | (1LL << 25) | (1LL << 26);
			return (o == 0x600 && size == 4) ? gs : (o == 0x602 ? (gs >> 16) : (gs & 0xFFFF));
		}
	}
	const int64_t sp = c.sp;
	g_cnt[0]++;
	if (g_stats) g_io_hist[a & ~3LL]++;
	c.calls_gd++;
	CbTime ct((1LL << 28) | (a & 0xFFFFFFF));
	const int64_t r = as_int(c.core->call(g_sn->io_read, sp, a, size));
	c.sp = sp;
	return r;
}

void io_write(Ctx &c, int64_t a, int64_t size, int64_t v) {
	// DSCoreBase.io_write's geometry-engine path (part 32): log [addr, value] for the 3D renderer + store
	const int64_t o = a - 0x04000000LL;
	if (size == 4 && o >= 0x400 && o < 0x600 && !c.io_hooked && c.gx != nullptr) {
		v &= 0xFFFFFFFFLL;
		godot::Array e;
		e.append(a);
		e.append(v);
		c.gx->append(e);
		const uint32_t x = (uint32_t)v;
		memcpy(c.IO + o, &x, 4);
		return;
	}
	// DSCoreBase.io_write for a plain register: store (+ DIV / SQRT); everything with side effects goes to GDScript
	// (geometry ports of other sizes, IPC, IF, DMA, timers, VRAMCNT, card start, display registers: line capture flag)
	if (!c.io_hooked && c.IO != nullptr && c.cpu != nullptr && o >= 0 && o + size <= c.iosize &&
			((o < 0x80) || (o >= 0x1000 && o < 0x1080 && o + size <= 0x1080))) {
		io_put(c, o, size, v);           // a display register: stored; DSMachine's line capture copies the block again
		c.cpu[4] = 1;
		return;
	}
	if (!c.io_hooked && c.IO != nullptr && g_tmr.on && o >= 0x100 && o < 0x110 && o + size <= 0x110) {
		io_put(c, o, size, v);
		tmr_write(c, o, size, v);
		return;
	}
	if (!c.io_hooked && c.IO != nullptr && o >= 0 && o + size <= c.iosize && !(o >= 0x400 && o < 0x600) && o != 0x184 &&
			o != 0x188 && o != 0x214 && !(o >= 0xB0 && o < 0xE0) && !(o >= 0x100 && o < 0x110) && !(o >= 0x240 && o < 0x24A) &&
			!(o >= 0x1A4 && o < 0x1A8) && !(o < 0x80) && !(o < 0x1080 && o + size > 0x1000)) {
		io_put(c, o, size, v);
		if (o >= 0x280 && o < 0x2A0) do_div(c);
		else if (o >= 0x2B0 && o < 0x2C0) do_sqrt(c);
		return;
	}
	const int64_t sp = c.sp;
	g_cnt[1]++;
	if (g_stats) g_io_hist[(a & ~3LL) | 1]++;
	c.calls_gd++;
	CbTime ct((2LL << 28) | (a & 0xFFFFFFF));
	c.core->call(g_sn->io_write, sp, a, size, v);
	c.sp = sp;
}

void st_gd(Ctx &c, int64_t a, int64_t size, int64_t v) {
	const int64_t sp = c.sp;
	g_cnt[2]++;
	c.calls_gd++;
	c.core->call(g_sn->st, sp, a, size, v);
	c.sp = sp;
}

int64_t set_i(Ctx &c, int64_t bits, int64_t mask) {
	if (c.cpu != nullptr) {
		// DSCoreBase._set_i: the flag change here; _deliver_pending_irqs only when it would take an interrupt
		// (IME bit 0 and IF & IE != 0: otherwise its loop does nothing and on_irq_exit is not called)
		const int64_t old = c.cpu[0] & mask;
		c.cpu[0] = (c.cpu[0] & ~mask) | (bits & mask);
		if ((c.cpu[0] & 0x80) == 0 && c.cpu[1] == 0) {
			uint16_t ime;
			uint32_t ie, iflag;
			memcpy(&ime, c.IO + 0x208, 2);
			memcpy(&ie, c.IO + 0x210, 4);
			memcpy(&iflag, c.IO + 0x214, 4);
			if ((ime & 1) && (ie & iflag)) {
				g_cnt[9]++;
				deliver(c);
			}
		}
		return old;
	}
	const int64_t sp = c.sp;
	g_cnt[3]++;
	c.calls_gd++;
	const int64_t r = as_int(c.core->call(g_sn->set_i, sp, bits, mask));
	c.sp = sp;
	return r;
}

static inline int64_t pack(int64_t q, int64_t r) { return (q & 0xFFFFFFFFLL) | shl(r & 0xFFFFFFFFLL, 32); }
static inline bool ult(int64_t a, int64_t b) { return (a ^ INT64_MIN) < (b ^ INT64_MIN); }
static void udiv64(int64_t n, int64_t d, int64_t &q, int64_t &r) {   // DSCoreBase._udiv64
	if (d == 0) { q = n; r = n; return; }
	if (d < 0) { if (!ult(n, d)) { q = 1; r = sub(n, d); } else { q = 0; r = n; } return; }
	if (n >= 0) { q = n / d; r = n % d; return; }
	q = shl(((n >> 1) & 0x7FFFFFFFFFFFFFFFLL) / d, 1);
	r = sub(n, mul(q, d));
	if (!ult(r, d)) { q = add(q, 1); r = sub(r, d); }
}

int64_t hle(Ctx &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7) {
	// DSCoreBase._hle: no handler -> 0; the boot-time handlers below (ds_core_base.gd install lines) computed here
	if (!g_hle.count(addr)) return 0;
	if (c.cpu != nullptr) {
		switch (addr) {
			case 0x020AB358LL: return set_i(c, 0, 0x80);
			case 0x020AB36CLL: return set_i(c, 0x80, 0x80);
			case 0x020AB380LL: return set_i(c, a0 & 0x80, 0x80);
			case 0x020AB398LL: return set_i(c, 0xC0, 0xC0);
			case 0x020AB3ACLL: return set_i(c, a0 & 0xC0, 0xC0);
			case 0x020AB3C4LL: return c.cpu[1] != 0 ? 0x12 : 0x1F;
		}
	}
	switch (addr) {
		case 0x020B5E30LL: {                 // _rt_s32_div
			const int64_t n = sx32(a0), d = sx32(a1);
			const int64_t un = absi(n) & 0xFFFFFFFFLL, ud = absi(d) & 0xFFFFFFFFLL;
			int64_t q = un, r = 0;
			if (ud != 0) { q = un / ud; r = un % ud; }
			if ((n < 0) != (d < 0)) q = neg(q);
			if (n < 0) r = neg(r);
			return pack(q, r);
		}
		case 0x020B603CLL:
		case 0x020B6044LL: {                 // _rt_u32_div
			const int64_t n = a0 & 0xFFFFFFFFLL, d = a1 & 0xFFFFFFFFLL;
			if (d == 0) return pack(n, 0);
			return pack(n / d, n % d);
		}
		case 0x020B5C28LL: { int64_t q, r; udiv64(a0, a1, q, r); return q; }                 // _rt_u64_div
		case 0x020B5C34LL: { int64_t q, r; udiv64(a0, a1, q, r); return a1 != 0 ? r : a0; }   // _rt_u64_mod
		case 0x020B5C80LL: return a1 == 0 ? a0 : div(a0, a1);                                   // _rt_s64_div
		case 0x020B5C70LL: return a1 == 0 ? a0 : sub(a0, mul(div(a0, a1), a1));                // _rt_s64_mod
	}
	const int64_t sp = c.sp;
	g_cnt[4]++;
	if (g_stats) g_io_hist[addr | 2]++;
	c.calls_gd++;
	CbTime ct((3LL << 28) | (addr & 0xFFFFFFF));
	const int64_t r = as_int(c.core->call(g_sn->hle, sp, addr, a0, a1, a2, a3, a4, a5, a6, a7));
	c.sp = sp;
	return r;
}

// DSCoreBase._icall: thumb bit off; runtime HLE first, then the translated function (or its GDScript override)
int64_t icall(Ctx &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7) {
	addr &= 0xFFFFFFFELL;
	const int64_t sp = c.sp;
	if (g_hle.count(addr)) {
		c.calls_gd++;
		g_cnt[5]++;
		CbTime ct((3LL << 28) | (addr & 0xFFFFFFF));
		const int64_t r = as_int(c.core->call(g_sn->hle_icall, sp, addr, a0, a1, a2, a3, a4, a5, a6, a7));
		c.sp = sp;
		return r;
	}
	auto it = g_index.find(addr);
	if (it == g_index.end()) {
		c.calls_gd++;
		g_cnt[6]++;
		const int64_t r = as_int(c.core->call(g_sn->missing, sp, addr));
		c.sp = sp;
		return r;
	}
	const int i = it->second;
	if (c.hook[i]) return gd_call(c, i, a0, a1, a2, a3, a4, a5, a6, a7, 0, 0, 0, 0);
	return FUNC_BODY[i](c, a0, a1, a2, a3, a4, a5, a6, a7, 0, 0, 0, 0);
}

static inline bool ram(int64_t a) { a &= 0xFFFFFFFFLL; return a >= 0x02000000 && a < 0x02800000; }
static inline bool vram(int64_t a) { a &= 0xFFFFFFFFLL; return a >= 0x06000000 && a < 0x07000000; }

// DSCoreBase._fast_call's main-RAM cases (DSMemNative, the same static functions): 1 done (*out), 0 the translated
// code runs (null), -1 not handled here (GDScript: spin wait, CARD read, path lookup, VRAM destinations)
static int fast_native(Ctx &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t *out) {
	if (g_mref == nullptr || g_mref->get_type() != Variant::ARRAY) return -1;
	if (addr == 0x020AB3DCLL || addr == 0x020B23F0LL || addr == 0x020ADF08LL) return -1;
	if (vram(a1) || (addr == 0x020ABC4CLL && vram(a0))) return -1;
	const Array &h = *VariantInternal::get_array(g_mref);
	const int64_t B = 0x2000000;
	switch (addr) {
		case 0x020ABB30LL:
			if (ram(a1) && DSMemNative::clear16(h, a0, a1 - B, a2)) { *out = a0; return 1; }
			return 0;
		case 0x020ABB48LL:
			if (ram(a0) && ram(a1) && DSMemNative::copy16(h, a0 - B, a1 - B, a2)) { *out = a0; return 1; }
			return 0;
		case 0x020ABB64LL:
		case 0x020ABB90LL:
			if (ram(a1) && DSMemNative::clear32(h, a0, a1 - B, a2)) { *out = a0; return 1; }
			return 0;
		case 0x020ABB78LL:
		case 0x020ABBDCLL:
			if (ram(a0) && ram(a1) && DSMemNative::copy32(h, a0 - B, a1 - B, a2)) { *out = a0; return 1; }
			return 0;
		case 0x020ABC4CLL:
			if (ram(a0) && DSMemNative::fill8(h, a0 - B, a1, a2)) { *out = a0; return 1; }
			return 0;
		case 0x020ABCE0LL:
			if (ram(a0) && ram(a1) && DSMemNative::copy8(h, a0 - B, a1 - B, a2)) { *out = a0; return 1; }
			return 0;
		case 0x020ABE18LL:
		case 0x020ABF84LL:
			if (ram(a0) && ram(a1)) {
				const int64_t end = addr == 0x020ABE18LL ? DSMemNative::uncompress_lz8(h, a0 - B, a1 - B) : DSMemNative::uncompress_rl8(h, a0 - B, a1 - B);
				if (end >= 0) { *out = end + B; return 1; }
			}
			return 0;
	}
	return 0;
}

bool fast_call(Ctx &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t *out) {
	if (c.mem_native) {
		const int k = fast_native(c, addr, a0, a1, a2, out);
		if (k >= 0) return k == 1;
	}
	const int64_t sp = c.sp;
	g_cnt[7]++;
	if (g_stats) g_io_hist[addr | 3]++;
	c.calls_gd++;
	CbTime ct((4LL << 28) | (addr & 0xFFFFFFF));
	const Variant v = c.core->call(g_sn->fast, sp, addr, a0, a1, a2);
	c.sp = sp;
	if (v.get_type() == Variant::NIL) return false;
	*out = as_int(v);
	return true;
}

// DSGameFast.f_01ff8308 (display list -> GXFIFO by DMA, in chunks of 0x1D8 bytes), the same steps: per chunk the
// interrupts off, DMAxSAD / DAD, the [-1, src, words, data] entry for the 3D renderer, SAD advanced, CNT with the enable
// bit clear, interrupts restored. Returns false when its preconditions fail (GDScript: the translated original).
static bool display_list(Ctx &c, int64_t p1, int64_t p2, int64_t p3) {
	const int64_t ch = sx32(p1);
	int64_t src = p2 & 0xFFFFFFFFLL;
	int64_t left = p3 & 0xFFFFFFFFLL;
	const int base = (int)(0xB0 + 12 * ch);
	if (!c.dl_native || left == 0 || ch < 1 || ch > 3 || (left & 3) != 0 || (src & 3) != 0 || src < 0x02000000 ||
			src + left > 0x02800000 || c.io_hooked || c.watch_on || c.cpu == nullptr || c.gx == nullptr ||
			(io_get(c, base + 8, 4) & 0x80000000LL) != 0)
		return false;
	while (left != 0) {
		const int64_t cnt = left < 0x1D8 ? left : 0x1D8;
		const int64_t n = cnt >> 2;
		const int64_t old = set_i(c, 0x80, 0x80);
		io_put(c, base, 4, src);
		io_put(c, base + 4, 4, 0x4000400);
		const int64_t so = src - 0x02000000;
		PackedInt32Array w;
		w.resize(n);
		if (so >= 0 && so + n * 4 <= c.msize) memcpy(w.ptrw(), c.M + so, n * 4);
		Array e;
		e.resize(4);
		e[0] = (int64_t)-1;
		e[1] = src;
		e[2] = n;
		e[3] = w;
		c.gx->append(e);
		io_put(c, base, 4, src + 4 * n);
		io_put(c, base + 8, 4, 0x04400000LL | n);
		set_i(c, old & 0x80, 0x80);
		left -= cnt;
		src += cnt;
	}
	return true;
}

int64_t gd_call(Ctx &c, int i, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7,
		int64_t a8, int64_t a9, int64_t a10, int64_t a11) {
	if (i == c.dl_index && display_list(c, a0, a1, a2)) return 0;
	const int64_t sp = c.sp;
	c.calls_gd++;
	g_cnt[8]++;
	if (g_stats) { if ((int)g_f_hist.size() <= i) g_f_hist.resize(i + 1); g_f_hist[i]++; }
	CbTime ct(i);
	const int64_t r = as_int(c.core->call(g_sn->f, sp, g_names[i], a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11));
	c.sp = sp;
	return r;
}

int64_t untranslated(Ctx &c, int i) {
	ERR_PRINT(vformat("DSGameCpp: %s has no C++ body", FUNC_NAME[i]));
	return 0;
}

// DSMachine._irq_exit (DSCoreBase.on_irq_exit): only when it would reschedule does GDScript run it
static void irq_exit(Ctx &c) {
	if (c.cpu[1] != 0 || m16(c, OS_INFO) == 0) return;
	const int64_t sp = c.sp;
	c.calls_gd++;
	CbTime ct(5LL << 28);
	c.core->call(g_sn->irq_exit, sp);
	c.sp = sp;
}

// DSCoreBase._deliver_pending_irqs (OS_IrqHandler)
void deliver(Ctx &c) {
	int guard = 0, taken = 0;
	while ((io16(c, 0x208) & 1) != 0 && guard < 32) {
		const uint32_t pending = io32(c, 0x214) & io32(c, 0x210);
		if (pending == 0) break;
		int bit = 0;
		while ((pending & (1u << bit)) == 0) bit++;
		io32w(c, 0x214, io32(c, 0x214) & ~(1u << bit));
		const int64_t h = m32(c, 0x027E0004 + bit * 4);
		if (h >= 0x02000000 && h < 0x020B7000) {
			c.cpu[1] = 1;
			const int64_t sp = c.sp;
			icall(c, h, 0, 0, 0, 0, 0, 0, 0, 0);
			c.sp = sp;
			c.cpu[1] = 0;
		}
		c.cpu[2]++;
		taken++;
		guard++;
	}
	if (taken > 0) irq_exit(c);
}

// DSCoreBase.raise_irq
void raise_irq(Ctx &c, int bit) {
	io32w(c, 0x214, io32(c, 0x214) | (1u << bit));
	if ((c.cpu[0] & 0x80) == 0 && c.cpu[1] == 0) deliver(c);
}

// DSTimers.advance
static void tmr_advance(Ctx &c, int64_t cycles) {
	Timers &t = g_tmr;
	if (t.run == 0) return;
	static const int SHIFT[4] = {0, 6, 8, 10};
	int64_t prev_over = 0;
	for (int n = 0; n < 4; n++) {
		const int32_t ctl = t.control[n];
		int64_t over = 0;
		if ((ctl & 0x80) != 0) {
			int64_t ticks = 0;
			if (n > 0 && (ctl & 4) != 0) {
				ticks = prev_over;
			} else {
				const int s = SHIFT[ctl & 3];
				const int64_t tt = (int64_t)t.sub[n] + cycles;
				ticks = tt >> s;
				t.sub[n] = (int32_t)(tt & ((1LL << s) - 1));
			}
			if (ticks > 0) {
				int64_t v = (int64_t)t.counter[n] + ticks;
				if (v >= 0x10000) {
					const int64_t period = 0x10000 - (int64_t)t.reload[n];
					const int64_t excess = v - 0x10000;
					over = 1 + div(excess, period);
					v = (int64_t)t.reload[n] + (period == 0 ? excess : sub(excess, mul(div(excess, period), period)));
				}
				t.counter[n] = (int32_t)v;
				if (over > 0 && (ctl & 0x40) != 0) raise_irq(c, 3 + n);
			}
		}
		prev_over = over;
	}
}

// DSTimers.write
void tmr_write(Ctx &c, int64_t o, int64_t size, int64_t v) {
	Timers &t = g_tmr;
	for (int64_t k = 0; k < size; k++) {
		const int64_t a = o + k;
		if (a < 0x100 || a >= 0x110) continue;
		const int n = (int)((a - 0x100) >> 2);
		const int32_t b = (int32_t)((v >> (8 * k)) & 0xFF);
		switch ((a - 0x100) & 3) {
			case 0: t.reload[n] = (t.reload[n] & 0xFF00) | b; break;
			case 1: t.reload[n] = (t.reload[n] & 0x00FF) | (b << 8); break;
			case 2: {
				const int32_t was = t.control[n];
				t.control[n] = b;
				if ((b & 0x80) != 0 && (was & 0x80) == 0) {
					t.counter[n] = t.reload[n];
					t.sub[n] = 0;
				}
				t.run = (t.run & ~(1 << n)) | ((b & 0x80) != 0 ? (1 << n) : 0);
				break;
			}
		}
	}
}

// DSTimers.read (time passes a little on every counter read: busy-wait loops end)
int64_t tmr_read(Ctx &c, int64_t o, int64_t size) {
	tmr_advance(c, 16);
	Timers &t = g_tmr;
	int64_t v = 0;
	for (int64_t k = 0; k < size; k++) {
		const int64_t a = o + k;
		if (a < 0x100 || a >= 0x110) continue;
		const int n = (int)((a - 0x100) >> 2);
		int64_t b = 0;
		switch ((a - 0x100) & 3) {
			case 0: b = t.counter[n] & 0xFF; break;
			case 1: b = (t.counter[n] >> 8) & 0xFF; break;
			case 2: b = t.control[n]; break;
		}
		v |= b << (8 * k);
	}
	return v;
}

// DSMachine._irq / _irq_run
static void line_irq(Ctx &c, int bit) {
	if ((io32(c, 0x210) & (1u << bit)) == 0 || (io16(c, 0x208) & 1) == 0) return;
	const int64_t t0 = g_ln.prof ? usec() : 0;
	const int64_t h = m32(c, 0x027E0004 + bit * 4);
	if (h >= 0x02000000 && h < 0x020B7000) {
		c.cpu[1] = 1;
		const int64_t sp = c.sp;
		icall(c, h, 0, 0, 0, 0, 0, 0, 0, 0);
		c.sp = sp;
		c.cpu[1] = 0;
	}
	c.cpu[2]++;
	irq_exit(c);
	if (g_ln.prof) g_ln.t_irq += usec() - t0;
}

// DSMachine._capture_line
static void capture(Ctx &c, int line) {
	Lines &L = g_ln;
	if (line != 0 && c.cpu[4] == 0) {
		if (line == 191) {
			L.done[0] = L.runs[0];
			L.done[1] = L.runs[1];
			L.cache_ok[0] = L.cache_ok[1] = false;
		}
		return;
	}
	c.cpu[4] = 0;
	Regs a, b;
	memcpy(a.data(), c.IO, 128);
	memcpy(b.data(), c.IO + 0x1000, 128);
	if (line == 0) {
		L.runs[0].clear();
		L.runs[1].clear();
		L.runs[0].push_back({0, a});
		L.runs[1].push_back({0, b});
		L.cap[0] = a;
		L.cap[1] = b;
		return;
	}
	if (a != L.cap[0]) {
		L.runs[0].push_back({line, a});
		L.cap[0] = a;
	}
	if (b != L.cap[1]) {
		L.runs[1].push_back({line, b});
		L.cap[1] = b;
	}
	if (line == 191) {
		L.done[0] = L.runs[0];
		L.done[1] = L.runs[1];
		L.cache_ok[0] = L.cache_ok[1] = false;
	}
}

// DSMachine._advance_line_inner; returns 1 at line 192 (GDScript then parks and runs _after_vblank)
static int line_step(Ctx &c) {
	Lines &L = g_ln;
	const int64_t t0 = L.prof ? usec() : 0;
	if (++L.line == 263) L.line = 0;
	if (L.prof) {
		const int64_t tq = usec();
		tmr_advance(c, LINE_CYCLES);
		L.t_tmr += usec() - tq;
	} else {
		tmr_advance(c, LINE_CYCLES);
	}
	dsg7::a7_advance(LINE_CYCLES);
	if (c.cpu[5] != 0) {
		c.cpu[5] = 0;
		raise_irq(c, 19);
	}
	int ev = 0;
	const int line = (int)L.line;
	if (line < 192) {
		c.cpu[3] = line;
		if (L.prof) {
			const int64_t tq = usec();
			capture(c, line);
			L.t_cap += usec() - tq;
		} else {
			capture(c, line);
		}
		if (L.hb) line_irq(c, 1);
		if (line == 191) c.cpu[3] = 192;
	} else if (line == 262) {
		c.cpu[3] = 262;
		L.hb = (io16(c, 4) & 0x10) != 0;
		if (L.hb) line_irq(c, 1);
	} else if (line == 192) {
		c.cpu[3] = 192;
		ev = 1;
	} else {
		c.cpu[3] = 192;
	}
	if (L.prof) L.t_lines += usec() - t0;
	return ev;
}

} // namespace rt
} // namespace dsg

void DSGameCpp::_bind_methods() {
	ClassDB::bind_method(D_METHOD("start", "core", "mref", "hooks", "hle", "fast_on"), &DSGameCpp::start);
	ClassDB::bind_method(D_METHOD("set_watch", "on"), &DSGameCpp::set_watch);
	ClassDB::bind_method(D_METHOD("set_native_paths", "display_list", "mem"), &DSGameCpp::set_native_paths);
	ClassDB::bind_method(D_METHOD("share", "io", "cpu", "gx", "io_hooked"), &DSGameCpp::share);
	ClassDB::bind_method(D_METHOD("body", "idx", "sp", "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7", "a8", "a9", "a10", "a11"), &DSGameCpp::body);
	ClassDB::bind_method(D_METHOD("icall", "addr", "sp", "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7"), &DSGameCpp::icall);
	ClassDB::bind_method(D_METHOD("func_count"), &DSGameCpp::func_count);
	ClassDB::bind_method(D_METHOD("func_addrs"), &DSGameCpp::func_addrs);
	ClassDB::bind_method(D_METHOD("gd_calls"), &DSGameCpp::gd_calls);
	ClassDB::bind_method(D_METHOD("stats", "on"), &DSGameCpp::stats);
	ClassDB::bind_method(D_METHOD("tmr_load", "state"), &DSGameCpp::tmr_load);
	ClassDB::bind_method(D_METHOD("tmr_read", "sp", "o", "size"), &DSGameCpp::tmr_read);
	ClassDB::bind_method(D_METHOD("tmr_write", "o", "size", "v"), &DSGameCpp::tmr_write);
	ClassDB::bind_method(D_METHOD("tmr_advance", "sp", "cycles"), &DSGameCpp::tmr_advance);
	ClassDB::bind_method(D_METHOD("lines_start", "line", "hb", "spin_acc"), &DSGameCpp::lines_start);
	ClassDB::bind_method(D_METHOD("lines_prof", "on"), &DSGameCpp::lines_prof);
	ClassDB::bind_method(D_METHOD("lines_prof_take"), &DSGameCpp::lines_prof_take);
	ClassDB::bind_method(D_METHOD("run_vblank", "sp", "lines", "resumed"), &DSGameCpp::run_vblank);
	ClassDB::bind_method(D_METHOD("run_halt", "sp", "n", "lines", "resumed"), &DSGameCpp::run_halt);
	ClassDB::bind_method(D_METHOD("run_spin", "sp", "cycles", "resumed"), &DSGameCpp::run_spin);
	ClassDB::bind_method(D_METHOD("line_regs", "e"), &DSGameCpp::line_regs);
}

// core = the DSGame object; mref = [M]; hooks = function indices overridden in GDScript; hle = DSCoreBase.hle keys
bool DSGameCpp::start(const Variant &core, const Array &mref, const PackedInt64Array &hooks, const PackedInt64Array &hle, bool fast_on) {
	if (core.get_type() != Variant::OBJECT || mref.size() < 1) return false;
	Variant &v = const_cast<Array &>(mref)[0];
	if (v.get_type() != Variant::PACKED_BYTE_ARRAY) return false;
	PackedByteArray *m = VariantInternal::get_byte_array(&v);
	if (g_sn == nullptr) g_sn = new SN();
	if (g_mref == nullptr) g_mref = new Variant();
	*g_mref = mref;
	dsg::Ctx &c = g_ctx;
	if (c.core == nullptr) c.core = new Variant();
	*c.core = core;
	c.M = m->ptrw();
	c.msize = m->size();
	c.fast_on = fast_on;
	c.mem_native = false;
	c.dl_native = false;
	c.watch_on = false;
	c.hook.assign(dsg::NFUNC, 0);
	for (int64_t i = 0; i < hooks.size(); i++)
		if (hooks[i] >= 0 && hooks[i] < dsg::NFUNC) c.hook[hooks[i]] = 1;
	g_hle.clear();
	for (int64_t i = 0; i < hle.size(); i++) g_hle.insert(hle[i] & 0xFFFFFFFELL);
	g_index.clear();
	for (int i = 0; i < dsg::NFUNC; i++) g_index[dsg::FUNC_ADDR[i]] = i;
	for (size_t i = 0; i < sizeof(dsg::ALIAS_FROM) / sizeof(dsg::ALIAS_FROM[0]); i++) g_index[dsg::ALIAS_FROM[i]] = dsg::ALIAS_TO[i];
	c.dl_index = g_index.count(0x01FF8308LL) ? g_index[0x01FF8308LL] : -1;
	g_names.clear();
	for (int i = 0; i < dsg::NFUNC; i++) g_names.push_back(StringName(dsg::FUNC_NAME[i]));
	return true;
}

void DSGameCpp::set_watch(bool on) { g_ctx.watch_on = on; }

// part 46: C++ versions of GDScript fast paths: the display-list DMA (DSGameFast.f_01ff8308, `fastdma`) and the
// main-RAM MI functions of DSCoreBase._fast_call (DSMemNative)
void DSGameCpp::set_native_paths(bool display_list, bool mem) {
	g_ctx.dl_native = display_list;
	g_ctx.mem_native = mem;
}

// I/O registers, CPSR/in-IRQ array and the 3D command log of DSCoreBase, shared in place (see DSMemNative arr())
void DSGameCpp::share(const Variant &io, const Variant &cpu, const Array &gx, bool io_hooked) {
	dsg::Ctx &c = g_ctx;
	static Variant *hold_io = nullptr, *hold_cpu = nullptr;
	if (hold_io == nullptr) { hold_io = new Variant(); hold_cpu = new Variant(); }
	*hold_io = io;
	*hold_cpu = cpu;
	c.IO = nullptr;
	c.cpu = nullptr;
	if (hold_io->get_type() == Variant::PACKED_BYTE_ARRAY) {
		PackedByteArray *a = VariantInternal::get_byte_array(hold_io);
		c.IO = a->ptrw();
		c.iosize = a->size();
	}
	if (hold_cpu->get_type() == Variant::PACKED_INT64_ARRAY)
		c.cpu = VariantInternal::get_int64_array(hold_cpu)->ptrw();
	if (c.gx == nullptr) c.gx = new Array();
	*c.gx = gx;
	c.io_hooked = io_hooked || c.IO == nullptr;
}

int64_t DSGameCpp::body(int64_t idx, int64_t sp, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5,
		int64_t a6, int64_t a7, int64_t a8, int64_t a9, int64_t a10, int64_t a11) {
	NativeTime nt_;
	ERR_FAIL_INDEX_V(idx, dsg::NFUNC, 0);
	DSSampler::note();
	dsg::Ctx &c = g_ctx;
	c.sp = sp;
	return dsg::FUNC_BODY[idx](c, a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11);
}

int64_t DSGameCpp::icall(int64_t addr, int64_t sp, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5,
		int64_t a6, int64_t a7) {
	NativeTime nt_;
	DSSampler::note();
	dsg::Ctx &c = g_ctx;
	c.sp = sp;
	return dsg::rt::icall(c, addr, a0, a1, a2, a3, a4, a5, a6, a7);
}

int64_t DSGameCpp::func_count() const { return dsg::NFUNC; }

PackedInt64Array DSGameCpp::func_addrs() const {
	PackedInt64Array a;
	a.resize(dsg::NFUNC);
	for (int i = 0; i < dsg::NFUNC; i++) a[i] = dsg::FUNC_ADDR[i];
	return a;
}

int64_t DSGameCpp::gd_calls() const { return g_ctx.calls_gd; }

// (debug) callbacks so far per kind + the busiest I/O registers / HLE / fast-path addresses and hooked functions; resets
String DSGameCpp::stats(bool on) {
	g_stats = on;
	static const char *names[10] = { "io_read", "io_write", "st", "set_i", "hle", "hle_icall", "missing", "fast", "hooked", "deliver" };
	String s;
	for (int k = 0; k < 10; k++) s += vformat("%s %d ", names[k], g_cnt[k]);
	std::vector<std::pair<int64_t, int64_t>> v(g_io_hist.begin(), g_io_hist.end());
	std::sort(v.begin(), v.end(), [](auto &a, auto &b) { return a.second > b.second; });
	s += "| top:";
	for (size_t i = 0; i < v.size() && i < 16; i++) {
		static const char *k[4] = { "rd", "wr", "hle", "fast" };
		s += vformat(" %s %x x%d", k[v[i].first & 3], v[i].first & ~3LL, v[i].second);
	}
	std::vector<std::pair<int64_t, int>> fh;
	for (size_t i = 0; i < g_f_hist.size(); i++) if (g_f_hist[i]) fh.push_back({ g_f_hist[i], (int)i });
	std::sort(fh.begin(), fh.end(), [](auto &a, auto &b) { return a.first > b.first; });
	s += " | hooked:";
	for (size_t i = 0; i < fh.size() && i < 12; i++) s += vformat(" %s x%d", dsg::FUNC_NAME[fh[i].second], fh[i].first);
	{
		static uint64_t tsc0 = 0;
		static int64_t us0 = 0;
		const uint64_t tsc1 = __rdtsc();
		const int64_t us1 = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		const double per_us = (tsc0 != 0 && us1 > us0) ? (double)(tsc1 - tsc0) / (double)(us1 - us0) : 0.0;
		tsc0 = tsc1;
		us0 = us1;
		std::vector<std::pair<uint64_t, int64_t>> tv;
		uint64_t tot = 0;
		for (auto &kv : g_cb_time) {
			tv.push_back({ kv.second.second, kv.first });
			tot += kv.second.second;
		}
		std::sort(tv.begin(), tv.end(), [](auto &a, auto &b) { return a.first > b.first; });
		s += vformat(" | GDScript time (us per 600 frames, exclusive), total %d:", per_us > 0 ? (int64_t)(tot / per_us) : -1);
		static const char *kinds[6] = { "f", "rd", "wr", "hle", "fast", "irqexit" };
		for (size_t i = 0; i < tv.size() && i < 24; i++) {
			const int64_t key = tv[i].second;
			const int kind = (int)(key >> 28);
			const String nm = kind == 0 ? String(dsg::FUNC_NAME[key]) : vformat("%s %x", kinds[kind], key & 0xFFFFFFF);
			s += vformat(" %s=%d/%d", nm, per_us > 0 ? (int64_t)(tv[i].first / per_us) : -1, g_cb_time[key].first);
		}
		g_cb_time.clear();
	}
	for (int k = 0; k < 10; k++) g_cnt[k] = 0;
	g_io_hist.clear();
	g_f_hist.clear();
	return s;
}


// ---- part 46 (phase 1.6b): the scanline loop (DSMachine) and the ARM9 timers (DSTimers) in C++
void DSGameCpp::tmr_load(const PackedInt64Array &st) {
	Timers &t = g_tmr;
	if (st.size() < 17) return;
	for (int n = 0; n < 4; n++) {
		t.counter[n] = (int32_t)st[n];
		t.reload[n] = (int32_t)st[4 + n];
		t.control[n] = (int32_t)st[8 + n];
		t.sub[n] = (int32_t)st[12 + n];
	}
	t.run = (int)st[16];
	t.on = true;
}

int64_t DSGameCpp::tmr_read(int64_t sp, int64_t o, int64_t size) {
	NativeTime nt_;
	dsg::Ctx &c = g_ctx;
	c.sp = sp;
	return dsg::rt::tmr_read(c, o, size);
}

void DSGameCpp::tmr_write(int64_t o, int64_t size, int64_t v) { dsg::rt::tmr_write(g_ctx, o, size, v); }

void DSGameCpp::tmr_advance(int64_t sp, int64_t cycles) {
	NativeTime nt_;
	dsg::Ctx &c = g_ctx;
	c.sp = sp;
	dsg::rt::tmr_advance(c, cycles);
}

bool DSGameCpp::lines_start(int64_t line, bool hb, int64_t spin_acc) {
	if (!g_tmr.on || g_ctx.cpu == nullptr || g_ctx.IO == nullptr || !dsg7::a7_active()) return false;
	g_ln.line = line;
	g_ln.hb = hb;
	g_ln.spin_acc = spin_acc;
	g_ln.on = true;
	return true;
}

void DSGameCpp::lines_prof(bool on) { g_ln.prof = on; }

// DSMachine._vblank_wait's loop (from the flag reset on): lines until the VBlank handler sets the IntrWait flag.
// >= 0: done (lines run); < 0: line 192 reached, -(lines + 1): GDScript parks / runs _after_vblank, then calls again
// with resumed = true (the rest of that loop iteration: count, limit).
int64_t DSGameCpp::run_vblank(int64_t sp, int64_t lines, bool resumed) {
	NativeTime nt_;
	DSSampler::note();
	dsg::Ctx &c = g_ctx;
	for (;;) {
		if (!resumed) {
			if ((m32(c, 0x027E3FF8) & 1) != 0 || c.cpu[6] != 0) return lines;
			c.sp = sp;
			if (dsg::rt::line_step(c)) return -(lines + 1);
		}
		resumed = false;
		lines++;
		if (lines > 263 * 4) {   // the VBlank handler never set the flag
			const int64_t o = 0x027E3FF8 - 0x02000000;
			const uint32_t v = (uint32_t)m32(c, 0x027E3FF8) | 1u;
			memcpy(c.M + o, &v, 4);
		}
	}
}

// DSMachine._os_halt's loop: lines until an interrupt is taken (irq_count != n), at most 263 * 8
int64_t DSGameCpp::run_halt(int64_t sp, int64_t n, int64_t lines, bool resumed) {
	NativeTime nt_;
	DSSampler::note();
	dsg::Ctx &c = g_ctx;
	for (;;) {
		if (!resumed) {
			if (c.cpu[2] != n || c.cpu[6] != 0) return lines;
			c.sp = sp;
			if (dsg::rt::line_step(c)) return -(lines + 1);
		}
		resumed = false;
		lines++;
		if (lines > 263 * 8) return lines;
	}
}

// DSMachine._spin_wait: `cycles` ARM9 cycles pass; 0 done, -1 line 192 (call again with add = 0, resumed = true)
int64_t DSGameCpp::run_spin(int64_t sp, int64_t cycles, bool resumed) {
	NativeTime nt_;
	DSSampler::note();
	dsg::Ctx &c = g_ctx;
	if (!resumed) g_ln.spin_acc += cycles / 2;
	for (;;) {
		if (!(g_ln.spin_acc >= LINE_CYCLES && c.cpu[6] == 0)) return 0;
		g_ln.spin_acc -= LINE_CYCLES;
		c.sp = sp;
		if (dsg::rt::line_step(c)) return -1;
	}
}

static int64_t sx28(int64_t v) {
	v &= 0x0FFFFFFF;
	return (v & 0x08000000) ? v - 0x10000000 : v;
}

// DSMachine.line_regs / _build_line_regs: the last complete frame's registers of engine e on each of the 192 lines,
// the affine BGs' internal reference points in place of BGxX / BGxY
PackedByteArray DSGameCpp::line_regs(int64_t e) {
	ERR_FAIL_INDEX_V(e, 2, PackedByteArray());
	Lines &L = g_ln;
	if (L.cache[e] == nullptr) L.cache[e] = new PackedByteArray();
	if (L.cache_ok[e]) return *L.cache[e];
	PackedByteArray out;
	const auto &runs = L.done[e];
	if (!runs.empty()) {
		out.resize(192 * 128);
		uint8_t *w = out.ptrw();
		auto u32 = [](const Regs &r, int o) { uint32_t v; memcpy(&v, r.data() + o, 4); return (int64_t)v; };
		auto s16 = [](const Regs &r, int o) { int16_t v; memcpy(&v, r.data() + o, 2); return (int64_t)v; };
		int64_t r0 = 0, r1 = 0, r2 = 0, r3 = 0, s0 = 0, s1 = 0, s2 = 0, s3 = 0;
		size_t ri = 0;
		const Regs *raw = nullptr;
		for (int line = 0; line < 192; line++) {
			if (ri < runs.size() && runs[ri].first == line) {
				const Regs *prev = raw;
				raw = &runs[ri].second;
				ri++;
				const int64_t x0 = u32(*raw, 0x28), x1 = u32(*raw, 0x2C), x2 = u32(*raw, 0x38), x3 = u32(*raw, 0x3C);
				s0 = s16(*raw, 0x22);
				s1 = s16(*raw, 0x26);
				s2 = s16(*raw, 0x32);
				s3 = s16(*raw, 0x36);
				const bool first = line == 0;
				r0 = (first || x0 != u32(*prev, 0x28)) ? sx28(x0) : r0 + s0;
				r1 = (first || x1 != u32(*prev, 0x2C)) ? sx28(x1) : r1 + s1;
				r2 = (first || x2 != u32(*prev, 0x38)) ? sx28(x2) : r2 + s2;
				r3 = (first || x3 != u32(*prev, 0x3C)) ? sx28(x3) : r3 + s3;
			} else {
				r0 += s0;
				r1 += s1;
				r2 += s2;
				r3 += s3;
			}
			uint8_t *d = w + line * 128;
			memcpy(d, raw->data(), 128);
			const uint32_t q0 = (uint32_t)(r0 & 0x0FFFFFFF), q1 = (uint32_t)(r1 & 0x0FFFFFFF), q2 = (uint32_t)(r2 & 0x0FFFFFFF),
					q3 = (uint32_t)(r3 & 0x0FFFFFFF);
			memcpy(d + 0x28, &q0, 4);
			memcpy(d + 0x2C, &q1, 4);
			memcpy(d + 0x38, &q2, 4);
			memcpy(d + 0x3C, &q3, 4);
		}
	}
	*L.cache[e] = out;
	L.cache_ok[e] = true;
	return out;
}

PackedInt64Array DSGameCpp::lines_prof_take() {
	PackedInt64Array a;
	a.push_back(g_ln.t_lines);
	a.push_back(g_ln.t_tmr);
	a.push_back(g_ln.t_cap);
	a.push_back(g_ln.t_irq);
	g_ln.t_lines = g_ln.t_tmr = g_ln.t_cap = g_ln.t_irq = 0;
	return a;
}
