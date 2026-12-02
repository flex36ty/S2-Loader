// The OpenGL ES that the port's NVN side (nvn2.c) draws with, done over a Switch 2's Vulkan by the port itself: each function
// nvn2.c calls has one here of the same name with "vk_" before it (glvk_route.h sends a call to it when nx2_vulkan is set), which
// does what OpenGL says of it as far as nvn2.c uses it, and no further.
//
// Why. The host's own OpenGL (Mesa's, over the same Vulkan) took some 25 microseconds a draw as nvn2.c uses it, most of it in giving
// each draw its uniform blocks; a draw recorded straight into Vulkan takes under one (tools/vktest/vkdraws.c, measured on a
// Switch 2, 2026-11-24). A game draws a thousand things a picture.
//
// How it is laid out. OpenGL's objects are rows of tables here, known by their numbers: textures (an image of Vulkan's, or a view
// of another's), samplers, buffers (pieces of large blocks of memory that stay mapped), framebuffers (which textures are drawn
// to), programs (two shaders of the port's file of SPIR-V, tools/spirv.py). OpenGL's state is kept as it is set; a draw makes
// Vulkan's own of it: a pipeline for the program and the kinds of the targets (kept, once made), the rest said as it is drawn.
// Commands go into one command buffer a picture, handed over when the picture is shown; three pictures' worth are kept in turn.
#ifdef __SWITCH2__
#if !defined(NX2_STUB)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#define VK_USE_PLATFORM_VI_NN
#include <GLES3/gl32.h>
#include <vulkan/vulkan.h>

#include "nx2.h"

int nx2_vulkan;
#ifdef __aarch64__
u32 __nx_fs_num_sessions = 8;  // (the card's file system, asked by so many at once: the game's threads, the log, the shaders'. There were three.)
// (no more than the instructions: these are called on the game's threads too)
void glvk_cache_lines(u64 from, u64 size) {
    static u64 line;
    if (!line) {
        u64 kinds;
        __asm__("mrs %0, ctr_el0" : "=r"(kinds));
        line = 4ull << (kinds >> 16 & 15);
    }
    for (u64 at = from & ~(line - 1); at < from + size; at += line) __asm__ volatile("dc civac, %0" :: "r"(at) : "memory");
}
void glvk_cache_done(void) { __asm__ volatile("dsb sy" ::: "memory"); }
#else
u64 glvk_cache_lines_n;
void glvk_cache_lines(u64 from, u64 size) { (void)from, glvk_cache_lines_n += size; }
void glvk_cache_done(void) {}
#endif

#define SAY(limit, ...) \
    do { \
        static u32 said_; \
        if (said_ < (limit)) said_++, nx2_log(__VA_ARGS__); \
    } while (0)

// ---------------------------------------------------------------- the device
static VkInstance instance;
static VkPhysicalDevice physical;
static VkDevice device;
static VkQueue queue;
static VkSurfaceKHR surface;
static VkSwapchainKHR swapchain;
static VkImage chain_images[8];
static u32 chain_count;
static VkExtent2D chain_extent;
static VkFormat chain_format;
static VkCommandPool pool;
static PFN_vkCmdPushDescriptorSetKHR push_descriptors;
static PFN_vkCmdSetVertexInputEXT set_vertex_input;
static PFN_vkCmdSetColorBlendEnableEXT set_blend_enable;
static PFN_vkCmdSetColorBlendEquationEXT set_blend_equation;
static PFN_vkCmdSetColorWriteMaskEXT set_write_mask;
extern int vk_way;
static int reductions, bounds_have, bounds_on;
static float bounds_least, bounds_most = 1.0f;
static int custom_borders, depth_clamps, divisors, clamp_on;
static PFN_vkCmdSetDepthClampEnableEXT set_depth_clamp;

#define FRAMES 3
#define STAGE_ROOM (96u << 20)
typedef struct {
    int kind;  // 1 a buffer and its memory, 2 an image and its memory, 3 an image view, 4 a sampler
    u64 a, b;
    u32 heap, at, size;
} Retired;
static struct {
    VkCommandBuffer cmds[64];  // (a picture's commands are handed over in several pieces, at the game's fences)
    u32 ncmds;
    u64 given;                 // the number its last piece was handed over with
    VkSemaphore acquired, drawn;
    VkBuffer stage;
    VkDeviceMemory stage_memory;
    u8 *stage_at;
    Retired *retired;
    u32 nretired, retired_room;
} frames[FRAMES];
static u32 frame;         // which of them is being recorded
static u32 serial = 1;    // how many pictures have been begun
static VkCommandBuffer cmd;
static u32 stage_used;
static int rendering;     // a pass of drawing is open, to the framebuffer rendering_fbo
static u32 rendering_fbo, rendering_w, rendering_h;

static void failed(const char *what, VkResult r) { SAY(60, "[vk] %s: result %d\n", what, (s64)r); }
#define CHECK(what, call) \
    do { \
        const VkResult r_ = (call); \
        if (r_ < 0) failed(what, r_); \
    } while (0)

static u32 memory_type(u32 allowed, VkMemoryPropertyFlags wanted) {
    VkPhysicalDeviceMemoryProperties m;
    vkGetPhysicalDeviceMemoryProperties(physical, &m);
    for (u32 k = 0; k < m.memoryTypeCount; k++)
        if ((allowed >> k & 1) && (m.memoryTypes[k].propertyFlags & wanted) == wanted) return k;
    return 0;
}
static void retire(int kind, u64 a, u64 b) {
    __typeof__(frames[0]) *f = &frames[frame];
    if (f->nretired == f->retired_room) {
        f->retired_room = f->retired_room ? f->retired_room * 2 : 256;
        f->retired = realloc(f->retired, f->retired_room * sizeof *f->retired);
    }
    f->retired[f->nretired++] = (Retired){kind, a, b, 0, 0, 0};
}
static void heap_give(u32 which, u32 at, u32 size);
static void retired_free(u32 k) {
    __typeof__(frames[0]) *f = &frames[k];
    for (u32 i = 0; i < f->nretired; i++) {
        const Retired *r = &f->retired[i];
        if (r->kind == 1) vkDestroyBuffer(device, (VkBuffer)r->a, NULL), vkFreeMemory(device, (VkDeviceMemory)r->b, NULL);
        else if (r->kind == 2) {
            vkDestroyImage(device, (VkImage)r->a, NULL);
            if (r->heap) heap_give(r->heap, r->at, r->size);
            else vkFreeMemory(device, (VkDeviceMemory)r->b, NULL);
        }
        else if (r->kind == 3) vkDestroyImageView(device, (VkImageView)r->a, NULL);
        else if (r->kind == 4) vkDestroySampler(device, (VkSampler)r->a, NULL);
    }
    f->nretired = 0;
}
static void rendering_end(void) {
    if (rendering) vkCmdEndRendering(cmd), rendering = 0;
}
static void commands_flush(void);
// room for so many bytes on their way to an image: where they are to be written, and where that is in the buffer
static u8 *stage_take(u64 bytes, VkDeviceSize *at) {
    bytes = (bytes + 15) & ~15ull;
    if (bytes > STAGE_ROOM) return NULL;
    if (stage_used + bytes > STAGE_ROOM) commands_flush();
    *at = stage_used;
    stage_used += (u32)bytes;
    return frames[frame].stage_at + *at;
}

// ---------------------------------------------------------------- formats
typedef struct {
    u32 gl;
    VkFormat vk;
    u8 bytes, bw, bh, depth;  // a texel's bytes (a block's, compressed, bw by bh texels); depth: 1 depth, 2 depth and stencil
} Kind;
static const Kind kinds[] = {
    {GL_R8, VK_FORMAT_R8_UNORM, 1, 1, 1, 0}, {GL_R8_SNORM, VK_FORMAT_R8_SNORM, 1, 1, 1, 0}, {GL_R16F, VK_FORMAT_R16_SFLOAT, 2, 1, 1, 0},
    {GL_R32F, VK_FORMAT_R32_SFLOAT, 4, 1, 1, 0}, {GL_RG8, VK_FORMAT_R8G8_UNORM, 2, 1, 1, 0}, {GL_RG8_SNORM, VK_FORMAT_R8G8_SNORM, 2, 1, 1, 0},
    {GL_RG16F, VK_FORMAT_R16G16_SFLOAT, 4, 1, 1, 0}, {GL_RG32F, VK_FORMAT_R32G32_SFLOAT, 8, 1, 1, 0},
    {GL_RGB8, VK_FORMAT_R8G8B8A8_UNORM, 4, 1, 1, 0},  // (three bytes a texel as OpenGL is given them: made four on their way)
    {GL_RGBA8, VK_FORMAT_R8G8B8A8_UNORM, 4, 1, 1, 0}, {GL_RGBA8_SNORM, VK_FORMAT_R8G8B8A8_SNORM, 4, 1, 1, 0}, {GL_RGBA16F, VK_FORMAT_R16G16B16A16_SFLOAT, 8, 1, 1, 0},
    {GL_RGBA32F, VK_FORMAT_R32G32B32A32_SFLOAT, 16, 1, 1, 0}, {GL_SRGB8_ALPHA8, VK_FORMAT_R8G8B8A8_SRGB, 4, 1, 1, 0},
    {GL_RGBA4, VK_FORMAT_R4G4B4A4_UNORM_PACK16, 2, 1, 1, 0}, {GL_RGB5_A1, VK_FORMAT_R5G5B5A1_UNORM_PACK16, 2, 1, 1, 0},
    {GL_RGB565, VK_FORMAT_R5G6B5_UNORM_PACK16, 2, 1, 1, 0}, {GL_RGB10_A2, VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4, 1, 1, 0},
    {GL_R11F_G11F_B10F, VK_FORMAT_B10G11R11_UFLOAT_PACK32, 4, 1, 1, 0}, {GL_RGBA32UI, VK_FORMAT_R32G32B32A32_UINT, 16, 1, 1, 0},
    {0x822A, VK_FORMAT_R16_UNORM, 2, 1, 1, 0}, {0x8F98, VK_FORMAT_R16_SNORM, 2, 1, 1, 0}, {0x822C, VK_FORMAT_R16G16_UNORM, 4, 1, 1, 0}, {0x8F99, VK_FORMAT_R16G16_SNORM, 4, 1, 1, 0},
    {0x805B, VK_FORMAT_R16G16B16A16_UNORM, 8, 1, 1, 0}, {0x8F9B, VK_FORMAT_R16G16B16A16_SNORM, 8, 1, 1, 0}, {0x93A1, VK_FORMAT_B8G8R8A8_UNORM, 4, 1, 1, 0},
    {GL_RGB9_E5, VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, 4, 1, 1, 0}, {GL_R32UI, VK_FORMAT_R32_UINT, 4, 1, 1, 0}, {GL_R8UI, VK_FORMAT_R8_UINT, 1, 1, 1, 0},
    {GL_RG32UI, VK_FORMAT_R32G32_UINT, 8, 1, 1, 0}, {GL_RGBA16UI, VK_FORMAT_R16G16B16A16_UINT, 8, 1, 1, 0},
    {GL_DEPTH_COMPONENT16, VK_FORMAT_D16_UNORM, 2, 1, 1, 1}, {GL_DEPTH_COMPONENT24, VK_FORMAT_X8_D24_UNORM_PACK32, 4, 1, 1, 1},
    {GL_DEPTH_COMPONENT32F, VK_FORMAT_D32_SFLOAT, 4, 1, 1, 1}, {GL_DEPTH24_STENCIL8, VK_FORMAT_D24_UNORM_S8_UINT, 4, 1, 1, 2},
    {GL_DEPTH32F_STENCIL8, VK_FORMAT_D32_SFLOAT_S8_UINT, 8, 1, 1, 2},
    {0x83F0, VK_FORMAT_BC1_RGB_UNORM_BLOCK, 8, 4, 4, 0}, {0x83F1, VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 8, 4, 4, 0}, {0x83F2, VK_FORMAT_BC2_UNORM_BLOCK, 16, 4, 4, 0},
    {0x83F3, VK_FORMAT_BC3_UNORM_BLOCK, 16, 4, 4, 0}, {0x8C4C, VK_FORMAT_BC1_RGB_SRGB_BLOCK, 8, 4, 4, 0}, {0x8C4D, VK_FORMAT_BC1_RGBA_SRGB_BLOCK, 8, 4, 4, 0},
    {0x8C4E, VK_FORMAT_BC2_SRGB_BLOCK, 16, 4, 4, 0}, {0x8C4F, VK_FORMAT_BC3_SRGB_BLOCK, 16, 4, 4, 0}, {0x8DBB, VK_FORMAT_BC4_UNORM_BLOCK, 8, 4, 4, 0},
    {0x8DBC, VK_FORMAT_BC4_SNORM_BLOCK, 8, 4, 4, 0}, {0x8DBD, VK_FORMAT_BC5_UNORM_BLOCK, 16, 4, 4, 0}, {0x8DBE, VK_FORMAT_BC5_SNORM_BLOCK, 16, 4, 4, 0},
    {0x8E8C, VK_FORMAT_BC7_UNORM_BLOCK, 16, 4, 4, 0}, {0x8E8D, VK_FORMAT_BC7_SRGB_BLOCK, 16, 4, 4, 0}, {0x8E8E, VK_FORMAT_BC6H_SFLOAT_BLOCK, 16, 4, 4, 0},
    {0x8E8F, VK_FORMAT_BC6H_UFLOAT_BLOCK, 16, 4, 4, 0},
};
// (ASTC: OpenGL's numbers 0x93B0 to 0x93BD, and their sRGB kind from 0x93D0, are Vulkan's 157 on, two by two, in the same order)
static const u8 astc_size[14][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6}, {8, 8}, {10, 5}, {10, 6}, {10, 8}, {10, 10}, {12, 10}, {12, 12}};
static int kind_of(u32 gl, Kind *out) {
    for (u32 k = 0; k < sizeof kinds / sizeof *kinds; k++)
        if (kinds[k].gl == gl) {
            *out = kinds[k];
            return 1;
        }
    if ((gl >= 0x93B0 && gl <= 0x93BD) || (gl >= 0x93D0 && gl <= 0x93DD)) {
        const u32 n = gl & 15, srgb = gl >= 0x93D0;
        *out = (Kind){gl, (VkFormat)(VK_FORMAT_ASTC_4x4_UNORM_BLOCK + 2 * n + srgb), 16, astc_size[n][0], astc_size[n][1], 0};
        return 1;
    }
    return 0;
}

// ---------------------------------------------------------------- textures
typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    VkFormat format;
    u32 w, h, d, levels, layers, refs;
    int is3d, depth, attachable;
    VkImageLayout layout;
    u32 heap, heap_at, heap_size, number;
} Image;
#define TEXS 65536
typedef struct {
    int used;
    Image *im;
    u32 target;              // OpenGL's kind
    Kind kind;               // what it is seen as (a view may see another format of the same size)
    u32 level0, levels, layer0, layers;
    int stencil_read;        // it is read for its stencil, not its depth
    u32 swizzle[4];          // OpenGL's names: GL_RED..., GL_ZERO, GL_ONE
    u32 min, mag, ws, wt, wr;
    VkImageView view;        // for reading (made when first read, and again when what it shows has changed)
    VkSampler sampler;       // its own way of being read, for a draw that binds no sampler
    struct {
        u32 where;           // level | layer << 8, + 1
        VkImageView view;
    } targets[6];
} Tex;
static Tex texs[TEXS];
static u32 tex_next = 1;

#define SAMPS 1024
typedef struct {
    int used;
    u32 min, mag, ws, wt, wr, compare, func;
    float lod_min, lod_max, border[4], bias, anisotropy;
    u32 reduction;  // (0 averaged, 1 the least, 2 the most)
    VkSampler vk;
} Samp;
static Samp samps[SAMPS];

// ---------------------------------------------------------------- buffers
// Memory for OpenGL's buffers: blocks of 32 MB, each one buffer of Vulkan's that stays mapped, cut into pieces of sizes that are
// powers of two (from 256 bytes); a piece given back is the next of its size to be given. A buffer larger than 8 MB has a
// block of its own.
#include "vkheap.h"
#define BLOCK (32u << 20)
#define BLOCKS 96
static struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    u8 *at;
    u32 used, size;
} blocks[BLOCKS];
static u32 nblocks;
typedef struct {
    u16 block;
    u8 size;  // log2 (0: none)
    u32 at;
} Piece;
static Piece piece_free[32][256];
static u32 piece_free_count[32];
static const VkBufferUsageFlags every_use = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
static int block_make(u32 size) {
    if (nblocks == BLOCKS) return -1;
    const VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = every_use};
    if (vkCreateBuffer(device, &bci, NULL, &blocks[nblocks].buffer) < 0) return -1;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, blocks[nblocks].buffer, &req);
    const VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                                      .memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    void *at = NULL;
    if (vkAllocateMemory(device, &mai, NULL, &blocks[nblocks].memory) < 0 || vkBindBufferMemory(device, blocks[nblocks].buffer, blocks[nblocks].memory, 0) < 0 ||
        vkMapMemory(device, blocks[nblocks].memory, 0, size, 0, &at) < 0) {
        SAY(8, "[vk] no memory for another block of buffers (%u bytes; %u blocks so far)\n", (u64)size, (u64)nblocks);
        return -1;
    }
    blocks[nblocks].at = at, blocks[nblocks].size = size, blocks[nblocks].used = 0;
    return (int)nblocks++;
}
static Piece piece_take(u64 bytes) {
    u8 size = 8;
    while ((1ull << size) < bytes) size++;
    if (piece_free_count[size]) return piece_free[size][--piece_free_count[size]];
    if (size > 23) {  // (a block of its own)
        const int b = block_make(1u << size);
        if (b < 0) return (Piece){0, 0, 0};
        blocks[b].used = blocks[b].size;
        return (Piece){(u16)b, size, 0};
    }
    for (u32 b = 0; b <= nblocks; b++) {
        if (b == nblocks && block_make(BLOCK) < 0) break;
        if (blocks[b].size == BLOCK && blocks[b].used + (1u << size) <= BLOCK) {
            const u32 at = (blocks[b].used + (1u << size) - 1) & ~((1u << size) - 1);  // (a piece lies at a multiple of its size)
            if (at + (1u << size) > BLOCK) continue;
            blocks[b].used = at + (1u << size);
            return (Piece){(u16)b, size, at};
        }
    }
    return (Piece){0, 0, 0};
}
// (a piece given back may still be read by the GPU for the pictures on their way: it waits three pictures before it is given again)
static struct {
    Piece piece;
    u32 serial;
} piece_waiting[4096];
static u32 piece_waiting_count;
static void piece_give(Piece p) {
    if (!p.size) return;
    if (piece_waiting_count < 4096) piece_waiting[piece_waiting_count].piece = p, piece_waiting[piece_waiting_count++].serial = serial;
}
static void pieces_settle(void) {
    u32 kept = 0;
    for (u32 k = 0; k < piece_waiting_count; k++) {
        const Piece p = piece_waiting[k].piece;
        if (serial - piece_waiting[k].serial >= FRAMES && piece_free_count[p.size] < 256) piece_free[p.size][piece_free_count[p.size]++] = p;
        else piece_waiting[kept++] = piece_waiting[k];
    }
    piece_waiting_count = kept;
}
#define BUFS 16384
typedef struct {
    int used;
    Piece piece;
    u32 size;        // what OpenGL was told it holds
    VkBuffer own;    // (memory of the game's: the whole buffer is that, and the port neither fills nor empties it)
    u32 read_top;    // how far into it draws recorded since it was last given anew may read
    u32 read_serial; // at which picture a draw last read it
} Buf;
static Buf bufs[BUFS];
static u32 buf_next = 1;
static u8 *buf_at(const Buf *b) { return blocks[b->piece.block].at + b->piece.at; }

// ---------------------------------------------------------------- framebuffers, programs, state
#define FBS 4096
typedef struct {
    int used;
    struct {
        u32 tex, level, layer;
    } color[8], depth;
    int stencil, none;  // the depth's texture is attached as stencil too; it is for drawing with no target
    u32 draws;    // which of the colors are drawn to (a bit each)
} Fb;
static Fb fbs[FBS];
static u32 fb_next = 1;
static u32 window_tex;  // the window, as a texture: framebuffer 0 draws into it, and it is copied to the screen when a picture is shown

typedef struct {
    u64 key;
    u32 stage;
    VkShaderModule module;
    u32 blocks[16];
    u8 textures[32];
    u32 storage, own, between;
} Shader;
#define PROGS 16384
typedef struct {
    int used;
    Shader *vs, *fs;
    VkDescriptorSetLayout set_layout;
    VkPipelineLayout layout;
    u8 unit_binding[32];  // the binding of Vulkan's that each of OpenGL's texture units stands for
    u8 unit_kind[32];
    u32 units;
    struct SpvProg *spv;  // (one of the game's own shaders, made here)
    struct OwnProg *own;
} Prog;
static Prog progs[PROGS];
static u32 prog_next = 1;

static struct {
    int x, y, w, h;
} viewport, scissor;
static struct {
    u32 fb_draw, fb_read, program, active, array_buffer, element_buffer, uniform_buffer, storage_buffer;
    u32 unit_tex[32], unit_samp[32];
    struct {
        u32 buffer, offset, size;
    } ubo[40], ssbo[16];
    struct {
        int on, parts, whole, norm;
        u32 type, stride, buffer, divisor;
        u64 offset;
    } attrib[16];
    int scissor_on, depth_test, depth_write, stencil_test, cull_on, offset_on, flip, depth_zero;
    u32 depth_func, cull_face, front_face;
    float near, far, offset_factor, offset_units, blend_color[4];
    struct {
        u32 on, src, dst, srca, dsta, eq, eqa, mask;
    } blend[8];
    struct {
        u32 func, ref, value_mask, write_mask, fail, zfail, zpass;
    } stencil[2];
    int row_length;
    int fresh;  // the command buffer has been begun anew: everything is to be said again at the next draw
} gl;
static void state_all_new(void) { gl.fresh = 1; }

static u32 texture_index(u32 id) { return id < TEXS && texs[id].used ? id : 0; }

// ---------------------------------------------------------------- starting
static u32 spirv_here;  // (programs are made of the game's own shaders: vkspirv.h)
static FILE *spv_file;
static struct {
    u64 key;
    u32 stage, size;
    u64 at;
    u32 blocks[16];
    u8 textures[32];
    u32 storage, own, between, pad;
} *spv_rows;
static u32 spv_count;
static Shader *shaders;
#define SPV_SAY(...) do { static u32 said_; if (said_ < 24) { char line_[300]; said_++; snprintf(line_, sizeof line_, __VA_ARGS__); nx2_log("%s", line_); } } while (0)
#include "vkspirv.h"
#pragma weak nx2_spirv_make
#pragma weak nx2_spirv_free


