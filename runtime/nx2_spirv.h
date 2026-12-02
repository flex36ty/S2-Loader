// SPDX-License-Identifier: GPL-3.0-or-later
// The game's shaders made into Vulkan's, on the console (nx2_spirv.cpp); for C and C++ alike.
#ifndef NX2_SPIRV_H
#define NX2_SPIRV_H
#ifdef __cplusplus
extern "C" {
#endif
enum { NX2_SPIRV_BLOCK, NX2_SPIRV_STORAGE, NX2_SPIRV_TEXTURE_BUFFER, NX2_SPIRV_IMAGE_BUFFER, NX2_SPIRV_TEXTURE, NX2_SPIRV_IMAGE, NX2_SPIRV_THINGS = 256 };
typedef struct {
    const unsigned char *data;  // (as NVN is given it: the header at 30, the code from 80)
    unsigned size, constants;   // (constants: where the shader's own begin, 0: it has none)
    unsigned texture_bank;      // which bank of constants the handles of textures are in
    const unsigned *compute;    // (five numbers of a compute shader's: its group's size, its own memory's and the group's; NULL: it isn't one)
    unsigned start;             // (a compute shader's code begins here; 0: where it is known to)
} Nx2SpirvIn;
typedef struct {
    unsigned char attribute[32];  // 0 a number with a point, 1 whole with a sign, 2 whole without, 3 and 4 the same to be made ones with a point, 5 none
    int depth_minus_one_to_one, y_negate;
    unsigned topology;            // (Vulkan's numbers for them)
    float point_size;
    unsigned alpha_test;          // (0: none; else 1 + the recompiler's number)
    float alpha_reference;
    unsigned color_unsigned, color_signed;  // (a bit for each target of whole numbers)
    int dual_source;
    unsigned (*texture_type)(void *of, unsigned handle);
    void *of;
} Nx2SpirvState;
typedef struct {
    int int8, int16, int64, float16, float64, storage8, storage16, workgroup_layout, layer, typeless_loads, atomic64, depth_clip_control, flush16, flush32, keep16, keep32;
    unsigned ssbo_alignment;
} Nx2SpirvHost;
typedef struct {
    unsigned char stage, kind;
    unsigned short count;
    unsigned binding, a, b, c, d;  // (a block: its bank and its size. Else: the bank and the place in it its address or handle is at, and what it is; d: where its sampler's own handle is)
} Nx2SpirvThing;
typedef struct {
    struct {
        unsigned *words, count, kind;
    } stage[5];
    unsigned stages, things, bindings, attributes, colors, rescaling;
    Nx2SpirvThing thing[NX2_SPIRV_THINGS];
    char why[160];
} Nx2SpirvOut;
int nx2_spirv_make(const Nx2SpirvIn *in, unsigned stages, const Nx2SpirvState *state, const Nx2SpirvHost *host, Nx2SpirvOut *out);
void nx2_spirv_free(Nx2SpirvOut *out);
#ifdef __cplusplus
}
#endif
#endif
