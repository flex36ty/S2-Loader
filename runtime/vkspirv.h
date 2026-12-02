// Programs of Vulkan's made of the game's own shaders, on the console (part of glvk.c; and of a PC's test, build/vkdirect/t_pipes.c, which has
// what it needs of Vulkan and of the port declared before it). The shaders' words come from build/eden-glue/nx2_spirv.cpp with a list of what each
// number is that they read; here that list becomes a layout of descriptors, and the places NVN's side (nvn2.c) knows those things by: a uniform
// block by stage and slot, a storage buffer by stage and slot, a texture by stage and where its handle lies.
#include "nx2_spirv.h"

#define SPV_ROOM 48u       // how many things a program of these may read
#define SPV_PUSHED 32u     // how many of them can be said beside the commands; the rest have a set of their own
#define SPV_WAYS 16u        // how many ways a program is made: by how its attributes are given, how deep clip space is, whether it draws points

typedef struct {
    u8 kind, stage, set, at;  // (kind: nx2_spirv.h's; at: which uniform, storage or unit of OpenGL's it is)
    u32 binding, size;
} SpvThing;
typedef struct {
    u32 whole, flags;         // (two bits an attribute; 1: depth from 0, 2: points, 4: two colors blended; from bit 8 and 16, which targets are whole numbers)
    VkShaderModule module[2];
    int failed;
} SpvWay;
typedef struct SpvProg {
    u64 key[2];
    const u8 *raw[2];
    u32 raw_size[2], constants[2];
    u32 things, attributes, colors, sets, pushed;
    SpvThing thing[SPV_ROOM];
    VkDescriptorSetLayout layouts[2];
    VkPipelineLayout layout;
    SpvWay way[SPV_WAYS];
    u32 ways, writes;  // (writes: a draw with it writes into storage)
} SpvProg;
// what nvn2.c wants to know of a program
typedef struct {
    u32 need[32], shader_constants, zeros;  // (zeros: which stages read the driver's own bank, which is given zeros)
    u32 units;
    struct {
        u8 stage, index, bank, sampler;
        u32 at, gl_kind;
    } unit[24];
    u32 storages;
    struct {
        u8 binding, written;
        s8 source;
    } storage[16];
} SpvTold;