static VkBuffer buffer_read(u32 id, u32 top, VkDeviceSize *at);
static VkBuffer zeros_buffer(VkDeviceSize *at);
static int step_image(u32 tex, u32 samp, VkDescriptorImageInfo *to);
static VkPipelineCache pipeline_cache;
void vk_glGenBuffers(GLsizei n, GLuint *out);
static void state_all_new(void);
#include "vkdirect.h"
// ---------------------------------------------------------------- commands
static VkQueryPool gpu_times;
static double gpu_tick;
static u32 gpu_asked[FRAMES], gpu_pictures;
static u64 gpu_us, gpu_most, wait_us, acquire_us;
static void gpu_begin(void) {
    if (!gpu_times) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(physical, &p);
        gpu_tick = p.limits.timestampPeriod;
        const VkQueryPoolCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = FRAMES * 2};
        CHECK("a clock of the GPU's", vkCreateQueryPool(device, &qi, NULL, &gpu_times));
    }
    u64 two[2] = {0};
    if (gpu_asked[frame] && vkGetQueryPoolResults(device, gpu_times, frame * 2, 2, sizeof two, two, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && two[1] > two[0]) {
        const u64 us = (u64)((double)(two[1] - two[0]) * gpu_tick / 1000.0);
        gpu_us += us, gpu_pictures++;
        if (us > gpu_most) gpu_most = us;
    }
    vkResetQueryPool(device, gpu_times, frame * 2, 2);
    gpu_asked[frame] = 1;
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, gpu_times, frame * 2);
}
static u32 n_given, n_draws_so_far, progs_so_far, pipes_so_far;
static void commands_begin(void) {
    __typeof__(frames[0]) *f = &frames[frame];
    if (!f->cmds[f->ncmds]) {
        const VkCommandBufferAllocateInfo cai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        CHECK("another buffer of commands", vkAllocateCommandBuffers(device, &cai, &f->cmds[f->ncmds]));
    }
    cmd = f->cmds[f->ncmds];
    const VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vkBeginCommandBuffer(cmd, &bi);
}
// what has been recorded, to the GPU, with the number it is known done by
static void commands_submit(VkSemaphore wait, VkSemaphore drawn) {
    memory_barrier();  // (and the game finds in its memory what was written)
    vkEndCommandBuffer(cmd);
    const u64 number = given_out + 1, values[2] = {number, 0}, none = 0;
    const VkSemaphore said[2] = {timeline, drawn};
    const VkPipelineStageFlags wait_at = VK_PIPELINE_STAGE_TRANSFER_BIT;
    const VkTimelineSemaphoreSubmitInfo ti = {.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, .waitSemaphoreValueCount = wait ? 1 : 0, .pWaitSemaphoreValues = &none,
                                              .signalSemaphoreValueCount = drawn ? 2 : 1, .pSignalSemaphoreValues = values};
    const VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .pNext = &ti, .waitSemaphoreCount = wait ? 1 : 0, .pWaitSemaphores = &wait, .pWaitDstStageMask = &wait_at,
                             .commandBufferCount = 1, .pCommandBuffers = &cmd, .signalSemaphoreCount = drawn ? 2 : 1, .pSignalSemaphores = said};
    const VkResult r = vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE);
    if (r < 0) {
        failed("commands handed over", r);
        if (r == VK_ERROR_DEVICE_LOST) SAY(1, "[vk] the GPU IS LOST: at picture %u, piece %u of it; %u draws so far, %u programs, %u pipelines, %u stretches of the game's memory\n", (u64)serial, (u64)frames[frame].ncmds, (u64)n_draws_so_far, (u64)progs_so_far, (u64)pipes_so_far, (u64)nimports);
        seen_done = given_out + 1;  // (nothing that waits for it waits for ever)
    } else __atomic_store_n(&given_out, number, __ATOMIC_RELEASE), frames[frame].given = number;
    n_given++, cache_epoch++;
}
// handed to the GPU and waited for: when the room for texels on their way is full, or the game ends a pool
static void commands_flush(void) {
    commands_submit(VK_NULL_HANDLE, VK_NULL_HANDLE);
    glvk_wait(frames[frame].given, ~0ull);
    frames[frame].ncmds = 0, stage_used = 0;
    commands_begin();
    state_all_new();
}
// handed to the GPU, and what comes after goes on being recorded
static int anything;  // (something has been recorded since)
void glvk_give(void) {
    if (!anything) return;
    anything = 0;
    if (frames[frame].ncmds + 1 >= sizeof frames[0].cmds / sizeof *frames[0].cmds) {
        commands_flush();
        return;
    }
    commands_submit(VK_NULL_HANDLE, VK_NULL_HANDLE);
    frames[frame].ncmds++;
    commands_begin();
    state_all_new();
}
#include "vksms.h"
// how many of the GPU's shader processors the driver says there are, and how many threads of each: 0 and 0 where it doesn't say
void glvk_processors(u32 *count, u32 *warps) {
    const VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "nx2-caps", .apiVersion = VK_API_VERSION_1_3};
    const VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance inst = VK_NULL_HANDLE;
    *count = *warps = 0;
    if (vkCreateInstance(&ici, NULL, &inst)) return;
    u32 n = 1;
    VkPhysicalDevice dev = VK_NULL_HANDLE;
    vkEnumeratePhysicalDevices(inst, &n, &dev);
    if (dev) {
        VkPhysicalDeviceShaderSMBuiltinsPropertiesNV sm = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SM_BUILTINS_PROPERTIES_NV};
        VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &sm};
        vkGetPhysicalDeviceProperties2(dev, &props);
        *count = sm.shaderSMCount, *warps = sm.shaderWarpsPerSM;
    }
    vkDestroyInstance(inst, NULL);
}
// What the console's Vulkan has, written once to a file (<folder>/vulkan-caps.txt), for deciding what can be built on it: the
// device and its versions, every extension it names, the features and limits a Switch emulator's renderer asks for (the lists of
// Eden's vulkan_device.h: what it must have, and what it does better with), its memory, and which kinds of packed textures it
// takes. An instance of its own, no device made, nothing drawn: beside whatever else is using Vulkan. Not written again while
// the file is there.
void glvk_caps(const char *path) {
    FILE *was = fopen(path, "rb");
    if (was) {
        fclose(was);
        return;
    }
    const VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "nx2-caps", .apiVersion = VK_API_VERSION_1_3};
    const VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance inst = VK_NULL_HANDLE;
    const VkResult made = vkCreateInstance(&ici, NULL, &inst);
    FILE *f = fopen(path, "wb");
    if (!f) {
        nx2_log("[vk] what the console's Vulkan has couldn't be written to %s\n", path);
        if (!made) vkDestroyInstance(inst, NULL);
        return;
    }
    if (made) {
        fprintf(f, "no instance: vkCreateInstance said %d\n", (int)made);
        fclose(f);
        return;
    }
    u32 count = 1;
    VkPhysicalDevice dev = VK_NULL_HANDLE;
    vkEnumeratePhysicalDevices(inst, &count, &dev);
    if (!dev) {
        fprintf(f, "no device\n");
        fclose(f);
        vkDestroyInstance(inst, NULL);
        return;
    }
    VkPhysicalDeviceDriverProperties driver = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &driver};
    vkGetPhysicalDeviceProperties2(dev, &props);
    const VkPhysicalDeviceProperties *p = &props.properties;
    fprintf(f, "device: %s\nVulkan %u.%u.%u; driver %s (%s), version %x; vendor %x, device %x, type %d\n", p->deviceName, VK_API_VERSION_MAJOR(p->apiVersion),
            VK_API_VERSION_MINOR(p->apiVersion), VK_API_VERSION_PATCH(p->apiVersion), driver.driverName, driver.driverInfo, (unsigned)p->driverVersion, (unsigned)p->vendorID,
            (unsigned)p->deviceID, (int)p->deviceType);

    // the extensions, and whether the ones an emulator's renderer names are among them
    u32 next = 0;
    vkEnumerateDeviceExtensionProperties(dev, NULL, &next, NULL);
    VkExtensionProperties *exts = calloc(next ? next : 1, sizeof *exts);
    if (exts) vkEnumerateDeviceExtensionProperties(dev, NULL, &next, exts);
    static const char *const must[] = {"VK_EXT_vertex_attribute_divisor", "VK_KHR_driver_properties", "VK_KHR_sampler_mirror_clamp_to_edge", "VK_KHR_shader_float_controls",
                                       "VK_KHR_swapchain"};
    static const char *const better[] = {"VK_EXT_conditional_rendering", "VK_EXT_conservative_rasterization", "VK_EXT_depth_bias_control", "VK_EXT_depth_range_unrestricted",
                                         "VK_EXT_extended_dynamic_state", "VK_EXT_extended_dynamic_state2", "VK_EXT_extended_dynamic_state3", "VK_EXT_external_memory_host",
                                         "VK_EXT_4444_formats", "VK_EXT_line_rasterization", "VK_EXT_robustness2", "VK_EXT_vertex_input_dynamic_state",
                                         "VK_NV_geometry_shader_passthrough", "VK_NV_viewport_array2", "VK_NV_viewport_swizzle", "VK_EXT_transform_feedback",
                                         "VK_EXT_custom_border_color", "VK_EXT_provoking_vertex", "VK_EXT_depth_clip_control", "VK_EXT_index_type_uint8",
                                         "VK_EXT_primitive_topology_list_restart", "VK_KHR_push_descriptor", "VK_EXT_shader_stencil_export", "VK_KHR_fragment_shader_barycentric",
                                         "VK_EXT_shader_viewport_index_layer", "VK_EXT_sampler_filter_minmax", "VK_EXT_descriptor_indexing", "VK_KHR_pipeline_executable_properties",
                                         "VK_EXT_texture_compression_astc_hdr", "VK_KHR_workgroup_memory_explicit_layout", "VK_EXT_memory_budget", "VK_KHR_spirv_1_4",
                                         "VK_EXT_depth_clip_enable", "VK_EXT_subgroup_size_control", "VK_KHR_image_format_list", "VK_KHR_swapchain_mutable_format",
                                         "VK_EXT_color_write_enable", "VK_EXT_multi_draw", "VK_KHR_dynamic_rendering", "VK_KHR_maintenance5"};
#define HAS(name_) ({ int has_ = 0; for (u32 k_ = 0; exts && k_ < next; k_++) has_ |= !strcmp(exts[k_].extensionName, (name_)); has_; })
    fprintf(f, "\nextensions a renderer must have:\n");
    for (u32 k = 0; k < sizeof must / sizeof *must; k++) fprintf(f, "  %-44s %s\n", must[k], HAS(must[k]) ? "yes" : "NO");
    fprintf(f, "\nextensions it does better with:\n");
    for (u32 k = 0; k < sizeof better / sizeof *better; k++) fprintf(f, "  %-44s %s\n", better[k], HAS(better[k]) ? "yes" : "no");
#undef HAS

    // the features
    VkPhysicalDeviceTransformFeedbackFeaturesEXT feedback = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT};
    VkPhysicalDeviceRobustness2FeaturesEXT robust = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT, .pNext = &feedback};
    VkPhysicalDeviceCustomBorderColorFeaturesEXT borders = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT, .pNext = &robust};
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT dynamic3 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT, .pNext = &borders};
    VkPhysicalDeviceExtendedDynamicState2FeaturesEXT dynamic2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_2_FEATURES_EXT, .pNext = &dynamic3};
    VkPhysicalDeviceExtendedDynamicStateFeaturesEXT dynamic1 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT, .pNext = &dynamic2};
    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT vertex_input = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT, .pNext = &dynamic1};
    VkPhysicalDeviceIndexTypeUint8FeaturesEXT index8 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES_EXT, .pNext = &vertex_input};
    VkPhysicalDeviceProvokingVertexFeaturesEXT provoking = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT, .pNext = &index8};
    VkPhysicalDeviceDepthClipControlFeaturesEXT clip = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT, .pNext = &provoking};
    VkPhysicalDeviceLineRasterizationFeaturesEXT lines = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LINE_RASTERIZATION_FEATURES_EXT, .pNext = &clip};
    VkPhysicalDeviceVulkan13Features v13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .pNext = &lines};
    VkPhysicalDeviceVulkan12Features v12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &v13};
    VkPhysicalDeviceVulkan11Features v11 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = &v12};
    VkPhysicalDeviceFeatures2 has = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &v11};
    vkGetPhysicalDeviceFeatures2(dev, &has);
    const VkPhysicalDeviceFeatures *c = &has.features;
#define F(what_, value_) fprintf(f, "  %-44s %s\n", what_, (value_) ? "yes" : "NO")
#define G(what_, value_) fprintf(f, "  %-44s %s\n", what_, (value_) ? "yes" : "no")
    fprintf(f, "\nfeatures a renderer must have:\n");
    F("depthBiasClamp", c->depthBiasClamp), F("depthClamp", c->depthClamp), F("drawIndirectFirstInstance", c->drawIndirectFirstInstance);
    F("dualSrcBlend", c->dualSrcBlend), F("fillModeNonSolid", c->fillModeNonSolid), F("fragmentStoresAndAtomics", c->fragmentStoresAndAtomics);
    F("geometryShader", c->geometryShader), F("imageCubeArray", c->imageCubeArray), F("independentBlend", c->independentBlend);
    F("largePoints", c->largePoints), F("logicOp", c->logicOp), F("multiDrawIndirect", c->multiDrawIndirect), F("multiViewport", c->multiViewport);
    F("occlusionQueryPrecise", c->occlusionQueryPrecise), F("robustBufferAccess", c->robustBufferAccess), F("samplerAnisotropy", c->samplerAnisotropy);
    F("sampleRateShading", c->sampleRateShading), F("shaderClipDistance", c->shaderClipDistance), F("shaderCullDistance", c->shaderCullDistance);
    F("shaderImageGatherExtended", c->shaderImageGatherExtended), F("shaderStorageImageWriteWithoutFormat", c->shaderStorageImageWriteWithoutFormat);
    F("tessellationShader", c->tessellationShader), F("vertexPipelineStoresAndAtomics", c->vertexPipelineStoresAndAtomics), F("wideLines", c->wideLines);
    F("hostQueryReset", v12.hostQueryReset), F("shaderDemoteToHelperInvocation", v13.shaderDemoteToHelperInvocation);
    F("shaderDrawParameters", v11.shaderDrawParameters), F("variablePointers", v11.variablePointers), F("variablePointersStorageBuffer", v11.variablePointersStorageBuffer);
    fprintf(f, "\nfeatures it does better with:\n");
    G("storageBuffer16BitAccess", v11.storageBuffer16BitAccess), G("storageBuffer8BitAccess", v12.storageBuffer8BitAccess);
    G("uniformAndStorageBuffer8BitAccess", v12.uniformAndStorageBuffer8BitAccess), G("shaderInt8", v12.shaderInt8), G("shaderInt16", c->shaderInt16);
    G("shaderInt64", c->shaderInt64), G("shaderFloat16", v12.shaderFloat16), G("shaderFloat64", c->shaderFloat64);
    G("customBorderColors", borders.customBorderColors), G("customBorderColorWithoutFormat", borders.customBorderColorWithoutFormat);
    G("descriptorBindingPartiallyBound", v12.descriptorBindingPartiallyBound), G("runtimeDescriptorArray", v12.runtimeDescriptorArray);
    G("shaderSampledImageArrayNonUniformIndexing", v12.shaderSampledImageArrayNonUniformIndexing), G("timelineSemaphore", v12.timelineSemaphore);
    G("bufferDeviceAddress", v12.bufferDeviceAddress), G("drawIndirectCount", v12.drawIndirectCount), G("samplerMirrorClampToEdge", v12.samplerMirrorClampToEdge);
    G("shaderOutputViewportIndex", v12.shaderOutputViewportIndex), G("shaderOutputLayer", v12.shaderOutputLayer), G("samplerFilterMinmax", v12.samplerFilterMinmax);
    G("dynamicRendering", v13.dynamicRendering), G("synchronization2", v13.synchronization2), G("maintenance4", v13.maintenance4);
    G("subgroupSizeControl", v13.subgroupSizeControl), G("textureCompressionASTC_HDR", v13.textureCompressionASTC_HDR);
    G("extendedDynamicState", dynamic1.extendedDynamicState), G("extendedDynamicState2", dynamic2.extendedDynamicState2);
    G("extendedDynamicState2LogicOp", dynamic2.extendedDynamicState2LogicOp), G("extendedDynamicState2PatchControlPoints", dynamic2.extendedDynamicState2PatchControlPoints);
    G("extendedDynamicState3ColorBlendEnable", dynamic3.extendedDynamicState3ColorBlendEnable);
    G("extendedDynamicState3ColorBlendEquation", dynamic3.extendedDynamicState3ColorBlendEquation);
    G("extendedDynamicState3ColorWriteMask", dynamic3.extendedDynamicState3ColorWriteMask);
    G("extendedDynamicState3DepthClampEnable", dynamic3.extendedDynamicState3DepthClampEnable);
    G("extendedDynamicState3LogicOpEnable", dynamic3.extendedDynamicState3LogicOpEnable);
    G("vertexInputDynamicState", vertex_input.vertexInputDynamicState), G("indexTypeUint8", index8.indexTypeUint8);
    G("provokingVertexLast", provoking.provokingVertexLast), G("depthClipControl", clip.depthClipControl);
    G("rectangularLines", lines.rectangularLines), G("smoothLines", lines.smoothLines), G("stippledRectangularLines", lines.stippledRectangularLines);
    G("robustBufferAccess2", robust.robustBufferAccess2), G("robustImageAccess2", robust.robustImageAccess2), G("nullDescriptor", robust.nullDescriptor);
    G("transformFeedback", feedback.transformFeedback), G("geometryStreams", feedback.geometryStreams);
    G("textureCompressionBC", c->textureCompressionBC), G("textureCompressionASTC_LDR", c->textureCompressionASTC_LDR), G("textureCompressionETC2", c->textureCompressionETC2);
    G("depthBounds", c->depthBounds), G("multiDrawIndirect", c->multiDrawIndirect), G("fullDrawIndexUint32", c->fullDrawIndexUint32);
    G("alphaToOne", c->alphaToOne), G("pipelineStatisticsQuery", c->pipelineStatisticsQuery), G("shaderTessellationAndGeometryPointSize", c->shaderTessellationAndGeometryPointSize);
#undef F
#undef G

    // the limits a renderer's layout rests on
    const VkPhysicalDeviceLimits *l = &p->limits;
    fprintf(f, "\nlimits:\n");
    fprintf(f, "  maxImageDimension2D %u, 3D %u, cube %u, layers %u\n", l->maxImageDimension2D, l->maxImageDimension3D, l->maxImageDimensionCube, l->maxImageArrayLayers);
    fprintf(f, "  maxUniformBufferRange %u, maxStorageBufferRange %u, maxPushConstantsSize %u\n", l->maxUniformBufferRange, l->maxStorageBufferRange, l->maxPushConstantsSize);
    fprintf(f, "  minUniformBufferOffsetAlignment %u, minStorageBufferOffsetAlignment %u, minTexelBufferOffsetAlignment %u\n", (unsigned)l->minUniformBufferOffsetAlignment,
            (unsigned)l->minStorageBufferOffsetAlignment, (unsigned)l->minTexelBufferOffsetAlignment);
    fprintf(f, "  maxBoundDescriptorSets %u, per stage: samplers %u, uniform buffers %u, storage buffers %u, sampled images %u, storage images %u\n", l->maxBoundDescriptorSets,
            l->maxPerStageDescriptorSamplers, l->maxPerStageDescriptorUniformBuffers, l->maxPerStageDescriptorStorageBuffers, l->maxPerStageDescriptorSampledImages,
            l->maxPerStageDescriptorStorageImages);
    fprintf(f, "  maxVertexInputAttributes %u, bindings %u, maxColorAttachments %u, maxViewports %u, maxClipDistances %u, maxCullDistances %u\n", l->maxVertexInputAttributes,
            l->maxVertexInputBindings, l->maxColorAttachments, l->maxViewports, l->maxClipDistances, l->maxCullDistances);
    fprintf(f, "  maxSamplerAnisotropy %d, maxMemoryAllocationCount %u, maxSamplerAllocationCount %u, maxDrawIndirectCount %u\n", (int)l->maxSamplerAnisotropy,
            l->maxMemoryAllocationCount, l->maxSamplerAllocationCount, l->maxDrawIndirectCount);
    fprintf(f, "  maxComputeWorkGroupInvocations %u, sizes %u %u %u; lineWidth %d to %d (thousandths), pointSize %d to %d\n", l->maxComputeWorkGroupInvocations,
            l->maxComputeWorkGroupSize[0], l->maxComputeWorkGroupSize[1], l->maxComputeWorkGroupSize[2], (int)(l->lineWidthRange[0] * 1000), (int)(l->lineWidthRange[1] * 1000),
            (int)(l->pointSizeRange[0] * 1000), (int)(l->pointSizeRange[1] * 1000));

    // its memory
    VkPhysicalDeviceMemoryProperties mem;
    vkGetPhysicalDeviceMemoryProperties(dev, &mem);
    fprintf(f, "\nmemory:\n");
    for (u32 k = 0; k < mem.memoryHeapCount; k++) fprintf(f, "  heap %u: %u MB, flags %x\n", k, (unsigned)(mem.memoryHeaps[k].size >> 20), (unsigned)mem.memoryHeaps[k].flags);
    for (u32 k = 0; k < mem.memoryTypeCount; k++) fprintf(f, "  type %u: heap %u, flags %x\n", k, mem.memoryTypes[k].heapIndex, (unsigned)mem.memoryTypes[k].propertyFlags);

    // the kinds of texture a Switch game brings, and the depth kinds: what each can be used for (sampled, drawn to, blitted)
    static const struct {
        VkFormat format;
        const char *name;
    } kinds[] = {{VK_FORMAT_BC1_RGBA_UNORM_BLOCK, "BC1"}, {VK_FORMAT_BC3_UNORM_BLOCK, "BC3"}, {VK_FORMAT_BC4_UNORM_BLOCK, "BC4"}, {VK_FORMAT_BC5_UNORM_BLOCK, "BC5"},
                 {VK_FORMAT_BC6H_UFLOAT_BLOCK, "BC6H"}, {VK_FORMAT_BC7_UNORM_BLOCK, "BC7"}, {VK_FORMAT_ASTC_4x4_UNORM_BLOCK, "ASTC 4x4"},
                 {VK_FORMAT_ASTC_8x8_UNORM_BLOCK, "ASTC 8x8"}, {VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, "ETC2"}, {VK_FORMAT_D24_UNORM_S8_UINT, "D24S8"},
                 {VK_FORMAT_D32_SFLOAT, "D32F"}, {VK_FORMAT_D32_SFLOAT_S8_UINT, "D32FS8"}, {VK_FORMAT_D16_UNORM, "D16"}, {VK_FORMAT_X8_D24_UNORM_PACK32, "X8D24"},
                 {VK_FORMAT_S8_UINT, "S8"}, {VK_FORMAT_B10G11R11_UFLOAT_PACK32, "R11G11B10F"}, {VK_FORMAT_A2B10G10R10_UNORM_PACK32, "RGB10A2"},
                 {VK_FORMAT_R16G16B16A16_SFLOAT, "RGBA16F"}, {VK_FORMAT_R5G6B5_UNORM_PACK16, "R5G6B5"}, {VK_FORMAT_A1R5G5B5_UNORM_PACK16, "A1R5G5B5"},
                 {VK_FORMAT_R4G4B4A4_UNORM_PACK16, "RGBA4"}, {VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, "RGB9E5"}};
    fprintf(f, "\ntexture kinds (what the usual tiling takes them for, as Vulkan's bits):\n");
    for (u32 k = 0; k < sizeof kinds / sizeof *kinds; k++) {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(dev, kinds[k].format, &fp);
        fprintf(f, "  %-12s %s (%x)\n", kinds[k].name, fp.optimalTilingFeatures ? "yes" : "NO", (unsigned)fp.optimalTilingFeatures);
    }

    fprintf(f, "\nevery extension the device names (%u):\n", (unsigned)next);
    for (u32 k = 0; exts && k < next; k++) fprintf(f, "  %s (%u)\n", exts[k].extensionName, (unsigned)exts[k].specVersion);
    free(exts);
    fclose(f);
    vkDestroyInstance(inst, NULL);
    nx2_log("[vk] what the console's Vulkan has is written to %s (once: taken away, it is written again)\n", path);
}

