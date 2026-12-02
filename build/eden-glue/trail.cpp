#include <cstdlib>
#include <cstring>
#include <chrono>
// Which work made the GPU give up (tools/edenover.py puts the calls in Eden's renderer). As Eden records its commands, each draw's
// shaders and each dispatch's shader is noted here, in the order the GPU will run them; each piece of work handed to the GPU is
// then waited for, and the notes are dropped when it went well. When one fails, its notes are said: the shaders of every draw
// and dispatch in the work the GPU gave up on, the last one first. Each shader is known by Eden's number for it, and with
// <folder>/eden-data/.local/share/eden/dump/<game>_<number>_<stage>.ash beside it (Eden's dump of the shader's own code), the
// one at fault can be looked at.
#include <cstdio>
#include <mutex>
#include <atomic>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/common_types.h"

#include <malloc.h>
extern "C" void nx2_port_log(const char* text);
unsigned long long nx2_eden_sum(const void* data, unsigned long long size);

namespace {
struct Note {
    char kind;  // 'd' a draw, 'i' a draw with indices, 'c' a dispatch
    u64 hashes[6];
    std::string detail;  // (<folder>/trail-each: what the draw had bound, as Eden set it up)
    std::vector<u32> regs;  // (and every register of the game's GPU as the draw was made)
};
std::mutex lock;
std::vector<Note> notes;
u64 pieces_done, draws_done;
std::unordered_set<u64> known;  // (every shader of work that went well)
std::unordered_map<u64, std::vector<u32>> last_good_regs;
std::unordered_map<u64, std::string> last_good;  // (the detail of the last draw that went well, by its shaders)
std::string pending;  // (the detail of the draw being set up; one thread sets draws up)
std::mutex pending_lock;
int each_on;
}  // namespace

int nx2_eden_trail_waits();
int nx2_eden_trail_notes();
void nx2_eden_trail(char kind, const u64* hashes, int count) {
    if (!nx2_eden_trail_notes()) return;  // (no notes of draws unless the trail is asked for: build/fix_speed3.py)
    Note note{kind, {}, {}};
    for (int k = 0; k < count && k < 6; k++) note.hashes[k] = hashes[k];
    std::scoped_lock guard{lock};
    if (notes.size() < 100000) notes.push_back(note);
}

static u64 last_tick;
static bool said_once;

static void say(u64 tick);

void nx2_eden_trail_done(u64 tick, bool failed) {
    std::scoped_lock guard{lock};
    if (!failed) {
        pieces_done++, draws_done += notes.size();
        for (const Note& n : notes) {
            for (const u64 h : n.hashes)
                if (h) known.insert(h);
            if (!n.detail.empty()) last_good[n.hashes[1] ^ (n.hashes[5] << 1)] = n.detail;
            if (!n.regs.empty()) last_good_regs[n.hashes[1] ^ (n.hashes[5] << 1)] = n.regs;
        }
        notes.clear();
        last_tick = tick;
        return;
    }
    say(tick);
}

// (The GPU's driver can end the program itself when work fails, before Eden is told: then nothing above runs. The port's
// abort and break say the trail first (runtime/hostend.c): what is noted then is the work after the last that went well.)
extern "C" void nx2_eden_trail_said(void) {
    if (!lock.try_lock()) {
        nx2_port_log("[trail] the program ends while the trail is being written to; not said");
        return;
    }
    say(last_tick + 1);
    lock.unlock();
}

// (the detail of a draw, as Eden sets it up; said in pieces, a log's line being short)
void nx2_eden_trail_detail(const char* text) {
    if (!each_on) return;
    std::scoped_lock guard{pending_lock};
    if (pending.size() < 12000) pending += text;
}
std::string nx2_eden_trail_take() {
    std::string taken;
    std::scoped_lock guard{pending_lock};
    taken.swap(pending);
    return taken;
}
std::string nx2_eden_trail_peek() {
    std::scoped_lock guard{pending_lock};
    return pending;
}
void nx2_eden_trail_regs(const std::vector<u32>& regs) {
    std::scoped_lock guard{lock};
    if (!notes.empty()) notes.back().regs = regs;
}
void nx2_eden_trail_text(const std::string& text) {
    std::scoped_lock guard{lock};
    if (!notes.empty()) notes.back().detail = text;
}
static void say_long(const char* what, const std::string& text) {
    char line[400];
    for (size_t at = 0; at < text.size(); at += 200) {
        std::snprintf(line, sizeof line, "[trail] %s: %s", what, text.substr(at, 200).c_str());
        nx2_port_log(line);
    }
}

