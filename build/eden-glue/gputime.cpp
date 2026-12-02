// SPDX-License-Identifier: GPL-3.0-or-later
// What the GPU does with its time: the GPU itself notes the time as each piece of work handed to it begins and ends, and each pass that draws.
// The notes are read when they are there, never waited for. From one note to the next is the time of what began at the first; from the end of a
// piece of work to the beginning of the next the GPU had nothing to do (or what it did was only to show the picture, which isn't noted).
// All of it on the one thread that records Eden's commands; what is said is said with the other costs.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vulkan/vulkan.h>

extern "C" {
extern int nx2_sixty;
#ifndef GPUTIME_TEST
void nx2_port_log(const char* text);
#endif
}

namespace {
constexpr uint32_t QUERIES = 8192, TAGS = 192;
PFN_vkCreateQueryPool create;
PFN_vkCmdWriteTimestamp write_time;
PFN_vkGetQueryPoolResults results;
PFN_vkResetQueryPool reset;
VkDevice device;
VkQueryPool pool;
int state;  // (1: it works, -1: it can't)
uint32_t head, tail;  // (the notes asked for, and those read: both only ever grow)
struct Note { uint8_t kind; uint64_t tag; } notes[QUERIES];
uint64_t last_time;
bool skipping;
uint8_t last_kind = 255;
uint64_t last_tag;
struct Row { std::atomic<uint64_t> tag, time, times; } rows[TAGS];
std::atomic<uint64_t> busy, idle, outside, lost, pieces, after_pass, after_compute, all_busy;

void add(std::atomic<uint64_t>& a, uint64_t n) { a.fetch_add(n, std::memory_order_relaxed); }

void take(const Note& n, uint64_t at) {
    if (last_kind != 255) {
        const uint64_t went = at > last_time ? at - last_time : 0;
        if (last_kind == 1) add(idle, went);
        else {
            add(busy, went), add(all_busy, went);
            if (last_kind == 3) add(after_pass, went);
            if (last_kind == 5) add(after_compute, went);
            if (last_kind == 2 || last_kind == 4) {
                uint32_t k = (uint32_t)(last_tag * 0x9E3779B97F4A7C15ull >> 58) % TAGS, tries = 0;
                for (; tries < TAGS; tries++, k = (k + 1) % TAGS) {
                    uint64_t there = rows[k].tag.load(std::memory_order_relaxed);
                    if (!there) rows[k].tag.store(last_tag), there = last_tag;
                    if (there == last_tag) {
                        add(rows[k].time, went), add(rows[k].times, 1);
                        break;
                    }
                }
            } else add(outside, went);
        }
    }
    last_time = std::max(at, last_time), last_kind = n.kind, last_tag = n.kind == 4 ? n.tag | 1ull << 63 : n.tag;
    if (n.kind == 0) add(pieces, 1);
}
void read_some() {
    uint64_t got[128][2];
    while (tail != head) {
        const uint32_t from = tail % QUERIES, n = std::min({head - tail, 128u, QUERIES - from});
        const VkResult rc = results(device, pool, from, n, sizeof got, got, sizeof got[0], VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (rc != VK_SUCCESS && rc != VK_NOT_READY) return;
        uint32_t k = 0;
        for (; k < n && got[k][1]; k++) take(notes[from + k], got[k][0]);
        if (k) reset(device, pool, from, k);
        tail += k;
        if (k < n) return;
    }
}
}  // namespace

// (a pass is ended, by what is at this place in the program; 1: by another pass. By the one thread that goes through the commands)
struct Ender { std::atomic<uint64_t> by, times; };
static Ender enders[64];
static uint32_t ended_last[64], ended_n;  // (the last ones, in turn)
void nx2_pass_ended(void* by) {
    const uint64_t at = (uint64_t)by;
    ended_last[ended_n++ & 63] = (uint32_t)at;
    for (uint32_t k = (uint32_t)(at * 0x9E3779B97F4A7C15ull >> 58), n = 0; n < 64; n++, k = (k + 1) & 63) {
        const uint64_t there = enders[k].by.load(std::memory_order_relaxed);
        if (!there) enders[k].by.store(at, std::memory_order_relaxed);
        if (!there || there == at) {
            enders[k].times.store(enders[k].times.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            return;
        }
    }
}
// (kind 0: a piece of work begins, 1: ends, 2: a pass that draws begins (its tag: what it draws to), 3: ends)
void nx2_gpu_note(VkDevice on, void* (*find)(VkDevice, const char*), VkCommandBuffer commands, int kind, unsigned long long tag) {
    if (!nx2_sixty || state < 0) return;
    if (!state) {
        state = -1;
        device = on;
        create = (PFN_vkCreateQueryPool)find(on, "vkCreateQueryPool");
        write_time = (PFN_vkCmdWriteTimestamp)find(on, "vkCmdWriteTimestamp");
        results = (PFN_vkGetQueryPoolResults)find(on, "vkGetQueryPoolResults");
        reset = (PFN_vkResetQueryPool)find(on, "vkResetQueryPool");
        VkQueryPoolCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, info.queryType = VK_QUERY_TYPE_TIMESTAMP, info.queryCount = QUERIES;
        if (!create || !write_time || !results || !reset || create(on, &info, nullptr, &pool) != VK_SUCCESS) {
            nx2_port_log("[gpu] the GPU's own times can't be noted");
            return;
        }
        reset(on, pool, 0, QUERIES);
        state = 1;
        nx2_port_log("[gpu] the GPU notes the times of its work");
    }
    if (kind == 0) read_some();
    // (no room: whole pieces are left out, so that what is noted fits together)
    if (kind == 0) skipping = head - tail > QUERIES - 1024;
    if (skipping || head - tail >= QUERIES) {
        add(lost, 1);
        return;
    }
    notes[head % QUERIES] = Note{(uint8_t)kind, tag};
    write_time(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, head % QUERIES);
    head++;
}
uint64_t nx2_gpu_busy_ns() { return state == 1 ? all_busy.load(std::memory_order_relaxed) : 0; }
// (what is done between the passes: 1 and 2 a copy between buffers begins and ends, 3 and 4 a fill, 5 and 6 a wait for what came before, 7 a copy
// between images begins, 8 and 9 the results of queries)
void nx2_gpu_mark(VkCommandBuffer commands, unsigned long long what) {
    if (state != 1 || skipping || head - tail >= QUERIES) return;
    notes[head % QUERIES] = Note{6, what};
    write_time(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, head % QUERIES);
    head++;
}
// (The GPU is lost. Once: the last things it noted, and what was next, of which none was noted: what it stopped at is between them. And the
// log is put on the card before the program ends.)
extern "C" void nx2_log_flush() __attribute__((weak));
extern "C" void svcSleepThread(long long) __attribute__((weak));
void nx2_gpu_lost(const char* how) {
    static std::atomic<int> said_;
    if (said_.exchange(1)) return;
    static const char* const what[7] = {"a piece of work begins", "a piece of work ends", "a pass begins", "a pass ends", "a compute shader begins", "a compute shader ends", "between passes (1 2 a copy, 3 4 a fill, 5 6 a wait, 7 images, 8 9 queries)"};
    char line[240];
    std::snprintf(line, sizeof line, "[gpu] THE GPU IS LOST (%s): %u notes were asked for, and %u of them read", how, head, tail);
    nx2_port_log(line);
    if (state == 1) {
        const uint32_t to = head, from = tail;
        uint32_t last = from ? from - 1 : 0;
        uint64_t got[2];
        const auto there = [&](uint32_t k) {
            if (k < tail) return true;  // (read, and made ready for another since)
            got[1] = 0;
            results(device, pool, k % QUERIES, 1, sizeof got, got, sizeof got, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
            return got[1] != 0;
        };
        for (uint32_t k = from; k < to; k++) if (there(k)) last = k;
        for (uint32_t k = last > 20 ? last - 20 : 0; k < to && k < last + 24; k++) {
            const Note& n = notes[k % QUERIES];
            if (n.kind == 2)
                std::snprintf(line, sizeof line, "[gpu]   %u, %s: %s, to %u x %u, %u images", k, there(k) ? "noted" : "NOT noted", what[2], (unsigned)(n.tag & 0xFFFF), (unsigned)(n.tag >> 16 & 0xFFFF), (unsigned)(n.tag >> 32 & 15));
            else
                std::snprintf(line, sizeof line, "[gpu]   %u, %s: %s, %016llx", k, there(k) ? "noted" : "NOT noted", what[n.kind < 7 ? n.kind : 0], (unsigned long long)n.tag);
            nx2_port_log(line);
        }
    }
    for (uint32_t k = 0; k < 64; k += 8) {
        int n = std::snprintf(line, sizeof line, "[gpu]   the last passes were ended by, the newest last:");
        for (uint32_t m = 0; m < 8; m++) n += std::snprintf(line + n, sizeof line - n, " %x", ended_last[(ended_n + k + m) & 63]);
        nx2_port_log(line);
    }
    if (nx2_log_flush) nx2_log_flush();
    if (svcSleepThread) svcSleepThread(300000000);
}
// (said with the other costs; parts in a thousand of all the time noted, since how long one of the GPU's ticks is needn't be known for them)
void nx2_gpu_say(unsigned long long ms) {
    if (state != 1) return;
    const uint64_t b = busy.exchange(0), i = idle.exchange(0), o = outside.exchange(0), l = lost.exchange(0), p = pieces.exchange(0);
    const uint64_t all = std::max<uint64_t>(1, b + i);
    char line[240];
    std::snprintf(line, sizeof line, "[gpu] in %llu ms the GPU noted %llu M of its ticks: busy %llu thousandths, outside the passes %llu, with nothing to do %llu; %llu pieces of work, %llu notes left out",
                  ms, (unsigned long long)(all / 1000000), (unsigned long long)(b * 1000 / all), (unsigned long long)(o * 1000 / all), (unsigned long long)(i * 1000 / all), (unsigned long long)p,
                  (unsigned long long)l);
    nx2_port_log(line);
    std::snprintf(line, sizeof line, "[gpu]   between things: after passes %llu thousandths, after compute %llu", (unsigned long long)(after_pass.exchange(0) * 1000 / all), (unsigned long long)(after_compute.exchange(0) * 1000 / all));
    nx2_port_log(line);
    struct Said { uint64_t tag, time, times; } said[TAGS];
    for (uint32_t k = 0; k < TAGS; k++) said[k] = Said{rows[k].tag.load(), rows[k].time.exchange(0), rows[k].times.exchange(0)};
    std::sort(said, said + TAGS, [](const Said& x, const Said& y) { return x.time > y.time; });
    {
        struct E { uint64_t by, times; } e[64];
        for (uint32_t k = 0; k < 64; k++) e[k] = E{enders[k].by.load(), enders[k].times.exchange(0)};
        std::sort(e, e + 64, [](const E& x, const E& y) { return x.times > y.times; });
        for (uint32_t k = 0; k < 14 && e[k].times; k++) {
            std::snprintf(line, sizeof line, "[gpu]   passes ended by 0x%llx: %llu", (unsigned long long)e[k].by, (unsigned long long)e[k].times);
            nx2_port_log(line);
        }
    }
    uint64_t compute = 0;
    for (const Said& s : said) compute += s.tag >> 63 ? s.time : 0;
    for (uint32_t k = 0; k < 26 && said[k].time; k++) {
        const uint64_t t = said[k].tag;
        if (t >> 63) {
            std::snprintf(line, sizeof line, "[gpu]   compute shader %016llx: %llu thousandths, %llu of them (all of compute: %llu)", (unsigned long long)(t << 1 >> 1), (unsigned long long)(said[k].time * 1000 / all),
                          (unsigned long long)said[k].times, (unsigned long long)(compute * 1000 / all));
            nx2_port_log(line);
            continue;
        }
        std::snprintf(line, sizeof line, "[gpu]   passes to %u x %u, %u images: %llu thousandths, %llu of them", (unsigned)(t & 0xFFFF), (unsigned)(t >> 16 & 0xFFFF), (unsigned)(t >> 32 & 15),
                      (unsigned long long)(said[k].time * 1000 / all), (unsigned long long)said[k].times);
        nx2_port_log(line);
    }
}
