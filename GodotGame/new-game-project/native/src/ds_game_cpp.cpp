#include "ds_game_cpp.h"

#include "gen/ds_game_gen.h"

#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/variant_internal.hpp>

#include <algorithm>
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
			hle{ "_ncb_hle" }, deliver{ "_ncb_deliver" }, hle_icall{ "_ncb_hle_icall" }, missing{ "_ncb_missing" }, fast{ "_ncb_fast" }, f{ "_ncb_f" };
};
SN *g_sn = nullptr;
int64_t g_cnt[10] = {0};                          // callbacks per kind (stats): io_read io_write st set_i hle hle_icall missing fast f
std::unordered_map<int64_t, int64_t> g_io_hist;   // (stats) I/O register -> callbacks
std::vector<int64_t> g_f_hist;                    // (stats) hooked function index -> callbacks
bool g_stats = false;

inline int64_t as_int(const Variant &v) { return v.get_type() == Variant::INT ? (int64_t)v : (int64_t)(double)v; }

} // namespace

namespace dsg {
namespace rt {

static inline int64_t sx32(int64_t v) { return (int64_t)(int32_t)(uint32_t)v; }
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
	const int64_t sp = c.sp;
	g_cnt[0]++;
	if (g_stats) g_io_hist[a & ~3LL]++;
	c.calls_gd++;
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
				const int64_t sp = c.sp;
				c.calls_gd++;
				g_cnt[9]++;
				c.core->call(g_sn->deliver, sp);
				c.sp = sp;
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

bool fast_call(Ctx &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t *out) {
	const int64_t sp = c.sp;
	g_cnt[7]++;
	if (g_stats) g_io_hist[addr | 3]++;
	c.calls_gd++;
	const Variant v = c.core->call(g_sn->fast, sp, addr, a0, a1, a2);
	c.sp = sp;
	if (v.get_type() == Variant::NIL) return false;
	*out = as_int(v);
	return true;
}

int64_t gd_call(Ctx &c, int i, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7,
		int64_t a8, int64_t a9, int64_t a10, int64_t a11) {
	const int64_t sp = c.sp;
	c.calls_gd++;
	g_cnt[8]++;
	if (g_stats) { if ((int)g_f_hist.size() <= i) g_f_hist.resize(i + 1); g_f_hist[i]++; }
	const int64_t r = as_int(c.core->call(g_sn->f, sp, g_names[i], a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11));
	c.sp = sp;
	return r;
}

int64_t untranslated(Ctx &c, int i) {
	ERR_PRINT(vformat("DSGameCpp: %s has no C++ body", FUNC_NAME[i]));
	return 0;
}

} // namespace rt
} // namespace dsg

void DSGameCpp::_bind_methods() {
	ClassDB::bind_method(D_METHOD("start", "core", "mref", "hooks", "hle", "fast_on"), &DSGameCpp::start);
	ClassDB::bind_method(D_METHOD("set_watch", "on"), &DSGameCpp::set_watch);
	ClassDB::bind_method(D_METHOD("share", "io", "cpu", "gx", "io_hooked"), &DSGameCpp::share);
	ClassDB::bind_method(D_METHOD("body", "idx", "sp", "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7", "a8", "a9", "a10", "a11"), &DSGameCpp::body);
	ClassDB::bind_method(D_METHOD("icall", "addr", "sp", "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7"), &DSGameCpp::icall);
	ClassDB::bind_method(D_METHOD("func_count"), &DSGameCpp::func_count);
	ClassDB::bind_method(D_METHOD("func_addrs"), &DSGameCpp::func_addrs);
	ClassDB::bind_method(D_METHOD("gd_calls"), &DSGameCpp::gd_calls);
	ClassDB::bind_method(D_METHOD("stats", "on"), &DSGameCpp::stats);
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
	c.watch_on = false;
	c.hook.assign(dsg::NFUNC, 0);
	for (int64_t i = 0; i < hooks.size(); i++)
		if (hooks[i] >= 0 && hooks[i] < dsg::NFUNC) c.hook[hooks[i]] = 1;
	g_hle.clear();
	for (int64_t i = 0; i < hle.size(); i++) g_hle.insert(hle[i] & 0xFFFFFFFELL);
	g_index.clear();
	for (int i = 0; i < dsg::NFUNC; i++) g_index[dsg::FUNC_ADDR[i]] = i;
	for (size_t i = 0; i < sizeof(dsg::ALIAS_FROM) / sizeof(dsg::ALIAS_FROM[0]); i++) g_index[dsg::ALIAS_FROM[i]] = dsg::ALIAS_TO[i];
	g_names.clear();
	for (int i = 0; i < dsg::NFUNC; i++) g_names.push_back(StringName(dsg::FUNC_NAME[i]));
	return true;
}

void DSGameCpp::set_watch(bool on) { g_ctx.watch_on = on; }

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
	ERR_FAIL_INDEX_V(idx, dsg::NFUNC, 0);
	dsg::Ctx &c = g_ctx;
	c.sp = sp;
	return dsg::FUNC_BODY[idx](c, a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11);
}

int64_t DSGameCpp::icall(int64_t addr, int64_t sp, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5,
		int64_t a6, int64_t a7) {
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
	for (int k = 0; k < 10; k++) g_cnt[k] = 0;
	g_io_hist.clear();
	g_f_hist.clear();
	return s;
}