static void say(u64 tick) {
    if (said_once) return;
    said_once = true;
    char line[400];
    std::snprintf(line, sizeof line, "[trail] the GPU gave up on work %llu, of %zu draws and dispatches (%llu pieces of work and %llu draws went well before it); the last first:",
                  static_cast<unsigned long long>(tick), notes.size(), static_cast<unsigned long long>(pieces_done), static_cast<unsigned long long>(draws_done));
    nx2_port_log(line);
    for (const Note& n : notes) {
        if (n.detail.empty()) continue;
        say_long(n.kind == 'u' ? "the sending" : "the draw", n.detail);
        if (n.kind == 'u') continue;
        const auto good = last_good.find(n.hashes[1] ^ (n.hashes[5] << 1));
        if (good != last_good.end()) say_long("the last draw of these shaders that went well", good->second);
        else nx2_port_log("[trail] no draw of these shaders went well before");
        // (the registers of the game's GPU that the draw and that last good draw differ in: Eden's maxwell_3d.h names each)
        const auto regs = last_good_regs.find(n.hashes[1] ^ (n.hashes[5] << 1));
        if (!n.regs.empty() && regs != last_good_regs.end() && regs->second.size() == n.regs.size()) {
            size_t differ = 0;
            for (size_t k = 0; k < n.regs.size(); k++) {
                if (n.regs[k] == regs->second[k]) continue;
                if (differ++ < 400) {
                    std::snprintf(line, sizeof line, "[trail] reg %03zx: %08x in the draw, %08x in the last good", k, n.regs[k], regs->second[k]);
                    nx2_port_log(line);
                }
            }
            std::snprintf(line, sizeof line, "[trail] %zu registers differ", differ);
            nx2_port_log(line);
        }
    }
    // (and which shaders are in it, each once: the ones to look at)
    std::vector<u64> seen;
    for (const Note& n : notes)
        for (int k = 0; k < (n.kind == 'c' ? 1 : 6); k++) {
            const u64 h = n.hashes[k];
            if (!h) continue;
            bool there = false;
            for (const u64 s : seen) there |= s == h;
            if (!there) seen.push_back(h);
        }
    std::snprintf(line, sizeof line, "[trail] %zu different shaders in that work", seen.size());
    nx2_port_log(line);
    // (the ones no work that went well ever held: where a fault that is a shader's own would be)
    size_t fresh = 0;
    for (const u64 h : seen)
        if (!known.count(h)) {
            std::snprintf(line, sizeof line, "[trail] never in work that went well: %016llx", static_cast<unsigned long long>(h));
            nx2_port_log(line);
            fresh++;
        }
    std::snprintf(line, sizeof line, "[trail] %zu of them never in work that went well", fresh);
    nx2_port_log(line);
    // (the shaders of each, by stage: vertex A, vertex B, two of tessellation, geometry, fragment; a dispatch's one)
    size_t said = 0;
    for (auto it = notes.rbegin(); it != notes.rend() && said < 300; ++it, ++said) {
        const Note& n = *it;
        if (n.kind == 'u')
            std::snprintf(line, sizeof line, "[trail]   %zu: a texture's contents sent (the last 'upload' in the detail)", notes.size() - said);
        else if (n.kind == 'c')
            std::snprintf(line, sizeof line, "[trail]   %zu: dispatch, compute %016llx", notes.size() - said, static_cast<unsigned long long>(n.hashes[0]));
        else
            std::snprintf(line, sizeof line, "[trail]   %zu: draw%s, vertex %016llx %016llx, tess %016llx %016llx, geometry %016llx, fragment %016llx", notes.size() - said,
                          n.kind == 'i' ? " (indexed)" : "", static_cast<unsigned long long>(n.hashes[0]), static_cast<unsigned long long>(n.hashes[1]),
                          static_cast<unsigned long long>(n.hashes[2]), static_cast<unsigned long long>(n.hashes[3]), static_cast<unsigned long long>(n.hashes[4]),
                          static_cast<unsigned long long>(n.hashes[5]));
        nx2_port_log(line);
    }
}