static void pipelines_at_start(const char *pack);
static void work_start(const char *pack);
void glvk_start(int w, int h, const char *pack) {
    const char *instance_extensions[] = {"VK_KHR_surface", "VK_NN_vi_surface"};
    const VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "nx2", .apiVersion = VK_API_VERSION_1_3};
    const VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app, .enabledExtensionCount = 2,
                                      .ppEnabledExtensionNames = instance_extensions};
    // (the driver's own store of shaders, beside the one kept here: four threads of it pressed and wrote to the card all that was made, again at
    // each start, while the game was loading from it)
    setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
    CHECK("vkCreateInstance", vkCreateInstance(&ici, NULL, &instance));
    u32 count = 1;
    vkEnumeratePhysicalDevices(instance, &count, &physical);
    nwindowSetDimensions(nwindowGetDefault(), (u32)w, (u32)h);
    const VkViSurfaceCreateInfoNN sci = {.sType = VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN, .window = nwindowGetDefault()};
    CHECK("vkCreateViSurfaceNN", vkCreateViSurfaceNN(instance, &sci, NULL, &surface));

    VkPhysicalDeviceCustomBorderColorFeaturesEXT borders = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT dynamic3 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT, .pNext = &borders};
    VkPhysicalDeviceExtendedDynamicState2FeaturesEXT dynamic2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_2_FEATURES_EXT, .pNext = &dynamic3};
    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT vertex_input = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT, .pNext = &dynamic2};
    VkPhysicalDeviceIndexTypeUint8FeaturesEXT index8 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES_EXT, .pNext = &vertex_input};
    VkPhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR group_layout = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_WORKGROUP_MEMORY_EXPLICIT_LAYOUT_FEATURES_KHR, .pNext = &index8};
    VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT divisor_has = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_EXT, .pNext = &group_layout};
    VkPhysicalDeviceVulkan13Features v13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .pNext = &divisor_has};
    VkPhysicalDeviceVulkan12Features v12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &v13};
    VkPhysicalDeviceVulkan11Features v11 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = &v12};
    VkPhysicalDeviceFeatures2 has = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &v11};
    vkGetPhysicalDeviceFeatures2(physical, &has);
    nx2_log("[vk] the device has: dynamic rendering %u, vertex input said at each draw %u, blend said at each draw %u %u %u, indices of one byte %u, borders of any color %u, "
            "robust buffers %u, BC %u, ASTC %u\n",
            (u64)v13.dynamicRendering, (u64)vertex_input.vertexInputDynamicState, (u64)dynamic3.extendedDynamicState3ColorBlendEnable,
            (u64)dynamic3.extendedDynamicState3ColorBlendEquation, (u64)dynamic3.extendedDynamicState3ColorWriteMask, (u64)index8.indexTypeUint8,
            (u64)borders.customBorderColors, (u64)has.features.robustBufferAccess, (u64)has.features.textureCompressionBC, (u64)has.features.textureCompressionASTC_LDR);
    custom_borders = borders.customBorderColors;
    {  // (only what is used is asked for)
        const VkPhysicalDeviceExtendedDynamicState3FeaturesEXT d3 = dynamic3;
        memset((u8 *)&dynamic3 + offsetof(VkPhysicalDeviceExtendedDynamicState3FeaturesEXT, extendedDynamicState3TessellationDomainOrigin), 0,
               sizeof dynamic3 - offsetof(VkPhysicalDeviceExtendedDynamicState3FeaturesEXT, extendedDynamicState3TessellationDomainOrigin));
        dynamic3.extendedDynamicState3ColorBlendEnable = d3.extendedDynamicState3ColorBlendEnable;
        dynamic3.extendedDynamicState3ColorBlendEquation = d3.extendedDynamicState3ColorBlendEquation;
        dynamic3.extendedDynamicState3ColorWriteMask = d3.extendedDynamicState3ColorWriteMask;
        depth_clamps = d3.extendedDynamicState3DepthClampEnable && has.features.depthClamp;
        dynamic3.extendedDynamicState3DepthClampEnable = depth_clamps;
        divisors = divisor_has.vertexAttributeInstanceRateDivisor != 0;
        divisor_has.vertexAttributeInstanceRateZeroDivisor = 0;
        const VkPhysicalDeviceFeatures f = has.features;
        memset(&has.features, 0, sizeof has.features);
        has.features.robustBufferAccess = f.robustBufferAccess, has.features.textureCompressionBC = f.textureCompressionBC;
        has.features.textureCompressionASTC_LDR = f.textureCompressionASTC_LDR, has.features.independentBlend = f.independentBlend;
        has.features.imageCubeArray = f.imageCubeArray, has.features.samplerAnisotropy = f.samplerAnisotropy, has.features.depthClamp = f.depthClamp;
        has.features.depthBiasClamp = f.depthBiasClamp, has.features.fragmentStoresAndAtomics = f.fragmentStoresAndAtomics;
        const VkBool32 rendering_ = v13.dynamicRendering, demote_ = v13.shaderDemoteToHelperInvocation;
        memset((u8 *)&v13 + offsetof(VkPhysicalDeviceVulkan13Features, robustImageAccess), 0, sizeof v13 - offsetof(VkPhysicalDeviceVulkan13Features, robustImageAccess));
        v13.dynamicRendering = rendering_;
        v13.shaderDemoteToHelperInvocation = demote_, v13.subgroupSizeControl = 0;
        has.features.shaderInt16 = f.shaderInt16, has.features.shaderInt64 = f.shaderInt64, has.features.vertexPipelineStoresAndAtomics = f.vertexPipelineStoresAndAtomics;
        has.features.shaderImageGatherExtended = f.shaderImageGatherExtended, has.features.shaderClipDistance = f.shaderClipDistance, has.features.shaderCullDistance = f.shaderCullDistance;
        has.features.shaderStorageImageReadWithoutFormat = f.shaderStorageImageReadWithoutFormat, has.features.shaderStorageImageWriteWithoutFormat = f.shaderStorageImageWriteWithoutFormat;
        has.features.dualSrcBlend = f.dualSrcBlend, has.features.depthBounds = f.depthBounds, bounds_have = (int)f.depthBounds, has.features.sampleRateShading = f.sampleRateShading, has.features.largePoints = f.largePoints, has.features.occlusionQueryPrecise = f.occlusionQueryPrecise;
        {
            const VkPhysicalDeviceVulkan11Features a = v11;
            memset((u8 *)&v11 + offsetof(VkPhysicalDeviceVulkan11Features, storageBuffer16BitAccess), 0, sizeof v11 - offsetof(VkPhysicalDeviceVulkan11Features, storageBuffer16BitAccess));
            v11.storageBuffer16BitAccess = a.storageBuffer16BitAccess, v11.uniformAndStorageBuffer16BitAccess = a.uniformAndStorageBuffer16BitAccess, v11.shaderDrawParameters = a.shaderDrawParameters;
            const VkPhysicalDeviceVulkan12Features b = v12;
            memset((u8 *)&v12 + offsetof(VkPhysicalDeviceVulkan12Features, samplerMirrorClampToEdge), 0, sizeof v12 - offsetof(VkPhysicalDeviceVulkan12Features, samplerMirrorClampToEdge));
            v12.samplerMirrorClampToEdge = b.samplerMirrorClampToEdge, v12.storageBuffer8BitAccess = b.storageBuffer8BitAccess, v12.uniformAndStorageBuffer8BitAccess = b.uniformAndStorageBuffer8BitAccess;
            v12.shaderFloat16 = b.shaderFloat16, v12.shaderInt8 = b.shaderInt8, v12.shaderOutputLayer = b.shaderOutputLayer, v12.shaderOutputViewportIndex = b.shaderOutputViewportIndex;
            v12.samplerFilterMinmax = b.samplerFilterMinmax, reductions = (int)b.samplerFilterMinmax, v12.hostQueryReset = b.hostQueryReset, v12.timelineSemaphore = b.timelineSemaphore, v12.uniformBufferStandardLayout = b.uniformBufferStandardLayout, v12.scalarBlockLayout = b.scalarBlockLayout;
            const VkBool32 layout_ = group_layout.workgroupMemoryExplicitLayout;
            group_layout.workgroupMemoryExplicitLayoutScalarBlockLayout = 0;
            VkPhysicalDeviceVulkan12Properties p12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
            VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &p12};
            vkGetPhysicalDeviceProperties2(physical, &props);
            spv_host = (Nx2SpirvHost){.int8 = (int)b.shaderInt8, .int16 = (int)f.shaderInt16, .int64 = (int)f.shaderInt64, .float16 = (int)b.shaderFloat16, .float64 = 0,
                                      .storage8 = (int)(b.storageBuffer8BitAccess && b.uniformAndStorageBuffer8BitAccess), .storage16 = (int)(a.storageBuffer16BitAccess && a.uniformAndStorageBuffer16BitAccess),
                                      .workgroup_layout = (int)layout_, .layer = (int)(b.shaderOutputLayer && b.shaderOutputViewportIndex), .typeless_loads = (int)f.shaderStorageImageReadWithoutFormat,
                                      .flush16 = (int)p12.shaderDenormFlushToZeroFloat16, .flush32 = (int)p12.shaderDenormFlushToZeroFloat32, .keep16 = (int)p12.shaderDenormPreserveFloat16,
                                      .keep32 = (int)p12.shaderDenormPreserveFloat32, .ssbo_alignment = (unsigned)props.properties.limits.minStorageBufferOffsetAlignment};
            spirv_here = nx2_spirv_make != NULL && a.shaderDrawParameters && demote_;
            nx2_log("[vk] programs are made of the game's own shaders here: %s (numbers of 16 bits %u, of 64 %u; small ones flushed %u, kept %u; storage begins at multiples of %u)\n", spirv_here ? "yes" : "NO",
                    (u64)spv_host.int16, (u64)spv_host.int64, (u64)spv_host.flush32, (u64)spv_host.keep32, (u64)spv_host.ssbo_alignment);
        }
    }
    const float priority = 1.0f;
    const VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &priority};
    const char *device_extensions[] = {"VK_KHR_swapchain", "VK_KHR_push_descriptor", "VK_EXT_vertex_input_dynamic_state", "VK_EXT_extended_dynamic_state2",
                                       "VK_EXT_extended_dynamic_state3", "VK_EXT_index_type_uint8", "VK_EXT_custom_border_color", "VK_KHR_workgroup_memory_explicit_layout", "VK_EXT_external_memory_host", "VK_EXT_vertex_attribute_divisor"};
    // (one the driver hasn't is left out, and said: asked for, no device would be made at all)
    static VkExtensionProperties there[512];
    u32 nthere = 512, kept = 0;
    vkEnumerateDeviceExtensionProperties(physical, NULL, &nthere, there);
    for (u32 k = 0; k < sizeof device_extensions / sizeof *device_extensions; k++) {
        u32 at = 0;
        while (at < nthere && strcmp(there[at].extensionName, device_extensions[k])) at++;
        if (at < nthere) device_extensions[kept++] = device_extensions[k];
        else nx2_log("[vk] the driver LACKS %s\n", (u64)device_extensions[k]);
    }
    const VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &has, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci,
                                    .enabledExtensionCount = kept, .ppEnabledExtensionNames = device_extensions};
    CHECK("vkCreateDevice", vkCreateDevice(physical, &dci, NULL, &device));
    vkGetDeviceQueue(device, 0, 0, &queue);
    push_descriptors = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(device, "vkCmdPushDescriptorSetKHR");
    set_vertex_input = (PFN_vkCmdSetVertexInputEXT)vkGetDeviceProcAddr(device, "vkCmdSetVertexInputEXT");
    set_blend_enable = (PFN_vkCmdSetColorBlendEnableEXT)vkGetDeviceProcAddr(device, "vkCmdSetColorBlendEnableEXT");
    set_blend_equation = (PFN_vkCmdSetColorBlendEquationEXT)vkGetDeviceProcAddr(device, "vkCmdSetColorBlendEquationEXT");
    set_write_mask = (PFN_vkCmdSetColorWriteMaskEXT)vkGetDeviceProcAddr(device, "vkCmdSetColorWriteMaskEXT");
    set_depth_clamp = (PFN_vkCmdSetDepthClampEnableEXT)vkGetDeviceProcAddr(device, "vkCmdSetDepthClampEnableEXT");
    depth_clamps = depth_clamps && set_depth_clamp;
    if (!push_descriptors || !set_vertex_input || !set_blend_enable || !set_blend_equation || !set_write_mask)
        nx2_log("[vk] the driver LACKS a function the port draws with (%p %p %p %p %p)\n", (u64)push_descriptors, (u64)set_vertex_input, (u64)set_blend_enable,
                (u64)set_blend_equation, (u64)set_write_mask);

    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps);
    VkSurfaceFormatKHR formats[8];
    u32 nformats = 8;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &nformats, formats);
    chain_extent = caps.currentExtent, chain_format = formats[0].format;
    const VkSwapchainCreateInfoKHR swci = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = surface, .minImageCount = 3, .imageFormat = chain_format,
                                           .imageColorSpace = formats[0].colorSpace, .imageExtent = chain_extent, .imageArrayLayers = 1,
                                           .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
                                           .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
                                           .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE};
    CHECK("vkCreateSwapchainKHR", vkCreateSwapchainKHR(device, &swci, NULL, &swapchain));
    chain_count = 8;
    vkGetSwapchainImagesKHR(device, swapchain, &chain_count, chain_images);
    nx2_log("[vk] the screen: %ux%u, format %d, %u pictures in turn; the game's window is %dx%d\n", (u64)chain_extent.width, (u64)chain_extent.height, (s64)chain_format,
            (u64)chain_count, (s64)w, (s64)h);

    const VkCommandPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    CHECK("vkCreateCommandPool", vkCreateCommandPool(device, &pci, NULL, &pool));
    for (u32 k = 0; k < FRAMES; k++) {
        const VkSemaphoreCreateInfo sem = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vkCreateSemaphore(device, &sem, NULL, &frames[k].acquired);
        vkCreateSemaphore(device, &sem, NULL, &frames[k].drawn);
        const VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = STAGE_ROOM, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        CHECK("a buffer for texels on their way", vkCreateBuffer(device, &bci, NULL, &frames[k].stage));
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(device, frames[k].stage, &req);
        const VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                                          .memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
        void *at = NULL;
        CHECK("its memory", vkAllocateMemory(device, &mai, NULL, &frames[k].stage_memory));
        vkBindBufferMemory(device, frames[k].stage, frames[k].stage_memory, 0);
        vkMapMemory(device, frames[k].stage_memory, 0, STAGE_ROOM, 0, &at);
        frames[k].stage_at = at;
    }
    // the port's file of SPIR-V: its rows are read now, a shader's code when a program first asks for it
    spv_file = fopen(pack, "rb");
    u32 head[4] = {0};
    if (!spv_file || fread(head, 4, 4, spv_file) != 4 || head[0] != 0x5632584E /* NX2V */ || head[1] != 1 || head[3] != sizeof *spv_rows) {
        nx2_log("[vk] the shaders as SPIR-V (%s): %s\n", pack, spv_file ? "not a file of this port's" : "not there");
        if (spv_file) fclose(spv_file), spv_file = NULL;
    } else {
        spv_rows = malloc((size_t)head[2] * sizeof *spv_rows);
        if (spv_rows && fread(spv_rows, sizeof *spv_rows, head[2], spv_file) == head[2]) spv_count = head[2];
        shaders = calloc(spv_count ? spv_count : 1, sizeof *shaders);
        nx2_log("[vk] the shaders as SPIR-V (%s): %u of them\n", pack, (u64)spv_count);
    }
    // the window: a texture of the port's, which framebuffer 0 draws into
    frame = 0;
    timeline_make();
    import_start();
    small_start();
    small_turn();
    nx2_log("[vk] the game's memory can be the GPU's as it is: %s (at multiples of %u bytes)\n", import_here ? "yes" : "NO", (u64)import_align);
    commands_begin();
    gpu_begin();
    gl.near = 0, gl.far = 1, gl.front_face = GL_CCW, gl.cull_face = GL_BACK, gl.depth_func = GL_LESS, gl.depth_write = 1;
    for (int k = 0; k < 8; k++) gl.blend[k].src = gl.blend[k].srca = GL_ONE, gl.blend[k].dst = gl.blend[k].dsta = GL_ZERO, gl.blend[k].eq = gl.blend[k].eqa = GL_FUNC_ADD, gl.blend[k].mask = 15;
    for (int k = 0; k < 2; k++) gl.stencil[k].func = GL_ALWAYS, gl.stencil[k].value_mask = gl.stencil[k].write_mask = 255, gl.stencil[k].fail = gl.stencil[k].zfail = gl.stencil[k].zpass = GL_KEEP;
    viewport.w = scissor.w = w, viewport.h = scissor.h = h;
    extern void vk_glGenTextures(GLsizei, GLuint *);
    extern void vk_glBindTexture(GLenum, GLuint);
    extern void vk_glTexStorage2D(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
    vk_glGenTextures(1, &window_tex);
    vk_glBindTexture(GL_TEXTURE_2D, window_tex);
    vk_glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    vk_glBindTexture(GL_TEXTURE_2D, 0);
    state_all_new();
    pipelines_at_start(pack);
    if (spirv_here) work_start(pack);
    nx2_vulkan = 1;
}

// ---------------------------------------------------------------- images and their views
static void image_layout(Image *im, VkImageLayout to) {
    if (im->layout == to) return;
    anything = 1;
    rendering_end();
    const VkImageAspectFlags aspect = im->depth == 2 ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : im->depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    const VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                    .srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                                    .oldLayout = im->layout, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                    .image = im->image, .subresourceRange = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    im->layout = to;
}
static VkImageAspectFlags aspect_of(const Tex *t, int reading) {
    if (!t->kind.depth) return VK_IMAGE_ASPECT_COLOR_BIT;
    if (reading && t->stencil_read && t->kind.depth == 2) return VK_IMAGE_ASPECT_STENCIL_BIT;
    return t->kind.depth == 2 && !reading ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
}
static void tex_views_gone(Tex *t) {
    if (t->view) retire(3, (u64)t->view, 0), t->view = VK_NULL_HANDLE;
    for (int k = 0; k < 6; k++)
        if (t->targets[k].where) retire(3, (u64)t->targets[k].view, 0), t->targets[k].where = 0;
}
static void tex_gone(Tex *t) {
    tex_views_gone(t);
    if (t->sampler) retire(4, (u64)t->sampler, 0), t->sampler = VK_NULL_HANDLE;
    if (t->im && --t->im->refs == 0) {
        retire(2, (u64)t->im->image, (u64)t->im->memory);
        Retired *const last = &frames[frame].retired[frames[frame].nretired - 1];
        last->heap = t->im->heap, last->at = t->im->heap_at, last->size = t->im->heap_size;
        free(t->im);
    }
    memset(t, 0, sizeof *t);
}
static VkComponentSwizzle swizzle_of(u32 gl_name, VkComponentSwizzle same) {
    (void)same;
    return gl_name == GL_RED ? VK_COMPONENT_SWIZZLE_R : gl_name == GL_GREEN ? VK_COMPONENT_SWIZZLE_G : gl_name == GL_BLUE ? VK_COMPONENT_SWIZZLE_B :
           gl_name == GL_ALPHA ? VK_COMPONENT_SWIZZLE_A : gl_name == GL_ZERO ? VK_COMPONENT_SWIZZLE_ZERO : gl_name == GL_ONE ? VK_COMPONENT_SWIZZLE_ONE : same;
}
static VkImageView tex_view(Tex *t) {
    if (t->view || !t->im) return t->view;
    const u32 kind = t->target;
    const VkImageViewType type = t->im->is3d ? VK_IMAGE_VIEW_TYPE_3D : kind == GL_TEXTURE_CUBE_MAP ? VK_IMAGE_VIEW_TYPE_CUBE : kind == GL_TEXTURE_CUBE_MAP_ARRAY ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY :
                                 kind == GL_TEXTURE_2D_ARRAY ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    u32 layers = type == VK_IMAGE_VIEW_TYPE_2D || type == VK_IMAGE_VIEW_TYPE_3D ? 1 : t->layers;
    if (type == VK_IMAGE_VIEW_TYPE_CUBE) layers = 6;
    const VkFormat seen = t->kind.vk == VK_FORMAT_R32_UINT ? VK_FORMAT_R32_SFLOAT : t->kind.vk == VK_FORMAT_R32G32_UINT ? VK_FORMAT_R32G32_SFLOAT : t->kind.vk == VK_FORMAT_R32G32B32A32_UINT ? VK_FORMAT_R32G32B32A32_SFLOAT : t->kind.vk;
    const VkImageViewCreateInfo vci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t->im->image, .viewType = type, .format = seen,
                                       .components = {swizzle_of(t->swizzle[0], VK_COMPONENT_SWIZZLE_R), swizzle_of(t->swizzle[1], VK_COMPONENT_SWIZZLE_G),
                                                      swizzle_of(t->swizzle[2], VK_COMPONENT_SWIZZLE_B), swizzle_of(t->swizzle[3], VK_COMPONENT_SWIZZLE_A)},
                                       .subresourceRange = {aspect_of(t, 1), t->level0, t->levels, t->im->is3d ? 0 : t->layer0, layers}};
    const VkResult r = vkCreateImageView(device, &vci, NULL, &t->view);
    if (r < 0) SAY(20, "[vk] a view of a texture (kind %x, format %d, %u levels from %u, %u layers from %u of %u) isn't made: result %d\n", (u64)kind, (s64)t->kind.vk, (u64)t->levels,
                   (u64)t->level0, (u64)layers, (u64)t->layer0, (u64)t->im->layers, (s64)r);
    return t->view;
}
// one level of one layer (a 3D texture's slice), as a target
static VkImageView tex_target(Tex *t, u32 level, u32 layer) {
    const u32 where = (level | layer << 8) + 1;
    int at = 0;
    for (int k = 0; k < 6; k++) {
        if (t->targets[k].where == where) return t->targets[k].view;
        if (!t->targets[k].where) at = k;
    }
    if (t->targets[at].where) retire(3, (u64)t->targets[at].view, 0);
    const VkImageViewCreateInfo vci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t->im->image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = t->kind.vk,
                                       .subresourceRange = {aspect_of(t, 0), t->level0 + level, 1, t->layer0 + layer, 1}};
    t->targets[at].view = VK_NULL_HANDLE;
    const VkResult r = vkCreateImageView(device, &vci, NULL, &t->targets[at].view);
    if (r < 0) SAY(20, "[vk] a texture's level %u, layer %u isn't to be had as a target (format %d): result %d\n", (u64)level, (u64)layer, (s64)t->kind.vk, (s64)r);
    t->targets[at].where = where;
    return t->targets[at].view;
}
static void storage(u32 target, int levels, u32 internal, int w, int h, int d) {
    Tex *t = &texs[gl.unit_tex[gl.active]];
    Kind kind;
    if (!t->used || t->im) return;
    if (!kind_of(internal, &kind)) {
        SAY(20, "[vk] a texture of OpenGL's format %x, which isn't known here: taken for RGBA8\n", (u64)internal);
        kind_of(GL_RGBA8, &kind);
    }
    Image *im = calloc(1, sizeof *im);
    const int is3d = target == GL_TEXTURE_3D, cube = target == GL_TEXTURE_CUBE_MAP;
    const u32 layers = is3d ? 1 : cube ? 6 : (u32)(d > 0 ? d : 1);
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(physical, kind.vk, &props);
    const int attachable = (props.optimalTilingFeatures & (kind.depth ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)) != 0;
    if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) SAY(20, "[vk] the device can't read textures of format %d (OpenGL's %x)\n", (s64)kind.vk, (u64)internal);
    const VkImageCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                   .flags = (kind.depth ? 0 : VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT) | (!is3d && layers >= 6 && w == h ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0) |
                                            (is3d && kind.bw == 1 ? VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT : 0) | (kind.bw > 1 && !is3d ? VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT : 0),
                                   .imageType = is3d ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D, .format = kind.vk, .extent = {(u32)w, (u32)h, is3d ? (u32)d : 1},
                                   .mipLevels = (u32)levels, .arrayLayers = layers, .samples = VK_SAMPLE_COUNT_1_BIT,
                                   .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                            (attachable ? (kind.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) : 0)};
    VkResult r = vkCreateImage(device, &ici, NULL, &im->image);
    if (r >= 0) {
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(device, im->image, &req);
        r = heap_take(&req, memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), &im->memory, &im->heap_at, &im->heap_size, &im->heap);
        if (r >= 0) r = vkBindImageMemory(device, im->image, im->memory, im->heap_at);
    }
    if (r < 0) {
        SAY(40, "[vk] a texture of %dx%dx%d, %d levels, format %d (OpenGL's %x), kind %x isn't made: result %d\n", (s64)w, (s64)h, (s64)d, (s64)levels, (s64)kind.vk, (u64)internal,
            (u64)target, (s64)r);
        free(im);
        return;
    }
    {
        static u32 images_made;
        im->number = ++images_made;
    }
    im->format = kind.vk, im->w = (u32)w, im->h = (u32)h, im->d = is3d ? (u32)d : 1, im->levels = (u32)levels, im->layers = layers, im->refs = 1, im->is3d = is3d;
    im->depth = kind.depth, im->attachable = attachable, im->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    t->im = im, t->target = target, t->kind = kind, t->level0 = 0, t->levels = (u32)levels, t->layer0 = 0, t->layers = layers;
}

