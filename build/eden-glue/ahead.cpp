// SPDX-License-Identifier: GPL-3.0-or-later
// The pages of memory that Eden's buffers are looked at for, summed ahead on other cores. No write of a game's is heard of on this console, so
// each page a frame uses is summed, by the thread that goes through the game's commands: 6 to 8 ms of each frame of Tears of the Kingdom's, most of
// it of pages that stay as they are and are used frame after frame. Those of the frame before are summed by threads of their own as the next
// frame's commands are begun (what the game has written for it is there by then); what isn't ready when it is asked for is summed as it was.
// A page the game gives back isn't touched: the system calls that take memory away come here first (runtime/svc.c).
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include "common/common_types.h"

#ifndef AHEAD_TEST
extern "C" void nx2_port_log(const char* text);
extern "C" unsigned svcSetThreadCoreMask(unsigned handle, int core, unsigned mask);
extern "C" unsigned svcSetThreadPriority(unsigned handle, unsigned priority);
extern "C" unsigned svcGetInfo(unsigned long long* out, unsigned id0, unsigned handle, unsigned long long id1);
extern "C" void svcSleepThread(long long ns);
#endif
unsigned long long nx2_eden_sum(const void* data, unsigned long long size);

namespace {
constexpr u32 MOST = 1u << 16, THREADS = 2, PIECE = 16;
struct Ahead {
    u64 page, sum;
    std::atomic<const u8*> at;
    std::atomic<u32> ready;  // (the frame it was summed for)
};
Ahead lists[2][MOST];
std::atomic<u32> counts[2], next_piece, active, cancel, kicked;
std::atomic<int> current{0};  // (the list being summed; the other is filled)
std::atomic<u32> frame_of{0};
std::mutex wake_lock;
std::atomic<u32> held;
void pause_a_little() {
#ifndef AHEAD_TEST
    svcSleepThread(10000);
#else
    std::this_thread::yield();
#endif
}
struct Held {  // (a game's thread comes here too, where nothing of the C++ library's that looks for its own of a thread may be used)
    Held() {
        while (held.exchange(1, std::memory_order_acquire)) pause_a_little();
    }
    ~Held() { held.store(0, std::memory_order_release); }
};
std::condition_variable wake;
int started;
u64 used, missed;

void ahead_loop(u32 which) {
#ifndef AHEAD_TEST
    svcSetThreadCoreMask(0xFFFF8000, 3 + (int)which, 1u << (3 + which));
    svcSetThreadPriority(0xFFFF8000, 0x2C);
#else
    (void)which;
#endif
    u32 seen = 0;
    for (;;) {
        {
            std::unique_lock<std::mutex> l(wake_lock);
            wake.wait(l, [&] { return kicked.load() != seen; });
            seen = kicked.load();
        }
        for (;;) {
            active.fetch_add(1);
            if (cancel.load()) {
                active.fetch_sub(1);
#ifndef AHEAD_TEST
                svcSleepThread(50000);
#else
                std::this_thread::yield();
#endif
                continue;  // (memory is being taken away: gone on with when that is done)
            }
            const u32 frame = frame_of.load();
            Ahead* const list = lists[current.load()];
            const u32 n = counts[current.load()].load(), from = next_piece.fetch_add(PIECE);
            if (from >= n) {
                active.fetch_sub(1);
                break;
            }
            for (u32 k = from; k < from + PIECE && k < n; k++) {
                const u8* p = list[k].at.load();
                if (!p || list[k].ready.load(std::memory_order_relaxed) == frame) continue;
                list[k].sum = nx2_eden_sum(p, 4096);
                list[k].ready.store(frame, std::memory_order_release);
            }
            active.fetch_sub(1);
        }
    }
}
}  // namespace

// (a list of commands is begun, by the thread that goes through them: the first of a frame has the frame before's pages summed)
void nx2_ahead_begin(u32 frame) {
    if (frame == frame_of.load()) return;
    Held l;
    cancel = 1;
    while (active.load()) pause_a_little();
    const int was = current.load();
    frame_of = frame;
    current = !was;
    counts[was] = 0;  // (filled for the frame after)
    next_piece = 0;
    cancel = 0;
    if (!started++) {
        for (u32 k = 0; k < THREADS; k++) new std::thread(ahead_loop, k);
#ifndef AHEAD_TEST
        nx2_port_log("[ahead] the pages of buffers that stay as they are are summed ahead, on two more cores");
#endif
    }
    {
        std::lock_guard<std::mutex> w(wake_lock);
        kicked++;
    }
    wake.notify_all();
}
// (a page that will likely be used again in the next frame: where it is kept there, +1)
u32 nx2_ahead_note(u64 page, const u8* p) {
    const int fill = !current.load();
    const u32 k = counts[fill].load(std::memory_order_relaxed);
    if (k >= MOST) return 0;
    lists[fill][k].page = page;
    lists[fill][k].ready.store(0, std::memory_order_relaxed);
    lists[fill][k].at.store(p);
    counts[fill].store(k + 1, std::memory_order_release);
    return k + 1;
}
// (its sum, if it is there by now)
int nx2_ahead_sum(u32 slot, u64 page, u64* sum) {
    if (!slot || slot > counts[current.load()].load(std::memory_order_relaxed)) return 0;
    const Ahead& a = lists[current.load()][slot - 1];
    if (a.page != page || a.ready.load(std::memory_order_acquire) != frame_of.load(std::memory_order_relaxed)) {
        missed++;
        return 0;
    }
    *sum = a.sum;
    used++;
    return 1;
}
// (the game takes memory away: none of it is touched after this)
extern "C" void nx2_ahead_unmap(u64 at, u64 size) {
    if (!started || !size) return;
    Held l;
    cancel = 1;
    while (active.load()) pause_a_little();
    for (auto& list : lists)
        for (u32 k = 0, n = counts[&list - lists].load(); k < n; k++) {
            const u64 p = (u64)list[k].at.load(std::memory_order_relaxed);
            if (p + 4096 > at && p < at + size) list[k].at.store(nullptr);
        }
    cancel = 0;
}
void nx2_ahead_said(u64* a, u64* b) { *a = used, *b = missed, used = missed = 0; }