// (<folder>/trail-each, looked for by the port as it starts, runtime/eden.c: every draw is handed to the GPU by itself and
// waited for, so the work that fails is one draw. Very slow; for finding a fault.)
extern "C" void nx2_eden_trail_set_each(int on) { each_on = on; }
int nx2_eden_trail_each() { return each_on; }

// ---------------------------------------------------------------- <folder>/trial
// A run of experiments on the one draw the GPU gives up on, to find which of its textures it is, or that it is none. A game's
// first screen with text had one draw fail, every run: its shaders had drawn well before, every register of the game's GPU was
// as in their last good draw, and what it had that the good draw hadn't was three textures (BC4 128x256, BC7 128x256, BC5
// 32x32) and its own vertices, indices and constants. Textures of those kinds, made by a test program, the driver took
// (build/gpu-probe; 2026-11-27).
//
// Each draw that has one of the three is a step, said in the log before it is handed to the GPU, by itself:
//   step 0: the draw is left out
//   step 1: both 128x256 are Eden's picture of nothing       (fails: it isn't the textures)
//   step 2: BC4 128x256 is nothing, BC7 128x256 itself        (fails: it is the BC7)
//   step 3: BC7 128x256 is nothing, BC4 128x256 itself        (fails: it is the BC4)
//   step 4 on: the draw as the game made it                   (passes: it was the first use, not the textures)
// (The BC5 32x32 was among them at first: it is in many draws before that screen, which took every step and all went well,
// 64 of them; log, 2026-11-27. The two 128x256 are in the failing draw alone.)
// The last step said is the one the GPU gave up on.
namespace {
int trial_on_, trial_drawn, trial_draws;
unsigned trial_mesh;
unsigned long long trial_fragment;
std::string trial_bound;
std::atomic<unsigned> things_made;
const int trial_most = 1500;  // (draws said in full)
void trial_say(const char* head, const std::string& all) {
    for (size_t at = 0; at < all.size(); at += 200) nx2_port_log((head + all.substr(at, 200)).c_str());
}
}  // namespace
extern "C" void nx2_eden_trial_set(int on) { trial_on_ = on; }
int nx2_eden_trial_on() { return trial_on_; }
// (1: each piece of work handed to the GPU is waited for and its draws noted, so a fault can be said to be that work's)
static int wait_on;  // (<folder>/gpuwait: the waits alone; build/add_switches.py)
extern "C" void nx2_eden_gpuwait_set(int on) { wait_on = on; }
int nx2_eden_trail_waits() { return each_on || trial_on_ || wait_on; }
int nx2_eden_trail_notes() { return each_on || trial_on_; }
// Since 2026-11-27 the trial changes nothing. What it found: the draws that fail are the character's (vertex shader
// a9d88fc7135b9ef5, with several fragment shaders, on meshes of several sizes); with every texture blanked they go well; with
// either half of their textures real they fail; the textures in doubt were not past any number the driver's table of views
// has room for (487 views made; a test program drew with the 9000th). So each draw of that vertex shader is waited for by
// itself, the views and samplers it has bound said before it, and every view and sampler is said as the driver makes it, as
// asked for: what the failing draw samples is known to the last field, to be made again in build/gpu-probe.
// (a view or a sampler is made by the driver for Eden)
void nx2_eden_made(const char* text) {
    if (!trial_on_ || ++things_made > 6000) return;
    trial_say("[made] ", text);
}
// (the draw about to be set up: how many indices, or 0 for a draw that isn't watched; its fragment shader)
void nx2_eden_trial_mesh(unsigned indices, unsigned long long fragment) {
    trial_mesh = indices;
    trial_fragment = fragment;
    trial_bound.clear();
}
// (a texture of the draw being set up, as it is bound)
void nx2_eden_trial_bound(void* view, void* sampler, unsigned sk, unsigned vk, unsigned format, unsigned w, unsigned h, int levels, int layers) {
    if (!trial_mesh || trial_draws > trial_most) return;
    char text[160];
    std::snprintf(text, sizeof text, " [view %p sampler %p, sampled as %u, a view of kind %u, format %u, %ux%u, %d levels, %d layers]", view, sampler, sk, vk, format, w, h, levels, layers);
    trial_bound += text;
}
// (asked by the draw as it is handed over; what is handed over is said, for a draw watched. Always 0: the whole mesh is drawn)
int nx2_eden_trial_draw(unsigned vertices, unsigned instances, unsigned first, int base_vertex, unsigned base_instance) {
    if (trial_drawn && trial_draws <= trial_most) {
        char line[200];
        std::snprintf(line, sizeof line, "[trial]   handed over: %u indices, %u instances, first index %u, base vertex %d, base instance %u", vertices, instances, first, base_vertex,
                      base_instance);
        nx2_port_log(line);
    }
    trial_drawn = 0;
    return 0;
}
// (the draw is set up. 0: it isn't watched. 2: it is, and is drawn)
int nx2_eden_trial_end_draw(int watched) {
    trial_drawn = 0;
    if (!watched || !trial_mesh) return 0;
    trial_drawn = 1;
    if (++trial_draws > trial_most) return 2;
    char line[200];
    std::snprintf(line, sizeof line, "[trial] a draw of %u indices, fragment shader %016llx; it samples:", trial_mesh, trial_fragment);
    nx2_port_log(line);
    trial_say("[trial]  ", trial_bound);
    trial_bound.clear();
    return 2;
}
void nx2_eden_trial_note(const char* text) {
    if (trial_draws > trial_most) return;
    trial_say("[trial]   ", text);
}