// texels on their way into a texture: in plain rows (bytes 0: by its format), or in compressed blocks
static void texels_give(u32 target, int level, int x, int y, int z, int w, int h, int d, u32 format, u32 type, const void *texels, u32 bytes) {
    Tex *t = &texs[gl.unit_tex[gl.active]];
    if (!t->used || !t->im || !texels) return;
    u32 layer = 0;
    if (target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && target < GL_TEXTURE_CUBE_MAP_POSITIVE_X + 6) layer = target - GL_TEXTURE_CUBE_MAP_POSITIVE_X;
    else if (!t->im->is3d) layer = (u32)z;
    const u32 layers = t->im->is3d || target != t->target || t->target == GL_TEXTURE_2D ? 1 : (u32)d;
    {
        // (Texels that don't lie within the level aren't given: OpenGL refuses them with an error, which nvn2.c has been met with
        // for a texture or two of a game's at every start; Vulkan, told to copy them, loses the device.)
        const u32 l = t->level0 + (u32)level;
        const u32 lw = l < t->im->levels ? (t->im->w >> l ? t->im->w >> l : 1) : 0, lh = l < t->im->levels ? (t->im->h >> l ? t->im->h >> l : 1) : 0;
        const u32 lw_ = (lw + t->kind.bw - 1) / t->kind.bw * t->kind.bw, lh_ = (lh + t->kind.bh - 1) / t->kind.bh * t->kind.bh;
        const u32 ld = t->im->is3d ? (t->im->d >> l ? t->im->d >> l : 1) : 1;
        // (a compressed level is given in whole blocks or to its own edge)
        const int fits = lw && w > 0 && h > 0 && x >= 0 && y >= 0 && (u32)x + (u32)w <= lw_ && (u32)y + (u32)h <= lh_ &&
                         ((u32)x + (u32)w <= lw || (u32)w % t->kind.bw == 0 || (u32)x + (u32)w == lw) && (t->im->is3d ? z >= 0 && (u32)z + (u32)d <= ld : t->layer0 + layer + layers <= t->im->layers);
        u32 gw = (u32)w, gh = (u32)h;
        if (fits && (u32)x + gw > lw) gw = lw - (u32)x;  // (the last block of a row, past the level's edge: Vulkan takes the texels up to the edge)
        if (fits && (u32)y + gh > lh) gh = lh - (u32)y;
        if (!fits) {
            SAY(12, "[vk] texels that don't lie within their level aren't given (%dx%dx%d at %d,%d,%d of level %d, which is %ux%u; format %d, %u layers of %u)\n", (s64)w, (s64)h, (s64)d,
                (s64)x, (s64)y, (s64)z, (s64)level, (u64)lw, (u64)lh, (s64)t->kind.vk, (u64)layers, (u64)t->im->layers);
            return;
        }
        w = (int)gw, h = (int)gh;
    }
    const int row_texels = !bytes && gl.row_length > 0 ? gl.row_length : w;
    const int three = !bytes && format == GL_RGB && type == GL_UNSIGNED_BYTE;
    u64 need = bytes;
    if (!bytes) need = (u64)row_texels * (u64)h * (u64)(t->im->is3d ? d : (int)layers) * (three ? 4 : t->kind.bytes);
    VkDeviceSize at = 0;
    u8 *to = stage_take(need, &at);
    if (!to) {
        SAY(8, "[vk] %u bytes of texels are more than can be on their way at once: left out\n", need);
        return;
    }
    if (three) {
        const u8 *from = texels;
        for (u64 k = 0; k < need / 4; k++) to[4 * k] = from[3 * k], to[4 * k + 1] = from[3 * k + 1], to[4 * k + 2] = from[3 * k + 2], to[4 * k + 3] = 255;
    } else {
        memcpy(to, texels, need);
    }
    image_layout(t->im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const VkBufferImageCopy copy = {.bufferOffset = at, .bufferRowLength = bytes ? 0 : (u32)row_texels,
                                    .imageSubresource = {t->kind.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, t->level0 + (u32)level, t->layer0 + layer, layers},
                                    .imageOffset = {x, y, t->im->is3d ? z : 0}, .imageExtent = {(u32)w, (u32)h, t->im->is3d ? (u32)d : 1}};
    vkCmdCopyBufferToImage(cmd, frames[frame].stage, t->im->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
}

// ---------------------------------------------------------------- OpenGL's functions: textures
void vk_glGenTextures(GLsizei n, GLuint *out) {
    for (int k = 0; k < n; k++) {
        u32 id = 0;
        for (u32 tries = 0; tries < TEXS; tries++, tex_next = tex_next + 1 < TEXS ? tex_next + 1 : 1)
            if (!texs[tex_next].used) {
                id = tex_next;
                break;
            }
        if (id) {
            memset(&texs[id], 0, sizeof texs[id]);
            texs[id].used = 1, texs[id].swizzle[0] = GL_RED, texs[id].swizzle[1] = GL_GREEN, texs[id].swizzle[2] = GL_BLUE, texs[id].swizzle[3] = GL_ALPHA;
            texs[id].min = GL_NEAREST_MIPMAP_LINEAR, texs[id].mag = GL_LINEAR, texs[id].ws = texs[id].wt = texs[id].wr = GL_REPEAT;
        }
        out[k] = id;
    }
}
void vk_glDeleteTextures(GLsizei n, const GLuint *ids) {
    for (int k = 0; k < n; k++) {
        const u32 id = ids[k];
        if (!texture_index(id) || id == window_tex) continue;
        for (int u = 0; u < 32; u++)
            if (gl.unit_tex[u] == id) gl.unit_tex[u] = 0;
        for (u32 f = 1; f < FBS; f++) {
            if (!fbs[f].used) continue;
            for (int c = 0; c < 8; c++)
                if (fbs[f].color[c].tex == id) fbs[f].color[c].tex = 0;
            if (fbs[f].depth.tex == id) fbs[f].depth.tex = 0;
        }
        if (rendering) rendering_end();
        tex_gone(&texs[id]);
    }
}
void vk_glActiveTexture(GLenum unit) { gl.active = (unit - GL_TEXTURE0) & 31; }
void vk_glBindTexture(GLenum target, GLuint id) {
    (void)target;
    gl.unit_tex[gl.active] = texture_index(id);
}
void vk_glTexStorage2D(GLenum target, GLsizei levels, GLenum internal, GLsizei w, GLsizei h) { storage(target, levels, internal, w, h, 1); }
void vk_glTexStorage3D(GLenum target, GLsizei levels, GLenum internal, GLsizei w, GLsizei h, GLsizei d) { storage(target, levels, internal, w, h, d); }
void vk_glTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, const void *texels) {
    texels_give(target, level, x, y, 0, w, h, 1, format, type, texels, 0);
}
void vk_glTexSubImage3D(GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d, GLenum format, GLenum type, const void *texels) {
    texels_give(target, level, x, y, z, w, h, d, format, type, texels, 0);
}
void vk_glCompressedTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLsizei bytes, const void *data) {
    texels_give(target, level, x, y, 0, w, h, 1, format, 0, data, (u32)bytes);
}
void vk_glCompressedTexSubImage3D(GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d, GLenum format, GLsizei bytes, const void *data) {
    texels_give(target, level, x, y, z, w, h, d, format, 0, data, (u32)bytes);
}
void vk_glTexParameteri(GLenum target, GLenum name, GLint value) {
    (void)target;
    Tex *t = &texs[gl.unit_tex[gl.active]];
    if (!t->used) return;
    const u32 v = (u32)value;
    if (name >= GL_TEXTURE_SWIZZLE_R && name <= GL_TEXTURE_SWIZZLE_A) {
        if (t->swizzle[name - GL_TEXTURE_SWIZZLE_R] != v) t->swizzle[name - GL_TEXTURE_SWIZZLE_R] = v, tex_views_gone(t);
        return;
    }
    u32 *what = name == GL_TEXTURE_MIN_FILTER ? &t->min : name == GL_TEXTURE_MAG_FILTER ? &t->mag : name == GL_TEXTURE_WRAP_S ? &t->ws : name == GL_TEXTURE_WRAP_T ? &t->wt :
                name == GL_TEXTURE_WRAP_R ? &t->wr : NULL;
    if (what && *what != v) {
        *what = v;
        if (t->sampler) retire(4, (u64)t->sampler, 0), t->sampler = VK_NULL_HANDLE;
    }
}
void vk_glPixelStorei(GLenum name, GLint value) {
    if (name == GL_UNPACK_ROW_LENGTH) gl.row_length = value;
}
// glTextureViewOES: a texture that is another's texels, seen as another kind or format
void vk_glTextureView(GLuint id, GLenum target, GLuint of, GLenum internal, GLuint level0, GLuint levels, GLuint layer0, GLuint layers) {
    Tex *t = &texs[texture_index(id)], *from = &texs[texture_index(of)];
    Kind kind;
    if (!t->used || !from->used || !from->im || t->im || !kind_of(internal, &kind)) return;
    t->im = from->im, t->im->refs++;
    t->target = target, t->kind = kind, t->level0 = from->level0 + level0, t->levels = levels, t->layer0 = from->layer0 + layer0, t->layers = layers;
}
void vk_glCopyImageSubData(GLuint src, GLenum src_target, GLint src_level, GLint sx, GLint sy, GLint sz, GLuint dst, GLenum dst_target, GLint dst_level, GLint dx, GLint dy,
                           GLint dz, GLsizei w, GLsizei h, GLsizei d) {
    (void)src_target, (void)dst_target;
    Tex *a = &texs[texture_index(src)], *b = &texs[texture_index(dst)];
    if (!a->used || !b->used || !a->im || !b->im) return;
    {
        // (A copy that doesn't lie within both levels isn't done: OpenGL refuses one, and Vulkan, told to do it, loses the device.
        // A level's size is counted in whole blocks for a compressed texture; the box is in the source's texels.)
        const u32 al = a->level0 + (u32)src_level, bl = b->level0 + (u32)dst_level;
        if (al >= a->im->levels || bl >= b->im->levels) return;
        const u32 aw = a->im->w >> al ? a->im->w >> al : 1, ah = a->im->h >> al ? a->im->h >> al : 1, bw = b->im->w >> bl ? b->im->w >> bl : 1, bh = b->im->h >> bl ? b->im->h >> bl : 1;
        const u32 aw_ = (aw + a->kind.bw - 1) / a->kind.bw * a->kind.bw, ah_ = (ah + a->kind.bh - 1) / a->kind.bh * a->kind.bh;
        const u32 bw_ = (bw + b->kind.bw - 1) / b->kind.bw * b->kind.bw, bh_ = (bh + b->kind.bh - 1) / b->kind.bh * b->kind.bh;
        const u32 dw = (u32)w * b->kind.bw / a->kind.bw, dh = (u32)h * b->kind.bh / a->kind.bh;  // (what the box covers of the other texture)
        if (w <= 0 || h <= 0 || sx < 0 || sy < 0 || dx < 0 || dy < 0 || (u32)sx + (u32)w > aw_ || (u32)sy + (u32)h > ah_ || (u32)dx + dw > bw_ || (u32)dy + dh > bh_ ||
            a->kind.bytes != b->kind.bytes) {
            SAY(8, "[vk] a copy between textures that doesn't fit them isn't done (%dx%d at %d,%d of %ux%u, format %d, to %d,%d of %ux%u, format %d)\n", (s64)w, (s64)h, (s64)sx,
                (s64)sy, (u64)aw, (u64)ah, (s64)a->kind.vk, (s64)dx, (s64)dy, (u64)bw, (u64)bh, (s64)b->kind.vk);
            return;
        }
    }
    rendering_end();
    if (a->im == b->im) image_layout(a->im, VK_IMAGE_LAYOUT_GENERAL), memory_barrier(), wrote_memory = 1;
    else {
        if (b->im->layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) memory_barrier();
        image_layout(a->im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL), image_layout(b->im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    }
    anything = 1;
    const VkImageCopy copy = {.srcSubresource = {a->kind.depth ? aspect_of(a, 0) : VK_IMAGE_ASPECT_COLOR_BIT, a->level0 + (u32)src_level, a->im->is3d ? 0 : a->layer0 + (u32)sz, a->im->is3d ? 1 : (u32)d},
                              .srcOffset = {sx, sy, a->im->is3d ? sz : 0},
                              .dstSubresource = {b->kind.depth ? aspect_of(b, 0) : VK_IMAGE_ASPECT_COLOR_BIT, b->level0 + (u32)dst_level, b->im->is3d ? 0 : b->layer0 + (u32)dz, b->im->is3d ? 1 : (u32)d},
                              .dstOffset = {dx, dy, b->im->is3d ? dz : 0},
                              .extent = {(u32)w, (u32)h, a->im->is3d ? (u32)d : 1}};
    vkCmdCopyImage(cmd, a->im->image, a->im->layout, b->im->image, b->im->layout, 1, &copy);
}

// ---------------------------------------------------------------- samplers
static VkFilter filter_of(u32 f) { return f == GL_NEAREST || f == GL_NEAREST_MIPMAP_NEAREST || f == GL_NEAREST_MIPMAP_LINEAR ? VK_FILTER_NEAREST : VK_FILTER_LINEAR; }
static VkSamplerAddressMode wrap_of(u32 w) {
    return w == GL_REPEAT ? VK_SAMPLER_ADDRESS_MODE_REPEAT : w == GL_MIRRORED_REPEAT ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT :
           w == GL_CLAMP_TO_BORDER ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
}
static VkCompareOp compare_of(u32 f) { return f >= GL_NEVER && f <= GL_ALWAYS ? (VkCompareOp)(f - GL_NEVER) : VK_COMPARE_OP_ALWAYS; }
static VkSampler sampler_make(u32 min, u32 mag, u32 ws, u32 wt, u32 wr, float lod_min, float lod_max, u32 compare, u32 func, const float *border, float bias, float anisotropy, u32 reduction) {
    const int mips = min != GL_NEAREST && min != GL_LINEAR;
    VkSamplerCustomBorderColorCreateInfoEXT custom = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT, .format = VK_FORMAT_UNDEFINED};
    int plain = !border || !custom_borders;
    if (border) {
        memcpy(custom.customBorderColor.float32, border, 16);
        if (border[0] == 0 && border[1] == 0 && border[2] == 0 && (border[3] == 0 || border[3] == 1)) plain = 1;
    }
    VkSamplerReductionModeCreateInfo reduced = {.sType = VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO, .pNext = plain ? NULL : &custom,
                                                .reductionMode = reduction == 1 ? VK_SAMPLER_REDUCTION_MODE_MIN : VK_SAMPLER_REDUCTION_MODE_MAX};
    const int reduces = reduction && reductions && compare != GL_COMPARE_REF_TO_TEXTURE;
    const VkSamplerCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .pNext = reduces ? (const void *)&reduced : plain ? NULL : &custom, .mipLodBias = bias > 15.0f ? 15.0f : bias < -15.0f ? -15.0f : bias,
                                     .anisotropyEnable = !reduces && anisotropy > 1.0f && compare != GL_COMPARE_REF_TO_TEXTURE && filter_of(min) == VK_FILTER_LINEAR, .maxAnisotropy = anisotropy > 16.0f ? 16.0f : anisotropy > 1.0f ? anisotropy : 1.0f, .magFilter = filter_of(mag), .minFilter = filter_of(min),
                                     .mipmapMode = min == GL_NEAREST_MIPMAP_LINEAR || min == GL_LINEAR_MIPMAP_LINEAR ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST,
                                     .addressModeU = wrap_of(ws), .addressModeV = wrap_of(wt), .addressModeW = wrap_of(wr), .compareEnable = compare == GL_COMPARE_REF_TO_TEXTURE,
                                     .compareOp = compare_of(func), .minLod = mips ? lod_min : 0, .maxLod = mips ? lod_max : 0.25f,
                                     .borderColor = !plain ? VK_BORDER_COLOR_FLOAT_CUSTOM_EXT : border && border[3] == 1 ? VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK :
                                                    VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK};
    VkSampler s = VK_NULL_HANDLE;
    CHECK("a sampler", vkCreateSampler(device, &sci, NULL, &s));
    return s;
}
void vk_glGenSamplers(GLsizei n, GLuint *out) {
    for (int k = 0; k < n; k++) {
        out[k] = 0;
        for (u32 id = 1; id < SAMPS; id++)
            if (!samps[id].used) {
                memset(&samps[id], 0, sizeof samps[id]);
                samps[id].used = 1, samps[id].min = GL_NEAREST_MIPMAP_LINEAR, samps[id].mag = GL_LINEAR, samps[id].ws = samps[id].wt = samps[id].wr = GL_REPEAT;
                samps[id].lod_min = -1000, samps[id].lod_max = 1000, samps[id].func = GL_LEQUAL;
                out[k] = id;
                break;
            }
    }
}
static void samp_changed(Samp *s) {
    if (s->vk) retire(4, (u64)s->vk, 0), s->vk = VK_NULL_HANDLE;
}
void vk_glSamplerParameteri(GLuint id, GLenum name, GLint value) {
    Samp *s = &samps[id < SAMPS ? id : 0];
    if (!s->used) return;
    u32 *what = name == GL_TEXTURE_MIN_FILTER ? &s->min : name == GL_TEXTURE_MAG_FILTER ? &s->mag : name == GL_TEXTURE_WRAP_S ? &s->ws : name == GL_TEXTURE_WRAP_T ? &s->wt :
                name == GL_TEXTURE_WRAP_R ? &s->wr : name == GL_TEXTURE_COMPARE_MODE ? &s->compare : name == GL_TEXTURE_COMPARE_FUNC ? &s->func : NULL;
    if (what) *what = (u32)value, samp_changed(s);
}
void vk_glSamplerParameterf(GLuint id, GLenum name, GLfloat value) {
    Samp *s = &samps[id < SAMPS ? id : 0];
    if (!s->used) return;
    if (name == GL_TEXTURE_MIN_LOD) s->lod_min = value, samp_changed(s);
    else if (name == GL_TEXTURE_MAX_LOD) s->lod_max = value, samp_changed(s);
}
void vk_glSamplerParameterfv(GLuint id, GLenum name, const GLfloat *value) {
    Samp *s = &samps[id < SAMPS ? id : 0];
    if (s->used && name == GL_TEXTURE_BORDER_COLOR) memcpy(s->border, value, 16), samp_changed(s);
}
void vk_glBindSampler(GLuint unit, GLuint id) { gl.unit_samp[unit & 31] = id < SAMPS && samps[id].used ? id : 0; }

// ---------------------------------------------------------------- buffers
void vk_glGenBuffers(GLsizei n, GLuint *out) {
    for (int k = 0; k < n; k++) {
        u32 id = 0;
        for (u32 tries = 0; tries < BUFS; tries++, buf_next = buf_next + 1 < BUFS ? buf_next + 1 : 1)
            if (!bufs[buf_next].used) {
                id = buf_next;
                break;
            }
        if (id) memset(&bufs[id], 0, sizeof bufs[id]), bufs[id].used = 1;
        out[k] = id;
    }
}
void vk_glDeleteBuffers(GLsizei n, const GLuint *ids) {
    for (int k = 0; k < n; k++) {
        const u32 id = ids[k];
        if (!id || id >= BUFS || !bufs[id].used) continue;
        piece_give(bufs[id].piece);
        memset(&bufs[id], 0, sizeof bufs[id]);
    }
}
static u32 *bound_buffer(GLenum target) {
    return target == GL_ARRAY_BUFFER ? &gl.array_buffer : target == GL_ELEMENT_ARRAY_BUFFER ? &gl.element_buffer : target == GL_UNIFORM_BUFFER ? &gl.uniform_buffer : &gl.storage_buffer;
}
void vk_glBindBuffer(GLenum target, GLuint id) { *bound_buffer(target) = id < BUFS && bufs[id].used ? id : 0; }
// (A buffer that draws already recorded may read is given new memory before it is written, and the old is left for those draws:
// they haven't been run yet. One whose draws read only what lies before the bytes written, as a buffer filled a piece at a time
// is, is written where it is.)
static void buffer_fresh(Buf *b, u32 keep) {
    const Piece was = b->piece;
    b->piece = piece_take(b->size);
    if (!b->piece.size) SAY(8, "[vk] no memory for a buffer of %u bytes\n", (u64)b->size);
    if (b->piece.size && was.size && keep) memcpy(buf_at(b), blocks[was.block].at + was.at, keep < b->size ? keep : b->size);
    piece_give(was);
    b->read_top = 0;
}
void vk_glBufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage) {
    (void)usage;
    Buf *b = &bufs[*bound_buffer(target)];
    if (!b->used) return;
    const int in_use = b->read_top && serial - b->read_serial < FRAMES;
    if (!b->piece.size || (1ull << b->piece.size) < (u64)size || in_use) {
        b->size = (u32)size;
        buffer_fresh(b, 0);
    }
    b->size = (u32)size, b->read_top = 0;
    if (data && b->piece.size) memcpy(buf_at(b), data, (size_t)size);
}
void vk_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void *data) {
    Buf *b = &bufs[*bound_buffer(target)];
    if (!b->used || !b->piece.size || (u64)offset + (u64)size > b->size) return;
    if ((u32)offset < b->read_top && serial - b->read_serial < FRAMES) buffer_fresh(b, b->size);
    if (b->piece.size) memcpy(buf_at(b) + offset, data, (size_t)size);
}
void vk_glBindBufferRange(GLenum target, GLuint index, GLuint id, GLintptr offset, GLsizeiptr size) {
    if (target == GL_UNIFORM_BUFFER && index < 40) gl.ubo[index].buffer = id, gl.ubo[index].offset = (u32)offset, gl.ubo[index].size = (u32)size, gl.uniform_buffer = id;
    else if (target == GL_SHADER_STORAGE_BUFFER && index < 16) gl.ssbo[index].buffer = id, gl.ssbo[index].offset = (u32)offset, gl.ssbo[index].size = (u32)size, gl.storage_buffer = id;
}
void vk_glBindBufferBase(GLenum target, GLuint index, GLuint id) { vk_glBindBufferRange(target, index, id, 0, id < BUFS ? bufs[id].size : 0); }
// a buffer as a draw is recorded with it: which of Vulkan's, and where in it
static VkBuffer buffer_read(u32 id, u32 top, VkDeviceSize *at) {
    Buf *b = &bufs[id < BUFS ? id : 0];
    if (b->used && b->own) {
        *at = 0;
        return b->own;
    }
    if (!b->used || !b->piece.size) return VK_NULL_HANDLE;
    if (top > b->read_top || b->read_serial != serial) b->read_top = top > b->read_top ? top : b->read_top;
    b->read_serial = serial;
    *at = b->piece.at;
    return blocks[b->piece.block].buffer;
}

