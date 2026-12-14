// DSGameCpp: the translated game's C++ build (part 46, audit phase 1). Generated bodies: native/src/gen
// (decomp/tools/gd2cpp.py from scripts/gen/ds_game.gd). GDScript side: scripts/gen/ds_game_native.gd (stubs) +
// scripts/core/ds_game_fast.gd (start, _icall) + DSCoreBase._ncb_* (callbacks).
#pragma once

#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/packed_int64_array.hpp>

#include "ds_game_rt.h"

#include <unordered_map>
#include <unordered_set>

namespace godot {

class DSGameCpp : public RefCounted {
	GDCLASS(DSGameCpp, RefCounted)

protected:
	static void _bind_methods();

public:
	bool start(const Variant &core, const Array &mref, const PackedInt64Array &hooks, const PackedInt64Array &hle, bool fast_on);
	void set_watch(bool on);
	void share(const Variant &io, const Variant &cpu, const Array &gx, bool io_hooked);
	int64_t body(int64_t idx, int64_t sp, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6,
			int64_t a7, int64_t a8, int64_t a9, int64_t a10, int64_t a11);
	int64_t icall(int64_t addr, int64_t sp, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5,
			int64_t a6, int64_t a7);
	int64_t func_count() const;
	PackedInt64Array func_addrs() const;
	int64_t gd_calls() const;
	String stats(bool on);
};

} // namespace godot