// (what a watched draw has come through, each said once it has: nothing is said of a part the GPU gave up on, the program ending
// there. 0: all before the draw. 1: what the draw sets up (its buffers and textures sent). 3: the draw itself.)
void nx2_eden_trial_said(int what) {
    static int draws;
    static const char* const part[] = {"all before it went well", "what it sets up went well", "not of the trial", "THE DRAW WENT WELL"};
    if (what == 0) draws++;
    if (what == 1) trial_bound.clear();  // (set up once more for the draw itself: what it has bound is said of that time)
    if (draws > trial_most && (draws & (draws - 1))) return;
    char line[200];
    std::snprintf(line, sizeof line, "[trial]   watched draw %d: %s", draws, part[what & 3]);
    nx2_port_log(line);
}

// (a pipeline is about to be built for a draw or a dispatch. 1: with the GPU idle and on this thread, as <folder>/trial has it.
// The same draw went well in one frame and failed in the next, 2026-11-27: what fails isn't what is drawn but what goes on
// beside it, and beside a game's first 3D scene its shaders are being built.)
int nx2_eden_alone(int graphics) {
    if (!trial_on_) return 0;
    static int built;
    if (++built <= 400 || !(built & (built - 1))) {
        char line[120];
        std::snprintf(line, sizeof line, "[alone] pipeline %d (%s) is built with the GPU idle, on the thread that draws", built, graphics ? "draws" : "compute");
        nx2_port_log(line);
    }
    return 1;
}

// ---------------------------------------------------------------- what a game wrote, looked for
// No write of a game's is heard of on this console (build/add_fresh.py has the story), so Eden's caches look for themselves.
// What they find is counted, and said every so often: 0 a buffer's range seen for the first time, 1 a buffer found written,
// 2 a shader's code found changed, 3 a texture found written.
// (1: looked for, skipping what stays unchanged. 2: looked for every time, <folder>/nocalm; build/add_switches2.py)
static int fresh_mode = 1;
extern "C" void nx2_eden_nocalm_set(int on) { fresh_mode = on ? 2 : 1; }
int nx2_eden_fresh() { return fresh_mode; }
void nx2_eden_fresh_note(int what, unsigned long long bytes) {
    static std::atomic<unsigned long long> count[4], size[4];
    static std::atomic<unsigned> said;
    count[what & 3]++;
    size[what & 3] += bytes;
    const unsigned long long all = count[1] + count[2] + count[3];
    if (what == 0 || !all || (all & (all - 1))) return;  // (said at 1, 2, 4, 8... finds)
    if (++said > 64) return;
    char line[240];
    std::snprintf(line, sizeof line, "[fresh] found written by the game so far: %llu pages of buffers (%llu KB), %llu shaders, %llu textures (%llu KB); %llu pages of buffers looked at for the first time",
                  count[1].load(), size[1].load() >> 10, count[2].load(), count[3].load(), size[3].load() >> 10, count[0].load());
    nx2_port_log(line);
}

