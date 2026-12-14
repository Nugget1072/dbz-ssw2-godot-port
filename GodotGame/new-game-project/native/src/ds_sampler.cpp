#include "ds_sampler.h"

#include <godot_cpp/core/class_db.hpp>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace godot;

namespace {

std::atomic<bool> s_on{ false };
std::mutex s_mx;
struct Th {
	DWORD id;
	HANDLE h;
};
std::vector<Th> s_threads;
std::thread *s_thr = nullptr;
std::atomic<bool> s_quit{ false };
FILE *s_out = nullptr;
int64_t s_count = 0;
int64_t s_interval = 1000;
std::vector<std::pair<DWORD64, std::string>> s_mods;   // image base -> file name (written once per module)

thread_local bool t_noted = false;

void reg_current() {
	if (t_noted) return;
	t_noted = true;
	HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, GetCurrentThreadId());
	if (h == nullptr) return;
	std::lock_guard<std::mutex> g(s_mx);
	s_threads.push_back({ GetCurrentThreadId(), h });
}

int mod_index(DWORD64 base) {
	for (size_t i = 0; i < s_mods.size(); i++)
		if (s_mods[i].first == base) return (int)i;
	char name[MAX_PATH] = "?";
	GetModuleFileNameA((HMODULE)base, name, MAX_PATH);
	s_mods.push_back({ base, name });
	fprintf(s_out, "M %d %s\n", (int)s_mods.size() - 1, name);
	return (int)s_mods.size() - 1;
}

void loop() {
	HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
	if (timer == nullptr) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
	DWORD64 frames[96], bases[96];
	while (!s_quit.load()) {
		LARGE_INTEGER due;
		due.QuadPart = -(LONGLONG)(s_interval * 10);
		SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
		WaitForSingleObject(timer, 50);
		std::vector<Th> ths;
		{
			std::lock_guard<std::mutex> g(s_mx);
			ths = s_threads;
		}
		for (const Th &t : ths) {
			if (SuspendThread(t.h) == (DWORD)-1) continue;
			CONTEXT ctx;
			memset(&ctx, 0, sizeof(ctx));
			ctx.ContextFlags = CONTEXT_FULL;
			int n = 0;
			if (GetThreadContext(t.h, &ctx)) {
				while (n < 96 && ctx.Rip != 0) {
					DWORD64 base = 0;
					PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(ctx.Rip, &base, nullptr);
					frames[n] = ctx.Rip;
					bases[n] = base;
					n++;
					if (f == nullptr) {         // leaf function without unwind data: return address on the stack
						if (base == 0 || ctx.Rsp == 0) break;
						ctx.Rip = *(DWORD64 *)ctx.Rsp;
						ctx.Rsp += 8;
					} else {
						PVOID hd;
						DWORD64 est;
						RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, f, &ctx, &hd, &est, nullptr);
					}
				}
			}
			ResumeThread(t.h);
			if (n == 0) continue;
			int mi[96];
			for (int i = 0; i < n; i++) mi[i] = bases[i] != 0 ? mod_index(bases[i]) : -1;   // (M lines first)
			fprintf(s_out, "S %lu", (unsigned long)t.id);
			for (int i = 0; i < n; i++) {
				if (mi[i] < 0) {
					fprintf(s_out, " ?");
					continue;
				}
				fprintf(s_out, " %d:%llx", mi[i], (unsigned long long)(frames[i] - bases[i]));
			}
			fprintf(s_out, "\n");
			s_count++;
		}
	}
	CloseHandle(timer);
}

} // namespace

bool DSSampler::start(const String &path, int64_t interval_us) {
	if (s_on.load()) return false;
	s_out = fopen(path.utf8().get_data(), "w");
	if (s_out == nullptr) return false;
	s_count = 0;
	s_interval = interval_us > 50 ? interval_us : 50;
	s_mods.clear();
	s_quit = false;
	s_on = true;
	s_thr = new std::thread(loop);
	return true;
}

int64_t DSSampler::stop() {
	if (!s_on.load()) return 0;
	s_quit = true;
	s_thr->join();
	delete s_thr;
	s_thr = nullptr;
	s_on = false;
	fclose(s_out);
	s_out = nullptr;
	return s_count;
}

void DSSampler::note_thread() { reg_current(); }

void DSSampler::note() {
	if (s_on.load(std::memory_order_relaxed)) reg_current();
}

#else

using namespace godot;
bool DSSampler::start(const String &, int64_t) { return false; }
int64_t DSSampler::stop() { return 0; }
void DSSampler::note_thread() {}
void DSSampler::note() {}

#endif

void DSSampler::_bind_methods() {
	ClassDB::bind_method(D_METHOD("start", "path", "interval_us"), &DSSampler::start);
	ClassDB::bind_method(D_METHOD("stop"), &DSSampler::stop);
	ClassDB::bind_method(D_METHOD("note_thread"), &DSSampler::note_thread);
}