// ---------------------------------------------------------------- vertex attributes
void vk_glGenVertexArrays(GLsizei n, GLuint *out) {
    for (int k = 0; k < n; k++) out[k] = 1;
}
void vk_glBindVertexArray(GLuint id) { (void)id; }
void vk_glEnableVertexAttribArray(GLuint k) {
    if (k < 16) gl.attrib[k].on = 1;
}
void vk_glDisableVertexAttribArray(GLuint k) {
    if (k < 16) gl.attrib[k].on = 0;
}
void vk_glVertexAttribPointer(GLuint k, GLint parts, GLenum type, GLboolean norm, GLsizei stride, const void *offset) {
    if (k >= 16) return;
    gl.attrib[k].parts = parts, gl.attrib[k].type = type, gl.attrib[k].norm = norm, gl.attrib[k].whole = 0, gl.attrib[k].stride = (u32)stride, gl.attrib[k].offset = (u64)offset;
    gl.attrib[k].buffer = gl.array_buffer;
}
void vk_glVertexAttribIPointer(GLuint k, GLint parts, GLenum type, GLsizei stride, const void *offset) {
    if (k >= 16) return;
    gl.attrib[k].parts = parts, gl.attrib[k].type = type, gl.attrib[k].norm = 0, gl.attrib[k].whole = 1, gl.attrib[k].stride = (u32)stride, gl.attrib[k].offset = (u64)offset;
    gl.attrib[k].buffer = gl.array_buffer;
}
void vk_glVertexAttribDivisor(GLuint k, GLuint divisor) {
    if (k < 16) gl.attrib[k].divisor = divisor;
}
void vk_glVertexAttribI4ui(GLuint k, GLuint x, GLuint y, GLuint z, GLuint w) { (void)k, (void)x, (void)y, (void)z, (void)w; }  // (an attribute left out reads zeros: see the draw)
// what an attribute is to Vulkan, and how the shader is to take it (0 a float's bits, 1 an unsigned whole number, 2 a signed one)
static VkFormat attrib_whole(int parts, u32 type, int *how) {
    const int n = parts < 1 ? 0 : parts > 4 ? 3 : parts - 1, sign = type == GL_BYTE || type == GL_SHORT || type == GL_INT || type == GL_INT_2_10_10_10_REV;
    *how = sign ? 2 : 1;
    switch (type) {
    case GL_UNSIGNED_BYTE:
    case GL_BYTE: return (VkFormat[]){VK_FORMAT_R8_UINT, VK_FORMAT_R8G8_UINT, VK_FORMAT_R8G8B8_UINT, VK_FORMAT_R8G8B8A8_UINT}[n] + sign;
    case GL_UNSIGNED_SHORT:
    case GL_SHORT: return (VkFormat[]){VK_FORMAT_R16_UINT, VK_FORMAT_R16G16_UINT, VK_FORMAT_R16G16B16_UINT, VK_FORMAT_R16G16B16A16_UINT}[n] + sign;
    case GL_UNSIGNED_INT_2_10_10_10_REV:
    case GL_INT_2_10_10_10_REV: return VK_FORMAT_A2B10G10R10_UINT_PACK32 + sign;
    default: return (VkFormat[]){VK_FORMAT_R32_UINT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32A32_UINT}[n] + sign;
    }
}
static VkFormat attrib_format(int parts, u32 type, int norm, int whole, int *how) {
    const int n = parts < 1 ? 0 : parts > 4 ? 3 : parts - 1;
    *how = 0;
    switch (type) {
    case GL_FLOAT: return (VkFormat[]){VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT}[n];
    case GL_HALF_FLOAT: return (VkFormat[]){VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16G16B16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT}[n];
    case GL_UNSIGNED_INT:
    case GL_INT:  // (whole numbers of 32 bits: given as floats of the same bits, which is what the shader's registers hold)
        return (VkFormat[]){VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT}[n];
    case GL_UNSIGNED_BYTE:
        if (whole) *how = 1;
        return (VkFormat)((whole ? VK_FORMAT_R8_USCALED : norm ? VK_FORMAT_R8_UNORM : VK_FORMAT_R8_USCALED) + 7 * n + (n == 3 ? 7 : 0));  // (blue, green, red have seven numbers before those of four parts)
    case GL_BYTE:
        if (whole) *how = 2;
        return (VkFormat)((whole ? VK_FORMAT_R8_SSCALED : norm ? VK_FORMAT_R8_SNORM : VK_FORMAT_R8_SSCALED) + 7 * n + (n == 3 ? 7 : 0));
    case GL_UNSIGNED_SHORT:
        if (whole) *how = 1;
        return (VkFormat)((whole ? VK_FORMAT_R16_USCALED : norm ? VK_FORMAT_R16_UNORM : VK_FORMAT_R16_USCALED) + 7 * n);
    case GL_SHORT:
        if (whole) *how = 2;
        return (VkFormat)((whole ? VK_FORMAT_R16_SSCALED : norm ? VK_FORMAT_R16_SNORM : VK_FORMAT_R16_SSCALED) + 7 * n);
    case GL_UNSIGNED_INT_2_10_10_10_REV:
        if (whole) *how = 1;
        return whole ? VK_FORMAT_A2B10G10R10_USCALED_PACK32 : norm ? VK_FORMAT_A2B10G10R10_UNORM_PACK32 : VK_FORMAT_A2B10G10R10_USCALED_PACK32;
    case GL_INT_2_10_10_10_REV:
        if (whole) *how = 2;
        return whole ? VK_FORMAT_A2B10G10R10_SSCALED_PACK32 : norm ? VK_FORMAT_A2B10G10R10_SNORM_PACK32 : VK_FORMAT_A2B10G10R10_SSCALED_PACK32;
    }
    return VK_FORMAT_R32G32B32A32_SFLOAT;
}

// ---------------------------------------------------------------- framebuffers
void vk_glGenFramebuffers(GLsizei n, GLuint *out) {
    for (int k = 0; k < n; k++) {
        u32 id = 0;
        for (u32 tries = 0; tries < FBS; tries++, fb_next = fb_next + 1 < FBS ? fb_next + 1 : 1)
            if (!fbs[fb_next].used) {
                id = fb_next;
                break;
            }
        if (id) memset(&fbs[id], 0, sizeof fbs[id]), fbs[id].used = 1, fbs[id].draws = 1;
        out[k] = id;
    }
}
void vk_glDeleteFramebuffers(GLsizei n, const GLuint *ids) {
    for (int k = 0; k < n; k++) {
        const u32 id = ids[k];
        if (!id || id >= FBS) continue;
        if (rendering && rendering_fbo == id) rendering_end();
        if (gl.fb_draw == id) gl.fb_draw = 0;
        if (gl.fb_read == id) gl.fb_read = 0;
        fbs[id].used = 0;
    }
}
void vk_glBindFramebuffer(GLenum target, GLuint id) {
    if (id >= FBS || (id && !fbs[id].used)) id = 0;
    if (target != GL_READ_FRAMEBUFFER) gl.fb_draw = id;
    if (target != GL_DRAW_FRAMEBUFFER) gl.fb_read = id;
}
static void attach(u32 point, u32 tex, u32 level, u32 layer) {
    Fb *f = &fbs[gl.fb_draw];
    if (!gl.fb_draw) return;
    if (rendering && rendering_fbo == gl.fb_draw) rendering_end();
    if (point >= GL_COLOR_ATTACHMENT0 && point < GL_COLOR_ATTACHMENT0 + 8) f->color[point - GL_COLOR_ATTACHMENT0].tex = texture_index(tex), f->color[point - GL_COLOR_ATTACHMENT0].level = level, f->color[point - GL_COLOR_ATTACHMENT0].layer = layer;
    else if (point == GL_DEPTH_ATTACHMENT || point == GL_DEPTH_STENCIL_ATTACHMENT) f->depth.tex = texture_index(tex), f->depth.level = level, f->depth.layer = layer, f->stencil = point == GL_DEPTH_STENCIL_ATTACHMENT;
}
void vk_glFramebufferTexture2D(GLenum target, GLenum point, GLenum kind, GLuint tex, GLint level) {
    (void)target;
    attach(point, tex, (u32)level, kind >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && kind < GL_TEXTURE_CUBE_MAP_POSITIVE_X + 6 ? kind - GL_TEXTURE_CUBE_MAP_POSITIVE_X : 0);
}
void vk_glFramebufferTextureLayer(GLenum target, GLenum point, GLuint tex, GLint level, GLint layer) {
    (void)target;
    attach(point, tex, (u32)level, (u32)layer);
}
void vk_glDrawBuffers(GLsizei n, const GLenum *which) {
    Fb *f = &fbs[gl.fb_draw];
    if (!gl.fb_draw) return;
    f->draws = 0;
    for (int k = 0; k < n && k < 8; k++)
        if (which[k] != GL_NONE) f->draws |= 1u << k;
}
void vk_glReadBuffer(GLenum which) { (void)which; }
GLenum vk_glCheckFramebufferStatus(GLenum target) {
    (void)target;
    return GL_FRAMEBUFFER_COMPLETE;
}
// the targets of a framebuffer, as Vulkan is told of them when drawing into it begins
typedef struct {
    u32 n, w, h;
    VkFormat color[8], depth;
    int stencil;
    VkImageView color_view[8], depth_view;
    Image *color_image[8], *depth_image;
} Targets;
static void targets_of(u32 id, Targets *out) {
    memset(out, 0, sizeof *out);
    if (!id) {
        Tex *t = &texs[window_tex];
        out->n = 1, out->w = t->im->w, out->h = t->im->h, out->color[0] = t->kind.vk, out->color_view[0] = tex_target(t, 0, 0), out->color_image[0] = t->im;
        return;
    }
    const Fb *f = &fbs[id];
    if (f->none) {  // (no target at all: a draw that only writes into storage)
        out->w = out->h = 4096;
        return;
    }
    for (u32 k = 0; k < 8; k++) {
        Tex *t = &texs[f->color[k].tex];
        if (!f->color[k].tex || !t->used || !t->im || !t->im->attachable || !(f->draws >> k & 1)) continue;
        const u32 level = f->color[k].level < t->levels ? f->color[k].level : t->levels - 1;
        out->n = k + 1, out->color[k] = t->kind.vk, out->color_view[k] = tex_target(t, level, f->color[k].layer), out->color_image[k] = t->im;
        out->w = t->im->w >> (t->level0 + level) ? t->im->w >> (t->level0 + level) : 1, out->h = t->im->h >> (t->level0 + level) ? t->im->h >> (t->level0 + level) : 1;
    }
    Tex *d = &texs[f->depth.tex];
    if (f->depth.tex && d->used && d->im && d->im->attachable && d->kind.depth) {
        out->depth = d->kind.vk, out->stencil = d->kind.depth == 2, out->depth_view = tex_target(d, f->depth.level, f->depth.layer), out->depth_image = d->im;
        if (!out->w) out->w = d->im->w >> f->depth.level ? d->im->w >> f->depth.level : 1, out->h = d->im->h >> f->depth.level ? d->im->h >> f->depth.level : 1;
    }
}
// (a texture a draw reads that is also one of its targets, another level of it as a rule: it is kept in the layout that is good for both, and
// what was drawn into it before is waited for)
static int reads_targets;
static VkImageLayout target_layout(const Image *im, VkImageLayout plain) { return reads_targets && im->layout == VK_IMAGE_LAYOUT_GENERAL ? VK_IMAGE_LAYOUT_GENERAL : plain; }
static int rendering_begin(const Targets *t) {
    if (rendering && rendering_fbo == gl.fb_draw) return 1;
    rendering_end();
    if (!t->w || !t->h) return 0;
    for (u32 k = 0; k < t->n; k++)
        if (t->color_image[k]) image_layout(t->color_image[k], target_layout(t->color_image[k], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL));
    if (t->depth_image) image_layout(t->depth_image, target_layout(t->depth_image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL));
    if (reads_targets) wrote_memory = 1;
    VkRenderingAttachmentInfo colors[8];
    for (u32 k = 0; k < t->n; k++)
        colors[k] = (VkRenderingAttachmentInfo){.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = t->color_view[k], .imageLayout = t->color_image[k] ? t->color_image[k]->layout : VK_IMAGE_LAYOUT_UNDEFINED,
                                                .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    const VkRenderingAttachmentInfo depth = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = t->depth_view, .imageLayout = t->depth_image ? t->depth_image->layout : VK_IMAGE_LAYOUT_UNDEFINED,
                                             .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    const VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {t->w, t->h}}, .layerCount = 1, .colorAttachmentCount = t->n, .pColorAttachments = colors,
                                .pDepthAttachment = t->depth_view ? &depth : NULL, .pStencilAttachment = t->depth_view && t->stencil ? &depth : NULL};
    memory_settled();
    anything = 1;
    vkCmdBeginRendering(cmd, &ri);
    rendering = 1, rendering_fbo = gl.fb_draw, rendering_w = t->w, rendering_h = t->h;
    return 1;
}
static void clear(u32 aspect, u32 index, const VkClearValue *value) {
    Targets t;
    targets_of(gl.fb_draw, &t);
    if (aspect == VK_IMAGE_ASPECT_COLOR_BIT ? index >= t.n || !t.color_view[index] : !t.depth_view) return;
    if (aspect & VK_IMAGE_ASPECT_STENCIL_BIT && !t.stencil) aspect &= ~(u32)VK_IMAGE_ASPECT_STENCIL_BIT;
    if (!aspect || !rendering_begin(&t)) return;
    VkClearRect rect = {{{0, 0}, {t.w, t.h}}, 0, 1};
    if (gl.scissor_on) {
        int x0 = scissor.x < 0 ? 0 : scissor.x, y0 = scissor.y < 0 ? 0 : scissor.y, x1 = scissor.x + scissor.w, y1 = scissor.y + scissor.h;
        if (x1 > (int)t.w) x1 = (int)t.w;
        if (y1 > (int)t.h) y1 = (int)t.h;
        if (x1 <= x0 || y1 <= y0) return;
        rect.rect = (VkRect2D){{x0, y0}, {(u32)(x1 - x0), (u32)(y1 - y0)}};
    }
    const VkClearAttachment what = {aspect, index, *value};
    vkCmdClearAttachments(cmd, 1, &what, 1, &rect);
}
void vk_glClearBufferfv(GLenum buffer, GLint index, const GLfloat *value) {
    VkClearValue v;
    if (buffer == GL_COLOR) {
        memcpy(v.color.float32, value, 16);
        clear(VK_IMAGE_ASPECT_COLOR_BIT, (u32)index, &v);
    } else if (buffer == GL_DEPTH) {
        v.depthStencil = (VkClearDepthStencilValue){value[0], 0};
        clear(VK_IMAGE_ASPECT_DEPTH_BIT, 0, &v);
    }
}
void vk_glClearBufferiv(GLenum buffer, GLint index, const GLint *value) {
    VkClearValue v;
    if (buffer == GL_STENCIL) {
        v.depthStencil = (VkClearDepthStencilValue){0, (u32)value[0]};
        clear(VK_IMAGE_ASPECT_STENCIL_BIT, 0, &v);
    } else if (buffer == GL_COLOR) {
        memcpy(v.color.int32, value, 16);
        clear(VK_IMAGE_ASPECT_COLOR_BIT, (u32)index, &v);
    }
}
void vk_glBlitFramebuffer(GLint sx0, GLint sy0, GLint sx1, GLint sy1, GLint dx0, GLint dy0, GLint dx1, GLint dy1, GLbitfield mask, GLenum filter) {
    const int deep = !(mask & GL_COLOR_BUFFER_BIT);
    const Fb *fa = &fbs[gl.fb_read], *fb = &fbs[gl.fb_draw];
    Tex *a = &texs[!gl.fb_read ? window_tex : deep ? fa->depth.tex : fa->color[0].tex], *b = &texs[!gl.fb_draw ? window_tex : deep ? fb->depth.tex : fb->color[0].tex];
    if (!a->used || !b->used || !a->im || !b->im) return;
    const u32 al = a->level0 + (!gl.fb_read ? 0 : deep ? fa->depth.level : fa->color[0].level), bl = b->level0 + (!gl.fb_draw ? 0 : deep ? fb->depth.level : fb->color[0].level);
    const u32 ay = !gl.fb_read ? 0 : deep ? fa->depth.layer : fa->color[0].layer, by = !gl.fb_draw ? 0 : deep ? fb->depth.layer : fb->color[0].layer;
    if (al >= a->im->levels || bl >= b->im->levels || (a->im == b->im && al == bl && a->layer0 + ay == b->layer0 + by)) return;
    const int aw = (int)(a->im->w >> al ? a->im->w >> al : 1), ah = (int)(a->im->h >> al ? a->im->h >> al : 1), bw = (int)(b->im->w >> bl ? b->im->w >> bl : 1), bh = (int)(b->im->h >> bl ? b->im->h >> bl : 1);
#define WITHIN(v, most) ((v) < 0 ? 0 : (v) > (most) ? (most) : (v))
    sx0 = WITHIN(sx0, aw), sx1 = WITHIN(sx1, aw), sy0 = WITHIN(sy0, ah), sy1 = WITHIN(sy1, ah), dx0 = WITHIN(dx0, bw), dx1 = WITHIN(dx1, bw), dy0 = WITHIN(dy0, bh), dy1 = WITHIN(dy1, bh);
    if (sx0 == sx1 || sy0 == sy1 || dx0 == dx1 || dy0 == dy1) return;
    if ((a->kind.depth != 0) != (b->kind.depth != 0) || (a->kind.depth && a->kind.vk != b->kind.vk)) {
        SAY(8, "[vk] a copy from format %d to format %d isn't done: depth is copied to its own kind alone\n", (s64)a->kind.vk, (s64)b->kind.vk);
        return;
    }
    const int same = a->im == b->im;
    rendering_end();
    if (same) {
        image_layout(a->im, VK_IMAGE_LAYOUT_GENERAL);
        memory_barrier();
    } else {
        image_layout(a->im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        image_layout(b->im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    }
    const VkImageBlit blit = {.srcSubresource = {aspect_of(a, 0), al, a->im->is3d ? 0 : a->layer0 + ay, 1}, .srcOffsets = {{sx0, sy0, a->im->is3d ? (int)ay : 0}, {sx1, sy1, a->im->is3d ? (int)ay + 1 : 1}},
                              .dstSubresource = {aspect_of(b, 0), bl, b->im->is3d ? 0 : b->layer0 + by, 1}, .dstOffsets = {{dx0, dy0, b->im->is3d ? (int)by : 0}, {dx1, dy1, b->im->is3d ? (int)by + 1 : 1}}};
    vkCmdBlitImage(cmd, a->im->image, a->im->layout, b->im->image, b->im->layout, 1, &blit, a->kind.depth || filter == GL_NEAREST ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
    anything = wrote_memory = 1;
}
// a level's layer as it is now, read back (for a look at what is drawn from: it waits for the GPU)
int glvk_read(u32 tex, u32 level, u32 layer, int w, int h, u32 bytes, void *to) {
    static VkBuffer buffer;
    static VkDeviceMemory memory;
    static u8 *at;
    const u64 size = (u64)w * (u64)h * bytes;
    Tex *t = &texs[tex < TEXS ? tex : 0];
    if (!tex || !t->used || !t->im || t->kind.depth || t->kind.bytes != bytes || t->kind.bw != 1 || size > (16u << 20) || t->level0 + level >= t->im->levels) return 0;
    const u32 l = t->level0 + level, w_ = t->im->w >> l ? t->im->w >> l : 1, h_ = t->im->h >> l ? t->im->h >> l : 1;
    if ((u32)w > w_ || (u32)h > h_ || layer >= (t->im->is3d ? t->im->d : t->im->layers)) return 0;
    if (!at) {
        const VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 16u << 20, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        if (vkCreateBuffer(device, &bci, NULL, &buffer) < 0) return 0;
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(device, buffer, &req);
        const VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                                          .memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
        void *map = NULL;
        if (vkAllocateMemory(device, &mai, NULL, &memory) < 0 || vkBindBufferMemory(device, buffer, memory, 0) < 0 || vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &map) < 0) return 0;
        at = map;
    }
    image_layout(t->im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    memory_barrier();
    const VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, t->im->is3d ? 0 : layer + t->layer0, 1}, .imageOffset = {0, 0, t->im->is3d ? (int)layer : 0},
                                 .imageExtent = {(u32)w, (u32)h, 1}};
    vkCmdCopyImageToBuffer(cmd, t->im->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &c);
    wrote_memory = 1;
    memory_barrier();
    anything = 1;
    commands_flush();
    memcpy(to, at, size);
    return 1;
}
void vk_glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void *out) {
    (void)x, (void)y;
    memset(out, 0, (size_t)w * (size_t)h * (type == GL_FLOAT ? 16 : 4));
    (void)format;
    SAY(1, "[vk] a pixel is read back: not done over Vulkan yet, zeros are given\n");
}

// ---------------------------------------------------------------- programs and pipelines
static Shader *shader_of(u64 key, u32 stage) {
    u32 lo = 0, hi = spv_count;
    while (lo < hi) {  // (the rows are in order of number, then stage)
        const u32 mid = (lo + hi) / 2;
        if (spv_rows[mid].key < key || (spv_rows[mid].key == key && spv_rows[mid].stage < stage)) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= spv_count || spv_rows[lo].key != key || spv_rows[lo].stage != stage) return NULL;
    Shader *s = &shaders[lo];
    if (s->module) return s;
    u32 *code = malloc(spv_rows[lo].size);
    if (!code || fseek(spv_file, (long)spv_rows[lo].at, SEEK_SET) || fread(code, 1, spv_rows[lo].size, spv_file) != spv_rows[lo].size) {
        free(code);
        return NULL;
    }
    const VkShaderModuleCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = spv_rows[lo].size, .pCode = code};
    const VkResult r = vkCreateShaderModule(device, &ci, NULL, &s->module);
    free(code);
    if (r < 0) {
        SAY(20, "[vk] shader %x isn't taken by the driver: result %d\n", key, (s64)r);
        s->module = VK_NULL_HANDLE;
        return NULL;
    }
    s->key = key, s->stage = stage, s->storage = spv_rows[lo].storage, s->own = spv_rows[lo].own, s->between = spv_rows[lo].between;
    memcpy(s->blocks, spv_rows[lo].blocks, sizeof s->blocks), memcpy(s->textures, spv_rows[lo].textures, sizeof s->textures);
    return s;
}
// A program of two of the port's shaders, by their numbers: 0 when either isn't in the file. What nvn2.c asks of OpenGL about a
// program it has linked is given here straight: each uniform block's size (by the binding point, a stage's sixteen in a row),
// and for each texture unit, in the order nvn2.c numbers them, the stage, NVN's binding and OpenGL's name for the kind.
u32 glvk_program(u64 vs_key, u64 fs_key, u32 packed, u32 need[32], u8 units[24][2], u32 unit_kind[24], int *nunits, u32 *storage, u16 *attrs) {
    // (packed: the draw's colors are a compressed texture's blocks, whole numbers: the fragment shader's form that gives them so)
    Shader *vs = shader_of(vs_key, 1), *fs = packed ? shader_of(fs_key, 6) : NULL;
    if (packed && !fs) nx2_log("[vk] fragment shader %x is wanted with its colors as whole numbers, and the port's file hasn't it so (tools/spirv.py whole)\n", fs_key);
    if (!fs) fs = shader_of(fs_key, 5);
    if (!vs || !fs) return 0;
    u32 id = 0;
    for (u32 tries = 0; tries < PROGS; tries++, prog_next = prog_next + 1 < PROGS ? prog_next + 1 : 1)
        if (!progs[prog_next].used) {
            id = prog_next;
            break;
        }
    if (!id) return 0;
    Prog *p = &progs[id];
    memset(p, 0, sizeof *p);
    p->used = 1, p->vs = vs, p->fs = fs;
    VkDescriptorSetLayoutBinding bindings[80];
    u32 n = 0;
    *nunits = 0, *storage = 0;
    for (u32 stage = 0; stage < 2; stage++) {
        const Shader *s = stage ? fs : vs;
        const VkShaderStageFlags flag = stage ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        for (u32 k = 0; k < 16; k++) {
            need[stage * 16 + k] = s->blocks[k];
            if (s->blocks[k]) bindings[n++] = (VkDescriptorSetLayoutBinding){stage * 16 + k, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, flag, NULL};
        }
        for (u32 k = 0; k < 32 && *nunits < 24; k++) {
            if (!s->textures[k]) continue;
            static const u32 names[10] = {0, GL_TEXTURE_2D, GL_TEXTURE_3D, GL_TEXTURE_CUBE_MAP, GL_TEXTURE_2D_ARRAY, GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_2D, GL_TEXTURE_2D_ARRAY,
                                          GL_TEXTURE_CUBE_MAP, GL_TEXTURE_CUBE_MAP_ARRAY};
            const u32 binding = (stage ? 64 : 32) + k;
            bindings[n++] = (VkDescriptorSetLayoutBinding){binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, flag, NULL};
            p->unit_binding[*nunits] = (u8)binding, p->unit_kind[*nunits] = s->textures[k];
            units[*nunits][0] = (u8)stage, units[*nunits][1] = (u8)k, unit_kind[*nunits] = names[s->textures[k] < 10 ? s->textures[k] : 1];
            (*nunits)++;
        }
        for (u32 k = 0; k < 8; k++)
            if (s->storage >> k & 1) bindings[n++] = (VkDescriptorSetLayoutBinding){96 + stage * 8 + k, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, flag, NULL}, (*storage)++;
    }
    p->units = (u32)*nunits;
    *attrs = (u16)vs->own;
    const VkDescriptorSetLayoutCreateInfo slci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                                  .bindingCount = n, .pBindings = bindings};
    VkResult r = vkCreateDescriptorSetLayout(device, &slci, NULL, &p->set_layout);
    const VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &p->set_layout};
    if (r >= 0) r = vkCreatePipelineLayout(device, &plci, NULL, &p->layout);
    if (r < 0) {
        SAY(20, "[vk] a program's layout (%u bindings) isn't made: result %d\n", (u64)n, (s64)r);
        p->used = 0;
        return 0;
    }
    return id;
}
typedef struct {
    u64 vs, fs;
    u32 whole;        // two bits an attribute: how the shader takes it
    u8 topology, ncolor, depth_zero, fs_stage;
    u32 color[8], depth;
} PipeKey;
#include "vkwork.h"
// A program of the game's own two shaders, made into Vulkan's here: 0 when it can't be.
int glvk_spirv(void) { return (int)spirv_here; }
u32 glvk_program_own(const u64 key[2], const u8 *const raw[2], const u32 size[2], const u32 constants[2], SpvTold *told) {
    u32 id = 0;
    for (u32 tries = 0; tries < PROGS; tries++, prog_next = prog_next + 1 < PROGS ? prog_next + 1 : 1)
        if (!progs[prog_next].used) {
            id = prog_next;
            break;
        }
    if (!id) return 0;
    int made = 0;
    OwnProg *const o = own_for(key, raw, size, constants, &made);
    if (!o) return 0;
    own_there(o);
    if (o->state != W_READY) return 0;
    SpvProg *const spv = o->spv;
    *told = o->told;
    Prog *p = &progs[id];
    memset(p, 0, sizeof *p);
    p->used = 1, p->spv = spv, p->own = o, p->set_layout = spv->layouts[0], p->layout = spv->layout, p->units = told->units;
    return id;
}
void vk_glUseProgram(GLuint id) { gl.program = id < PROGS && progs[id].used ? id : 0; }
void vk_glDeleteProgram(GLuint id) {
    if (!id || id >= PROGS || !progs[id].used) return;
    if (gl.program == id) gl.program = 0;
    // (its pipelines stay in their table, under its number and shaders: the next program of the same shaders has them again)
    if (progs[id].spv) {
        progs[id].spv = NULL, progs[id].own = NULL, progs[id].used = 0;
        return;
    }
    vkDestroyPipelineLayout(device, progs[id].layout, NULL);
    vkDestroyDescriptorSetLayout(device, progs[id].set_layout, NULL);
    progs[id].used = 0;
}