// (a list of commands is about to be gone through: the buffers' pages are each looked at once for it, build/fix_fresh.py)
namespace {
std::atomic<unsigned long long> fresh_epoch{1};
}
namespace {
std::atomic<unsigned long long> list_since{0};  // (when the list being gone through was begun; 0: none is)
}
unsigned long long nx2_eden_clock();
unsigned nx2_eden_frame();
void nx2_ahead_begin(u32 frame);
void nx2_ahead_said(u64* a, u64* b);
void nx2_places_list();
void nx2_gpu_say(unsigned long long ms);
void nx2_places_say();
void nx2_eden_epoch() {
    nx2_places_list();
    fresh_epoch++;
    if (fresh_mode == 1) nx2_ahead_begin(nx2_eden_frame());
    list_since.store(nx2_eden_clock(), std::memory_order_relaxed);
}
// (how long Eden has been inside the list it is going through, in ms; 0 when it is in none: build/add_stall.py)
unsigned long long nx2_eden_list_for() {
    const unsigned long long since = list_since.load(std::memory_order_relaxed);
    return since ? (nx2_eden_clock() - since) / 1000000 + 1 : 0;
}
unsigned long long nx2_eden_epoch_now() { return fresh_epoch.load(std::memory_order_relaxed); }

// (what Eden's caches hold, as they count it at each frame's end: 0 the textures', 1 the buffers'. Said every twenty seconds or
// so, with the most seen; build/add_budget.py)
// (what the looking for a game's writes costs: 0 the buffers' pages, 1 the textures. The time and the bytes summed, said every
// 600 frames with what the caches hold, and begun again; build/add_cost.py)
namespace {
std::atomic<unsigned long long> cost_ns[32], cost_bytes[32], cost_times[32];
}
unsigned long long nx2_eden_clock() {
    // (asked twenty thousand times a frame: the console's counter itself, by the rate it says it has)
    unsigned long long ticks, rate;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(ticks));
    __asm__("mrs %0, cntfrq_el0" : "=r"(rate));
    if (rate == 31250000) return ticks * 32;
    if (rate == 19200000) return ticks * 625 / 12;
    return ticks / rate * 1000000000ull + ticks % rate * 1000000000ull / rate;
}
static std::atomic<unsigned long long> list_ns;
void nx2_eden_cost(int what, unsigned long long since, unsigned long long bytes) {
    what &= 31;
    if (what == 2) {  // (a list is done)
        list_since.store(0, std::memory_order_relaxed);
        list_ns.store(list_ns.load(std::memory_order_relaxed) + (nx2_eden_clock() - since), std::memory_order_relaxed);
    }
    const auto add = [](std::atomic<unsigned long long>& to, unsigned long long n) { to.store(to.load(std::memory_order_relaxed) + n, std::memory_order_relaxed); };
    add(cost_ns[what], nx2_eden_clock() - since);  // (nearly all of it from one thread: one lost now and then is nothing)
    if (bytes) add(cost_bytes[what], bytes);
    add(cost_times[what], 1);
}
// (who waits for the GPU's work: the place in the program each wait is asked from, said with the costs and begun again. The
// program is at 8000000, so a place less that is one tools can name in the port's .elf; build/fix_speed2.py)
namespace {
struct Waiter {
    std::atomic<void*> from;
    std::atomic<unsigned long long> times, ns;
};
Waiter waiters[24];
}  // namespace
namespace Vulkan {
void nx2_eden_waited(void* from, unsigned long long since) {
    const unsigned long long took = nx2_eden_clock() - since;
    for (Waiter& w : waiters) {
        void* there = w.from.load(std::memory_order_relaxed);
        if (!there && w.from.compare_exchange_strong(there, from)) there = from;
        if (there == from) {
            w.times++, w.ns += took;
            return;
        }
    }
}
}  // namespace Vulkan
static void nx2_eden_waits_say() {
    char line[200];
    for (Waiter& w : waiters) {
        void* const from = w.from.load(std::memory_order_relaxed);
        const unsigned long long times = w.times.exchange(0), ns = w.ns.exchange(0);
        if (!from || !times) continue;
        std::snprintf(line, sizeof line, "[cost]   a wait for the GPU asked from %p: %llu times, %llu ms", from, times, ns / 1000000);
        nx2_port_log(line);
    }
}

