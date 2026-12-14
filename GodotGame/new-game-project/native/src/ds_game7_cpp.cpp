#include "ds_game7_cpp.h"

#include "ds_sound_native.h"
#include "gen7/ds_game7_gen.h"

#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/variant_internal.hpp>

#include <chrono>
#include <unordered_map>
#include <unordered_set>

using namespace godot;

namespace {

dsg7::Ctx7 g7;
std::unordered_map<int64_t, int32_t> g7_index;
std::unordered_set<int64_t> g7_hle;
Variant *g7_hold_w7 = nullptr;

struct SN7 {
	StringName io_read{ "_ncb7_io_read" }, io_write{ "_ncb7_io_write" }, hle{ "_ncb7_hle" }, hle_icall{ "_ncb7_hle_icall" },
			missing{ "_ncb7_missing" };
};
SN7 *g7_sn = nullptr;

inline int64_t as_int(const Variant &v) { return v.get_type() == Variant::INT ? (int64_t)v : (int64_t)(double)v; }

// ---- ARM7 time (part 46, phase 1.6b): DSArm7's alarm scheduler and driver thread loop, the same steps as GDScript
const int64_t SND_QUEUE = 0x038080DC, SND_MSGBUF = 0x0380FF00, TAG_SOUND = 7;
struct Alarm {
	int64_t addr, fire, period, handler, arg;
};
bool g7_on = false;                   // started
int64_t g7_idle_sp = 0;               // DSCore7Base._sp between calls (every translated function restores it)
int64_t g7_cycles = 0;                // DSArm7.cycles7
std::vector<Alarm> g7_alarms;         // DSArm7.alarms (a Dictionary: insertion order kept, re-set keeps the place)
int64_t g7_next_due = 0;
bool g7_in_driver = false, g7_pending = false;
bool g7_prof = false;
int64_t g7_t_driver = 0, g7_t_mix = 0;

inline int64_t usec() {
	return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void a7_update_next_due() {
	g7_next_due = 1LL << 62;
	for (const Alarm &a : g7_alarms) g7_next_due = std::min(g7_next_due, a.fire);
}

int a7_find(int64_t addr) {
	for (size_t i = 0; i < g7_alarms.size(); i++)
		if (g7_alarms[i].addr == addr) return (int)i;
	return -1;
}

void a7_set(int64_t alarm, int64_t fire, int64_t period, int64_t handler, int64_t arg) {
	const int i = a7_find(alarm);
	if (i >= 0) g7_alarms[i] = { alarm, fire, period, handler, arg };
	else g7_alarms.push_back({ alarm, fire, period, handler, arg });
}

int64_t a7_call(int64_t addr, int64_t a0 = 0, int64_t a1 = 0, int64_t a2 = 0) {
	auto it = g7_index.find(addr);
	if (it == g7_index.end()) return 0;
	return dsg7::FUNC_BODY[it->second](g7, a0, a1, a2, 0, 0, 0, 0, 0, 0, 0, 0, 0);
}

// DSArm7._run_driver: one loop iteration of the driver thread per queued message
void a7_run_driver() {
	if (g7_in_driver) return;
	g7_in_driver = true;
	g7_pending = false;
	int guard = 0;
	for (;;) {
		g7.sp = g7_idle_sp;
		if (!(guard < 16 && a7_call(0x037FC78C, SND_QUEUE, SND_MSGBUF, 0) != 0)) break;
		g7.sp = g7_idle_sp;
		const int64_t periodic = dsg7::rt7::ld(g7, SND_MSGBUF, 4, 0) == 1 ? 1 : 0;
		g7.sp = g7_idle_sp; a7_call(0x038000E4);              // SND_UpdateExChannel
		g7.sp = g7_idle_sp; a7_call(0x038028BC);              // SND_CommandProc
		g7.sp = g7_idle_sp; a7_call(0x03801E68, periodic);    // SND_SeqMain
		g7.sp = g7_idle_sp; a7_call(0x037FFDD8, periodic);    // SND_ExChannelMain
		g7.sp = g7_idle_sp; a7_call(0x038022A8);              // SND_UpdateSharedWork
		g7.sp = g7_idle_sp; a7_call(0x037FEF24);              // random number update
		guard++;
	}
	g7.sp = g7_idle_sp;
	g7_in_driver = false;
}

// ARM7 OS services the port provides (DSArm7 boot_sound): ticks and alarms in emulated time
bool a7_os_hle(int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t *r) {
	switch (addr) {
		case 0x037FD264LL: *r = g7_cycles / 64; return true;                        // OS_GetTick
		case 0x037FD550LL: {                                                         // OS_CancelAlarm
			const int i = a7_find(a0);
			if (i >= 0) g7_alarms.erase(g7_alarms.begin() + i);
			dsg7::rt7::st(g7, a0, 4, 0);
			a7_update_next_due();
			*r = 0;
			return true;
		}
		case 0x037FD5E0LL: {                                                         // OS_SetPeriodicAlarm
			const int64_t start = (a1 & 0xFFFFFFFFLL) | dsg::rt::shl(a2 & 0xFFFFFFFFLL, 32);
			const int64_t period = (a3 & 0xFFFFFFFFLL) | dsg::rt::shl(a4 & 0xFFFFFFFFLL, 32);
			a7_set(a0, start, std::max<int64_t>(period, 1), a5, a6);
			dsg7::rt7::st(g7, a0, 4, a5);
			a7_update_next_due();
			*r = 0;
			return true;
		}
		case 0x037FD65CLL: {                                                         // OS_SetAlarm
			const int64_t t = (a1 & 0xFFFFFFFFLL) | dsg::rt::shl(a2 & 0xFFFFFFFFLL, 32);
			a7_set(a0, dsg::rt::add(g7_cycles / 64, t), 0, a3, a4);
			dsg7::rt7::st(g7, a0, 4, a3);
			a7_update_next_due();
			*r = 0;
			return true;
		}
	}
	return false;
}

} // namespace

namespace dsg7 {
namespace rt7 {

// DSCore7Base.io_read: sound registers (the native mixer), IPCFIFOCNT, the rest (IO7) in GDScript
int64_t io_read(Ctx7 &c, int64_t a, int64_t size) {
	if (a >= 0x04000400 && a < 0x04000520 && c.sound != nullptr) return c.sound->read(a - 0x04000400, size);
	if (a == 0x04000184) return 0x0101;
	const int64_t sp = c.sp;
	const int64_t r = as_int(c.core->call(g7_sn->io_read, sp, a, size));
	c.sp = sp;
	return r;
}

// DSCore7Base.io_write: sound registers (the native mixer), IPCFIFOSEND / the rest in GDScript
void io_write(Ctx7 &c, int64_t a, int64_t size, int64_t v) {
	if (a >= 0x04000400 && a < 0x04000520 && c.sound != nullptr) {
		c.sound->write(a - 0x04000400, size, v, *c.mref);
		return;
	}
	const int64_t sp = c.sp;
	c.core->call(g7_sn->io_write, sp, a, size, v);
	c.sp = sp;
}

int64_t hle(Ctx7 &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7) {
	if (!g7_hle.count(addr)) return 0;      // DSCore7Base._hle without a handler
	int64_t ro;
	if (a7_os_hle(addr, a0, a1, a2, a3, a4, a5, a6, &ro)) return ro;
	const int64_t sp = c.sp;
	const int64_t r = as_int(c.core->call(g7_sn->hle, sp, addr, a0, a1, a2, a3, a4, a5, a6, a7));
	c.sp = sp;
	return r;
}

int64_t icall(Ctx7 &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7) {
	addr &= 0xFFFFFFFELL;
	const int64_t sp = c.sp;
	if (g7_hle.count(addr)) {
		int64_t ro;
		if (a7_os_hle(addr, a0, a1, a2, a3, a4, a5, a6, &ro)) return ro;
		const int64_t r = as_int(c.core->call(g7_sn->hle_icall, sp, addr, a0, a1, a2, a3, a4, a5, a6, a7));
		c.sp = sp;
		return r;
	}
	auto it = g7_index.find(addr);
	if (it == g7_index.end()) return missing(c, addr);
	return FUNC_BODY[it->second](c, a0, a1, a2, a3, a4, a5, a6, a7, 0, 0, 0, 0);
}

int64_t missing(Ctx7 &c, int64_t addr) {
	const int64_t sp = c.sp;
	const int64_t r = as_int(c.core->call(g7_sn->missing, sp, addr));
	c.sp = sp;
	return r;
}

int64_t gd_call(Ctx7 &c, int i, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t) {
	ERR_PRINT(vformat("DSGame7Cpp: %s is not overridden in GDScript", FUNC_NAME[i]));
	return 0;
}

int64_t untranslated(Ctx7 &c, int i) {
	ERR_PRINT(vformat("DSGame7Cpp: %s has no C++ body", FUNC_NAME[i]));
	return 0;
}

} // namespace rt7
} // namespace dsg7

void DSGame7Cpp::_bind_methods() {
	ClassDB::bind_method(D_METHOD("start", "core7", "mref", "w7", "hle"), &DSGame7Cpp::start);
	ClassDB::bind_method(D_METHOD("body", "idx", "sp", "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7", "a8", "a9", "a10", "a11"), &DSGame7Cpp::body);
	ClassDB::bind_method(D_METHOD("icall", "addr", "sp", "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7"), &DSGame7Cpp::icall);
	ClassDB::bind_method(D_METHOD("func_addrs"), &DSGame7Cpp::func_addrs);
	ClassDB::bind_method(D_METHOD("set_idle_sp", "sp"), &DSGame7Cpp::set_idle_sp);
	ClassDB::bind_method(D_METHOD("advance", "cycles"), &DSGame7Cpp::advance);
	ClassDB::bind_method(D_METHOD("sound_cmd", "data"), &DSGame7Cpp::sound_cmd);
	ClassDB::bind_method(D_METHOD("set_prof", "on"), &DSGame7Cpp::set_prof);
	ClassDB::bind_method(D_METHOD("prof_take"), &DSGame7Cpp::prof_take);
}

namespace dsg7 {
bool a7_active() { return g7_on; }

// DSArm7.advance: this scanline's time plays with the current channel state, then the alarms that are due (oldest
// first, at most 64), then the driver thread if a message may be waiting
void a7_advance(int64_t cycles) {
	DSSoundNative *sn = g7.sound;
	int64_t t0 = 0;
	if (g7_prof) t0 = usec();
	sn->advance(cycles, *g7.mref);
	if (g7_prof) g7_t_mix += usec() - t0;
	g7_cycles += cycles;
	const int64_t now = g7_cycles / 64;
	if (now < g7_next_due) {
		if (g7_pending) {
			const int64_t t2 = g7_prof ? usec() : 0;
			a7_run_driver();
			if (g7_prof) g7_t_driver += usec() - t2;
		}
		return;
	}
	int guard = 0;
	while (guard < 64) {
		int due = -1;
		int64_t best = 0;
		for (size_t i = 0; i < g7_alarms.size(); i++) {
			const Alarm &e = g7_alarms[i];
			if (e.fire <= now && (due < 0 || e.fire < best)) {
				due = (int)i;
				best = e.fire;
			}
		}
		if (due < 0) break;
		if (guard == 0) sn->flush(*g7.mref);   // play what was due before the handlers change sample data / registers
		const Alarm e = g7_alarms[due];
		if (e.period > 0) {
			g7_alarms[due].fire = dsg::rt::add(g7_alarms[due].fire, e.period);
		} else {
			g7_alarms.erase(g7_alarms.begin() + due);
			g7.sp = g7_idle_sp;
			dsg7::rt7::st(g7, e.addr, 4, 0);
		}
		g7.sp = g7_idle_sp;
		dsg7::rt7::icall(g7, e.handler, e.arg, 0, 0, 0, 0, 0, 0, 0);
		g7.sp = g7_idle_sp;
		g7_pending = true;
		guard++;
		if (guard == 64 || g7_alarms.empty()) break;
	}
	if ((guard > 0 && guard < 64) || now >= g7_next_due) a7_update_next_due();
	if (g7_pending) {
		const int64_t t2 = g7_prof ? usec() : 0;
		a7_run_driver();
		if (g7_prof) g7_t_driver += usec() - t2;
	}
}
} // namespace dsg7

void DSGame7Cpp::set_idle_sp(int64_t sp) { g7_idle_sp = sp; }

void DSGame7Cpp::advance(int64_t cycles) {
	if (g7_on) dsg7::a7_advance(cycles);
}

// DSArm7._sound: the driver's PXI callback queues the command list / wakes the thread, then the thread runs
void DSGame7Cpp::sound_cmd(int64_t data) {
	if (!g7_on) return;
	g7.sp = g7_idle_sp;
	a7_call(0x03802868, TAG_SOUND, data);
	g7.sp = g7_idle_sp;
	g7_pending = true;
	a7_run_driver();
}

void DSGame7Cpp::set_prof(bool on) { g7_prof = on; }

PackedInt64Array DSGame7Cpp::prof_take() {
	PackedInt64Array a;
	a.push_back(g7_t_driver);
	a.push_back(g7_t_mix);
	g7_t_driver = 0;
	g7_t_mix = 0;
	return a;
}

bool DSGame7Cpp::start(const Variant &core7, const Array &mref, const Variant &w7, const PackedInt64Array &hle) {
	if (core7.get_type() != Variant::OBJECT || mref.size() < 1 || w7.get_type() != Variant::PACKED_BYTE_ARRAY) return false;
	if (DSSoundNative::instance == nullptr) return false;   // `sndnative=0`: the GDScript mixer: keep the GDScript build
	Variant &mv = const_cast<Array &>(mref)[0];
	if (mv.get_type() != Variant::PACKED_BYTE_ARRAY) return false;
	if (g7_sn == nullptr) g7_sn = new SN7();
	dsg7::Ctx7 &c = g7;
	PackedByteArray *m = VariantInternal::get_byte_array(&mv);
	c.M = m->ptrw();
	c.msize = m->size();
	if (g7_hold_w7 == nullptr) g7_hold_w7 = new Variant();
	*g7_hold_w7 = w7;
	PackedByteArray *w = VariantInternal::get_byte_array(g7_hold_w7);
	c.W7 = w->ptrw();
	c.w7size = w->size();
	if (c.core == nullptr) c.core = new Variant();
	*c.core = core7;
	if (c.mref == nullptr) c.mref = new Array();
	*c.mref = mref;
	c.sound = DSSoundNative::instance;
	c.hook.assign(dsg7::NFUNC, 0);
	g7_hle.clear();
	for (int64_t i = 0; i < hle.size(); i++) g7_hle.insert(hle[i] & 0xFFFFFFFELL);
	g7_index.clear();
	for (int i = 0; i < dsg7::NFUNC; i++) g7_index[dsg7::FUNC_ADDR[i]] = i;
	for (size_t i = 0; i < sizeof(dsg7::ALIAS_FROM) / sizeof(dsg7::ALIAS_FROM[0]); i++) g7_index[dsg7::ALIAS_FROM[i]] = dsg7::ALIAS_TO[i];
	g7_cycles = 0;
	g7_alarms.clear();
	g7_next_due = 0;
	g7_in_driver = false;
	g7_pending = false;
	g7_idle_sp = 0;
	g7_on = true;
	return true;
}

int64_t DSGame7Cpp::body(int64_t idx, int64_t sp, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5,
		int64_t a6, int64_t a7, int64_t a8, int64_t a9, int64_t a10, int64_t a11) {
	ERR_FAIL_INDEX_V(idx, dsg7::NFUNC, 0);
	g7.sp = sp;
	return dsg7::FUNC_BODY[idx](g7, a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11);
}

int64_t DSGame7Cpp::icall(int64_t addr, int64_t sp, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5,
		int64_t a6, int64_t a7) {
	g7.sp = sp;
	return dsg7::rt7::icall(g7, addr, a0, a1, a2, a3, a4, a5, a6, a7);
}

PackedInt64Array DSGame7Cpp::func_addrs() const {
	PackedInt64Array a;
	a.resize(dsg7::NFUNC);
	for (int i = 0; i < dsg7::NFUNC; i++) a[i] = dsg7::FUNC_ADDR[i];
	return a;
}