#define OLDS 8192
static struct {
    PipeKey key;
    VkPipeline pipeline;
} olds[OLDS];
static u32 nolds;
static u64 pipeline_time;
// The pipelines a game is drawn with, kept on the card: the driver's own store of what it compiled for them (a pipeline cache of
// Vulkan's, <folder>/vkc), and a list of which they were (<name>.vkp). At the next start they are all made again before
// the first picture, from the store: quickly, and not in the middle of a race. (Each took some 35 ms the first time it was drawn
// with, 400 of them in one race of a game: fourteen seconds of standing still, a little at a time; 2026-11-24.)
static char cache_path[80], list_path[80];
static u32 npipes_saved;
static int listing = 1;  // a pipeline newly made is added to the list (not while the list itself is being read)
static VkPipeline pipeline_make(VkPipelineLayout layout, const PipeKey *key, const SpvWay *way, const VkPipelineShaderStageCreateInfo *stages, u32 nstages) {
    const VkPipelineShaderStageCreateInfo own[2] = {{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = way ? way->module[0] : VK_NULL_HANDLE, .pName = "main"},
                                                    {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = way ? way->module[1] : VK_NULL_HANDLE, .pName = "main"}};
    if (way) stages = own, nstages = way->module[1] ? 2 : 1;
    const VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = (VkPrimitiveTopology)key->topology};
    const VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    const VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .lineWidth = 1.0f};
    const VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    const VkPipelineDepthStencilStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState blend[8];
    for (int k = 0; k < 8; k++) blend[k] = (VkPipelineColorBlendAttachmentState){.colorWriteMask = 15};
    const VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = key->ncolor, .pAttachments = blend};
    static const VkDynamicState dynamic[] = {
        VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_VERTEX_INPUT_EXT, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE,
        VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP, VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_STENCIL_OP,
        VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE,
        VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE, VK_DYNAMIC_STATE_DEPTH_BOUNDS_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_BOUNDS, VK_DYNAMIC_STATE_BLEND_CONSTANTS, VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT, VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT, VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT, VK_DYNAMIC_STATE_DEPTH_CLAMP_ENABLE_EXT};
    const VkPipelineDynamicStateCreateInfo dy = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = sizeof dynamic / sizeof *dynamic - !depth_clamps, .pDynamicStates = dynamic};
    VkFormat color[8];
    for (int k = 0; k < 8; k++) color[k] = (VkFormat)key->color[k];
    const int stencil = key->depth == VK_FORMAT_D24_UNORM_S8_UINT || key->depth == VK_FORMAT_D32_SFLOAT_S8_UINT;
    const VkPipelineRenderingCreateInfo rendering_ = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = key->ncolor, .pColorAttachmentFormats = color,
                                                      .depthAttachmentFormat = (VkFormat)key->depth, .stencilAttachmentFormat = stencil ? (VkFormat)key->depth : VK_FORMAT_UNDEFINED};
    VkPipelineCreationFeedback said = {0}, each[2] = {{0}};
    const VkPipelineCreationFeedbackCreateInfo feedback = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO, .pNext = &rendering_, .pPipelineCreationFeedback = &said, .pipelineStageCreationFeedbackCount = nstages, .pPipelineStageCreationFeedbacks = each};
    const VkGraphicsPipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &feedback, .stageCount = nstages, .pStages = stages, .pInputAssemblyState = &ia,
                                             .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds, .pColorBlendState = &cb,
                                             .pDynamicState = &dy, .layout = layout};
    VkPipeline made = VK_NULL_HANDLE;
    const u64 begun_ = armGetSystemTick();
    const VkResult r = vkCreateGraphicsPipelines(device, pipeline_cache, 1, &ci, NULL, &made);
    {
        static u32 from_store, compiled, us_all, n_all;
        if (said.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT) __atomic_add_fetch(&from_store, 1, __ATOMIC_RELAXED);
        else __atomic_add_fetch(&compiled, 1, __ATOMIC_RELAXED);
        __atomic_add_fetch(&us_all, (u32)(armTicksToNs(armGetSystemTick() - begun_) / 1000), __ATOMIC_RELAXED);
        if (__atomic_add_fetch(&n_all, 1, __ATOMIC_RELAXED) % 200 == 0) nx2_log("[vk] pipelines: %u were in the driver's store, %u were not and were compiled; %u ms in all\n", (u64)from_store, (u64)compiled, (u64)(us_all / 1000));
    }
    if (r < 0) {
        SAY(20, "[vk] a pipeline for shaders %x, %x isn't made: result %d\n", key->vs, key->fs, (s64)r);
        return VK_NULL_HANDLE;
    }
    return made;
}
static VkPipeline pipeline_for(const Prog *p, const PipeKey *key) {
    u64 h = 0xCBF29CE484222325ull;
    for (u32 k = 0; k < sizeof *key; k++) h = (h ^ ((const u8 *)key)[k]) * 0x100000001B3ull;
    u32 at = (u32)(h >> 20) % OLDS;
    for (u32 tries = 0; tries < OLDS; tries++, at = (at + 1) % OLDS) {
        if (!olds[at].pipeline) break;
        if (!memcmp(&olds[at].key, key, sizeof *key)) return olds[at].pipeline;
    }
    if (nolds >= OLDS - 1) return VK_NULL_HANDLE;
    const u64 from = armGetSystemTick();
    int whole[17];
    VkSpecializationMapEntry entries[17];
    u32 n = 0;
    for (u32 k = 0; k < 16; k++)
        if (p->vs->own >> k & 1) whole[n] = (int)(key->whole >> (2 * k) & 3), entries[n] = (VkSpecializationMapEntry){k, n * 4, 4}, n++;
    whole[n] = !key->depth_zero, entries[n] = (VkSpecializationMapEntry){100, n * 4, 4}, n++;
    const VkSpecializationInfo special = {n, entries, n * 4, whole};
    const VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = p->vs->module, .pName = "main", .pSpecializationInfo = &special},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = p->fs->module, .pName = "main"}};
    const VkPipeline made = pipeline_make(p->layout, key, NULL, stages, 2);
    pipeline_time += armGetSystemTick() - from;
    if (made && listing && list_path[0]) {
        FILE *f = fopen(list_path, "ab");
        if (f) fwrite(key, sizeof *key, 1, f), fclose(f);
    }
    if (!made) return VK_NULL_HANDLE;
    olds[at].key = *key, olds[at].pipeline = made, nolds++;
    if (nolds % 100 == 0) nx2_log("[vk] %u pipelines made so far, %u ms in all\n", (u64)nolds, armTicksToNs(pipeline_time) / 1000000);
    return made;
}

static void pipelines_at_start(const char *pack) {
    const size_t n = strlen(pack);
    if (n < 5 || n + 1 > sizeof cache_path) return;
    memcpy(cache_path, pack, n + 1), memcpy(list_path, pack, n + 1);
    memcpy(cache_path + n - 3, "vkc", 3), memcpy(list_path + n - 3, "vkp", 3);
    void *data = NULL;
    size_t size = 0;
    FILE *f = fopen(cache_path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        size = (size_t)ftell(f);
        fseek(f, 0, SEEK_SET);
        data = size ? malloc(size) : NULL;
        if (!data || fread(data, 1, size, f) != size) size = 0;
        fclose(f);
    }
    const VkPipelineCacheCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, .initialDataSize = size, .pInitialData = data};
    CHECK("the store of pipelines", vkCreatePipelineCache(device, &ci, NULL, &pipeline_cache));
    free(data);
    const u64 from = armGetSystemTick();
    u32 listed = 0, made = 0;
    f = fopen(list_path, "rb");
    if (f) {
        PipeKey key;
        listing = 0;
        while (fread(&key, sizeof key, 1, f) == 1) {
            listed++;
            Shader *vs = shader_of(key.vs, 1), *fs = shader_of(key.fs, key.fs_stage == 6 ? 6 : 5);
            if (!vs || !fs) continue;
            // (a layout as glvk_program makes a program's: pipelines made for one are good for any that is alike)
            Prog p = {.used = 1, .vs = vs, .fs = fs};
            VkDescriptorSetLayoutBinding bindings[80];
            u32 nb = 0;
            for (u32 stage = 0; stage < 2; stage++) {
                const Shader *x = stage ? fs : vs;
                const VkShaderStageFlags flag = stage ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
                for (u32 k = 0; k < 16; k++)
                    if (x->blocks[k]) bindings[nb++] = (VkDescriptorSetLayoutBinding){stage * 16 + k, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, flag, NULL};
                for (u32 k = 0, units = 0; k < 32 && units < 24; k++)
                    if (x->textures[k]) bindings[nb++] = (VkDescriptorSetLayoutBinding){(stage ? 64 : 32) + k, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, flag, NULL}, units++;
                for (u32 k = 0; k < 8; k++)
                    if (x->storage >> k & 1) bindings[nb++] = (VkDescriptorSetLayoutBinding){96 + stage * 8 + k, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, flag, NULL};
            }
            const VkDescriptorSetLayoutCreateInfo slci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                                          .bindingCount = nb, .pBindings = bindings};
            if (vkCreateDescriptorSetLayout(device, &slci, NULL, &p.set_layout) < 0) continue;
            const VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &p.set_layout};
            if (vkCreatePipelineLayout(device, &plci, NULL, &p.layout) >= 0) {
                if (pipeline_for(&p, &key)) made++;
                vkDestroyPipelineLayout(device, p.layout, NULL);
            }
            vkDestroyDescriptorSetLayout(device, p.set_layout, NULL);
        }
        listing = 1;
        fclose(f);
    }
    npipes_saved = nolds;
    nx2_log("[vk] pipelines kept on the card: a store of %u bytes, %u listed, %u made again in %u ms\n", (u64)size, (u64)listed, (u64)made,
            armTicksToNs(armGetSystemTick() - from) / 1000000);
    pipeline_time = 0;
}
// the driver's store, written to the card (vkwork.h says when)
static void store_write(void) {
    size_t size = 0;
    if (!pipeline_cache || !cache_path[0] || vkGetPipelineCacheData(device, pipeline_cache, &size, NULL) < 0 || !size) return;
    void *data = malloc(size);
    if (data && vkGetPipelineCacheData(device, pipeline_cache, &size, data) >= 0) {
        // (beside the old one, which it takes the place of once it is whole: a run that ended as it was written left a store of no bytes)
        char beside[96];
        snprintf(beside, sizeof beside, "%sn", cache_path);
        FILE *f = fopen(beside, "wb");
        const int whole = f && fwrite(data, 1, size, f) == size;
        if (f) fclose(f);
        if (whole) remove(cache_path), rename(beside, cache_path);
        nx2_log("[vk] the store of pipelines is written to the card: %u bytes, for %u pipelines\n", (u64)size, (u64)npipes);
    }
    free(data);
}

// ---------------------------------------------------------------- state
void vk_glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { viewport.x = x, viewport.y = y, viewport.w = w, viewport.h = h; }
void vk_glScissor(GLint x, GLint y, GLsizei w, GLsizei h) { scissor.x = x, scissor.y = y, scissor.w = w, scissor.h = h; }
void vk_glDepthRangef(GLfloat n, GLfloat f) { gl.near = n, gl.far = f; }
static int restart_on;
static int *cap(GLenum what) {
    if (what == GL_PRIMITIVE_RESTART_FIXED_INDEX) return &restart_on;
    if (what == 0x864F) return &clamp_on;
    return what == GL_SCISSOR_TEST ? &gl.scissor_on : what == GL_DEPTH_TEST ? &gl.depth_test : what == GL_STENCIL_TEST ? &gl.stencil_test : what == GL_CULL_FACE ? &gl.cull_on :
           what == GL_POLYGON_OFFSET_FILL ? &gl.offset_on : what == GL_BLEND ? (int *)&gl.blend[0].on : NULL;
}
void vk_glEnable(GLenum what) {
    if (what == GL_BLEND)
        for (int k = 0; k < 8; k++) gl.blend[k].on = 1;
    else if (cap(what)) *cap(what) = 1;
}
void vk_glDisable(GLenum what) {
    if (what == GL_BLEND)
        for (int k = 0; k < 8; k++) gl.blend[k].on = 0;
    else if (cap(what)) *cap(what) = 0;
}
void vk_glEnablei(GLenum what, GLuint k) {
    if (what == GL_BLEND && k < 8) gl.blend[k].on = 1;
}
void vk_glDisablei(GLenum what, GLuint k) {
    if (what == GL_BLEND && k < 8) gl.blend[k].on = 0;
}
GLboolean vk_glIsEnabled(GLenum what) { return cap(what) ? (GLboolean)*cap(what) : 0; }
void vk_glDepthFunc(GLenum f) { gl.depth_func = f; }
void vk_glDepthMask(GLboolean on) { gl.depth_write = on; }
void vk_glCullFace(GLenum f) { gl.cull_face = f; }
void vk_glFrontFace(GLenum f) { gl.front_face = f; }
void vk_glPolygonOffset(GLfloat factor, GLfloat units) { gl.offset_factor = factor, gl.offset_units = units; }
void vk_glBlendColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { gl.blend_color[0] = r, gl.blend_color[1] = g, gl.blend_color[2] = b, gl.blend_color[3] = a; }
void vk_glColorMaski(GLuint k, GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    if (k < 8) gl.blend[k].mask = (r ? 1u : 0) | (g ? 2u : 0) | (b ? 4u : 0) | (a ? 8u : 0);
}
void vk_glBlendFuncSeparatei(GLuint k, GLenum src, GLenum dst, GLenum srca, GLenum dsta) {
    if (k < 8) gl.blend[k].src = src, gl.blend[k].dst = dst, gl.blend[k].srca = srca, gl.blend[k].dsta = dsta;
}
void vk_glBlendEquationSeparatei(GLuint k, GLenum eq, GLenum eqa) {
    if (k < 8) gl.blend[k].eq = eq, gl.blend[k].eqa = eqa;
}
void vk_glStencilFuncSeparate(GLenum face, GLenum func, GLint ref, GLuint mask) {
    for (int k = 0; k < 2; k++)
        if (face == GL_FRONT_AND_BACK || face == (k ? GL_BACK : GL_FRONT)) gl.stencil[k].func = func, gl.stencil[k].ref = (u32)ref, gl.stencil[k].value_mask = mask;
}
void vk_glStencilOpSeparate(GLenum face, GLenum fail, GLenum zfail, GLenum zpass) {
    for (int k = 0; k < 2; k++)
        if (face == GL_FRONT_AND_BACK || face == (k ? GL_BACK : GL_FRONT)) gl.stencil[k].fail = fail, gl.stencil[k].zfail = zfail, gl.stencil[k].zpass = zpass;
}
void vk_glStencilMaskSeparate(GLenum face, GLuint mask) {
    for (int k = 0; k < 2; k++)
        if (face == GL_FRONT_AND_BACK || face == (k ? GL_BACK : GL_FRONT)) gl.stencil[k].write_mask = mask;
}
void vk_glStencilMask(GLuint mask) { gl.stencil[0].write_mask = gl.stencil[1].write_mask = mask; }
GLenum vk_glGetError(void) { return 0; }
const GLubyte *vk_glGetString(GLenum name) {
    return (const GLubyte *)(name == GL_VERSION ? "OpenGL ES 3.2 as far as nx2 uses it, over Vulkan" : name == GL_RENDERER ? "nx2 glvk" : name == GL_EXTENSIONS ? "GL_EXT_clip_control" : "3.20");
}
void vk_glGetIntegerv(GLenum name, GLint *out) {
    switch (name) {
    case GL_DRAW_FRAMEBUFFER_BINDING: *out = (GLint)gl.fb_draw; break;  // (GL_FRAMEBUFFER_BINDING is the same number)
    case GL_READ_FRAMEBUFFER_BINDING: *out = (GLint)gl.fb_read; break;
    case GL_VIEWPORT: out[0] = viewport.x, out[1] = viewport.y, out[2] = viewport.w, out[3] = viewport.h; break;
    case GL_SCISSOR_BOX: out[0] = scissor.x, out[1] = scissor.y, out[2] = scissor.w, out[3] = scissor.h; break;
    case GL_BLEND_SRC_RGB: *out = (GLint)gl.blend[0].src; break;
    case GL_BLEND_DST_RGB: *out = (GLint)gl.blend[0].dst; break;
    case GL_BLEND_SRC_ALPHA: *out = (GLint)gl.blend[0].srca; break;
    case GL_BLEND_DST_ALPHA: *out = (GLint)gl.blend[0].dsta; break;
    case GL_BLEND_EQUATION_RGB: *out = (GLint)gl.blend[0].eq; break;
    case GL_DEPTH_FUNC: *out = (GLint)gl.depth_func; break;
    case GL_CULL_FACE_MODE: *out = (GLint)gl.cull_face; break;
    case GL_FRONT_FACE: *out = (GLint)gl.front_face; break;
    case GL_CURRENT_PROGRAM: *out = (GLint)gl.program; break;
    case GL_ACTIVE_TEXTURE: *out = (GLint)(GL_TEXTURE0 + gl.active); break;
    case GL_TEXTURE_BINDING_2D:
    case GL_TEXTURE_BINDING_2D_ARRAY:
    case GL_TEXTURE_BINDING_3D:
    case GL_TEXTURE_BINDING_CUBE_MAP: *out = (GLint)gl.unit_tex[gl.active]; break;
    case GL_SAMPLER_BINDING: *out = (GLint)gl.unit_samp[gl.active]; break;
    case GL_UNPACK_ROW_LENGTH: *out = gl.row_length; break;
    case GL_STENCIL_FUNC: *out = (GLint)gl.stencil[0].func; break;
    case GL_STENCIL_REF: *out = (GLint)gl.stencil[0].ref; break;
    case GL_STENCIL_VALUE_MASK: *out = (GLint)gl.stencil[0].value_mask; break;
    case GL_IMPLEMENTATION_COLOR_READ_TYPE: *out = GL_UNSIGNED_BYTE; break;
    default: *out = 0;
    }
}
void vk_glGetBooleanv(GLenum name, GLboolean *out) {
    if (name == GL_DEPTH_WRITEMASK) *out = (GLboolean)gl.depth_write;
    else if (name == GL_COLOR_WRITEMASK) out[0] = gl.blend[0].mask & 1, out[1] = gl.blend[0].mask >> 1 & 1, out[2] = gl.blend[0].mask >> 2 & 1, out[3] = gl.blend[0].mask >> 3 & 1;
    else *out = 0;
}
void glvk_flip(int on) { gl.flip = on; }             // what a shader puts at the top of clip space goes to a target's first row (NVN's window origin at the upper left)
void glvk_depth_zero(int on) { gl.depth_zero = on; } // clip space's depth runs from 0, not from -w

// ---------------------------------------------------------------- draws
static VkBlendFactor factor_of(u32 f) {
    switch (f) {
    case GL_ZERO: return VK_BLEND_FACTOR_ZERO;
    case GL_ONE: return VK_BLEND_FACTOR_ONE;
    case GL_SRC_COLOR: return VK_BLEND_FACTOR_SRC_COLOR;
    case GL_ONE_MINUS_SRC_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case GL_SRC_ALPHA: return VK_BLEND_FACTOR_SRC_ALPHA;
    case GL_ONE_MINUS_SRC_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case GL_DST_ALPHA: return VK_BLEND_FACTOR_DST_ALPHA;
    case GL_ONE_MINUS_DST_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case GL_DST_COLOR: return VK_BLEND_FACTOR_DST_COLOR;
    case GL_ONE_MINUS_DST_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case GL_SRC_ALPHA_SATURATE: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    case 0x88F9: return VK_BLEND_FACTOR_SRC1_COLOR;
    case 0x88FA: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
    case 0x8589: return VK_BLEND_FACTOR_SRC1_ALPHA;
    case 0x88FB: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
    case GL_CONSTANT_COLOR: return VK_BLEND_FACTOR_CONSTANT_COLOR;
    case GL_ONE_MINUS_CONSTANT_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case GL_CONSTANT_ALPHA: return VK_BLEND_FACTOR_CONSTANT_ALPHA;
    case GL_ONE_MINUS_CONSTANT_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    }
    return VK_BLEND_FACTOR_ONE;
}
static VkBlendOp equation_of(u32 e) {
    return e == GL_FUNC_SUBTRACT ? VK_BLEND_OP_SUBTRACT : e == GL_FUNC_REVERSE_SUBTRACT ? VK_BLEND_OP_REVERSE_SUBTRACT : e == GL_MIN ? VK_BLEND_OP_MIN : e == GL_MAX ? VK_BLEND_OP_MAX : VK_BLEND_OP_ADD;
}
static VkStencilOp stencil_of(u32 o) {
    return o == GL_ZERO ? VK_STENCIL_OP_ZERO : o == GL_REPLACE ? VK_STENCIL_OP_REPLACE : o == GL_INCR ? VK_STENCIL_OP_INCREMENT_AND_CLAMP : o == GL_DECR ? VK_STENCIL_OP_DECREMENT_AND_CLAMP :
           o == GL_INVERT ? VK_STENCIL_OP_INVERT : o == GL_INCR_WRAP ? VK_STENCIL_OP_INCREMENT_AND_WRAP : o == GL_DECR_WRAP ? VK_STENCIL_OP_DECREMENT_AND_WRAP : VK_STENCIL_OP_KEEP;
}
static VkBuffer zeros_buffer(VkDeviceSize *at) {  // (sixteen zero bytes, for an attribute a draw leaves out)
    static u32 id;
    if (!id) {
        static const u32 zeros[16] = {0, 0, 0, 0x3F800000};  // (an attribute left out: nothing, and one for its fourth part)
        const u32 was = gl.array_buffer;
        vk_glGenBuffers(1, &id);
        gl.array_buffer = id;
        vk_glBufferData(GL_ARRAY_BUFFER, sizeof zeros, zeros, GL_STATIC_DRAW);
        gl.array_buffer = was;
    }
    return buffer_read(id, 0, at);
}
static u32 n_draws, n_left;
static u64 took[8];  // ticks in a draw's parts: its textures, its pipeline, its vertices, its descriptors, the rest said, the draw itself, showing
#define TICK(k) \
    do { \
        const u64 now_ = armGetSystemTick(); \
        took[k] += now_ - tick_, tick_ = now_; \
    } while (0)