static void nx2_eden_cost_say() {
    static unsigned long long last;
    const unsigned long long now = nx2_eden_clock();
    char line[260];
    {
        u64 there, not_there;
        nx2_ahead_said(&there, &not_there);
        std::snprintf(line, sizeof line, "[ahead] of the buffers' pages that stay as they are, %llu were summed ahead and %llu not in time", (unsigned long long)there, (unsigned long long)not_there);
        nx2_port_log(line);
    }
    nx2_places_say();
    nx2_gpu_say(last ? (now - last) / 1000000 : 0);
    std::snprintf(line, sizeof line, "[cost] in the last 600 frames (%llu ms): the buffers' pages summed %llu times, %llu MB in %llu ms; textures summed %llu times, %llu MB in %llu ms",
                  last ? (now - last) / 1000000 : 0, cost_times[0].exchange(0), cost_bytes[0].exchange(0) >> 20, cost_ns[0].exchange(0) / 1000000,
                  cost_times[1].exchange(0), cost_bytes[1].exchange(0) >> 20, cost_ns[1].exchange(0) / 1000000);
    last = now;
    nx2_port_log(line);
    std::snprintf(line, sizeof line, "[cost]   Eden going through the game's command lists: %llu lists, %llu ms (the checks above are part of it)", cost_times[2].exchange(0), cost_ns[2].exchange(0) / 1000000);
    nx2_port_log(line);
    nx2_eden_waits_say();
    static const char* const parts[] = {"draws (all of each)", "buffers made ready", "textures sent", "waits for the GPU's work", "pipelines looked for the slow way", "waits for Eden's own worker", "clears"};
    for (int k = 3; k <= 9; k++) {
        std::snprintf(line, sizeof line, "[cost]   %s: %llu times, %llu ms", parts[k - 3], cost_times[k].exchange(0), cost_ns[k].exchange(0) / 1000000);
        nx2_port_log(line);
    }
    std::snprintf(line, sizeof line, "[cost]   the display put together: %llu times, %llu ms; a layer's picture read from memory: %llu times, %llu ms", cost_times[10].exchange(0),
                  cost_ns[10].exchange(0) / 1000000, cost_times[11].exchange(0), cost_ns[11].exchange(0) / 1000000);
    nx2_port_log(line);
    static const char* const more[] = {"macros run (their draws are in them)", "uniform data written in the lists", "uniform buffers bound", "flushes", "the frame's end",
                                       "fences signalled", "sync operations", "sync points", "fences let go", "regions invalidated", "the cache told of a write", "queries", "the puller's fences and semaphores"};
    for (int k = 12; k <= 24; k++) {
        std::snprintf(line, sizeof line, "[cost]   %s: %llu times, %llu ms", more[k - 12], cost_times[k].exchange(0), cost_ns[k].exchange(0) / 1000000);
        nx2_port_log(line);
    }
    static bool measured;
    if (!measured) {  // (how fast memory is read here, once: 32 MB of the port's own, summed twice)
        measured = true;
        const unsigned long long size = 32ull << 20;
        if (unsigned char* const room = static_cast<unsigned char*>(std::malloc(size))) {
            std::memset(room, 0x5a, size);
            const unsigned long long a = nx2_eden_clock();
            const unsigned long long first = nx2_eden_sum(room, size);
            const unsigned long long b = nx2_eden_clock();
            const unsigned long long second = nx2_eden_sum(room, size);
            const unsigned long long c = nx2_eden_clock();
            std::snprintf(line, sizeof line, "[cost]   memory, measured: 32 MB of the port's own summed in %llu us, and again in %llu us (%s)", (b - a) / 1000, (c - b) / 1000,
                          first == second ? "the same sum" : "NOT the same sum");
            nx2_port_log(line);
            std::free(room);
        }
    }
}

