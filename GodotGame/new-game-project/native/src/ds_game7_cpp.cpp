#include "ds_game7_cpp.h"

#include "ds_sound_native.h"
#include "gen7/ds_game7_gen.h"

#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/variant_internal.hpp>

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
	const int64_t sp = c.sp;
	const int64_t r = as_int(c.core->call(g7_sn->hle, sp, addr, a0, a1, a2, a3, a4, a5, a6, a7));
	c.sp = sp;
	return r;
}

int64_t icall(Ctx7 &c, int64_t addr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7) {
	addr &= 0xFFFFFFFELL;
	const int64_t sp = c.sp;
	if (g7_hle.count(addr)) {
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
