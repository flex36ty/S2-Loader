// A picture put into a texture of the game's, where the GPU's memory has it (build/add_movie3.py, add_movie4.py): a video's
// pictures, which the console's decoder would blit there. Eden's texture cache finds the memory written and sends the texture
// again. The picture is laid out as Eden reads that texture, which its cache says when it uses the texture.
#include <atomic>
#include <cstdio>
#include <cstring>
#include <span>

#include "common/common_types.h"
#include "video_core/memory_manager.h"
#include "video_core/textures/decoders.h"

extern "C" void nx2_port_log(const char* text);

namespace {
std::atomic<Tegra::MemoryManager*> memory{nullptr};
std::atomic<unsigned long long> wanted{0}, known{0};
struct Layout {
    int linear;
    unsigned pitch, block_height, block_depth, width, height;
    unsigned long long bytes;
};
Layout layout;
}  // namespace
void nx2_eden_gpu_memory(void* manager) { memory.store(static_cast<Tegra::MemoryManager*>(manager), std::memory_order_relaxed); }

void nx2_eden_layout(unsigned long long at, int linear, unsigned pitch, unsigned block_height, unsigned block_depth, unsigned width, unsigned height, unsigned long long bytes) {
    const unsigned long long want = wanted.load(std::memory_order_relaxed);
    if (!at || !want || at == known.load(std::memory_order_relaxed)) return;
    if (at != want) {
        static int said;
        if (want > at && want < at + bytes && said < 3) {
            said++;
            char line[200];
            std::snprintf(line, sizeof line, "[movie] Eden has a texture over the video's place that begins elsewhere: at %llx, %u x %u, %llu bytes; the video's is at %llx", at, width, height, bytes, want);
            nx2_port_log(line);
        }
        return;
    }
    layout = Layout{linear, pitch, block_height, block_depth, width, height, bytes};
    known.store(at, std::memory_order_release);
    char line[220];
    std::snprintf(line, sizeof line, "[movie] Eden reads the texture at %llx (in the memory) as %s: %u x %u, a row of %u bytes, blocks 2^%u rows high (2^%u deep), %llu bytes in all", at,
                  linear ? "plain rows" : "blocks", width, height, pitch, block_height, block_depth, bytes);
    nx2_port_log(line);
}

// 0: written. -5: Eden hasn't said how it reads that texture yet (it does when the game next draws with it).
extern "C" int nx2_eden_texels(unsigned long long gpu_va, const void* rgba, int w, int h, int stride) {
    (void)stride;
    Tegra::MemoryManager* const m = memory.load(std::memory_order_relaxed);
    if (!m) return -1;
    if (w <= 0 || h <= 0) return -4;
    const auto place = m->GpuToCpuAddress(gpu_va);  // (where that is in the memory Eden's caches know textures by)
    if (!place) return -2;
    wanted.store(*place, std::memory_order_relaxed);
    if (known.load(std::memory_order_acquire) != *place) return -5;
    const Layout l = layout;
    if (static_cast<unsigned>(w) > l.width) w = int(l.width);
    if (static_cast<unsigned>(h) > l.height) h = int(l.height);
    const std::size_t size = l.linear ? static_cast<std::size_t>(l.pitch) * (h - 1) + static_cast<std::size_t>(w) * 4
                                      : Tegra::Texture::CalculateSize(true, 4, l.width, l.height, 1, l.block_height, l.block_depth);
    if (size > l.bytes) return -6;
    if (!m->IsContinuousRange(gpu_va, size)) return -2;
    u8* const to = m->GetPointer<u8>(gpu_va);
    if (!to) return -3;
    const u8* const from = static_cast<const u8*>(rgba);
    if (l.linear) {
        if (l.pitch < static_cast<unsigned>(w) * 4) return -7;
        for (int y = 0; y < h; y++) std::memcpy(to + static_cast<std::size_t>(y) * l.pitch, from + static_cast<std::size_t>(y) * w * 4, static_cast<std::size_t>(w) * 4);
    } else {
        if (static_cast<unsigned>(w) != l.width || static_cast<unsigned>(h) != l.height) return -8;
        Tegra::Texture::SwizzleTexture(std::span<u8>(to, size), std::span<const u8>(from, static_cast<std::size_t>(w) * h * 4), 4, l.width, l.height, 1, l.block_height, l.block_depth);
    }
    return 0;
}
