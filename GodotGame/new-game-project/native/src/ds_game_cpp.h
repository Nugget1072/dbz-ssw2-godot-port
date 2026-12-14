// DSGameCpp: the translated game's C++ build (part 46, audit phase 1). Generated bodies: native/src/gen
// (decomp/tools/gd2cpp.py from scripts/gen/ds_game.gd). GDScript side: scripts/gen/ds_game_native.gd (stubs) +
// scripts/core/ds_game_fast.gd (start, _icall) + DSCoreBase._ncb_* (callbacks).
#pragma once

#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>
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
	static String build_stamp();   // part 48 (N-02): the sources' stamp (build.sh)

public:
	bool start(const Variant &core, const Array &mref, const PackedInt64Array &hooks, const PackedInt64Array &hle, bool fast_on);
	void set_watch(bool on);
	void set_native_paths(bool display_list, bool mem, bool fs);
	PackedInt64Array fs_counts();
	void set_hook(int64_t i, bool on);
	void set_os_native(bool on);
	void share(const Variant &io, const Variant &cpu, const Array &gx, bool io_hooked);
	int64_t body(int64_t idx, int64_t sp, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6,
			int64_t a7, int64_t a8, int64_t a9, int64_t a10, int64_t a11);
	int64_t icall(int64_t addr, int64_t sp, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5,
			int64_t a6, int64_t a7);
	int64_t func_count() const;
	PackedInt64Array func_addrs() const;
	int64_t gd_calls() const;
	String stats(bool on);
	void tmr_load(const PackedInt64Array &state);
	int64_t tmr_read(int64_t sp, int64_t o, int64_t size);
	void tmr_write(int64_t o, int64_t size, int64_t v);
	void tmr_advance(int64_t sp, int64_t cycles);
	bool lines_start(int64_t line, bool hb, int64_t spin_acc);
	void lines_prof(bool on);
	PackedInt64Array lines_prof_take();
	int64_t run_vblank(int64_t sp, int64_t lines, bool resumed);
	int64_t run_halt(int64_t sp, int64_t n, int64_t lines, bool resumed);
	int64_t run_spin(int64_t sp, int64_t cycles, bool resumed);
	PackedByteArray line_regs(int64_t e);
	void hw_share(const Variant &hw, const Array &bank, const Variant &pal, const Variant &oam, const Variant &gen, const Variant &vramcnt);
	void hw_pages(const PackedInt64Array &flat);
	void card_attach(const Variant &rom);
	void card_start_gd(int64_t sp);
	int64_t card_word(int64_t sp, bool in_dma);
	PackedByteArray card_take(int64_t sp, bool in_dma);
};

} // namespace godot
