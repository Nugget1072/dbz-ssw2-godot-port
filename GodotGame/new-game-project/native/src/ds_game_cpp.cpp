#include "ds_game_cpp.h"

#include "gen/ds_game_gen.h"
#include "ds_game7_cpp.h"
#include "ds_sampler.h"
#include "ds_mem_native.h"
#include "ds_fs_native.h"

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
			irq_exit{ "_ncb_irq_exit" }, dma{ "_ncb_dma" }, sw{ "_ncb_switch" };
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

// ---- part 46 (phase 2.1a): DSHardware's VRAM page table, palette / OAM / VRAM bus and immediate DMA in C++ (the
// same steps; the bank / palette / OAM buffers and bank_gen are DSHardware's own, shared in place)
const int64_t VPAGE = 0x4000;
const int VPAGES = (0x6900000 - 0x6000000) / 0x4000;
struct VMap {
	int b;
	int64_t off;
};
struct Hw {
	bool on = false;
	Variant *slot[13] = {};           // bank 0..8, pal, oam, bank_gen (the shared Variants; pointers fetched per access,
	                                  // as a GDScript write would: a copy-on-write detach never leaves a stale pointer)
	std::vector<VMap> pages[VPAGES];
	Variant *hold = nullptr;          // keeps [bank, pal, oam, bank_gen, vramcnt, DSHardware] referenced
	Variant *obj = nullptr;           // DSHardware (remap_vram's results are set on it; a Variant: no godot-cpp wrapper)
	std::vector<int64_t> sig;         // the mapping DSHardware holds (valid while sig_ok: GDScript remaps clear it)
	bool sig_ok = false;
	uint8_t *buf(int i, int64_t &size) {
		PackedByteArray *p = VariantInternal::get_byte_array(slot[i]);
		size = p->size();
		return p->ptrw();
	}
	void gen_inc(int b) {
		PackedInt64Array *g = VariantInternal::get_int64_array(slot[11]);
		if (b < g->size()) g->ptrw()[b]++;
	}
};
Hw g_hw;

inline int64_t vram_key(int64_t addr) {   // DSHardware._vram_page
	const int64_t a = addr & 0xFFFFFF;
	switch (a & 0xE00000) {
		case 0x000000: return 0x6000000 + (a & 0x7FFFF);
		case 0x200000: return 0x6200000 + (a & 0x1FFFF);
		case 0x400000: return 0x6400000 + (a & 0x3FFFF);
		case 0x600000: return 0x6600000 + (a & 0x1FFFF);
	}
	return 0x6800000 + (a & 0xFFFFF);
}
inline const std::vector<VMap> *vram_pages(int64_t pk) {
	const int64_t i = (pk - 0x6000000) / VPAGE;
	return (i >= 0 && i < VPAGES) ? &g_hw.pages[i] : nullptr;
}
inline int64_t dec_n(const uint8_t *p, int64_t size) {   // decode_u8 / u16 / u32 (other sizes: u32)
	if (size == 1) return p[0];
	if (size == 2) { uint16_t v; memcpy(&v, p, 2); return v; }
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}

int64_t vram_read(int64_t addr, int64_t size) {
	const int64_t key = vram_key(addr), pk = key & ~(VPAGE - 1);
	const std::vector<VMap> *l = vram_pages(pk);
	if (l == nullptr || l->empty()) return 0;
	int64_t v = 0;
	const int64_t n = size == 1 ? 1 : (size == 2 ? 2 : 4);
	for (const VMap &e : *l) {
		const int64_t o = e.off + (key - pk);
		int64_t bs;
		const uint8_t *b = g_hw.buf(e.b, bs);
		if (o >= 0 && o + n <= bs) v |= dec_n(b + o, size);
	}
	return v;
}

void vram_write(int64_t addr, int64_t size, int64_t v) {
	const int64_t key = vram_key(addr), pk = key & ~(VPAGE - 1);
	const std::vector<VMap> *l = vram_pages(pk);
	if (l == nullptr) return;
	const int64_t n = size == 1 ? 1 : (size == 2 ? 2 : 4);
	for (const VMap &e : *l) {
		const int64_t o = e.off + (key - pk);
		int64_t bs;
		uint8_t *b = g_hw.buf(e.b, bs);
		if (o >= 0 && o + n <= bs) {
			const uint32_t x = (uint32_t)v;
			memcpy(b + o, &x, (size_t)n);
		}
		g_hw.gen_inc(e.b);
	}
}

// DSHardware.vram_write_bytes (without its debug I/O hook: the C++ paths are off while one is set)
void vram_write_bytes(int64_t dst, const uint8_t *src, int64_t n) {
	int64_t i = 0;
	while (i < n) {
		const int64_t key = vram_key(dst + i), pk = key & ~(VPAGE - 1);
		const int64_t chunk = std::min<int64_t>(n - i, VPAGE - (key - pk));
		const std::vector<VMap> *l = vram_pages(pk);
		if (l != nullptr) {
			for (const VMap &e : *l) {
				const int64_t o = e.off + (key - pk);
				int64_t bs;
				uint8_t *b = g_hw.buf(e.b, bs);
				if (o >= 0 && o + chunk <= bs) memcpy(b + o, src + i, (size_t)chunk);
				g_hw.gen_inc(e.b);
			}
		}
		i += chunk;
	}
}