// What the command buffer has been told so far: a draw says again only what differs from it. (Every draw said everything: seven
// microseconds a draw, measured in a game's races, 2026-11-24.)
static struct {
    VkPipeline pipeline;
    VkPipelineLayout layout;
    u32 nstreams;
    struct {
        u32 format, stride, rate, location;
    } stream[16];
    VkBuffer buffers[16];
    VkDeviceSize offsets[16];
    struct {
        u64 a, b, c;
    } bound[128];
    VkViewport viewport;
    VkRect2D cut;
    u32 bounds_on, clamp, restart, cull, front, depth_test, depth_write, depth_func, stencil_test, offset_on, ncolor;
    float bounds[2], offset_units, offset_factor, blend_color[4];
    u32 stencil[2][7];
    struct {
        u32 on, src, dst, srca, dsta, eq, eqa, mask;
    } blend[8];
    int known;
} told;
static VkSampler unit_sampler(Tex *x, u32 samp) {
    Samp *bound = &samps[samp < SAMPS ? samp : 0];
    if (samp && bound->used) {
        if (!bound->vk) bound->vk = sampler_make(bound->min, bound->mag, bound->ws, bound->wt, bound->wr, bound->lod_min, bound->lod_max, bound->compare, bound->func, bound->border, bound->bias, bound->anisotropy, bound->reduction);
        return bound->vk;
    }
    if (!x->sampler) x->sampler = sampler_make(x->min, x->mag, x->ws, x->wt, x->wr, -1000, 1000, 0, 0, NULL, 0, 1, 0);
    return x->sampler;
}
static int step_image(u32 tex, u32 samp, VkDescriptorImageInfo *to) {
    Tex *x = &texs[tex < TEXS ? tex : 0];
    const VkImageView view = tex && x->used && x->im ? tex_view(x) : VK_NULL_HANDLE;
    if (!view) {
        SAY(12, "[vk] a step reads a texture that isn't there (%u): left out\n", (u64)tex);
        return 0;
    }
    image_layout(x->im, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    *to = (VkDescriptorImageInfo){unit_sampler(x, samp), view, x->im->layout};
    return 1;
}
// where the next draw's instances begin, and (an indirect draw) where the GPU finds its numbers
static int two_colors(u32 f) { return f == 0x88F9 || f == 0x88FA || f == 0x8589 || f == 0x88FB; }
static u32 draw_indirect;  // (the draw being made ready is an indirect one, by this buffer)
static u32 next_instance, next_indirect, next_indirect_at, next_by_gpu;
void glvk_instances_from(u32 first) { next_instance = first; }
// (by_gpu: where in those numbers its first vertex and instance are, when the GPU has written them; 0: it hasn't)
void glvk_indirect(u32 name, u32 at, u32 by_gpu) { next_indirect = name, next_indirect_at = at, next_by_gpu = name ? by_gpu : 0; }
// a part of a texture into the game's memory, its rows one after the other: 0 when it isn't done
int glvk_copy_out(u32 tex, u32 level, u32 layer, int x, int y, int w, int h, u32 bytes, u32 name, u32 at) {
    Tex *t = &texs[tex < TEXS ? tex : 0];
    if (!tex || !t->used || !t->im || !name || !bufs[name].own || t->kind.bytes != bytes || t->kind.depth == 2 || (at & (bytes - 1) & 15) || x < 0 || y < 0 || w <= 0 || h <= 0) return 0;
    level += t->level0;
    if (level >= t->im->levels || (u32)(x + w) > (t->im->w >> level ? t->im->w >> level : 1) || (u32)(y + h) > (t->im->h >> level ? t->im->h >> level : 1)) return 0;
    if ((t->im->is3d ? layer : layer + t->layer0) >= (t->im->is3d ? t->im->d : t->im->layers)) return 0;
    image_layout(t->im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    memory_barrier();
    const VkBufferImageCopy c = {.bufferOffset = at, .imageSubresource = {t->kind.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, level, t->im->is3d ? 0 : layer + t->layer0, 1},
                                 .imageOffset = {x, y, t->im->is3d ? (int)layer : 0}, .imageExtent = {(u32)w, (u32)h, 1}};
    vkCmdCopyImageToBuffer(cmd, t->im->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, bufs[name].own, 1, &c);
    anything = wrote_memory = 1;
    return 1;
}
int glvk_copy_in(u32 tex, u32 level, u32 layer, int x, int y, int w, int h, u32 bytes, u32 name, u32 at) {
    Tex *t = &texs[tex < TEXS ? tex : 0];
    if (!tex || !t->used || !t->im || !name || !bufs[name].own || t->kind.bytes != bytes || t->kind.depth || (at % bytes) || (at & 3) || x < 0 || y < 0 || w <= 0 || h <= 0) return 0;
    level += t->level0;
    if (level >= t->im->levels || (u32)(x + w) > (t->im->w >> level ? t->im->w >> level : 1) || (u32)(y + h) > (t->im->h >> level ? t->im->h >> level : 1)) return 0;
    if ((t->im->is3d ? layer : layer + t->layer0) >= (t->im->is3d ? t->im->d : t->im->layers)) return 0;
    image_layout(t->im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    memory_barrier();
    const VkBufferImageCopy c = {.bufferOffset = at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, t->im->is3d ? 0 : layer + t->layer0, 1}, .imageOffset = {x, y, t->im->is3d ? (int)layer : 0}, .imageExtent = {(u32)w, (u32)h, 1}};
    vkCmdCopyBufferToImage(cmd, bufs[name].own, t->im->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    anything = wrote_memory = 1;
    return 1;
}
void glvk_no_target(void) {
    static u32 id;
    if (!id) vk_glGenFramebuffers(1, &id), fbs[id].none = 1;
    vk_glBindFramebuffer(GL_FRAMEBUFFER, id);
}
// which of all the images ever made a texture is (0: none): what tells a texture's views that it is another now
u32 glvk_number(u32 tex) { return tex && tex < TEXS && texs[tex].used && texs[tex].im ? texs[tex].im->number : 0; }
void glvk_stencil_read(u32 tex) {
    if (tex && tex < TEXS) texs[tex].stencil_read = 1;
}
void glvk_sampler_more(u32 id, float bias, float anisotropy, u32 reduction) {
    if (!id || id >= SAMPS || !samps[id].used) return;
    samps[id].bias = bias, samps[id].anisotropy = anisotropy, samps[id].reduction = reduction;
    samp_changed(&samps[id]);
}
// The game's own word that what comes next reads what was drawn or stored before it. (Between draws into the same targets: decals that read the
// targets they draw into have one before each, and read what the others left only if it is heeded.)
static int barrier_said;
// (looking for a fault: which way things are done now, by the console's own buttons (ZL and ZR, with the launcher's Frame capture on), and a
// square of a color at the top left for it, to be seen in a picture)
int vk_way;
static void way_shown(void) {
    static const float colors[8][4] = {{0, 0, 0, 0}, {1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0.3f, 1, 1}, {1, 1, 0, 1}, {1, 0, 1, 1}, {0, 1, 1, 1}, {1, 1, 1, 1}};
    if (!vk_way) return;
    const u32 was = gl.fb_draw;
    Targets t;
    gl.fb_draw = 0;
    targets_of(0, &t);
    if (rendering_begin(&t)) {
        VkClearAttachment what = {VK_IMAGE_ASPECT_COLOR_BIT, 0, {.color = {.float32 = {0}}}};
        memcpy(what.clearValue.color.float32, colors[vk_way & 7], 16);
        const VkClearRect rect = {{{(int)t.w / 2 - 40, 0}, {80, 40}}, 0, 1};
        vkCmdClearAttachments(cmd, 1, &what, 1, &rect);
    }
    gl.fb_draw = was;
    rendering_end();
}
void glvk_barrier(u32 bits) {
    if (bits & 0x32) barrier_said = 1;
    if ((bits & 0x2B) && wrote_memory && rendering) rendering_end();
}
void glvk_depth_bounds(int on, float least, float most) { bounds_on = on, bounds_least = least, bounds_most = most; }
void glvk_may_wait(int on) { draw_may_wait = on; }
// all that a draw needs, said to Vulkan: 0 when it can't be drawn
static int draw_ready(u32 mode, u32 base) {
    const Prog *p = &progs[gl.program];
    if (!gl.program || !p->used) return 0;
    u64 tick_ = armGetSystemTick();
    // the textures it reads are made ready to be read before drawing begins (a change of an image's layout ends a pass)
    Targets t;
    targets_of(gl.fb_draw, &t);
    if (!t.w) return 0;
    VkDescriptorImageInfo images[24];
    reads_targets = 0;
    for (u32 u = 0; u < p->units; u++) {
        Tex *x = &texs[gl.unit_tex[u]];
        VkImageView view = x->used && x->im ? tex_view(x) : VK_NULL_HANDLE;
        if (!view) {
            SAY(12, "[vk] a draw reads a texture that isn't there (unit %u, binding %u): left out\n", (u64)u, (u64)p->unit_binding[u]);
            return 0;
        }
        int target = 0;
        for (u32 k = 0; k < t.n; k++) target |= t.color_image[k] == x->im;
        target |= t.depth_image == x->im;
        image_layout(x->im, target ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        reads_targets |= target;
        const VkSampler s = unit_sampler(x, gl.unit_samp[u]);
        images[u] = (VkDescriptorImageInfo){s, view, x->im->layout};
    }
    TICK(0);
    PipeKey key;
    memset(&key, 0, sizeof key);
    key.vs = p->spv ? p->spv->key[0] : p->vs->key, key.fs = p->spv ? p->spv->key[1] : p->fs->key, key.fs_stage = p->spv ? 255 : (u8)p->fs->stage, key.ncolor = (u8)t.n, key.depth = t.depth, key.depth_zero = (u8)(gl.depth_zero | (p->spv && gl.blend[0].on && (two_colors(gl.blend[0].src) || two_colors(gl.blend[0].dst) || two_colors(gl.blend[0].srca) || two_colors(gl.blend[0].dsta)) ? 2 : 0));
    for (u32 k = 0; k < t.n; k++) key.color[k] = t.color[k];
    key.topology = (u8)(mode == GL_POINTS ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST : mode == GL_LINES ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : mode == GL_LINE_STRIP || mode == GL_LINE_LOOP ? VK_PRIMITIVE_TOPOLOGY_LINE_STRIP :
                        mode == GL_TRIANGLE_STRIP ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : mode == GL_TRIANGLE_FAN ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    // the vertex layout: a stream of Vulkan's for each attribute the shader reads
    VkVertexInputBindingDescription2EXT streams[16];
    VkVertexInputAttributeDescription2EXT attributes[16];
    VkBuffer buffers[16];
    VkDeviceSize offsets[16];
    u32 n = 0;
    for (u32 k = 0; k < 16; k++) {
        if (!((p->spv ? p->spv->attributes : p->vs->own) >> k & 1)) continue;
        int how = 0;
        VkFormat format = VK_FORMAT_R32G32B32A32_SFLOAT;
        u32 stride = 0, divisor = 0;
        VkDeviceSize at = 0;
        VkBuffer b = VK_NULL_HANDLE;
        if (gl.attrib[k].on) {
            format = attrib_format(gl.attrib[k].parts, gl.attrib[k].type, gl.attrib[k].norm, gl.attrib[k].whole, &how);
            if (p->spv && gl.attrib[k].whole) format = attrib_whole(gl.attrib[k].parts, gl.attrib[k].type, &how);
            b = buffer_read(gl.attrib[k].buffer, ~0u, &at);
            stride = gl.attrib[k].stride, divisor = gl.attrib[k].divisor, at += gl.attrib[k].offset;
        }
        if (!b) b = zeros_buffer(&at), stride = 0, divisor = 0, format = VK_FORMAT_R32G32B32A32_SFLOAT, how = 0;
        key.whole |= (u32)how << (2 * k);
        streams[n] = (VkVertexInputBindingDescription2EXT){.sType = VK_STRUCTURE_TYPE_VERTEX_INPUT_BINDING_DESCRIPTION_2_EXT, .binding = n, .stride = stride,
                                                           .inputRate = divisor ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX, .divisor = divisors && divisor ? divisor : 1};
        attributes[n] = (VkVertexInputAttributeDescription2EXT){.sType = VK_STRUCTURE_TYPE_VERTEX_INPUT_ATTRIBUTE_DESCRIPTION_2_EXT, .location = k, .binding = n, .format = format, .offset = (u32)(at & 3)};
        at &= ~(VkDeviceSize)3;  // (a stream begins at a multiple of four bytes, and what is left over is said as the attribute's place in it: begun at six or nine, the
                                 // console's GPU read other bytes, and what has its bones' numbers there, a character's skin and hair, was torn away from it)
        buffers[n] = b, offsets[n] = at, n++;
    }
    TICK(2);
    const VkPipeline pipeline = p->spv ? pipe_own(p->own, &key) : pipeline_for(p, &key);
    VkDescriptorBufferInfo by_gpu = {0};
    if (pipeline && next_by_gpu && draw_indirect && p->spv)
        for (u32 j = 0; j < p->spv->things; j++)
            if (p->spv->thing[j].kind == NX2_SPIRV_BLOCK && p->spv->thing[j].at >= 32) {
                if (!bank0_from(draw_indirect, next_indirect_at + next_by_gpu, &by_gpu)) return 0;
                break;
            }
    if (reads_targets && barrier_said && rendering && rendering_fbo == gl.fb_draw) rendering_end();
    if (reads_targets) barrier_said = 0;
    if (reads_targets && vk_way == 6 && rendering) rendering_end();
    if (vk_way == 5 && rendering && p->spv && p->spv->things) rendering_end(), wrote_memory = 1;
    const int begun = pipeline && rendering_begin(&t);
    reads_targets = 0;
    if (!begun) return 0;
    TICK(1);
    if (gl.fresh) memset(&told, 0, sizeof told), gl.fresh = 0;
    const int all = !told.known;
    told.known = 1;
    if (all || told.pipeline != pipeline) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline), told.pipeline = pipeline;
    {
        int same = !all && told.nstreams == n;
        for (u32 k = 0; same && k < n; k++)
            same = told.stream[k].format == (u32)attributes[k].format && told.stream[k].stride == streams[k].stride && told.stream[k].rate == ((u32)streams[k].inputRate | streams[k].divisor << 1) &&
                   told.stream[k].location == (attributes[k].location | attributes[k].offset << 8);
        if (!same) {
            set_vertex_input(cmd, n, streams, n, attributes);
            told.nstreams = n;
            for (u32 k = 0; k < n; k++)
                told.stream[k].format = (u32)attributes[k].format, told.stream[k].stride = streams[k].stride, told.stream[k].rate = (u32)streams[k].inputRate | streams[k].divisor << 1,
                told.stream[k].location = attributes[k].location | attributes[k].offset << 8;
        }
        if (n && (!same || memcmp(told.buffers, buffers, n * sizeof *buffers) || memcmp(told.offsets, offsets, n * sizeof *offsets))) {
            vkCmdBindVertexBuffers(cmd, 0, n, buffers, offsets);
            memcpy(told.buffers, buffers, n * sizeof *buffers), memcpy(told.offsets, offsets, n * sizeof *offsets);
        }
    }
    TICK(2);
    // (pushed descriptors last while the layouts they are pushed for are alike: another program's layout, and all are pushed again)
    const int every = all || told.layout != p->layout || (p->spv && !p->spv->pushed);
    if (every) memset(told.bound, 0, sizeof told.bound), told.layout = p->layout;
    // the descriptors
    VkWriteDescriptorSet writes[64];
    VkDescriptorBufferInfo ranges[48];
    u32 nw = 0, nr = 0;
    for (u32 j = 0; p->spv && j < p->spv->things; j++) {
        const SpvThing *x = &p->spv->thing[j];
        u64 a, b, c;
        if (x->kind == NX2_SPIRV_TEXTURE) {
            a = (u64)images[x->at].sampler, b = (u64)images[x->at].imageView, c = (u64)images[x->at].imageLayout;
        } else {
            const u32 id = x->kind == NX2_SPIRV_BLOCK ? gl.ubo[x->at].buffer : gl.ssbo[x->at].buffer, from_ = x->kind == NX2_SPIRV_BLOCK ? gl.ubo[x->at].offset : gl.ssbo[x->at].offset;
            u32 size = x->kind == NX2_SPIRV_BLOCK ? gl.ubo[x->at].size : gl.ssbo[x->at].size;
            VkDeviceSize at = 0;
            const int numbers = x->kind == NX2_SPIRV_BLOCK && x->at >= 32;
            const VkBuffer buffer = numbers ? VK_NULL_HANDLE : buffer_read(id, from_ + size, &at);
            if (numbers && by_gpu.buffer) ranges[nr] = by_gpu;
            else if (numbers && !bank0_at(base, next_instance, &ranges[nr])) {
                SAY(8, "[vk] there is no more room for the driver's numbers in this picture: a draw is left out\n");
                return 0;
            }
            if (!numbers && !buffer) {
                SAY(12, "[vk] a draw's %s %u has no buffer: left out\n", x->kind == NX2_SPIRV_BLOCK ? "uniform block" : "storage buffer", (u64)x->at);
                return 0;
            }
            if (x->kind == NX2_SPIRV_BLOCK && size > 65536) size = 65536;
            if (!numbers) ranges[nr] = (VkDescriptorBufferInfo){buffer, at + from_, size ? size : VK_WHOLE_SIZE};
            a = (u64)ranges[nr].buffer, b = ranges[nr].offset, c = ranges[nr].range;
        }
        if (!every && told.bound[x->binding].a == a && told.bound[x->binding].b == b && told.bound[x->binding].c == c) continue;
        told.bound[x->binding].a = a, told.bound[x->binding].b = b, told.bound[x->binding].c = c;
        writes[nw++] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = x->binding, .descriptorCount = 1,
                                              .descriptorType = x->kind == NX2_SPIRV_TEXTURE ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : x->kind == NX2_SPIRV_BLOCK ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                              .pImageInfo = x->kind == NX2_SPIRV_TEXTURE ? &images[x->at] : NULL, .pBufferInfo = x->kind == NX2_SPIRV_TEXTURE ? NULL : &ranges[nr++]};
    }
    for (u32 k = 0; !p->spv && k < 32; k++) {
        const u32 size = (k < 16 ? p->vs : p->fs)->blocks[k & 15];
        if (!size) continue;
        VkDeviceSize at = 0;
        const VkBuffer b = buffer_read(gl.ubo[k].buffer, gl.ubo[k].offset + gl.ubo[k].size, &at);
        if (!b) {
            SAY(12, "[vk] a draw's uniform block %u has no buffer: left out\n", (u64)k);
            return 0;
        }
        ranges[nr] = (VkDescriptorBufferInfo){b, at + gl.ubo[k].offset, gl.ubo[k].size < size ? gl.ubo[k].size : size};
        if (!every && told.bound[k].a == (u64)b && told.bound[k].b == ranges[nr].offset && told.bound[k].c == ranges[nr].range) continue;
        told.bound[k].a = (u64)b, told.bound[k].b = ranges[nr].offset, told.bound[k].c = ranges[nr].range;
        writes[nw++] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = k, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                              .pBufferInfo = &ranges[nr++]};
    }
    for (u32 stage = 0; !p->spv && stage < 2; stage++)
        for (u32 k = 0; k < 8; k++) {
            if (!((stage ? p->fs : p->vs)->storage >> k & 1)) continue;
            VkDeviceSize at = 0;
            const VkBuffer b = buffer_read(gl.ssbo[stage * 8 + k].buffer, ~0u, &at);
            if (!b) return 0;
            ranges[nr] = (VkDescriptorBufferInfo){b, at + gl.ssbo[stage * 8 + k].offset, gl.ssbo[stage * 8 + k].size ? gl.ssbo[stage * 8 + k].size : VK_WHOLE_SIZE};
            writes[nw++] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 96 + stage * 8 + k, .descriptorCount = 1,
                                                  .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &ranges[nr++]};
        }
    for (u32 u = 0; !p->spv && u < p->units; u++) {
        const u32 k = p->unit_binding[u];
        if (!every && told.bound[k].a == (u64)images[u].sampler && told.bound[k].b == (u64)images[u].imageView && told.bound[k].c == (u64)images[u].imageLayout) continue;
        told.bound[k].a = (u64)images[u].sampler, told.bound[k].b = (u64)images[u].imageView, told.bound[k].c = (u64)images[u].imageLayout;
        writes[nw++] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = k, .descriptorCount = 1,
                                              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &images[u]};
    }
    if (nw && p->spv && !p->spv->pushed) {
        told.layout = VK_NULL_HANDLE;
        if (!things_said(VK_PIPELINE_BIND_POINT_GRAPHICS, p->spv, nw, writes)) return 0;
    } else if (nw) push_descriptors(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->layout, 0, nw, writes);
    if (p->spv && p->spv->writes) wrote_memory = 1;
    TICK(3);
    // the rest, said at each draw
    const float vy = gl.flip ? (float)(viewport.y + viewport.h) : (float)viewport.y, vh = gl.flip ? -(float)viewport.h : (float)viewport.h;
    const VkViewport v = {(float)viewport.x, vy, (float)viewport.w, vh, gl.near, gl.far};
    VkRect2D cut = {{0, 0}, {rendering_w, rendering_h}};
    if (gl.scissor_on) {
        int x0 = scissor.x < 0 ? 0 : scissor.x, y0 = scissor.y < 0 ? 0 : scissor.y, x1 = scissor.x + scissor.w, y1 = scissor.y + scissor.h;
        if (x1 > (int)rendering_w) x1 = (int)rendering_w;
        if (y1 > (int)rendering_h) y1 = (int)rendering_h;
        cut = (VkRect2D){{x0, y0}, {x1 > x0 ? (u32)(x1 - x0) : 0, y1 > y0 ? (u32)(y1 - y0) : 0}};
    }
    if (all || memcmp(&told.viewport, &v, sizeof v)) vkCmdSetViewport(cmd, 0, 1, &v), told.viewport = v;
    if (all || memcmp(&told.cut, &cut, sizeof cut)) vkCmdSetScissor(cmd, 0, 1, &cut), told.cut = cut;
    const u32 cull = !gl.cull_on ? VK_CULL_MODE_NONE : gl.cull_face == GL_FRONT ? VK_CULL_MODE_FRONT_BIT : gl.cull_face == GL_BACK ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_AND_BACK;
    const u32 restart = restart_on && (mode == GL_LINE_STRIP || mode == GL_LINE_LOOP || mode == GL_TRIANGLE_STRIP || mode == GL_TRIANGLE_FAN);
    {
        const u32 bounded = bounds_on && bounds_have && t.depth_view;
        const float two[2] = {bounds_least < 0 ? 0 : bounds_least > 1 ? 1 : bounds_least, bounds_most < 0 ? 0 : bounds_most > 1 ? 1 : bounds_most};
        if (all || told.bounds_on != bounded) vkCmdSetDepthBoundsTestEnable(cmd, bounded), told.bounds_on = bounded;
        if (all || memcmp(told.bounds, two, 8)) vkCmdSetDepthBounds(cmd, two[0], two[1]), memcpy(told.bounds, two, 8);
    }
    if (depth_clamps && (all || told.clamp != (u32)clamp_on)) set_depth_clamp(cmd, (VkBool32)clamp_on), told.clamp = (u32)clamp_on;
    if (all || told.restart != restart) vkCmdSetPrimitiveRestartEnable(cmd, restart), told.restart = restart;
    if (all || told.cull != cull) vkCmdSetCullMode(cmd, cull), told.cull = cull;
    // (Vulkan reckons which way round a triangle goes with the sign the other way from OpenGL's, the coordinates being the same)
    if (all || told.front != gl.front_face) vkCmdSetFrontFace(cmd, gl.front_face == GL_CCW ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE), told.front = gl.front_face;
    const u32 depth_test = gl.depth_test && t.depth_view, depth_write = gl.depth_test && gl.depth_write && t.depth_view, stencil_test = gl.stencil_test && t.stencil;
    if (all || told.depth_test != depth_test) vkCmdSetDepthTestEnable(cmd, depth_test), told.depth_test = depth_test;
    if (all || told.depth_write != depth_write) vkCmdSetDepthWriteEnable(cmd, depth_write), told.depth_write = depth_write;
    if (all || told.depth_func != gl.depth_func) vkCmdSetDepthCompareOp(cmd, compare_of(gl.depth_func)), told.depth_func = gl.depth_func;
    if (all || told.stencil_test != stencil_test) vkCmdSetStencilTestEnable(cmd, stencil_test), told.stencil_test = stencil_test;
    for (int k = 0; k < 2; k++) {
        const VkStencilFaceFlags face = k ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
        if (!all && !memcmp(told.stencil[k], &gl.stencil[k], sizeof told.stencil[k])) continue;
        memcpy(told.stencil[k], &gl.stencil[k], sizeof told.stencil[k]);
        vkCmdSetStencilOp(cmd, face, stencil_of(gl.stencil[k].fail), stencil_of(gl.stencil[k].zpass), stencil_of(gl.stencil[k].zfail), compare_of(gl.stencil[k].func));
        vkCmdSetStencilCompareMask(cmd, face, gl.stencil[k].value_mask);
        vkCmdSetStencilWriteMask(cmd, face, gl.stencil[k].write_mask);
        vkCmdSetStencilReference(cmd, face, gl.stencil[k].ref);
    }
    if (all || told.offset_on != (u32)gl.offset_on) vkCmdSetDepthBiasEnable(cmd, gl.offset_on), told.offset_on = (u32)gl.offset_on;
    if (all || told.offset_units != gl.offset_units || told.offset_factor != gl.offset_factor)
        vkCmdSetDepthBias(cmd, gl.offset_units, 0, gl.offset_factor), told.offset_units = gl.offset_units, told.offset_factor = gl.offset_factor;
    if (all || memcmp(told.blend_color, gl.blend_color, 16)) vkCmdSetBlendConstants(cmd, gl.blend_color), memcpy(told.blend_color, gl.blend_color, 16);
    if (t.n && (all || told.ncolor != t.n || memcmp(told.blend, gl.blend, t.n * sizeof told.blend[0]))) {
        VkBool32 on[8];
        VkColorBlendEquationEXT equations[8];
        VkColorComponentFlags masks[8];
        for (u32 k = 0; k < t.n; k++) {
            on[k] = gl.blend[k].on;
            equations[k] = (VkColorBlendEquationEXT){factor_of(gl.blend[k].src), factor_of(gl.blend[k].dst), equation_of(gl.blend[k].eq), factor_of(gl.blend[k].srca),
                                                     factor_of(gl.blend[k].dsta), equation_of(gl.blend[k].eqa)};
            masks[k] = gl.blend[k].mask;
        }
        set_blend_enable(cmd, 0, t.n, on);
        set_blend_equation(cmd, 0, t.n, equations);
        set_write_mask(cmd, 0, t.n, masks);
        told.ncolor = t.n, memcpy(told.blend, gl.blend, t.n * sizeof told.blend[0]);
    }
    TICK(4);
    n_draws++, n_draws_so_far = n_draws, progs_so_far = nowns, pipes_so_far = npipes;
    return 1;
}
void vk_glDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei instances) {
    const u32 indirect = next_indirect;
    next_indirect = 0, draw_indirect = indirect;
    if (draw_ready(mode, (u32)first)) {
        if (indirect && bufs[indirect].own) vkCmdDrawIndirect(cmd, bufs[indirect].own, next_indirect_at, 1, 16);
        else vkCmdDraw(cmd, (u32)count, (u32)instances, (u32)first, next_instance);
    } else n_left++;
    next_instance = 0;
}
static void draw_indexed(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances, GLint base) {
    VkDeviceSize at = 0;
    const u32 indirect = next_indirect;
    const VkBuffer b = buffer_read(gl.element_buffer, ~0u, &at);
    next_indirect = 0, draw_indirect = indirect;
    if (!b || !draw_ready(mode, (u32)base)) {
        n_left++, next_instance = 0;
        return;
    }
    u64 tick_ = armGetSystemTick();
    vkCmdBindIndexBuffer(cmd, b, at + (u64)indices, type == GL_UNSIGNED_BYTE ? VK_INDEX_TYPE_UINT8_EXT : type == GL_UNSIGNED_SHORT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    if (indirect && bufs[indirect].own) vkCmdDrawIndexedIndirect(cmd, bufs[indirect].own, next_indirect_at, 1, 20);
    else vkCmdDrawIndexed(cmd, (u32)count, (u32)instances, 0, base, next_instance);
    next_instance = 0;
    TICK(5);
}
void vk_glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices) { draw_indexed(mode, count, type, indices, 1, 0); }
void vk_glDrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances) { draw_indexed(mode, count, type, indices, instances, 0); }
void vk_glDrawElementsInstancedBaseVertex(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances, GLint base) {
    draw_indexed(mode, count, type, indices, instances, base);
}