// (which frame it is, by the texture cache's count of them: build/fix_wait.py)
namespace {
std::atomic<unsigned> frame_now{1};
}
unsigned nx2_eden_frame() { return frame_now.load(std::memory_order_relaxed); }
// What a picture takes of late, in microseconds: of the thread that goes through the commands, or of the GPU, whichever is more (they work
// beside one another); 0: not known. By the last dozen pictures. (A game's thread comes here: nothing of the C library's.)
unsigned long nx2_gpu_busy_ns();
extern "C" unsigned nx2_eden_load_us(unsigned* cpu, unsigned* gpu) {
    static unsigned long long list_was, gpu_was;
    static unsigned frame_was, cpu_us, gpu_us;
    const unsigned frame = frame_now.load(std::memory_order_relaxed);
    if (frame - frame_was >= 12) {
        const unsigned long long l = list_ns.load(std::memory_order_relaxed), g = nx2_gpu_busy_ns();
        const unsigned n = frame - frame_was;
        if (frame_was && n < 120) cpu_us = (unsigned)((l - list_was) / n / 1000), gpu_us = (unsigned)((g - gpu_was) / n / 1000);
        frame_was = frame, list_was = l, gpu_was = g;
    }
    *cpu = cpu_us, *gpu = gpu_us;
    return cpu_us && gpu_us ? (cpu_us > gpu_us ? cpu_us : gpu_us) : 0;
}
extern "C" {
extern char *fake_heap_start, *fake_heap_end;

unsigned svcGetInfo(unsigned long long* out, unsigned id0, unsigned handle, unsigned long long id1);
}
void nx2_eden_budget(int which, unsigned long long used, int reported) {
    if (!(which & 1)) frame_now++;
    static unsigned long long most[2], now[2];
    static unsigned ticks;
    which &= 1;
    now[which] = used;
    if (used > most[which]) most[which] = used;
    // (said every 600 frames, or every ten seconds when frames are that few)
    static unsigned long long said_at;
    const unsigned long long at = nx2_eden_clock();
    if (!said_at) said_at = at;
    if (which || (++ticks % 600 && at - said_at < 10000000000ull)) return;
    ticks = 0, said_at = at;
    nx2_eden_cost_say();
    char line[220];
    std::snprintf(line, sizeof line, "[budget] Eden holds %llu MB of textures (the most so far %llu) and %llu MB of buffers (the most %llu), %s", now[0] >> 20, most[0] >> 20,
                  now[1] >> 20, most[1] >> 20, reported ? "as the driver reports" : "by its own count");
    nx2_port_log(line);
    {
        const struct mallinfo m = mallinfo();
        const unsigned long long end = (unsigned long long)fake_heap_end, top = (unsigned long long)sbrk(0), start = (unsigned long long)fake_heap_start;
        unsigned long long used = 0, all = 0;
        svcGetInfo(&all, 6, 0xFFFF8001, 0), svcGetInfo(&used, 7, 0xFFFF8001, 0);
        std::snprintf(line, sizeof line, "[budget]   the host's heap: %llu MB, taken to %llu MB, in use %llu MB; the program: %llu of %llu MB", (end - start) >> 20, (top - start) >> 20,
                      (unsigned long long)m.uordblks >> 20, used >> 20, all >> 20);
        nx2_port_log(line);
    }
}

// (a sum of memory for the checks: four lanes of eight bytes, so four multiplications go on at once where one lane had each
// wait for the one before; build/fix_cost.py)
// (a large texture looked at in a few places: 64 bytes of each 4 KB, a different 64 in each; build/fix_speed4.py)
unsigned long long nx2_eden_sum_some(const void* data, unsigned long long size) {
    const unsigned char* const p = static_cast<const unsigned char*>(data);
    unsigned long long sum = 1469598103934665603ULL ^ size, w[8];
    for (unsigned long long page = 0; (page + 1) * 4096 <= size; page++) {
        std::memcpy(w, p + page * 4096 + ((page * 0x9E3779B1ULL >> 7) & 0xFC0), 64);
        for (int k = 0; k < 8; k++) sum = (sum ^ w[k]) * 0x9E3779B97F4A7C15ULL, sum ^= sum >> 29;
    }
    return sum;
}

unsigned long long nx2_eden_sum(const void* data, unsigned long long size) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    const unsigned long long M = 0x9E3779B97F4A7C15ULL;
    unsigned long long a = 1469598103934665603ULL ^ size, b = 0x243F6A8885A308D3ULL, c = 0x13198A2E03707344ULL, d = 0xA4093822299F31D0ULL;
    unsigned long long w[4];
    for (; size >= 32; size -= 32, p += 32) {
        if (!((unsigned long long)p & 32)) __builtin_prefetch(p + 512);
        std::memcpy(w, p, 32);
        a = (a ^ w[0]) * M, b = (b ^ w[1]) * M, c = (c ^ w[2]) * M, d = (d ^ w[3]) * M;
        a ^= a >> 29, b ^= b >> 29, c ^= c >> 29, d ^= d >> 29;
    }
    for (; size; size--, p++) a = (a ^ *p) * 1099511628211ULL;
    a = (a ^ (b * 3)) * M, a = (a ^ (c * 5)) * M, a = (a ^ (d * 7)) * M;
    return a ^ (a >> 31);
}