// ---- part 46 (phase 2.1b): DSHardware's game-card interface (ROMCTRL command, data port, card DMA) in C++
struct Card {
	bool on = false;
	Variant *rom = nullptr;           // DSHardware.rom (shared)
	std::vector<uint8_t> buf;         // _card_buf
	int64_t pos = 0;                  // _card_pos
	int dma_depth = 0;                // DMAs running in C++ (DSHardware._dma_depth counts those in GDScript)
};
Card g_card;
int64_t g_fs[2] = { 0, 0 };
std::vector<uint8_t> g_hook0;      // the GDScript overrides given to start() (set_hook may only switch these)          // FSi_FindPath in C++: [native, translated] (DSCoreBase.fs_fast)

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
int64_t bus_read(Ctx &c, int64_t addr, int64_t size);
void bus_write(Ctx &c, int64_t addr, int64_t size, int64_t v);
void dma_control(Ctx &c, int ch);
void card_start(Ctx &c);
int64_t card_read_word(Ctx &c, bool in_dma);
static void vramcnt_write(Ctx &c, int64_t o, int64_t size);
static int64_t os_reschedule(Ctx &c);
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
	if (g_hw.on && !c.io_hooked && a >= 0x05000000) return bus_read(c, a, size);   // DSCoreBase.io_read -> hw.bus_read
	if (a == 0x04100010LL && g_card.on) return card_read_word(c, g_card.dma_depth > 0);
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
	if (!c.io_hooked && g_hw.on && a >= 0x05000000) {   // DSCoreBase.io_write -> hw.bus_write
		bus_write(c, a, size, v);
		return;
	}
	if (!c.io_hooked && g_hw.on && c.IO != nullptr && o >= 0x240 && o < 0x24A && o + size <= 0x24A) {
		io_put(c, o, size, v);
		vramcnt_write(c, o, size);
		return;
	}
	if (!c.io_hooked && g_card.on && c.IO != nullptr && o >= 0x1A4 && o < 0x1A8 && o + size <= 0x1A8) {
		io_put(c, o, size, v);           // ROMCTRL; bit 31 written as 1 starts the command (DSHardware.card_start)
		if (o + size > 0x1A7 && ((v >> (8 * (0x1A7 - o))) & 0x80) != 0) card_start(c);
		return;
	}
	if (!c.io_hooked && g_hw.on && c.IO != nullptr && o >= 0xB0 && o < 0xE0 && o + size <= 0xE0) {
		// DMA registers: stored, then a write reaching a channel's control byte that turns it on starts it
		// (DSCoreBase.io_write -> DSHardware.dma_control_written)
		const int ch = (int)((o - 0xB0) / 12);
		const bool was_on = (io32(c, 0xB0 + 12 * ch + 8) & 0x80000000u) != 0;
		io_put(c, o, size, v);
		if (o + size > 0xB0 + 12 * ch + 11 && !was_on) dma_control(c, ch);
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
		case 0x020A9F40LL:                   // OS_RescheduleThread (DSMachine._os_reschedule)
			if (c.os_native) return os_reschedule(c);
			break;
		case 0x020B1A2CLL:                   // DSCoreBase._card_set_task: the CARD worker's job runs right here
			if (g_card.on) {
				const int64_t CC = 0x020E5240LL, B = 0x02000000LL;
				wr32(c, CC + 0xD4 - B, CC + 0x40);
				wr32(c, CC + 0x3C - B, a0);
				wr32(c, CC + 0xE0 - B, rd_u32(c, CC + 0xE0 - B) | 8);
				icall(c, a0, CC, 0, 0, 0, 0, 0, 0, 0);
				return 0;
			}
			break;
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

static int64_t fast_card_read(Ctx &c, int64_t sl);

// DSCoreBase._pattern: n bytes repeating the low `unit` bytes of v
static std::vector<uint8_t> pattern(int64_t v, int unit, int64_t n) {
	std::vector<uint8_t> b((size_t)n);
	for (int64_t i = 0; i < n; i++) b[(size_t)i] = (uint8_t)(v >> (8 * (i % unit)));
	return b;
}

// DSCoreBase._fast_vram: the MI functions with a VRAM destination (1 done, 0 the translated code runs)
static int fast_vram(Ctx &c, const Array &h, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t *out) {
	const int64_t size = a2 & 0xFFFFFFFFLL;
	const int64_t B = 0x2000000;
	int64_t dest = a1;
	std::vector<uint8_t> bytes;
	switch (addr) {
		case 0x020ABB30LL:
		case 0x020ABB64LL:
		case 0x020ABB90LL: {
			if (size >= 0x80000000LL) { *out = a0; return 1; }
			const int unit = addr == 0x020ABB30LL ? 2 : 4;
			bytes = pattern(a0, unit, (size + unit - 1) / unit * unit);
			break;
		}
		case 0x020ABB48LL:
		case 0x020ABB78LL:
		case 0x020ABBDCLL: {
			if (size >= 0x80000000LL) { *out = a0; return 1; }
			const int unit = addr == 0x020ABB48LL ? 2 : 4;
			const int64_t n = (size + unit - 1) / unit * unit;
			if (!ram(a0) || !ram(a0 + n - 1)) return 0;
			const int64_t so = a0 - B;
			if (so < 0 || so + n > c.msize) return 0;
			bytes.assign(c.M + so, c.M + so + n);
			break;
		}
		case 0x020ABC4CLL:
			dest = a0;
			if (size > 0x10000000LL) return -1;   // (absurd sizes: GDScript)
			bytes.assign((size_t)size, (uint8_t)(a1 & 0xFF));
			break;
		case 0x020ABCE0LL: {
			if (!ram(a0) || !ram(a0 + size - 1)) return 0;
			const int64_t so = a0 - B;
			if (so < 0 || so + size > c.msize) return 0;
			bytes.assign(c.M + so, c.M + so + size);
			break;
		}
		case 0x020ABE18LL:
		case 0x020ABF84LL: {
			if (!ram(a0)) return 0;
			const Array res = addr == 0x020ABE18LL ? DSMemNative::uncompress_lz8_buf(h, a0 - B) : DSMemNative::uncompress_rl8_buf(h, a0 - B);
			if (res.is_empty()) return 0;
			const PackedByteArray pb = res[0];
			if (!pb.is_empty()) vram_write_bytes(dest & 0xFFFFFFFFLL, pb.ptr(), pb.size());
			*out = (int64_t)res[1] + B;
			return 1;
		}
		default:
			return 0;
	}
	if (!bytes.empty()) vram_write_bytes(dest & 0xFFFFFFFFLL, bytes.data(), (int64_t)bytes.size());
	*out = a0;
	return 1;
}

// DSCoreBase._fast_call's main-RAM cases (DSMemNative, the same static functions): 1 done (*out), 0 the translated
// code runs (null), -1 not handled here (GDScript: spin wait, CARD read, path lookup, VRAM destinations)
static int fast_native(Ctx &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t *out) {
	if (g_mref == nullptr || g_mref->get_type() != Variant::ARRAY) return -1;
	if (addr == 0x020B23F0LL && g_card.on && !c.io_hooked) { *out = fast_card_read(c, a0); return 1; }
	if (addr == 0x020ADF08LL && c.fs_native) {   // FSi_FindPath (DSCoreBase._fast_call: DSFSNative.find_path)
		const int64_t r = DSFSNative::find_path(*VariantInternal::get_array(g_mref), a0, c.sp);
		g_fs[r >= 0 ? 0 : 1]++;
		if (r < 0) return 0;
		*out = r;
		return 1;
	}
	if (addr == 0x020AB3DCLL || addr == 0x020B23F0LL || addr == 0x020ADF08LL) return -1;
	const Array &h = *VariantInternal::get_array(g_mref);
	if (vram(a1) || (addr == 0x020ABC4CLL && vram(a0))) return g_hw.on && !c.io_hooked ? fast_vram(c, h, addr, a0, a1, a2, out) : -1;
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

// DSHardware.bus_read / bus_write (generic ARM9 bus: DMA, run-time dispatched loads / stores outside main RAM)
int64_t bus_read(Ctx &c, int64_t addr, int64_t size) {
	addr &= 0xFFFFFFFFLL;
	switch (addr >> 24) {
		case 0x02: {
			const int64_t o = addr - 0x02000000;
			if (o < SIZE && o + (size == 1 ? 1 : (size == 2 ? 2 : 4)) <= c.msize) return dec_n(c.M + o, size);
			return 0;
		}
		case 0x04: return io_read(c, addr, size);
		case 0x05:
		case 0x07: {
			int64_t bs;
			const uint8_t *b = g_hw.buf((addr >> 24) == 0x05 ? 9 : 10, bs);
			const int64_t o = addr & 0x7FF;
			if (o + (size == 1 ? 1 : (size == 2 ? 2 : 4)) > bs) return 0;
			return dec_n(b + o, size);
		}
		case 0x06: return vram_read(addr, size);
	}
	return 0;
}

void bus_write(Ctx &c, int64_t addr, int64_t size, int64_t v) {
	addr &= 0xFFFFFFFFLL;
	switch (addr >> 24) {
		case 0x02: {
			const int64_t o = addr - 0x02000000;
			const int64_t n = size == 1 ? 1 : (size == 2 ? 2 : 4);
			if (o < SIZE && o + n <= c.msize) { const uint32_t x = (uint32_t)v; memcpy(c.M + o, &x, (size_t)n); }
			return;
		}
		case 0x04: io_write(c, addr, size, v); return;
		case 0x05:
		case 0x07: {
			if (size == 1) return;
			int64_t bs;
			uint8_t *b = g_hw.buf((addr >> 24) == 0x05 ? 9 : 10, bs);
			const int64_t o = addr & 0x7FF;
			const int64_t n = size == 2 ? 2 : 4;
			if (o + n <= bs) { const uint32_t x = (uint32_t)v; memcpy(b + o, &x, (size_t)n); }
			return;
		}
		case 0x06: vram_write(addr, size, v); return;
	}
}

// DSHardware.remap_vram, the same steps and orders: the CPU page table (C++ copy + DSHardware.pages) and the texture /
// palette / extended-palette slot lists, from VRAMCNT (GBATEK "VRAM bank allocation")
static const int64_t BANK_SIZE[9] = { 0x20000, 0x20000, 0x20000, 0x20000, 0x10000, 0x4000, 0x4000, 0x8000, 0x4000 };
static const int64_t LCDC_BASE[9] = { 0x6800000, 0x6820000, 0x6840000, 0x6860000, 0x6880000, 0x6890000, 0x6894000, 0x6898000, 0x68A0000 };

static void remap_vram() {
	Hw &h = g_hw;
	static const StringName s_map_gen("map_gen"), s_pages("pages"), s_tex("tex_slots"), s_texpal("texpal_slots"),
			s_bgext_a("bgext_a"), s_objext_a("objext_a"), s_bgext_b("bgext_b"), s_objext_b("objext_b"), s_dirty("dirty_vram");
	Variant &o = *h.obj;
	for (int i = 0; i < VPAGES; i++) h.pages[i].clear();
	std::vector<std::pair<int64_t, Array>> pl;   // DSHardware.pages in insertion order
	auto pair = [](int64_t a, int64_t b) { Array e; e.resize(2); e[0] = a; e[1] = b; return e; };
	auto lists = [](int n) { Array a; for (int i = 0; i < n; i++) a.append(Array()); return a; };
	Array tex = lists(4), texpal = lists(6), bgext_a = lists(4), objext_a, bgext_b = lists(4), objext_b;
	auto map = [&](int64_t base, int b, int64_t off, int64_t size) {   // DSHardware._map
		for (int64_t p = 0; p < size; p += VPAGE) {
			const int64_t key = base + p;
			size_t j = 0;
			while (j < pl.size() && pl[j].first != key) j++;
			if (j == pl.size()) pl.push_back({ key, Array() });
			pl[j].second.append(pair(b, off + p));
			const int64_t pi = (key - 0x6000000) / VPAGE;
			if (pi >= 0 && pi < VPAGES) h.pages[pi].push_back({ b, off + p });
		}
	};
	auto add = [&](Array &slots, int idx, int b, int64_t off) { ((Array)slots[idx]).append(pair(b, off)); };
	int64_t cs;
	const uint8_t *cnts = h.buf(12, cs);
	for (int i = 0; i < 9 && i < cs; i++) {
		const int cnt = cnts[i];
		const int64_t size = BANK_SIZE[i];
		if ((cnt & 0x80) == 0) continue;
		const int mst = cnt & 7, ofs = (cnt >> 3) & 3;
		switch (i) {
			case 0: case 1: case 2: case 3:
				switch (mst) {
					case 0: map(LCDC_BASE[i], i, 0, size); break;
					case 1: map(0x6000000 + 0x20000LL * ofs, i, 0, size); break;
					case 2: if (i < 2) map(0x6400000 + 0x20000LL * (ofs & 1), i, 0, size); break;
					case 3: add(tex, ofs, i, 0); break;
					case 4:
						if (i == 2) map(0x6200000, i, 0, size);
						else if (i == 3) map(0x6600000, i, 0, size);
						break;
				}
				break;
			case 4:
				switch (mst) {
					case 0: map(LCDC_BASE[i], i, 0, size); break;
					case 1: map(0x6000000, i, 0, size); break;
					case 2: map(0x6400000, i, 0, size); break;
					case 3: for (int k = 0; k < 4; k++) add(texpal, k, i, k * 0x4000LL); break;
					case 4: for (int k = 0; k < 4; k++) add(bgext_a, k, i, k * 0x2000LL); break;
				}
				break;
			case 5: case 6: {
				const int64_t o2 = (ofs & 1) * 0x4000LL + (ofs >> 1) * 0x10000LL;
				switch (mst) {
					case 0: map(LCDC_BASE[i], i, 0, size); break;
					case 1: map(0x6000000 + o2, i, 0, size); break;
					case 2: map(0x6400000 + o2, i, 0, size); break;
					case 3: add(texpal, (ofs & 1) + (ofs >> 1) * 4, i, 0); break;
					case 4:
						add(bgext_a, (ofs & 1) * 2, i, 0);
						add(bgext_a, (ofs & 1) * 2 + 1, i, 0x2000);
						break;
					case 5: objext_a.append(pair(i, 0)); break;
				}
				break;
			}
			case 7:
				if (mst == 0) map(LCDC_BASE[i], i, 0, size);
				else if (mst == 1) map(0x6200000, i, 0, size);
				else if (mst == 2) for (int k = 0; k < 4; k++) add(bgext_b, k, i, k * 0x2000LL);
				break;
			case 8:
				switch (mst) {
					case 0: map(LCDC_BASE[i], i, 0, size); break;
					case 1: map(0x6208000, i, 0, size); break;
					case 2: map(0x6600000, i, 0, size); break;
					case 3: objext_b.append(pair(i, 0)); break;
				}
				break;
		}
	}
	// part 46 (audit R-01): an unchanged mapping leaves DSHardware alone (map_gen = the renderer's cache key)
	std::vector<int64_t> sig;
	for (auto &e : pl) {
		sig.push_back(e.first);
		for (int64_t k = 0; k < e.second.size(); k++) {
			const Array p = e.second[k];
			sig.push_back(p[0]);
			sig.push_back(p[1]);
		}
		sig.push_back(-1);
	}
	for (const Array *sl : { &tex, &texpal, &bgext_a, &bgext_b }) {
		for (int64_t k = 0; k < sl->size(); k++) {
			const Array l = (*sl)[k];
			for (int64_t j = 0; j < l.size(); j++) {
				const Array p = l[j];
				sig.push_back(p[0]);
				sig.push_back(p[1]);
			}
			sig.push_back(-2);
		}
		sig.push_back(-3);
	}
	for (const Array *sl : { &objext_a, &objext_b }) {
		for (int64_t j = 0; j < sl->size(); j++) {
			const Array p = (*sl)[j];
			sig.push_back(p[0]);
			sig.push_back(p[1]);
		}
		sig.push_back(-4);
	}
	if (h.sig_ok && sig == h.sig) return;
	h.sig = sig;
	h.sig_ok = true;
	o.set(s_map_gen, (int64_t)o.get(s_map_gen) + 1);
	Dictionary pages;
	for (auto &e : pl) pages[e.first] = e.second;
	o.set(s_pages, pages);
	o.set(s_tex, tex);
	o.set(s_texpal, texpal);
	o.set(s_bgext_a, bgext_a);
	o.set(s_objext_a, objext_a);
	o.set(s_bgext_b, bgext_b);
	o.set(s_objext_b, objext_b);
	o.set(s_dirty, true);
}

// DSCoreBase.io_write's VRAMCNT case: per byte written, DSHardware.set_vramcnt (a remap when the value changes)
static void vramcnt_write(Ctx &c, int64_t o, int64_t size) {
	int64_t cs;
	uint8_t *cnts = g_hw.buf(12, cs);
	for (int64_t k = 0; k < size; k++) {
		const int64_t r = o + k - 0x240;   // DSHardware.vramcnt_index
		const int i = (r >= 0 && r <= 6) ? (int)r : ((r == 8 || r == 9) ? (int)r - 1 : -1);
		if (i < 0 || i >= cs) continue;
		const uint8_t v = c.IO[o + k];
		if (cnts[i] != v) {
			cnts[i] = v;
			remap_vram();
			cnts = g_hw.buf(12, cs);
		}
	}
}

// DSHardware._dma_run_inner for the transfers that do not touch I/O (display list -> GXFIFO, main RAM -> main RAM /
// VRAM, palette / OAM / VRAM loops); false (nothing done) for the rest: GDScript runs those (card data, I/O loops)
static bool dma_run(Ctx &c, int ch) {
	const int base = 0xB0 + 12 * ch;
	const int64_t src = io32(c, base) & 0x0FFFFFFE;
	const int64_t dst = io32(c, base + 4) & 0x0FFFFFFE;
	const int64_t cnt = io32(c, base + 8);
	int64_t n = cnt & 0x1FFFFF;
	if (n == 0) n = 0x200000;
	const int64_t w = (cnt & (1LL << 26)) != 0 ? 4 : 2;
	const int64_t sctl = (cnt >> 23) & 3, dctl = (cnt >> 21) & 3;
	const int64_t sstep = sctl == 0 ? w : (sctl == 1 ? -w : 0);
	const int64_t dstep = (dctl == 0 || dctl == 3) ? w : (dctl == 1 ? -w : 0);
	const int64_t bytes = n * w;
	if (w == 4 && sstep == 4 && dstep == 0 && (src >> 24) == 0x02 && dst >= 0x4000400 && dst < 0x4000440) {
		const int64_t so = src - 0x02000000;
		if (so + n * 4 > c.msize || c.gx == nullptr) return false;
		PackedInt32Array wds;
		wds.resize(n);
		memcpy(wds.ptrw(), c.M + so, (size_t)(n * 4));
		Array e;
		e.resize(4);
		e[0] = (int64_t)-1;
		e[1] = src;
		e[2] = n;
		e[3] = wds;
		c.gx->append(e);
	} else if (sstep == w && dstep == w && (src >> 24) == 0x02 && (dst >> 24) == 0x02) {
		if (!DSMemNative::copy8(*VariantInternal::get_array(g_mref), src - 0x02000000, dst - 0x02000000, bytes)) return false;
	} else if (sstep == w && dstep == w && (src >> 24) == 0x02 && (dst >> 24) == 0x06) {
		const int64_t so = src - 0x02000000;
		if (so + bytes > c.msize) return false;
		vram_write_bytes(dst, c.M + so, bytes);
	} else {
		auto okr = [](int64_t a) { const int64_t r = (a & 0xFFFFFFFFLL) >> 24; return r == 0x02 || r == 0x05 || r == 0x06 || r == 0x07; };
		const int64_t s_end = src + sstep * (n - 1), d_end = dst + dstep * (n - 1);
		// fixed I/O sources without read side effects in C++: the card data port (card DMA), the DMA fill registers
		const bool io_src = sstep == 0 && ((g_card.on && src == 0x04100010LL) || (src >= 0x040000E0LL && src + w <= 0x040000F0LL));
		// I/O destinations: io_write (in C++, or GDScript where C++ does not handle the register)
		const bool io_dst = (dst >> 24) == 0x04 && (d_end >> 24) == 0x04 && std::max(dst, d_end) < 0x04001100LL;
		if (!(io_src || (okr(src) && okr(s_end) && (src >> 24) == (s_end >> 24))) ||
				!(io_dst || (okr(dst) && okr(d_end) && (dst >> 24) == (d_end >> 24))))
			return false;
		int64_t s = src, d = dst;
		g_card.dma_depth++;
		for (int64_t k = 0; k < n; k++) {
			bus_write(c, d, w, bus_read(c, s, w));
			s += sstep;
			d += dstep;
		}
		g_card.dma_depth--;
	}
	if (sctl != 2) io32w(c, base, (uint32_t)(src + sstep * n));
	if (dctl != 2 && dctl != 3) io32w(c, base + 4, (uint32_t)(dst + dstep * n));
	const int64_t timing = (cnt >> 27) & 7;
	if ((cnt & (1LL << 25)) == 0 || timing == 0 || timing == 7) io32w(c, base + 8, (uint32_t)(cnt & 0x7FFFFFFF));
	if ((cnt & (1LL << 30)) != 0) raise_irq(c, 8 + ch);
	return true;
}

// DSHardware._dma_run: in C++ when it can, else GDScript
static void dma_any(Ctx &c, int ch) {
	if (!c.io_hooked && dma_run(c, ch)) return;
	const int64_t sp = c.sp;
	c.calls_gd++;
	CbTime ct((6LL << 28) | ch);
	c.core->call(g_sn->dma, sp, ch);
	c.sp = sp;
}

// DSHardware.dma_control_written: immediate (and geometry-FIFO) transfers run now
void dma_control(Ctx &c, int ch) {
	const int64_t cnt = io32(c, 0xB0 + 12 * ch + 8);
	if ((cnt & 0x80000000LL) == 0) return;
	const int64_t timing = (cnt >> 27) & 7;
	if (timing != 0 && timing != 7) return;
	dma_any(c, ch);
}

// ---- the game card (DSHardware.card_start / card_take_all / card_read_word, the same steps)
static const int64_t CHIP_ID = 0x00003FC2;

void card_start(Ctx &c) {
	const int64_t ctrl = io32(c, 0x1A4);
	const int64_t bs = (ctrl >> 24) & 7;
	const int64_t length = bs == 0 ? 0 : (bs == 7 ? 4 : (0x100LL << bs));
	const uint8_t *cmd = c.IO + 0x1A8;
	g_card.buf.assign((size_t)length, 0);
	if (cmd[0] == 0xB7) {
		int64_t a = ((int64_t)cmd[1] << 24) | ((int64_t)cmd[2] << 16) | ((int64_t)cmd[3] << 8) | cmd[4];
		if (a < 0x8000) a = 0x8000 + (a & 0x1FF);   // secure area reads are redirected on retail hardware
		const PackedByteArray *rom = VariantInternal::get_byte_array(g_card.rom);
		const int64_t rs = rom->size();
		const int64_t have = a < rs ? std::min<int64_t>(length, rs - a) : 0;
		if (have > 0) memcpy(g_card.buf.data(), rom->ptr() + a, (size_t)have);
		for (int64_t k = std::max<int64_t>(have, 0); k < length; k++) g_card.buf[(size_t)k] = 0xFF;
	} else if (cmd[0] == 0xB8 || cmd[0] == 0x90) {
		for (int64_t k = 0; k < length; k++) g_card.buf[(size_t)k] = (uint8_t)(CHIP_ID >> (8 * (k & 3)));
	} else {
		std::fill(g_card.buf.begin(), g_card.buf.end(), 0xFF);
	}
	g_card.pos = 0;
	if (length == 0) {
		io32w(c, 0x1A4, (uint32_t)(ctrl & ~0x80800000LL));
		return;
	}
	io32w(c, 0x1A4, (uint32_t)((ctrl | 0x00800000LL) | 0x80000000LL));
	for (int ch = 0; ch < 4; ch++) {   // DMA channels armed with start timing "DS cartridge slot" (5)
		int guard = 0;
		while (g_card.pos < (int64_t)g_card.buf.size() && guard < 0x10000) {
			const int64_t cnt = io32(c, 0xB0 + 12 * ch + 8);
			if ((cnt & 0x80000000LL) == 0 || ((cnt >> 27) & 7) != 5) break;
			dma_any(c, ch);
			guard++;
		}
	}
}

static void card_done(Ctx &c, bool in_dma) {   // the transfer's last word was taken
	io32w(c, 0x1A4, (uint32_t)(io32(c, 0x1A4) & ~0x80800000LL));
	if ((io16(c, 0x1A0) & 0x4000) != 0) {   // transfer-ready IRQ
		if (in_dma) c.cpu[5] = 1;            // card_irq_pending: raised at the next scanline
		else raise_irq(c, 19);
	}
}

int64_t card_read_word(Ctx &c, bool in_dma) {
	if (g_card.pos + 4 > (int64_t)g_card.buf.size()) return 0xFFFFFFFFLL;
	uint32_t v;
	memcpy(&v, g_card.buf.data() + g_card.pos, 4);
	g_card.pos += 4;
	if (g_card.pos >= (int64_t)g_card.buf.size()) card_done(c, in_dma);
	return v;
}

// card_take_all: the remaining whole words of the transfer (count returned; the data at g_card.buf[start..])
int64_t card_take_all(Ctx &c, int64_t &start, bool in_dma) {
	start = g_card.pos;
	if (g_card.pos >= (int64_t)g_card.buf.size()) return 0;
	const int64_t n = ((int64_t)g_card.buf.size() - g_card.pos) / 4 * 4;
	g_card.pos += n;
	if (g_card.pos >= (int64_t)g_card.buf.size()) card_done(c, in_dma);
	return n;
}

// DSCoreBase._fast_card_read (0x020B23F0, the CARD ROM read loop), the same steps
static int64_t fast_card_read(Ctx &c, int64_t sl) {
	const int64_t SB = 0x020E5240LL, B = 0x02000000LL;
	auto r32 = [&](int64_t a) { return rd_u32(c, a - B); };
	auto w32 = [&](int64_t a, int64_t v) { wr32(c, a - B, v); };
	while (true) {
		const int64_t r0 = r32(SB + 0x18);
		const int64_t r1 = r0 & 0xFFFFFE00LL;
		int64_t r8;
		if (r1 == r0 && (r32(SB + 0x1C) & 3) == 0 && r32(SB + 0x20) >= 0x200) {
			r8 = r32(SB + 0x1C);
		} else {
			r8 = (sl + 0x20) & 0xFFFFFFFFLL;
			w32(sl + 8, r1);
		}
		icall(c, 0x020B277CLL, (r1 >> 8) | 0xB7000000LL, (r1 << 24) & 0xFFFFFFFFLL, 0, 0, 0, 0, 0, 0);
		io_write(c, 0x040001A4LL, 4, r32(sl + 4));
		int64_t at;
		const int64_t got = card_take_all(c, at, false);
		const int64_t n = std::min<int64_t>(got / 4, 0x200) * 4;
		if (n > 0) {
			const uint8_t *d = g_card.buf.data() + at;
			if (ram(r8) && ram(r8 + n - 1) && in(c, r8 - B, n)) {
				memcpy(c.M + (r8 - B), d, (size_t)n);
			} else {
				for (int64_t k = 0; k < n; k += 4) {
					uint32_t x;
					memcpy(&x, d + k, 4);
					w32(r8 + k, x);
				}
			}
		}
		if (r8 == r32(SB + 0x1C)) {
			w32(SB + 0x18, r32(SB + 0x18) + 0x200);
			w32(SB + 0x1C, r32(SB + 0x1C) + 0x200);
			const int64_t left = (r32(SB + 0x20) - 0x200) & 0xFFFFFFFFLL;
			w32(SB + 0x20, left);
			if (left != 0) continue;
			return 0;
		}
		if (icall(c, 0x020B281CLL, sl, 0, 0, 0, 0, 0, 0, 0) == 0) return 0;
	}
}

// DSMachine._os_reschedule (OS_RescheduleThread 0x020A9F40), the same steps; only the switch itself (a Godot thread
// hand-over) runs in GDScript (DSMachine._switch through DSCoreBase.on_switch)
static int64_t os_reschedule(Ctx &c) {
	const int64_t B = 0x02000000LL;
	const int64_t dis = rd_u32(c, OS_INFO - 4 - B);
	if (dis != 0) return dis;
	if (rd_u16(c, OS_INFO + 4 - B) != 0 || c.cpu[1] != 0) {
		wr16(c, OS_INFO - B, 1);
		return 1;
	}
	const int64_t cur = rd_u32(c, OS_INFO + 8 - B);
	const int64_t nxt = icall(c, 0x020AA02CLL, 0, 0, 0, 0, 0, 0, 0, 0);
	if (nxt == cur || nxt == 0) return nxt;
	const int64_t cbs[2] = { rd_u32(c, OS_INFO - 0x10 - B), rd_u32(c, OS_INFO + 0x10 - B) };
	for (int64_t cb : cbs)
		if (cb != 0) icall(c, cb, cur, nxt, 0, 0, 0, 0, 0, 0);
	wr32(c, OS_INFO + 8 - B, nxt);
	const int64_t sp = c.sp;
	c.calls_gd++;
	CbTime ct(7LL << 28);
	c.core->call(g_sn->sw, sp, cur, nxt);
	c.sp = sp;
	return 1;
}

// DSMachine._irq_exit (DSCoreBase.on_irq_exit): only when it would reschedule does GDScript run it
static void irq_exit(Ctx &c) {
	if (c.cpu[1] != 0 || m16(c, OS_INFO) == 0) return;
	if (c.os_native) {
		wr16(c, OS_INFO - 0x02000000LL, 0);
		os_reschedule(c);
		return;
	}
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
	{
		// part 48 (audit round 3, X-01): the ARM7's IPC writes run ARM9 IRQ handlers through GDScript; one may switch
		// to another DS thread, which sets c.sp while it runs and leaves it there when it switches back (no ARM9
		// C++ frame below this call restores it). The GDScript loop gets the current thread's stack pointer back with
		// the switch (core._sp = a.sp); without this the next HBlank handler ran on the sound thread's stack.
		const int64_t sp = c.sp;
		dsg7::a7_advance(LINE_CYCLES);
		c.sp = sp;
	}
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

String DSGameCpp::build_stamp() { return String(DSN_STAMP); }

void DSGameCpp::_bind_methods() {
	ClassDB::bind_static_method("DSGameCpp", D_METHOD("build_stamp"), &DSGameCpp::build_stamp);
	ClassDB::bind_method(D_METHOD("start", "core", "mref", "hooks", "hle", "fast_on"), &DSGameCpp::start);
	ClassDB::bind_method(D_METHOD("set_watch", "on"), &DSGameCpp::set_watch);
	ClassDB::bind_method(D_METHOD("set_native_paths", "display_list", "mem", "fs"), &DSGameCpp::set_native_paths);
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
	ClassDB::bind_method(D_METHOD("hw_share", "hw", "bank", "pal", "oam", "gen", "vramcnt"), &DSGameCpp::hw_share);
	ClassDB::bind_method(D_METHOD("hw_pages", "flat"), &DSGameCpp::hw_pages);
	ClassDB::bind_method(D_METHOD("card_attach", "rom"), &DSGameCpp::card_attach);
	ClassDB::bind_method(D_METHOD("fs_counts"), &DSGameCpp::fs_counts);
	ClassDB::bind_method(D_METHOD("set_hook", "i", "on"), &DSGameCpp::set_hook);
	ClassDB::bind_method(D_METHOD("set_os_native", "on"), &DSGameCpp::set_os_native);
	ClassDB::bind_method(D_METHOD("card_start_gd", "sp"), &DSGameCpp::card_start_gd);
	ClassDB::bind_method(D_METHOD("card_word", "sp", "in_dma"), &DSGameCpp::card_word);
	ClassDB::bind_method(D_METHOD("card_take", "sp", "in_dma"), &DSGameCpp::card_take);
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
	g_hook0 = c.hook;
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
// part 46: a GDScript override whose feature is idle is skipped (the translated body runs directly); QoLGame switches
// it back on when the feature needs it (the override would only call super)
void DSGameCpp::set_os_native(bool on) { g_ctx.os_native = on; }

void DSGameCpp::set_hook(int64_t i, bool on) {
	if (i >= 0 && i < (int64_t)g_hook0.size() && g_hook0[(size_t)i] && i < (int64_t)g_ctx.hook.size()) g_ctx.hook[(size_t)i] = on ? 1 : 0;
}

PackedInt64Array DSGameCpp::fs_counts() { return PackedInt64Array({ g_fs[0], g_fs[1] }); }

void DSGameCpp::set_native_paths(bool display_list, bool mem, bool fs) {
	g_ctx.dl_native = display_list;
	g_ctx.mem_native = mem;
	g_ctx.fs_native = fs;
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
		static const char *kinds[8] = { "f", "rd", "wr", "hle", "fast", "irqexit", "dma", "switch" };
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


// part 46 (phase 2.1a): DSHardware's buffers (shared in place) and its VRAM page table
void DSGameCpp::hw_share(const Variant &hw, const Array &bank, const Variant &pal, const Variant &oam, const Variant &gen, const Variant &vramcnt) {
	Hw &h = g_hw;
	h.on = false;
	if (bank.size() != 9 || pal.get_type() != Variant::PACKED_BYTE_ARRAY || oam.get_type() != Variant::PACKED_BYTE_ARRAY ||
			gen.get_type() != Variant::PACKED_INT64_ARRAY || vramcnt.get_type() != Variant::PACKED_BYTE_ARRAY)
		return;
	if (h.hold == nullptr) h.hold = new Variant();
	Array keep;
	keep.append(bank);
	keep.append(pal);
	keep.append(oam);
	keep.append(gen);
	keep.append(vramcnt);
	*h.hold = keep;
	Array &k = *VariantInternal::get_array(h.hold);
	Array &bk = *VariantInternal::get_array(&k[0]);
	for (int i = 0; i < 9; i++) {
		Variant &bv = bk[i];
		if (bv.get_type() != Variant::PACKED_BYTE_ARRAY) return;
		h.slot[i] = &bv;
	}
	h.slot[9] = &k[1];
	h.slot[10] = &k[2];
	h.slot[11] = &k[3];
	h.slot[12] = &k[4];
	if (h.obj == nullptr) h.obj = new Variant();
	*h.obj = hw;
	h.on = true;
}

// flat [page key, bank, offset, ...] in DSHardware.pages order
void DSGameCpp::hw_pages(const PackedInt64Array &flat) {
	g_hw.sig_ok = false;   // DSHardware.remap_vram ran in GDScript
	for (int i = 0; i < VPAGES; i++) g_hw.pages[i].clear();
	for (int64_t i = 0; i + 2 < flat.size(); i += 3) {
		const int64_t p = (flat[i] - 0x6000000) / VPAGE;
		if (p >= 0 && p < VPAGES && flat[i + 1] >= 0 && flat[i + 1] < 9) g_hw.pages[p].push_back({ (int)flat[i + 1], flat[i + 2] });
	}
}


// part 46 (phase 2.1b): the card state lives here while attached (DSHardware's card functions call these)
void DSGameCpp::card_attach(const Variant &rom) {
	g_card.on = false;
	if (rom.get_type() != Variant::PACKED_BYTE_ARRAY) return;
	if (g_card.rom == nullptr) g_card.rom = new Variant();
	*g_card.rom = rom;
	g_card.buf.clear();
	g_card.pos = 0;
	g_card.dma_depth = 0;
	g_card.on = true;
}

void DSGameCpp::card_start_gd(int64_t sp) {
	NativeTime nt_;
	dsg::Ctx &c = g_ctx;
	c.sp = sp;
	dsg::rt::card_start(c);
}

int64_t DSGameCpp::card_word(int64_t sp, bool in_dma) {
	NativeTime nt_;
	dsg::Ctx &c = g_ctx;
	c.sp = sp;
	return dsg::rt::card_read_word(c, in_dma || g_card.dma_depth > 0);
}

PackedByteArray DSGameCpp::card_take(int64_t sp, bool in_dma) {
	NativeTime nt_;
	dsg::Ctx &c = g_ctx;
	c.sp = sp;
	int64_t at;
	const int64_t n = dsg::rt::card_take_all(c, at, in_dma || g_card.dma_depth > 0);
	PackedByteArray out;
	if (n > 0) {
		out.resize(n);
		memcpy(out.ptrw(), g_card.buf.data() + at, (size_t)n);
	}
	return out;
}