// ---------------------------------------------------------------- a picture is shown
void glvk_show(void) {
    Tex *w = &texs[window_tex];
    u64 tick_ = armGetSystemTick();
    u32 index = 0;
    const VkResult got = vkAcquireNextImageKHR(device, swapchain, ~0ull, frames[frame].acquired, VK_NULL_HANDLE, &index);
    acquire_us += armTicksToNs(armGetSystemTick() - tick_) / 1000;
    way_shown();
    if (got < 0) failed("the next picture of the screen's", got);
    rendering_end();
    image_layout(w->im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                              .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                              .image = chain_images[index], .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    const VkImageBlit blit = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{0, 0, 0}, {(int)w->im->w, (int)w->im->h, 1}},
                              .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{0, 0, 0}, {(int)chain_extent.width, (int)chain_extent.height, 1}}};
    vkCmdBlitImage(cmd, w->im->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, chain_images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, b.dstAccessMask = 0, b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gpu_times, frame * 2 + 1);
    commands_submit(frames[frame].acquired, frames[frame].drawn);
    anything = 0;
    const VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &frames[frame].drawn, .swapchainCount = 1,
                                 .pSwapchains = &swapchain, .pImageIndices = &index};
    CHECK("a picture shown", vkQueuePresentKHR(queue, &pi));
    if (serial % 120 == 0) {
        nx2_log("[vk] picture %u: the GPU takes %u us a picture (the longest %u); the drawing waits %u us a picture for it, and %u for the screen\n", (u64)serial, gpu_pictures ? gpu_us / gpu_pictures : 0, gpu_most, wait_us / 120, acquire_us / 120);
        gpu_us = gpu_most = wait_us = acquire_us = 0, gpu_pictures = 0;
    }
    if (serial % 600 == 0) {
        nx2_log("[vk] picture %u: %u draws so far (%u left out), %u pipelines, %u blocks of buffers, %u stretches of the game's memory, %u steps made; handed over %u times\n", (u64)serial, (u64)n_draws, (u64)n_left, (u64)npipes, (u64)nblocks, (u64)nimports, (u64)nsteps, (u64)n_given);
        nx2_log("[vk]   a picture's draws, in us: textures %u, pipeline %u, vertices %u, descriptors %u, the rest said %u, the draw itself %u; showing %u\n",
                armTicksToNs(took[0] / 600) / 1000, armTicksToNs(took[1] / 600) / 1000, armTicksToNs(took[2] / 600) / 1000, armTicksToNs(took[3] / 600) / 1000,
                armTicksToNs(took[4] / 600) / 1000, armTicksToNs(took[5] / 600) / 1000, armTicksToNs(took[6] / 600) / 1000);
        nx2_log("[vk]   %u programs known; draws left for later %u, pipelines waited for %u (%u ms); %u blocks of images' memory, %u pieces alone, %u MB\n", (u64)nowns, (u64)work_left, (u64)work_inline,
                (u64)(work_waited / 1000), (u64)nheaps, (u64)heap_alone, (u64)(heap_bytes >> 20));
        nx2_log("[vk]   the CPU's cache: %u pages put out so far for the GPU (%u were out already), %u stretches it writes not taken back yet\n", cache_pages, cache_passed, (u64)(cache_back_in - cache_back_out));
        memset(took, 0, sizeof took);
    }
    // the next picture: its turn's last commands are waited for, and what was let go at that turn is freed
    frame = (frame + 1) % FRAMES, serial++;
    const u64 waits_ = armGetSystemTick();
    glvk_wait(frames[frame].given, ~0ull);
    wait_us += armTicksToNs(armGetSystemTick() - waits_) / 1000;
    frames[frame].ncmds = 0, stage_used = 0;
    small_turn();
    retired_free(frame);
    pieces_settle();
    commands_begin();
    gpu_begin();
    state_all_new();
    TICK(6);
    {
        // (No more than sixty pictures a second: a game counts its time in pictures, and the screen isn't waited for here. A
        // picture that took longer than a sixtieth isn't held to the screen's next turn either, as it would be if it were.)
        static u64 last;
        const u64 sixtieth = armNsToTicks(16666667ull), now = armGetSystemTick();
        if (last && now - last < sixtieth) svcSleepThread((s64)armTicksToNs(sixtieth - (now - last))), last += sixtieth;
        else last = now;
    }
}
// ---------------------------------------------------------------- what nvn2.c asks of OpenGL to compile a game's own GLSL
// (A game that carries GLSL text has no shaders in the port's file of SPIR-V: there is no compiler of GLSL here. Its programs
// don't link, which nvn2.c says in the log, and nothing is drawn with them.)
GLuint vk_glCreateShader(GLenum kind) { (void)kind; return 0; }
void vk_glShaderSource(GLuint shader, GLsizei count, const GLchar *const *text, const GLint *length) { (void)shader, (void)count, (void)text, (void)length; }
void vk_glCompileShader(GLuint shader) { (void)shader; }
void vk_glGetShaderiv(GLuint shader, GLenum name, GLint *out) { (void)shader, (void)name; *out = 0; }
void vk_glGetShaderInfoLog(GLuint shader, GLsizei room, GLsizei *length, GLchar *out) { (void)shader; if (room > 0) snprintf(out, (size_t)room, "no GLSL compiler over Vulkan"); if (length) *length = 0; }
void vk_glDeleteShader(GLuint shader) { (void)shader; }
GLuint vk_glCreateProgram(void) { return 0; }
void vk_glAttachShader(GLuint program, GLuint shader) { (void)program, (void)shader; }
void vk_glLinkProgram(GLuint program) { (void)program; }
void vk_glGetProgramiv(GLuint program, GLenum name, GLint *out) { (void)program, (void)name; *out = 0; }
void vk_glGetProgramInfoLog(GLuint program, GLsizei room, GLsizei *length, GLchar *out) { (void)program; if (room > 0) snprintf(out, (size_t)room, "no GLSL compiler over Vulkan"); if (length) *length = 0; }
GLint vk_glGetUniformLocation(GLuint program, const GLchar *name) { (void)program, (void)name; return -1; }
void vk_glUniform1i(GLint location, GLint value) { (void)location, (void)value; }
void vk_glGetUniformIndices(GLuint program, GLsizei count, const GLchar *const *names, GLuint *out) { (void)program, (void)names; for (int k = 0; k < count; k++) out[k] = GL_INVALID_INDEX; }
void vk_glGetActiveUniformsiv(GLuint program, GLsizei count, const GLuint *indices, GLenum name, GLint *out) { (void)program, (void)indices, (void)name; for (int k = 0; k < count; k++) out[k] = 0; }
void vk_glGetActiveUniformBlockiv(GLuint program, GLuint block, GLenum name, GLint *out) { (void)program, (void)block, (void)name; *out = 0; }
void vk_glGetActiveUniformBlockName(GLuint program, GLuint block, GLsizei room, GLsizei *length, GLchar *out) { (void)program, (void)block; if (room > 0) out[0] = 0; if (length) *length = 0; }
void vk_glGetProgramInterfaceiv(GLuint program, GLenum interface, GLenum name, GLint *out) { (void)program, (void)interface, (void)name; *out = 0; }
void vk_glUniformBlockBinding(GLuint program, GLuint block, GLuint binding) { (void)program, (void)block, (void)binding; }
// (and what it asks for beside drawing: it is done in other ways over Vulkan, or not at all)
void vk_glBeginQuery(GLenum target, GLuint id) { (void)target, (void)id; }
void vk_glEndQuery(GLenum target) { (void)target; }
void vk_glGenQueries(GLsizei n, GLuint *out) { for (int k = 0; k < n; k++) out[k] = 1; }
void vk_glGetQueryObjectuiv(GLuint id, GLenum name, GLuint *out) { (void)id, (void)name; *out = 1; }
void vk_glBindImageTexture(GLuint unit, GLuint texture, GLint level, GLboolean layered, GLint layer, GLenum access, GLenum format) { (void)unit, (void)texture, (void)level, (void)layered, (void)layer, (void)access, (void)format; }
GLsync vk_glFenceSync(GLenum condition, GLbitfield flags) { (void)condition, (void)flags; return NULL; }
GLenum vk_glClientWaitSync(GLsync sync, GLbitfield flags, GLuint64 timeout) { (void)sync, (void)flags, (void)timeout; return GL_ALREADY_SIGNALED; }
void vk_glDeleteSync(GLsync sync) { (void)sync; }
void vk_glFlush(void) {}
void vk_glFinish(void) {}
void vk_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { for (u32 k = 0; k < 8; k++) vk_glColorMaski(k, r, g, b, a); }
void vk_glCopyBufferSubData(GLenum from, GLenum to, GLintptr a, GLintptr b, GLsizeiptr size) { (void)from, (void)to, (void)a, (void)b, (void)size; }
void vk_glDispatchCompute(GLuint x, GLuint y, GLuint z) { (void)x, (void)y, (void)z; }
void vk_glDrawArrays(GLenum mode, GLint first, GLsizei count) { vk_glDrawArraysInstanced(mode, first, count, 1); }
void *vk_glMapBufferRange(GLenum target, GLintptr offset, GLsizeiptr size, GLbitfield access) { (void)target, (void)offset, (void)size, (void)access; return NULL; }
GLboolean vk_glUnmapBuffer(GLenum target) { (void)target; return 1; }
void vk_glMemoryBarrier(GLbitfield what) { (void)what; }
void vk_glUniform1f(GLint location, GLfloat value) { (void)location, (void)value; }
void vk_glGetFloatv(GLenum name, GLfloat *out) { (void)name; *out = 0; }
void vk_glGetBufferParameteriv(GLenum target, GLenum name, GLint *out) { (void)name; *out = (GLint)bufs[*bound_buffer(target)].size; }
void vk_glGetActiveUniform(GLuint program, GLuint index, GLsizei room, GLsizei *length, GLint *size, GLenum *type, GLchar *name) { (void)program, (void)index; if (room > 0) name[0] = 0; if (length) *length = 0; *size = 0, *type = 0; }
void vk_glGetAttachedShaders(GLuint program, GLsizei room, GLsizei *count, GLuint *out) { (void)program, (void)room, (void)out; if (count) *count = 0; }
void vk_glGetShaderSource(GLuint shader, GLsizei room, GLsizei *length, GLchar *out) { (void)shader; if (room > 0) out[0] = 0; if (length) *length = 0; }
GLboolean vk_glIsProgram(GLuint id) { return id && id < PROGS && progs[id].used; }
void vk_glBeginTransformFeedback(GLenum mode) { (void)mode; }
void vk_glEndTransformFeedback(void) {}
void vk_glTransformFeedbackVaryings(GLuint program, GLsizei count, const GLchar *const *names, GLenum mode) { (void)program, (void)count, (void)names, (void)mode; }
#else
// (no Vulkan headers: the host's own OpenGL, every routed call a stub)
#define NX2_ROUTE_STUBS 1
#include <switch.h>
#include <GLES3/gl32.h>
#include "nx2.h"
#define nx2_vulkan 1
#include "glvk_route.h"
int nx2_vulkan = 0;
void glvk_start(int w, int h, const char *pack) { (void)w, (void)h, (void)pack; }
void glvk_caps(const char *path) { (void)path; }
void glvk_show(void) {}
void glvk_flip(int on) { (void)on; }
void glvk_depth_zero(int on) { (void)on; }
u32 glvk_program(u64 a, u64 b, u32 c, u32 need[32], u8 units[24][2], u32 kind[24], int *n, u32 *st, u16 *at) { (void)a, (void)b, (void)c, (void)need, (void)units, (void)kind, (void)n, (void)st, (void)at; return 0; }
void vk_glActiveTexture(GLenum texture) {}
void vk_glAttachShader(GLuint program, GLuint shader) {}
void vk_glBindBuffer(GLenum target, GLuint buffer) {}
void vk_glBindBufferBase(GLenum target, GLuint index, GLuint buffer) {}
void vk_glBindBufferRange(GLenum target, GLuint index, GLuint buffer, GLintptr offset, GLsizeiptr size) {}
void vk_glBindFramebuffer(GLenum target, GLuint framebuffer) {}
void vk_glBindSampler(GLuint unit, GLuint sampler) {}
void vk_glBindTexture(GLenum target, GLuint texture) {}
void vk_glBindVertexArray(GLuint array) {}
void vk_glBlendColor(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha) {}
void vk_glBlendEquationSeparatei(GLuint buf, GLenum modeRGB, GLenum modeAlpha) {}
void vk_glBlendFuncSeparatei(GLuint buf, GLenum srcRGB, GLenum dstRGB, GLenum srcAlpha, GLenum dstAlpha) {}
void vk_glBlitFramebuffer(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter) {}
void vk_glBufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage) {}
void vk_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void *data) {}
GLenum vk_glCheckFramebufferStatus(GLenum target) { return 0; }
void vk_glClearBufferfv(GLenum buffer, GLint drawbuffer, const GLfloat *value) {}
void vk_glClearBufferiv(GLenum buffer, GLint drawbuffer, const GLint *value) {}
void vk_glColorMaski(GLuint index, GLboolean r, GLboolean g, GLboolean b, GLboolean a) {}
void vk_glCompileShader(GLuint shader) {}
void vk_glCompressedTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLsizei imageSize, const void *data) {}
void vk_glCompressedTexSubImage3D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLsizei imageSize, const void *data) {}
void vk_glCopyImageSubData(GLuint srcName, GLenum srcTarget, GLint srcLevel, GLint srcX, GLint srcY, GLint srcZ, GLuint dstName, GLenum dstTarget, GLint dstLevel, GLint dstX, GLint dstY, GLint dstZ, GLsizei srcWidth, GLsizei srcHeight, GLsizei srcDepth) {}
GLuint vk_glCreateProgram(void) { return 0; }
GLuint vk_glCreateShader(GLenum type) { return 0; }
void vk_glCullFace(GLenum mode) {}
void vk_glDeleteBuffers(GLsizei n, const GLuint *buffers) {}
void vk_glDeleteFramebuffers(GLsizei n, const GLuint *framebuffers) {}
void vk_glDeleteProgram(GLuint program) {}
void vk_glDeleteShader(GLuint shader) {}
void vk_glDeleteTextures(GLsizei n, const GLuint *textures) {}
void vk_glDepthFunc(GLenum func) {}
void vk_glDepthMask(GLboolean flag) {}
void vk_glDepthRangef(GLfloat n, GLfloat f) {}
void vk_glDisable(GLenum cap) {}
void vk_glDisableVertexAttribArray(GLuint index) {}
void vk_glDisablei(GLenum target, GLuint index) {}
void vk_glDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei instancecount) {}
void vk_glDrawBuffers(GLsizei n, const GLenum *bufs) {}
void vk_glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices) {}
void vk_glDrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instancecount) {}
void vk_glDrawElementsInstancedBaseVertex(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instancecount, GLint basevertex) {}
void vk_glEnable(GLenum cap) {}
void vk_glEnableVertexAttribArray(GLuint index) {}
void vk_glEnablei(GLenum target, GLuint index) {}
void vk_glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) {}
void vk_glFramebufferTextureLayer(GLenum target, GLenum attachment, GLuint texture, GLint level, GLint layer) {}
void vk_glFrontFace(GLenum mode) {}
void vk_glGenBuffers(GLsizei n, GLuint *buffers) {}
void vk_glGenFramebuffers(GLsizei n, GLuint *framebuffers) {}
void vk_glGenSamplers(GLsizei count, GLuint *samplers) {}
void vk_glGenTextures(GLsizei n, GLuint *textures) {}
void vk_glGenVertexArrays(GLsizei n, GLuint *arrays) {}
void vk_glGetActiveUniformBlockName(GLuint program, GLuint uniformBlockIndex, GLsizei bufSize, GLsizei *length, GLchar *uniformBlockName) {}
void vk_glGetActiveUniformBlockiv(GLuint program, GLuint uniformBlockIndex, GLenum pname, GLint *params) {}
void vk_glGetActiveUniformsiv(GLuint program, GLsizei uniformCount, const GLuint *uniformIndices, GLenum pname, GLint *params) {}
void vk_glGetBooleanv(GLenum pname, GLboolean *data) {}
GLenum vk_glGetError(void) { return 0; }
void vk_glGetIntegerv(GLenum pname, GLint *data) {}
void vk_glGetProgramInfoLog(GLuint program, GLsizei bufSize, GLsizei *length, GLchar *infoLog) {}
void vk_glGetProgramInterfaceiv(GLuint program, GLenum programInterface, GLenum pname, GLint *params) {}
void vk_glGetProgramiv(GLuint program, GLenum pname, GLint *params) {}
void vk_glGetShaderInfoLog(GLuint shader, GLsizei bufSize, GLsizei *length, GLchar *infoLog) {}
void vk_glGetShaderiv(GLuint shader, GLenum pname, GLint *params) {}
const GLubyte * vk_glGetString(GLenum name) { return 0; }
void vk_glGetUniformIndices(GLuint program, GLsizei uniformCount, const GLchar *const*uniformNames, GLuint *uniformIndices) {}
GLint vk_glGetUniformLocation(GLuint program, const GLchar *name) { return 0; }
GLboolean vk_glIsEnabled(GLenum cap) { return 0; }
void vk_glLinkProgram(GLuint program) {}
void vk_glPixelStorei(GLenum pname, GLint param) {}
void vk_glPolygonOffset(GLfloat factor, GLfloat units) {}
void vk_glReadBuffer(GLenum src) {}
void vk_glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void *pixels) {}
void vk_glSamplerParameterf(GLuint sampler, GLenum pname, GLfloat param) {}
void vk_glSamplerParameterfv(GLuint sampler, GLenum pname, const GLfloat *param) {}
void vk_glSamplerParameteri(GLuint sampler, GLenum pname, GLint param) {}
void vk_glScissor(GLint x, GLint y, GLsizei width, GLsizei height) {}
void vk_glShaderSource(GLuint shader, GLsizei count, const GLchar *const*string, const GLint *length) {}
void vk_glStencilFuncSeparate(GLenum face, GLenum func, GLint ref, GLuint mask) {}
void vk_glStencilMask(GLuint mask) {}
void vk_glStencilMaskSeparate(GLenum face, GLuint mask) {}
void vk_glStencilOpSeparate(GLenum face, GLenum sfail, GLenum dpfail, GLenum dppass) {}
void vk_glTexParameteri(GLenum target, GLenum pname, GLint param) {}
void vk_glTexStorage2D(GLenum target, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height) {}
void vk_glTexStorage3D(GLenum target, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height, GLsizei depth) {}
void vk_glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels) {}
void vk_glTexSubImage3D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type, const void *pixels) {}
void vk_glUniform1i(GLint location, GLint v0) {}
void vk_glUniformBlockBinding(GLuint program, GLuint uniformBlockIndex, GLuint uniformBlockBinding) {}
void vk_glUseProgram(GLuint program) {}
void vk_glVertexAttribDivisor(GLuint index, GLuint divisor) {}
void vk_glVertexAttribI4ui(GLuint index, GLuint x, GLuint y, GLuint z, GLuint w) {}
void vk_glVertexAttribIPointer(GLuint index, GLint size, GLenum type, GLsizei stride, const void *pointer) {}
void vk_glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void *pointer) {}
void vk_glViewport(GLint x, GLint y, GLsizei width, GLsizei height) {}
#endif
#endif