static Nx2SpirvHost spv_host = {0};
// one of the two ways round each of a pipeline's numbers is made in: 0 when it isn't
static int spv_words(const SpvProg *p, u32 whole, u32 flags, Nx2SpirvOut *out) {
    Nx2SpirvIn in[2];
    u32 n = 0;
    for (u32 k = 0; k < 2; k++)
        if (p->raw[k]) in[n++] = (Nx2SpirvIn){.data = p->raw[k], .size = p->raw_size[k], .constants = p->constants[k], .texture_bank = 2};
    Nx2SpirvState s;
    memset(&s, 0, sizeof s);
    for (u32 k = 0; k < 16; k++) s.attribute[k] = (whole >> (2 * k) & 3) == 1 ? 2 : (whole >> (2 * k) & 3) == 2 ? 1 : 0;
    s.depth_minus_one_to_one = !(flags & 1);
    s.topology = flags & 2 ? 0 : 3;
    s.point_size = 1.0f;
    s.dual_source = (flags & 4) != 0, s.color_unsigned = flags >> 8 & 255, s.color_signed = flags >> 16 & 255;
    return n && !nx2_spirv_make(in, n, &s, &spv_host, out);
}
static u32 spv_kind(u32 told) {  // (what the recompiler says of a texture, as OpenGL names it)
    switch (told & 0xFF) {
    case 1: return GL_TEXTURE_2D_ARRAY;       // ColorArray1D
    case 3: return GL_TEXTURE_2D_ARRAY;       // ColorArray2D
    case 4: return GL_TEXTURE_3D;             // Color3D
    case 5: return GL_TEXTURE_CUBE_MAP;       // ColorCube
    case 6: return GL_TEXTURE_CUBE_MAP_ARRAY; // ColorArrayCube
    default: return GL_TEXTURE_2D;
    }
}
// (an attribute, a block, a texture that the port has no place for: the program isn't made, and why is said)
#define SPV_NO(...) do { SPV_SAY(__VA_ARGS__); goto no; } while (0)
static SpvProg *spv_program(const u64 key[2], const u8 *const raw[2], const u32 raw_size[2], const u32 constants[2], SpvTold *told) {
    Nx2SpirvOut out;
    memset(&out, 0, sizeof out);
    SpvProg *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    memset(told, 0, sizeof *told);
    for (u32 k = 0; k < 2; k++) p->key[k] = key[k], p->raw[k] = raw[k], p->raw_size[k] = raw_size[k], p->constants[k] = constants[k];
    memset(&out, 0, sizeof out);
    if (!spv_words(p, 0, 1, &out)) SPV_NO("[vk] the shaders %llx, %llx can't be made into Vulkan's: %s\n", (unsigned long long)key[0], (unsigned long long)key[1], out.why);
    p->attributes = out.attributes & 0xFFFF, p->colors = out.colors;
    if (out.attributes >> 16) SPV_NO("[vk] the vertex shader %llx reads attributes above the sixteenth (%x)\n", (unsigned long long)key[0], out.attributes);
    for (u32 k = 0; k < out.things; k++) {
        const Nx2SpirvThing *t = &out.thing[k];
        const u32 stage = t->stage == 4;  // (the recompiler's stages: 0 the vertices', 4 the pixels')
        if (p->things + t->count > SPV_ROOM) SPV_NO("[vk] the shaders %llx, %llx read more than %u things\n", (unsigned long long)key[0], (unsigned long long)key[1], SPV_ROOM);
        SpvThing *x = &p->thing[p->things];
        *x = (SpvThing){.kind = t->kind, .stage = (u8)stage, .binding = t->binding};
        if (t->kind == NX2_SPIRV_BLOCK) {
            // (a block of several: each its own)
            for (u32 j = 0; j < t->count; j++) {
                const u32 bank = t->a + j;
                u32 at;
                if (bank == 1) at = stage * 16 + 15, told->shader_constants |= 1u << stage;
                else if (bank >= 3 && bank < 18) at = stage * 16 + bank - 3;
                else if (bank == 0) at = 32 + stage, told->zeros |= 1u << stage;
                else SPV_NO("[vk] a shader of %llx, %llx reads bank %u of constants\n", (unsigned long long)key[0], (unsigned long long)key[1], bank);
                p->thing[p->things + j] = (SpvThing){.kind = t->kind, .stage = (u8)stage, .at = (u8)at, .binding = t->binding + j, .size = t->b ? t->b : 65536};
                if (at < 32) told->need[at] = t->b ? t->b : 65536;
            }
            p->things += t->count;
        } else if (t->kind == NX2_SPIRV_STORAGE) {
            const u32 base = stage ? 0x510 : 0x110;
            for (u32 j = 0; j < t->count; j++) {
                const u32 where = t->b + j * 16;
                const int slot = t->a == 0 && where >= base && where < base + 0x100 && !((where - base) & 15) ? (int)(where - base) >> 4 : -1;
                if (told->storages >= 16) SPV_NO("[vk] the shaders %llx, %llx read more than sixteen storage buffers\n", (unsigned long long)key[0], (unsigned long long)key[1]);
                p->thing[p->things + j] = (SpvThing){.kind = t->kind, .stage = (u8)stage, .at = (u8)told->storages, .binding = t->binding + j};
                p->writes |= t->c != 0, told->storage[told->storages].written = t->c != 0;
                told->storage[told->storages].binding = (u8)told->storages, told->storage[told->storages].source = (s8)(slot < 0 ? -1 : (int)stage * 16 + slot);
                told->storages++;
            }
            p->things += t->count;
        } else if (t->kind == NX2_SPIRV_TEXTURE) {
            if (t->count != 1) SPV_NO("[vk] the shaders %llx, %llx read a row of %u textures\n", (unsigned long long)key[0], (unsigned long long)key[1], t->count);
            if (told->units >= 24) SPV_NO("[vk] the shaders %llx, %llx read more than twenty-four textures\n", (unsigned long long)key[0], (unsigned long long)key[1]);
            const u32 word = t->b / 4, u = told->units;
            told->unit[u].stage = (u8)stage, told->unit[u].sampler = 255, told->unit[u].gl_kind = spv_kind(t->c);
            if (t->a != 2) {
                if (t->a < 3 || t->a >= 17) SPV_NO("[vk] a texture's handle is in bank %u\n", t->a);
                told->unit[u].bank = (u8)(1 + stage * 16 + t->a - 3), told->unit[u].at = t->b;
            } else if (word >= 90 && !(word & 1)) {
                told->unit[u].index = (u8)(41 + (word - 90) / 2);
                if (t->c >> 10 & 1) told->unit[u].sampler = (u8)((t->d / 4 - 91) / 2 & 31);
            } else if (word >= 8 && !(word & 1)) {
                told->unit[u].index = (u8)((word - 8) / 2);
            } else {
                SPV_NO("[vk] a texture's handle is at %u of the bank of handles\n", t->b);
            }
            x->at = (u8)u, told->units++, p->things++;
        } else {
            SPV_NO("[vk] the shaders %llx, %llx read a thing of kind %u, which there is no place for yet\n", (unsigned long long)key[0], (unsigned long long)key[1], t->kind);
        }
    }
    {
        VkDescriptorSetLayoutBinding b[SPV_ROOM];
        for (u32 k = 0; k < p->things; k++) {
            const SpvThing *t = &p->thing[k];
            b[k] = (VkDescriptorSetLayoutBinding){t->binding, t->kind == NX2_SPIRV_BLOCK ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : t->kind == NX2_SPIRV_STORAGE ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                  1, t->stage ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT, NULL};
        }
        // (the shaders know one set: all of it is said beside the commands where it is few enough, and has sets given out where it isn't)
        p->pushed = p->things <= SPV_PUSHED;
        const VkDescriptorSetLayoutCreateInfo si = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .flags = p->pushed ? VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR : 0, .bindingCount = p->things, .pBindings = b};
        VkResult r = vkCreateDescriptorSetLayout(device, &si, NULL, &p->layouts[0]);
        const VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = p->layouts};
        if (r >= 0) r = vkCreatePipelineLayout(device, &li, NULL, &p->layout);
        if (r < 0) SPV_NO("[vk] a layout of %u things isn't made: %d\n", p->things, (int)r);
        p->sets = 1;
    }
    nx2_spirv_free(&out);
    return p;
