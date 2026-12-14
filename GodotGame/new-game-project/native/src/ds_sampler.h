// DSSampler (part 46, debug tool): a sampling profiler for the game threads (Windows). A sampler thread suspends each
// registered thread about once per millisecond, walks its stack with the x64 unwind tables (any module: Godot, the
// GDScript VM, this library, Windows) and writes one line per sample to a file; tools/test/sampler_report.py
// attributes the samples to functions of this library (llvm-symbolizer, a build with -g: native/build.sh PROF=1).
// GameDS flag `sample=FILE` (+ `sample_from=F`, `sample_to=F`); not part of the game.
#pragma once

#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/string.hpp>

namespace godot {

class DSSampler : public RefCounted {
	GDCLASS(DSSampler, RefCounted)

protected:
	static void _bind_methods();

public:
	bool start(const String &path, int64_t interval_us);
	int64_t stop();                 // samples written
	void note_thread();             // register the calling thread (the main thread; game threads register themselves)
	static void note();             // (from native entry points: cheap when not sampling)
};

} // namespace godot
