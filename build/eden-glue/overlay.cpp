// The port's own layer over the game's pictures: the game's pictures a second, at the screen's lower right (build/add_fps.py).
// A picture of 640 x 360, clear but for the number on a dark patch, kept as the GPU keeps a texture (in blocks), since Eden's
// display pass reads a layer's memory so. It is drawn again when the number changes.
#include <atomic>
#include <chrono>
#include <cstring>
#include <span>
#include <vector>

#include "common/common_types.h"
#include "video_core/framebuffer_config.h"
#include "video_core/textures/decoders.h"

namespace {
constexpr u32 W = 640, H = 360;
constexpr unsigned long long PLACE = 0x7FF0'0000'0000ULL;  // (no memory of the console's: the layer's name)
std::atomic<u32> handed{0};
std::atomic<int> wanted{0};  // (<folder>/fps)
u8 plain[W * H * 4];
std::vector<u8> blocks;
int shown = -1;
std::chrono::steady_clock::time_point since;

// (digits five dots wide, seven high, a row a byte)
const u8 DIGITS[10][7] = {{14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14},    {14, 17, 1, 2, 4, 8, 31},   {31, 2, 4, 2, 1, 17, 14}, {2, 6, 10, 18, 31, 2, 2},
                          {31, 16, 30, 1, 1, 17, 14},   {6, 8, 16, 30, 17, 17, 14}, {31, 1, 2, 4, 8, 8, 8},     {14, 17, 17, 14, 17, 17, 14}, {14, 17, 17, 15, 1, 2, 12}};

void draw(int number) {
    std::memset(plain, 0, sizeof plain);
    if (number > 999) number = 999;
    const int scale = 3, digits = number >= 100 ? 3 : number >= 10 ? 2 : 1;
    const int width = digits * 6 * scale + scale, height = 7 * scale + 2 * scale;
    const int left = int(W) - width - 8, top = int(H) - height - 8;
    for (int y = top; y < top + height; y++)
        for (int x = left; x < left + width; x++) {
            u8* const at = plain + (static_cast<std::size_t>(y) * W + x) * 4;
            at[0] = at[1] = at[2] = 0, at[3] = 176;
        }
    int value = number;
    for (int k = digits - 1; k >= 0; k--, value /= 10) {
        const u8* const rows = DIGITS[value % 10];
        for (int row = 0; row < 7; row++)
            for (int column = 0; column < 5; column++) {
                if (!(rows[row] & (16 >> column))) continue;
                for (int dy = 0; dy < scale; dy++)
                    for (int dx = 0; dx < scale; dx++) {
                        const int x = left + scale + k * 6 * scale + column * scale + dx, y = top + scale + row * scale + dy;
                        u8* const at = plain + (static_cast<std::size_t>(y) * W + x) * 4;
                        at[0] = 120, at[1] = 255, at[2] = 120, at[3] = 255;
                    }
            }
    }
    if (blocks.empty()) blocks.resize(Tegra::Texture::CalculateSize(true, 4, W, H, 1, 4, 0));
    Tegra::Texture::SwizzleTexture(std::span<u8>(blocks), std::span<const u8>(plain, sizeof plain), 4, W, H, 1, 4, 0);
}
}  // namespace

extern "C" void nx2_eden_fps_set(int on) { wanted = on; }

// (a finished picture of the game's: counted)
void nx2_eden_fps_tick() { handed++; }

namespace Tegra {
void nx2_eden_overlay_layer(std::vector<FramebufferConfig>& layers) {
    if (layers.empty() || !wanted.load(std::memory_order_relaxed)) return;
    const auto now = std::chrono::steady_clock::now();
    const auto passed = std::chrono::duration_cast<std::chrono::milliseconds>(now - since).count();
    if (shown < 0 || passed >= 1000) {
        const int number = shown < 0 ? 0 : static_cast<int>((handed.exchange(0) * 1000ull + static_cast<unsigned long long>(passed) / 2) / static_cast<unsigned long long>(passed));
        since = now;
        if (number != shown) draw(number), shown = number;
    }
    FramebufferConfig layer{};
    layer.address = PLACE, layer.width = W, layer.height = H, layer.stride = W;
    layer.pixel_format = Service::android::PixelFormat::Rgba8888;
    layer.blending = BlendMode::Coverage;
    layers.push_back(layer);
}
}  // namespace Tegra

namespace Vulkan {
const u8* nx2_eden_overlay_pixels(unsigned long long address) { return address == PLACE && !blocks.empty() ? blocks.data() : nullptr; }
}  // namespace Vulkan
