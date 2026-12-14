// DSGame7Cpp: the translated ARM7 sound driver's C++ build (part 46, audit phase 1.6). Generated bodies:
// native/src/gen7 (decomp/tools/gd2cpp.py --arm7 from scripts/gen/ds_game7.gd). GDScript side:
// scripts/gen/ds_game7_native.gd (stubs, _icall) + DSCore7Base._ncb7_* (callbacks).
#pragma once

#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/packed_int64_array.hpp>

namespace godot {

class DSGame7Cpp : public RefCounted {
	GDCLASS(DSGame7Cpp, RefCounted)

protected:
	static void _bind_methods();

public:
	bool start(const Variant &core7, const Array &mref, const Variant &w7, const PackedInt64Array &hle);
	int64_t body(int64_t idx, int64_t sp, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6,
			int64_t a7, int64_t a8, int64_t a9, int64_t a10, int64_t a11);
	int64_t icall(int64_t addr, int64_t sp, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5,
			int64_t a6, int64_t a7);
	PackedInt64Array func_addrs() const;
};

} // namespace godot