no:
    nx2_spirv_free(&out);
    if (p->layouts[0]) vkDestroyDescriptorSetLayout(device, p->layouts[0], NULL);
    free(p);
    return NULL;
}
// The two modules of a program, the way this draw wants it. NULL: not to be had.
static SpvWay *spv_way(SpvProg *p, u32 whole, u32 flags) {
    for (u32 k = 0; k < 16; k++)
        if (!(p->attributes >> k & 1)) whole &= ~(3u << (2 * k));  // (what isn't read makes no difference)
    for (u32 k = 0; k < p->ways; k++)
        if (p->way[k].whole == whole && p->way[k].flags == flags) return p->way[k].failed ? NULL : &p->way[k];
    if (p->ways >= SPV_WAYS) return NULL;
    Nx2SpirvOut out;
    memset(&out, 0, sizeof out);
    SpvWay *w = &p->way[p->ways++];
    *w = (SpvWay){.whole = whole, .flags = flags};
    if (!spv_words(p, whole, flags, &out)) {
        w->failed = 1;
        return NULL;
    }
    for (u32 k = 0; k < out.stages && k < 2; k++) {
        const VkShaderModuleCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = (size_t)out.stage[k].count * 4, .pCode = out.stage[k].words};
        if (vkCreateShaderModule(device, &ci, NULL, &w->module[out.stage[k].kind == 4]) < 0) w->failed = 1;
    }
    nx2_spirv_free(&out);
    return w->failed ? NULL : w;
}
static void spv_free(SpvProg *p) {
    for (u32 k = 0; k < p->ways; k++)
        for (u32 j = 0; j < 2; j++)
            if (p->way[k].module[j]) vkDestroyShaderModule(device, p->way[k].module[j], NULL);
    vkDestroyPipelineLayout(device, p->layout, NULL);
    vkDestroyDescriptorSetLayout(device, p->layouts[0], NULL);
    free(p);
}
