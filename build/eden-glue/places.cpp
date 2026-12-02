// SPDX-License-Identifier: GPL-3.0-or-later
// Where Eden's threads run. The console's library starts each C++ thread at priority 3B, the lowest there is, on any core, and Eden's asking for
// more reaches nothing (pthread_setschedparam does nothing here): the thread that goes through the game's commands was put aside for every thread
// of the game's. It has a core of its own here (the game's are 0 to 2), and those it waits for come before the port's helpers on the others.
#include <cstdio>
#include <cstring>
extern "C" {
void nx2_port_log(const char* text);
unsigned svcSetThreadCoreMask(unsigned handle, int core, unsigned mask);
unsigned svcGetThreadCoreMask(int* core, unsigned long long* mask, unsigned handle);
unsigned svcSetThreadPriority(unsigned handle, unsigned priority);
unsigned svcGetThreadPriority(int* priority, unsigned handle);
unsigned svcGetInfo(unsigned long long* out, unsigned id0, unsigned handle, unsigned long long id1);
unsigned svcGetCurrentProcessorNumber();
unsigned threadGetCurHandle();
extern volatile unsigned nx2_profile_handle __attribute__((weak));
void nx2_profile_start() __attribute__((weak));
unsigned nx2_eden_load_us(unsigned* cpu, unsigned* gpu);
}
// (the builders of pipelines: three on the cores the game hasn't, below what draws there; the others only where nothing else is to be done)
#include <atomic>
static std::atomic<unsigned> builders;
static unsigned gpu_thread, worker_thread, on_core[8];

void nx2_thread_place(const char* name) {
    struct Place { const char* name; int core; unsigned mask, priority; };
    static const Place places[] = {{"GPU", 5, 0x20, 0x2A}, {"VulkanWorker", 4, 0x38, 0x2A}, {"VulkanPresent", 3, 0x38, 0x2A}, {"GPUFencingThread", 3, 0x38, 0x2A}};
    if (!std::strcmp(name, "VkPipelineBuilder")) {
        const unsigned k = builders.fetch_add(1);
        if (k < 3) {
            svcSetThreadCoreMask(0xFFFF8000, 3 + (int)k, 0x38);
            svcSetThreadPriority(0xFFFF8000, 0x2D);
        }
        char line[80];
        std::snprintf(line, sizeof line, "[places] a builder of pipelines, number %u", k + 1);
        nx2_port_log(line);
    }
    for (const Place& p : places) {
        if (std::strcmp(name, p.name)) continue;
        int priority = -1, core = -1;
        unsigned long long mask = 0;
        svcGetThreadPriority(&priority, 0xFFFF8000);
        unsigned rc1 = svcSetThreadCoreMask(0xFFFF8000, p.core, p.mask);
        unsigned rc2 = svcSetThreadPriority(0xFFFF8000, p.priority);
        int now = -1;
        svcGetThreadPriority(&now, 0xFFFF8000);
        svcGetThreadCoreMask(&core, &mask, 0xFFFF8000);
        char line[200];
        std::snprintf(line, sizeof line, "[places] Eden's thread %s: priority %x, now %x (%x); core %d of %llx (%x)", name, priority, now, rc2, core, mask, rc1);
        nx2_port_log(line);
        if (&p == &places[0]) gpu_thread = threadGetCurHandle();
        if (&p == &places[1]) worker_thread = threadGetCurHandle();
    }
}
// (a list of commands is begun, by the thread that goes through them: where it is looked at, which core it has; and past the start of
// the game it is looked at by the profiler, runtime/loader.c, whose figures build/readprofile.py reads)
void nx2_places_list() {
    static unsigned lists;
    on_core[svcGetCurrentProcessorNumber() & 7]++;
    ++lists;
    static int looked;
    unsigned cpu = 0, gpu = 0;
    // (where it is slow, not where the game starts)
    if (!looked && !(lists & 63) && lists > 2400 && (nx2_eden_load_us(&cpu, &gpu), cpu > 45000) && ++looked && gpu_thread && &nx2_profile_handle && nx2_profile_start) {
        nx2_profile_handle = gpu_thread;
        nx2_profile_start();
        nx2_port_log("[places] the profiler looks at the thread that goes through the game's commands");
    }
}
// (how long the two truly ran, by the kernel's own count, against the time that went by)
void nx2_places_say() {
    static unsigned long long last[2], at;
    unsigned long long ran[2] = {}, now, rate;
    const unsigned threads[2] = {gpu_thread, worker_thread};
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
    __asm__("mrs %0, cntfrq_el0" : "=r"(rate));
    unsigned rc = 0;
    for (int k = 0; k < 2; k++) if (threads[k]) rc |= svcGetInfo(&ran[k], 25, threads[k], ~0ull);
    char line[240];
    std::snprintf(line, sizeof line, "[places] in %llu ms Eden's command thread ran %llu ms and its Vulkan worker %llu ms (%x); lists begun on cores 0 to 5: %u %u %u %u %u %u",
                  (now - at) * 1000 / rate, (ran[0] - last[0]) * 1000 / rate, (ran[1] - last[1]) * 1000 / rate, rc, on_core[0], on_core[1], on_core[2], on_core[3], on_core[4], on_core[5]);
    if (at) nx2_port_log(line);
    at = now, last[0] = ran[0], last[1] = ran[1];
    std::memset(on_core, 0, sizeof on_core);
}
