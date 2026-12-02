// A Switch 2's graphics for a Switch game that draws with NVN, as far as a game needs it. NVN is the Switch's
// own graphics API: the game asks for each of its functions by name (nvnBootstrapLoader, then nvnDeviceGetProcAddress) and the SDK's
// answer is a driver that speaks to the Switch's GPU through a service a Switch 2 refuses a homebrew program. So the names are
// answered here instead, with functions that do the same work through the host's OpenGL ES (ounce-devkit's, over Vulkan).
//
// What makes that possible for this game, and not yet for most: it uses 105 of NVN's functions, the plain ones (measured, 2026-11-23),
// and it compiles its shaders from GLSL text it carries, at run time, with the compiler in one of its modules (glslcCompile). That
// call is watched for the text, which, changed a little (below), is what the host's OpenGL is given. A game whose shaders come already
// compiled for the Switch's GPU has nothing here to draw with.
//
// How it is laid out. NVN's functions only write things down: they are called on the game's thread, where no host library may run
// (the thread-local region is the SDK's). A command buffer's commands go into a list; nvnQueueSubmitCommands hands the list to one
// function that runs as the host (nx2_host_call) and does all the OpenGL. NVN's objects are the game's memory, of sizes this code
// doesn't know for certain, so little is kept in them: a number that names a record here, or, for the small state objects, their
// few values packed in the 4 or 8 bytes they are known to have.
// Buffers are memory the game gave (a memory pool): an NVN "buffer address" is, here, the pointer itself. Their contents are read
// when the commands run, which is when the GPU would have read them.
#ifdef __SWITCH2__
#include <arm_neon.h>
#include <switch.h>

#include <EGL/egl.h>
#include <GLES3/gl32.h>
// The port's own OpenGL over Vulkan (glvk.c), used in the host's stead when <folder>/vulkan is on the card: every gl function
// called below goes to it then (glvk_route.h), and the few things OpenGL has no word for are said to it by name.
#include "glvk_route.h"
void glvk_start(int w, int h, const char *pack);
void glvk_caps(const char *path);
void glvk_show(void);
void glvk_flip(int on);
void glvk_depth_zero(int on);
typedef struct {  // (vkspirv.h's SpvTold)
    u32 need[32], shader_constants, zeros;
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
} OwnTold;
int glvk_spirv(void);
typedef struct {  // (vkdirect.h's StepTold)
    u32 blocks, storages, units;
    u8 block[18];
    struct {
        u8 written;
        s8 slot;
        u16 offset;
    } storage[16];
    struct {
        u8 index, bank, sampler, pad;
        u32 at, gl_kind;
    } unit[16];
} OwnStep;
u32 glvk_step(u64 key, const u8 *raw, u32 size, u32 constants, u32 start, const u32 numbers[5], OwnStep *told);
void glvk_step_block(u32 bank, u32 name, u32 at, u32 size);
void glvk_step_numbers(u32 bank, const void *from, u32 size);
void glvk_step_storage(u32 k, u32 name, u32 at, u32 size);
void glvk_step_unit(u32 k, u32 tex, u32 samp);
int glvk_step_run(u32 id, u32 gx, u32 gy, u32 gz, u32 indirect, u32 indirect_at);
u32 glvk_direct(const void *at, u64 size, u64 pool_from, u64 pool_to, u32 *offset);
void glvk_direct_gone(u64 from, u64 to);
u32 glvk_storage_align(void);
int glvk_copy(u32 from, u32 from_at, u32 to, u32 to_at, u64 size);
int glvk_fill(u32 to, u32 to_at, u64 size, u32 word);
int glvk_update(u32 to, u32 to_at, u64 size, const void *from);
int glvk_copy_out(u32 tex, u32 level, u32 layer, int x, int y, int w, int h, u32 bytes, u32 name, u32 at);
void glvk_instances_from(u32 first);
void glvk_indirect(u32 name, u32 at, u32 by_gpu);
void glvk_give(void);
void glvk_may_wait(int on);
u32 glvk_number(u32 tex);
void glvk_stencil_read(u32 tex);
void glvk_sampler_more(u32 id, float bias, float anisotropy, u32 reduction);
void glvk_depth_bounds(int on, float least, float most);
void glvk_barrier(u32 bits);
extern int vk_way;
void glvk_list(void);
void glvk_no_target(void);
void glvk_out(const void *at, u64 size);
void glvk_back(u64 from, u64 size);
void glvk_back_look(void);
void glvk_cache_lines(u64 from, u64 size);
void glvk_cache_done(void);
int glvk_copy_in(u32 tex, u32 level, u32 layer, int x, int y, int w, int h, u32 bytes, u32 name, u32 at);
int glvk_done(u64 number);
int glvk_wait(u64 number, u64 ns);
u64 glvk_given(void);
static int pool_holds(const void *from, u64 size);
static u32 vk_direct(const void *at, u64 size, u32 *offset);
static void gpu_wrote(const u8 *from, u64 size);
static int gpu_wrote_any(const u8 *from, u64 size);
u32 glvk_program_own(const u64 key[2], const u8 *const raw[2], const u32 size[2], const u32 constants[2], OwnTold *told);
u32 glvk_program(u64 vs_key, u64 fs_key, u32 packed, u32 need[32], u8 units[24][2], u32 unit_kind[24], int *nunits, u32 *storage, u16 *attrs);
void vk_glTextureView(GLuint id, GLenum target, GLuint of, GLenum internal, GLuint level0, GLuint levels, GLuint layer0, GLuint layers);
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "nx2.h"
#ifdef NX2_BUILT_NUP
#include "nupbuilt.h"
#endif

#ifndef NX2_NAME
#define NX2_NAME "game"
#endif

#define SAY(n, ...) \
    do { \
        static u32 said_; \
        if (said_ < (n)) said_++, nx2_log(__VA_ARGS__); \
    } while (0)

// ---------------------------------------------------------------- the records
#define NVN_MAGIC 0x324E564Eu  // "NVN2"
typedef struct {
    u8 *mem;
    u64 size;
    u32 flags;
} PoolBuilder;
typedef struct {
    u32 magic, flags;
    u8 *mem;
    u64 size;
} Pool;
typedef struct {
    Pool *pool;
    s64 offset;
    u64 size;
} BufferBuilder;
// (The offset at 0x18 and the size at 0x20, where NVN has them: an engine's own code may write them there to move a buffer along
// its pool, with no call. The address is worked out from them each time it is asked.)
typedef struct {
    Pool *pool;
    u64 kept[2];
    s64 offset;
    u64 size;
} Buffer;
_Static_assert(sizeof(Buffer) == 0x28 && __builtin_offsetof(Buffer, offset) == 0x18, "a buffer, as NVN lays it out");
typedef struct {
    u32 flags, format, target;
    s32 w, h;
    u8 samples, depth_mode, deep;  // (deep: a packaged 3D texture's block depth, its log2)
    Pool *pool;
    s64 offset, stride;
    s32 depth, levels;
    s32 block;  // the first level's block height (its log2) as a packaged texture says it, or -1: worked out from the size
    u8 swizzle[4];  // which channel each of red, green, blue and alpha is read from (NVN's numbers: 0 zero, 1 one, 2 to 5 the four)
    const u8 *data;  // a packaged texture's texels, where the game holds them: copied into the texture's own memory as it is made
} TextureBuilder;
_Static_assert(sizeof(TextureBuilder) == 72, "no larger than it was: it is the game's memory");
typedef struct {
    u32 magic, id;
} Named;  // a texture, a sampler, a program, a command buffer: the place of its record
typedef struct {
    u32 min, mag, ws, wt, wr;
    u32 compare, compare_func;  // (1: the texture's depth is compared with a number, by this comparison; shadows)
    float lod_min, lod_max, lod_bias, border[4], anisotropy;
    u32 reduction;  // (of the texels a filter takes: 0 averaged, 1 the least of them, 2 the most)
} SamplerBuilder;
typedef struct {
    u32 count, pad;
    Named *tex[4];
} WindowBuilder;
typedef struct {
    u32 magic, count, tex[4], current;
} Window;

enum { F_RGBA8 = 37, F_DEPTH16 = 50, F_DEPTH24 = 51, F_DEPTH32F = 52, F_DEPTH24_STENCIL8 = 53, F_DEPTH32F_STENCIL8 = 54 };
// (0x10: its rows lie one after another; 0x40: so do those of one that may be drawn into. With the first alone looked at, the sky's
// colors of Super Mario Bros. Wonder, four textures of 64 by 1 that the game writes, were read as laid out in blocks: a black sky.)
enum { TEX_DISPLAY = 1, TEX_LINEAR = 0x50 };

// (A game has thousands at once: with room for 4096, every one after those was refused, 5207 of them, and what was drawn
// had no texture; log, 2026-11-23)
#define TEXTURES 32768
typedef struct {
    int used, w, h, format, flags, window;
    int depth, levels, target;
    u8 samples, depth_mode;  // (as the game said: kept to be told back)
    u64 storage;             // what its texels take, as the game was told
    int renew;     // the record has been given to another texture: the OpenGL one it had is to go
    u8 *mem;       // where its texels are, in the game's memory pool (a linear texture's rows, stride apart)
    s64 stride;
    volatile int dirty;  // the game has written to its memory since it was last given to OpenGL
    u32 gl;
    u32 gl_target;  // what kind OpenGL has it as (2D, cube, array...)
    u32 retry_picture;  // backoff after the driver refuses a large ASTC texture
    int block;      // the first level's block height (log2), for a texture laid out in blocks
    u8 high3, deep3;  // (a 3D one's: how high and how deep its first level's blocks are, log2)
    u64 room;       // how much of the game's pool lies from mem on: nothing is read past it
    const Pool *pool;  // the pool its texels are in, and where: the pool's memory may be given it after the texture is made
    u64 offset;
    int drawn_to;   // it has been a render target: its texels are OpenGL's own, the game's memory isn't read
    u8 swizzle[4];  // which channel each of its four is read from
    volatile int swizzle_new;  // it has changed since OpenGL was told
    volatile int written;      // texels given by nvnTextureWriteTexels wait to be handed to OpenGL (texels_written)
    u32 gl_internal, gl_levels;  // the format and the count of levels OpenGL has it with
    u32 view_gl, view_kind, view_base;  // the same texels seen as another kind of texture (texture_as): OpenGL's, its kind, of which texture
    u32 gamma_gl, gamma_base;           // the same texels seen with the other gamma (texture_gamma): OpenGL's, of which texture
    int share;  // which row of `shared` its OpenGL texture is of (+1), or 0: one of its own
    u64 sum;          // (a Switch game's) a sample of its memory, summed, as it was when last given to OpenGL
    u32 sum_picture;  // the picture it was last looked at in (+1; 0: never)
    u32 hot;          // until which picture its memory is looked at in every one (after that, one in eight)
    u8 why;           // why it was last to be given anew: 1 made, 2 a twin's memory, 3 its memory's sum, 4 a pool's flush, 5 texels written, 6 a flush of its own, 7 let go and asked again
    u64 part_from, part_to;  // (why 4) which of its bytes the flushes were of: no others are given anew
    u16 times;        // how often it has been given whole
    u32 asked;        // the picture it was last made ready in (+1)
    u32 serial;       // (a depth target's) how many times it has been drawn or cleared into
    u32 copy_gl, copy_serial;  // a copy of it for a draw to read while it is the depth drawn against, and which state of it that is
} Texture;
static Texture textures[TEXTURES];
static u32 texture_top;  // one past the highest texture record given so far
// Two textures a game makes over the same memory, alike in every way, are one texture seen twice: what is drawn into one is read
// from the other. A game draws its picture's glow into one and reads it from its twin; with an OpenGL texture each,
// the twin was never drawn to and held whatever the GPU's memory did, and every scene came out as colored noise (2026-11-24). So:
// the OpenGL texture is of the memory, kept here with how many records have it; it goes when the last of them does.
#define SHARED 4096
static struct {
    const u8 *mem;
    int w, h, depth, format, target, levels;  // (the levels as the game asked for them)
    u32 gl, refs, internal, gl_levels;
    int kept_levels;  // the levels the record that made it was left with
    int drawn;        // it has been a render target (of any of the records)
    u32 astc_frame, astc_draw;
    u64 astc_bytes;
} shared[SHARED];
static u32 n_shared;
static u64 astc_resident_bytes;
#define SAMPLERS 256
typedef struct {
    int used;
    int pooled;  // made by a pool from a builder (nvnSamplerPoolRegisterSamplerBuilder): one for all that are alike
    SamplerBuilder b;
    u32 gl;
} Sampler;
static Sampler samplers[SAMPLERS];
typedef struct {
    u8 level, levels, target, said;  // (said: 1 levels, 2 layers, 4 the channels, 8 the stencil)
    u16 layer, layers, format, swizzle;
} ViewAt;
static ViewAt view_at[32768];  // the view a descriptor sees its texture by
static u16 texture_of[32768], sampler_of[4096];  // the pools' registrations: a descriptor's number to a record (+1)
// Over Vulkan the lists are run by a thread of the port's own, beside the game: the game hands a picture's lists over and goes on
// with the next picture's work while they are drawn, as it does on a Switch, whose GPU draws after the fact too. What the game
// says that bears on the lists' running (a texture ended, a descriptor given another texture) goes through the same line of
// jobs, in its turn. (Run by the game's own thread as they were handed over, a picture's commands and the game's own work for
// a picture came one after the other: some 11 ms and 13 ms in a game's races, measured 2026-11-24.)
enum { JOB_RUN = 1, JOB_SHOW, JOB_TEXTURE_END, JOB_TEXTURE_AT, JOB_SAMPLER_AT, JOB_FENCE, JOB_GONE };
#define JOBS 16384
static struct {
    u64 kind, a, b;
} jobs[JOBS];
static volatile u32 jobs_pushed, jobs_done, shows_pushed, shows_done;
static volatile int jobs_busy, async_on;
static int try_noasync, try_profile;  // (profile: profile_loop in loader.c)
static int async_gl;  // the drawing thread has the host's OpenGL context (the launcher's "Drawing thread" setting of the game, or drawthread in <folder>/try)
static EGLContext gl_context;
static EGLConfig bench_config;
static const EGLint *bench_kind;
int nx2_nvn_thread(void) { return async_gl; }
static void job_push(u64 kind, u64 a, u64 b) {
    while (__atomic_exchange_n(&jobs_busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(10000);
    while (jobs_pushed - jobs_done >= JOBS - 1) svcSleepThread(100000);
    jobs[jobs_pushed % JOBS].kind = kind, jobs[jobs_pushed % JOBS].a = a, jobs[jobs_pushed % JOBS].b = b;
    __atomic_store_n(&jobs_pushed, jobs_pushed + 1, __ATOMIC_RELEASE);
    __atomic_store_n(&jobs_busy, 0, __ATOMIC_RELEASE);
}
// (straight over Vulkan the GPU reads the game's own memory, so a fence is passed when the GPU has come to it, not when the list has been recorded:
// with what number each job was handed over, and up to which job the GPU is done)
static u64 job_given[JOBS];
static volatile u32 jobs_gpu;
static int vk_later(void) { return nx2_vulkan && async_on; }
static void jobs_look(void) {
    glvk_back_look();
    while (jobs_gpu != jobs_done && glvk_done(job_given[jobs_gpu % JOBS])) __atomic_store_n(&jobs_gpu, jobs_gpu + 1, __ATOMIC_RELEASE);
}
static void jobs_wait(void) {
    while (async_on && jobs_done != jobs_pushed) svcSleepThread(50000);
}
// (A game makes more than a thousand at its start: with room for 1024 the rest were refused; a Switch 2, 2026-11-23)
// (16384 were too few: a game makes a program for every kind of thing it may draw as it starts, more than 24900 of them,
// and the last 8560 had no room; log, 2026-11-26. Asked of the heap with the other rooms, nvn_rooms.)
#define PROGRAMS 65536
typedef struct {
    int used, state;  // state: 0 not built yet, 1 built, -1 failed
    const char *src[2];  // vertex, fragment: the GLSL the game compiled, copied
    u32 gl;
    int nsamp;
    struct {
        int unit_uniform, slot, offset;  // the sampler's uniform; and where its texture's handle is: the uniform buffer's slot, the offset in it
    } samp[8];
    // a program whose shaders came compiled for the Switch's GPU: the two shaders' numbers (what the port's translations are filed
    // under), and, once built, which texture bindings its samplers stand for (unit k has the texture bound at tex[k]: stage, index)
    u64 key[2];
    const u8 *raw[2];  // the two compiled shaders as the game gave them, and their sizes (kept to be written out when unknown)
    u32 raw_size[2];
    u64 lone_key;       // a shader given alone, with the other kind of header (0x12345679): its number, where it is and how long
    const u8 *lone_raw, *lone_control;
    u32 lone_size;
    u32 constant_offset[2];
    u8 shader_constants;  // stages with a translated block for the shader's own constants
    int ntex;
    u8 tex[24][2];
    u8 tex_bank[24];   // (a texture whose handle is in a uniform buffer of the game's: 1 + that one's slot, and the handle's place in it)
    u32 tex_at[24];
    u8 tex_samp[24];  // (a texture bound apart from its sampler: that sampler's number; 255: none of its own)
    u32 tex_kind[24];  // the kind of texture each reads, as OpenGL names it (2D, an array, a cube...)
    int nstorage;  // how many storage buffers its shaders read
    u16 ssbo_written;  // (over Vulkan: which of them its shaders write into, a bit each)
    u8 nssbo;  // its storage blocks whose buffer the translation names: how many; each one's binding, and which of the game's buffers (-1: none known)
    struct {
        u8 binding;
        s8 source;
    } ssbo[16];
    u8 clips;  // how many clip distances its vertex shader writes
    u8 nxfb;  // a vertex shader alone: how many of its outputs are kept in buffers when the game asks (transform feedback), and of how many bytes each
    u8 xfb_bytes[4];
    int lone_bare;  // (lone_key is of code with no header: for the file only)
    u32 cgl, lone_constants;  // its compute shader built (cstate 1), and where that shader's own constants begin
    s8 cstate;
    u8 cn_cbuf, c_cbuf[8], cn_ssbo, cn_tex;
    struct {
        u8 binding, written;
        s8 slot;
        u16 offset;
    } c_ssbo[16];
    struct {
        u8 word, bank;  // (bank: 1 + the uniform buffer its handle is in, at the place "at")
        u16 at;
        GLint loc;
    } c_tex[16];
    u8 nimage, image_at[4];  // the images its fragment shader writes into: how many, and the binding of each
    u8 whole[16];  // which attributes its vertex shader has as whole numbers (1 unsigned, 2 signed)
    u16 attrs;     // which attributes its vertex shader reads at all (a bit each)
    u32 gl_other;  // the same program built for the other way round (some draws give an attribute as whole numbers, some as floats)
    u8 whole_other[16];
    u32 need[32];  // a uniform block's size, by the slot it is bound at: the buffer given must be no smaller
    struct Later *later;  // (state 2: being built on the other thread)
} Program;
static Program *programs;

enum { PAIRED_PROGRAMS = 512, TEXTURE_BINDINGS = 41 + 128, SEPARATE_FROM = 41, SEPARATES = 128 };
// (A stage's textures by number: below 41 those bound with their sampler, whose handles begin at 0x20 of the driver's constants;
// from 41 on those bound apart from it, at 0x168: nvnCommandBufferBindSeparateTexture. Samplers bound apart are kept beside.)
static Program paired_programs[PAIRED_PROGRAMS];
static unsigned paired_count;

static Program *pair_programs(Program *vertex, Program *fragment) {
    // (A program of a vertex shader alone is one too: what a game draws its depth and its shadows with, nothing written but how far
    // each point is. They were left out, one draw in six of a game's world, which then had no shadows and no depth laid down
    // before its lit pass; log, 2026-11-27. Paired with no fragment shader: build gives it one that writes nothing.)
    if (!vertex) return NULL;
    if (!fragment && !(vertex->key[0] && !vertex->src[0])) return NULL;
    if (vertex == fragment) return vertex;
    if (!fragment) {
        for (unsigned i = 0; i < paired_count; i++)
            if (paired_programs[i].key[0] == vertex->key[0] && !paired_programs[i].key[1] && !paired_programs[i].src[0] && !paired_programs[i].src[1]) return &paired_programs[i];
        if (paired_count == PAIRED_PROGRAMS) return NULL;
        Program *p = &paired_programs[paired_count++];
        p->key[0] = vertex->key[0], p->key[1] = 0;
        p->src[0] = p->src[1] = NULL;
        p->raw[0] = vertex->raw[0], p->raw_size[0] = vertex->raw_size[0], p->constant_offset[0] = vertex->constant_offset[0];
        return p;
    }
    for (unsigned i = 0; i < paired_count; i++) {
        Program *p = &paired_programs[i];
        if (p->key[0] == vertex->key[0] && p->key[1] == fragment->key[1] &&
            p->src[0] == vertex->src[0] && p->src[1] == fragment->src[1]) return p;
    }
    if (paired_count == PAIRED_PROGRAMS) return NULL;
    Program *p = &paired_programs[paired_count++];
    p->key[0] = vertex->key[0], p->key[1] = fragment->key[1];
    p->src[0] = vertex->src[0], p->src[1] = fragment->src[1];
    p->raw[0] = vertex->raw[0], p->raw[1] = fragment->raw[1];
    p->raw_size[0] = vertex->raw_size[0], p->raw_size[1] = fragment->raw_size[1];
    p->constant_offset[0] = vertex->constant_offset[0], p->constant_offset[1] = fragment->constant_offset[1];
    return p;
}

// the shader text, kept: the game's own copy may be freed after its compile
static char text[8 << 20];
static u32 text_at;
static const char *pending[2];  // the pair last compiled, for the program made next (the game does the two in one function)

// ---------------------------------------------------------------- the commands, as written down
static int pool_holding(u64 address);
static int pool_holds(const void *from, u64 size);
static u64 pool_left(const void *from);
static void pools_near(u64 address);
enum { OP_END, OP_BLEND, OP_COLOR, OP_DEPTH_STENCIL, OP_POLYGON, OP_PROGRAM, OP_UNIFORMS, OP_ATTRIBS, OP_STREAMS, OP_VERTICES, OP_CLEAR_COLOR,
       OP_CLEAR_DEPTH_STENCIL, OP_DRAW_ARRAYS, OP_DRAW_ELEMENTS, OP_TARGETS, OP_SCISSOR, OP_VIEWPORT, OP_STENCIL_MASK, OP_STENCIL_REF,
       OP_STENCIL_VALUE_MASK, OP_TEXTURE, OP_COPY_TO_TEXTURE, OP_STORAGE, OP_UPDATE, OP_SHOW,
       OP_CHANNEL_MASK, OP_POLYGON_OFFSET, OP_DEPTH_RANGE, OP_RENDER_ENABLE, OP_BLEND_COLOR, OP_CLEAR_TEXTURE, OP_COPY_TEXTURE, OP_IMAGE,
       OP_C_UNIFORMS, OP_C_STORAGE, OP_C_TEXTURE, OP_DISPATCH, OP_FIRST_INSTANCE, OP_DRAW_INDIRECT, OP_XFB_BUFFER, OP_XFB_ON, OP_COPY_BUFFER, OP_FILL_BUFFER, OP_COPY_FROM_TEXTURE, OP_DRAW_ARRAYS_INDIRECT, OP_DISPATCH_INDIRECT, OP_SEPARATE, OP_RESTART, OP_CONDITION, OP_REPORT, OP_DEPTH_CLAMP, OP_DISCARD, OP_TEXTURES_LATER, OP_DEPTH_BOUNDS, OP_BARRIER };
// Each command buffer of the game's has its own stretch of words: the game records into several at once, from several threads,
// and with one stretch for all of them (as this was) their commands ran into one another. A game's first pictures
// had lists holding draws alone, the programs they were to be drawn with gone into another list (a Switch 2, 2026-11-23).
// A list's handle: which command buffer (from 1, in bits 40 up), where the list begins in its words (20 bits), how many (20 bits).
// A command buffer's words are begun again when the game gives it command memory anew, which is how it says the lists it made
// are done with.
// (How many command buffers a game makes isn't known beforehand: a game makes more than 48, and with 48 kept apart
// the rest shared one and ran into one another again. So: 4096 of them, each with words taken as it needs them from one large
// stretch, twice as many each time it runs out; what it had is copied over and left where it was, since a list being run may still
// be read there.)
#define LIST (1u << 20)
#define RECORDERS 16384
#define ARENA (1u << 24)
typedef struct {
    u64 *words;
    u32 cap, at, start;
    int full, used;
    u32 total;                      // how many words it has recorded in all
    u32 memory_from, control_from;  // what that count was when it was last given command memory, and control memory
    u64 memory_size, control_size;  // how much of each it was given
    u64 memory_at;                  // where in the game's memory its commands go now (0: not said)
    u32 list_from;                  // what the count of words was when the list being recorded was begun
    const void *owner;              // the game's command buffer that has this place
    u32 mark_first, mark_last;      // the first and the last report or condition of the list being recorded (their places, +1; 0: none)
    u32 control;                    // how many bytes of the control memory it was last given are used: eight for each list's end, call and link
    void (*more)(void *c, u32 event, u64 least, void *data);  // the game's: more memory is asked of it
    void *more_data;
    int more_off, asking, declined;  // (it isn't to be asked; it is being asked, or must not be just now; it gave none since it was last given any)
} Recorder;
static Recorder recorders[RECORDERS];
static u32 recorders_made;
// (asked of the heap when a game first draws through this, nvn_rooms below: as arrays of the program these three were
// 504 MB the loader took from the console whether a game drew through this or not, and a Switch 2 game, which draws
// through its own SDK, was that much short; log, 2026-11-26)
static u64 *arena;
static u32 arena_at;
// The room's pieces, each of a size that is a power of two, given back when a command buffer outgrows one or ends its list (the list is
// a copy of its own by then: list_keep). They were never given back: a game that makes a command buffer for each thing it draws
// had all the room within a minute, and the lists it recorded after that were cut off in the middle and run so; it ended, reading
// them. Animal Crossing, 2026-11-29.
enum { PIECE_LEAST = 6, PIECE_MOST = 20 };  // (64 words to a million)
static u32 piece_free[PIECE_MOST + 1];      // (for each size the first piece given back (+1); a piece given back holds the next)
static int piece_busy;
static u32 piece_take(u32 cap, int *got) {
    u32 c = PIECE_LEAST, at = 0;
    while (c < PIECE_MOST && (1u << c) < cap) c++;
    *got = 0;
    if ((1u << c) < cap) return 0;
    while (__atomic_exchange_n(&piece_busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(10000);
    if (piece_free[c]) at = piece_free[c] - 1, piece_free[c] = (u32)arena[at], *got = 1;
    else if (arena_at + (1u << c) <= ARENA) at = arena_at, arena_at += 1u << c, *got = 1;
    else
        for (u32 k = c + 1; k <= PIECE_MOST && !*got; k++) {  // (a larger one is cut in two, and again)
            if (!piece_free[k]) continue;
            at = piece_free[k] - 1, piece_free[k] = (u32)arena[at], *got = 1;
            for (u32 h = k; h > c; h--) arena[at + (1u << (h - 1))] = piece_free[h - 1], piece_free[h - 1] = at + (1u << (h - 1)) + 1;
        }
    __atomic_store_n(&piece_busy, 0, __ATOMIC_RELEASE);
    return at;
}
static void piece_back(const u64 *words, u32 cap) {
    if (!words || !cap) return;
    u32 c = PIECE_LEAST;
    while (c < PIECE_MOST && (1u << c) < cap) c++;
    const u32 at = (u32)(words - arena);
    while (__atomic_exchange_n(&piece_busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(10000);
    arena[at] = piece_free[c], piece_free[c] = at + 1;
    __atomic_store_n(&piece_busy, 0, __ATOMIC_RELEASE);
}
// room for so many more words in a command buffer's: 1, or 0 when there is none to be had
static int recorder_room(Recorder *r, u32 more) {
    if (r->full) return 0;  // (nothing after what didn't fit: the list isn't kept, command_end)
    if (r->at + more <= r->cap) return 1;
    u32 cap = r->cap ? r->cap : 1u << PIECE_LEAST;
    while (cap < r->at + more) cap *= 2;
    int got = 0;
    const u32 from = piece_take(cap, &got);
    if (!got) {
        static u32 said;
        r->full = 1;
        if (said++ < 20) nx2_log("[nvn] a command buffer's commands don't fit what is kept of them (%u words asked): its list is left out\n", (u64)cap);
        return 0;
    }
    if (r->at) memcpy(arena + from, r->words, (size_t)r->at * 8);
    piece_back(r->words, r->cap);
    r->words = arena + from, r->cap = cap;
    return 1;
}
static void recorder_let_go(Recorder *r) {
    piece_back(r->words, r->cap);
    r->words = NULL, r->cap = 0, r->at = 0;
}
// --- more begin
// The game's memory for a command buffer's commands has run out (by the count it is told: command_memory_used): it is asked for more,
// by the function it gave for that (nvnCommandBufferSetMemoryCallback), and gives it by nvnCommandBufferAddCommandMemory. It was never
// asked: a game that hands out its memory so, and keeps its own account of what it gave, had an account of nothing. Nothing of
// this port's is kept in that memory, so a game that gives none is recorded on all the same, and isn't asked again until it gives some.
// (What the commands take, as the game is told: 4 bytes for each of this port's words, and 2 for Super Mario Bros. Wonder. It records each
// model's commands once to see how much they take, and makes the memory for them of that size in a heap made to the byte for what the old
// console's driver took: told of more, a model of its had no memory left, and the game ended with a fault as it loaded, always at that one
// (main+152448: the 80 bytes it asked for were not to be had, and it goes on as if they were). As nxnative's notes of this game have it, MIT.)
// (The games that are told what their own console's driver tells of what things take, and no more: Nintendo's engine gives its menus and its
// models memory made to fit, by the sizes it is told. Of Tears of the Kingdom the bag's screen, of Wonder the map's, had none left: 2026-12-01.)
static int sizes_exact(void) {
#ifdef NX2_BUILT_NUP
    return nx2_built_config.title_id == 0x010015100b514000ull || nx2_built_config.title_id == 0x0100f2c0115b6000ull;
#else
    return 0;
#endif
}
static u64 command_bytes(u32 words) {
#ifdef NX2_BUILT_NUP
    if (sizes_exact()) return ((u64)words * 2 + 3) & ~3ull;
#endif
    return (u64)words * 4;
}
static u32 more_count;
static void more_asked(const Named *c, Recorder *r) {
    if (!r->more || r->more_off || r->asking || r->declined) return;
    const u64 used = command_bytes(r->total - r->memory_from);
    // (asked when the next word has no room, and not 64 bytes before that: a game that gives each list just what it took when it was
    // recorded the first time was asked for more at the end of each, and gave it from the same small heaps)
    if (r->memory_size && command_bytes(r->total + 1 - r->memory_from) <= r->memory_size) return;
    if (more_count++ < 12 || !(more_count & 1023)) nx2_log("[nvn] a command buffer's memory is used up (%u of %u bytes): the game is asked for more, the %uth time\n", used, (u64)r->memory_size, (u64)more_count);
    const u64 size = r->memory_size;
    const u32 from = r->memory_from;
    r->asking = 1;
    r->more((void *)(u64)c, 0, 256, r->more_data);
    r->asking = 0;
    if (r->memory_from == from && r->memory_size == size) r->declined = 1;
}
// --- more end
static void put_to(const Named *c, u64 v) {
    Recorder *r = &recorders[c->id < RECORDERS ? c->id : 0];
    if (r->more) more_asked(c, r);
    if (recorder_room(r, 1)) r->words[r->at++] = v, r->total++;
}
// --- marks begin
// A report and a condition are commands whose worth is the moment they are come to: a report writes into the game's memory, a
// condition reads it, and the game writes there too (a one, where a target has been drawn into and is to be cleared). With the lists
// run as they are handed over, that order kept itself. With a thread of the port's running them a picture behind, the report of the
// picture before wrote its nought over the game's newer one, the clear was left out, and a text box showed what had been in it
// (Animal Crossing with the drawing thread, 2026-11-29). So each such command has a word naming the next one of its list, and a list
// handed to the thread has them gone through then and there, by the game's thread: the reports written, each condition's answer
// kept in a word of its own for the thread to go by. (How far to the next: 0, the last.)
static int mark_put(Recorder *r, u64 op) {
    if (!recorder_room(r, 6)) return 0;
    const u32 here = r->at + 1;
    if (r->mark_last) r->words[r->mark_last] = here - r->mark_last;
    else r->mark_first = here;
    r->mark_last = here;
    r->words[r->at++] = op, r->words[r->at++] = 0, r->total += 2;
    return 1;
}
// (a list copied into the one being recorded, from `base` on: its marks go on from this one's)
static void mark_join(Recorder *r, u32 base, u32 first, u32 last) {
    if (!first || r->full) return;
    if (r->mark_last) r->words[r->mark_last] = base + first - r->mark_last;
    else r->mark_first = base + first;
    r->mark_last = base + last;
}
// --- marks end
// A list that is ended is copied to a place of its own, and its handle names it: a game may end a command buffer and use its
// lists afterwards (A game makes one for each thing it draws, ends it, and joins the list to its main one later),
// and the command buffer's words are another's by then. Its first picture came out torn, and the game ended, reading such words
// (a Switch 2, 2026-11-23).
// A game may also keep a list for as long as it runs and use it at every picture, and never says when it is done with one. So:
// each list has a block of words of its own, of a size that is a power of two, taken from one large stretch, and a row in a
// table (where it is, how long, at which pictures it was made and last run). A list run at a later picture than it was made at
// is one the game keeps: it stays while it was run within the last 1800 pictures; one made and run once goes after 120. A list
// let go gives its block back, for the next list of that size. (They were written one after the other into one of two stretches
// of 8 million words, those still in use copied over when one was full: a race of a game keeps some 20000 lists,
// more than the stretch held; the course's own lists had no room, and the course wasn't drawn; 2026-11-24.) A handle: bit 62,
// and the row.
#define STORE (96u << 20)
#define LISTS (1u << 20)
static u64 *store;
static u32 store_at, store_free[32];  // (the next word never given; for each size, the first block given back (+1), which holds the next)
static u32 kept_rows, kept_free, kept_swept, kept_words;  // (rows ever given, the first one given back (+1, which holds the next), words in use when last gone through)
static int kept_busy;
static u32 picture;  // how many have been shown
u32 nx2_nvn_pictures(void) { return picture; }  // (loader.c: a game that stops showing them is looked at)
static struct {
    u32 at, n, used;  // (n 0: a free row)
    u32 made;         // the picture it was ended at
    u32 first;        // the picture it was first run at (~0: never yet)
    u8 again, size;   // it has been run at a later picture than its first; its block is 1 << size words
    u16 region;       // 1: where it lies in the game's command memory is known (`from`, `len`)
    u32 len, serial;  // (serial: how many stretches of command memory the game had given when it was ended)
    u64 from;
    u32 turn;         // how many lists this row has held: a handle names the row and the turn, and an old handle finds nothing
    u32 mark_first, mark_last;  // its reports and conditions, each naming the next: see mark_put
    u32 freed, idle_then;  // (when it was let go, how long unrun by then, and by which rule: said if the game asks for it after)
    u8 why;
} *lists;
// How long a list lasts. A list lies in command memory the game gave its command buffer, and is good until the game gives that
// memory to a command buffer again, to record over: that is when the game is done with it, and the only way it says so. So each
// list remembers the stretch of the game's memory it took (from what this port told the game its commands take, which is what
// the game counts with), and each stretch of memory the game gives is noted; when the lists are gone through, those lying in
// memory given again since are let go.
// (Lists were let go by how long they had gone unrun: two seconds for one run at a single picture. A game keeps the list of a
// model's coarser form, runs it at one picture, and runs it again when the model is that far away once more: it was gone, or
// its row was another list's by then and that one's commands were run in its stead. A game's karts and drivers
// were drawn with other models' bones and buffers; 2026-11-24. The whole stretch a command buffer was given can't be taken for
// the list's: the game gives "all that is left of the pool" each time, and every list would lie in every later stretch.)
#define GIVEN 8192
static struct {
    u64 from, to;
} given[GIVEN], given_sorted[GIVEN];
static u32 given_count, given_serial, given_swept, given_lost;
static int given_busy;
static int try_oldlists;
static void given_note(u64 from, u64 size) {
    if (!from || !size) return;
    while (__atomic_exchange_n(&given_busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(10000);
    given_serial++;
    if (given_count < GIVEN) given[given_count].from = from, given[given_count].to = from + size, given_count++;
    else given_lost = 1;  // (more than are kept between two goings-through: the lists of that while last by how long they go unrun)
    __atomic_store_n(&given_busy, 0, __ATOMIC_RELEASE);
}
static int given_by_place(const void *a, const void *b) {
    const u64 x = *(const u64 *)a, y = *(const u64 *)b;
    return x < y ? -1 : x > y;
}
// The lists no longer wanted are let go. One run at one picture only, and not since for two seconds, was made for that picture.
// One never run yet, or run at several pictures, is one the game keeps to run when it needs it, which may be much later (a
// thing's set-up, made as a course is loaded and first run when the thing comes into view): those stay, unless room has run
// out (`hard`), when the ones idle for thirty seconds go too. (They went after two seconds idle if never run twice, and a race
// of a game lost the lists made while it loaded: nothing of the course was drawn; 2026-11-24.)
static void gl_take(void);
static void gl_give(void);
// (With the launcher's Crash log on: where the drawing is, each on the card before it goes on. A fault leaves no other word.)
#define CRUMB(...) do { extern int nx2_log_waits(void); if (!async_gl && nx2_log_waits()) nx2_log("[at] " __VA_ARGS__); } while (0)
static void kept_sweep(int hard) {  // (with kept_busy held)
    CRUMB("the lists kept are gone through\n");
    u32 alive = 0, gone = 0, words = 0;
    // the stretches given since the lists were last gone through, in order of place and run together where they touch
    while (__atomic_exchange_n(&given_busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(10000);
    u32 stretches = given_count;
    const u32 before = given_swept, now = given_serial;
    const int lost = given_lost;
    memcpy(given_sorted, given, (size_t)stretches * sizeof *given);
    given_count = 0, given_lost = 0, given_swept = now;
    __atomic_store_n(&given_busy, 0, __ATOMIC_RELEASE);
    qsort(given_sorted, stretches, sizeof *given_sorted, given_by_place);
    u32 merged = 0;
    for (u32 k = 0; k < stretches; k++) {
        if (merged && given_sorted[k].from <= given_sorted[merged - 1].to) {
            if (given_sorted[k].to > given_sorted[merged - 1].to) given_sorted[merged - 1].to = given_sorted[k].to;
        } else given_sorted[merged++] = given_sorted[k];
    }
    static u32 alive_before, words_before;  // (what was in use when they were last gone through)
    const int tight = alive_before > LISTS / 4 * 3 || words_before > STORE / 8 * 7;
    // (With the port's own thread running the lists: none is being run while they are gone through, and the count of pictures is
    // read once. Read anew for each, it was a picture behind what the thread had just marked a list with, the difference came out
    // as four thousand million pictures unrun, and lists were let go as they were run: commands of no known kind, a text box
    // that flickered, and a fault; Animal Crossing with the drawing thread, 2026-11-29.)
    const int with_thread = async_on;
    if (with_thread) gl_take();
    const u32 now_picture = picture;
    for (u32 k = 0; k < kept_rows; k++) {
        if (!lists[k].n) continue;
        const u32 used_at = lists[k].used;
        const u32 idle = used_at > now_picture ? 0 : now_picture - used_at;
        const int once = lists[k].first != ~0u && !lists[k].again;
        const int timed = try_oldlists || !lists[k].region;  // (where it lies isn't known: by how long it has gone unrun, as before)
        // (A list ended before the last going-through is looked for among the stretches given since; one ended after it may
        // lie in one of those very stretches, and is looked at the next time.)
        int recorded_over = 0;
        if (!timed && !lost && lists[k].serial <= before && merged) {
            u32 lo = 0, hi = merged;
            const u64 from = lists[k].from, to = from + (lists[k].len ? lists[k].len : 1);
            while (lo < hi) {  // (the first stretch that ends after the list begins)
                const u32 mid = (lo + hi) / 2;
                if (given_sorted[mid].to <= from) lo = mid + 1;
                else hi = mid;
            }
            recorded_over = lo < merged && given_sorted[lo].from < to;
            if (recorded_over && lists[k].region == 1) lists[k].region = 2;  // (remembered: the stretches are forgotten once gone through)
        }
        // (Recorded over, by this port's reckoning of where a list lies, and yet the game went on running some: so such a list
        // goes only once it has also gone unrun for two seconds, or a few pictures when room has run out. One not
        // recorded over is the game's to run whenever it will: it stays.)
        // (a large one recorded over is a picture's own: a game with five thousand draws a picture makes two of a hundred thousand words
        // each, and six hundred pictures of those were more than all the room; Animal Crossing's island, 2026-11-29)
        if (lists[k].region == 2) recorded_over = idle > (lists[k].n <= 256 ? (tight || hard ? 900u : 36000u) : lists[k].n > 4096 ? (hard ? 8u : words_before > STORE / 4 ? 12u : 90u) : hard ? 120u : words_before > STORE / 8 * 5 ? 300u : 1800u);  // (a small one costs little to keep longer:
        // four were run in a game's first minute and again a minute and more later, gone by then; Animal Crossing, 2026-11-29)
        else if (lists[k].region == 3) recorded_over = 0;
        // (one never run stays thirty seconds: a game ends tens of thousands it never runs, and they filled the room there is)
        // (One not recorded over that was run at one picture alone, or never, goes after 300 pictures unrun, 60 when room has
        // run out: a game in its world gives each new command buffer memory it hasn't used before, so none of its lists was
        // ever "recorded over"; 128529 were kept, all the room there is, and lists after that had none; log, 2026-11-27.)
        // (One run at a single picture is asked for again minutes later, by a game that also ends tens of thousands it never runs:
        // those never run go first, after a minute when there is room and at once when there is none; one that was run stays half a
        // minute even then, and goes sooner only when that didn't make room (hard 2). Animal Crossing, 2026-11-29: with both kept
        // alike the room was full as its island was made, and what it then drew with was among what went.)
        const u32 unrun = lists[k].again ? (hard ? 36000u : ~0u) : lists[k].n <= 64 ? (hard > 1 ? 600u : ~0u)  // (a few words: a game makes them as it loads and runs them minutes after; they cost nothing)
                          : once ? (hard > 1 ? 60u : hard ? 900u : tight ? 3600u : 36000u) : hard ? 60u : tight ? 300u : words_before > STORE / 4 * 3 ? 1800u : 36000u;
        if (!timed ? !recorded_over && idle <= unrun
                   : once ? idle <= 120 : lists[k].first == ~0u ? idle <= 1800 : (!hard || idle <= 1800)) {
            alive++, words += 1u << lists[k].size;
            continue;
        }
        store[lists[k].at] = store_free[lists[k].size];
        store_free[lists[k].size] = lists[k].at + 1;
        lists[k].freed = now_picture, lists[k].idle_then = idle;
        lists[k].why = (u8)((timed ? 1 : lists[k].region == 2 ? 2 : 3) + (hard ? 10 : 0) + (once ? 20 : lists[k].first == ~0u ? 40 : 0));
        lists[k].n = 0, gone++;
        lists[k].at = kept_free, kept_free = k + 1;
    }
    kept_swept = now_picture, alive_before = alive, words_before = words, kept_words = words;
    if (with_thread) gl_give();
    CRUMB("they were: %u in use\n", (u64)alive);
    static u32 said;
    if (said++ < 40 || hard) nx2_log("[nvn] the lists kept are gone through%s: %u still in use (%u words of %u), %u let go\n", hard ? " (no room was left)" : "", (u64)alive, (u64)words, (u64)STORE, (u64)gone);
}
// a block for so many words: where it is, or STORE when there is none
// The lists kept are moved together to the stretch's beginning, in the order they lie in, which leaves what is free in one
// piece after them (blocks given back are of many sizes, and a large list may find none though half the stretch is free). No
// list is being run meanwhile: the lock the lists are run under is held.
static void gl_take(void);
static void gl_give(void);
static u32 kept_order[LISTS];
static int kept_by_place(const void *a, const void *b) {
    const u32 x = lists[*(const u32 *)a].at, y = lists[*(const u32 *)b].at;
    return x < y ? -1 : x > y;
}
static void kept_pack(void) {  // (with kept_busy held)
    gl_take();
    u32 count = 0, to = 0;
    for (u32 k = 0; k < kept_rows; k++)
        if (lists[k].n) kept_order[count++] = k;
    qsort(kept_order, count, sizeof *kept_order, kept_by_place);
    for (u32 i = 0; i < count; i++) {
        const u32 k = kept_order[i];
        if (lists[k].at != to) memmove(store + to, store + lists[k].at, (size_t)lists[k].n * 8);
        lists[k].at = to, to += 1u << lists[k].size;
    }
    store_at = to;
    memset(store_free, 0, sizeof store_free);
    gl_give();
    static u32 said;
    if (said++ < 20) nx2_log("[nvn] the lists kept are moved together: %u of them, %u words of %u\n", (u64)count, (u64)to, (u64)STORE);
}
static u32 kept_block(u32 n, u8 *size) {
    u8 c = 4;
    while ((1u << c) < n) c++;
    *size = c;
    if (store_free[c]) {
        const u32 at = store_free[c] - 1;
        store_free[c] = (u32)store[at];
        return at;
    }
    if (store_at + (1u << c) <= STORE) {
        store_at += 1u << c;
        return store_at - (1u << c);
    }
    // (none of that size, and the stretch all given out: a larger block that was given back is cut in two, and again, down to
    // the size wanted; the halves not taken are blocks of their sizes)
    for (u8 k = (u8)(c + 1); k < 26; k++) {
        if (!store_free[k]) continue;
        const u32 at = store_free[k] - 1;
        store_free[k] = (u32)store[at];
        for (u8 j = k; j > c; j--) {
            const u32 half = at + (1u << (j - 1));
            store[half] = store_free[j - 1];
            store_free[j - 1] = half + 1;
        }
        return at;
    }
    return STORE;
}
static u64 list_keep(const u64 *words, u32 n, u64 from, u32 len) {
    if (!n || n >= STORE / 8) return 0;
    while (__atomic_exchange_n(&kept_busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(10000);
    if (picture - kept_swept >= (kept_words > STORE / 4 ? 20u : 60u)) kept_sweep(0);
    u32 row = LISTS;
    if (!kept_free && kept_rows >= LISTS) kept_sweep(0);
    if (kept_free) row = kept_free - 1, kept_free = lists[row].at;
    else if (kept_rows < LISTS) row = kept_rows++;
    u8 size = 0;
    u32 at = row < LISTS ? kept_block(n, &size) : STORE;
    if (row < LISTS && at == STORE) {  // (no block left: the lists are gone through now, which may give some back)
        kept_sweep(0);
        at = kept_block(n, &size);
        if (at == STORE) kept_pack(), at = kept_block(n, &size);
        if (at == STORE) kept_sweep(1), kept_pack(), at = kept_block(n, &size);
        if (at == STORE) kept_sweep(2), kept_pack(), at = kept_block(n, &size);
    }
    u64 handle = 0;
    if (row < LISTS && at < STORE) {
        memcpy(store + at, words, (size_t)n * 8);
        lists[row].at = at, lists[row].used = picture, lists[row].n = n, lists[row].made = picture, lists[row].first = ~0u, lists[row].again = 0, lists[row].size = size;
        lists[row].region = from != 0, lists[row].from = from, lists[row].len = len, lists[row].serial = given_serial, lists[row].turn++;
        handle = 1ull << 62 | (u64)(lists[row].turn & 0xFFFFFFFu) << 20 | row;
    } else {
        if (row < LISTS) lists[row].n = 0, lists[row].at = kept_free, kept_free = row + 1;
        static u32 said;
        if (said++ < 4) nx2_log("[nvn] a list of %u words has no room to be kept in: what it draws is left out\n", (u64)n);
    }
    __atomic_store_n(&kept_busy, 0, __ATOMIC_RELEASE);
    return handle;
}
#define put(v) put_to(c, (v))
// a list's words and their count, by its handle (NULL: not a handle of this port's, or one let go); it is marked as used now
static const u64 *list_of(u64 handle, u32 *count) {
    const u32 row = (u32)handle & (LISTS - 1);
    if (!(handle >> 62 & 1) || (handle >> 48 & 0x3FFF) || !lists[row].n || (lists[row].turn & 0xFFFFFFFu) != (u32)(handle >> 20 & 0xFFFFFFFu)) {
        static u32 said;
        if (handle && said++ < 40)
            nx2_log("[nvn] a list is asked for that isn't kept any more (its handle %x): left out. The row: turn %u, %s; let go at picture %u (now %u) after %u unrun, rule %u (1 timed, 2 recorded over, 3 neither; +10 no room; +20 run once, +40 never run); made at %u, %u bytes at %p\n",
                    handle, (u64)lists[row].turn, lists[row].n ? "holding another list" : "free", (u64)lists[row].freed, (u64)picture, (u64)lists[row].idle_then, (u64)lists[row].why,
                    (u64)lists[row].made, (u64)lists[row].len, lists[row].from);
        return NULL;
    }
    // (one taken for recorded over that the game runs all the same wasn't: it stays from here on)
    if (lists[row].region == 2 && picture > lists[row].used + 2) lists[row].region = 3;
    lists[row].used = picture;
    if (lists[row].first == ~0u) lists[row].first = picture;
    else if (picture > lists[row].first + 2) lists[row].again = 1;
    *count = lists[row].n;
    return store + lists[row].at;
}

// ---------------------------------------------------------------- the host's side: OpenGL (these run as the host)
static EGLDisplay display;
static EGLSurface surface;
static int started, gl_w, gl_h;
static u32 vao, vbo[16], ibo, ubo[32], sbo[16], submit_serial;
static u32 sbo_room[16];  // and each storage buffer
static u32 ubo_room[32];  // how large each uniform buffer of OpenGL's has been made
// The draws' uniforms go into three rotating buffers. Each draw's blocks get their own ranges until the GPU is done. (They went
// into one buffer for each binding point, written again at every draw: a draw that wrote part of a buffer the draws before it
// were still to read with had those draws read ITS numbers, on the host's driver. A game's karts and drivers,
// each drawn with its bones' places in such a block of 64 KB, came out as blobs with spikes; 2026-11-24.)
#define FLOW_ROOM (32u << 20)
// (Eight buffers of 16 MB, taken in turn; one is waited for only when its turn comes round again. There were three of 4 MB: a
// game's world wants more than 4 MB of uniform blocks for a picture, so a picture went through several buffers, each change
// waited for the GPU to be done with a buffer filled a moment before, and the picture took 294 ms, 268 of them in that wait;
// measured, 2026-11-27.)
#define GL_FLOW_ROOM (16u << 20)
enum { FLOW_BUFFERS = 8 };
static u64 job_idle, job_lock, job_run, job_show, job_fence;  // (what the drawing thread's time goes to)
static u32 flow[FLOW_BUFFERS], flow_now, flow_at, flow_zero;
static GLsync flow_fences[FLOW_BUFFERS];
static bool flow_allocated[FLOW_BUFFERS], flow_new_frame;
static void (*buffer_storage)(GLenum target, GLsizeiptr size, const void *data, GLbitfield flags);  // (GL_EXT_buffer_storage's glBufferStorageEXT, asked of EGL by name)
static u8 *flow_map[FLOW_BUFFERS];  // where each is mapped for good, where the host's OpenGL has that (0: it is filled by call)
static const u8 uniform_zeros[65536];
static int try_oldubo;
// Where the time of running a picture's commands goes: ticks spent making a draw ready (its program, its uniforms, its textures,
// its vertices), in the draw call itself, in setting targets, and in the rest; with the driver's own counts beside them
// (ouncevk/profile.h: what is handed to the GPU, and the waits for it). Asked for when a game's races ran at 20
// pictures a second, to know which part to make faster; 2026-11-24.
#include <ouncevk/profile.h>
static struct {
    u64 program, uniforms, textures, vertices, draw, targets, clears, all, blocks, depths;
    u32 draws, lists, depth_copies;
} spent;
static u64 op_time[64];
static u32 op_count[64];
static int try_nomorebones;
static u32 bones_draws, bones_none, bones_zero, bones_odd;
static int try_bones;  // (bones: said of each draw with bones, the largest bone its vertices name and how much of each large block the game gave)
// A block of the game's that several draws of one list are given (the camera's, a scene's lights, a model's bones over its
// passes) goes into the buffer once: the game's memory is the same for every draw of a list as it is run, but for what the list
// itself writes into it (OP_UPDATE, which forgets what it writes over). Two thirds of the time of running a game's
// races went into giving the same blocks at every draw, and summing the same vertices (measured, 2026-11-24).
#define FLOWN 256
static struct {
    const u8 *ptr;
    u32 have, room, at, turn;
} flown[FLOWN];
static u32 flow_list, flown_list;  // (the list being run, as handed over; the one the rows above are of)
static u32 flow_turn = 1;
static struct {
    u32 buf, at, room;
} flow_bound[32];  // what each binding point has now: a block already there isn't bound again
static u32 flow_due;  // (the places whose block has been chosen and not bound yet: flow_bound has what it is)
static u32 n_blocks_given, n_blocks_shared, n_blocks_bound;
static u64 n_block_bytes;
static int try_steps, try_slices;
static int try_nomore;  // (nomore: a game isn't asked for more command memory)
static int try_nocache, try_nostream, try_nolater, plain_buffers, fps_60;
// A fence that a wait waits for. Of the ways gl-probe tried, glClientWaitSync waits on this one: what came before is handed to the GPU,
// and then the fence is. On one made and waited for in other ways it answers at once that the time is over (those who wait here take
// glFinish then, so nothing was written over while it was read: only time was lost); glGetSynciv says done before it is. 2026-11-30.
static GLsync fence_made(void) {
    glFlush();
    GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();
    return fence;
}
static bool flow_next(void) {
    if (!flow[0]) glGenBuffers(FLOW_BUFFERS, flow);
    if (!nx2_vulkan && flow_at) {
        flow_fences[flow_now] = fence_made();
        if (!flow_fences[flow_now]) glFinish();
    }
    flow_now = (flow_now + 1) % FLOW_BUFFERS;
    flow_at = 0;
    flow_new_frame = false;
    flow_turn++;
    if (!flow[flow_now]) return false;
    glBindBuffer(GL_UNIFORM_BUFFER, flow[flow_now]);
    if (nx2_vulkan) {
        glBufferData(GL_UNIFORM_BUFFER, FLOW_ROOM, NULL, GL_STREAM_DRAW);
        return true;
    }

    GLsync fence = flow_fences[flow_now];
    if (fence) {
        const u64 fence0_ = armGetSystemTick();
        const GLenum status = glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 100000000);
        job_fence += armGetSystemTick() - fence0_;
        if (status != GL_ALREADY_SIGNALED && status != GL_CONDITION_SATISFIED) glFinish();
        glDeleteSync(fence);
        flow_fences[flow_now] = NULL;
    }
    if (!flow_allocated[flow_now]) {
        // (Kept mapped where the host's OpenGL can: a block is then copied into memory and no word of it goes to the driver.
        // Given with glBufferSubData, each of a picture's 2600 blocks was a copy the driver made on the GPU between two draws:
        // a game's world took the GPU 190 ms a picture, the port's own work 25; measured, 2026-11-27.)
        static int mapped_way = -1;
        if (mapped_way < 0) {
            const char *ext = (const char *)glGetString(GL_EXTENSIONS);
            buffer_storage = (void (*)(GLenum, GLsizeiptr, const void *, GLbitfield))eglGetProcAddress("glBufferStorageEXT");
            mapped_way = ext && strstr(ext, "GL_EXT_buffer_storage") != NULL && buffer_storage;
        }
        flow_map[flow_now] = NULL;
        if (mapped_way) {
            while (glGetError()) {
            }
            buffer_storage(GL_UNIFORM_BUFFER, GL_FLOW_ROOM, NULL, GL_MAP_WRITE_BIT | 0x0040 | 0x0080);  // (persistent, coherent)
            if (!glGetError()) flow_map[flow_now] = glMapBufferRange(GL_UNIFORM_BUFFER, 0, GL_FLOW_ROOM, GL_MAP_WRITE_BIT | 0x0040 | 0x0080);
            if (!flow_map[flow_now]) {  // (not to be had after all: a new buffer, filled the old way)
                mapped_way = 0;
                glDeleteBuffers(1, &flow[flow_now]);
                glGenBuffers(1, &flow[flow_now]);
                glBindBuffer(GL_UNIFORM_BUFFER, flow[flow_now]);
            }
            SAY(2, "[nvn] the uniform upload buffers are %s\n", flow_map[flow_now] ? "kept mapped: blocks are copied into them" : "not to be mapped (the host's OpenGL refused): blocks are given by call");
        }
        if (!flow_map[flow_now]) glBufferData(GL_UNIFORM_BUFFER, GL_FLOW_ROOM, NULL, GL_STREAM_DRAW);
        GLint size = 0;
        glGetBufferParameteriv(GL_UNIFORM_BUFFER, GL_BUFFER_SIZE, &size);
        if (size != GL_FLOW_ROOM) {
            SAY(4, "[nvn] could not allocate uniform upload buffer %u: OpenGL error %x\n",
                (u64)flow_now, (u64)glGetError());
            return false;
        }
        flow_allocated[flow_now] = true;
        SAY(1, "[nvn] using %u reusable uniform upload buffers of %u MiB\n",
            (u64)FLOW_BUFFERS, (u64)(GL_FLOW_ROOM >> 20));
    }
    return true;
}

// What was copied for a picture's draws, looked at again at the picture's end: what has changed since was written over by the game while the
// picture was still being drawn, or was read before the game had written it. (Hades 2's flicker, 2026-11-30: how many, for each picture.)
static int diag_shots, diag_dumps;
enum { LATES = 8192 };
static struct {
    const u8 *from;
    u32 size, sum, kind;
} lates[LATES];
static u32 n_lates, late_vertices, late_blocks, late_seen;
static u32 late_sum(const u8 *at, u32 size) {
    u64 h = size, v;
    u32 i = 0;
    for (; i + 8 <= size; i += 8) memcpy(&v, at + i, 8), h = (h ^ v) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
    for (; i < size; i++) h = (h ^ at[i]) * 0x100000001B3ull;
    return (u32)(h ^ h >> 32);
}
// (copy: what was copied, the sum of which is kept)
static void late_note(const u8 *from, const u8 *copy, u32 size, u32 kind) {
    if (!diag_shots || n_lates >= LATES || !size || size > 65536) return;
    lates[n_lates].from = from, lates[n_lates].size = size, lates[n_lates].sum = late_sum(copy, size), lates[n_lates].kind = kind, n_lates++;
}
static void late_forget(const u8 *from, u64 size) {  // (the list itself writes there: OP_UPDATE)
    for (u32 k = 0; k < n_lates; k++)
        if (lates[k].from < from + size && from < lates[k].from + lates[k].size) lates[k].size = 0;
}
static void late_check(void) {
    late_vertices = late_blocks = 0;
    for (u32 k = 0; k < n_lates; k++)
        if (lates[k].size && pool_holds(lates[k].from, lates[k].size) && late_sum(lates[k].from, lates[k].size) != lates[k].sum) {
            if (lates[k].kind) late_blocks++;
            else late_vertices++;
            if (late_seen++ < 20) nx2_log("[late] picture %u: %s of %u bytes at %p have changed since they were copied for a draw\n", (u64)picture, lates[k].kind ? "a block's numbers" : "vertices or indices", (u64)lates[k].size, (u64)lates[k].from);
        }
    n_lates = 0;
}
static void flow_write(const u8 *data, u32 have, u32 room) {
    late_note(data, data, have, 1);
    if (!nx2_vulkan && flow_map[flow_now]) {
        u8 *to = flow_map[flow_now] + flow_at;
        if (have) memcpy(to, data, have);
        if (have < room) memset(to + have, 0, room - have);
        return;
    }
    if (have) glBufferSubData(GL_UNIFORM_BUFFER, flow_at, have, data);
    while (have < room) {
        const u32 left = room - have;
        const u32 size = left < sizeof uniform_zeros ? left : sizeof uniform_zeros;
        glBufferSubData(GL_UNIFORM_BUFFER, flow_at + have, size, uniform_zeros);
        have += size;
    }
}
// (A framebuffer for each pair of targets a game draws to, kept. There were 64 kept, and one made anew at every change of targets
// past those: a game has hundreds, made thousands a second, and the picture stood still and the game ended; a
// Switch 2, 2026-11-23. Now 1024, known by the two OpenGL textures as well as the records, and the oldest given up when full.)
#define FBOS 1024
#define NO_TEXTURE (~0u)
static struct {
    u32 n, color[8], color_gl[8], color_where[8];  // (how many colors; each one's record or NO_TEXTURE, OpenGL texture, level and layer)
    u32 depth, depth_gl, depth_where, fbo;
    u16 pack[8];    // for a color that is a compressed texture's: which row of `packed` is drawn to in its stead (+1)
    u32 pack_mask;  // (a bit for each such color)
} fbos[FBOS];
static u32 fbo_count, fbo_next;
static u32 fbo_asked_at[FBOS];  // the picture each was last asked for at (+1)
// (counts of what has been made of OpenGL's, said with each sixty pictures: what grows without end is seen so)
static u32 n_textures, n_textures_gone, n_framebuffers, n_programs, n_uploads, n_draws, n_lists;
static u64 n_upload_bytes;
static int fbo_last;  // which of them fbo_for gave last (the order they were made in)
static u32 channel_mask = ~0u;  // which of red, green, blue and alpha are written, four bits for each of eight targets
// (frame=N: what is done for the Nth picture after the first model with bones is said, a line each; frameat=N: for the Nth picture)
static int try_frame = -1, try_frameat = -1, framing;
static int diag_shots, diag_dumps;  // (the launcher's settings of the game: screenshots every five seconds; the render targets kept, twice)
static int try_noroom, try_nogputime, try_nowritemem, try_nolimits;  // (each leaves out one change of 2026-11-29: targets let go for others, steady GPU times, texels written into memory, the limits told)
static int try_nocondition;  // (nocondition: what is drawn on a condition is always drawn)
static int try_noalias;  // (noalias: a read is given the record it names, whichever was drawn into last: target_newest)
static int try_framego;  // (framego: each time ZL and ZR are held together, the next picture's commands are written to the log)
static volatile u32 frame_watch;  // the picture a capture was last asked for in
static int frame_wanted;  // (1: the next picture's commands are written to the log, once: set when a world's parts have been kept)
static int try_nosampler;  // (nosampler: no sampler of the game's is used, each texture read as it was made)
static int try_pixel[2];   // (pixel=X,Y: see frame_pixel)
static int try_nomipfilter;  // (nomipfilter: samplers read a texture's first level only)
static int try_noinvariant;  // (noinvariant: vertex shaders aren't told to work a vertex's place out the same way)
static int try_scissorclear;  // (scissorclear: a clear is kept to the scissor's box)
static int try_grid;  // (grid: a picture's dump also says how much of each first color is covered, which takes long)
static int try_frametime;  // (frametime=S: see where pictures are shown)
static int try_atvideo;    // (atvideo: the trail begins when a video is started)
static int try_noflip;     // (noflip: what is drawn isn't turned over for a window whose origin is the upper left)
static u32 n_uniform_misses;  // (draws whose program needed a uniform buffer that wasn't in memory the game gave)
static u32 n_3d_said;      // (the first draws into a 3D texture have what they left said too)
static u32 frame_from = ~0u;  // (the picture the first program with whole-number attributes was built at)
static int origin_upper;   // the window's pictures begin at the upper left corner (nvnDeviceSetWindowOriginMode)
static int depth_zero;     // clip space's depth runs from 0 at the near plane, not from -w (nvnDeviceSetDepthMode)
static u32 zeros;  // a buffer of zeros: the driver's own constants (a shader's bank 0), where a draw has none of its own
static int depth_zero_how; // 0 not yet looked at, 1 the host's OpenGL was told so (glClipControl), 2 the vertex shaders are given a line
static int try_nodepthmode;
static u32 window_fbo, window_texture, window_w, window_h;
static u32 skip_off, skip_unbuilt;  // draws left out: with drawing turned off by the game (not a fault), with a program that couldn't be built
static u32 window_fbo_gamma, window_texture_gamma;  // the same, drawn into as sRGB (texture_gamma)
static int try_nogamma;

static int astc_given = -1;  // <folder>/astc is on the card (looked for in h_start)
// Switches for finding what a game's trouble comes from, with the port as it is: words in the file <folder>/try, read when OpenGL
// is started (tools/bench/run.py writes it: --try "nomips trail").
//   trail          every command run is said, each line on the card before the next thing (from the first texture past 120)
//   nomips         of a texture, only the first level is given to OpenGL
//   nocompressed   textures of a compressed format are left empty
//   noupload       no texture's texels are given at all
//   nooffscreen    nothing is drawn but to the window
//   noclear        nothing is cleared
//   nodepth        targets are made without their depth
//   nostorage      storage buffers are left unbound
static int try_noarray, try_nolayers;  // (noarray: textures that aren't plain 2D are left empty; nolayers: only their first layer is given)
static u64 try_flat, try_still;  // (flat=HEX: that fragment shader is one plain color instead; still=HEX: that vertex shader puts every vertex at one place)
static int try_proglimit = -1, try_progskip = -1;  // (proglimit=N: no program is built past the Nth; progskip=N: the Nth alone isn't)
static u64 try_key;  // (key=HEX: the trail, from the first draw with a program one of whose shaders has that number)
static int try_trailat = -1;  // (trailat=N: the trail, from the Nth draw asked for, for 600 lines)
static int try_drawlimit = -1, try_drawskip = -1;  // (drawlimit=N: from the Nth draw asked for on, none is done but to the window; drawskip=N: the Nth alone isn't)
static u32 n_asked;  // draws asked for, done or not
static int try_sync = -1;  // (sync=N: from the Nth draw on, each line of the log is on the card before the next thing)
static int try_fbolimit = -1, try_fboskip = -1;  // (fbolimit=N: nothing is drawn to the Nth framebuffer made and those after it; fboskip=N: to the Nth alone)
static int try_trail, try_nomips, try_nocompressed, try_noupload, try_nooffscreen, try_noclear, try_nodepth, try_nostorage;
static void try_read(void) {
    static char text[256];
    FILE *f = fopen(nx2_at("try"), "rb");
    if (!f) return;
    const size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = 0;
    try_trail = strstr(text, "trail") != NULL, try_nomips = strstr(text, "nomips") != NULL, try_nocompressed = strstr(text, "nocompressed") != NULL;
    try_noupload = strstr(text, "noupload") != NULL, try_nooffscreen = strstr(text, "nooffscreen") != NULL, try_noclear = strstr(text, "noclear") != NULL;
    try_nodepth = strstr(text, "nodepth") != NULL, try_nostorage = strstr(text, "nostorage") != NULL;
    const char *limit = strstr(text, "fbolimit="), *skip = strstr(text, "fboskip=");
    if (limit) try_fbolimit = atoi(limit + 9);
    if (strstr(text, "drawlimit=")) try_drawlimit = atoi(strstr(text, "drawlimit=") + 10);
    if (strstr(text, "drawskip=")) try_drawskip = atoi(strstr(text, "drawskip=") + 9);
    if (strstr(text, "trailat=")) try_trailat = atoi(strstr(text, "trailat=") + 8);
    if (strstr(text, "proglimit=")) try_proglimit = atoi(strstr(text, "proglimit=") + 10);
    if (strstr(text, "frame=")) try_frame = atoi(strstr(text, "frame=") + 6);
    if (strstr(text, "frameat=")) try_frameat = atoi(strstr(text, "frameat=") + 8);
    if (strstr(text, "noroom")) try_noroom = 1;
    if (strstr(text, "noalias")) try_noalias = 1;
    if (strstr(text, "nomore")) try_nomore = 1;
    try_steps = strstr(text, "steps") != NULL, try_slices = strstr(text, "slices") != NULL;
    if (strstr(text, "nolater")) try_nolater = 1;
    if (strstr(text, "nostream")) try_nostream = 1;
    if (strstr(text, "nogputime")) try_nogputime = 1;
    if (strstr(text, "nowritemem")) try_nowritemem = 1;
    if (strstr(text, "nolimits")) try_nolimits = 1;
    if (strstr(text, "framego")) try_framego = 1;  // (or by the launcher's setting of the game: h_start)
    try_nosampler = strstr(text, "nosampler") != NULL;
    try_noflip = strstr(text, "noflip") != NULL;
    try_noasync = strstr(text, "noasync") != NULL;
    if (strstr(text, "drawthread")) async_gl = 1;
    try_profile = strstr(text, "profile") != NULL;
    try_oldlists = strstr(text, "oldlists") != NULL;
    try_oldubo = strstr(text, "oldubo") != NULL;
    try_nocache = strstr(text, "nocache") != NULL;
    try_nomorebones = strstr(text, "nomorebones") != NULL;
    try_bones = strstr(text, "bones") != NULL;
    try_nogamma = strstr(text, "nogamma") != NULL;
    try_nodepthmode = strstr(text, "nodepthmode") != NULL;
    if (strstr(text, "depthzero")) depth_zero = 1;
    try_atvideo = strstr(text, "atvideo") != NULL;
    {
        extern volatile int nx2_nvn_calls_armed;
        if (strstr(text, "calls")) nx2_nvn_calls_armed = 1;
    }
    // (synclog: every line of the log is on the card before the next thing is done, from the start: for a game that ends in a
    // fault the console tells the port nothing of, where the log's last lines were lost with it; 2026-11-28)
    if (strstr(text, "synclog")) nx2_log_wait(1), nx2_log("[nvn] <folder>/try has synclog: each line of the log is on the card before the next thing\n");
    try_nocondition = strstr(text, "nocondition") != NULL;
    try_grid = strstr(text, "grid") != NULL;
    try_scissorclear = strstr(text, "scissorclear") != NULL;
    if (strstr(text, "frametime=")) try_frametime = atoi(strstr(text, "frametime=") + 10);
    try_noinvariant = strstr(text, "noinvariant") != NULL;
    try_nomipfilter = strstr(text, "nomipfilter") != NULL;
    if (strstr(text, "pixel=")) sscanf(strstr(text, "pixel=") + 6, "%d,%d", &try_pixel[0], &try_pixel[1]);
    if (strstr(text, "progskip=")) try_progskip = atoi(strstr(text, "progskip=") + 9);
    if (strstr(text, "flat=")) try_flat = strtoull(strstr(text, "flat=") + 5, NULL, 16);
    if (strstr(text, "still=")) try_still = strtoull(strstr(text, "still=") + 6, NULL, 16);
    try_noarray = strstr(text, "noarray") != NULL, try_nolayers = strstr(text, "nolayers") != NULL;
    if (strstr(text, "key=")) try_key = strtoull(strstr(text, "key=") + 4, NULL, 16);
    if (strstr(text, "sync=")) try_sync = atoi(strstr(text, "sync=") + 5);
    if (skip) try_fboskip = atoi(skip + 8);
    nx2_log("[nvn] <folder>/try: %s\n", text);
}
#ifdef NX2_BUILT_NUP
static void prepare_game(void);
static void later_start(EGLConfig config, const EGLint *attributes);
static int drawn_open(void);
static void drawn_again(void);
static void early_start(EGLConfig config, const EGLint *attributes);
static int later_on;
#endif
static void h_start(int w, int h) {
    if (started) return;
    started = 1;
    glvk_caps(nx2_log_at("vulkan-caps.txt"));
    {
        // (A Switch game's are given unless <folder>/noastc says not to: the console's driver says it reads them, and a game's
        // sprites, its menu and its logo are all ASTC and were left empty; Silksong, 2026-11-29. Any other game: with <folder>/astc.)
        FILE *file = fopen(nx2_at("astc"), "rb");
        astc_given = file != NULL;
        if (NX2_SWITCH1_CODE && !astc_given) {
            FILE *not = fopen(nx2_at("noastc"), "rb");
            astc_given = !not;
            if (not) fclose(not);
        }
#ifdef NX2_BUILT_NUP
        {  // (the launcher's settings of this game for the fault-finding tools, each off unless chosen: nupsettings.h)
            extern bool nup_diag_load(uint64_t title_id, int which);
            if (nup_diag_load(nx2_built_config.title_id, 0)) try_framego = 1;
            diag_shots = nup_diag_load(nx2_built_config.title_id, 1), diag_dumps = nup_diag_load(nx2_built_config.title_id, 2);
            if (nup_diag_load(nx2_built_config.title_id, 6)) async_gl = 1;
            if (nup_diag_load(nx2_built_config.title_id, 7)) fps_60 = 1, nx2_log("[nvn] 60 fps is chosen: the game's present interval isn't kept to\n");
            if (nup_diag_load(nx2_built_config.title_id, 8)) try_nostream = 1, try_nocache = 1, plain_buffers = 1, nx2_log("[nvn] plain buffers are chosen: no ring, each attribute told at each draw\n");
            nx2_log("[nvn] the fault-finding tools: the frame capture on ZL and ZR %s, screenshots %s, target dumps %s (the launcher's settings of the game)\n",
                    try_framego ? "on" : "off", diag_shots ? "on" : "off", diag_dumps ? "on" : "off");
        }
#endif
        if (file) fclose(file);
        nx2_log("[nvn] ASTC textures: %s\n", astc_given ? "given to OpenGL (<folder>/noastc: left empty)" : "left empty (no <folder>/astc, or <folder>/noastc)");
        try_read();
    }
    {
        FILE *file = fopen(nx2_at("vulkan"), "rb");
        if (file) {
            fclose(file);
            nx2_log("[nvn] <folder>/vulkan is there: the port's own OpenGL over Vulkan is drawn with, not the host's\n");
            glvk_start(w, h, nx2_at("shaders.spv"));
        }
    }
    if (nx2_vulkan) {
        gl_w = w, gl_h = h;
        async_gl = 0;  // (that is of the host's OpenGL's thread: this one is there always)
        if (!try_noasync) {
            static Thread worker;
            extern void nx2_jobs_run(void *);
            // (on a core of its own, if the system allows another: on the game's it would only take turns with the game)
            u64 allowed = 0, now_mask = 0;
            s32 now_core = 0;
            svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
            svcGetThreadCoreMask(&now_core, &now_mask, CUR_THREAD_HANDLE);
            int core = -2;
            for (int k = 7; k >= 0; k--)
                if (allowed >> k & 1) {
                    core = k;
                    break;
                }
            if (R_SUCCEEDED(threadCreate(&worker, nx2_jobs_run, NULL, NULL, 4 << 20, 0x2C, core)) && R_SUCCEEDED(threadStart(&worker))) async_on = 1;
            nx2_log("[nvn] the lists are run by a thread of the port's own, beside the game: %s (cores the system allows %x; this thread is on core %d of mask %x; the port's on %d)\n",
                    async_on ? "yes" : "NO (it couldn't be started)", allowed, (s64)now_core, now_mask, (s64)core);
        }
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glGenBuffers(16, vbo);
        glGenBuffers(1, &ibo);
        glGenBuffers(32, ubo);
        glGenBuffers(16, sbo);
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, 0, w, h);
        glViewport(0, 0, w, h);
        return;
    }
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major = 0, minor = 0, count = 0;
    eglInitialize(display, &major, &minor);
    eglBindAPI(EGL_OPENGL_ES_API);
    static const EGLint want[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
                                  EGL_RENDERABLE_TYPE, 0x40 /* ES 3 */, EGL_NONE};
    EGLConfig config = 0;
    eglChooseConfig(display, want, &config, 1, &count);
    // (A context whose reads past the end of a buffer give zeros, where the host has such: a translated shader reads its buffers
    // at places it works out as it runs, and one read past an end, with a plain context, is the GPU's fault to take. A game stood still with the driver saying its work for the GPU had failed, at its first draws of models; a Switch 2,
    // 2026-11-23. Asked for in the two ways EGL has; a plain context if neither is to be had.)
    static const EGLint ctx[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
    static const EGLint robust_a[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, 0x30BF /* EGL_CONTEXT_OPENGL_ROBUST_ACCESS_EXT */, 1, EGL_NONE};
    static const EGLint robust_b[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, 0x31B2 /* EGL_CONTEXT_OPENGL_ROBUST_ACCESS */, 1, EGL_NONE};
    const char *kind = "one that answers reads past a buffer's end with zeros";
    const EGLint *context_kind = robust_a;
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, robust_a);
    if (context == EGL_NO_CONTEXT) context = eglCreateContext(display, config, EGL_NO_CONTEXT, robust_b), context_kind = robust_b;
    if (context == EGL_NO_CONTEXT) context = eglCreateContext(display, config, EGL_NO_CONTEXT, ctx), context_kind = ctx, kind = "a plain one (the host has no other)";
    bench_config = config, bench_kind = context_kind;
    nx2_log("[nvn] the OpenGL context: %s\n", kind);
    nwindowSetDimensions(nwindowGetDefault(), (u32)w, (u32)h);
    surface = eglCreateWindowSurface(display, config, nwindowGetDefault(), NULL);
    const EGLBoolean ok = eglMakeCurrent(display, surface, surface, context);
    gl_context = context;
    gl_w = w, gl_h = h;
    nx2_log("[nvn] the host's OpenGL: EGL %u.%u, %d configs, context %p, surface %p, current %u (error %x); a %ux%u picture\n", (u64)major, (u64)minor,
            (s64)count, (u64)context, (u64)surface, (u64)ok, (u64)eglGetError(), (u64)w, (u64)h);
    nx2_log("[nvn] %s; %s; GLSL %s\n", (const char *)glGetString(GL_VERSION), (const char *)glGetString(GL_RENDERER),
            (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION));
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(16, vbo);
    glGenBuffers(1, &ibo);
    glGenBuffers(32, ubo);
    glGenBuffers(16, sbo);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, w, h);
    glViewport(0, 0, w, h);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
#ifdef NX2_BUILT_NUP
    {
        extern bool nup_diag_load(uint64_t title_id, int which);
        const int beside = NX2_SWITCH1_CODE && !nx2_vulkan && nup_diag_load(nx2_built_config.title_id, 12);
        const int again = NX2_SWITCH1_CODE && !nx2_vulkan && drawn_open();
        if (NX2_SWITCH1_CODE && !nx2_vulkan && (beside || again || nup_diag_load(nx2_built_config.title_id, 13))) later_start(config, context_kind);
        prepare_game();
        if (again) drawn_again();
        if (NX2_SWITCH1_CODE && !nx2_vulkan && nup_diag_load(nx2_built_config.title_id, 14)) early_start(config, context_kind);
        if (later_on == 1 && !beside) later_on = 0;  // (they were for the preparing alone)
    }
#endif
    // The lists run by a thread of the port's own, on a core of its own, with OpenGL too: the game goes on to its next picture while
    // the last is drawn. (They were run by the game's thread: a picture of five thousand draws took forty milliseconds of it, and
    // the game was at twenty pictures a second where it has thirty; Animal Crossing's island, 2026-11-29.) The context is the
    // thread's that has it current: given up here, taken by the thread as it begins.
    if (async_gl && !nx2_vulkan && !try_noasync) {
        static Thread worker;
        extern void nx2_jobs_run(void *);
        u64 allowed = 0;
        svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
        int core = -2;
        for (int k = 7; k >= 0; k--)
            if ((allowed >> k & 1) && k != 3 && k != 4) {  // (3: the video decoder's; 4: the log's)
                core = k;
                break;
            }
        if (core >= 0 && core <= 2) core = -2;  // (none but the game's own: wherever the system puts it)
        glFinish();
        const EGLBoolean freed = eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (freed && R_SUCCEEDED(threadCreate(&worker, nx2_jobs_run, NULL, NULL, 4 << 20, 0x2C, core)) && R_SUCCEEDED(threadStart(&worker))) async_on = 1;
        else eglMakeCurrent(display, surface, surface, gl_context), async_gl = 0;
        nx2_log("[nvn] the drawing thread: %s (cores the system allows %x; it has core %d)\n", async_on ? "started, with the OpenGL context" : "NOT started: the game's thread draws", allowed, (s64)core);
    } else async_gl = 0;
}

// The game's GLSL, for the host's OpenGL ES. It is written for desktop OpenGL 4.4 with one of NVIDIA's extensions, by which a texture
// is a 64 bit number in a uniform buffer ("bindless"): uint64_t g_tex0; ... texture2D(sampler2D(g_tex0), uv). OpenGL ES has none of
// that, so: the version line is ES 3.2's, the number becomes two 32 bit ones (the same place and size in the buffer), each gets a
// sampler of its own (g_tex0_s), and where the shader made a sampler of the number it uses that one. The number is still written
// by the game, in its buffer: it is read there at each draw to know which texture the sampler is to have.
static char built[1 << 16];
static int is_name(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
static const char *adapt(const char *src, int fragment, char names[8][48], int *count) {
    u32 n = 0;
    *count = 0;
#define OUT(s) \
    for (const char *q_ = (s); *q_ && n < sizeof built - 1; q_++) built[n++] = *q_
    OUT("#version 320 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n");
    if (!fragment) OUT("#define NX2_VERTEX 1\n");
    // the samplers first: every uint64_t the text declares
    for (const char *p = src; (p = strstr(p, "uint64_t")) != NULL; p += 8) {
        const char *q = p + 8;
        while (*q == ' ' || *q == '\t') q++;
        u32 len = 0;
        while (is_name(q[len]) && len < 40) len++;
        if (!len || *count >= 8) continue;
        memcpy(names[*count], q, len);
        names[*count][len] = 0;
        OUT("uniform sampler2D ");
        OUT(names[*count]);
        OUT("_s;\n");
        (*count)++;
    }
    for (const char *p = src; *p && n < sizeof built - 64;) {
        if (*p == '#' && (!strncmp(p, "#version", 8) || !strncmp(p, "#extension", 10))) {  // (the line is dropped; its end is kept)
            while (*p && *p != '\n') p++;
        } else if (!strncmp(p, "uint64_t", 8) && !is_name(p[8])) {
            OUT("uvec2");
            p += 8;
        } else if (!strncmp(p, "texture2D", 9) && !is_name(p[9])) {
            OUT("texture");
            p += 9;
        } else if (!strncmp(p, "sampler2D", 9) && (p == src || !is_name(p[-1]))) {
            const char *q = p + 9;
            while (*q == ' ' || *q == '\t') q++;
            if (*q != '(') {
                built[n++] = *p++;
                continue;
            }
            q++;
            while (*q == ' ' || *q == '\t') q++;
            u32 len = 0;
            while (is_name(q[len])) len++;
            const char *e = q + len;
            while (*e == ' ' || *e == '\t') e++;
            if (!len || *e != ')') {
                built[n++] = *p++;
                continue;
            }
            for (u32 k = 0; k < len && n < sizeof built - 8; k++) built[n++] = q[k];
            OUT("_s");
            p = e + 1;
        } else {
            built[n++] = *p++;
        }
    }
#undef OUT
    built[n] = 0;
    return built;
}

#include "shaderfix.h"
static void *later_tls[16];
static int later_is(void) {
    const void *const tls = armGetTls();
    for (int k = 0; k < 16; k++)
        if (later_tls[k] == tls) return 1;
    return 0;
}
// (the thread that builds programs beside the drawing has a place of its own for what the last one compiled had)
static int compile_clips_[2];
#define compile_clips compile_clips_[later_is()]  // how many clip distances the vertex shader last compiled writes
static int compiles(u32 kind, const char *src) {
    const u32 s = glCreateShader(kind);
    GLint ok = 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    glDeleteShader(s);
    return ok;
}
static u32 compile_text(u32 kind, const char *src, int id);
static int gathers(void) {
#ifdef NX2_BUILT_NUP
    return !nx2_vulkan && nx2_built_config.title_id == 0x0100f2c0115b6000ull;
#else
    return 0;
#endif
}
// (A vertex shader that writes clip distances needs OpenGL ES's extension for it named: without, 419 of Luigi's Mansion 3's 958
// weren't built, and what they draw was missing. Where the host hasn't it they are built without. 2026-11-29.)
static u32 compile(u32 kind, const char *src, int id) {
    char *other = NULL;
    if (kind == GL_VERTEX_SHADER) {
        compile_clips = shader_clips(src);
        if (compile_clips) {
            static int known = -1;
            other = shader_with(src, src, "#extension GL_EXT_clip_cull_distance : require\n");
            if (known < 0) {
                // (asked with a shader of no one's, so that a fault of this one's isn't taken for the host's)
                known = compiles(kind, "#version 320 es\n#extension GL_EXT_clip_cull_distance : require\nprecision highp float;\n"
                                       "out gl_PerVertex{vec4 gl_Position;float gl_ClipDistance[];};\nvoid main(){gl_Position=vec4(0);gl_ClipDistance[0]=1.0;}\n");
                nx2_log("[nvn] clip distances, as OpenGL ES has them: %s\n", known ? "the host takes them" : "NOT taken: shaders are built without");
            }
            if (!known) free(other), other = shader_unclipped(src), compile_clips = 0;
        }
    } else if (kind == GL_FRAGMENT_SHADER) other = shader_grouped(src);
    else if (kind == GL_COMPUTE_SHADER) other = shader_shared(src);
    if (strstr(src, "textureQueryLod(")) {
        char *named = shader_lod(other ? other : src);
        if (named) free(other), other = named;
        if (named && !compiles(kind, named)) {  // (the host hasn't the extension: worked out from how fast the place changes)
            free(other);
            other = shader_lod_made(src);
        }
    }
    {
        char *first = shader_extensions(other ? other : src);
        if (first) free(other), other = first;
    }
    if (gathers()) {
        char *halves = shader_halves(other ? other : src);
        if (halves) {
            static u32 told, refused;
            if (compiles(kind, halves)) {
                free(other), other = halves;
                if (__atomic_add_fetch(&told, 1, __ATOMIC_RELAXED) <= 12) nx2_log("[nvn] program %d's halves of words are read as OpenGL ES has it (%u such shaders)\n", (s64)id, (u64)told);
            } else {
                free(halves);
                if (__atomic_add_fetch(&refused, 1, __ATOMIC_RELAXED) <= 4) nx2_log("[nvn] program %d's halves of words can't be read as OpenGL ES has it: the host doesn't take the shader so\n", (s64)id);
            }
        }
    }
    if (gathers()) {
        char *only = shader_readonly(other ? other : src);
        if (only) {
            static u32 told, refused;
            if (compiles(kind, only)) {
                free(other), other = only;
                if (__atomic_add_fetch(&told, 1, __ATOMIC_RELAXED) <= 4 || told % 200 == 0) nx2_log("[nvn] program %d's memory that it only reads is said to be only read (%u such shaders)\n", (s64)id, (u64)told);
            } else {
                free(only);
                if (__atomic_add_fetch(&refused, 1, __ATOMIC_RELAXED) <= 4) nx2_log("[nvn] program %d's memory can't be said to be only read: the host doesn't take the shader so\n", (s64)id);
            }
        }
    }
    if (gathers() && (kind == GL_FRAGMENT_SHADER || kind == GL_COMPUTE_SHADER)) {
        char *together = shader_gathered(other ? other : src, kind == GL_FRAGMENT_SHADER);
        if (together) {
            static u32 told, refused;
            if (compiles(kind, together)) {
                free(other), other = together;
                if (__atomic_add_fetch(&told, 1, __ATOMIC_RELAXED) <= 12) nx2_log("[nvn] program %d's additions to memory are put together by its threads (%u such shaders)\n", (s64)id, (u64)told);
            } else {
                free(together);
                if (__atomic_add_fetch(&refused, 1, __ATOMIC_RELAXED) <= 4) nx2_log("[nvn] program %d's additions to memory can't be put together: the host doesn't take the shader so\n", (s64)id);
            }
        }
    }
    const u32 made = compile_text(kind, other ? other : src, id);
    free(other);
    return made;
}
static u32 compile_text(u32 kind, const char *src, int id) {
    // (`noperspective`, which OpenGL ES hasn't: a game's passes over the whole screen say it, where it makes no difference. With it
    // twenty-one of a game's shaders weren't built, and a quarter of its draws were left out; Luigi's Mansion 3, 2026-11-29.)
    char *plain = strstr(src, "noperspective") ? strdup(src) : NULL;
    for (char *at = plain; at && (at = strstr(at, "noperspective"));) memset(at, ' ', 13);
    if (plain) src = plain;
    const u32 s = glCreateShader(kind);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        static char info[1200];
        glGetShaderInfoLog(s, sizeof info - 1, NULL, info);
        nx2_log("[nvn] program %d: its %s shader doesn't compile for the host's OpenGL:\n%s\n", (s64)id, kind == GL_VERTEX_SHADER ? "vertex" : "fragment", info);
        static u32 shown;
        if (shown++ < 3) {  // the text as it was given, in pieces the log takes
            for (const char *p = src; *p && p < src + 24000;) {
                static char piece[400];
                u32 k = 0;
                while (*p && k < sizeof piece - 1) piece[k++] = *p++;
                piece[k] = 0;
                nx2_log("%s", piece);
            }
            nx2_log("\n[nvn] (end of the shader)\n");
        }
    }
    free(plain);
    return s;
}

// The translations of a game's compiled shaders: <folder>/shaders, written when the port is made (tools/shaderpack.py, which
// tools/maxwell.py does the translating for). A table of programs, sorted by their two shaders' numbers, and the GLSL of each.
typedef struct {
    u64 vs, fs, at;
    u32 vs_len, fs_len;
} PackEntry;
static PackEntry *pack;
static u32 pack_count;
// Translations made on the console itself (the translator of build/translator, linked in where it is built: NX2_TRANSLATOR). A
// shader the port's file has no translation of is translated as the game hands it over, kept in memory, and written to
// <folder>/shaders-added.bin, which is read at the next start: so a game needs no PC to be run again for what it showed for the
// first time. A record of that file: "NX2A", the text's length, the vertex shader's number or 0, the fragment shader's or 0
// (a compute shader: its number, and all ones), the text and a zero.
#define ADDED 65536
static struct {
    PackEntry e;
    char *text;
} added[ADDED];
static u32 added_slots[ADDED * 2];  // (a table of them by their numbers: 1 + the place, 0 nothing)
static u32 added_slot(u64 vs, u64 fs) { return (u32)(((vs ^ fs >> 7 ^ fs << 9) * 0x9E3779B97F4A7C15ull) >> 40) % (ADDED * 2); }
static u32 added_count;  // (read by other threads: an entry is whole before it is counted)
static FILE *added_file;
static volatile int added_lock;  // (held while the file is written to or read from)
// (text: the translation in memory, or NULL when it is read from the file as it is asked for, from the place at)
static void added_keep(u64 vs, u64 fs, char *text, u32 len, u64 at) {
    if (added_count >= ADDED) return;
    added[added_count].e.vs = vs, added[added_count].e.fs = fs, added[added_count].e.at = text ? 0 : at;
    added[added_count].e.vs_len = vs && fs != ~0ull ? len : fs == ~0ull ? len : 0, added[added_count].e.fs_len = vs ? 0 : len;
    added[added_count].text = text;
    u32 slot = added_slot(vs, fs);
    while (added_slots[slot]) slot = (slot + 1) % (ADDED * 2);
    __atomic_store_n(&added_slots[slot], added_count + 1, __ATOMIC_RELEASE);
    __atomic_store_n(&added_count, added_count + 1, __ATOMIC_RELEASE);
}
static void added_open(void) {
    // (-2: those of before the banks of textures' handles were told, in shaders-added.bin, are left as they are and not read)
    FILE *f = fopen(nx2_at("shaders-added-2.bin"), "r+b");
    if (!f) f = fopen(nx2_at("shaders-added-2.bin"), "w+b");
    long total = 0, at = 0;
    if (f && !fseek(f, 0, SEEK_END)) total = ftell(f);
    while (f && at + 24 <= total) {
        u32 head[2] = {0};
        u64 keys[2] = {0};
        if (fseek(f, at, SEEK_SET) || fread(head, 4, 2, f) != 2 || fread(keys, 8, 2, f) != 2) break;
        if (head[0] != 0x4132584E /* NX2A */ || head[1] > (4u << 20) || at + 24 + (long)head[1] + 1 > total) break;
        // (a compute shader's text is kept in memory, the few there are; another's is read when a program is built of it)
        char *text = keys[1] == ~0ull ? malloc((size_t)head[1] + 1) : NULL;
        if (keys[1] == ~0ull && (!text || fread(text, 1, (size_t)head[1] + 1, f) != (size_t)head[1] + 1 || text[head[1]])) {
            free(text);
            break;
        }
        added_keep(keys[0], keys[1], text, head[1], (u64)at + 24);
        at += 24 + (long)head[1] + 1;
    }
    if (f) fseek(f, at, SEEK_SET);
    added_file = f;
    nx2_log("[nvn] translations made on the console before (<folder>/shaders-added-2.bin): %u%s\n", (u64)added_count, f ? "" : "; the file could NOT be opened: new ones aren't kept");
}
static const PackEntry *added_find(u64 vs, u64 fs) {
    for (u32 slot = added_slot(vs, fs), at; (at = __atomic_load_n(&added_slots[slot], __ATOMIC_ACQUIRE)) != 0; slot = (slot + 1) % (ADDED * 2))
        if (added[at - 1].e.vs == vs && added[at - 1].e.fs == fs) return &added[at - 1].e;
    return NULL;
}
// (an entry of the ones made here: its two texts as pack_text gives them, or NULL when it isn't one)
static char *added_text(const PackEntry *e) {
    if ((const void *)e < (const void *)added || (const void *)e >= (const void *)(added + ADDED)) return NULL;
    const u32 k = (u32)(((const u8 *)e - (const u8 *)added) / sizeof *added);
    const size_t n = (size_t)e->vs_len + e->fs_len + 2;
    const u32 len = e->vs_len ? e->vs_len : e->fs_len;
    char *both = calloc(1, n);
    if (!both) return NULL;
    if (added[k].text) {
        memcpy(both + (e->vs_len ? 0 : 1), added[k].text, len);
        return both;
    }
    while (__atomic_exchange_n(&added_lock, 1, __ATOMIC_ACQUIRE)) svcSleepThread(100000);
    const int got = added_file && !fseek(added_file, (long)e->at, SEEK_SET) && fread(both + (e->vs_len ? 0 : 1), 1, len, added_file) == len;
    if (added_file) fseek(added_file, 0, SEEK_END);
    __atomic_store_n(&added_lock, 0, __ATOMIC_RELEASE);
    if (!got) {
        SAY(4, "[nvn] a translation made on the console couldn't be read back from the file\n");
        free(both);
        return NULL;
    }
    return both;
}
#ifdef NX2_TRANSLATOR
int nx2_translate(const unsigned char *data, unsigned size, unsigned constants, const unsigned *compute, char **text, char *stage_out);
// The translating is done on a thread of its own with a large stack: the recompiler goes deep.
static struct {
    const u8 *data;
    u32 size, constants;
    const u32 *compute;
    char *text, stage;
    int rc;
} translating;
static void translate_thread(void *arg) {
    (void)arg;
    translating.rc = nx2_translate(translating.data, translating.size, translating.constants, translating.compute, &translating.text, &translating.stage);
}
// How far the translating has come, shown on the screen: a game hands over all its shaders as it loads and shows no picture of its
// own meanwhile (a black screen for minutes, the first time). The count of the ones made in this run in large figures, and a bar
// under them that fills once for every hundred. Drawn with clears alone, so no shader or buffer of the game's is touched; what
// it changes is put back. Only when no list is being run (the lock is tried, not waited for).
static int gl_busy;
void nx2_on_stack(const u64 *c, u32 count, void (*fn)(const u64 *, u32), void *top);
#include "progress.h"
extern const u8 nx2_font[];
static u32 progress_failed, progress_made_before;
static void screen_show(const u32 *px) {
    static u32 texture, fbo;
    const int W = gl_w ? gl_w : 1920, H = gl_h ? gl_h : 1080;
    GLint draw = 0, read = 0, bound = 0, unpack = 0, row = 0, skip_rows = 0, skip_texels = 0, align = 4;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw), glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound), glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row), glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skip_rows), glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skip_texels), glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
    const GLboolean cut = glIsEnabled(GL_SCISSOR_TEST), thrown = glIsEnabled(GL_RASTERIZER_DISCARD);
    glDisable(GL_SCISSOR_TEST), glDisable(GL_RASTERIZER_DISCARD);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0), glPixelStorei(GL_UNPACK_SKIP_ROWS, 0), glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0), glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (!texture) {
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, PROGRESS_W, PROGRESS_H);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    }
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, PROGRESS_W, PROGRESS_H, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, PROGRESS_W, PROGRESS_H, 0, H, W, 0, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    eglSwapBuffers(display, surface);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (u32)draw), glBindFramebuffer(GL_READ_FRAMEBUFFER, (u32)read);
    glBindTexture(GL_TEXTURE_2D, (u32)bound), glBindBuffer(GL_PIXEL_UNPACK_BUFFER, (u32)unpack);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, row), glPixelStorei(GL_UNPACK_SKIP_ROWS, skip_rows), glPixelStorei(GL_UNPACK_SKIP_PIXELS, skip_texels), glPixelStorei(GL_UNPACK_ALIGNMENT, align);
    if (cut) glEnable(GL_SCISSOR_TEST);
    if (thrown) glEnable(GL_RASTERIZER_DISCARD);
}
// While the game shows pictures, that its shaders are translated is said in a line at the top of them, and not in a screen of its own in
// between: that flashed over the game for as long as it was being played (asked for, 2026-11-30). Set by whoever translates; put over
// each picture by whoever shows it, until a second after the last one.
enum { NOTE_W = 420, NOTE_H = 40 };
static volatile u32 note_made;
static volatile u64 note_at, note_shown_at;
static void note_draw(void) {
    __atomic_store_n(&note_shown_at, armGetSystemTick(), __ATOMIC_RELAXED);
    const u64 at = __atomic_load_n(&note_at, __ATOMIC_RELAXED);
    if (nx2_vulkan || !at || armTicksToNs(armGetSystemTick() - at) > 1000000000ull) return;
    static u32 *px, texture, fbo, drawn = ~0u;
    const int W = gl_w ? gl_w : 1920, H = gl_h ? gl_h : 1080;
    if (!px) px = malloc((size_t)PROGRESS_W * PROGRESS_H * 4);
    if (!px) return;
    GLint draw = 0, read = 0, bound = 0, unpack = 0, row = 0, skip_rows = 0, skip_texels = 0, align = 4, unit = 0;
    GLboolean mask[4];
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw), glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read), glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound), glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row), glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skip_rows), glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skip_texels), glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    const GLboolean cut = glIsEnabled(GL_SCISSOR_TEST), thrown = glIsEnabled(GL_RASTERIZER_DISCARD);
    glDisable(GL_SCISSOR_TEST), glDisable(GL_RASTERIZER_DISCARD);
    glColorMask(1, 1, 1, 1);
    if (!texture) {
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, NOTE_W, NOTE_H);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    }
    if (note_made != drawn) {
        char t[64], *e = progress_put(t, "Translating shaders: ");
        drawn = note_made;
        progress_number(e, drawn);
        progress_rect(px, (PROGRESS_W - NOTE_W) / 2, 0, NOTE_W, NOTE_H, progress_rgb(10, 18, 41));
        progress_text(px, nx2_font, 6, 1, progress_rgb(236, 240, 250), t);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, PROGRESS_W), glPixelStorei(GL_UNPACK_SKIP_ROWS, 0), glPixelStorei(GL_UNPACK_SKIP_PIXELS, (PROGRESS_W - NOTE_W) / 2), glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, NOTE_W, NOTE_H, GL_RGBA, GL_UNSIGNED_BYTE, px);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    const int w = NOTE_W * W / PROGRESS_W, h = NOTE_H * H / PROGRESS_H, x = (W - w) / 2;
    glBlitFramebuffer(0, 0, NOTE_W, NOTE_H, x, H, x + w, H - h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (u32)draw), glBindFramebuffer(GL_READ_FRAMEBUFFER, (u32)read);
    glActiveTexture((u32)unit);
    glBindTexture(GL_TEXTURE_2D, (u32)bound), glBindBuffer(GL_PIXEL_UNPACK_BUFFER, (u32)unpack);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, row), glPixelStorei(GL_UNPACK_SKIP_ROWS, skip_rows), glPixelStorei(GL_UNPACK_SKIP_PIXELS, skip_texels), glPixelStorei(GL_UNPACK_ALIGNMENT, align);
    glColorMask(mask[0], mask[1], mask[2], mask[3]);
    if (cut) glEnable(GL_SCISSOR_TEST);
    if (thrown) glEnable(GL_RASTERIZER_DISCARD);
}
// (the picture is made in memory and copied to the screen through a framebuffer of its own: no program, no buffer of the game's)
static void progress_here(const u64 *c, u32 count) {
    (void)c;
    static u32 *px;
    static ProgressState state;
    static u64 first, mark;
    static u32 mark_count;
    if (!px) px = malloc((size_t)PROGRESS_W * PROGRESS_H * 4);
    if (!px) return;
    const u64 now = armGetSystemTick();
    if (!first) first = mark = now, mark_count = count;
    const u64 since = armTicksToNs(now - mark) / 1000000;
    if (since >= 2000) state.rate = (u32)((u64)(count - mark_count) * 1000 / since), mark = now, mark_count = count;
    state.made = count, state.saved = progress_made_before, state.failed = progress_failed;
    state.seconds = (u32)(armTicksToNs(now - first) / 1000000000ull), state.step++;
    progress_draw(px, nx2_font, &state);
    screen_show(px);
    static int said;
    if (!said++) nx2_log("[nvn] the screen that says the shaders are being translated is shown (OpenGL's error %x)\n", (u64)glGetError());
}
static int preparing;
static volatile u32 n_shaders_set;  // (how many programs the game has given their shaders)
#ifdef NX2_BUILT_NUP
#include "romnames.h"
int nx2_rom_host_read(u64 at, void *to, u64 size);
static int romnames_read(uint64_t at, void *to, uint64_t size) { return nx2_rom_host_read(at, to, size); }
static void romnames_thread(void *unused) {
    (void)unused;
    const u64 from = armGetSystemTick();
    const int ok = romnames_open(romnames_read);
    nx2_log("[rom] the names of the game's files: %s (%u; %u ms)\n", ok ? "read" : "NOT to be had", (u64)romnames.count, armTicksToNs(armGetSystemTick() - from) / 1000000);
}
// Until a game's first pictures: what it has loaded. By the drawing's thread while it has nothing to do; with none, as the game gives a
// program its shaders, whose thread has the context then.
static void loading_here(const u64 *c, u32 count) {
    (void)c, (void)count;
    extern volatile u64 nx2_rom_total;
    extern int nx2_log_waits(void);
    static u32 *px;
    static LoadingState state;
    static u64 first, moved, was;
    if (!px) px = malloc((size_t)PROGRESS_W * PROGRESS_H * 4);
    if (!px) return;
    const u64 now = armGetSystemTick(), sum = (u64)n_shaders_set + added_count + nx2_rom_total + jobs_pushed;
    if (!first) first = moved = now, was = sum;
    if (sum != was) was = sum, moved = now;
    state.shaders = n_shaders_set, state.translated = added_count > progress_made_before && progress_made_before ? added_count - progress_made_before : 0, state.megabytes = (u32)(nx2_rom_total >> 20);
    state.seconds = (u32)(armTicksToNs(now - first) / 1000000000ull), state.still = (u32)(armTicksToNs(now - moved) / 1000000000ull), state.step++, state.slow = nx2_log_waits();
    {
        static Thread thread;
        static int begun;
        int which[5];
        if (!begun++ && R_SUCCEEDED(threadCreate(&thread, romnames_thread, NULL, NULL, 0x10000, 0x2E, 4))) threadStart(&thread);
        state.nfiles = romnames_last(which, 5);
        for (int k = 0; k < state.nfiles; k++) romnames_path(which[k], state.files[k], sizeof state.files[k]), state.sizes[k] = (u32)(romnames.list[which[k]].size >> 10);
    }
    loading_draw(px, nx2_font, &state);
    screen_show(px);
    static int said;
    if (!said++) nx2_log("[nvn] the screen that says what the game loads is shown (OpenGL's error %x)\n", (u64)glGetError());
}
// (is it time for it: no picture for a second and a half, and few so far; four times a second)
static int loading_due(void) {
    static u64 last, seen_at;
    static u32 seen = ~0u;
    const u64 now = armGetSystemTick();
    if (!surface || nx2_vulkan || preparing || picture >= 300) return 0;
    if (seen != picture || !seen_at) seen = picture, seen_at = now;
    if (armTicksToNs(now - seen_at) < 1500000000ull || (last && armTicksToNs(now - last) < 250000000ull)) return 0;
    last = now;
    return 1;
}
static void loading_by_game(void) {
    enum { ROOM = 1 << 20 };
    static u8 *stack;
    if (async_on || !loading_due()) return;
    if (!stack) stack = malloc(ROOM);
    if (!stack || __atomic_exchange_n(&gl_busy, 1, __ATOMIC_ACQUIRE)) return;
    nx2_on_stack(NULL, 0, loading_here, stack + ROOM - 64);
    __atomic_store_n(&gl_busy, 0, __ATOMIC_RELEASE);
}
#endif
static void progress_show(u32 count) {
    enum { ROOM = 1 << 20 };
    static u8 *stack;
    static u64 last;
    static u32 shown;
    const u64 now = armGetSystemTick();
    // (Only when shaders come one after another: the sixth within a second of the one before, and on. One or two translated
    // as a room is entered take a hundredth of a second each, and the count flashed over the game for them; 2026-11-28.)
    static u64 seen;
    static u32 run;
    if (!seen || armTicksToNs(now - seen) > 1000000000ull) run = 0;
    seen = now;
    {
        const u64 seen_at = __atomic_load_n(&note_shown_at, __ATOMIC_RELAXED);
        if (picture > 10 && seen_at && armTicksToNs(now - seen_at) < 4000000000ull) {  // (the game shows pictures: a line at their top)
            note_made = count;
            __atomic_store_n(&note_at, now ? now : 1, __ATOMIC_RELAXED);
            return;
        }
    }
    if (preparing) return;  // (it has a screen of its own)
    if (++run < 6) return;
    if (!surface || nx2_vulkan || async_on || (last && armTicksToNs(now - last) < 200000000ull)) return;
    if (!stack) stack = malloc(ROOM);
    if (!stack || __atomic_exchange_n(&gl_busy, 1, __ATOMIC_ACQUIRE)) return;
    last = now;
    nx2_on_stack(NULL, count, progress_here, stack + ROOM - 64);
    __atomic_store_n(&gl_busy, 0, __ATOMIC_RELEASE);
    shown++, (void)shown;
}
// A shader translated and kept (as the host, one at a time). 1: it has a translation now.
static int added_translate(u64 key, const u8 *data, u32 size, u32 constants, const u32 *compute) {
    static u32 made, failed;
    static u64 spent;
    if (!made && !failed) progress_made_before = added_count;
    if (!key || !data || size < 0x88) return 0;
    const u64 t0 = armGetSystemTick();
    translating.data = data, translating.size = size, translating.constants = constants, translating.compute = compute, translating.text = NULL, translating.rc = 1;
    Thread thread;
    if (R_FAILED(threadCreate(&thread, translate_thread, NULL, NULL, 8u << 20, 0x2C, -2))) {
        SAY(2, "[nvn] the thread a shader is translated on couldn't be made\n");
        return 0;
    }
    if (R_SUCCEEDED(threadStart(&thread))) threadWaitForExit(&thread);
    threadClose(&thread);
    const u64 took = armTicksToNs(armGetSystemTick() - t0) / 1000;
    spent += took;
    if (translating.rc || !translating.text) {
        if (failed++ < 12) nx2_log("[nvn] shader %x (%u bytes) couldn't be translated on the console: %s\n", key, (u64)size, translating.text ? translating.text : "no word why");
        progress_failed++;
        free(translating.text);
        return 0;
    }
    const u32 len = (u32)strlen(translating.text);
    const u64 vs = translating.stage == 'f' ? 0 : key, fs = translating.stage == 'f' ? key : translating.stage == 'c' ? ~0ull : 0;
    u64 at = 0;
    if (added_file) {
        const u32 head[2] = {0x4132584E, len};
        const u64 keys[2] = {vs, fs};
        while (__atomic_exchange_n(&added_lock, 1, __ATOMIC_ACQUIRE)) svcSleepThread(100000);
        const long was = fseek(added_file, 0, SEEK_END) ? -1 : ftell(added_file);
        const int wrote = was >= 0 && fwrite(head, 4, 2, added_file) == 2 && fwrite(keys, 8, 2, added_file) == 2 && fwrite(translating.text, 1, (size_t)len + 1, added_file) == (size_t)len + 1 && !fflush(added_file);
        if (made < 64 || !(made & 31)) fsync(fileno(added_file));
        __atomic_store_n(&added_lock, 0, __ATOMIC_RELEASE);
        if (wrote && fs != ~0ull) at = (u64)was + 24;  // (in the file now: not kept in memory too)
    }
    if (at) free(translating.text), translating.text = NULL;
    added_keep(vs, fs, translating.text, len, at);
    made++;
    progress_show(made);
    if (made <= 12 || !(made % 50))
        nx2_log("[nvn] shader %x (a %s shader, %u bytes) translated on the console in %u ms: %u bytes of text; %u so far, %u ms in all\n", key,
                translating.stage == 'v' ? "vertex" : translating.stage == 'f' ? "fragment" : "compute", (u64)size, took / 1000, (u64)len, (u64)made, spent / 1000);
    return 1;
}
#endif
static FILE *pack_file;
static void pack_open(void) {
    // (asked for on more than one thread: the second waits for the first to have read it)
    static int tried;
    int untried = 0;
    if (!__atomic_compare_exchange_n(&tried, &untried, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&tried, __ATOMIC_ACQUIRE) != 2) svcSleepThread(100000);
        return;
    }
    added_open();
    // (<folder>/translate-all: the file made on a PC is left unread, so that every shader is translated on the console; a try
    // of the translator there)
    FILE *all = fopen(nx2_at("translate-all"), "rb");
    if (all) {
        fclose(all);
        nx2_log("[nvn] the translated shaders (<folder>/shaders.bin): left unread (<folder>/translate-all is there): every shader is translated on the console\n");
        __atomic_store_n(&tried, 2, __ATOMIC_RELEASE);
        return;
    }
    FILE *f = fopen(nx2_at("shaders.bin"), "rb");
    u32 head[4] = {0};
    if (!f || fread(head, 4, 4, f) != 4 || head[0] != 0x5332584E /* NX2S */ || head[1] != 1) {
        nx2_log("[nvn] the translated shaders (<folder>/shaders.bin): %s\n", f ? "not a file of this port's" : "not there");
        if (f) fclose(f);
        __atomic_store_n(&tried, 2, __ATOMIC_RELEASE);
        return;
    }
    pack = malloc((size_t)head[2] * sizeof *pack);
    if (pack && fread(pack, sizeof *pack, head[2], f) == head[2]) pack_count = head[2], pack_file = f;
    nx2_log("[nvn] the translated shaders (<folder>/shaders.bin): %u programs\n", (u64)pack_count);
    if (!pack_file) fclose(f);
    __atomic_store_n(&tried, 2, __ATOMIC_RELEASE);
}
static u32 compile(u32 kind, const char *src, int id);
int nx2_log_waits(void);
#define CRUMB(...) do { extern volatile int nx2_loading; if (!nx2_loading && nx2_log_waits()) nx2_log("[at] " __VA_ARGS__); } while (0)
static const PackEntry *pack_find(u64 vs, u64 fs) {
    for (u32 lo = 0, hi = pack_count; lo < hi;) {
        const u32 mid = (lo + hi) / 2;
        const PackEntry *m = &pack[mid];
        if (m->vs == vs && m->fs == fs) return m;
        if (m->vs < vs || (m->vs == vs && m->fs < fs)) lo = mid + 1;
        else hi = mid;
    }
    return added_find(vs, fs);
}
// an entry's two texts, one after the other, each ended by a zero (to be freed), or NULL
static char *pack_text(const PackEntry *e) {
    if ((const void *)e >= (const void *)added && (const void *)e < (const void *)(added + ADDED)) return added_text(e);
    const size_t n = (size_t)e->vs_len + e->fs_len + 2;
    char *both = malloc(n);
    if (!both) return NULL;
    fseek(pack_file, (long)e->at, SEEK_SET);
    if (fread(both, 1, n, pack_file) != n || both[e->vs_len] || both[n - 1]) {
        free(both);
        return NULL;
    }
    return both;
}
// A vertex shader and a fragment shader the file has apart (a game's archive that doesn't say which goes with which: a game's agl_resource), made to agree: what the fragment shader reads of the vertex shader's ("in vec4 v_N;") and that one
// doesn't declare is declared in it, before its main, and left as it starts. The vertex text, to be freed.
static char *vertex_agreeing(const char *vs, const char *fs) {
    char extra[32 * 20];
    int n = 0;
    for (int k = 0; k < 32; k++) {
        char in[24], out[24];
        snprintf(in, sizeof in, "\nin vec4 v_%d;", k);
        snprintf(out, sizeof out, "out vec4 v_%d;", k);
        if (strstr(fs, in) && !strstr(vs, out)) n += snprintf(extra + n, sizeof extra - (size_t)n, "%s\n", out);
    }
    const char *main_at = strstr(vs, "\nvoid main");
    const size_t len = strlen(vs), head = main_at ? (size_t)(main_at - vs) + 1 : len;
    char *text = malloc(len + (size_t)n + 32 * 5 + 1);
    if (!text) return NULL;
    memcpy(text, vs, head);
    memcpy(text + head, extra, (size_t)n);
    memcpy(text + head + n, vs + head, len - head + 1);
    // (What the fragment shader reads as "flat", the vertex shader passes as "flat": OpenGL doesn't link the two otherwise. A
    // game's program 300 wasn't built for it, "vertex shader output v_6 specifies no interpolation qualifier"; log, 2026-11-27.)
    for (int k = 0; k < 32; k++) {
        char in[32], out[24];
        snprintf(in, sizeof in, "\nflat in vec4 v_%d;", k);
        snprintf(out, sizeof out, "\nout vec4 v_%d;", k);
        char *at = strstr(fs, in) ? strstr(text, out) : NULL;
        if (!at && strstr(fs, in) && !strncmp(text, out + 1, strlen(out + 1))) at = text - 1;
        if (!at) continue;
        memmove(at + 6, at + 1, strlen(at + 1) + 1);
        memcpy(at + 1, "flat ", 5);
    }
    return text;
}
static u64 up_flat, up_gl, up_make;  // (of giving textures: put in rows; handed to OpenGL; made)
static u32 up_calls, up_worst;
static u8 build_whole[16];
static u32 build_packed;  // (which colors of the draw's targets take whole numbers: a bit each; see packed_for)
// A vertex shader whose main() leaves by "return;" (every one the recompiler makes does, as its last line) is given a main() of
// the port's that calls it: what the port adds at the end of main() is then run. (Added after the return, it never was: a game
// whose window begins at the upper left was shown upside down, its place never turned over; 2026-11-26.)
static void main_wrapped(char *text) {
    char *at = strstr(text, "\nvoid main()");
    if (!at || !strstr(at, "return;") || strstr(text, "\nvoid nx2_main()")) return;
    memmove(at + 10, at + 6, strlen(at + 6) + 1);
    memcpy(at + 6, "nx2_", 4);
    strcat(text, "\nvoid main() {\n    nx2_main();\n}\n");
}
// Programs built beside the drawing (the launcher's "Background builds"): the text is made here, as ever, and compiled and linked by a
// thread of its own on another core, in a context that shares this one's programs. Until it is done the draws with that program are left
// out. (A program the host hasn't in its cache takes 140 ms: the game stood for it each time something new came in sight; Wonder, 2026-11-30.)
typedef struct Later {
    char *vs, *fs;
    int id;
    u32 gl, ms;
    GLint ok;
    u32 done;
    u8 whole[16];  // (the ways it was asked for: build_known)
    u32 packed;
} Later;
static EGLSurface later_surface = EGL_NO_SURFACE;
static Later *later_ring[256];
static u32 later_put, later_got;
static int later_on, build_later;
static u32 later_count, later_skips, later_worst;
enum { LATER_THREADS = 16 };
static u32 later_lock, later_ready_count, later_failed, later_threads;
static EGLContext later_contexts[LATER_THREADS];
static Thread later_thread_[LATER_THREADS];
static void later_thread(void *which) {
    later_tls[(u64)which] = armGetTls();
    const EGLContext later_context = later_contexts[(u64)which];
    eglBindAPI(EGL_OPENGL_ES_API);
    if (!eglMakeCurrent(display, later_surface, later_surface, later_context)) {
        nx2_log("[later] the second context couldn't be taken (error %x): programs are built as they are drawn with\n", (u64)eglGetError());
        __atomic_add_fetch(&later_failed, 1, __ATOMIC_ACQ_REL);
        return;
    }
    __atomic_add_fetch(&later_ready_count, 1, __ATOMIC_ACQ_REL);
    for (;;) {
        Later *j = NULL;
        while (__atomic_exchange_n(&later_lock, 1, __ATOMIC_ACQUIRE)) svcSleepThread(50000);
        if (later_got != __atomic_load_n(&later_put, __ATOMIC_ACQUIRE)) j = later_ring[later_got & 255], __atomic_store_n(&later_got, later_got + 1, __ATOMIC_RELEASE);
        __atomic_store_n(&later_lock, 0, __ATOMIC_RELEASE);
        if (!j) {
            svcSleepThread(which ? 4000000 : 2000000);
            continue;
        }
        const u64 t0 = armGetSystemTick();
        const u32 vs = compile(GL_VERTEX_SHADER, j->vs, j->id), fs = compile(GL_FRAGMENT_SHADER, j->fs, j->id);
        j->gl = glCreateProgram();
        glAttachShader(j->gl, vs), glAttachShader(j->gl, fs);
        glLinkProgram(j->gl);
        glGetProgramiv(j->gl, GL_LINK_STATUS, &j->ok);
        glDeleteShader(vs), glDeleteShader(fs);
        glFinish();  // (so that the other context sees it whole)
        free(j->vs), free(j->fs), j->vs = j->fs = NULL;
        j->ms = (u32)(armTicksToNs(armGetSystemTick() - t0) / 1000000);
        __atomic_store_n(&j->done, 1, __ATOMIC_RELEASE);
    }
}
// (with the context current and no thread but this one drawing yet)
// (which cores they may have: the game's own only while it isn't running yet)
static void later_cores(int all) {
    u64 allowed = 0;
    svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    const u64 mask = all ? allowed : allowed & 0x18;
    u32 set = 0;
    for (u32 k = 0; k < later_threads; k++) {
        int core = k & 1 ? 3 : 4;
        for (u32 n = 0, want = k % 6; all && n < 6; n++)
            if (allowed >> ((want + n) % 6) & 1) {
                core = (int)((want + n) % 6);
                break;
            }
        if (R_SUCCEEDED(svcSetThreadCoreMask(later_thread_[k].handle, core, (u32)mask))) set++;
    }
    nx2_log("[later] of %u threads that build programs, %u are put on cores %x\n", (u64)later_threads, (u64)set, mask);
}
static void later_start(EGLConfig config, const EGLint *attributes) {
    extern unsigned nup_parallel_load(uint64_t title_id);
    static const EGLint small[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    const char *extensions = eglQueryString(display, EGL_EXTENSIONS);
    const int surfaceless = extensions && strstr(extensions, "EGL_KHR_surfaceless_context") != NULL;
    if (!surfaceless) later_surface = eglCreatePbufferSurface(display, config, small);
    u32 asked = nup_parallel_load(nx2_built_config.title_id);
    if (asked > LATER_THREADS) asked = LATER_THREADS;
    if (!surfaceless) asked = 1;  // (a surface is current in one thread alone)
    u64 allowed = 0;
    svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    for (u32 k = 0; k < asked; k++) {
        later_contexts[k] = eglCreateContext(display, config, gl_context, attributes);
        if (later_contexts[k] == EGL_NO_CONTEXT) {
            nx2_log("[later] the host makes no more contexts that share the first (error %x; %u made)\n", (u64)eglGetError(), (u64)k);
            break;
        }
        // (cores 4 and 3 in turn: not the game's three, and not the one that draws. After whatever else is there.)
        const int wanted = k & 1 ? 3 : 4, core = allowed >> wanted & 1 ? wanted : allowed >> 4 & 1 ? 4 : -2;
        Result rc = threadCreate(&later_thread_[k], later_thread, (void *)(u64)k, NULL, 2 << 20, k ? 0x2E : 0x2D, core);
        if (R_SUCCEEDED(rc)) rc = threadStart(&later_thread_[k]);
        if (R_FAILED(rc)) {
            nx2_log("[later] no more threads are to be had (%x; %u made)\n", (u64)rc, (u64)k);
            break;
        }
        later_threads = k + 1;
        for (int w = 0; __atomic_load_n(&later_ready_count, __ATOMIC_ACQUIRE) + __atomic_load_n(&later_failed, __ATOMIC_ACQUIRE) <= k && w < 500; w++) svcSleepThread(2000000);
        if (__atomic_load_n(&later_failed, __ATOMIC_ACQUIRE)) break;
    }
    const u32 ready = __atomic_load_n(&later_ready_count, __ATOMIC_ACQUIRE);
    later_on = ready ? 1 : -1;
    nx2_log("[later] programs are built beside the drawing: %s (Parallel loading %u: %u threads, on cores 4 and 3 of %x, %s)\n", ready ? "yes" : "NO", (u64)nup_parallel_load(nx2_built_config.title_id), (u64)ready, allowed,
        surfaceless ? "no surface" : later_surface ? "a small surface" : "NO surface could be had");
}
static int program_linked(Program *p, int id, GLint ok);
// --- known begin
// A game makes a program for each of its materials, many of them of the same two shaders, and makes them again with each level: each was
// built anew, 8 ms (Super Mario Bros. Wonder, 2026-11-30). The host's program of two shaders and a way they are drawn with is kept for good
// (it was never let go of before either), with all that is known of it; what a draw gives is said at each draw, not to the program.
enum { KNOWNS = 16384 };
typedef struct Known {
    struct Known *next;
    Program p;
    u8 whole[16];
    u32 packed, ways;
} Known;
static Known *knowns[KNOWNS];
static u32 known_count, known_used;
static u32 known_ways(void) { return (u32)(depth_zero != 0) | (u32)(origin_upper != 0) << 1; }
static u32 known_row(const Program *p) { return (u32)((p->key[0] * 0x9E3779B97F4A7C15ull ^ p->key[1] * 0xC2B2AE3D27D4EB4Full) >> 40) & (KNOWNS - 1); }
static int known_same(const u8 *a, const u8 *b, u32 attrs) {
    for (int k = 0; k < 16; k++)
        if ((attrs >> k & 1) && a[k] != b[k]) return 0;
    return 1;
}
static Known *known_find(const Program *p, const u8 *whole, u32 packed) {
    for (Known *n = knowns[known_row(p)]; n; n = n->next)
        if (n->p.key[0] == p->key[0] && n->p.key[1] == p->key[1] && n->packed == packed && n->ways == known_ways() && known_same(n->whole, whole, n->p.attrs)) return n;
    return NULL;
}
// --- drawn begin
typedef struct {
    u64 key[2];
    u8 whole[16];
    u32 packed, ways;
} Drawn;  // (ways: known_ways; 256: a compute shader, its number in key[0])
enum { DRAWN_MOST = 6000, DRAWN_WAIT = 512 };
static Drawn drawn_wait[DRAWN_WAIT];
static u32 drawn_put, drawn_got, drawn_held;
static int drawn_off;  // (they are built from the file just now)
static void drawn_note(const Drawn *d) {
    if (drawn_off || drawn_held >= DRAWN_MOST || drawn_put - __atomic_load_n(&drawn_got, __ATOMIC_ACQUIRE) >= DRAWN_WAIT) return;
    drawn_wait[drawn_put % DRAWN_WAIT] = *d;
    drawn_held++;
    __atomic_store_n(&drawn_put, drawn_put + 1, __ATOMIC_RELEASE);
}
// (as much of a file as is whole: a write cut short is left out)
static u32 drawn_whole(const u8 *head, long size) { return size < 8 || memcmp(head, "NX2DRWN1", 8) ? 0 : (u32)((size - 8) / (long)sizeof(Drawn)); }
// --- drawn end
static void drawn_thread(void *unused) {
    (void)unused;
    for (;;) {
        svcSleepThread(3000000000ull);
        const u32 put = __atomic_load_n(&drawn_put, __ATOMIC_ACQUIRE);
        if (put == drawn_got) continue;
        FILE *f = fopen(nx2_at("drawn.bin"), "r+b");
        u8 head[8] = {0};
        long size = 0;
        if (f && fread(head, 1, 8, f) == 8) fseek(f, 0, SEEK_END), size = ftell(f);
        const u32 have = drawn_whole(head, size);
        if (!f || size < 8 || memcmp(head, "NX2DRWN1", 8)) {
            if (f) fclose(f);
            f = fopen(nx2_at("drawn.bin"), "w+b");
            if (f) fwrite("NX2DRWN1", 1, 8, f);
        } else fseek(f, 8 + (long)have * (long)sizeof(Drawn), SEEK_SET);
        u32 at = drawn_got;
        for (; f && at != put; at++)
            if (fwrite(&drawn_wait[at % DRAWN_WAIT], sizeof(Drawn), 1, f) != 1) break;
        if (f) fclose(f);
        __atomic_store_n(&drawn_got, put, __ATOMIC_RELEASE);
    }
}
// (a compute shader built, for the game's other programs of the same one)
typedef struct KnownStep {
    struct KnownStep *next;
    Program p;
} KnownStep;
static KnownStep *known_steps;
static void known_keep(const Program *p, const u8 *whole, u32 packed) {
    if (nx2_debug || preparing || !p->key[0] || p->state != 1 || !p->gl || known_count >= 32768 || known_find(p, whole, packed)) return;
    Known *n = malloc(sizeof *n);
    if (!n) return;
    n->p = *p, memcpy(n->whole, whole, 16), n->packed = packed, n->ways = known_ways();
    n->next = knowns[known_row(p)], knowns[known_row(p)] = n, known_count++;
    Drawn d_ = {{p->key[0], p->key[1]}, {0}, packed, known_ways()};
    memcpy(d_.whole, whole, 16);
    drawn_note(&d_);
}
static int known_take(Program *p, const u8 *whole, u32 packed) {
    if (nx2_debug || preparing || !p->key[0]) return 0;
    const Known *n = known_find(p, whole, packed);
    if (!n) return 0;
    const Program *const o = &n->p;
    p->gl = o->gl, p->nsamp = 0, p->ntex = o->ntex, p->nstorage = o->nstorage, p->nssbo = o->nssbo, p->clips = o->clips, p->nxfb = o->nxfb, p->nimage = o->nimage;
    p->attrs = o->attrs, p->shader_constants = o->shader_constants;
    memcpy(p->tex, o->tex, sizeof p->tex), memcpy(p->tex_bank, o->tex_bank, sizeof p->tex_bank), memcpy(p->tex_at, o->tex_at, sizeof p->tex_at);
    memcpy(p->tex_samp, o->tex_samp, sizeof p->tex_samp), memcpy(p->tex_kind, o->tex_kind, sizeof p->tex_kind), memcpy(p->ssbo, o->ssbo, sizeof p->ssbo);
    memcpy(p->xfb_bytes, o->xfb_bytes, sizeof p->xfb_bytes), memcpy(p->image_at, o->image_at, sizeof p->image_at), memcpy(p->whole, o->whole, sizeof p->whole);
    memcpy(p->need, o->need, sizeof p->need);
    p->later = NULL, p->state = 1;
    known_used++;
    return 1;
}
// --- known end
static int later_give(Program *p, int id, const char *vs, const char *fs) {
    if (later_put - __atomic_load_n(&later_got, __ATOMIC_ACQUIRE) >= 250) return 0;
    Later *j = calloc(1, sizeof *j);
    if (!j) return 0;
    j->vs = strdup(vs), j->fs = strdup(fs), j->id = id;
    memcpy(j->whole, build_whole, 16), j->packed = build_packed;
    if (!j->vs || !j->fs) {
        free(j->vs), free(j->fs), free(j);
        return 0;
    }
    p->clips = 0;
    p->later = j, p->state = 2;
    later_ring[later_put & 255] = j;
    __atomic_store_n(&later_put, later_put + 1, __ATOMIC_RELEASE);
    return 1;
}
// (what was waited for, taken over once it is done: 1 when there is no more to wait for)
static int later_ready(Program *p, int id) {
    Later *j = p->later;
    if (!__atomic_load_n(&j->done, __ATOMIC_ACQUIRE)) {
        later_skips++;
        return 0;
    }
    p->gl = j->gl, p->later = NULL, p->state = -1;
    later_count++;
    if (j->ms > later_worst) later_worst = j->ms;
    if (later_count <= 4 || !(later_count % 50)) nx2_log("[later] %u programs built beside the drawing (this one %u ms, the longest %u), %u draws left out meanwhile\n", (u64)later_count, (u64)j->ms, (u64)later_worst, (u64)later_skips);
    if (program_linked(p, id, j->ok)) known_keep(p, j->whole, j->packed);
    free(j);
    return 1;
}
static u32 built_count;
static int build_translated(Program *p, int id) {
    static u32 missing;
    static int asked;
    const int nth = asked++;
    if (nx2_debug) nx2_log("[nvn] program %d is the %dth to be built (shaders %x, %x)\n", (s64)id, (s64)nth, p->key[0], p->key[1]);
    if ((try_proglimit >= 0 && nth >= try_proglimit) || nth == try_progskip) return 0;
    if (nx2_vulkan) {
        // (Over Vulkan a program is two of the port's shaders as SPIR-V, by their numbers. What OpenGL's text was changed for is
        // said to the pipeline instead: an attribute given as whole numbers, which way up, where clip space's depth begins.)
        if (glvk_spirv() && p->raw[0]) {
            static OwnTold own;
            p->gl = glvk_program_own(p->key, p->raw, p->raw_size, p->constant_offset, &own);
            if (!p->gl) {
                if (missing++ < 24) nx2_log("[nvn] program %d (shaders %x, %x) couldn't be made into Vulkan's: nothing is drawn with it\n", (s64)id, p->key[0], p->key[1]);
                return 0;
            }
            n_programs++;
            memcpy(p->need, own.need, sizeof p->need), memset(p->whole, 0, sizeof p->whole);
            p->shader_constants = (u8)own.shader_constants, p->ntex = (int)own.units, p->nsamp = 0, p->attrs = 0, p->state = 1, p->clips = 0, p->nxfb = 0, p->nimage = 0;
            for (u32 k = 0; k < own.units; k++)
                p->tex[k][0] = own.unit[k].stage, p->tex[k][1] = own.unit[k].index, p->tex_bank[k] = own.unit[k].bank, p->tex_at[k] = own.unit[k].at, p->tex_samp[k] = own.unit[k].sampler, p->tex_kind[k] = own.unit[k].gl_kind;
            p->nstorage = (int)own.storages, p->nssbo = (u8)own.storages;
            p->ssbo_written = 0;
            for (u32 k = 0; k < own.storages && k < 16; k++) p->ssbo_written |= (u16)((own.storage[k].written != 0) << k);
            for (u32 k = 0; k < own.storages; k++) p->ssbo[k].binding = own.storage[k].binding, p->ssbo[k].source = own.storage[k].source;
            if (own.zeros) {
                if (!zeros) {
                    static const u8 nothing[4096];
                    glGenBuffers(1, &zeros);
                    glBindBuffer(GL_UNIFORM_BUFFER, zeros);
                    glBufferData(GL_UNIFORM_BUFFER, sizeof nothing, nothing, GL_STATIC_DRAW); { const float points_ = 2047.0f; glBufferSubData(GL_UNIFORM_BUFFER, 0x610, 4, &points_); }
                    glBindBuffer(GL_UNIFORM_BUFFER, 0);
                }
                glBindBufferBase(GL_UNIFORM_BUFFER, 32, zeros), glBindBufferBase(GL_UNIFORM_BUFFER, 33, zeros);
            }
            if (built_count++ < 6) nx2_log("[nvn] program %d made of the game's own shaders, straight into Vulkan: %d textures, %u storage buffers\n", (s64)id, (s64)own.units, (u64)own.storages);
            return 1;
        }
        int units = 0;
        u32 storage = 0;
        u16 attrs = 0;
        memset(p->need, 0, sizeof p->need), memset(p->whole, 0, sizeof p->whole);
        p->gl = glvk_program(p->key[0], p->key[1], build_packed, p->need, p->tex, p->tex_kind, &units, &storage, &attrs);
        if (!p->gl) {
            if (missing++ < 8) nx2_log("[nvn] program %d (shaders %x, %x) isn't in the port's file of SPIR-V: nothing is drawn with it\n", (s64)id, p->key[0], p->key[1]);
            return 0;
        }
        n_programs++;
        p->ntex = units, p->nstorage = (int)storage, p->nsamp = 0, p->attrs = 0, p->state = 1;
        if (built_count++ < 6) nx2_log("[nvn] program %d made of the port's SPIR-V: %d textures, attributes %x\n", (s64)id, (s64)units, (u64)attrs);
        return 1;
    }
    if (known_take(p, build_whole, build_packed)) return 1;
    pack_open();
    {
        // (<folder>/skip: the numbers of shaders, in hexadecimal, that nothing is to be drawn with. To find which one of a game's
        // makes the GPU give up, without the port being made again.)
        static u64 skip[64];
        static int skips = -1;
        if (skips < 0) {
            skips = 0;
            FILE *f = fopen(nx2_at("skip"), "r");
            unsigned long long v = 0;
            while (f && skips < 64 && fscanf(f, "%llx", &v) == 1) skip[skips++] = v;
            if (f) fclose(f);
            if (skips) nx2_log("[nvn] <folder>/skip names %d shaders: nothing is drawn with them\n", (s64)skips);
        }
        for (int k = 0; k < skips; k++)
            if (skip[k] == p->key[0] || skip[k] == p->key[1]) {
                nx2_log("[nvn] program %d (shaders %x, %x) is one <folder>/skip names: nothing is drawn with it\n", (s64)id, p->key[0], p->key[1]);
                return 0;
            }
    }
    const PackEntry *e = pack_find(p->key[0], p->key[1]);
    char *both = NULL, *apart[2] = {NULL, NULL}, *agreed = NULL;
    const char *vtext = NULL, *ftext = NULL;
    if (e) {
        both = pack_text(e);
        if (both) vtext = both, ftext = both + e->vs_len + 1;
    } else {
        const PackEntry *ev = pack_find(p->key[0], 0), *ef = pack_find(0, p->key[1]);
        if (ev && ef && p->key[0] && p->key[1]) {
            e = ev;
            apart[0] = pack_text(ev), apart[1] = pack_text(ef);
            if (apart[0] && apart[1]) agreed = vertex_agreeing(apart[0], apart[1] + 1);
            if (agreed) vtext = agreed, ftext = apart[1] + 1;
        }
    }
    if (!e) {
        if (missing++ < 8) nx2_log("[nvn] program %d (shaders %x, %x) has no translation in the port's file: nothing is drawn with it\n", (s64)id, p->key[0], p->key[1]);
        // (the first few such are written to the card, <folder>/missing-N-v.bin and -f.bin, to be looked for in the game's files)
        for (int k = 0; missing <= 4 && k < 2; k++) {
            char name[128];
            snprintf(name, sizeof name, nx2_log_at("missing-%u-%c.bin"), missing, k ? 'f' : 'v');
            FILE *f = p->raw[k] ? fopen(name, "wb") : NULL;
            if (f) {
                fwrite(p->raw[k], 1, p->raw_size[k], f);
                fclose(f);
            }
        }
        return 0;
    }
    if (!vtext) {
        nx2_log("[nvn] program %d: its translation couldn't be read from the port's file\n", (s64)id);
        free(both), free(apart[0]), free(apart[1]), free(agreed);
        return 0;
    }
    if (!p->key[1]) {  // (a vertex shader alone: a fragment shader that writes nothing, so only depth is laid down)
        ftext = "#version 320 es\nprecision highp float;\nvoid main() {}\n";
        SAY(6, "[nvn] program %d is a vertex shader alone (%x): built with a fragment shader that writes nothing, for depth and shadows\n", (s64)id, p->key[0]);
    }
    if (try_flat && try_flat == p->key[1]) {
        ftext = "#version 320 es\nprecision highp float;\nlayout(location = 0) out vec4 color;\nvoid main() { color = vec4(1.0, 0.0, 1.0, 1.0); }\n";
        nx2_log("[nvn] program %d: its fragment shader is a plain color instead (<folder>/try)\n", (s64)id);
    }
    if (try_still && try_still == p->key[0]) {
        vtext = "#version 320 es\nprecision highp float;\nvoid main() { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); }\n";
        nx2_log("[nvn] program %d: its vertex shader puts every vertex at one place instead (<folder>/try)\n", (s64)id);
    }
    // (A shader's text may be given in a file of its own, <folder>/shader/<its number in hexadecimal>.glsl, in place of the
    // translation's: to try a change to one shader without the whole file of them made again. Looked for only with the long log on.)
    char *instead[2] = {NULL, NULL};
    for (int k = 0; k < 2 && nx2_debug; k++) {
        char name[128];
        snprintf(name, sizeof name, nx2_at("shader/%016llx.glsl"), (unsigned long long)p->key[k]);
        FILE *f = fopen(name, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        const long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        instead[k] = n > 0 ? malloc((size_t)n + 1) : NULL;
        if (instead[k] && fread(instead[k], 1, (size_t)n, f) == (size_t)n) {
            instead[k][n] = 0;
            if (k) ftext = instead[k];
            else vtext = instead[k];
            nx2_log("[nvn] program %d: its %s shader's text is taken from %s\n", (s64)id, k ? "fragment" : "vertex", name);
        }
        fclose(f);
    }
    // the attributes the draw has as whole numbers are declared so (the shader takes their bits by U(), which is given two more forms)
    char *declared = malloc(strlen(vtext) + 2048);
    memset(p->whole, 0, sizeof p->whole);
    p->attrs = 0;
    for (int k = 0; k < 16; k++) {
        char name[16];
        snprintf(name, sizeof name, " a_%d;", k);
        if (strstr(vtext, name)) p->attrs |= (u16)(1u << k);
    }
    if (declared) {
        strcpy(declared, vtext);
        int any = 0;
        for (int k = 0; k < 16; k++) {
            char was[40];
            if (!build_whole[k]) continue;
            snprintf(was, sizeof was, " in vec4 a_%d;", k);
            char *at = strstr(declared, was);
            if (!at) continue;
            memmove(at + 5, at + 4, strlen(at + 4) + 1);
            at[4] = build_whole[k] == 1 ? 'u' : 'i';
            // (and the attribute itself is named a_Nw: a_N is made, below, the same bits as floats, which is what a shader
            // that doesn't read it through U() takes it for. A game's translated shaders read "f_0=a_2.x; u_4=ftou(f_0);":
            // with a_2 declared of whole numbers that didn't compile, the program couldn't be built and every draw with it
            // was left out, some 3000 of a scene's; log, 2026-11-26.)
            char *semi = strchr(at, ';');
            if (semi) memmove(semi + 1, semi, strlen(semi) + 1), *semi = 'w';
            p->whole[k] = build_whole[k], any = 1;
        }
        char *at = any ? strstr(declared, "\nvoid main()") : NULL;
        if (at) {
            char more[1400];
            int n = snprintf(more, sizeof more, "\nuint U(uint x) { return x; }\nuint U(int x) { return uint(x); }");
            for (int k = 0; k < 16; k++)
                if (p->whole[k])
                    n += snprintf(more + n, sizeof more - (size_t)n, "\n#define a_%d %sBitsToFloat(a_%dw)", k, p->whole[k] == 1 ? "uint" : "int", k);
            memmove(at + n, at, strlen(at) + 1);
            memcpy(at, more, (size_t)n);
            vtext = declared;
            if (frame_from == ~0u) frame_from = picture;
            SAY(8, "[nvn] program %d: attributes of whole numbers declared so (%d %d %d %d %d %d %d %d)\n", (s64)id, (s64)p->whole[0], (s64)p->whole[1], (s64)p->whole[2], (s64)p->whole[3], (s64)p->whole[4], (s64)p->whole[5], (s64)p->whole[6], (s64)p->whole[7]);
        } else {
            memset(p->whole, 0, sizeof p->whole);
        }
        // With the window's origin at the upper left (the game's choice, nvnDeviceSetWindowOriginMode), NVN has what a shader
        // puts at the top of clip space in the FIRST row of whatever is drawn to, a texture's as the window's; OpenGL has it in
        // the last. So the vertex shader's place is turned over (and the faces' winding with it, where polygons are set up):
        // what is drawn into a texture and read back by its rows is then where the game reads it. (Without this a game's table of colors had its green axis backwards, white coming out magenta and black green; 2026-11-24.)
        // A vertex's place is worked out the same way by every shader that works it out from the same numbers ("invariant"): a game
        // draws its scene's depth first and then its colors where the depth is EQUAL, with other shaders, and the host's compiler
        // is free to do the sums a little differently in each unless told so. (A game's races had their depth and
        // nothing else: the picture was black behind the race's numbers; 2026-11-24.)
        {
            char *at = strstr(declared, "\nvoid main()");
            static const char more[] = "\ninvariant gl_Position;";
            if (at && !try_noinvariant) {
                memmove(at + sizeof more - 1, at, strlen(at) + 1);
                memcpy(at, more, sizeof more - 1);
                vtext = declared;
            }
        }
        // The depth of clip space from 0 (nvnDeviceSetDepthMode): the host's OpenGL is told so where it can be, and if not the
        // shader's own depth is put where OpenGL's -w..w has it. (A game's shadows are looked up by a depth worked
        // out for 0..1: with OpenGL's the whole race lay in shadow; 2026-11-24.)
        if (depth_zero && !try_nodepthmode && !nx2_vulkan) {
            if (!depth_zero_how) {
                void (*clip)(GLenum, GLenum) = (void (*)(GLenum, GLenum))eglGetProcAddress("glClipControlEXT");
                const char *ext = (const char *)glGetString(GL_EXTENSIONS);
                depth_zero_how = 2;
                if (clip && ext && strstr(ext, "GL_EXT_clip_control")) {
                    while (glGetError()) {}
                    clip(0x8CA1 /* GL_LOWER_LEFT */, 0x935F /* GL_ZERO_TO_ONE */);
                    if (!glGetError()) depth_zero_how = 1;
                }
                nx2_log("[nvn] clip space's depth from 0: %s\n", depth_zero_how == 1 ? "the host's OpenGL is told so (glClipControl)" : "each vertex shader is given a line for it");
            }
            if (depth_zero_how == 2) {
                main_wrapped(declared);
                char *end = strrchr(declared, '}');
                if (end && strstr(declared, "\nvoid main()")) {
                    strcpy(end, "    gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;\n}\n");
                    vtext = declared;
                }
            }
        }
        if (origin_upper && !try_noflip) {
            main_wrapped(declared);
            char *end = strrchr(declared, '}');
            if (end && strstr(declared, "\nvoid main()")) {
                strcpy(end, "    gl_Position.y = -gl_Position.y;\n}\n");
                vtext = declared;
            }
        }
    }
    // A color that is drawn as whole numbers (the blocks of a compressed texture, made by the shader: packed_for) is declared
    // so, and given the registers as they are, not as floats.
    // A fragment shader that writes into an image: OpenGL ES wants each such image declared with a format and a precision, and
    // the translation has neither (it didn't know the format). They are given here, so that the program is built and its draws
    // are made; the images themselves aren't bound by the port yet, so what the shader stores in them goes nowhere. (Three of a
    // game's programs didn't compile for this, and every draw with them was left out; log, 2026-11-26.)
    // (read here, while the translations' texts are still held: they are let go before the program is looked over)
    // Which of the game's storage buffers each of its blocks is: the translation says where in the driver's own constants the
    // block's address is found ("//nx2 ssbo <binding> <offset> <written>", tools/shaders.py), and NVN keeps those addresses in
    // tables of sixteen, 16 bytes each, a table for each stage: the vertex stage's from 0x110, the fragment stage's from 0x510.
    // (Before, block k was given the game's buffer k of all there are, the vertex stage's first: a fragment shader that lights
    // a scene from a list of lights in a storage buffer was given none, and the scene came out all but black; 2026-11-27.)
    p->nssbo = 0;
    for (int stage = 0; stage < 2; stage++) {
        const char *text = stage ? ftext : vtext;
        for (const char *at = text ? strstr(text, "//nx2 ssbo ") : NULL; at && p->nssbo < 16; at = strstr(at + 1, "//nx2 ssbo ")) {
            unsigned binding = 0, offset = 0, written = 0;
            if (sscanf(at, "//nx2 ssbo %u %u %u", &binding, &offset, &written) != 3 || binding > 15) continue;
            const u32 base = stage ? 0x510 : 0x110;
            const int slot = offset >= base && offset < base + 0x100 && !((offset - base) & 15) ? (int)((offset - base) >> 4) : -1;
            p->ssbo[p->nssbo].binding = (u8)binding, p->ssbo[p->nssbo].source = (s8)(slot < 0 ? -1 : stage * 16 + slot);
            SAY(16, "[nvn] program %d: storage block at binding %u is the game's %s buffer %d (its address at %x of the driver's constants)\n", (s64)id, (u64)binding,
                stage ? "fragment" : "vertex", (s64)slot, (u64)offset);
            p->nssbo++;
        }
    }
    // A fragment shader that reads a value of the pixel beside it or below it (the translation's way of a derivative of a whole
    // number: readInvocationARB, of an extension OpenGL ES doesn't have, and the shader didn't compile; a game's program with
    // five colors out, 2026-11-27). Given the same from a derivative: the value taken as a float's bits, plus or minus how it
    // changes to the next pixel, by which of the two pixels of its pair this one is.
    char *besides = strstr(ftext, "readInvocationARB(") ? malloc(strlen(ftext) + 1024) : NULL;
    if (besides) {
        static const char call[] = "readInvocationARB(", mid[] = ",(gl_SubGroupInvocationARB^(";
        static const char fns[] =
            "uint nx2_beside(uint v){float f=uintBitsToFloat(v);float d=dFdx(f);return floatBitsToUint((int(gl_FragCoord.x)&1)==0?f+d:f-d);}\n"
            "uint nx2_below(uint v){float f=uintBitsToFloat(v);float d=dFdy(f);return floatBitsToUint((int(gl_FragCoord.y)&1)==0?f+d:f-d);}\n";
        char *to = besides;
        const char *from = ftext, *main_at = strstr(ftext, "\nvoid main");
        int done = 0;
        while (*from) {
            if (main_at && from == main_at + 1) memcpy(to, fns, sizeof fns - 1), to += sizeof fns - 1, main_at = NULL;
            const char *m = !strncmp(from, call, sizeof call - 1) ? strstr(from, mid) : NULL;
            const char *digit = m ? m + sizeof mid - 1 : NULL;
            if (m && m - from < 80 && (digit[0] == '0' || digit[0] == '1') && !strncmp(digit + 1, "u+1u)))", 7)) {
                to += sprintf(to, "%s(", digit[0] == '0' ? "nx2_beside" : "nx2_below");
                const size_t n = (size_t)(m - (from + sizeof call - 1));
                memcpy(to, from + sizeof call - 1, n), to += n;
                *to++ = ')';
                from = digit + 8, done++;
            } else *to++ = *from++;
        }
        *to = 0;
        ftext = besides;
        SAY(8, "[nvn] program %d: its fragment shader reads the pixel beside it %d times: given from derivatives\n", (s64)id, (s64)done);
    }
    char *imaged = strstr(ftext, "uniform writeonly uimage") || strstr(ftext, ")uniform uimage") ? malloc(strlen(ftext) + 1024) : NULL;
    if (imaged) {
        char *to = imaged;
        p->nimage = 0;
        for (const char *from = ftext; *from;) {
            static const char open[] = "layout(binding=";
            const char *close = !strncmp(from, open, sizeof open - 1) ? strchr(from, ')') : NULL;
            const int plain = close && !strncmp(close, ")uniform writeonly uimage", 25), formed = close && !plain && !strncmp(close, ")uniform uimage", 15);
            if ((plain || formed) && to - imaged < (long)strlen(ftext) + 900) {
                if (p->nimage < 4) p->image_at[p->nimage++] = (u8)atoi(from + sizeof open - 1);
                const char *comma = memchr(from, ',', (size_t)(close - from));
                const size_t n = (size_t)((comma ? comma : close) - from);
                memcpy(to, from, n), to += n;
                to += sprintf(to, ",r32ui)uniform %shighp ", plain ? "writeonly " : "");
                from = close + (plain ? 19 : 9);  // (past ")uniform writeonly " or ")uniform ")
            } else {
                *to++ = *from++;
            }
        }
        *to = 0;
        ftext = imaged;
        SAY(8, "[nvn] program %d: its fragment shader writes into images: declared with a format; %u of them, the first at binding %u\n", (s64)id, (u64)p->nimage, (u64)p->image_at[0]);
    }
    char *packs = build_packed ? malloc(strlen(ftext) + 64) : NULL;
    if (packs) {
        strcpy(packs, ftext);
        for (int k = 0; k < 8; k++) {
            char name[16], was[48];
            if (!(build_packed >> k & 1)) continue;
            snprintf(name, sizeof name, k ? "color%d" : "color", k);
            snprintf(was, sizeof was, " out vec4 %s;", name);
            char *at = strstr(packs, was);
            if (!at) continue;
            memmove(at + 6, at + 5, strlen(at + 5) + 1);
            at[5] = 'u';
            snprintf(was, sizeof was, "\n    %s = vec4(", name);
            at = strstr(packs, was);
            char *end = at ? strstr(at, ");") : NULL;
            if (!at || !end) continue;
            char line[160];
            int n = snprintf(line, sizeof line, "\n    %s = uvec4(", name);
            for (const char *c = at + strlen(was); c < end && n < 140;) {  // (each part is F(rN) or 0.0: rN, or 0u)
                if (c[0] == 'F' && c[1] == '(') {
                    c += 2;
                    while (c < end && *c != ')') line[n++] = *c++;
                    c++;
                } else if (c[0] == '0' && c[1] == '.') {
                    line[n++] = '0', line[n++] = 'u';
                    c += 3;
                } else {
                    line[n++] = *c++;
                }
            }
            line[n] = 0;
            memmove(at + n, end, strlen(end) + 1);  // (the new line is never the longer)
            memcpy(at, line, (size_t)n);
            SAY(12, "[nvn] program %d: its color %d is given as whole numbers (a compressed texture's blocks)\n", (s64)id, (s64)k);
        }
        ftext = packs;
    }
    // A vertex shader that says which layer of a layered target (a 3D texture's slices, a cube's faces) its triangle goes to.
    // The old console's GPU takes that from the vertex shader; OpenGL ES takes it only from a geometry shader. The translation
    // has the layer in one of the values the vertex shader passes on, and says which in a line of its own (tools/shaders.py:
    // "//nx2 layer v_N.c"). A geometry shader is made here that hands every triangle on as it came, with its layer set, and the
    // fragment shader reads what that one passes (g_N) in place of the vertex shader's (v_N). Without it every triangle went to
    // the first layer and the fragment shader read a layer nothing had set: a game's 3D tables of colors were drawn so, and the
    // console recorded a crash of the GPU as the first was (two runs alike; 2026-11-26).
    u32 gs = 0;
    char *layered = NULL;
    {
        const char *mark = strstr(vtext, "//nx2 layer v_");
        int li = -1;
        char lc = 0;
        if (mark && sscanf(mark, "//nx2 layer v_%d.%c", &li, &lc) == 2 && li >= 0 && li < 32 && (lc == 'x' || lc == 'y' || lc == 'z' || lc == 'w')) {
            enum { ROOM = 8192 };
            char *g = malloc(ROOM);
            layered = malloc(strlen(ftext) + 1);
            u32 have = 0;
            int n = 0;
            if (g && layered) {
                n = snprintf(g, ROOM, "#version 320 es\nprecision highp float;\nprecision highp int;\nlayout(triangles) in;\nlayout(triangle_strip, max_vertices = 3) out;\n");
                for (int k = 0; k < 32; k++) {
                    char name[32];
                    snprintf(name, sizeof name, "out vec4 v_%d;", k);
                    if (!strstr(vtext, name)) continue;
                    have |= 1u << k;
                    snprintf(name, sizeof name, "flat in vec4 v_%d;", k);
                    n += snprintf(g + n, (size_t)(ROOM - n), "in vec4 v_%d[];\n%sout vec4 g_%d;\n", k, strstr(ftext, name) ? "flat " : "", k);
                }
                n += snprintf(g + n, (size_t)(ROOM - n), "void main() {\n    for (int i = 0; i < 3; i++) {\n        gl_Position = gl_in[i].gl_Position;\n");
                for (int k = 0; k < 32; k++)
                    if (have >> k & 1) n += snprintf(g + n, (size_t)(ROOM - n), "        g_%d = v_%d[i];\n", k, k);
                n += snprintf(g + n, (size_t)(ROOM - n), "        gl_Layer = floatBitsToInt(v_%d[i].%c);\n        EmitVertex();\n    }\n    EndPrimitive();\n}\n", li, lc);
            }
            if (g && layered && (have >> li & 1) && n < ROOM - 1) {
                strcpy(layered, ftext);
                for (char *c = layered; c[0] && c[1] && c[2]; c++) {
                    const char before = c == layered ? ' ' : c[-1];
                    const int word = (before >= 'a' && before <= 'z') || (before >= 'A' && before <= 'Z') || (before >= '0' && before <= '9') || before == '_';
                    if (!word && c[0] == 'v' && c[1] == '_' && c[2] >= '0' && c[2] <= '9') c[0] = 'g';
                }
                ftext = layered;
                gs = compile(GL_GEOMETRY_SHADER, g, id);
                SAY(8, "[nvn] program %d: its vertex shader says the layer (v_%d.%c): a geometry shader is made to set it (%s)\n", (s64)id, (s64)li, (s64)lc, gs ? "made" : "NOT made");
            }
            free(g);
        }
    }
    // A vertex shader alone may be one whose outputs the game keeps in buffers, to draw from later (transform feedback: a game
    // works out its people's bones so, once a picture, and draws them from what was kept. Without it they were drawn from
    // whatever lay in those buffers, as huge shards across the scene; 2026-11-27). OpenGL ES keeps whole outputs only, one
    // a buffer, so each output the shader writes gets one more beside it of just the parts written (v_0.x, .y and .z: three
    // floats; v_1.x alone: its 32 bits as they are), set after the shader's own work, and those are the ones kept. Which
    // parts are written is read from the text; the first four outputs at most, a buffer each, in their order.
    char *fed = NULL;
    const char *fed_names[4] = {"nx2_x0", "nx2_x1", "nx2_x2", "nx2_x3"};
    p->nxfb = 0;
    if (!p->key[1] && !gs) {
        // (a shader with a return in it has had its work named nx2_main already, and a main that calls it put after: then the
        // outputs are declared before that work, and set in the main that is there. The skinning shader is such a one, and
        // with the main looked for alone its outputs weren't found: nothing was kept; log, 2026-11-27.)
        const char *named_at = strstr(vtext, "\nvoid nx2_main()");
        const char *main_at = named_at ? named_at : strstr(vtext, "\nvoid main()");
        const char *call_at = named_at ? strstr(named_at, "\n    nx2_main();\n") : NULL;
        if (named_at && !call_at) main_at = NULL;
        int parts[4] = {0, 0, 0, 0}, count = 0;
        for (int k = 0; k < 4 && main_at; k++) {
            char name[24];
            snprintf(name, sizeof name, "out vec4 v_%d;", k);
            if (!strstr(vtext, name)) break;
            for (int part = 3; part >= 0 && !parts[k]; part--) {
                snprintf(name, sizeof name, "\nv_%d.%c=", k, "xyzw"[part]);
                if (strstr(main_at, name)) parts[k] = part + 1;
            }
            if (!parts[k]) break;
            count = k + 1;
        }
        fed = count ? malloc(strlen(vtext) + 1024) : NULL;
        if (fed) {
            const size_t head = (size_t)(main_at - vtext);
            memcpy(fed, vtext, head);
            int n = (int)head;
            for (int k = 0; k < count; k++)
                n += parts[k] == 1 ? sprintf(fed + n, "\nflat out uint nx2_x%d;", k) : sprintf(fed + n, "\nout vec%d nx2_x%d;", parts[k], k);
            if (named_at) {
                // (through the main's last line, not only the one that calls the shader's work: what was put after that call is
                // kept. The line that turns the picture over for a window begun at the upper left is put there, and was dropped
                // here: a game's depth, laid down by such a shader, was upside down under its colors, which are drawn where
                // the depth is equal, so most of its level wasn't drawn and the rest was dark; 2026-11-28.)
                const char *last = strrchr(main_at, '}');
                const size_t to_call = last && last > call_at + 17 ? (size_t)(last - main_at) : (size_t)(call_at + 17 - main_at);
                memcpy(fed + n, main_at, to_call);
                n += (int)to_call;
            } else {
                n += sprintf(fed + n, "\nvoid nx2_main()");
                strcpy(fed + n, main_at + 12);
                n += (int)strlen(main_at + 12);
                n += sprintf(fed + n, "\nvoid main() {\n    nx2_main();\n");
            }
            for (int k = 0; k < count; k++)
                n += parts[k] == 1 ? sprintf(fed + n, "    nx2_x%d = floatBitsToUint(v_%d.x);\n", k, k) : sprintf(fed + n, "    nx2_x%d = v_%d.%s;\n", k, k, parts[k] == 2 ? "xy" : parts[k] == 3 ? "xyz" : "xyzw");
            sprintf(fed + n, "}\n");
            vtext = fed;
            p->nxfb = (u8)count;
            for (int k = 0; k < count; k++) p->xfb_bytes[k] = (u8)(parts[k] * 4);
            SAY(6, "[nvn] program %d (a vertex shader alone, %x): %d of its outputs can be kept in buffers, of %d, %d, %d, %d bytes a vertex\n", (s64)id, p->key[0], (s64)count,
                (s64)parts[0] * 4, (s64)parts[1] * 4, (s64)parts[2] * 4, (s64)parts[3] * 4);
        }
    }
    if (build_later && !gs && !p->nxfb && !strstr(vtext, "gl_ClipDistance") && later_give(p, id, vtext, ftext)) {
        free(fed);
        free(layered);
        free(instead[0]), free(instead[1]), free(declared), free(packs), free(imaged), free(besides);
        free(both), free(apart[0]), free(apart[1]), free(agreed);
        n_programs++;
        return 1;
    }
    const u32 vs = compile(GL_VERTEX_SHADER, vtext, id);
    p->clips = (u8)compile_clips;
    const u32 fs = compile(GL_FRAGMENT_SHADER, ftext, id);
    free(fed);
    free(layered);
    free(instead[0]), free(instead[1]), free(declared), free(packs), free(imaged), free(besides);
    free(both), free(apart[0]), free(apart[1]), free(agreed);
    p->gl = glCreateProgram();
    n_programs++;
    glAttachShader(p->gl, vs);
    glAttachShader(p->gl, fs);
    if (gs) glAttachShader(p->gl, gs);
    if (p->nxfb) glTransformFeedbackVaryings(p->gl, p->nxfb, fed_names, GL_SEPARATE_ATTRIBS);
    glLinkProgram(p->gl);
    GLint ok = 0;
    glGetProgramiv(p->gl, GL_LINK_STATUS, &ok);
    glDeleteShader(vs);
    glDeleteShader(fs);
    if (gs) glDeleteShader(gs);
    if (!program_linked(p, id, ok)) return 0;
    known_keep(p, build_whole, build_packed);
    return 1;
}
// (what a program linked has: its uniform blocks, its textures. With the drawing's context.)
static int program_linked(Program *p, int id, GLint ok) {
    if (!ok) {
        static char info[800];
        glGetProgramInfoLog(p->gl, sizeof info - 1, NULL, info);
        SAY(8, "[nvn] program %d (translated) doesn't link: %s\n", (s64)id, info);
        return 0;
    }
    // The Maxwell GLSL translator names blocks by the hardware bank. NVN
    // BindUniformBuffer slot 0 is bank c[3]. Bank c[1] holds shader literals.
    GLint blocks = 0;
    glGetProgramiv(p->gl, GL_ACTIVE_UNIFORM_BLOCKS, &blocks);
    memset(p->need, 0, sizeof p->need);
    p->shader_constants = 0;
#ifdef NX2_BUILT_NUP
    const bool maxwell_banks = NX2_SWITCH1_CODE;
#else
    const bool maxwell_banks = false;
#endif
    for (GLint b = 0; b < blocks; b++) {
        GLint at = 0, size = 0;
        glGetActiveUniformBlockiv(p->gl, (u32)b, GL_UNIFORM_BLOCK_BINDING, &at);
        glGetActiveUniformBlockiv(p->gl, (u32)b, GL_UNIFORM_BLOCK_DATA_SIZE, &size);
        if (maxwell_banks) {
            char name[32] = {0}, stage = 0, tail = 0;
            unsigned bank = 0;
            glGetActiveUniformBlockName(p->gl, (u32)b, sizeof name, NULL, name);
            if (sscanf(name, "%cs_cbuf_%u%c", &stage, &bank, &tail) == 2 && (stage == 'v' || stage == 'f')) {
                const int fragment = stage == 'f';
                if (bank == 1) {
                    p->shader_constants |= 1u << fragment;
                    at = fragment * 16 + 15;
                } else if (bank >= 3 && bank < 18) {
                    at = fragment * 16 + (int)bank - 3;
                } else if (bank == 0) {
                    // Bank 0 is the old console's driver's own: it puts there what a draw starts from (the first vertex at
                    // 0x640, the first instance at 0x644) and where the shader's storage buffers are. The game's driver isn't
                    // run, so nothing fills it; left at the binding the translation gave it (0, the game's first uniform
                    // buffer's), a shader read the first instance from past the end of some other buffer: 803 of a game's
                    // 8463 shaders read this bank, and the two that set a layer from it drew to no layer there is, the GPU
                    // crashing (2026-11-26). It is given zeros, at a binding no buffer of the game's has: OpenGL's vertex
                    // number already counts from the first vertex, and no draw here has a first instance.
                    if (!zeros) {
                        static const u8 nothing[4096];
                        glGenBuffers(1, &zeros);
                        glBindBuffer(GL_UNIFORM_BUFFER, zeros);
                        glBufferData(GL_UNIFORM_BUFFER, sizeof nothing, nothing, GL_STATIC_DRAW); { const float points_ = 2047.0f; glBufferSubData(GL_UNIFORM_BUFFER, 0x610, 4, &points_); }
                        glBindBuffer(GL_UNIFORM_BUFFER, 0);
                        SAY(1, "[nvn] the driver's own bank of a shader's constants (0) is given zeros, at bindings 32 and 33\n");
                    }
                    at = 32 + fragment;
                    glBindBufferBase(GL_UNIFORM_BUFFER, (u32)at, zeros);
                }
                glUniformBlockBinding(p->gl, (u32)b, (u32)at);
            }
        }
        if (at >= 0 && at < 32) p->need[at] = (u32)size;
    }
    GLint storage = 0;
    glGetProgramInterfaceiv(p->gl, GL_SHADER_STORAGE_BLOCK, GL_ACTIVE_RESOURCES, &storage);
    p->nstorage = storage;
    // its textures: vtexN and ftexN, N being 8 + 2 x the binding NVN knows the texture by
    glUseProgram(p->gl);
    p->ntex = 0;
    for (int stage = 0; stage < 2; stage++)
        for (int each = 0; each < SEPARATE_FROM * 4 && p->ntex < 24; each++) {
            // (and those of another kind at the same place, named with k1 to k3: nx2_fit.cpp)
            const int binding = each % SEPARATE_FROM, kind_ = each / SEPARATE_FROM;
            char name[24];
            snprintf(name, sizeof name, kind_ ? "%ctex%dk%d" : "%ctex%d", stage ? 'f' : 'v', 8 + 2 * binding, kind_);
            const GLint loc = glGetUniformLocation(p->gl, name);
            if (loc < 0) continue;
            glUniform1i(loc, p->ntex);
            p->tex[p->ntex][0] = (u8)stage, p->tex[p->ntex][1] = (u8)binding, p->tex_bank[p->ntex] = 0;
            {
                const char *names[1] = {name};
                GLuint index = 0;
                GLint type = 0;
                glGetUniformIndices(p->gl, 1, names, &index);
                if (index != GL_INVALID_INDEX) glGetActiveUniformsiv(p->gl, 1, &index, GL_UNIFORM_TYPE, &type);
                p->tex_kind[p->ntex] = type == 0x8B5F ? GL_TEXTURE_3D : type == 0x8B60 || type == 0x8DC5 ? GL_TEXTURE_CUBE_MAP :
                                       type == 0x8DC1 || type == 0x8DC4 ? GL_TEXTURE_2D_ARRAY : type == 0x900C || type == 0x900D ? GL_TEXTURE_CUBE_MAP_ARRAY : GL_TEXTURE_2D;
            }
            p->ntex++;
        }
    {  // (those bound apart: vtexWsN and ftexWsN, W being 90 + 2 x the texture's number and N the sampler's; ftexW read with none)
        GLint uniforms = 0;
        glGetProgramiv(p->gl, GL_ACTIVE_UNIFORMS, &uniforms);
        for (GLint u = 0; u < uniforms && p->ntex < 24; u++) {
            char name[48] = {0};
            GLsizei length = 0;
            GLint size = 0;
            GLenum type = 0;
            glGetActiveUniform(p->gl, (GLuint)u, sizeof name - 1, &length, &size, &type, name);
            if ((name[0] != 'v' && name[0] != 'f') || strncmp(name + 1, "tex", 3)) continue;
            {
                unsigned bank = 0, at = 0;
                if (sscanf(name + 4, "b%uw%u", &bank, &at) == 2 && bank >= 3 && bank < 3 + 14 && at < 16384) {
                    const GLint loc = glGetUniformLocation(p->gl, name);
                    if (loc < 0) continue;
                    glUniform1i(loc, p->ntex);
                    p->tex[p->ntex][0] = name[0] == 'f', p->tex[p->ntex][1] = 0, p->tex_samp[p->ntex] = 255;
                    p->tex_bank[p->ntex] = (u8)(1 + (name[0] == 'f' ? 16 : 0) + bank - 3), p->tex_at[p->ntex] = at * 4;
                    p->tex_kind[p->ntex] = type == 0x8B5F ? GL_TEXTURE_3D : type == 0x8B60 || type == 0x8DC5 ? GL_TEXTURE_CUBE_MAP :
                                           type == 0x8DC1 || type == 0x8DC4 ? GL_TEXTURE_2D_ARRAY : type == 0x900C || type == 0x900D ? GL_TEXTURE_CUBE_MAP_ARRAY : GL_TEXTURE_2D;
                    SAY(40, "[nvn] program %d reads %s: a texture whose handle is in the game's own uniform buffer\n", (s64)id, name);
                    p->ntex++;
                    continue;
                }
            }
            char *end = NULL;
            const long word = strtol(name + 4, &end, 10);
            if (end == name + 4 || word < 90 || word >= 90 + 2 * SEPARATES || (word & 1)) continue;
            const GLint loc = glGetUniformLocation(p->gl, name);
            if (loc < 0) continue;
            glUniform1i(loc, p->ntex);
            p->tex[p->ntex][0] = name[0] == 'f', p->tex[p->ntex][1] = (u8)(SEPARATE_FROM + (word - 90) / 2), p->tex_bank[p->ntex] = 0;
            p->tex_samp[p->ntex] = *end == 's' ? (u8)strtol(end + 1, NULL, 10) : 255;
            p->tex_kind[p->ntex] = type == 0x8B5F ? GL_TEXTURE_3D : type == 0x8B60 || type == 0x8DC5 ? GL_TEXTURE_CUBE_MAP :
                                   type == 0x8DC1 || type == 0x8DC4 ? GL_TEXTURE_2D_ARRAY : type == 0x900C || type == 0x900D ? GL_TEXTURE_CUBE_MAP_ARRAY : GL_TEXTURE_2D;
            SAY(80, "[nvn] program %d reads %s: a texture bound apart from its sampler (texture %d, sampler %d)\n", (s64)id, name, (s64)(word - 90) / 2, (s64)p->tex_samp[p->ntex]);
            p->ntex++;
        }
    }
    p->nsamp = 0;
    p->state = 1;
    if (built_count++ < 6) nx2_log("[nvn] program %d built from its translation: %d uniform blocks, %d textures\n", (s64)id, (s64)blocks, (s64)p->ntex);
    return 1;
}

static const u8 *uniform_source(const Program *p, u32 slot, const u8 *ptr, u64 *size) {
    const u32 stage = slot / 16;
    if ((slot & 15) == 15 && (p->shader_constants & (1u << stage))) {
        const u32 offset = p->constant_offset[stage], end = p->raw_size[stage];
        *size = offset && offset < end ? end - offset : 0;
        return *size ? p->raw[stage] + offset : NULL;
    }
    if (!ptr) *size = 0;
    return ptr;
}

// Which programs the game stands still for, though it was prepared: how long those took that the draw's own ways (whole-number attributes,
// a compressed texture drawn to as another) or a storage of their own set apart from what was built ahead, and the others.
static void build_note(const Program *p, u32 us) {
    static u32 count[4], slow[4], ms[4], said, in_all, known_was;
    u32 whole = 0;
    for (int k = 0; k < 16; k++) whole |= (u32)(build_whole[k] != 0) << k;
    if (known_used != known_was) {
        known_was = known_used;
        return;
    }
    const int kind = p->state == 2 ? 3 : whole ? 1 : build_packed ? 2 : 0;
    count[kind]++, slow[kind] += us >= 25000, ms[kind] += (us + 500) / 1000;
    if (us >= 25000 && said < 60) said++, nx2_log("[build] picture %u: a program took %u ms: shaders %x, %x; whole-number attributes %x (they are declared so: %x), packed %x\n", (u64)picture, (u64)us / 1000, p->key[0], p->key[1], (u64)whole, (u64)p->attrs, (u64)build_packed);
    if (!(++in_all % 50)) nx2_log("[build] programs built as they were drawn with: plain %u (%u slow, %u ms in all), with whole-number attributes %u (%u, %u), packed %u (%u, %u), given to the other thread %u (%u, %u); %u are kept, and were taken %u times more with nothing built\n",
        (u64)count[0], (u64)slow[0], (u64)ms[0], (u64)count[1], (u64)slow[1], (u64)ms[1], (u64)count[2], (u64)slow[2], (u64)ms[2], (u64)count[3], (u64)slow[3], (u64)ms[3], (u64)known_count, (u64)known_used);
}
static void build(Program *p, int id);
// A program whose vertex shader has an attribute one way (whole numbers, or floats) and a draw that gives it the other way: the
// program is built again for that way, and both are kept, each used for the draws it fits. (The attribute was left out of such
// a draw: a model with bones drawn with a program first used for one without came out as a blob, a game's own
// kart among them; 2026-11-24.)
static int program_misfit(const Program *p, const u8 *whole, const u32 *attrib) {
    for (int k = 0; k < 16; k++)
        if ((p->attrs >> k & 1) && (attrib[k] & 255) && (whole[k] != 0) != (build_whole[k] != 0)) return 1;
    return 0;
}
static void program_other(Program *p, int id, const u32 *attrib) {
    u8 was[16];
    const u32 gl = p->gl;
    memcpy(was, p->whole, 16);
    if (p->gl_other && !program_misfit(p, p->whole_other, attrib)) {  // (the other one fits: the two change places)
        p->gl = p->gl_other, memcpy(p->whole, p->whole_other, 16);
        p->gl_other = gl, memcpy(p->whole_other, was, 16);
        return;
    }
    p->gl_other = gl, memcpy(p->whole_other, was, 16);
    const u16 attrs = p->attrs;
    p->state = 0;
    build(p, id);
    if (p->state <= 0 || program_misfit(p, p->whole, attrib)) {  // (it can't be had: as it was, and no more is asked)
        p->gl = gl, memcpy(p->whole, was, 16), p->gl_other = 0, p->state = 1, p->attrs = 0;
        SAY(8, "[nvn] program %d couldn't be built again for a draw's other kind of attributes\n", (s64)id);
        return;
    }
    p->attrs = attrs;
    SAY(8, "[nvn] program %d is built a second time, for draws that give its attributes the other way (whole numbers or floats)\n", (s64)id);
}
static void build(Program *p, int id) {
    p->state = -1;
    if (!p->src[0] || !p->src[1]) {
        if (p->key[0] && (p->key[1] || (!p->src[0] && !p->src[1]))) {  // (or a vertex shader alone: see pair_programs)
            build_translated(p, id);
            return;
        }
        SAY(8, "[nvn] program %d has neither GLSL text nor compiled shaders this port knows: nothing is drawn with it\n", (s64)id);
        return;
    }
    p->ntex = 0, p->nstorage = 0;
    memset(p->need, 0, sizeof p->need);
    char names[2][8][48];
    int counts[2];
    const u32 vs = compile(GL_VERTEX_SHADER, adapt(p->src[0], 0, names[0], &counts[0]), id);
    const u32 fs = compile(GL_FRAGMENT_SHADER, adapt(p->src[1], 1, names[1], &counts[1]), id);
    p->gl = glCreateProgram();
    n_programs++;
    glAttachShader(p->gl, vs);
    glAttachShader(p->gl, fs);
    glLinkProgram(p->gl);
    GLint ok = 0;
    glGetProgramiv(p->gl, GL_LINK_STATUS, &ok);
    glDeleteShader(vs);
    glDeleteShader(fs);
    if (!ok) {
        static char info[800];
        glGetProgramInfoLog(p->gl, sizeof info - 1, NULL, info);
        nx2_log("[nvn] program %d doesn't link: %s\n", (s64)id, info);
        return;
    }
    // A uniform block is bound by stage and number in NVN, and each stage counts from 0; OpenGL has one row of binding points. So
    // a block's point is its stage's sixteen plus the number its declaration gave.
    GLint blocks = 0;
    glGetProgramiv(p->gl, GL_ACTIVE_UNIFORM_BLOCKS, &blocks);
    int block_slot[16];
    for (GLint b = 0; b < blocks && b < 16; b++) {
        GLint declared = 0, in_fs = 0;
        glGetActiveUniformBlockiv(p->gl, (u32)b, GL_UNIFORM_BLOCK_BINDING, &declared);
        // (which stage a block is of is read from the text, by the block's name: asked of OpenGL, "is it used by the fragment
        // shader" came back no for every block, both went to the vertex stage's points, and a texture's handle was looked for in
        // the vertex stage's buffer; a Switch 2, 2026-11-23)
        char block_name[64] = {0};
        glGetActiveUniformBlockName(p->gl, (u32)b, sizeof block_name - 1, NULL, block_name);
        in_fs = block_name[0] && strstr(p->src[1], block_name) && !strstr(p->src[0], block_name);
        block_slot[b] = (in_fs ? 16 : 0) + (declared & 15);
        glUniformBlockBinding(p->gl, (u32)b, (u32)block_slot[b]);
    }
    glUseProgram(p->gl);
    p->nsamp = 0;
    for (int stage = 0; stage < 2; stage++)
        for (int k = 0; k < counts[stage] && p->nsamp < 8; k++) {
            char s_name[56];
            const char *name = names[stage][k];
            u32 len = (u32)strlen(name);
            memcpy(s_name, name, len);
            memcpy(s_name + len, "_s", 3);
            const GLint loc = glGetUniformLocation(p->gl, s_name);
            GLuint index = GL_INVALID_INDEX;
            glGetUniformIndices(p->gl, 1, &name, &index);
            if (loc < 0 || index == GL_INVALID_INDEX) continue;  // (not used by this build of the shader)
            GLint offset = -1, block = -1;
            glGetActiveUniformsiv(p->gl, 1, &index, GL_UNIFORM_OFFSET, &offset);
            glGetActiveUniformsiv(p->gl, 1, &index, GL_UNIFORM_BLOCK_INDEX, &block);
            if (offset < 0 || block < 0 || block >= 16) continue;
            glUniform1i(loc, p->nsamp);
            p->samp[p->nsamp].unit_uniform = loc, p->samp[p->nsamp].slot = block_slot[block], p->samp[p->nsamp].offset = offset;
            p->nsamp++;
        }
    p->state = 1;
    SAY(6, "[nvn] program %d built: %d uniform blocks, %d textures\n", (s64)id, (s64)blocks, (s64)p->nsamp);
    static u32 shown;
    if (nx2_debug && shown < 2) {  // (the first two, as the host's OpenGL was given them: to read beside what they draw)
        shown++;
        for (int stage = 0; stage < 2; stage++) {
            char names2[8][48];
            int count2;
            const char *a = adapt(p->src[stage], stage, names2, &count2);
            nx2_log("[nvn] program %d's %s shader, adapted:\n", (s64)id, stage ? "fragment" : "vertex");
            for (const char *q = a; *q;) {
                static char piece[400];
                u32 k = 0;
                while (*q && k < sizeof piece - 1) piece[k++] = *q++;
                piece[k] = 0;
                nx2_log("%s", piece);
            }
            nx2_log("\n");
        }
        for (GLint b = 0; b < blocks && b < 16; b++) nx2_log("[nvn]   uniform block %d is at binding point %d\n", (s64)b, (s64)block_slot[b]);
    }
}

// A color format of NVN's, for OpenGL: how it is kept, how its texels are given (0: compressed, given as they are), and the size of
// a block of texels (1x1 for a plain format). The numbers are NVN's own list of formats.
// (1 is one byte a texel: a game's sprites that take their colors from a palette are that, and read as four bytes a texel
// they came out as slivers; a Switch 2, 2026-11-23)
typedef struct {
    u8 nvn, bw, bh, bytes;
    u32 internal, given, type;
} Format;
static const Format formats[] = {
    {1, 1, 1, 1, GL_R8, GL_RED, GL_UNSIGNED_BYTE}, {2, 1, 1, 1, GL_R8_SNORM, GL_RED, GL_BYTE},
    {3, 1, 1, 1, GL_R8UI, GL_RED_INTEGER, GL_UNSIGNED_BYTE}, {11, 1, 1, 4, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT},
    {5, 1, 1, 2, GL_R16F, GL_RED, GL_HALF_FLOAT}, {10, 1, 1, 4, GL_R32F, GL_RED, GL_FLOAT},
    {13, 1, 1, 2, GL_RG8, GL_RG, GL_UNSIGNED_BYTE}, {14, 1, 1, 2, GL_RG8_SNORM, GL_RG, GL_BYTE},
    {17, 1, 1, 4, GL_RG16F, GL_RG, GL_HALF_FLOAT}, {22, 1, 1, 8, GL_RG32F, GL_RG, GL_FLOAT},
    {25, 1, 1, 3, GL_RGB8, GL_RGB, GL_UNSIGNED_BYTE},
    // (Sixteen bits a channel, one, two and four of them, whole and signed: GL_EXT_texture_norm16's. Taken for four bytes a texel, one
    // of a single channel was read twice too far. Then those with no alpha, and those with blue first. The ones several games
    // made that this port didn't know: tools/census.py, 2026-11-30. Those of whole numbers are left: how a shader reads them isn't settled.)
    {6, 1, 1, 2, 0x822A, GL_RED, GL_UNSIGNED_SHORT}, {7, 1, 1, 2, 0x8F98, GL_RED, GL_SHORT},
    {18, 1, 1, 4, 0x822C, GL_RG, GL_UNSIGNED_SHORT}, {19, 1, 1, 4, 0x8F99, GL_RG, GL_SHORT},
    {42, 1, 1, 8, 0x805B, GL_RGBA, GL_UNSIGNED_SHORT}, {43, 1, 1, 8, 0x8F9B, GL_RGBA, GL_SHORT},
    {109, 1, 1, 4, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE}, {113, 1, 1, 8, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT}, {118, 1, 1, 16, GL_RGBA32F, GL_RGBA, GL_FLOAT},
    // (whole numbers, kept as bits: see whole_kind)
    {4, 1, 1, 1, GL_R32F, GL_RED, GL_FLOAT}, {8, 1, 1, 2, GL_R32F, GL_RED, GL_FLOAT}, {9, 1, 1, 2, GL_R32F, GL_RED, GL_FLOAT}, {12, 1, 1, 4, GL_R32F, GL_RED, GL_FLOAT},
    {15, 1, 1, 2, GL_RG32F, GL_RG, GL_FLOAT}, {16, 1, 1, 2, GL_RG32F, GL_RG, GL_FLOAT}, {20, 1, 1, 4, GL_RG32F, GL_RG, GL_FLOAT}, {21, 1, 1, 4, GL_RG32F, GL_RG, GL_FLOAT},
    {24, 1, 1, 8, GL_RG32F, GL_RG, GL_FLOAT}, {44, 1, 1, 8, GL_RGBA32F, GL_RGBA, GL_FLOAT}, {45, 1, 1, 8, GL_RGBA32F, GL_RGBA, GL_FLOAT},
    {47, 1, 1, 16, GL_RGBA32F, GL_RGBA, GL_FLOAT}, {48, 1, 1, 16, GL_RGBA32F, GL_RGBA, GL_FLOAT},
    {153, 1, 1, 4, 0x93A1, 0x80E1, GL_UNSIGNED_BYTE}, {154, 1, 1, 4, 0x93A1, 0x80E1, GL_UNSIGNED_BYTE},
    {37, 1, 1, 4, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE}, {38, 1, 1, 4, GL_RGBA8_SNORM, GL_RGBA, GL_BYTE},
    {41, 1, 1, 8, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT}, {46, 1, 1, 16, GL_RGBA32F, GL_RGBA, GL_FLOAT},
    {55, 1, 1, 4, GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE}, {56, 1, 1, 4, GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE},
    {57, 1, 1, 2, GL_RGBA4, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4}, {59, 1, 1, 2, GL_RGB5_A1, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1},
    {60, 1, 1, 2, GL_RGB565, GL_RGB, GL_UNSIGNED_SHORT_5_6_5}, {61, 1, 1, 4, GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV},
    {63, 1, 1, 4, GL_R11F_G11F_B10F, GL_RGB, GL_UNSIGNED_INT_10F_11F_11F_REV},
    {23, 1, 1, 8, GL_RG32UI, GL_RG_INTEGER, GL_UNSIGNED_INT}, {64, 1, 1, 4, GL_RGB9_E5, GL_RGB, GL_UNSIGNED_INT_5_9_9_9_REV},
    // compressed, in blocks of 4x4: DXT1 (four kinds), DXT3, DXT5, then the same for sRGB; RGTC (one and two channels); BPTC
    {65, 4, 4, 8, 0x83F0, 0, 0}, {66, 4, 4, 8, 0x83F1, 0, 0}, {67, 4, 4, 16, 0x83F2, 0, 0}, {68, 4, 4, 16, 0x83F3, 0, 0},
    {69, 4, 4, 8, 0x8C4C, 0, 0}, {70, 4, 4, 8, 0x8C4D, 0, 0}, {71, 4, 4, 16, 0x8C4E, 0, 0}, {72, 4, 4, 16, 0x8C4F, 0, 0},
    {73, 4, 4, 8, 0x8DBB, 0, 0}, {74, 4, 4, 8, 0x8DBC, 0, 0}, {75, 4, 4, 16, 0x8DBD, 0, 0}, {76, 4, 4, 16, 0x8DBE, 0, 0},
    {77, 4, 4, 16, 0x8E8C, 0, 0}, {78, 4, 4, 16, 0x8E8D, 0, 0}, {79, 4, 4, 16, 0x8E8E, 0, 0}, {80, 4, 4, 16, 0x8E8F, 0, 0},
    // ASTC, in blocks of 16 bytes and of these sizes, then the same for sRGB (A game has both)
    {121, 4, 4, 16, 0X93B0, 0, 0}, {122, 5, 4, 16, 0X93B1, 0, 0}, {123, 5, 5, 16, 0X93B2, 0, 0}, {124, 6, 5, 16, 0X93B3, 0, 0}, {125, 6, 6, 16, 0X93B4, 0, 0}, {126, 8, 5, 16, 0X93B5, 0, 0}, {127, 8, 6, 16, 0X93B6, 0, 0}, {128, 8, 8, 16, 0X93B7, 0, 0}, {129, 10, 5, 16, 0X93B8, 0, 0}, {130, 10, 6, 16, 0X93B9, 0, 0}, {131, 10, 8, 16, 0X93BA, 0, 0}, {132, 10, 10, 16, 0X93BB, 0, 0}, {133, 12, 10, 16, 0X93BC, 0, 0}, {134, 12, 12, 16, 0X93BD, 0, 0},
    {135, 4, 4, 16, 0X93D0, 0, 0}, {136, 5, 4, 16, 0X93D1, 0, 0}, {137, 5, 5, 16, 0X93D2, 0, 0}, {138, 6, 5, 16, 0X93D3, 0, 0}, {139, 6, 6, 16, 0X93D4, 0, 0}, {140, 8, 5, 16, 0X93D5, 0, 0}, {141, 8, 6, 16, 0X93D6, 0, 0}, {142, 8, 8, 16, 0X93D7, 0, 0}, {143, 10, 5, 16, 0X93D8, 0, 0}, {144, 10, 6, 16, 0X93D9, 0, 0}, {145, 10, 8, 16, 0X93DA, 0, 0}, {146, 10, 10, 16, 0X93DB, 0, 0}, {147, 12, 10, 16, 0X93DC, 0, 0}, {148, 12, 12, 16, 0X93DD, 0, 0},
};
// (ASTC, 121 to 148, only with a file <folder>/astc on the card: the host's OpenGL takes such textures without a word, and
// soon after the first of them the GPU's work fails ("completion join failed: status 8", the host's own messages; a game, 2026-11-23). Whether the two have to do with one another is what leaving them out is to show: without the file they
// are left empty, as formats this port doesn't know.)
// --- whole begin
// Formats of whole numbers, 8 and 16 bits, and those of 32: OpenGL has a kind of sampler of its own for them, and how a translated
// shader will read a texture isn't known from it: it takes the numbers as they are, as bits. So such a texture is kept as one of
// 32-bit floats whose BITS are the numbers, as wide as a register of the shader's: read at one place, they come through as they are.
// (Super Mario Bros. Wonder's tables of which tile lies where are of 16 bits; they were left empty, and the ground had holes.)
typedef struct {
    u8 nvn, parts, bytes, sign;  // (the bytes of one part)
} Whole;
static const Whole wholes[] = {{4, 1, 1, 1}, {8, 1, 2, 0}, {9, 1, 2, 1}, {12, 1, 4, 1}, {15, 2, 1, 0}, {16, 2, 1, 1}, {20, 2, 2, 0}, {21, 2, 2, 1},
                               {24, 2, 4, 1}, {44, 4, 2, 0}, {45, 4, 2, 1}, {47, 4, 4, 0}, {48, 4, 4, 1}};
static const Whole *whole_kind(int f) {
    for (u32 k = 0; k < sizeof wholes / sizeof *wholes; k++)
        if (wholes[k].nvn == f) return &wholes[k];
    return NULL;
}
static void whole_wide(u32 *to, const u8 *from, u32 count, const Whole *w) {  // (count: of parts)
    for (u32 k = 0; k < count; k++) {
        if (w->bytes == 1) to[k] = w->sign ? (u32)(s32)(int8_t)from[k] : from[k];
        else if (w->bytes == 2) {
            uint16_t v;
            memcpy(&v, from + (u64)k * 2, 2);
            to[k] = w->sign ? (u32)(s32)(int16_t)v : v;
        } else memcpy(&to[k], from + (u64)k * 4, 4);
    }
}
// --- whole end
static const Format *format_of(int f) {
    // (the file is looked for when OpenGL is started, by the host: this is asked by the game's threads too, where the C library
    // isn't to be used. Looked for here, as it first was, the game ended before its first picture.)
    if (f >= 121 && f <= 148 && astc_given <= 0) return NULL;
    for (u32 k = 0; k < sizeof formats / sizeof *formats; k++)
        if (formats[k].nvn == f) return &formats[k];
    return NULL;
}
static u32 color_format(int f, u32 *given, u32 *type) {
    const Format *x = format_of(f);
    if (!x || !x->given || whole_kind(f)) return 0;  // (those are given by level_give)
    *given = x->given, *type = x->type;
    return x->internal;
}
static volatile int part_lock;
static void part_take(void) {
    while (__atomic_exchange_n(&part_lock, 1, __ATOMIC_ACQUIRE)) svcSleepThread(1000);
}
static void part_give(void) { __atomic_store_n(&part_lock, 0, __ATOMIC_RELEASE); }
static u64 part_from, part_to = ~0ull;  // (of the texture being given: these of its bytes alone)
static u32 texel_bytes(int f) {
    const Format *x = format_of(f);
    return x && x->given ? x->bytes : 4;
}

// How the Switch's GPU keeps a texture that isn't "linear": in blocks. Each level's rows of texels (or of compressed blocks) are
// cut into pieces 64 bytes wide and 8 rows high (512 bytes), those are stacked "block height" high, and within a piece the bytes
// go in a fixed zigzag. A level's rows are padded to a multiple of 64 bytes and its height to a whole block; a smaller level
// halves the block height when it would be more than half empty. A texture of several layers has each layer's levels together,
// a layer padded to a whole block of the first level's kind. The game's files hold their textures laid out so, and hand them to
// NVN as they are. (These rules were checked on a PC against a game's texture files: the level offsets worked out
// this way are the file's own in 8963 textures of 8963, and textures read back through it are pictures; 2026-11-23.)
typedef struct {
    u64 at;  // where the level begins within a layer
    u32 pitch, block, tw, th;  // a row's bytes; the block height's log2; the level's size in texels or compressed blocks
} Level;
static u32 block_default(u32 th) {  // (what the driver picks for a first level of th rows, when a packaged texture doesn't say)
    u32 block = 4;
    while (block > 0 && th <= (8u << (block - 1))) block--;
    return block;
}
static u64 texture_layout(const Format *f, int w, int h, int levels, int block, Level *out, u32 *first_block) {
    u64 at = 0;
    for (int l = 0; l < levels && l < 16; l++) {
        const u32 lw = (u32)(w >> l) ? (u32)(w >> l) : 1, lh = (u32)(h >> l) ? (u32)(h >> l) : 1;
        const u32 tw = (lw + f->bw - 1) / f->bw, th = (lh + f->bh - 1) / f->bh;
        if (block < 0) block = (int)block_default(th);
        while (block > 0 && th <= (8u << (block - 1))) block--;
        if (!l && first_block) *first_block = (u32)block;
        const u32 pitch = (tw * f->bytes + 63) & ~63u, rows = (th + (8u << block) - 1) & ~((8u << block) - 1);
        if (out) out[l].at = at, out[l].pitch = pitch, out[l].block = (u32)block, out[l].tw = tw, out[l].th = th;
        at += (u64)pitch * rows;
    }
    return at;
}
static u64 block_address(u32 xb, u32 y, u32 gobs, u32 bh) {  // (xb: a byte's place in its row; gobs: the row's width in 64 byte pieces)
    const u64 gob = (u64)(y / (8 * bh)) * 512 * bh * gobs + (u64)(xb / 64) * 512 * bh + (u64)(y % (8 * bh) / 8) * 512;
    return gob + (xb % 64 / 32) * 256 + (y % 8 / 2) * 64 + (xb % 32 / 16) * 32 + (y % 2) * 16 + xb % 16;
}

// (A Switch game's: a cube map has six faces whatever depth it was made with, and each face, as each layer of an array, is
// padded to twice the first level's block: 128x128 and 64x64 cubes and a 256x256 texture were placed by a game 0x24000, 0xC000
// and 0xC000 apart, where this had 0x6000, 0x2000 and 0xB000; log, 2026-11-28. Other games' are as they were.)
// (Not twice after all: one block, for the layers of an array and the faces of a cube, as nxnative's sizes, measured from Nintendo's
// driver, have it; MIT. Those two cubes come to the same either way. Read too far apart, the second layer on was another part of the
// texture: Super Mario Bros. Wonder's 105 layers of ground and its cubes of light, 64x64 with two levels; 2026-11-30. A plain
// texture's has no layer to find, and is as it was: what is told of its size is only ever more than it needs.)
static u64 layer_pad(u64 one, u32 first, int target) {
    const u64 to = NX2_SWITCH1_CODE && target != 4 && target != 8 && target != 9 ? (u64)1024 << first : (u64)512 << first;
    return (one + to - 1) & ~(to - 1);
}
static u64 layers_in(int target, u32 gl_target, int depth) {
    if (NX2_SWITCH1_CODE && target == 8) return 6;
    return gl_target == GL_TEXTURE_2D ? 1 : depth > 0 ? (u64)depth : 1;
}
static u32 target_of(const Texture *t) {
    if (t->window || ((t->flags & TEX_LINEAR) && t->target != 4)) return GL_TEXTURE_2D;
    return t->target == 2 ? GL_TEXTURE_3D : t->target == 4 ? GL_TEXTURE_2D_ARRAY : t->target == 8 ? GL_TEXTURE_CUBE_MAP :
           t->target == 9 ? GL_TEXTURE_CUBE_MAP_ARRAY : GL_TEXTURE_2D;
}
static void blocks_get(const u8 *from, const Level *v, u32 x, u32 y, u32 bytes, u32 rows, u8 *to, u64 to_row) {
    for (u32 r = 0; r < rows; r++)
        for (u32 done = 0; done < bytes;) {
            const u32 at = x + done, part = 16 - (at & 15) < bytes - done ? 16 - (at & 15) : bytes - done;
            memcpy(to + to_row * r + done, from + block_address(at & ~15u, y + r, v->pitch / 64, 1u << v->block) + (at & 15), part);
            done += part;
        }
}
// one level of one layer, its texels in plain rows, given to OpenGL
static void level_give(const Texture *t, const Format *f, int level, int layer, int x, int y, int w, int h, const void *texels, u32 bytes) {
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);  // (rows one after the other, with nothing between)
    const u32 face = t->gl_target == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + (u32)layer : t->gl_target;
    const Whole *whole = whole_kind(f->nvn);
    u32 *wide = NULL;
    if (whole) {
        const u64 parts = (u64)w * (u64)h * whole->parts;
        if (w <= 0 || h <= 0 || parts > (64u << 20) || parts * whole->bytes > bytes || !(wide = malloc(parts * 4))) return;
        whole_wide(wide, texels, (u32)parts, whole);
        texels = wide;
    }
    if (t->gl_target == GL_TEXTURE_2D || t->gl_target == GL_TEXTURE_CUBE_MAP) {
        if (f->given) glTexSubImage2D(face, level, x, y, w, h, f->given, f->type, texels);
        else glCompressedTexSubImage2D(face, level, x, y, w, h, f->internal, (GLsizei)bytes, texels);
    } else {
        if (f->given) glTexSubImage3D(face, level, x, y, layer, w, h, 1, f->given, f->type, texels);
        else glCompressedTexSubImage3D(face, level, x, y, layer, w, h, 1, f->internal, (GLsizei)bytes, texels);
    }
    free(wide);
}
// Texels put into a level's part of a texture laid out in blocks: `rows` rows of `bytes` each, from the byte `x` and the row `y` of
// it on (a compressed one's bytes and rows are its blocks'). What upload_blocks reads, the other way about (build/write_test.py).
static void blocks_put(u8 *to, const Level *v, u32 x, u32 y, u32 bytes, u32 rows, const u8 *from, u64 from_row) {
    for (u32 r = 0; r < rows; r++)
        for (u32 done = 0; done < bytes;) {
            const u32 at = x + done, part = 16 - (at & 15) < bytes - done ? 16 - (at & 15) : bytes - done;
            memcpy(to + block_address(at & ~15u, y + r, v->pitch / 64, 1u << v->block) + (at & 15), from + from_row * r + done, part);
            done += part;
        }
}
static u8 *flat;
static u64 flat_room;
enum { ASTC_UPLOAD_BYTES = 2 << 20 };
// How much ASTC texture data is kept with OpenGL at once. It was 256 MB (384 under pressure): a game's scene after its menus
// draws with more 4096x4096 textures than that, 16 MB each, so every picture let go of textures the same picture needed and
// gave them to OpenGL again, with a glFinish each time: the same sixteen or so textures made ready 14 to 22 times each in
// half a minute, and no picture shown (log, 2026-11-26). The host's heap is given as much more (nupbuild.c).
#define ASTC_RESIDENT_BUDGET (1792ull << 20)
#define ASTC_RESIDENT_LIMIT (2048ull << 20)
enum { ASTC_RECLAIM_BYTES = 64 << 20 };

static bool astc_format(const Format *format) {
    return format && format->nvn >= 121 && format->nvn <= 148;
}
// A 3D texture's texels (its first level), laid out in blocks that are also so many slices deep: within a block the slices come
// one after the other, each as a 2D texture's piece of 64 bytes by 8 rows is. (They weren't read at all, and such a texture was
// whatever the GPU's memory held: the table a game passes its picture's colors through is one, 8x8x8, and the whole
// scene came out as colored noise; 2026-11-24.)
static int unpacked_3d(const Texture *t, const Format *f) { return !nx2_vulkan && t->gl_target == GL_TEXTURE_3D && f->internal == 0x8DBB && !f->given; }
static int gpu_wrote_any(const u8 *from, u64 size);
// (Taken for up to sixteen pieces high whatever it was: the driver has them one high, and as deep as a half more than its depth asks for, where
// no packaged layout says otherwise. Zelda's table of the sky's light, 256x32x16, came out with its pieces in other places: no blue in the sky, no
// haze over what is far. The rule is nxnative's, MIT: nvn_tex_layout; looked for among all of them in the table's own bytes as well: build/t282.py.)
static void blocks_3d(const Format *f, int w, int h, int d, int levels, int block, int deep, u32 flags, u8 *high3, u8 *deep3);
static void upload_3d(Texture *t, const Format *f, int id) {
    static u32 said;
    const u32 tw = ((u32)t->w + f->bw - 1) / f->bw, th = ((u32)t->h + f->bh - 1) / f->bh, td = t->depth > 0 ? (u32)t->depth : 1;
    const u32 row = tw * f->bytes, gobs = (row + 63) / 64;
    u32 by = 1u << t->high3, bz = 1u << t->deep3;  // (how many pieces high a block is, and how many slices deep: halved while the texture is smaller)
    while (by > 1 && th <= 8 * (by / 2)) by /= 2;
    while (bz > 1 && td <= bz / 2) bz /= 2;
    const u64 block = 512ull * by * bz, rob = block * gobs, slice = (u64)((th + 8 * by - 1) / (8 * by)) * rob;
    const u64 total = (u64)((td + bz - 1) / bz) * slice, need = (u64)row * th * td;
    if (!f->given || total > t->room || !pool_holds(t->mem, total)) {
        if (said++ < 12)
            nx2_log("[nvn] texture %d (3D, %dx%dx%d, format %d): %s: left empty\n", (s64)id, (s64)t->w, (s64)t->h, (s64)td, (s64)t->format,
                    !f->given ? "of a format not given as plain texels" : "its texels aren't all in memory the game gave");
        return;
    }
    if (need > flat_room) {
        free(flat);
        flat_room = need + (need >> 2), flat = malloc(flat_room);
        if (!flat) {
            flat_room = 0;
            return;
        }
    }
    for (u32 z = 0; z < td; z++)
        for (u32 y = 0; y < th; y++)
            for (u32 xb = 0; xb < row; xb += 16) {
                const u64 gob = (u64)(z / bz) * slice + (u64)(y / (8 * by)) * rob + (u64)(xb / 64) * block + (u64)(z % bz) * 512 * by + (u64)(y / 8 % by) * 512;
                const u64 at = gob + (xb % 64 / 32) * 256 + (y % 8 / 2) * 64 + (xb % 32 / 16) * 32 + (y % 2) * 16;
                memcpy(flat + ((u64)z * th + y) * row + xb, t->mem + at, row - xb < 16 ? row - xb : 16);
            }
    n_uploads++, n_upload_bytes += total;
    {
        u32 lit_ = 0, all_ = 0;
        for (u64 at_ = 0; at_ + 4 <= need; at_ += 64, all_++) lit_ += *(const u32 *)(flat + at_) != 0;
        SAY(24, "[nvn] texture %d (3D, %dx%dx%d, format %d): of what it is given %u of %u looked at aren't nothing; written by the GPU %d; why %u\n", (s64)id, (s64)t->w, (s64)t->h, (s64)td, (s64)t->format, (u64)lit_, (u64)all_,
            (s64)gpu_wrote_any(t->mem, total), (u64)t->why);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, t->w, t->h, (GLsizei)td, f->given, f->type, flat);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    const u32 error = glGetError();
    if (said++ < 12) nx2_log("[nvn] texture %d (3D, %dx%dx%d, format %d) given: blocks %u high, %u deep%s\n", (s64)id, (s64)t->w, (s64)t->h, (s64)td, (s64)t->format, (u64)by, (u64)bz, error ? "; OpenGL REFUSED it" : "");
}
// --- early begin
// Textures given to OpenGL before they are drawn with (the launcher's "Textures ahead"): as the game says that shaders may read one, a thread
// of the port's, with a context that shares the drawing's, makes it and gives it its texels. When it is first drawn with, its memory is summed,
// all of it: is it what was given, the texture is taken as it is; if not, it is given then, as ever. (The drawing thread stood for it, 700 ms
// of 64 MB, nearly all of it in the driver: Super Mario Bros. Wonder's levels, 2026-11-30.)
enum { EARLIES = 1024, EARLY_THREADS = 2, EARLY_LEAST = 16384, EARLY_FREE = 0, EARLY_ASKED, EARLY_MAKING, EARLY_DONE, EARLY_BAD };
#define EARLY_ROOM (256ull << 20)
typedef struct {
    u32 state, gl, picture, serial;  // (serial: in which order they were asked for)
    int unwanted;                    // (while it is made: it is to go)
    Texture t;                       // (what the game said of it, as it was then)
    int levels;
    u64 bytes, sum;
} Early;
static Early earlies[EARLIES];
static u32 early_lock, early_serial, early_threads, early_held[EARLY_THREADS];
static u64 early_bytes;  // (of those asked for, made, and not taken yet)
static u32 n_early_asked, n_early_made, n_early_taken, n_early_changed, n_early_late, n_early_waited, n_early_gone, n_early_bad, n_early_full;
static u64 early_hash, early_waits;
static void early_take_lock(u32 *lock) {
    while (__atomic_exchange_n(lock, 1, __ATOMIC_ACQUIRE)) svcSleepThread(20000);
}
static void early_give_lock(u32 *lock) { __atomic_store_n(lock, 0, __ATOMIC_RELEASE); }
// (a pool is ended: nothing of it is being read once this has returned)
static void early_ended(void) {
    for (u32 k = 0; k < early_threads; k++) early_take_lock(&early_held[k]), early_give_lock(&early_held[k]);
}
static u64 early_sum(const u8 *from, u64 size) {
    u64 a = 0xCBF29CE484222325ull ^ size, b = a ^ 0x9E3779B97F4A7C15ull, e = a ^ 0xC2B2AE3D27D4EB4Full, g = a ^ 0x165667B19E3779F9ull, v[4], i = 0;
    for (; i + 32 <= size; i += 32) {
        memcpy(v, from + i, 32);
        a = (a ^ v[0]) * 0x100000001B3ull, b = (b ^ v[1]) * 0x100000001B3ull, e = (e ^ v[2]) * 0x100000001B3ull, g = (g ^ v[3]) * 0x100000001B3ull;
        a ^= a >> 47, b ^= b >> 47, e ^= e >> 47, g ^= g >> 47;
    }
    for (; i < size; i++) a = (a ^ from[i]) * 0x100000001B3ull;
    return (((a * 0x100000001B3ull ^ b) * 0x100000001B3ull ^ e) * 0x100000001B3ull ^ g) * 0x100000001B3ull;
}
static u64 early_size(const Texture *t, const Format *f, int levels) {
    u32 first = 0;
    const u64 one = texture_layout(f, t->w, t->h, levels, t->block, NULL, &first);
    return layer_pad(one, first, t->target) * (layers_in(t->target, t->gl_target, t->depth) - 1) + one;
}
static int early_levels(const Texture *t) {
    int levels = t->levels, most = 1;
    while ((t->w >> most) || (t->h >> most)) most++;
    if (levels > most) levels = most;
    return levels < 1 ? 1 : levels > 16 ? 16 : levels;
}
static int early_same(const Texture *a, const Texture *b) {
    return a->mem == b->mem && a->w == b->w && a->h == b->h && a->depth == b->depth && a->format == b->format && a->target == b->target && a->levels == b->levels && a->block == b->block && a->gl_target == b->gl_target;
}
static void early_gone(Early *e) { early_bytes -= e->bytes, e->state = EARLY_FREE; }
// (a thread of the game's: shaders may read this one now)
static void early_ask(const Texture *x) {
    if (!early_threads || x->gl || x->window || x->drawn_to || x->written || (x->flags & 8) || (x->flags & TEX_LINEAR) || x->format < 1 || (x->format >= F_DEPTH16 && x->format <= F_DEPTH32F_STENCIL8)) return;
    const Format *f = format_of(x->format);
    if (!f || whole_kind(x->format) || x->w <= 0 || x->h <= 0) return;
    Texture t = *x;
    if (t.pool) t.mem = t.pool->magic == NVN_MAGIC && t.pool->mem ? t.pool->mem + t.offset : NULL;
    t.gl_target = target_of(&t);
    if (!t.mem || t.gl_target == GL_TEXTURE_3D || (t.gl_target == GL_TEXTURE_CUBE_MAP_ARRAY && t.depth % 6)) return;
    const int levels = early_levels(&t);
    const u64 bytes = early_size(&t, f, levels);
    if (bytes < EARLY_LEAST || bytes > 64u << 20 || bytes > t.room || !pool_holds(t.mem, bytes)) return;
    early_take_lock(&early_lock);
    Early *to = NULL;
    for (u32 k = 0; k < EARLIES; k++) {
        if (earlies[k].state == EARLY_FREE) to = to ? to : &earlies[k];
        else if (!earlies[k].unwanted && early_same(&earlies[k].t, &t)) {
            early_give_lock(&early_lock);
            return;
        }
    }
    if (!to || early_bytes + bytes > EARLY_ROOM) n_early_full++;
    else {
        to->t = t, to->levels = levels, to->bytes = bytes, to->picture = picture, to->gl = 0, to->unwanted = 0, to->serial = ++early_serial;
        early_bytes += bytes, n_early_asked++;
        to->state = EARLY_ASKED;
    }
    early_give_lock(&early_lock);
}
// (its texels, by the thread that makes it; 0: they couldn't be had)
static int early_fill(const Texture *t, const Format *f, int levels, u32 *held, u8 **flat_, u64 *flat_room_) {
    Level level[16];
    u32 first = 0;
    const u64 one = texture_layout(f, t->w, t->h, levels, t->block, level, &first), layer_size = layer_pad(one, first, t->target);
    const int layers = (int)layers_in(t->target, t->gl_target, t->depth);
    for (int layer = 0; layer < layers; layer++)
        for (int l = 0; l < levels; l++) {
            const Level *v = &level[l];
            const u32 row = v->tw * f->bytes, bh = 1u << v->block;
            const u64 need = (u64)row * v->th, span = (u64)v->pitch * ((v->th + 8 * bh - 1) & ~(8 * bh - 1));
            const u8 *src = t->mem + layer_size * (u64)layer + v->at;
            if (need > *flat_room_) {
                free(*flat_);
                *flat_room_ = need + (need >> 2), *flat_ = malloc(*flat_room_);
                if (!*flat_) return *flat_room_ = 0;
            }
            // (no more than 256 KB of it at a time with the pool held: a game's thread that ends it waits for that)
            const u32 rows = row ? (262144 / row > 8 ? 262144 / row : 8) : 8;
            for (u32 y0 = 0; y0 < v->th; y0 += rows) {
                early_take_lock(held);
                const int there = pool_holds(src, span);
                for (u32 y = y0; there && y < v->th && y < y0 + rows; y++)
                    for (u32 xb = 0; xb < row; xb += 16) memcpy(*flat_ + (u64)y * row + xb, src + block_address(xb, y, v->pitch / 64, bh), row - xb < 16 ? row - xb : 16);
                early_give_lock(held);
                if (!there) return 0;
            }
            level_give(t, f, l, layer, 0, 0, (t->w >> l) ? (t->w >> l) : 1, (t->h >> l) ? (t->h >> l) : 1, *flat_, (u32)need);
        }
    return !glGetError();
}
static int early_one(u32 which, u8 **flat_, u64 *flat_room_) {
    Early *e = NULL;
    early_take_lock(&early_lock);
    for (u32 k = 0; k < EARLIES; k++)
        if (earlies[k].state == EARLY_ASKED && (!e || earlies[k].serial < e->serial)) e = &earlies[k];
    if (e) e->state = EARLY_MAKING;
    early_give_lock(&early_lock);
    if (!e) return 0;
    const Format *f = format_of(e->t.format);
    // (summed before it is read: is it written meanwhile, its sum isn't this one when it is drawn with)
    early_take_lock(&early_held[which]);
    int ok = pool_holds(e->t.mem, e->bytes);
    if (ok) e->sum = early_sum(e->t.mem, e->bytes);
    early_give_lock(&early_held[which]);
    u32 gl = 0;
    while (glGetError()) {
    }
    if (ok) {
        glGenTextures(1, &gl);
        glBindTexture(e->t.gl_target, gl);
        if (e->t.gl_target == GL_TEXTURE_2D || e->t.gl_target == GL_TEXTURE_CUBE_MAP) glTexStorage2D(e->t.gl_target, e->levels, f->internal, e->t.w, e->t.h);
        else glTexStorage3D(e->t.gl_target, e->levels, f->internal, e->t.w, e->t.h, e->t.depth);
        ok = gl && !glGetError() && early_fill(&e->t, f, e->levels, &early_held[which], flat_, flat_room_);
        glBindTexture(e->t.gl_target, 0);
        glFinish();  // (so that the other context sees it whole)
    }
    early_take_lock(&early_lock);
    if (ok && !e->unwanted) e->gl = gl, e->state = EARLY_DONE, n_early_made++;
    else {
        n_early_bad += !ok;
        early_gone(e);
        ok = 0;
    }
    early_give_lock(&early_lock);
    if (!ok && gl) glDeleteTextures(1, &gl);
    return 1;
}
// (the drawing: this one is to be made. What OpenGL has it as, if it has been; else 0)
static u32 early_take(const Texture *t, int levels) {
    if (!early_threads || (t->flags & 8) || (t->flags & TEX_LINEAR) || t->window || !t->mem) return 0;
    early_take_lock(&early_lock);
    Early *e = NULL;
    for (u32 k = 0; k < EARLIES && !e; k++)
        if (earlies[k].state != EARLY_FREE && !earlies[k].unwanted && earlies[k].t.mem == t->mem) e = &earlies[k];
    if (!e) {
        early_give_lock(&early_lock);
        return 0;
    }
    Texture now = *t;
    now.levels = e->t.levels == t->levels || levels == e->levels ? e->t.levels : t->levels;
    const int same = early_same(&e->t, &now) && e->levels == levels;
    const u64 from = armGetSystemTick();
    if (e->state == EARLY_MAKING && same) {  // (it is being made at this moment: it is waited for, which is no longer than making it)
        n_early_waited++;
        for (int k = 0; k < 8000 && e->state == EARLY_MAKING; k++) {
            early_give_lock(&early_lock);
            svcSleepThread(50000);
            early_take_lock(&early_lock);
        }
        early_waits += armGetSystemTick() - from;
    }
    u32 gl = 0;
    if (e->state == EARLY_MAKING) e->unwanted = 1;
    else if (e->state == EARLY_ASKED) n_early_late++, early_gone(e);
    else if (e->state == EARLY_DONE) {
        const u64 at = armGetSystemTick();
        gl = e->gl;
        if (!same || !pool_holds(t->mem, e->bytes) || early_sum(t->mem, e->bytes) != e->sum) glDeleteTextures(1, &gl), gl = 0, n_early_changed++;
        else n_early_taken++;
        early_hash += armGetSystemTick() - at;
        early_gone(e);
    }
    early_give_lock(&early_lock);
    return gl;
}
// (between pictures: what was made and isn't drawn with goes, after some seconds)
static void early_look(void) {
    if (!early_threads || picture % 64) return;
    early_take_lock(&early_lock);
    u32 gone = 0;
    for (u32 k = 0; k < EARLIES; k++)
        if (earlies[k].state == EARLY_DONE && picture - earlies[k].picture > 1200 && gone < 16) glDeleteTextures(1, &earlies[k].gl), early_gone(&earlies[k]), gone++;
    n_early_gone += gone;
    early_give_lock(&early_lock);
    static u32 said;
    if (n_early_asked != said && picture % 320 == 0)
        said = n_early_asked, nx2_log("[early] asked for so far %u, made %u, taken as they were %u; changed since %u, drawn before their turn %u, waited for %u (%u ms), never drawn %u, not to be had %u, no room %u; %u MB wait; summing took %u ms\n", (u64)n_early_asked, (u64)n_early_made, (u64)n_early_taken,
            (u64)n_early_changed, (u64)n_early_late, (u64)n_early_waited, armTicksToNs(early_waits) / 1000000, (u64)n_early_gone, (u64)n_early_bad, (u64)n_early_full, early_bytes >> 20, armTicksToNs(early_hash) / 1000000);
}
// --- early end
static EGLContext early_contexts[EARLY_THREADS];
static void early_thread(void *which) {
    u8 *flat_ = NULL;
    u64 room_ = 0;
    eglBindAPI(EGL_OPENGL_ES_API);
    if (!eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, early_contexts[(u64)which])) {
        nx2_log("[early] a context couldn't be taken (error %x)\n", (u64)eglGetError());
        return;
    }
    for (;;)
        if (!early_one((u32)(u64)which, &flat_, &room_)) svcSleepThread(1000000);
}
static void early_start(EGLConfig config, const EGLint *attributes) {
    extern unsigned nup_parallel_load(uint64_t title_id);
    static Thread thread[EARLY_THREADS];
    const char *extensions = eglQueryString(display, EGL_EXTENSIONS);
    const u32 wanted = !extensions || !strstr(extensions, "EGL_KHR_surfaceless_context") ? 0 : nup_parallel_load(nx2_built_config.title_id) >= 4 ? 2 : 1;
    u32 made = 0;
    for (; made < wanted; made++) {
        early_contexts[made] = eglCreateContext(display, config, gl_context, attributes);
        if (early_contexts[made] == EGL_NO_CONTEXT || R_FAILED(threadCreate(&thread[made], early_thread, (void *)(u64)made, NULL, 1 << 20, 0x2D, made ? 3 : 4))) break;
        __atomic_store_n(&early_threads, made + 1, __ATOMIC_RELEASE);
        if (R_FAILED(threadStart(&thread[made]))) {
            __atomic_store_n(&early_threads, made, __ATOMIC_RELEASE);
            break;
        }
    }
    nx2_log("[early] textures are given ahead of the drawing: %s (%u threads)\n", made ? "yes" : "NO", (u64)made);
}
static u32 upload_blocks(Texture *t, int id) {
    const Format *f = format_of(t->format);
    static u32 said;
    if (try_noupload || (try_nocompressed && f && !f->given) || (try_noarray && t->gl_target != GL_TEXTURE_2D)) return 0;
    if (f && t->gl_target == GL_TEXTURE_3D && !whole_kind(t->format)) {
        upload_3d(t, f, id);
        return 0;
    }
    if (!f || t->gl_target == GL_TEXTURE_3D) {
        if (said++ < 12) nx2_log("[nvn] texture %d (format %d, target %d) is of a kind whose texels aren't read here yet: it is left empty\n", (s64)id, (s64)t->format, (s64)t->target);
        return 0;
    }
    Level levels[16];
    u32 first = 0;
    const int count = t->levels < 16 ? t->levels : 16;
    const u64 one = texture_layout(f, t->w, t->h, count, t->block, levels, &first);
    const u64 layer_size = layer_pad(one, first, t->target);
    const int layers = try_nolayers ? 1 : (int)layers_in(t->target, t->gl_target, t->depth);
    u32 error = 0;
    for (int layer = 0; layer < layers && !error; layer++)
        for (int l = 0; l < (try_nomips ? 1 : count); l++) {
            const Level *v = &levels[l];
            const u32 row = v->tw * f->bytes, bh = 1u << v->block;
            const u64 base = layer_size * (u64)layer + v->at, span = (u64)v->pitch * ((v->th + 8 * bh - 1) & ~(8 * bh - 1));
            if (base + span > t->room) {
                if (said++ < 12) nx2_log("[nvn] texture %d: level %d of layer %d would lie past the end of the game's pool (%u of %u bytes): left as it is\n", (s64)id, (s64)l, (s64)layer, base + span, t->room);
                return 0;
            }
            if (base >= part_to || base + span <= part_from) continue;
            const u8 *src = t->mem + base;
            if (!pool_holds(src, span)) {
                if (said++ < 12) nx2_log("[nvn] texture %d: level %d of layer %d (%u bytes at %p) isn't in memory the game gave: left as it is\n", (s64)id, (s64)l, (s64)layer, span, (u64)src), pools_near((u64)src);
                return 0;
            }
            const bool split = !nx2_vulkan && astc_format(f) && (u64)row * v->th > ASTC_UPLOAD_BYTES;
            u32 rows_per_upload = split ? ASTC_UPLOAD_BYTES / row : v->th;
            if (!rows_per_upload) rows_per_upload = 1;
            const u64 need = (u64)row * rows_per_upload;
            if (need > flat_room) {
                free(flat);
                flat_room = need + (need >> 2), flat = malloc(flat_room);
                if (!flat) {
                    flat_room = 0;
                    return GL_OUT_OF_MEMORY;
                }
            }
            if (try_sync >= 0 && n_draws >= (u32)try_sync) nx2_log("[nvn] texture %d: level %d of layer %d given (%u bytes)\n", (s64)id, (s64)l, (s64)layer, span);
            const int lw = (t->w >> l) ? (t->w >> l) : 1, lh = (t->h >> l) ? (t->h >> l) : 1;
            // (rows of blocks, each a stretch of its own: those the flush was of)
            const u64 tall = (u64)v->pitch * 8 * bh;
            const u32 row_from = part_from > base ? (u32)((part_from - base) / tall) * 8 * bh : 0;
            const u64 row_end = part_to >= base + span ? v->th : (part_to - base + tall - 1) / tall * 8 * bh;
            const u32 row_to = row_end < v->th ? (u32)row_end : v->th;
            for (u32 first_row = row_from; first_row < row_to; first_row += rows_per_upload) {
                const u32 rows = rows_per_upload < row_to - first_row ? rows_per_upload : row_to - first_row;
                const u64 up0_ = armGetSystemTick();
                for (u32 y = 0; y < rows; y++)
                    for (u32 xb = 0; xb < row; xb += 16)
                        memcpy(flat + (u64)y * row + xb, src + block_address(xb, first_row + y, v->pitch / 64, bh), row - xb < 16 ? row - xb : 16);
                const int y = (int)(first_row * f->bh);
                const int height = first_row + rows == v->th ? lh - y : (int)(rows * f->bh);
                const u64 up1_ = armGetSystemTick();
                level_give(t, f, l, layer, 0, y, lw, height, flat, row * rows);
                const u64 up2_ = armGetSystemTick(), us_ = armTicksToNs(up2_ - up1_) / 1000;
                up_flat += up1_ - up0_, up_gl += up2_ - up1_, up_calls++;
                if (us_ > up_worst) up_worst = (u32)us_;
                if (split) {
                    error = glGetError();
                    if (error) break;
                    // Let the driver release each transfer before staging the next one.
                    glFinish();
                }
            }
            if (error) break;
            if (split) SAY(8, "[nvn] large ASTC texture %d (%dx%d) uploaded in chunks of at most %u bytes\n", (s64)id, (s64)lw, (s64)lh, need);
            n_uploads++, n_upload_bytes += span;
        }
    if (!error) error = glGetError();
    if (error && said++ < 12) nx2_log("[nvn] texture %d (%dx%d, format %d, %d levels, target %d): OpenGL refused its texels (error %x)\n", (s64)id, (s64)t->w, (s64)t->h, (s64)t->format, (s64)t->levels, (s64)t->target, (u64)error);
    return error;
}

// A trail, for a game that ends without a word: from the first texture of a format past 120 on, each command run and each texture
// made ready is said, and the line is on the card before anything else is done (a Switch 2 tells the port of no fault). A game ends right after its first such textures; 2026-11-23. A few thousand lines, then no more.
static int trail;
// (the trail begun from elsewhere, for so many lines: the video player asks for it when a video starts, with "atvideo" in <folder>/try)
void nx2_trail(int lines) {
    if (try_atvideo) trail = lines, nx2_log_wait(1);
}
static void texture_ready_inner(Texture *t, int id);
// --- framebuffers begin
// (A framebuffer goes with a texture it draws into, as that is deleted: OpenGL gives its number to another texture, and a
// framebuffer kept past it drew into the one that was gone.)
static u32 n_fbo_adopted;
static void fbo_drop_gl(u32 gl) {
    if (!gl) return;
    for (u32 k = 0; k < fbo_count; k++) {
        if (!fbos[k].fbo) continue;
        int has = fbos[k].depth_gl == gl;
        for (u32 i = 0; i < fbos[k].n && i < 8; i++) has |= fbos[k].color_gl[i] == gl;
        if (has) glDeleteFramebuffers(1, &fbos[k].fbo), fbos[k].fbo = 0;
    }
}
// (one that can't be taken by another record of the same texture: seen with the other gamma, through a view of the record's own, or
// drawn to in a compressed texture's stead)
static int fbo_own(u32 k) {
    for (u32 i = 0; i < fbos[k].n && i < 8; i++)
        if (fbos[k].color_where[i] >> 31) return 1;
    return fbos[k].depth_where >> 31 || fbos[k].pack_mask;
}
// The framebuffer of these very textures, whichever records of the game's they were asked by. A game makes the records of its
// targets anew for each picture, over the same memory: a framebuffer was made for each, twelve a picture without end, and as many
// deleted (Animal Crossing: eighty thousand in four minutes, 2026-11-29).
static int fbo_alike(u32 n, const u32 *color, const u32 *gl, const u32 *where, u32 depth, u32 dgl, u32 depth_where) {
    for (u32 k = 0; k < fbo_count; k++) {
        if (!fbos[k].fbo || fbos[k].n != n || fbos[k].depth_gl != dgl || fbos[k].depth_where != depth_where || memcmp(fbos[k].color_gl, gl, n * 4) || memcmp(fbos[k].color_where, where, n * 4)) continue;
        int same = !fbo_own(k) && (fbos[k].depth == NO_TEXTURE) == (depth == NO_TEXTURE);
        for (u32 i = 0; i < n && same; i++) same = (fbos[k].color[i] == NO_TEXTURE) == (color[i] == NO_TEXTURE) && (color[i] == NO_TEXTURE || gl[i]);
        if (!same || (depth != NO_TEXTURE && !dgl)) continue;
        memcpy(fbos[k].color, color, n * 4), fbos[k].depth = depth;
        n_fbo_adopted++;
        return (int)k;
    }
    return -1;
}
// --- framebuffers end
// a record's OpenGL texture is let go: deleted, unless other records have it too
static void texture_let_go(Texture *t) {
    if (t->gamma_gl) glDeleteTextures(1, &t->gamma_gl), t->gamma_gl = 0;
    if (t->copy_gl) glDeleteTextures(1, &t->copy_gl), t->copy_gl = 0;
    if (t->view_gl) glDeleteTextures(1, &t->view_gl), t->view_gl = 0;
    if (t->share && shared[t->share - 1].gl == t->gl) {
        const u32 slot = (u32)t->share - 1;
        if (--shared[slot].refs == 0) {
            astc_resident_bytes -= shared[slot].astc_bytes;
            fbo_drop_gl(t->gl);
            glDeleteTextures(1, &t->gl);
            memset(&shared[slot], 0, sizeof shared[slot]);
            n_textures_gone++;
        }
    } else if (t->gl) {
        fbo_drop_gl(t->gl), glDeleteTextures(1, &t->gl), n_textures_gone++;
    }
    t->gl = 0, t->share = 0;
}

// A sampled ASTC texture backed by a live game memory pool can be re-uploaded.
// Keep textures used by the current draw and attachments whose contents live on the GPU.
static bool astc_trim(u64 limit, bool pressure) {
    const u64 before = astc_resident_bytes;
    while (astc_resident_bytes > limit) {
        Texture *oldest = NULL;
        u32 last = 0;
        for (u32 i = 0; i < texture_top; i++) {
            Texture *t = &textures[i];
            if (!t->gl || !t->share || t->window || t->drawn_to || t->written || t->renew) continue;
            const u32 slot = (u32)t->share - 1;
            if (!shared[slot].astc_bytes || shared[slot].gl != t->gl || shared[slot].refs != 1 ||
                shared[slot].drawn || shared[slot].astc_draw == n_asked ||
                (!pressure && shared[slot].astc_frame == picture)) continue;
            if (t->used && (!t->pool || t->pool->magic != NVN_MAGIC || !t->mem || !pool_holds(t->mem, 1))) continue;
            if (!oldest || shared[slot].astc_draw < last) oldest = t, last = shared[slot].astc_draw;
        }
        if (!oldest) break;
        texture_let_go(oldest);
    }
    if (before == astc_resident_bytes) return false;
    glFinish();
    SAY(16, "[nvn] ASTC residency: released %u MiB of texture data, %u MiB still resident\n",
        (before - astc_resident_bytes) >> 20, astc_resident_bytes >> 20);
    return true;
}

// A render target about to be made: the others in the same memory, of another size and not asked for in the last pictures, are let
// go. A game has a target for every size its picture may have, all in one place in its memory, where a Switch keeps one at a
// time; with an OpenGL texture for each, 1400 of them, there was no memory left (OpenGL's 505, and the console went down
// with it: Luigi's Mansion 3, 2026-11-29). What such a one held is written over on a Switch too. One of the same size is another
// view of the same picture, as like as not, and stays. `force`: no memory was to be had; then any idle for long goes.
static void fbos_of_gone(void);
static u32 mem_refused;  // (since it was last looked at: mem_guard)
// (a target, or a record over the same memory as one, alike: both have the one OpenGL texture, which goes when neither has it)
static int is_target(const Texture *x) {
    if (!x->used || !x->gl || x->window) return 0;
    if (x->flags & 8) return 1;  // (drawn to or not: those a compute shader was to fill, and wasn't run, were never let go; lm8)
    return x->share && shared[x->share - 1].gl == x->gl && shared[x->share - 1].drawn;
}
static int over_each_other(const Texture *a, const Texture *b) {
    return a->mem && b->mem && a->mem < b->mem + b->storage && b->mem < a->mem + a->storage && (a->w != b->w || a->h != b->h);
}
// (one nothing has been put into: it is made again as it was)
static int target_empty(const Texture *x) {
    return (x->flags & 8) && !x->drawn_to && !x->written && !(x->share && shared[x->share - 1].drawn);
}
static void targets_told(const char *when) {
    u32 n = 0, twins = 0, old = 0, stale = 0;
    u64 bytes = 0, stale_bytes = 0;
    for (u32 k = 0; k < texture_top; k++) {
        const Texture *x = &textures[k];
        if (!is_target(x)) continue;
        n++, bytes += x->storage;
        if (x->share && shared[x->share - 1].refs > 1) twins++;
        if (picture + 1 - x->asked >= 120) old++;
        for (u32 m = 0; m < texture_top; m++)
            if (m != k && is_target(&textures[m]) && textures[m].asked > x->asked && over_each_other(x, &textures[m])) {
                stale++, stale_bytes += x->storage;
                break;
            }
    }
    nx2_log("[memory] targets %s: %u records, %u MB of the game's memory, %u with a twin, %u idle for two seconds, %u (%u MB) under a newer one\n", when, (u64)n, bytes >> 20, (u64)twins, (u64)old,
            (u64)stale, stale_bytes >> 20);
}
static void targets_make_room(const Texture *t, int force) {
    if (try_noroom && !force) return;
    u32 let = 0;
    static u32 forced;  // (the picture what lies under a newer one was last looked for: every one against every other)
    const int thorough = force && forced != picture + 1;
    if (thorough) forced = picture + 1;
    for (u32 k = 0; k < texture_top; k++) {
        Texture *x = &textures[k];
        if (x == t || !is_target(x)) continue;
        const u32 idle = picture + 1 - x->asked;
        int go = (idle >= 2 && over_each_other(x, t)) || (force && (x->flags & 8) && (idle >= 120 || (idle >= 2 && target_empty(x))));
        for (u32 m = 0; thorough && !go && idle >= 2 && m < texture_top; m++)
            go = m != k && is_target(&textures[m]) && textures[m].asked > x->asked && over_each_other(x, &textures[m]);
        if (go) texture_let_go(x), let++;
    }
    if (thorough) glFinish();
    if (!let) return;
    fbos_of_gone();  // (before OpenGL gives one of their numbers to another)
    static u32 all;
    all += let;
    SAY(40, "[nvn] %u render targets let go for another in their memory (%dx%d, format %d%s); %u so far\n", (u64)let, (s64)t->w, (s64)t->h, (s64)t->format, force ? "; there was no memory" : "", (u64)all);
}
static void texture_retry(Texture *t, int id, u32 error) {
    if (!t->share) texture_let_go(t);
    if (error == GL_OUT_OF_MEMORY) {
        mem_refused++;
        const u64 limit = astc_resident_bytes > ASTC_RECLAIM_BYTES ? astc_resident_bytes - ASTC_RECLAIM_BYTES : 0;
        if (!astc_trim(limit, true)) glFinish();
    }
    t->dirty = 1;
    t->retry_picture = picture + 60;
    SAY(12, "[nvn] ASTC texture %d (%dx%d) deferred after OpenGL error %x; retry after frame %u\n",
        (s64)id, (s64)t->w, (s64)t->h, (u64)error, (u64)t->retry_picture);
}
// an empty texture of a kind (one texel, black), for a sampler that has none of its kind to read
static u32 empty_texture(u32 kind) {
    static u32 made[5];
    const int which = kind == GL_TEXTURE_2D ? 0 : kind == GL_TEXTURE_2D_ARRAY ? 1 : kind == GL_TEXTURE_CUBE_MAP ? 2 : kind == GL_TEXTURE_3D ? 3 : 4;
    if (!made[which]) {
        glGenTextures(1, &made[which]);
        glBindTexture(kind, made[which]);
        static const u8 black[24];
        if (which == 0) glTexStorage2D(kind, 1, GL_RGBA8, 1, 1), glTexSubImage2D(kind, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, black);
        else if (which == 2) {
            glTexStorage2D(kind, 1, GL_RGBA8, 1, 1);
            for (u32 face = 0; face < 6; face++) glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, black);
        } else {
            glTexStorage3D(kind, 1, GL_RGBA8, 1, 1, which == 4 ? 6 : 1);
            glTexSubImage3D(kind, 0, 0, 0, 0, 1, 1, which == 4 ? 6 : 1, GL_RGBA, GL_UNSIGNED_BYTE, black);
        }
        glTexParameteri(kind, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(kind, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    return made[which];
}
// ... or, for a small texture of a game's own (four texels by four, all alike: the ones its engine binds where a material has none), one
// of the kind that is read, of that color: the console's GPU reads the texture that is there, whatever kind the shader has. (Black
// where a game bound white, what is multiplied by it is gone.)
static u32 plain_texture(const Texture *t, u32 kind) {
    if ((t->format != 37 && t->format != 56) || t->drawn_to || t->window || t->w <= 0 || t->h <= 0 || t->w > 16 || t->h > 16 || !t->mem || !pool_holds(t->mem, 4)) return 0;
    static struct {
        u32 gl, kind, color, format;
    } made[32];
    static u32 count;
    u8 from[4], to[4];
    memcpy(from, t->mem, 4);
    for (int k = 0; k < 4; k++) to[k] = t->swizzle[k] == 0 ? 0 : t->swizzle[k] == 1 ? 255 : from[t->swizzle[k] < 6 ? t->swizzle[k] - 2 : k];
    u32 color;
    memcpy(&color, to, 4);
    for (u32 k = 0; k < count; k++)
        if (made[k].kind == kind && made[k].color == color && made[k].format == (u32)t->format) return made[k].gl;
    if (count == 32) return 0;
    const u32 internal = t->format == 56 ? GL_SRGB8_ALPHA8 : GL_RGBA8;
    u32 gl = 0, four[6] = {color, color, color, color, color, color};
    glGenTextures(1, &gl);
    glBindTexture(kind, gl);
    if (kind == GL_TEXTURE_2D) glTexStorage2D(kind, 1, internal, 1, 1), glTexSubImage2D(kind, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, four);
    else if (kind == GL_TEXTURE_CUBE_MAP) {
        glTexStorage2D(kind, 1, internal, 1, 1);
        for (u32 face = 0; face < 6; face++) glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, four);
    } else {
        const int deep = kind == GL_TEXTURE_CUBE_MAP_ARRAY ? 6 : 1;
        glTexStorage3D(kind, 1, internal, 1, 1, deep);
        glTexSubImage3D(kind, 0, 0, 0, 0, 1, 1, deep, GL_RGBA, GL_UNSIGNED_BYTE, four);
    }
    glTexParameteri(kind, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(kind, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    nx2_log("[nvn] a texture of one color (%x, %dx%d) is read as kind %x, and is kind %x: given one of that color\n", (u64)color, (s64)t->w, (s64)t->h, (u64)kind, (u64)t->gl_target);
    made[count].gl = gl, made[count].kind = kind, made[count].color = color, made[count].format = (u32)t->format, count++;
    return gl;
}
// A texture seen as another kind (a cube as an array of cubes, a plain one as an array of one, a cube's faces as layers...): NVN
// has that of a view of a texture, and a shader reads the kind it was written for. OpenGL's own views do it (an extension, asked
// for by name). One view is kept with each texture, the kind last asked for. (A sampler given a texture of another kind had an
// empty one instead: a game's lighting reads its cubes as arrays of cubes, and came out as noise; 2026-11-24.)
static void (*view)(GLuint, GLenum, GLuint, GLenum, GLuint, GLuint, GLuint, GLuint);
static void view_asked(void) {
    static int asked;
    if (!asked) {
        asked = 1;
        view = nx2_vulkan ? vk_glTextureView : (void (*)(GLuint, GLenum, GLuint, GLenum, GLuint, GLuint, GLuint, GLuint))eglGetProcAddress("glTextureViewOES");
        if (!view) view = (void (*)(GLuint, GLenum, GLuint, GLenum, GLuint, GLuint, GLuint, GLuint))eglGetProcAddress("glTextureViewEXT");
        nx2_log("[nvn] a texture seen as another kind: OpenGL's views %s\n", view ? "are there" : "AREN'T there (such a sampler reads an empty texture)");
    }
}
// A texture drawn into with the other gamma: NVN has a view say the format a target is drawn in, and a game draws its picture into
// plain RGBA8 through an sRGB view, so that what its shaders give (linear light) is kept as sRGB, which is what the screen shows.
// OpenGL's views do it. (The view's format was left out, the linear light went to the screen as it was, and a game's
// races were as dark as a night with no lamps; 2026-11-24.)
static u32 gamma_of(u32 base, u32 kind, u32 internal, u32 levels, u32 layers) {
    view_asked();
    const u32 other = internal == GL_RGBA8 ? GL_SRGB8_ALPHA8 : internal == GL_SRGB8_ALPHA8 ? GL_RGBA8 : 0;
    if (!view || !base || !other) return 0;
    u32 gl = 0;
    while (glGetError()) {}
    glGenTextures(1, &gl);
    view(gl, kind, base, other, 0, levels ? levels : 1, 0, layers);
    const u32 error = glGetError();
    SAY(12, "[nvn] a texture (OpenGL's %u, format %x) is drawn into as format %x%s\n", (u64)base, (u64)internal, (u64)other, error ? ": OpenGL REFUSED" : "");
    if (error) {
        glDeleteTextures(1, &gl);
        return 0;
    }
    return gl;
}
static u32 texture_gamma(Texture *t) {
    if (t->gamma_gl && t->gamma_base == t->gl) return t->gamma_gl;
    if (t->gamma_gl) glDeleteTextures(1, &t->gamma_gl), t->gamma_gl = 0;
    const u32 kind = t->gl_target;
    const u32 layers = kind == GL_TEXTURE_2D ? 1 : kind == GL_TEXTURE_CUBE_MAP ? 6 : t->depth > 0 ? (u32)t->depth : 1;
    if (kind == GL_TEXTURE_3D) return 0;
    t->gamma_gl = gamma_of(t->gl, kind, t->gl_internal, t->gl_levels, layers), t->gamma_base = t->gl;
    return t->gamma_gl;
}
static u32 texture_as(Texture *t, u32 kind) {
    view_asked();
    if (!view || !t->gl) return 0;
    if (t->view_gl && t->view_kind == kind && t->view_base == t->gl) return t->view_gl;
    const u32 from = t->gl_target;
    u32 layers = 0;
    if (kind == GL_TEXTURE_2D_ARRAY && from == GL_TEXTURE_2D) layers = 1;
    else if (kind == GL_TEXTURE_2D && (from == GL_TEXTURE_2D_ARRAY || from == GL_TEXTURE_CUBE_MAP)) layers = 1;
    else if (kind == GL_TEXTURE_CUBE_MAP_ARRAY && from == GL_TEXTURE_CUBE_MAP) layers = 6;
    else if (kind == GL_TEXTURE_CUBE_MAP && from == GL_TEXTURE_CUBE_MAP_ARRAY) layers = 6;
    else if (kind == GL_TEXTURE_2D_ARRAY && from == GL_TEXTURE_CUBE_MAP) layers = 6;
    else if (kind == GL_TEXTURE_CUBE_MAP && from == GL_TEXTURE_2D_ARRAY && t->depth >= 6 && t->w == t->h) layers = 6;
    else if (kind == GL_TEXTURE_2D_ARRAY && from == GL_TEXTURE_CUBE_MAP_ARRAY) layers = t->depth > 0 ? (u32)t->depth : 6;
    else return 0;
    if (t->view_gl) glDeleteTextures(1, &t->view_gl), t->view_gl = 0;
    while (glGetError()) {}
    glGenTextures(1, &t->view_gl);
    view(t->view_gl, kind, t->gl, t->gl_internal, 0, t->gl_levels ? t->gl_levels : 1, 0, layers);
    const u32 error = glGetError();
    SAY(40, "[nvn] a texture of kind %x (%dx%d, format %d) is seen as one of kind %x%s\n", (u64)from, (s64)t->w, (s64)t->h, (s64)t->format, (u64)kind, error ? ": OpenGL REFUSED" : "");
    if (error) {
        glDeleteTextures(1, &t->view_gl), t->view_gl = 0;
        return 0;
    }
    static const GLint read_from[6] = {GL_ZERO, GL_ONE, GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA};
    glBindTexture(kind, t->view_gl);
    glTexParameteri(kind, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(kind, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    for (int k = 0; k < 4; k++) glTexParameteri(kind, GL_TEXTURE_SWIZZLE_R + (u32)k, read_from[t->swizzle[k] < 6 ? t->swizzle[k] : 2 + k]);
    t->view_kind = kind, t->view_base = t->gl;
    return t->view_gl;
}
// What is given to OpenGL whole, by why it was, and which texture took the most of it: said every ten seconds that there was any
// to speak of. For a game whose pictures came late with gigabytes given; Metroid Dread, 2026-11-29.
static void uploads_count(Texture *t, int id, u64 bytes, u64 ticks) {
    static u64 by[8], spent[8], said_at, most;
    static u32 times[8], again[8];
    static int most_id;
    const u32 why = t->why & 7;
    by[why] += bytes, spent[why] += ticks, times[why]++;
    if (t->times) again[why]++;
    if (t->times < 65535) t->times++;
    if (bytes * t->times > most) most = bytes * t->times, most_id = id;
    const u64 now = armGetSystemTick();
    if (!said_at) said_at = now;
    if (armTicksToNs(now - said_at) < 10000000000ull) return;
    said_at = now;
    static const char *const names[8] = {"not known", "made", "a twin's memory", "its memory's sum", "a pool's flush", "texels written", "its own flush", "let go before"};
    for (u32 k = 0; k < 8; k++)
        if (by[k] >> 20) nx2_log("[uploads] %s: %u MB in %u textures (%u of them given before), %u ms\n", names[k], by[k] >> 20, (u64)times[k], (u64)again[k], armTicksToNs(spent[k]) / 1000000);
    const Texture *m = &textures[most_id];
    nx2_log("[uploads]   of it: %u ms put in rows, %u ms handed to OpenGL in %u calls (the longest %u us); and %u ms making them\n", armTicksToNs(up_flat) / 1000000, armTicksToNs(up_gl) / 1000000, (u64)up_calls, (u64)up_worst, armTicksToNs(up_make) / 1000000);
    up_flat = up_gl = up_make = 0, up_calls = up_worst = 0;
    if (most >> 20) nx2_log("[uploads]   the most: texture %d (%dx%d, format %d, flags %x, %d levels), given whole %u times, last for: %s\n", (s64)most_id, (s64)m->w, (s64)m->h, (s64)m->format, (u64)m->flags, (s64)m->levels, (u64)m->times, names[m->why & 7]);
    memset(by, 0, sizeof by), memset(spent, 0, sizeof spent), memset(times, 0, sizeof times), memset(again, 0, sizeof again), most = 0;
}
static void texture_ready(Texture *t, int id) {
    static int begun;
    if (!begun && t->format > 120 && nx2_debug && try_trail) begun = 1, trail = 20000, nx2_log_wait(1);
    const int say = trail > 0 && (!t->gl || t->dirty || t->renew);
    if (say) nx2_log("[trail] texture %d: %dx%d, format %d, target %d, %d levels, depth %d, flags %x\n", (s64)id, (s64)t->w, (s64)t->h, (s64)t->format, (s64)t->target, (s64)t->levels, (s64)t->depth, (u64)t->flags);
    texture_ready_inner(t, id);
    if (t->share) {
        const u32 slot = (u32)t->share - 1;
        if (shared[slot].astc_bytes) shared[slot].astc_frame = picture, shared[slot].astc_draw = n_asked;
    }
    if (say) nx2_log("[trail] texture %d ready (OpenGL's error %x)\n", (s64)id, (u64)glGetError());
}
// Texels a game hands over itself (nvnTextureWriteTexels: a box of a level, as plain rows), from any thread: kept until the
// texture is next made ready, on the thread OpenGL is used from. A game gives the table its picture's colors are
// passed through this way (8x8x8, made anew as the scene changes); the call was answered with nothing, the table was whatever
// the GPU's memory held, and the whole scene came out as colored noise (2026-11-24).
#define WRITES 1024
static struct {
    int texture, level, box[6];  // (the box: x, y, z, then how wide, high and deep)
    int backed;                  // they are in the texture's memory too: should they be let go here, the texture is read from it anew
    u8 *texels;
} writes[WRITES];
static volatile int writes_busy;
static u8 writes_room[32u << 20];  // where the texels wait: begun again once none are waiting
static u32 writes_at;
static void writes_take(void) {
    while (__atomic_exchange_n(&writes_busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(20000);
}
static void writes_give(void) { __atomic_store_n(&writes_busy, 0, __ATOMIC_RELEASE); }
static void texels_written(Texture *t, int id) {
    u32 given = GL_RGBA, type = GL_UNSIGNED_BYTE;
    const int depth_kind = t->format >= F_DEPTH16 && t->format <= F_DEPTH32F_STENCIL8;
    const Format *packed = depth_kind ? NULL : format_of(t->format);
    if (packed && packed->given) packed = NULL;
    const int known = packed || color_format(t->format, &given, &type) != 0;
    writes_take();
    t->written = 0;
    glBindTexture(t->gl_target, t->gl);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    for (int k = 0; k < WRITES; k++) {
        if (!writes[k].texels || writes[k].texture != id) continue;
        const int *b = writes[k].box;
        if (packed) {
            const u32 one_layer = (u32)((b[3] + packed->bw - 1) / packed->bw) * (u32)((b[4] + packed->bh - 1) / packed->bh) * packed->bytes;
            for (int layer = 0; layer < (b[5] > 0 ? b[5] : 1); layer++) level_give(t, packed, writes[k].level, b[2] + layer, b[0], b[1], b[3], b[4], writes[k].texels + (u64)one_layer * (u64)layer, one_layer);
        } else if (known) {
            if (t->gl_target == GL_TEXTURE_2D) glTexSubImage2D(GL_TEXTURE_2D, writes[k].level, b[0], b[1], b[3], b[4], given, type, writes[k].texels);
            else if (t->gl_target == GL_TEXTURE_CUBE_MAP)
                glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + (u32)(b[2] < 6 ? b[2] : 0), writes[k].level, b[0], b[1], b[3], b[4], given, type, writes[k].texels);
            else glTexSubImage3D(t->gl_target, writes[k].level, b[0], b[1], b[2], b[3], b[4], b[5], given, type, writes[k].texels);
        }
        SAY(12, "[nvn] texture %d: texels the game wrote are given (level %d, at %d,%d,%d, %dx%dx%d)%s\n", (s64)id, (s64)writes[k].level, (s64)b[0], (s64)b[1],
            (s64)b[2], (s64)b[3], (s64)b[4], (s64)b[5], known ? "" : ": NOT, its format isn't one given as plain texels");
        writes[k].texels = NULL;
    }
    int waiting = 0;
    for (int k = 0; k < WRITES; k++) waiting |= writes[k].texels != NULL;
    if (!waiting) writes_at = 0;
    writes_give();
}
// --- bands begin
// A large linear texture's memory, gone through in bands of rows: each whole, some megabytes a picture in all, and a band whose sum has
// changed is given again. The sample of 4096 words is of every 2048th byte of one of eight megabytes, and where a row is 2048 bytes
// that is the first eight of each: a game that puts each letter it needs into such a texture as it needs it had half its letters missing
// (Animal Crossing, 2026-11-29). A band nothing is known of is summed and then given, in that order: what is written in between is
// found the next time.
#define BANDS 64
#define BANDED 4096
// (A movie's planes, which a game writes whole for each of its pictures: gone through whole each time they are drawn with. One of Hades II's
// movies is three and a half megabytes, it shows several at once, and with two megabytes a picture for all of them a movie's
// brightness was of one picture and its colors, or half its rows, of another: flicker in attacks and menus. 2026-11-30.)
#define MOVIE_BUDGET (48u << 20)
#define BAND_BUDGET (2u << 20)  // bytes a picture, of all of them
typedef struct {
    const u8 *mem;
    int id, w, h, next;
    s64 row;
    u32 picture;  // (last gone through in, +1)
    u64 sum[BANDS];
    u8 known[BANDS];
} Banded;
static Banded banded[BANDED];
static u64 band_sum(const u8 *from, u64 bytes) {
    u64 a = 0x9E3779B97F4A7C15ull, b = 0xCBF29CE484222325ull, w[2];
    u64 at = 0;
    if (bytes >= 64) {  // (four sums side by side)
        u64 d = a ^ 0xC2B2AE3D27D4EB4Full, e = b ^ 0x165667B19E3779F9ull, v[4];
        for (; at + 32 <= bytes; at += 32) {
            memcpy(v, from + at, 32);
            a = (a ^ v[0]) * 0x100000001B3ull, b = (b ^ v[1]) * 0x9E3779B97F4A7C15ull, d = (d ^ v[2]) * 0x100000001B3ull, e = (e ^ v[3]) * 0x9E3779B97F4A7C15ull;
            a ^= a >> 29, b ^= b >> 31, d ^= d >> 29, e ^= e >> 31;
        }
        a = (a ^ d) * 0x100000001B3ull, b = (b ^ e) * 0x9E3779B97F4A7C15ull, a ^= a >> 29, b ^= b >> 31;
    }
    for (; at + 16 <= bytes; at += 16) {
        memcpy(w, from + at, 16);
        a = (a ^ w[0]) * 0x100000001B3ull, b = (b ^ w[1]) * 0x9E3779B97F4A7C15ull;
        a ^= a >> 29, b ^= b >> 31;
    }
    for (; at < bytes; at++) a = (a ^ from[at]) * 0x100000001B3ull;
    return a ^ (b << 7 | b >> 57);
}
static Banded *banded_for(int id, const u8 *mem, int w, int h, s64 row) {
    Banded *const set = &banded[((u32)id * 8) & (BANDED - 1)];  // (eight places for a number; gone through one by one, all of them, that was a hundredth of the drawing)
    Banded *at = set;
    for (u32 k = 0; k < 8; k++) {
        if (set[k].mem && set[k].id == id) {
            at = &set[k];
            break;
        }
        if (set[k].picture < at->picture) at = &set[k];
    }
    if (at->mem != mem || at->id != id || at->w != w || at->h != h || at->row != row) memset(at, 0, sizeof *at), at->mem = mem, at->id = id, at->w = w, at->h = h, at->row = row;
    return at;
}
// (all of it is given anew: nothing is known of any band)
static void banded_forget(int id) {
    Banded *const set = &banded[((u32)id * 8) & (BANDED - 1)];
    for (u32 k = 0; k < 8; k++)
        if (set[k].mem && set[k].id == id) memset(set[k].known, 0, sizeof set[k].known);
}
// goes on through its bands while there is budget; `give` is told of each stretch of rows to be given
static u32 banded_look(Banded *b, u32 *budget, void (*give)(void *, int, int), void *with) {
    const int rows = (b->h + BANDS - 1) / BANDS, count = (b->h + rows - 1) / rows;
    u32 changed = 0;
    int give_y = 0, give_h = 0;  // (bands side by side are given as one)
    if (b->next >= count) b->next = 0;
    for (int n = 0; n < count; n++) {
        const int k = b->next, y = k * rows, h = y + rows > b->h ? b->h - y : rows;
        const u64 bytes = (u64)b->row * (u64)h;
        if (bytes > *budget) break;
        *budget -= (u32)bytes;
        const u64 sum = band_sum(b->mem + (u64)b->row * (u64)y, bytes);
        if (!b->known[k] || b->sum[k] != sum) {
            changed++, b->known[k] = 1, b->sum[k] = sum;
            if (give_h && give_y + give_h == y) give_h += h;
            else {
                if (give_h) give(with, give_y, give_h);
                give_y = y, give_h = h;
            }
        }
        b->next = k + 1 < count ? k + 1 : 0;
    }
    if (give_h) give(with, give_y, give_h);
    return changed;
}
// --- bands end
typedef struct {
    Texture *t;
    u32 given, type;
} BandGive;
static void band_give(void *with, int y, int h) {
    const BandGive *g = with;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y, g->t->w, h, g->given, g->type, g->t->mem + (u64)g->t->stride * (u64)y);
}
// (a plane of a movie's: one or two bytes a texel, linear, and an image a compute shader could write)
static int movie_plane(const Texture *t) { return (t->flags & TEX_LINEAR) && (t->flags & 0x10) && texel_bytes(t->format) <= 2 && t->w >= 64 && t->h >= 64 && (u64)t->stride * (u64)t->h <= (4u << 20); }
static void texture_bands(Texture *t, int id) {
    static u32 budget, budget_picture, movies, found, large;
    // (A small one that has been still for two seconds is looked at in one picture of sixteen. And one of a megabyte or more, letters that a game
    // draws as it needs them, has a budget of its own: hundreds of Zelda's tiles of ground, 260x260, took all there was, and new letters weren't
    // seen out of doors: its boxes of text lacked half of theirs.)
    if (nx2_vulkan && (u64)t->stride * (u64)t->h < (1u << 20) && !movie_plane(t) && picture >= t->hot && ((picture + (u32)id) & 15)) return;
    const u64 bytes = (u64)t->stride * (u64)t->h;
    BandGive g = {t, GL_RGBA, GL_UNSIGNED_BYTE};
    if (!color_format(t->format, &g.given, &g.type) || !pool_holds(t->mem, bytes)) return;
    if (budget_picture != picture + 1) budget_picture = picture + 1, budget = BAND_BUDGET, movies = MOVIE_BUDGET, large = BAND_BUDGET;
    Banded *b = banded_for(id, t->mem, t->w, t->h, t->stride);
    if (b->picture == picture + 1) return;
    b->picture = picture + 1;
    glBindTexture(GL_TEXTURE_2D, t->gl);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, (GLint)((u64)t->stride / texel_bytes(t->format)));
    const u32 n = banded_look(b, movie_plane(t) ? &movies : nx2_vulkan && bytes >= (1u << 20) ? &large : &budget, band_give, &g);
    if (n) t->hot = picture + 120;
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    if (n && (++found <= 12 || !(found & (found - 1)))) nx2_log("[nvn] texture %d (%dx%d, format %d): %u bands of it are given anew (%u times so far)\n", (s64)id, (s64)t->w, (s64)t->h, (s64)t->format, (u64)n, (u64)found);
}
static void texture_ready_inner(Texture *t, int id) {
    if (t->retry_picture && picture < t->retry_picture) return;
    t->retry_picture = 0;
    // (Where its texels are is worked out now, not when it was made: a pool with no memory of its own has another's given it
    // later, and a texture made in between was taken to be at the offset alone, a place that isn't there. A game
    // ended reading one such; a Switch 2, 2026-11-23.)
    if (t->pool) t->mem = t->pool->magic == NVN_MAGIC && t->pool->mem ? t->pool->mem + t->offset : NULL;
    const int depth = t->format >= F_DEPTH16 && t->format <= F_DEPTH32F_STENCIL8;
    const Format *f = depth ? NULL : format_of(t->format);
    const int linear = t->window || (t->flags & TEX_LINEAR);
    const bool managed_astc = !nx2_vulkan && astc_format(f) && !linear && !(t->flags & 8);
    if (t->renew && t->gl) texture_let_go(t);
    t->renew = 0;
    const int asked_levels = t->levels;
    u64 astc_bytes = 0;
    if (!t->gl && t->mem && !t->window) {  // (another record over the same memory, alike: its OpenGL texture is this one's too)
        for (u32 k = 0; k < SHARED; k++)
            if (shared[k].gl && shared[k].mem == t->mem && shared[k].w == t->w && shared[k].h == t->h && shared[k].depth == t->depth &&
                shared[k].format == t->format && shared[k].target == t->target && shared[k].levels == asked_levels) {
                shared[k].refs++, n_shared++;
                t->gl = shared[k].gl, t->share = (int)k + 1, t->gl_target = target_of(t), t->gl_internal = shared[k].internal, t->gl_levels = shared[k].gl_levels;
                t->levels = shared[k].kept_levels;
                if (NX2_SWITCH1_CODE) t->dirty = 1, t->why = 2, t->hot = picture + 120;  // (what that memory holds now is given: it may be another picture's)
                SAY(40, "[nvn] texture %d (%dx%d, format %d) is over the same memory as another, alike: one OpenGL texture for both (%u records have it)\n", (s64)id,
                    (s64)t->w, (s64)t->h, (s64)t->format, (u64)shared[k].refs);
                break;
            }
    }
    t->asked = picture + 1;
    const bool make_texture = !t->gl;
    if (make_texture && (t->flags & 8) && !t->window) targets_make_room(t, 0);
    if (make_texture) {
        t->gl_target = target_of(t);
        const u32 internal = t->format == F_DEPTH16 ? GL_DEPTH_COMPONENT16 : t->format == F_DEPTH24 ? GL_DEPTH_COMPONENT24 :
                             t->format == F_DEPTH32F ? GL_DEPTH_COMPONENT32F : t->format == F_DEPTH24_STENCIL8 ? GL_DEPTH24_STENCIL8 :
                             t->format == F_DEPTH32F_STENCIL8 ? GL_DEPTH32F_STENCIL8 : GL_RGBA8;
        if (!depth && !f) SAY(8, "[nvn] texture %d has format %d, which isn't known here: taken for RGBA8\n", (s64)id, (s64)t->format);
        // (A depth texture the game draws into has its levels too: a game draws its scene's depth into each smaller level in
        // turn, and with one level OpenGL had nothing to attach for the others; every such draw failed, log, 2026-11-26.)
        int levels = linear || (depth && !(t->flags & 8)) ? 1 : t->levels, most = 1;
        while ((t->w >> most) || (t->h >> most)) most++;
        if (levels > most) levels = most;
        if (levels < 1) levels = 1;
        if (managed_astc && t->gl_target == GL_TEXTURE_2D && t->pool && t->mem && !t->drawn_to) {
            for (int l = 0; l < levels; l++) {
                const int w = t->w >> l, h = t->h >> l;
                const u64 width = w > 0 ? (u64)w : 1, height = h > 0 ? (u64)h : 1;
                astc_bytes += ((width + f->bw - 1) / f->bw) * ((height + f->bh - 1) / f->bh) * f->bytes;
            }
            const u64 limit = astc_bytes < ASTC_RESIDENT_BUDGET ? ASTC_RESIDENT_BUDGET - astc_bytes : 0;
            astc_trim(limit, false);
            if (astc_resident_bytes + astc_bytes > ASTC_RESIDENT_LIMIT)
                astc_trim(astc_bytes < ASTC_RESIDENT_LIMIT ? ASTC_RESIDENT_LIMIT - astc_bytes : 0, true);
        }
        const u64 make0_ = armGetSystemTick();
        const u32 early_ = depth || linear ? 0 : early_take(t, levels);
        if (early_) t->gl = early_;
        else glGenTextures(1, &t->gl);
        if (t->gl) n_textures++;
        glBindTexture(t->gl_target, t->gl);
        t->levels = linear || depth ? t->levels : levels;
        t->gl_internal = f ? f->internal : internal, t->gl_levels = (u32)levels;
        if (managed_astc) {
            const u32 error = glGetError();
            if (!t->gl) {
                texture_retry(t, id, error ? error : GL_OUT_OF_MEMORY);
                return;
            }
            if (error) SAY(8, "[nvn] OpenGL error %x before ASTC storage\n", (u64)error);
        }
        if (early_) {
        } else if (t->gl_target == GL_TEXTURE_2D || t->gl_target == GL_TEXTURE_CUBE_MAP) glTexStorage2D(t->gl_target, levels, f ? f->internal : internal, t->w, t->h);
        else {
            if (f && unpacked_3d(t, f)) t->gl_internal = GL_RGBA8;
            glTexStorage3D(t->gl_target, levels, f && unpacked_3d(t, f) ? GL_RGBA8 : f ? f->internal : internal, t->w, t->h, t->depth);
        }
        up_make += armGetSystemTick() - make0_;
        if (managed_astc) {
            const u32 error = glGetError();
            if (error) {
                texture_retry(t, id, error);
                return;
            }
        }
        glTexParameteri(t->gl_target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(t->gl_target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        if (f && !f->given && (t->flags & 8)) {
            // (a compressed texture the game means to fill itself, by drawing: black until it does, not what the GPU's memory held)
            static const u8 none[1 << 16];
            for (int l = 0; l < levels; l++) {
                const int lw = (t->w >> l) ? (t->w >> l) : 1, lh = (t->h >> l) ? (t->h >> l) : 1;
                const u32 bytes = (u32)((lw + (int)f->bw - 1) / (int)f->bw) * (u32)((lh + (int)f->bh - 1) / (int)f->bh) * f->bytes;
                const int layers = t->gl_target == GL_TEXTURE_2D ? 1 : t->gl_target == GL_TEXTURE_CUBE_MAP ? 6 : t->depth;
                for (int layer = 0; bytes <= sizeof none && layer < layers; layer++) level_give(t, f, l, layer, 0, 0, lw, lh, none, bytes);
            }
            SAY(20, "[nvn] texture %d (%dx%d, format %d, compressed) is one the game fills by drawing: black until then\n", (s64)id, (s64)t->w, (s64)t->h, (s64)t->format);
        }
        glTexParameteri(t->gl_target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);  // (read with no sampler, it isn't repeated past its edges)
        glTexParameteri(t->gl_target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(t->gl_target, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        t->swizzle_new = t->swizzle[0] != 2 || t->swizzle[1] != 3 || t->swizzle[2] != 4 || t->swizzle[3] != 5;
        t->dirty = !early_, t->why = t->times ? 7 : 1, t->hot = picture + 120;
        if (early_ && t->times < 65535) t->times++;
        t->share = 0;
        const u32 error = glGetError();
        if (error == GL_OUT_OF_MEMORY && (t->flags & 8)) targets_make_room(t, 1);  // (room for it when it is next asked for)
        SAY(600, "[nvn] texture %d: %dx%d, format %d, flags %x, stride %d, target %d, %d levels, depth %d%s\n", (s64)id, (s64)t->w, (s64)t->h, (s64)t->format,
            (u64)t->flags, (s64)t->stride, (s64)t->target, (s64)levels, (s64)t->depth, error ? ": OpenGL REFUSED it" : "");
        if (error == GL_OUT_OF_MEMORY) mem_refused++;
        if (error == GL_OUT_OF_MEMORY) {  // (asked for again in a second, not at every draw)
            glDeleteTextures(1, &t->gl), t->gl = 0, t->retry_picture = picture + ((t->flags & 8) ? 4 : 60);
            return;
        }
    }
    if (t->swizzle_new && nx2_vulkan) t->swizzle_new = 0;  // (over Vulkan a view has them: vk_view)
    if (t->swizzle_new) {
        static const GLint from[6] = {GL_ZERO, GL_ONE, GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA};
        t->swizzle_new = 0;
        glBindTexture(t->gl_target, t->gl);
        for (int k = 0; k < 4; k++) glTexParameteri(t->gl_target, GL_TEXTURE_SWIZZLE_R + (u32)k, from[t->swizzle[k] < 6 ? t->swizzle[k] : 2 + k]);
        SAY(6, "[nvn] texture %d: its channels are read from %u %u %u %u (0 zero, 1 one, 2 to 5 red to alpha)\n", (s64)id, (u64)t->swizzle[0], (u64)t->swizzle[1], (u64)t->swizzle[2], (u64)t->swizzle[3]);
    }
    // (a Switch game's: has its memory changed since it was given? A sample of 4096 words spread over it, once a picture.)
    if (NX2_SWITCH1_CODE && t->gl && t->mem && !depth && f && !t->drawn_to && !t->window && !(t->flags & 8) && t->sum_picture != picture + 1 &&
        !(t->gl_target == GL_TEXTURE_2D && t->stride > 0 && f->given && movie_plane(t) && !t->dirty) &&  // (gone through whole, below)
        // (One that has been still for two seconds is looked at in one picture of eight, each in its turn: looked at in every one, a
        // game with a hundred textures in a picture spent four of its sixteen milliseconds so; Metroid Dread, 2026-11-29.)
        (nx2_vulkan ? t->sum_picture == 0 || !((picture + (u32)id) & (picture < t->hot ? 3 : 31)) : picture < t->hot || !((picture + (u32)id) & 7)) &&
        !(t->share && shared[t->share - 1].drawn)) {
        u64 bytes = 0;
        if (t->flags & TEX_LINEAR) bytes = (u64)(t->stride > 0 ? t->stride : t->w * (s64)texel_bytes(t->format)) * (u64)t->h;
        else {
            u32 first = 0;
            const u64 one = texture_layout(f, t->w, t->h, t->levels < 16 ? t->levels : 16, t->block, NULL, &first);
            bytes = layer_pad(one, first, t->target) * (layers_in(t->target, t->gl_target, t->depth) - 1) + one;  // (no further: what follows it is not its own)
        }
        if (bytes > t->room) bytes = t->room;
        bytes &= ~7ull;
        if (bytes >= 8 && pool_holds(t->mem, bytes)) {
            u64 step = (bytes / 4096) & ~7ull, sum = 0;
            if (step < 8) step = 8;
            for (u64 at = 0; at + 8 <= bytes; at += step) {
                u64 word;
                memcpy(&word, t->mem + at, 8);
                sum = (sum ^ word) * 0x9E3779B97F4A7C15ull + (sum >> 29);
            }
            if (t->sum_picture && sum != t->sum && !t->dirty) {
                static u32 changed;
                t->dirty = 1, t->why = 3, changed++;
                t->hot = picture + 120;
                if (changed <= 40 || !(changed & (changed - 1)))
                    nx2_log("[nvn] texture %d (%dx%d, format %d): the game has written its memory since it was given: given anew (%u such so far)\n", (s64)id, (s64)t->w,
                            (s64)t->h, (s64)t->format, (u64)changed);
            }
            t->sum = sum, t->sum_picture = picture + 1;
        }
    }
    if (NX2_SWITCH1_CODE && t->gl && t->mem && (t->flags & TEX_LINEAR) && t->gl_target == GL_TEXTURE_2D && !t->dirty && !depth && f && f->given && !t->drawn_to && !t->window && !(t->flags & 8) &&
        t->stride > 0 && ((u64)t->stride * (u64)t->h > 32768 || movie_plane(t)) && t->h >= 16 && !(t->share && shared[t->share - 1].drawn))
        texture_bands(t, id);
    if (t->target == 2 && t->dirty)
        SAY(40, "[nvn] texture %d is a 3D one: %dx%dx%d, format %d, flags %x, stride %d, %d levels; OpenGL has it as %x; its memory %p (%s), written %d, drawn to %d\n", (s64)id,
            (s64)t->w, (s64)t->h, (s64)t->depth, (s64)t->format, (u64)t->flags, (s64)t->stride, (s64)t->levels, (u64)t->gl_target, (u64)t->mem,
            t->mem && pool_holds(t->mem, 64) ? "in a pool" : "in NO pool", (s64)t->written, (s64)t->drawn_to);
    if (t->dirty && t->mem && !depth && !t->drawn_to && !(t->share && shared[t->share - 1].drawn) && !t->window && !(t->flags & 8)) {  // (a render target's texels are OpenGL's own)
        part_take();
        t->dirty = 0;
        part_from = t->why == 4 ? t->part_from : 0, part_to = t->why == 4 ? t->part_to : ~0ull;
        part_give();
        glBindTexture(t->gl_target, t->gl);
        if (t->flags & TEX_LINEAR) {
            banded_forget(id);
            u32 given = GL_RGBA, type = GL_UNSIGNED_BYTE;
            if (f && whole_kind(t->format)) {  // (row by row)
                const u64 row = t->stride > 0 ? (u64)t->stride : (u64)t->w * f->bytes;
                for (int y = 0; t->gl_target == GL_TEXTURE_2D && y < t->h && pool_holds(t->mem + row * (u64)y, (u64)t->w * f->bytes); y++)
                    level_give(t, f, 0, 0, 0, y, t->w, 1, t->mem + row * (u64)y, (u32)t->w * f->bytes);
                given = 0;
            } else if (!color_format(t->format, &given, &type)) given = GL_RGBA, type = GL_UNSIGNED_BYTE;
            if (!given) goto linear_given_;
            glPixelStorei(GL_UNPACK_ROW_LENGTH, t->stride > 0 ? (GLint)((u64)t->stride / texel_bytes(t->format)) : 0);
            if (t->gl_target == GL_TEXTURE_2D_ARRAY) {
                const u64 row = t->stride > 0 ? (u64)t->stride : (u64)t->w * texel_bytes(t->format);
                for (int layer = 0; layer < t->depth; layer++)
                    if (pool_holds(t->mem + row * (u64)t->h * (u64)layer, row * (u64)t->h))
                        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer, t->w, t->h, 1, given, type, t->mem + row * (u64)t->h * (u64)layer);
            } else {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, t->w, t->h, given, type, t->mem);
            }
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        linear_given_:;
        } else {
            const u64 given_before = n_upload_bytes;
            const u64 given_at = armGetSystemTick();
            const u32 error = upload_blocks(t, id);
            uploads_count(t, id, n_upload_bytes - given_before, armGetSystemTick() - given_at);
            if (error == GL_OUT_OF_MEMORY && !managed_astc) mem_refused++;
            if (t->format == 1 && t->w >= 128 && pool_holds(t->mem, 64)) {  // (a font's, as like as not: how it was read; for text that came out garbled, Silksong, 2026-11-29)
                const u64 *m = (const u64 *)t->mem;
                SAY(24, "[nvn] texture %d (%dx%d, one byte a texel) is read from %p, %u bytes told, block %d, %d levels, pool flags %x: it begins %x %x %x %x\n", (s64)id, (s64)t->w, (s64)t->h, (u64)t->mem, t->storage, (s64)t->block,
                    (s64)t->levels, (u64)(t->pool ? t->pool->flags : 0), m[0], m[1], m[2], m[3]);
            }
            if (managed_astc && error) {
                texture_retry(t, id, error);
                return;
            }
        }
    }
    if (make_texture && t->gl && t->mem && !t->window)
        for (u32 k = 0; k < SHARED; k++)
            if (!shared[k].gl) {
                shared[k].mem = t->mem, shared[k].w = t->w, shared[k].h = t->h, shared[k].depth = t->depth, shared[k].format = t->format, shared[k].target = t->target;
                shared[k].levels = asked_levels, shared[k].kept_levels = t->levels, shared[k].gl = t->gl, shared[k].refs = 1, shared[k].internal = t->gl_internal;
                shared[k].gl_levels = t->gl_levels, shared[k].drawn = 0;
                shared[k].astc_bytes = astc_bytes;
                astc_resident_bytes += astc_bytes;
                t->share = (int)k + 1;
                break;
            }
    if (t->written) texels_written(t, id);
}

static const SamplerBuilder *sampler_said(const Named *n) {
    static const SamplerBuilder none = {.min = 1, .mag = 1, .lod_max = 1000.0f};
    return n && n->magic == NVN_MAGIC && n->id < SAMPLERS ? &samplers[n->id].b : &none;
}
static void sampler_get_filter(const Named *n, u32 *min, u32 *mag) {
    const SamplerBuilder *b = sampler_said(n);
    if (min) *min = b->min;
    if (mag) *mag = b->mag;
}
static void sampler_get_wrap(const Named *n, u32 *ws, u32 *wt, u32 *wr) {
    const SamplerBuilder *b = sampler_said(n);
    if (ws) *ws = b->ws;
    if (wt) *wt = b->wt;
    if (wr) *wr = b->wr;
}
static void sampler_get_lod(const Named *n, float *min, float *max) {
    const SamplerBuilder *b = sampler_said(n);
    if (min) *min = b->lod_min;
    if (max) *max = b->lod_max;
}
static void sampler_get_compare(const Named *n, u32 *mode, u32 *func) {
    const SamplerBuilder *b = sampler_said(n);
    if (mode) *mode = b->compare;
    if (func) *func = b->compare_func;
}
static void sampler_get_border(const Named *n, float *four) {
    if (four) memcpy(four, sampler_said(n)->border, 16);
}
static float sampler_get_bias(const Named *n) { return sampler_said(n)->lod_bias; }
static float sampler_get_anisotropy(const Named *n) { const float a = sampler_said(n)->anisotropy; return a >= 1.0f ? a : 1.0f; }
static u32 sampler_get_reduction(const Named *n) { return n && n->magic == NVN_MAGIC && n->id < SAMPLERS ? samplers[n->id].b.reduction : 0; }
// (the times kept by name, a texture's fetch handle has no sampler: the third argument is none of this function's)
static u64 device_get_fetch_handle(void *device, u32 texture);
static void sampler_ready(Sampler *s) {
    if (s->gl) return;
    static const u32 filter[6] = {GL_NEAREST, GL_LINEAR, GL_NEAREST_MIPMAP_NEAREST, GL_LINEAR_MIPMAP_NEAREST, GL_NEAREST_MIPMAP_LINEAR, GL_LINEAR_MIPMAP_LINEAR};
    static const u32 wrap[8] = {GL_CLAMP_TO_EDGE, GL_REPEAT, GL_MIRRORED_REPEAT, GL_MIRRORED_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP_TO_BORDER,
                                GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE};
    const SamplerBuilder *b = &s->b;
    glGenSamplers(1, &s->gl);
    // (the game's textures have one level: a filter that asks for more would show nothing)
    // (The smaller levels are used as the game says: a texture read with none of them, far away or at a slant, glitters. They
    // were left out when the first game drawn here had textures of one level; nomipfilter has it that way again.)
    glSamplerParameteri(s->gl, GL_TEXTURE_MIN_FILTER, (GLint)filter[b->min < 6 ? (try_nomipfilter ? (b->min & 1) : b->min) : 0]);
    glSamplerParameterf(s->gl, GL_TEXTURE_MIN_LOD, b->lod_min);
    glSamplerParameterf(s->gl, GL_TEXTURE_MAX_LOD, b->lod_max);
    glSamplerParameteri(s->gl, GL_TEXTURE_MAG_FILTER, (GLint)filter[b->mag < 2 ? b->mag : 0]);
    glSamplerParameteri(s->gl, GL_TEXTURE_WRAP_S, (GLint)wrap[b->ws & 7]);
    glSamplerParameteri(s->gl, GL_TEXTURE_WRAP_T, (GLint)wrap[b->wt & 7]);
    glSamplerParameteri(s->gl, GL_TEXTURE_WRAP_R, (GLint)wrap[b->wr & 7]);
    if (nx2_vulkan) glvk_sampler_more(s->gl, b->lod_bias, b->anisotropy, b->reduction);
    glSamplerParameterfv(s->gl, GL_TEXTURE_BORDER_COLOR, b->border);
    if (b->anisotropy > 1.0f && b->compare != 1) {  // (GL_EXT_texture_filter_anisotropic: what is seen at a slant stays sharp)
        static float most;
        if (!most) {
            const char *ext = (const char *)glGetString(GL_EXTENSIONS);
            most = 1.0f;
            if (ext && strstr(ext, "GL_EXT_texture_filter_anisotropic")) glGetFloatv(0x84FF, &most);
            nx2_log("[nvn] anisotropic filtering: the host does %u, this sampler asks for %u\n", (u64)most, (u64)b->anisotropy);
        }
        if (most > 1.0f) glSamplerParameterf(s->gl, 0x84FE, b->anisotropy < most ? b->anisotropy : most);
    }
    // (a shadow: the shader is given whether the depth kept passes the comparison, not the depth)
    if (b->compare == 1) {
        glSamplerParameteri(s->gl, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glSamplerParameteri(s->gl, GL_TEXTURE_COMPARE_FUNC, (GLint)(b->compare_func >= 1 && b->compare_func <= 8 ? GL_NEVER + b->compare_func - 1 : GL_LEQUAL));
    }
}

// A texture as a framebuffer's target. One that isn't a plain 2D texture (an array's layer, a cube's face, a 3D texture's slice)
// is attached by its first layer: which one the game means, its view says, and that isn't followed yet. (Attached as 2D, as all
// were, OpenGL refused 57 of a game's and nothing was drawn to them; the host's own messages, 2026-11-23.)
static void attach(u32 point, Texture *t, u32 where) {
    GLint level = (GLint)(where & 0xFFFF);
    const GLint layer = (GLint)(where >> 16 & 0x7FFF);
    u32 gl = t->gl;
    if (where >> 31 && !try_nogamma) {
        const u32 other = texture_gamma(t);
        if (other) gl = other;
    }
    if (level >= t->levels) level = t->levels > 0 ? t->levels - 1 : 0;
    if (t->gl_target == GL_TEXTURE_2D) glFramebufferTexture2D(GL_FRAMEBUFFER, point, GL_TEXTURE_2D, gl, level);
    else if (t->gl_target == GL_TEXTURE_CUBE_MAP) glFramebufferTexture2D(GL_FRAMEBUFFER, point, GL_TEXTURE_CUBE_MAP_POSITIVE_X + (u32)(layer < 6 ? layer : 0), gl, level);
    else glFramebufferTextureLayer(GL_FRAMEBUFFER, point, gl, level, layer);
}
// Once a picture: the OpenGL textures of the records the game has ended are let go, and the framebuffers whose textures are gone
// or have changed. (They were let go only when a record was given to another texture, and the records are given in turn, all
// 32768 of them: a game makes some 28 textures a picture for what it draws on the way, and ends them, and within
// 200 pictures the GPU's 4 GB were full; the host's own messages, 2026-11-24.)
// The game's vertices and indices, in buffers of OpenGL's kept from one draw to the next: one for each place in the game's memory
// they are read from, given anew only when what is there has changed (a sum over it says so: all of a small one, a sample of a
// large one). They were given whole at every draw: a scene of models is tens of megabytes a picture so, and the host's driver
// has 64 MB for what one picture hands over; a game's first scene of models lost it the device ("arena status 2",
// the host's own messages, 2026-11-24). Those not used for ten seconds are let go (sweep).
// --- kept begin
// The game's vertices and indices on their way to OpenGL. What stays as it is from picture to picture is kept in a buffer of its own
// (and given anew when a sum over it says it changed). What a game writes anew for each picture, at places it takes in turn, goes
// into a ring that is mapped for good: each such place was a buffer of OpenGL's made, filled and let go, and a quarter of the
// time of drawing Hades 2 was the host's driver making them (measured with the profiler, 2026-11-30). A place is first given by way
// of the ring; seen again in a later picture with the same in it, it gets its buffer. (<folder>/try: "nostream" for no ring.)
#define KEPT_BUFFERS 8192
#define BUFFER_FILL_MOST (4u << 20)
#define RING_ROOM (40u << 20)
#define RING_MOST (256u << 10)  // a longer piece isn't given by way of the ring
enum { RING_BUFFERS = 5, KEPT_LOOKS = 24, KEPT_WILD = 3 };
static struct {
    const u8 *from;
    u64 sum;
    u32 gl, room, size, used;
    u32 looked;  // the list (submit_serial) it was last given or summed at: within one list the game's memory is as it is
    u32 ring_turn, ring_at, ring_size, ring_room, ring_gl, calm;
    u32 wild, summed, seen;  // how often it was found changed; how much its sum is over, and the picture that was made in
    u8 gl_mapped;
} buffers_kept[KEPT_BUFFERS];
static u64 n_given_bytes, n_ring_bytes;
static u32 n_ring_given, n_kept_made;
static u32 ring[RING_BUFFERS], ring_now, ring_at, ring_turn = 1, buffers_gone = 1;
static u8 *ring_map[RING_BUFFERS];
static GLsync ring_fence[RING_BUFFERS];
static int ring_state;  // (1: it is there; -1: not to be had)
static u64 sum_of(const u8 *from, u64 size) {
    u64 h = 0xCBF29CE484222325ull ^ size, w;
    if (size <= RING_MOST) {
        // (four sums side by side: the multiplying is waited for a quarter as often)
        u64 a = h, b = h ^ 0x9E3779B97F4A7C15ull, e = h ^ 0xC2B2AE3D27D4EB4Full, g = h ^ 0x165667B19E3779F9ull, v[4];
        u64 i = 0;
        for (; i + 32 <= size; i += 32) {
            memcpy(v, from + i, 32);
            a = (a ^ v[0]) * 0x100000001B3ull, b = (b ^ v[1]) * 0x100000001B3ull, e = (e ^ v[2]) * 0x100000001B3ull, g = (g ^ v[3]) * 0x100000001B3ull;
            a ^= a >> 47, b ^= b >> 47, e ^= e >> 47, g ^= g >> 47;
        }
        h = (((a * 0x100000001B3ull ^ b) * 0x100000001B3ull ^ e) * 0x100000001B3ull ^ g) * 0x100000001B3ull;
        for (; i + 8 <= size; i += 8) memcpy(&w, from + i, 8), h = (h ^ w) * 0x100000001B3ull;
        for (; i < size; i++) h = (h ^ from[i]) * 0x100000001B3ull;
        return h;
    }
    const u64 step = (size / 1024) & ~7ull;
    for (u64 i = 0; i + 8 <= size; i += step) memcpy(&w, from + i, 8), h = (h ^ w) * 0x100000001B3ull;
    for (u64 i = 0; i < 256; i += 8) memcpy(&w, from + i, 8), h = (h ^ w) * 0x100000001B3ull;
    for (u64 i = size - 256; i + 8 <= size; i += 8) memcpy(&w, from + i, 8), h = (h ^ w) * 0x100000001B3ull;
    return h;
}
// the largest index that names a vertex
static u32 index_top(const u8 *at, u32 size, u32 n, int restart, u32 restart_index) {
    u32 top = 0, k = 0;
    if (size == 2) {
        uint16x8_t most = vdupq_n_u16(0);
        const uint16x8_t stop = vdupq_n_u16((u16)restart_index);
        const int skip = restart && restart_index <= 0xFFFF;
        for (; k + 8 <= n; k += 8) {
            uint16x8_t v = vreinterpretq_u16_u8(vld1q_u8(at + (u64)k * 2));
            if (skip) v = vbicq_u16(v, vceqq_u16(v, stop));
            most = vmaxq_u16(most, v);
        }
        top = vmaxvq_u16(most);
    } else if (size == 4) {
        uint32x4_t most = vdupq_n_u32(0);
        const uint32x4_t stop = vdupq_n_u32(restart_index), limit = vdupq_n_u32(0xFFFFFF);
        for (; k + 4 <= n; k += 4) {
            uint32x4_t v = vreinterpretq_u32_u8(vld1q_u8(at + (u64)k * 4));
            v = vandq_u32(v, vcltq_u32(v, limit));
            if (restart) v = vbicq_u32(v, vceqq_u32(v, stop));
            most = vmaxq_u32(most, v);
        }
        top = vmaxvq_u32(most);
    }
    for (; k < n; k++) {
        u32 v = 0;
        memcpy(&v, at + (u64)k * size, size);
        if (v > top && v < 0xFFFFFF && !(restart && v == restart_index)) top = v;
    }
    return top;
}
// Before a draw: the ring has room for all that one draw can give (so that no draw's pieces lie in two of its buffers, the
// earlier of which would be taken for free before the draw is made).
// (Turned between two pictures, when a quarter of it is used, and within one only where that isn't enough: in most of the pictures of Hades 2
// whose ground was black in places the ring had been turned, or was in the next; 2026-11-30.)
static void ring_turns(void);
static void ring_between(void) {
    if (ring_state > 0 && ring_at > RING_ROOM / 4) ring_turns();
}
static void ring_ready(void) {
    if (ring_state < 0 || try_nostream || try_nocache || nx2_vulkan) return;
    if (ring_state && ring_at + 18 * (RING_MOST + 512) <= RING_ROOM) return;
    if (!ring_state) {
        const char *ext = (const char *)glGetString(GL_EXTENSIONS);
        void (*storage)(GLenum, GLsizeiptr, const void *, GLbitfield) = (void (*)(GLenum, GLsizeiptr, const void *, GLbitfield))eglGetProcAddress("glBufferStorageEXT");
        if (!buffer_storage) buffer_storage = storage;
        ring_state = ext && strstr(ext, "GL_EXT_buffer_storage") != NULL && storage ? 1 : -1;
        while (glGetError()) {
        }
        if (ring_state > 0) glGenBuffers(RING_BUFFERS, ring);
        for (u32 k = 0; k < RING_BUFFERS && ring_state > 0; k++) {
            glBindBuffer(GL_ARRAY_BUFFER, ring[k]);
            storage(GL_ARRAY_BUFFER, RING_ROOM, NULL, GL_MAP_WRITE_BIT | 0x0040 | 0x0080);  // (persistent, coherent)
            ring_map[k] = glMapBufferRange(GL_ARRAY_BUFFER, 0, RING_ROOM, GL_MAP_WRITE_BIT | 0x0040 | 0x0080);
            if (glGetError() || !ring_map[k]) ring_state = -1, glDeleteBuffers(RING_BUFFERS, ring), buffers_gone++;
        }
        nx2_log("[nvn] vertices written anew for each picture go %s\n", ring_state > 0 ? "through a ring that is kept mapped" : "into buffers of their own (no ring to be had)");
        return;
    }
    ring_turns(); 
}
static void ring_turns(void) {
    ring_fence[ring_now] = fence_made();
    if (!ring_fence[ring_now]) glFinish();
    ring_now = (ring_now + 1) % RING_BUFFERS, ring_at = 0, ring_turn++;
    if (ring_fence[ring_now]) {
        const u64 fence0_ = armGetSystemTick();
        const GLenum status = glClientWaitSync(ring_fence[ring_now], GL_SYNC_FLUSH_COMMANDS_BIT, 100000000);
        job_fence += armGetSystemTick() - fence0_;
        if (status != GL_ALREADY_SIGNALED && status != GL_CONDITION_SATISFIED) glFinish();
        glDeleteSync(ring_fence[ring_now]);
        ring_fence[ring_now] = NULL;
    }
}
// Buffers done with, deleted once the picture has been shown: another attribute of the very draw that is being made ready may read one (the
// same place, a moment before, with less of it), and one deleted then reads as nothing.
// --- ring piece begin
// A piece of the ring for a compute step: size bytes of from, and zeros to room. (OpenGL's buffer, and where in it; 0: none to be had.)
static u32 ring_piece(const void *from, u32 size, u32 room, u32 *at) {
    const u32 take = (room + 255) & ~255u;
    if (ring_state <= 0 || try_nostream || try_nocache || size > room || take > RING_ROOM / 8 || ring_at + take + 512 > RING_ROOM) return 0;
    u8 *to = ring_map[ring_now] + ring_at;
    if (size) memcpy(to, from, size);
    memset(to + size, 0, take - size);
    *at = ring_at, ring_at += take;
    return ring[ring_now];
}
// --- ring piece end
enum { GRAVES = 4096 };
static u32 graves[GRAVES], n_graves;
static void graves_empty(void) {
    if (n_graves) glDeleteBuffers((GLsizei)n_graves, graves), buffers_gone += n_graves;
    n_graves = 0;
}
static void bury(u32 gl) {
    if (!gl) return;
    if (n_graves == GRAVES) {  // (the older half: not those of the draw being made ready)
        glDeleteBuffers(GRAVES / 2, graves), buffers_gone += GRAVES / 2;
        memmove(graves, graves + GRAVES / 2, sizeof graves / 2), n_graves = GRAVES / 2;
    }
    graves[n_graves++] = gl;
}
// --- resident begin
// What compute steps write stays with the GPU: the buffer a step wrote into is what later steps and draws read for that part of the game's
// memory, and nothing is fetched for them. (Each step's answer was fetched, with all the GPU had to do waited for, and given again at the
// next draw: Super Mario Bros. Wonder moves its particles so, three steps a picture, 8 ms of it; left for four pictures later, as it was
// for small ones, they moved on from where they had been four pictures before. 2026-11-30.)
// The game's memory is looked at before each list's first use, against what it last held: what the game has written there since goes to
// the buffer, those sixteen bytes and no others. The other way, what the GPU wrote comes to the game's memory as it can be read, unwaited,
// where the game hasn't written meanwhile. Whoever else reads that memory here (a copy, indices, an indirect draw) has it fetched first.
enum { RESIDENTS = 512, RESIDENT_MOST = 1 << 20 };
// --- blocks begin
// A draw's storage blocks: put into the ring, and what was put there for one draw of a list is there for the next of it that reads the same.
// (Each was given whole to a buffer of OpenGL's at every draw; the buffer being in use, the driver made memory for each: Tears of the
// Kingdom's opening, eleven hundred times a picture, 50 ms of it, and gigabytes by the time the GPU was done with them. 2026-12-01.)
enum { BLOCKS = 128, BLOCK_MOST_ = 4 << 20 };
static struct {
    const u8 *ptr;
    u32 size, list, epoch, turn, gl, at;
} blocks_kept[BLOCKS];
static u32 blocks_epoch, n_blocks_put, n_blocks_again, n_blocks_old;
// Memory that the processor sees too is read by the GPU with no cache of its own, and each addition to it (an atomic) goes out to it: Tears of
// the Kingdom's finding how near and far each tile of its picture is took the GPU 11 ms for one draw of 640x360. Where a game is known to do
// so its blocks, and what stays with the GPU, are in memory of the GPU's own, and are copied. (2026-12-01)
static u32 blocks_own[RING_BUFFERS];
static int gpu_own(void) {
#ifdef NX2_BUILT_NUP
    return !nx2_vulkan && buffer_storage && nx2_built_config.title_id == 0x0100f2c0115b6000ull;
#else
    return 0;
#endif
}
static int blocks_apart(void) {
    static int state;
    if (!state && gpu_own()) {
        glGenBuffers(RING_BUFFERS, blocks_own);
        while (glGetError()) {
        }
        for (u32 k = 0; k < RING_BUFFERS; k++) glBindBuffer(GL_COPY_WRITE_BUFFER, blocks_own[k]), buffer_storage(GL_COPY_WRITE_BUFFER, RING_ROOM, NULL, 0);
        state = glGetError() ? -1 : 1;
        nx2_log("[nvn] draws' storage blocks are %s\n", state > 0 ? "copied into memory of the GPU's own" : "read from the ring: no memory of the GPU's own was to be had for them");
    }
    return state > 0;
}
static u32 block_piece(const u8 *ptr, u64 size, int first, u32 *at) {
    if (ring_state <= 0 || !size || size > BLOCK_MOST_) return n_blocks_old++, 0;
    const u32 k = (u32)(((u64)ptr >> 4) * 0x9E3779B97F4A7C15ull >> 57) & (BLOCKS - 1);
    const int apart = blocks_apart();
    if (blocks_kept[k].ptr == ptr && blocks_kept[k].size == size && blocks_kept[k].list == submit_serial && blocks_kept[k].epoch == blocks_epoch && blocks_kept[k].turn == ring_turn) {
        n_blocks_again++;
        *at = blocks_kept[k].at;
        return blocks_kept[k].gl;
    }
    // (nothing of this draw's is in the ring yet before its first block: it may go on to its next buffer)
    if (first && ring_at + size + (8u << 20) > RING_ROOM) ring_turns();
    const u32 room_ = ((u32)size + 15) & ~15u;
    u32 gl = ring_piece(ptr, (u32)size, room_, at);
    if (!gl) return n_blocks_old++, 0;
    n_blocks_put++;
    if (apart) {  // (at the same place of a buffer of the GPU's own: it is free when the ring's is)
        glBindBuffer(GL_COPY_READ_BUFFER, gl), glBindBuffer(GL_COPY_WRITE_BUFFER, blocks_own[ring_now]);
        glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, (GLintptr)*at, (GLintptr)*at, (GLsizeiptr)room_);
        gl = blocks_own[ring_now];
    }
    blocks_kept[k].ptr = ptr, blocks_kept[k].size = (u32)size, blocks_kept[k].list = submit_serial, blocks_kept[k].epoch = blocks_epoch, blocks_kept[k].turn = ring_turn, blocks_kept[k].gl = gl, blocks_kept[k].at = *at;
    return gl;
}
// --- blocks end
typedef struct {
    const u8 *from;  // (NULL: none here)
    u32 size, gl, used, checked, wrote;  // (wrote: the picture a step last wrote it in)
    u8 *map, *shadow;
    u32 mirror;  // (a copy of it that can be read, which map is of; 0: map is the buffer itself)
    u32 gave, gave_from, gave_to;  // (the picture the game's own writing was last given to it in, and where: not there on the GPU yet)
    u32 dead;  // (the game has ended the memory pool it was in: nothing of the game's is touched for it again)
} Resident;
static Resident residents[RESIDENTS];
// (The game's memory is touched with this held, and the game ends a pool with it held: else, with a thread of the port's drawing, memory
// the game had just given back was read, or what it had begun to keep there for something else was written over.)
static u32 residents_lock;
static void residents_take(void) {
    while (__atomic_exchange_n(&residents_lock, 1, __ATOMIC_ACQUIRE)) svcSleepThread(20000);
}
static void residents_give(void) { __atomic_store_n(&residents_lock, 0, __ATOMIC_RELEASE); }
static void residents_ended(const u8 *from, u64 size) {
    residents_take();
    for (u32 k = 0; k < RESIDENTS; k++)
        if (residents[k].from && from < residents[k].from + residents[k].size && residents[k].from < from + size) __atomic_store_n(&residents[k].dead, 1, __ATOMIC_RELEASE);
    residents_give();
}
static u64 resident_low = ~0ull, resident_high;  // (nothing that stays with the GPU is outside these)
static u32 resident_top;                         // (nor past this many places)
static u32 resident_made, resident_grown, resident_why[9];
static u32 n_residents, resident_fetched, resident_given, resident_bound;
static void resident_gone(Resident *r) {
    if (!r->from) return;
    bury(r->gl), bury(r->mirror);
    residents_take();
    free(r->shadow);
    memset(r, 0, sizeof *r);
    residents_give();
    if (!--n_residents) resident_low = ~0ull, resident_high = 0, resident_top = 0;
}
// one that has any of these bytes
static Resident *resident_any(const u8 *at, u64 size) {
    if (!n_residents || !at || (u64)at >= resident_high || (u64)at + size <= resident_low) return NULL;
    for (u32 k = 0; k < resident_top; k++)
        if (residents[k].from && !residents[k].dead && at < residents[k].from + residents[k].size && residents[k].from < at + size) return &residents[k];
    return NULL;
}
// one that has all of them
static Resident *resident_all(const u8 *at, u64 size) {
    if (!n_residents || !at || (u64)at >= resident_high || (u64)at + size <= resident_low) return NULL;
    for (u32 k = 0; k < resident_top; k++)
        if (residents[k].from && !residents[k].dead && at >= residents[k].from && at + size <= residents[k].from + residents[k].size) return &residents[k];
    return NULL;
}
// What the GPU wrote, to the game's memory: those sixteen bytes the GPU changed and the game hasn't since. (What it didn't change isn't
// written: the game may be writing there at this moment.)
static u64 arrived_bytes, arrived_kept;  // (what came to the game's memory; what would have)
static void resident_arrives(Resident *r, int at_once) {
    // (Tears of the Kingdom, for a trial: nothing the GPU wrote comes to the game's memory later. A new scene is loaded where the old one's
    // was, and what came some pictures later may have been put over it: five runs ended as the opening's was loaded. 2026-12-01)
    const int keep_out = gpu_own() && !at_once;
    residents_take();
    if (!r->dead && pool_holds(r->from, r->size)) {
        u8 *to = (u8 *)(u64)r->from;
        for (u32 at = 0; at < r->size; at += 16) {
            const u32 n = r->size - at < 16 ? r->size - at : 16;
            u8 now[16];
            memcpy(now, r->map + at, n);
            if (!memcmp(now, r->shadow + at, n) || memcmp(to + at, r->shadow + at, n)) continue;
            // (what the game has just written and the GPU hasn't come to: what is there yet is older than the game's)
            if (at < r->gave_to && at + n > r->gave_from && picture - r->gave < (r->mirror ? 7u : 4u)) continue;
            if (keep_out) {
                arrived_kept += n;
                continue;
            }
            arrived_bytes += n;
            memcpy(to + at, now, n), memcpy(r->shadow + at, now, n);
        }
    }
    residents_give();
}
static void resident_mirror(Resident *r) {
    if (!r->mirror) return;
    glBindBuffer(GL_COPY_READ_BUFFER, r->gl), glBindBuffer(GL_COPY_WRITE_BUFFER, r->mirror);
    glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, (GLsizeiptr)((r->size + 15) & ~15u));
}
static void resident_fetch(Resident *r, u32 why) {
    resident_mirror(r);
    glFinish();
    r->gave_from = r->gave_to = 0;
    resident_arrives(r, 1);
    resident_fetched++, resident_why[why]++;
}
// what the game wrote, to the buffer, in the order of the commands
static void resident_check(Resident *r) {
    if (r->checked == submit_serial) return;
    residents_take();
    if (r->dead || !pool_holds(r->from, r->size)) {
        residents_give();
        return;
    }
    r->checked = submit_serial;
    for (u32 at = 0; at < r->size;) {
        const u32 n = r->size - at < 16 ? r->size - at : 16;
        if (!memcmp(r->from + at, r->shadow + at, n)) {
            at += n;
            continue;
        }
        u32 end = at + n;
        while (end < r->size && memcmp(r->from + end, r->shadow + end, r->size - end < 16 ? r->size - end : 16)) end += r->size - end < 16 ? r->size - end : 16;
        memcpy(r->shadow + at, r->from + at, end - at);
        glBindBuffer(GL_COPY_WRITE_BUFFER, r->gl);
        // (glBufferSubData into a buffer that is kept mapped has the driver wait until the GPU is done with it: 15 to 40 ms each tenth
        // picture, when the game gave its particles something; Super Mario Bros. Wonder, 2026-11-30)
        u32 from_ = 0;
        const u32 gl_ = ring_piece(r->shadow + at, end - at, (end - at + 15) & ~15u, &from_);
        if (gl_ && !((end - at) & 15)) {
            glBindBuffer(GL_COPY_READ_BUFFER, gl_);
            glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, (GLintptr)from_, (GLintptr)at, (GLsizeiptr)(end - at));
        } else
            glBufferSubData(GL_COPY_WRITE_BUFFER, (GLintptr)at, (GLsizeiptr)(end - at), r->shadow + at);
        if (r->gave_to && picture - r->gave < (r->mirror ? 7u : 4u)) {
            if (at < r->gave_from) r->gave_from = at;
            if (end > r->gave_to) r->gave_to = end;
        } else r->gave_from = at, r->gave_to = end;
        r->gave = picture;
        resident_given++;
        at = end;
    }
    residents_give();
}
// the bytes are read in some other way, or written by another
static void resident_out(const u8 *at, u64 size, u32 why) {
    for (Resident *r; (r = resident_any(at, size)) != NULL;) {
        resident_fetch(r, why);
        resident_gone(r);
    }
}
static void resident_wrote(const u8 *at, u64 size) {  // (a list's own writing to the game's memory: to be looked at again)
    Resident *r = resident_any(at, size);
    if (r) r->checked = submit_serial - 1;
}
// the one for what a step writes, made if there is none
static Resident *resident_for(const u8 *at, u64 size) {
    Resident *r = resident_all(at, size);
    if (r && !((at - r->from) & 15)) {
        r->used = r->wrote = picture;
        resident_check(r);
        return r;
    }
    for (u32 k = 0; k < RESIDENTS; k++)  // (those whose pool the game has ended)
        if (residents[k].from && residents[k].dead) resident_gone(&residents[k]);
    if (!buffer_storage || !size || size > RESIDENT_MOST || ((u64)at & 15)) return NULL;
    // (Those that have some of it, and not all: one more particle in a group. The new one has all they had, copied over by the GPU in its
    // turn. Each was fetched, with all the GPU had to do waited for: 11 ms a picture for as long as a group grew, 2026-11-30.)
    const u8 *from_ = at;
    u64 to_ = (u64)at + size;
    Resident *had[16];
    u32 n_had = 0;
    for (int more = 1; more;) {
        more = 0, n_had = 0;
        for (u32 k = 0; k < resident_top; k++) {
            Resident *const o = &residents[k];
            if (!o->from || (u64)o->from >= to_ || o->from + o->size <= from_) continue;
            if (n_had == 16) { n_had = 17; break; }
            had[n_had++] = o;
            if (o->from < from_) from_ = o->from, more = 1;
            if ((u64)o->from + o->size > to_) to_ = (u64)o->from + o->size, more = 1;
        }
        if (n_had > 16) break;
    }
    if (n_had && (n_had > 16 || n_residents >= RESIDENTS || to_ - (u64)from_ > RESIDENT_MOST || !pool_holds(from_, to_ - (u64)from_))) resident_out(at, size, 5), n_had = 0;
    if (n_had) {
        for (u32 k = 0; k < n_had; k++) resident_check(had[k]);
        at = from_, size = to_ - (u64)from_;
    }
    Resident *free_ = NULL, *old = &residents[0];
    for (u32 k = 0; k < RESIDENTS && !free_; k++) {
        if (!residents[k].from) free_ = &residents[k];
        else if (residents[k].used < old->used) old = &residents[k];
    }
    if (!free_) resident_fetch(old, 8), resident_gone(old), free_ = old;
    r = free_;
    r->shadow = calloc(1, (size + 15) & ~15ull);
    if (!r->shadow) {
        if (n_had) resident_out(at, size, 5);
        return NULL;
    }
    memcpy(r->shadow, at, size);
    for (u32 k = 0; k < n_had; k++) memcpy(r->shadow + (had[k]->from - at), had[k]->shadow, had[k]->size);
    glGenBuffers(1, &r->gl);
    glBindBuffer(GL_COPY_WRITE_BUFFER, r->gl);
    while (glGetError()) {
    }
    if (gpu_own()) {
        buffer_storage(GL_COPY_WRITE_BUFFER, (GLsizeiptr)((size + 15) & ~15ull), r->shadow, 0x0100);
        glGenBuffers(1, &r->mirror);
        glBindBuffer(GL_COPY_WRITE_BUFFER, r->mirror);
    }
    buffer_storage(GL_COPY_WRITE_BUFFER, (GLsizeiptr)((size + 15) & ~15ull), NULL, GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | 0x0040 | 0x0080 | 0x0100);
    r->map = glGetError() ? NULL : glMapBufferRange(GL_COPY_WRITE_BUFFER, 0, (GLsizeiptr)((size + 15) & ~15ull), GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | 0x0040 | 0x0080);
    if (!r->map) {
        glDeleteBuffers(1, &r->gl), glDeleteBuffers(1, &r->mirror), buffers_gone++;
        free(r->shadow);
        memset(r, 0, sizeof *r);
        if (n_had) resident_out(at, size, 5);
        return NULL;
    }
    memcpy(r->map, r->shadow, size);  // (what the GPU copies over this comes later: until then it is as if it had written nothing)
    if (size & 15) memset(r->map + size, 0, 16 - (size & 15));
    r->size = (u32)size, r->used = r->wrote = picture, r->checked = submit_serial, r->dead = 0, n_residents++, resident_made++;
    r->gave_from = r->gave_to = 0;
    for (u32 k = 0; k < n_had; k++) {
        glBindBuffer(GL_COPY_READ_BUFFER, had[k]->gl);
        glBindBuffer(GL_COPY_WRITE_BUFFER, r->gl);
        glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, (GLintptr)(had[k]->from - at), (GLsizeiptr)had[k]->size);
        resident_gone(had[k]);
    }
    if (n_had) resident_grown++;
    if ((u64)at < resident_low) resident_low = (u64)at;
    if ((u64)at + size > resident_high) resident_high = (u64)at + size;
    if ((u32)(r - residents) >= resident_top) resident_top = (u32)(r - residents) + 1;
    __atomic_store_n(&r->from, at, __ATOMIC_RELEASE);
    static u32 said;
    if (said++ < 12) nx2_log("[compute] %u bytes at %p are written by compute steps: they stay with the GPU\n", size, (u64)at);
    return r;
}
// one that has all of them, made of those that have some (NULL: none has, or it is too much)
static Resident *resident_join(const u8 *at, u64 size) {
    if (!resident_any(at, size)) return NULL;
    const u8 *const from = (const u8 *)((u64)at & ~15ull);
    size += (u64)(at - from);
    return size > 65536 || !pool_holds(from, size) ? NULL : resident_for(from, size);
}
// between pictures: what the GPU wrote comes to the game's memory (the small ones each time, the larger in turn), and those not used for
// two seconds go
static void residents_look(void) {
    static u32 turn;
    if (!n_residents) return;
    for (u32 k = 0; k < RESIDENTS; k++) {
        Resident *r = &residents[k];
        if (!r->from) continue;
        // (what it wrote comes while it is being written, and once more when that has stopped; never later: the game may by then have
        // something else there)
        const u32 since = picture - r->wrote;
        if (r->dead || !pool_holds(r->from, r->size) || picture - r->used > 120) resident_gone(r);
        else if (since == (r->mirror ? 8u : 5u) || (since > 5 && since < (r->mirror ? 13u : 10u) && r->gave_to) || (since < 5 && (r->size <= 1024 || (k == turn % RESIDENTS && r->size <= 65536)))) resident_arrives(r, 0);
        if (r->from && r->mirror && !r->dead && since < 10) resident_mirror(r);
    }
    turn++;
}
// --- resident end
static void kept_drop(u32 at) {
    bury(buffers_kept[at].gl);
    buffers_kept[at].gl = buffers_kept[at].room = buffers_kept[at].size = 0;
}
// The buffer that has so many bytes of a place (at least `room` bytes to read, what lies past `size` being zeros), and where in it
// they begin. `most`: how far the place goes on, as the game bound it. (`target` may be left bound to any buffer: the caller binds.)
static u32 buffer_kept(u32 target, const u8 *from, u64 size, u64 room, u64 most, u32 *begin) {
    u32 at = (u32)(((u64)from >> 2) * 0x9E3779B97F4A7C15ull >> 51), free_at = KEPT_BUFFERS, old_at = at, tries = 0;
    *begin = 0;
    for (; tries < KEPT_LOOKS; tries++, at = (at + 1) % KEPT_BUFFERS) {
        if (buffers_kept[at].from == from) break;
        if ((u64)buffers_kept[at].from <= 1 && free_at == KEPT_BUFFERS) free_at = at;
        if (!buffers_kept[at].from) break;
        if (buffers_kept[at].used < buffers_kept[old_at].used) old_at = at;
    }
    if (tries == KEPT_LOOKS || buffers_kept[at].from != from) {
        at = free_at != KEPT_BUFFERS ? free_at : old_at;  // (no place free near: the one unused the longest of those looked at)
        kept_drop(at);
        memset(&buffers_kept[at], 0, sizeof buffers_kept[at]);
        buffers_kept[at].from = from, buffers_kept[at].looked = submit_serial - 1;
    }
    buffers_kept[at].used = picture;
    const int same_list = !try_nocache && buffers_kept[at].looked == submit_serial;
    if (ring_state > 0 && !try_nostream && !try_nocache && !nx2_vulkan && size <= RING_MOST && room <= RING_MOST) {
        if (same_list && buffers_kept[at].ring_turn == ring_turn && buffers_kept[at].ring_size >= size && buffers_kept[at].ring_room >= room) {
            *begin = buffers_kept[at].ring_at;
            return buffers_kept[at].ring_gl;
        }
        int by_ring = !buffers_kept[at].gl;
        if (by_ring) {
            if (!same_list && (buffers_kept[at].wild < KEPT_WILD || (picture & 63) == 0) && buffers_kept[at].seen != picture) {
                if (buffers_kept[at].summed && buffers_kept[at].summed <= size) {
                    const int as_it_was = sum_of(from, buffers_kept[at].summed) == buffers_kept[at].sum;
                    // (the same in four pictures after it: it gets a buffer)
                    if (as_it_was && buffers_kept[at].summed == size && ++buffers_kept[at].calm >= 4) by_ring = 0;
                    if (as_it_was) buffers_kept[at].wild = 0;
                    else if (buffers_kept[at].calm = 0, buffers_kept[at].wild < KEPT_WILD) buffers_kept[at].wild++;
                }
                if (by_ring) buffers_kept[at].sum = sum_of(from, size), buffers_kept[at].summed = (u32)size, buffers_kept[at].seen = picture;
            }
        } else if (!same_list && buffers_kept[at].seen != picture && buffers_kept[at].size && buffers_kept[at].size <= RING_MOST && pool_holds(from, buffers_kept[at].size)) {
            // (It has changed: from here on by way of the ring again. A buffer the GPU may still be drawing an earlier picture from
            // isn't written over.)
            buffers_kept[at].seen = picture;
            if (sum_of(from, buffers_kept[at].size) != buffers_kept[at].sum) {
                if (buffers_kept[at].wild < KEPT_WILD) buffers_kept[at].wild++;
                kept_drop(at);
                buffers_kept[at].summed = 0, buffers_kept[at].calm = 0, buffers_kept[at].ring_size = 0, by_ring = 1;
            }
        }
        if (by_ring) {
            u64 give = size;
            // (read further on than a moment ago, from the same place: a stream several draws share, each reading past the one
            // before. It is taken twice as far at once.)
            if (same_list && buffers_kept[at].ring_size && buffers_kept[at].ring_size < size) {
                give = size * 2 < most ? size * 2 : most;
                if (give > RING_MOST) give = RING_MOST;
                if (give < size || !pool_holds(from, give)) give = size;
            }
            const u64 take = give > room ? give : room;
            if (ring_at + take + 512 <= RING_ROOM) {
                memcpy(ring_map[ring_now] + ring_at, from, give);
                late_note(from, from, (u32)give, 0);
                // (zeros to the end of its stretch and a little on: a draw that reads past a piece finds those, not its neighbor)
                const u32 ends = (ring_at + (u32)take + 32 + 255) & ~255u;
                memset(ring_map[ring_now] + ring_at + give, 0, ends - ring_at - give);
                buffers_kept[at].ring_turn = ring_turn, buffers_kept[at].ring_at = ring_at, buffers_kept[at].ring_size = (u32)give, buffers_kept[at].ring_room = (u32)take, buffers_kept[at].ring_gl = ring[ring_now];
                buffers_kept[at].looked = submit_serial;
                *begin = ring_at;
                ring_at = ends;
                n_ring_given++, n_ring_bytes += take;
                return ring[ring_now];
            }
        }
    }
    if (!buffers_kept[at].gl) {
        glGenBuffers(1, &buffers_kept[at].gl);
        buffers_kept[at].size = buffers_kept[at].room = 0, buffers_kept[at].looked = submit_serial - 1, n_kept_made++;
    }
    if (buffers_kept[at].size > size && pool_holds(from, buffers_kept[at].size)) size = buffers_kept[at].size;  // (as much as was ever read there: one sum for the place)
    if (room < size) room = size;
    const int looked = !try_nocache && buffers_kept[at].looked == submit_serial;
    if (looked && buffers_kept[at].size >= size && buffers_kept[at].room >= room) return buffers_kept[at].gl;
    if (looked && buffers_kept[at].size && buffers_kept[at].size < size) {  // (as above: twice as far at once)
        const u64 give = size * 2 < most ? size * 2 : most;
        if (give > size && give <= BUFFER_FILL_MOST && pool_holds(from, give)) size = give;
        if (room < size) room = size;
    }
    buffers_kept[at].looked = submit_serial;
    const u64 sum = sum_of(from, size);
    if (buffers_kept[at].room < room) {
        buffers_kept[at].room = (u32)room;
        buffers_kept[at].size = 0;
    } else if (buffers_kept[at].sum == sum && buffers_kept[at].size >= size) {
        return buffers_kept[at].gl;
    } else if (buffers_kept[at].size == size && buffers_kept[at].wild < KEPT_WILD) buffers_kept[at].wild++;
    glBindBuffer(target, buffers_kept[at].gl);
    // (In memory that is mapped, written before anything is drawn from it; and into a new one when the place has changed. What is given to
    // glBufferData or glBufferSubData the driver may have the GPU copy, and the copy isn't always there when the draw is: given so whole, as
    // in launcher 196, Hades 2's title had a figure of torn triangles every third picture, and written into as before that, its ground was
    // black in places for a picture at a time. 2026-11-30.)
    {
        const u64 all_ = buffers_kept[at].room;
        int put_ = 0;
        if (!nx2_vulkan && buffer_storage && ring_state > 0) {
            bury(buffers_kept[at].gl);
            glGenBuffers(1, &buffers_kept[at].gl);
            glBindBuffer(target, buffers_kept[at].gl);
            while (glGetError()) {
            }
            buffer_storage(target, (GLsizeiptr)all_, NULL, GL_MAP_WRITE_BIT | 0x0040 | 0x0080);
            u8 *map_ = glGetError() ? NULL : glMapBufferRange(target, 0, (GLsizeiptr)all_, GL_MAP_WRITE_BIT | 0x0040 | 0x0080);
            if (map_) {
                memcpy(map_, from, size);
                if (all_ > size) memset(map_ + size, 0, all_ - size);
                put_ = 1;
            }
            static int said_;
            if (!said_++) nx2_log("[nvn] buffers that are kept are %s\n", put_ ? "mapped, and written straight into" : "given to the driver (it maps none)");
        }
        if (!put_) {
            if (buffers_kept[at].gl_mapped) bury(buffers_kept[at].gl), glGenBuffers(1, &buffers_kept[at].gl), glBindBuffer(target, buffers_kept[at].gl);
            glBufferData(target, (GLsizeiptr)all_, NULL, GL_DYNAMIC_DRAW), glBufferSubData(target, 0, (GLsizeiptr)size, from);
        }
        buffers_kept[at].gl_mapped = (u8)put_;
    }
    buffers_kept[at].sum = sum, buffers_kept[at].size = (u32)size, buffers_kept[at].summed = 0;
    n_given_bytes += size;
    return buffers_kept[at].gl;
}
// --- kept end
// What each attribute has now: OpenGL is told only what is new. (A buffer let go may come back as another by the same name, and
// takes itself out of the attributes: after one is, all is told again.)
static struct {
    u32 gl, gone, parts, type, norm, whole, stride, divisor, vao;
    u64 offset;
    int on;  // (1: from a buffer; -1: off; 0: not known)
} attrib_has[16];
static u32 attrib_whole;  // (those whose value, for want of a buffer, is whole numbers)
static void attrib_off(u32 k, int wants) {
    if (nx2_vulkan || plain_buffers || attrib_has[k].on != -1 || attrib_has[k].vao != vao) glDisableVertexAttribArray(k);
    attrib_has[k].on = -1, attrib_has[k].vao = vao, attrib_has[k].gl = 0;
    if (wants && (nx2_vulkan || plain_buffers || !(attrib_whole >> k & 1))) glVertexAttribI4ui(k, 0, 0, 0, 1), attrib_whole |= 1u << k;
}
static void attrib_on(u32 k, u32 gl, GLint parts, u32 type, GLboolean norm, int whole, u32 stride, u64 offset, u32 divisor) {
    if (nx2_vulkan || plain_buffers || attrib_has[k].vao != vao) attrib_has[k].on = 0, attrib_has[k].gl = 0;
    const int known = attrib_has[k].on && attrib_has[k].gl && attrib_has[k].gone == buffers_gone;
    if (attrib_has[k].on != 1) glEnableVertexAttribArray(k);
    if (!known || attrib_has[k].gl != gl || attrib_has[k].offset != offset || attrib_has[k].stride != stride || attrib_has[k].parts != (u32)parts || attrib_has[k].type != type ||
        attrib_has[k].norm != norm || attrib_has[k].whole != (u32)whole) {
        glBindBuffer(GL_ARRAY_BUFFER, gl);
        if (whole) glVertexAttribIPointer(k, parts, type, (GLsizei)stride, (const void *)offset);
        else glVertexAttribPointer(k, parts, type, norm, (GLsizei)stride, (const void *)offset);
    }
    if (!known || attrib_has[k].divisor != divisor) glVertexAttribDivisor(k, divisor);
    attrib_has[k].gl = gl, attrib_has[k].gone = buffers_gone, attrib_has[k].parts = (u32)parts, attrib_has[k].type = type, attrib_has[k].norm = norm, attrib_has[k].whole = (u32)whole;
    attrib_has[k].stride = stride, attrib_has[k].divisor = divisor, attrib_has[k].offset = offset, attrib_has[k].vao = vao, attrib_has[k].on = 1;
}
static void fbos_of_gone(void) {
    for (u32 k = 0; k < fbo_count; k++) {
        if (!fbos[k].fbo || !fbo_own(k)) continue;  // (the others go with their textures: fbo_drop_gl)
        int gone = fbos[k].depth != NO_TEXTURE && textures[fbos[k].depth].gl != fbos[k].depth_gl;
        for (u32 i = 0; i < fbos[k].n; i++)
            if (fbos[k].color[i] != NO_TEXTURE && textures[fbos[k].color[i]].gl != fbos[k].color_gl[i]) gone = 1;
        if (gone) glDeleteFramebuffers(1, &fbos[k].fbo), fbos[k].fbo = 0;
    }
}
#include "memguard.h"
// The host's own heap, which the driver's memory is of: how much is in use, how much lies free in it, and the largest piece to be had.
// (Much free and no large piece: it is in splinters. Little free: something holds it.)
#include <malloc.h>
static void heap_told(const char *when) {
    const struct mallinfo m = mallinfo();
    u64 largest = 0;
    for (u64 size = 64ull << 20; size >= (256u << 10) && !largest; size >>= 1) {
        void *piece = memalign(0x10000, size);
        if (piece) largest = size, free(piece);
    }
    u32 gl = 0, plain = 0;
    for (u32 k = 0; k < texture_top; k++)
        if (textures[k].gl) gl++, plain += !(textures[k].flags & 8);
    u32 fbo = 0, buffers = 0;
    u64 buffer_bytes = 0;
    for (u32 k = 0; k < fbo_count; k++) fbo += fbos[k].fbo != 0;
    for (u32 k = 0; k < KEPT_BUFFERS; k++)
        if (buffers_kept[k].gl) buffers++, buffer_bytes += (u64)buffers_kept[k].room;
    nx2_log("[memory] heap %s (picture %u): %u MB in use, %u MB free inside it, of %u MB taken so far; the largest piece to be had %u KB; %u records with a texture (%u of them no targets), %u framebuffers, %u buffers kept (%u MB)\n",
            when, (u64)picture, (u64)(size_t)m.uordblks >> 20, (u64)(size_t)m.fordblks >> 20, (u64)(size_t)m.arena >> 20, largest >> 10, (u64)gl, (u64)plain, (u64)fbo, (u64)buffers, buffer_bytes >> 20);
}
#define GPU_MEMORY_LEFT_KB 0x9049  // GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX
// Before the console runs out of graphics memory and goes down with the game: what is idle is let go, and if that isn't enough the
// game is closed, with a word on the screen and its log on the card. (<folder>/nomemguard: not.) Luigi's Mansion 3 and a
// console that had to be started again; asked for, 2026-11-29.
static void mem_guard(void) {
    static MemGuard g;
    static int off = -1, told;
    if (!NX2_SWITCH1_CODE || nx2_vulkan) return;
    if (off < 0) {
        FILE *f = fopen(nx2_at("nomemguard"), "rb");
        off = f != NULL;
        if (f) fclose(f);
        const char *all = (const char *)glGetString(GL_EXTENSIONS);
        told = all && strstr(all, "GL_NVX_gpu_memory_info") != NULL;
        nx2_log("[memory] the guard is %s; the driver %s how much graphics memory is left\n", off ? "off (<folder>/nomemguard)" : "on", told ? "says" : "doesn't say");
    }
    if (off) return;
    for (u32 e, n = 0; n < 16 && (e = glGetError()); n++) mem_refused += e == GL_OUT_OF_MEMORY;  // (one no one has asked after)
    const u32 refused = mem_refused;
    mem_refused = 0;
    static u32 left_mb, lowest = ~0u;
    if (told && picture % 10 == 0) {
        GLint kb = 0;
        glGetIntegerv(GPU_MEMORY_LEFT_KB, &kb);
        left_mb = glGetError() || kb <= 0 ? 0 : (u32)kb >> 10;
        if (left_mb && left_mb + 100 < lowest) lowest = left_mb, nx2_log("[memory] %u MB of graphics memory left, as the driver says (picture %u)\n", (u64)left_mb, (u64)picture);
    }
    const int what = memguard_look(&g, picture, left_mb, refused);
    if ((diag_shots || nx2_debug) && picture && picture % 200 == 0 && picture <= 12000) targets_told("so far"), heap_told("so far");
    if (what == MEM_FINE) return;
    targets_told(what == MEM_FREE ? "as it runs low" : "at the end");
    heap_told(what == MEM_FREE ? "as it runs low" : "at the end");
    nx2_log_flush();
    if (what == MEM_FREE) {
        u32 let = 0;
        for (u32 k = 0; k < texture_top; k++) {
            Texture *x = &textures[k];
            if (!x->used || !x->gl || x->window || !x->drawn_to || !(x->flags & 8) || picture + 1 - x->asked < 120) continue;
            texture_let_go(x), let++;
        }
        fbos_of_gone();
        glFinish();
        SAY(40, "[memory] it runs low (%u MB left, refused %u times): %u targets not used for two seconds are let go\n", (u64)left_mb, (u64)refused, (u64)let);
        return;
    }
    extern void nx2_menu_quit(void);
    extern void nx2_log_flush(void);
    nx2_log("[memory] THE GAME IS CLOSED by the port, so that the console isn't taken down: %s (%u MB left; refused in %u pictures); picture %u, %u textures made, %u let go, %u framebuffers\n",
            g.why == 1 ? "almost no graphics memory is left" : "graphics memory was refused again and again", (u64)left_mb, (u64)g.hits, (u64)picture, (u64)n_textures, (u64)n_textures_gone, (u64)n_framebuffers);
    nx2_log_flush();
#ifdef NX2_TRANSLATOR
    {
        static const char *const lines[] = {"The game needed more graphics memory than there is.", "It is being closed so that the console does not crash.",
                                            "Anything not saved is lost. The log says what was being drawn."};
        u32 *px = malloc((size_t)PROGRESS_W * PROGRESS_H * 4);
        if (px) progress_message(px, nx2_font, "Out of graphics memory", lines, 3), screen_show(px);
    }
#endif
    glFinish();  // (a program ended in the middle of the GPU's work is what it is closed to avoid)
    svcSleepThread(5000000000ull);
    nx2_menu_quit();
    nx2_exit();
}
static void sweep(void) {
    mem_guard();
    static u32 buffers_old = 600;  // how long one may be unused: ten seconds, or half of one while there are too many
    if (picture % 10 == 0) {
        u32 rows = 0;
        u64 bytes = 0;
        for (u32 k = 0; k < KEPT_BUFFERS; k++)
            if (buffers_kept[k].gl) rows++, bytes += buffers_kept[k].room;
        buffers_old = rows > KEPT_BUFFERS / 2 || bytes > (192u << 20) ? 30 : 600;
    }
    if (picture % 10 == 0)
        for (u32 k = 0; k < KEPT_BUFFERS; k++)
            if ((u64)buffers_kept[k].from > 1 && picture - buffers_kept[k].used > (buffers_kept[k].gl ? buffers_old : 12u))
                kept_drop(k), buffers_kept[k].from = (const u8 *)1;
    for (u32 k = 0; k < texture_top; k++) {
        Texture *t = &textures[k];
        if (!t->used && t->gl) texture_let_go(t);
    }
    if (NX2_SWITCH1_CODE && !try_noroom && picture % 30 == 0)
        for (u32 k = 0; k < texture_top; k++) {
            Texture *t = &textures[k];
            if (t->used && t->gl && !t->window && target_empty(t) && picture + 1 - t->asked >= 60) texture_let_go(t);
        }
    fbos_of_gone();
}
// A compressed texture as a target. A game may make such a texture's blocks itself: it draws them as whole numbers, a block to
// a texel, into the texture seen as one of plain numbers a quarter the size each way (A game does, for the cubes its
// reflections are read from: BC3, 128 bits to a block). OpenGL has no such view of a compressed texture, but copies between the
// two kinds bit for bit. So: a texture of whole numbers is drawn to instead, one for each level and layer drawn to, and copied
// into the compressed one when the targets are changed. (Such a framebuffer wasn't complete and nothing was drawn: the cubes
// were whatever the GPU's memory held, and every scene glittered with it.)
#define PACKED 1024
static struct {
    u32 texture, base_gl, level, layer, gl, w, h;
} packed[PACKED];
// A level of one of those (unpacked_3d), one slice of it, from the blocks drawn for it: eight bytes to 4x4 texels of one number each.
static void packed_unpack(u32 from, const Texture *t, u32 level, u32 layer) {
    static u32 program, tried;
    if (!tried++) {
        static const char *const text = "#version 320 es\nprecision highp float;precision highp int;precision highp usampler2D;layout(local_size_x=4,local_size_y=4) in;\n"
                                        "layout(binding=0) uniform usampler2D s;layout(rgba8,binding=0) writeonly uniform highp image2D o;\n"
                                        "void main(){ivec2 p=ivec2(gl_GlobalInvocationID.xy);uvec4 b=texelFetch(s,p>>2,0);float r0=float(b.x&255u)/255.0,r1=float(b.x>>8)/255.0;\n"
                                        "uint at=uint((p.y&3)*4+(p.x&3))*3u,lo=b.y|b.z<<16,k;if(at<32u){k=lo>>at;if(at>29u)k|=b.w<<(32u-at);}else k=b.w>>(at-32u);k&=7u;float v;\n"
                                        "if(k==0u)v=r0;else if(k==1u)v=r1;else if(r0>r1)v=((8.0-float(k))*r0+(float(k)-1.0)*r1)/7.0;else if(k<6u)v=((6.0-float(k))*r0+(float(k)-1.0)*r1)/5.0;else v=k==6u?0.0:1.0;\n"
                                        "if(all(lessThan(p,imageSize(o))))imageStore(o,p,vec4(v,0.0,0.0,1.0));}\n";
        const u32 sh = glCreateShader(GL_COMPUTE_SHADER), gl = glCreateProgram();
        glShaderSource(sh, 1, &text, NULL), glCompileShader(sh), glAttachShader(gl, sh), glLinkProgram(gl), glDeleteShader(sh);
        GLint ok = 0;
        glGetProgramiv(gl, GL_LINK_STATUS, &ok);
        if (ok) program = gl;
        else nx2_log("[nvn] 3D textures of BC4 can't be made of their blocks: the program isn't taken\n");
    }
    if (!program) return;
    GLint was = 0, unit = 0, tex = 0, sampler = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &was), glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex), glGetIntegerv(GL_SAMPLER_BINDING, &sampler);
    glUseProgram(program), glBindTexture(GL_TEXTURE_2D, from), glBindSampler(0, 0);
    glBindImageTexture(0, t->gl, (GLint)level, GL_FALSE, (GLint)layer, GL_WRITE_ONLY, GL_RGBA8);
    const u32 w = (u32)(t->w >> level) ? (u32)(t->w >> level) : 1, h = (u32)(t->h >> level) ? (u32)(t->h >> level) : 1;
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT);
    glDispatchCompute((w + 3) / 4, (h + 3) / 4, 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    glBindTexture(GL_TEXTURE_2D, (u32)tex), glBindSampler(0, (u32)sampler), glActiveTexture((u32)unit), glUseProgram((u32)was);
}
static u32 packed_for(u32 texture, const Format *f, u32 where) {
    const Texture *t = &textures[texture];
    u32 level = where & 0xFFFF, free_at = PACKED;
    if (level >= (u32)t->levels) level = t->levels > 0 ? (u32)t->levels - 1 : 0;
    for (u32 k = 0; k < PACKED; k++) {
        if (packed[k].gl && textures[packed[k].texture].gl != packed[k].base_gl) glDeleteTextures(1, &packed[k].gl), packed[k].gl = 0;  // (its texture is gone)
        if (packed[k].gl && packed[k].texture == texture && packed[k].level == level && packed[k].layer == (where >> 16 & 0x7FFF)) return k + 1;
        if (!packed[k].gl && free_at == PACKED) free_at = k;
    }
    if (free_at == PACKED || (f->bytes != 16 && f->bytes != 8)) return 0;
    const int lw = (t->w >> level) ? (t->w >> level) : 1, lh = (t->h >> level) ? (t->h >> level) : 1;
    packed[free_at].texture = texture, packed[free_at].base_gl = t->gl, packed[free_at].level = level, packed[free_at].layer = where >> 16 & 0x7FFF;
    packed[free_at].w = (u32)(lw + f->bw - 1) / f->bw, packed[free_at].h = (u32)(lh + f->bh - 1) / f->bh;
    glGenTextures(1, &packed[free_at].gl);
    glBindTexture(GL_TEXTURE_2D, packed[free_at].gl);
    glTexStorage2D(GL_TEXTURE_2D, 1, f->bytes == 16 ? GL_RGBA32UI : GL_RGBA16UI, (GLsizei)packed[free_at].w, (GLsizei)packed[free_at].h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    SAY(12, "[nvn] texture %u (%dx%d, format %d, compressed) is drawn to: level %u, layer %u, by way of %ux%u texels of whole numbers\n", (u64)texture, (s64)t->w,
        (s64)t->h, (s64)t->format, (u64)level, (u64)(where >> 16), (u64)packed[free_at].w, (u64)packed[free_at].h);
    return free_at + 1;
}
// what was drawn in a framebuffer's compressed colors' stead is copied into them
static void packed_copy(u32 at) {
    for (u32 k = 0; k < fbos[at].n && k < 8; k++) {
        const u32 row = fbos[at].pack[k];
        if (!row || !packed[row - 1].gl) continue;
        const Texture *t = &textures[packed[row - 1].texture];
        if (!t->gl || t->gl != packed[row - 1].base_gl) continue;
        if (t->gl_internal == GL_RGBA8 && t->gl_target == GL_TEXTURE_3D) packed_unpack(packed[row - 1].gl, t, packed[row - 1].level, packed[row - 1].layer);
        else glCopyImageSubData(packed[row - 1].gl, GL_TEXTURE_2D, 0, 0, 0, 0, t->gl, t->gl_target, (GLint)packed[row - 1].level, 0, 0,
                           t->gl_target == GL_TEXTURE_2D ? 0 : (GLint)packed[row - 1].layer, (GLsizei)packed[row - 1].w, (GLsizei)packed[row - 1].h, 1);
        static u32 said;
        if (said < 6) {
            const u32 error = glGetError();
            said++, nx2_log("[nvn] the blocks drawn for texture %u (level %u, layer %u) are copied into it%s\n", (u64)packed[row - 1].texture, (u64)packed[row - 1].level,
                            (u64)packed[row - 1].layer, error ? ": OpenGL REFUSED" : "");
        }
    }
}
// The depth a draw is drawn against, for that same draw to read: a copy of it, made anew when the depth has been drawn into since
// the last one. NVN lets a shader read the depth it is tested against (a light's shape drawn where it is nearer than the scene,
// reading how far the scene is); read and tested at once, the host's GPU gave it wrong over a part of the picture, and a
// quarter of a game's races lay dark (2026-11-24).
static u32 depth_copy(Texture *d) {
    if (d->gl_target != GL_TEXTURE_2D || !d->gl) return 0;
    if (!d->copy_gl) {
        glGenTextures(1, &d->copy_gl);
        glBindTexture(GL_TEXTURE_2D, d->copy_gl);
        glTexStorage2D(GL_TEXTURE_2D, 1, d->gl_internal, d->w, d->h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        d->copy_serial = d->serial - 1;
    }
    if (d->copy_serial != d->serial) {
        const u64 depth0_ = armGetSystemTick();
        glCopyImageSubData(d->gl, GL_TEXTURE_2D, 0, 0, 0, 0, d->copy_gl, GL_TEXTURE_2D, 0, 0, 0, 0, d->w, d->h, 1);
        spent.depths += armGetSystemTick() - depth0_, spent.depth_copies++;
        d->copy_serial = d->serial;
        static u32 said;
        if (said < 4) said++, nx2_log("[nvn] a depth texture (%dx%d) is copied for a draw that reads it while drawing against it%s\n", (s64)d->w, (s64)d->h, glGetError() ? ": OpenGL REFUSED" : "");
    }
    return d->copy_gl;
}
// The framebuffer for a set of targets: so many colors (a fragment shader gives each its own; a place among them may be empty,
// NO_TEXTURE) and a depth, or a depth alone (a shadow's). There was one color to a framebuffer, the first of those the game named:
// what a game draws its scenes into is four at once, and a depth alone for its shadows was taken for the screen.
// Which record was last drawn into of those that begin at one place of the game's memory. A game that changes the size of its picture
// as it goes has a set of targets for each size, all over the same memory, and reads what the memory holds by a record of one size
// after it was drawn by a record of another; with an OpenGL texture for each record what it read had never been drawn into, and its
// world was covered with colored noise (Luigi's Mansion 3, 2026-11-29). A draw that reads a record is given the one drawn last.
typedef struct {
    const u8 *mem;
    u32 id;
} Newest;
static Newest newest[8192];
static u32 newest_row(const u8 *mem) { return (u32)(((u64)mem >> 9) * 0x9E3779B1u >> 16) & 8191; }
static void target_wrote(u32 id) {
    if (id == NO_TEXTURE || !textures[id].mem || textures[id].window) return;
    for (u32 k = newest_row(textures[id].mem), n = 0; n < 64; k = (k + 1) & 8191, n++)
        if (!newest[k].mem || newest[k].mem == textures[id].mem) {
            newest[k].mem = textures[id].mem, newest[k].id = id;
            return;
        }
}
// (the record to read in place of one, as a number one higher, as texture_of has them)
static u32 target_newest(u32 ti) {
    if (!NX2_SWITCH1_CODE || !ti) return ti;
    const Texture *t = &textures[ti - 1];
    if (!(t->flags & 8) || t->window || !t->mem) return ti;
    for (u32 k = newest_row(t->mem), n = 0; n < 64 && newest[k].mem; k = (k + 1) & 8191, n++) {
        if (newest[k].mem != t->mem) continue;
        const Texture *x = &textures[newest[k].id];
        if (newest[k].id == ti - 1 || !x->used || !x->gl || x->mem != t->mem || x->format != t->format || x->target != t->target || (x->w == t->w && x->h == t->h)) return ti;
        // (sizes of one picture, not two things that have the same memory in turn)
        if (x->w * 2 > t->w * 3 || t->w * 2 > x->w * 3 || x->h * 2 > t->h * 3 || t->h * 2 > x->h * 3) return ti;
        static u32 so;
        if (++so <= 24 || !(so & (so - 1)))
            nx2_log("[nvn] texture %d (%dx%d, format %d) is read; its memory was last drawn into as texture %d (%dx%d): that one is given (%u so far)\n", (s64)ti - 1, (s64)t->w, (s64)t->h,
                    (s64)t->format, (s64)newest[k].id, (s64)x->w, (s64)x->h, (u64)so);
        return newest[k].id + 1;
    }
    return ti;
}
static u32 fbo_for(u32 n, const u32 *color, const u32 *where, u32 depth, u32 depth_where) {
    u32 gl[8] = {0};
    for (u32 k = 0; k < n; k++)
        if (color[k] != NO_TEXTURE) {
            Texture *c = &textures[color[k]];
            c->drawn_to = 1;
            texture_ready(c, (int)color[k]);
            if (c->share) shared[c->share - 1].drawn = 1;
            gl[k] = c->gl;
        }
    Texture *d = depth != NO_TEXTURE ? &textures[depth] : NULL;
    if (d) {
        d->drawn_to = 1, texture_ready(d, (int)depth);
        if (d->share) shared[d->share - 1].drawn = 1;
    }
    const u32 dgl = d ? d->gl : 0;
    u32 at = FBOS;
    {
        const int alike = fbo_alike(n, color, gl, where, depth, dgl, depth_where);
        if (alike >= 0) {
            fbo_last = alike;
            fbo_asked_at[alike] = picture + 1;
            return fbos[alike].fbo;
        }
    }
    for (u32 k = 0; k < fbo_count; k++)
        if (fbos[k].fbo && fbos[k].n == n && fbos[k].depth == depth && fbos[k].depth_where == depth_where && !memcmp(fbos[k].color, color, n * 4) &&
            !memcmp(fbos[k].color_where, where, n * 4)) {
            if (fbos[k].depth_gl == dgl && !memcmp(fbos[k].color_gl, gl, n * 4)) {
                fbo_last = (int)k;
                fbo_asked_at[k] = picture + 1;
                return fbos[k].fbo;
            }
            at = k;  // (the same records, with other textures since: made again in its place)
            glDeleteFramebuffers(1, &fbos[at].fbo);
            break;
        }
    for (u32 k = 0; at == FBOS && k < fbo_count; k++)  // (a place whose framebuffer was let go)
        if (!fbos[k].fbo) at = k;
    if (at == FBOS) {
        if (fbo_count < FBOS) at = fbo_count++;
        else at = fbo_next++ % FBOS, glDeleteFramebuffers(1, &fbos[at].fbo);  // (all in use: the oldest is given up)
    }
    u32 f = 0;
    glGenFramebuffers(1, &f);
    n_framebuffers++;
    glBindFramebuffer(GL_FRAMEBUFFER, f);
    GLenum to[8] = {GL_NONE, GL_NONE, GL_NONE, GL_NONE, GL_NONE, GL_NONE, GL_NONE, GL_NONE};
    u16 pack[8] = {0};
    u32 pack_mask = 0;
    for (u32 k = 0; k < n; k++)
        if (color[k] != NO_TEXTURE) {
            const Format *cf = format_of(textures[color[k]].format);
            if (cf && !cf->given) pack[k] = (u16)packed_for(color[k], cf, where[k]);
            if (pack[k]) {
                glBindFramebuffer(GL_FRAMEBUFFER, f);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + k, GL_TEXTURE_2D, packed[pack[k] - 1].gl, 0);
                pack_mask |= 1u << k;
            } else {
                attach(GL_COLOR_ATTACHMENT0 + k, &textures[color[k]], where[k]);
            }
            to[k] = GL_COLOR_ATTACHMENT0 + k;
        }
    glDrawBuffers(n ? (GLsizei)n : 1, to);
    if (!n) glReadBuffer(GL_NONE);
    if (d) {
        const int stencil = d->format == F_DEPTH24_STENCIL8 || d->format == F_DEPTH32F_STENCIL8;
        attach(stencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, d, depth_where);
    }
    const u32 status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    static u32 said;
    fbo_last = (int)at;
    fbo_asked_at[at] = picture + 1;
    const Texture *c = n && color[0] != NO_TEXTURE ? &textures[color[0]] : NULL;
    if (said++ < 400 || status != GL_FRAMEBUFFER_COMPLETE)
        SAY(600, "[nvn] framebuffer %u: %u colors, the first texture %d (%dx%d, format %d, target %d, %d levels; level %u, layer %u), depth %d (%dx%d, format %d; where %x, OpenGL's texture %u): status %x%s\n",
            (u64)at, (u64)n, (s64)(c ? (int)color[0] : -1), (s64)(c ? c->w : 0), (s64)(c ? c->h : 0), (s64)(c ? c->format : 0), (s64)(c ? c->target : 0),
            (s64)(c ? c->levels : 0), (u64)(c ? where[0] & 0xFFFF : 0), (u64)(c ? where[0] >> 16 : 0), (s64)(d ? (int)depth : -1), (s64)(d ? d->w : 0),
            (s64)(d ? d->h : 0), (s64)(d ? d->format : 0), (u64)depth_where, (u64)dgl, (u64)status, status == GL_FRAMEBUFFER_COMPLETE ? "" : " (NOT complete)");
    memset(&fbos[at], 0, sizeof fbos[at]);
    fbos[at].n = n, fbos[at].depth = depth, fbos[at].depth_gl = dgl, fbos[at].depth_where = depth_where, fbos[at].fbo = f;
    memcpy(fbos[at].pack, pack, sizeof pack), fbos[at].pack_mask = pack_mask;
    memcpy(fbos[at].color, color, n * 4), memcpy(fbos[at].color_gl, gl, n * 4), memcpy(fbos[at].color_where, where, n * 4);
    return f;
}
// The window as a target. With its pictures begun at the upper left corner (the game's choice; OpenGL's own window begins at the
// lower left) it is drawn into a texture of the port's, which is copied to the screen upside down when the picture is shown.
static void window_bind(u32 w, u32 h, int gamma) {
    if (!origin_upper) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return;
    }
    if (!window_fbo || window_w != w || window_h != h) {
        if (window_fbo) glDeleteFramebuffers(1, &window_fbo), glDeleteTextures(1, &window_texture);
        if (window_fbo_gamma) glDeleteFramebuffers(1, &window_fbo_gamma), window_fbo_gamma = 0;
        if (window_texture_gamma) glDeleteTextures(1, &window_texture_gamma), window_texture_gamma = 0;
        glGenTextures(1, &window_texture);
        glBindTexture(GL_TEXTURE_2D, window_texture);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, (GLsizei)w, (GLsizei)h);
        glGenFramebuffers(1, &window_fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, window_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, window_texture, 0);
        window_w = w, window_h = h;
        nx2_log("[nvn] the window is drawn into a texture of the port's (%ux%u) and shown turned over: status %x\n", (u64)w, (u64)h,
                (u64)glCheckFramebufferStatus(GL_FRAMEBUFFER));
    }
    if (gamma && !try_nogamma && !window_fbo_gamma) {
        window_texture_gamma = gamma_of(window_texture, GL_TEXTURE_2D, GL_RGBA8, 1, 1);
        if (window_texture_gamma) {
            glGenFramebuffers(1, &window_fbo_gamma);
            glBindFramebuffer(GL_FRAMEBUFFER, window_fbo_gamma);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, window_texture_gamma, 0);
            nx2_log("[nvn] the window is drawn into as sRGB: status %x\n", (u64)glCheckFramebufferStatus(GL_FRAMEBUFFER));
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, gamma && !try_nogamma && window_fbo_gamma ? window_fbo_gamma : window_fbo);
}
// (nvnWindowSetCrop: the part of the window's texture that is the picture, a game that draws a smaller one into a 1920x1080
// window saying so. Not followed, its picture was a small one in the window's corner; Silksong, 2026-11-29.)
static s32 window_crop[4];  // (where it begins, across and down, and its size; a size of 0: the whole window)
// With the launcher's Screenshots on: pictures in which a part isn't as in the one before nor as in the one after, where those two are
// alike: a flicker. Every picture is read small, a few pictures later so that nothing waits for it. The first are kept (flick-NN.rgba: the
// picture before, the one that flickered and the one after, 192x108 each), and what was done for each of the three is said: what
// differs is what to look at (Hades 2's attacks and menus, 2026-11-30).
enum { FLICK_W = 192, FLICK_H = 108, FLICK_PBOS = 4, FLICK_COUNTS = 16 };
static u8 *flick_kept[3];
static u64 flick_counts[FLICK_PBOS + 3][FLICK_COUNTS];
// (the parts, of 16 by 12, that flickered)
static u32 flick_parts(const u8 *a, const u8 *b, const u8 *c, u32 *first) {
    u32 n = 0;
    for (u32 py = 0; py < 9; py++)
        for (u32 px = 0; px < 12; px++) {
            u32 ab = 0, bc = 0, ac = 0;
            for (u32 y = py * 12; y < py * 12 + 12; y++)
                for (u32 x = px * 16 * 4; x < (px * 16 + 16) * 4; x++) {
                    const u32 at = y * FLICK_W * 4 + x;
                    if ((x & 3) == 3) continue;
                    ab += (u32)abs(a[at] - b[at]), bc += (u32)abs(b[at] - c[at]), ac += (u32)abs(a[at] - c[at]);
                }
            const u32 one = 16 * 12 * 3;
            if (ab > 18 * one && bc > 18 * one && ac < 7 * one && ab > 3 * ac && bc > 3 * ac) {
                if (!n) *first = py * 12 + px;
                n++;
            }
        }
    return n;
}
static void flick_count(u64 *to) {
    static u64 late_total;
    late_total += late_vertices + late_blocks;
    const u64 v[FLICK_COUNTS] = {picture, n_draws, n_asked, n_lists, n_uploads, n_upload_bytes, n_textures, n_textures_gone, n_framebuffers, n_fbo_adopted, buffers_gone, n_ring_given, n_kept_made, ring_turn, flow_turn, late_total};
    memcpy(to, v, sizeof v);
}
static void flick_look(void) {
    static u32 fbo, texture, pbo[FLICK_PBOS], seen, found;
    if (nx2_vulkan || !window_fbo || !diag_shots) return;  // (with Screenshots only: reading the picture back has the thread wait for the GPU, 7 to 14 ms a picture, found standing there in a crash log)
    if (!fbo) {
        GLint bound = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
        glGenTextures(1, &texture), glBindTexture(GL_TEXTURE_2D, texture), glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, FLICK_W, FLICK_H), glBindTexture(GL_TEXTURE_2D, (u32)bound);
        glGenFramebuffers(1, &fbo), glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        glGenBuffers(FLICK_PBOS, pbo);
        for (int k = 0; k < FLICK_PBOS; k++) glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo[k]), glBufferData(GL_PIXEL_PACK_BUFFER, FLICK_W * FLICK_H * 4, NULL, GL_STREAM_READ);
        for (int k = 0; k < 3; k++) flick_kept[k] = calloc(1, FLICK_W * FLICK_H * 4);
        nx2_log("[flicker] pictures that aren't like the one before nor the one after are looked for\n");
    }
    const u32 at = seen % FLICK_PBOS;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo[at]);
    if (seen >= FLICK_PBOS && flick_kept[0] && flick_kept[1] && flick_kept[2]) {
        const void *got = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, FLICK_W * FLICK_H * 4, GL_MAP_READ_BIT);
        u8 *oldest = flick_kept[0];
        flick_kept[0] = flick_kept[1], flick_kept[1] = flick_kept[2], flick_kept[2] = oldest;
        if (got) memcpy(oldest, got, FLICK_W * FLICK_H * 4);
        glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
        u32 first = 0;
        const u32 parts = seen >= FLICK_PBOS + 2 ? flick_parts(flick_kept[0], flick_kept[1], flick_kept[2], &first) : 0;
        if (parts && found < 80) {
            // (counts of the pictures seen-PBOS-3 to seen-PBOS: each one's own work is the difference to the one before)
            const u64 *c[4];
            for (u32 k = 0; k < 4; k++) c[k] = flick_counts[(seen - FLICK_PBOS - 3 + k) % (FLICK_PBOS + 3)];
            nx2_log("[flicker] picture %u: %u of 108 parts, the first %u across and %u down of 12x9\n", c[2][0], (u64)parts, (u64)(first % 12), (u64)(first / 12));
            for (u32 k = 1; k < 4 && seen >= FLICK_PBOS + 3; k++)
                nx2_log("[flicker]   %s: draws %u of %u, lists %u, texels given %u (%u bytes), textures %u made %u gone, framebuffers %u made %u taken over, buffers %u gone, ring %u pieces, buffers kept %u, rings turned %u, blocks' buffers turned %u, CHANGED SINCE COPIED %u\n",
                        k == 1 ? "before" : k == 2 ? "IT" : "after", c[k][1] - c[k - 1][1], c[k][2] - c[k - 1][2], c[k][3] - c[k - 1][3], c[k][4] - c[k - 1][4], c[k][5] - c[k - 1][5], c[k][6] - c[k - 1][6], c[k][7] - c[k - 1][7], c[k][8] - c[k - 1][8],
                        c[k][9] - c[k - 1][9], c[k][10] - c[k - 1][10], c[k][11] - c[k - 1][11], c[k][12] - c[k - 1][12], c[k][13] - c[k - 1][13], c[k][14] - c[k - 1][14], c[k][15] - c[k - 1][15]);
            if (found < 30) {
                char name[128];
                snprintf(name, sizeof name, nx2_log_at("flick-%02u.rgba"), (unsigned)found);
                FILE *f = fopen(name, "wb");
                for (int k = 0; f && k < 3; k++) fwrite(flick_kept[k], 1, FLICK_W * FLICK_H * 4, f);
                if (f) fclose(f);
            }
            found++;
        }
    }
    flick_count(flick_counts[seen % (FLICK_PBOS + 3)]);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, window_fbo), glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
    glBlitFramebuffer(0, 0, (GLint)window_w, (GLint)window_h, 0, 0, FLICK_W, FLICK_H, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, FLICK_W, FLICK_H, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    seen++;
}
// How long the GPU takes for a picture, and for what in it: a time written by the GPU at each change of target and each step of the GPU's,
// in one picture of every five seconds, read some pictures later; and in every second one of those, at each draw and copy as well, told by
// program. (Screenshots, the crash log or the long log.) Of the programs that take longest the text is kept: <folder>/gpu-<program>-<kind>.txt.
enum { GPU_MARKS = 2000, GPU_ROWS = 160 };
typedef struct {
    u64 took;
    u32 gl, n, first;
    s32 id, fbo;
    u32 op;
} GpuRow;
static u32 gpu_query[GPU_MARKS + 1], gpu_marks, gpu_state, gpu_asked_at, gpu_whole;  // (state 0: none; 1: being marked; 2: waited for)
static struct {
    s32 fbo, id;
    u32 gl, op;
} gpu_at[GPU_MARKS];
static void (*gpu_counter)(GLuint, GLenum);
static void (*gpu_value)(GLuint, GLenum, u64 *);
static void gpu_mark(s32 fbo, s32 id, u32 op) {
    if (gpu_state != 1 || gpu_marks >= GPU_MARKS) return;
    GLint now = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &now);
    gpu_at[gpu_marks].fbo = fbo, gpu_at[gpu_marks].id = id, gpu_at[gpu_marks].gl = op == OP_TARGETS ? 0 : (u32)now, gpu_at[gpu_marks].op = op;
    gpu_counter(gpu_query[gpu_marks++], 0x8E28 /* GL_TIMESTAMP */);
}
// (what a command of the kind does on the GPU that isn't a draw or a step: those are marked where they are made)
static int gpu_worth(u32 op) {
    return op == OP_CLEAR_COLOR || op == OP_CLEAR_DEPTH_STENCIL || op == OP_COPY_TO_TEXTURE || op == OP_COPY_TEXTURE || op == OP_COPY_BUFFER || op == OP_FILL_BUFFER || op == OP_COPY_FROM_TEXTURE || op == OP_CLEAR_TEXTURE ||
           op == OP_DISCARD;
}
static void gpu_text(u32 gl) {
    static u32 kept[24], n_kept;
    for (u32 k = 0; k < n_kept; k++)
        if (kept[k] == gl) return;
    if (!gl || n_kept == 24 || !glIsProgram(gl)) return;
    kept[n_kept++] = gl;
    GLuint sh[4];
    GLsizei n = 0;
    glGetAttachedShaders(gl, 4, &n, sh);
    for (GLsizei k = 0; k < n; k++) {
        GLint kind = 0, len = 0;
        glGetShaderiv(sh[k], GL_SHADER_TYPE, &kind), glGetShaderiv(sh[k], GL_SHADER_SOURCE_LENGTH, &len);
        if (kind == GL_VERTEX_SHADER || len <= 1 || len > 1 << 20) continue;
        char *text = malloc((size_t)len + 1), path[128];
        if (!text) continue;
        glGetShaderSource(sh[k], len, NULL, text);
        snprintf(path, sizeof path, nx2_log_at("gpu-%u-%s.txt"), (unsigned)gl, kind == GL_COMPUTE_SHADER ? "compute" : kind == GL_FRAGMENT_SHADER ? "fragment" : "other");
        FILE *f = fopen(path, "wb");
        if (f) fwrite(text, 1, strlen(text), f), fclose(f);
        free(text);
    }
}
// --- gpu rows begin
// a picture's marks put together: by program (whole), or each by itself; the GPU_ROWS that took longest, the longest first
static u32 gpu_rows(const u64 *at, u32 n, int whole, GpuRow *to) {
    static GpuRow all[GPU_MARKS];
    u32 rows = 0;
    for (u32 k = 0; k < n; k++) {
        const u64 t = at[k + 1] > at[k] ? at[k + 1] - at[k] : 0;
        u32 r = rows;
        if (whole)
            for (r = 0; r < rows && (all[r].gl != gpu_at[k].gl || all[r].fbo != gpu_at[k].fbo || all[r].op != gpu_at[k].op); r++) {}
        if (r == rows) all[rows].took = 0, all[rows].n = 0, all[rows].first = k, all[rows].gl = gpu_at[k].gl, all[rows].id = gpu_at[k].id, all[rows].fbo = gpu_at[k].fbo, all[rows].op = gpu_at[k].op, rows++;
        all[r].took += t, all[r].n++;
    }
    u32 out = 0;
    for (; out < GPU_ROWS; out++) {
        u32 best = rows;
        for (u32 r = 0; r < rows; r++)
            if (all[r].took && (best == rows || all[r].took > all[best].took)) best = r;
        if (best == rows) break;
        to[out] = all[best], all[best].took = 0;
    }
    return out;
}
// --- gpu rows end
// How long the drawing thread is busy with a picture, what it waits for the GPU with it: what a picture takes at the least, whatever the game
// does. (The GPU's own time from a picture's first target to its end was taken for that: as the lists are handed over in two parts, the time
// between those was in it, and the slower a game went the longer it was. Tears of the Kingdom went down to twenty by it.)
static u32 busy_us[4], busy_n;
// --- view begin
// the size the 3D views are drawn at next: down by a twentieth while eight pictures took more than 32 ms each, up by a fiftieth while they took
// less than 27, between seven tenths and all of it
static float view_next(float now, u32 us) {
    static u32 sum, n;
    sum += us < 200000 ? us : 200000;
    if (++n < 8) return now;
    const u32 each = sum / 8;
    sum = n = 0;
    if (each > 32000) now -= 0.05f;
    else if (each < 27000) now += 0.02f;
    return now < 0.7f ? 0.7f : now > 1.0f ? 1.0f : now;
}
// --- view end
static void busy_picture(u64 busy) {
    static u64 was;
    const u64 us = armTicksToNs(busy - was) / 1000;
    was = busy;
    busy_us[busy_n & 3] = us < 1000000 ? (u32)us : 1000000;
    {
        extern volatile float nx2_view_scale __attribute__((weak));
        if (&nx2_view_scale) {
            const float was_ = nx2_view_scale, next_ = view_next(was_, busy_us[busy_n & 3]);
            nx2_view_scale = next_;
            static u32 said_, lowest_ = 100, pictures_;
            if ((u32)(next_ * 100.0f + 0.5f) < lowest_) lowest_ = (u32)(next_ * 100.0f + 0.5f);
            if (++pictures_ % 300 == 0 && said_++ < 60) nx2_log("[view] the size it would be drawn at now: %u hundredths; the least of the last 300 pictures: %u\n", (u64)(next_ * 100.0f + 0.5f), (u64)lowest_), lowest_ = 100;
        }
    }
    __atomic_add_fetch(&busy_n, 1, __ATOMIC_RELEASE);
}
u32 nx2_gpu_us(void) { return __atomic_load_n(&busy_n, __ATOMIC_ACQUIRE) < 8 ? 0 : (busy_us[0] + busy_us[1] + busy_us[2] + busy_us[3]) / 4; }
static void gpu_memory(void) {
    static int done;
    if (done || picture < 60 || !buffer_storage) return;
    done = 1;
    static const char *const head = "#version 320 es\nlayout(local_size_x=64) in;layout(std430,binding=0) buffer B{uint b[];};\n";
    static const char *const body[4] = {"void main(){atomicMax(b[(gl_GlobalInvocationID.x/1600u)&1023u],gl_GlobalInvocationID.x);}\n",
                                        "void main(){uint a=0u;for(uint k=0u;k<16u;k++)a+=b[(gl_GlobalInvocationID.x*7u+k*61u)&16383u];if(a==77u)b[0]=a;}\n",
                                        "void main(){atomicAdd(b[(gl_GlobalInvocationID.x*61u)&16383u],1u);}\n",
                                        "void main(){uint v=uint(gl_LocalInvocationID.x);for(;;){if(subgroupBroadcastFirst(0u)==0u){uint s=subgroupAdd(v);if(subgroupElect())atomicAdd(b[0],s);break;}}}\n"};
    static const char *const what[4] = {"230400 atomics, 1600 to a place, in", "3686400 reads of", "230400 atomics at places apart in", "230400 atomics put together in"};
    static const char *const kind[4] = {"mapped, written by the processor", "of the GPU's own", "mapped for the GPU with its cache", "mapped for the GPU without its cache"};
    static const u32 flag[4] = {GL_MAP_WRITE_BIT | 0xC0, 0, 0, 0};
    extern volatile int nx2_gpu_map_way;
    extern u32 nx2_gpu_maps[2];
    extern u64 nx2_gpu_mapped[2];
    nx2_log("[gpu] mapped for the GPU so far: with its cache %u (%u KB), without %u (%u KB)\n", (u64)nx2_gpu_maps[1], nx2_gpu_mapped[1] >> 10, (u64)nx2_gpu_maps[0], nx2_gpu_mapped[0] >> 10);
    static u8 *nothing;
    const u32 room = 64u << 20;
    if (!nothing) nothing = calloc(1, 65536);
    if (!nothing) return;
    GLint was = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &was);
    for (u32 p = 0; p < 4; p++) {
        const char *text[2] = {p == 3 ? "#version 320 es\n#extension GL_KHR_shader_subgroup_basic : require\n#extension GL_KHR_shader_subgroup_ballot : require\n#extension GL_KHR_shader_subgroup_arithmetic : require\nlayout(local_size_x=64) in;layout(std430,binding=0) buffer B{uint b[];};\n" : head, body[p]};
        const u32 sh = glCreateShader(GL_COMPUTE_SHADER), gl = glCreateProgram();
        glShaderSource(sh, 2, text, NULL), glCompileShader(sh), glAttachShader(gl, sh), glLinkProgram(gl), glDeleteShader(sh);
        GLint ok = 0;
        glGetProgramiv(gl, GL_LINK_STATUS, &ok);
        u64 took[4] = {0};
        for (u32 k = 0; k < 4 && ok; k++) {
            GLuint buf;
            glGenBuffers(1, &buf), glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf);
            nx2_gpu_map_way = k == 2 ? 1 : k == 3 ? 2 : 0;  // (so large that it is memory of its own)
            buffer_storage(GL_SHADER_STORAGE_BUFFER, room, NULL, flag[k]);
            if (!k) glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, room, flag[k] & 0xC3);
            glUseProgram(gl), glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buf);
            glDispatchCompute(1, 1, 1), glFinish();
            nx2_gpu_map_way = 0;
            const u64 t0 = armGetSystemTick();
            glDispatchCompute(3600, 1, 1), glMemoryBarrier(GL_ALL_BARRIER_BITS), glFinish();
            took[k] = armTicksToNs(armGetSystemTick() - t0) / 1000;
            glDeleteBuffers(1, &buf), buffers_gone++;
        }
        for (u32 k = 0; k < 4 && ok; k++) nx2_log("[gpu] %s memory %s: %u us\n", what[p], kind[k], took[k]);
        if (!ok) nx2_log("[gpu] %s memory: the host doesn't take the shader\n", what[p]);
        nx2_gpu_map_way = 0;
        glUseProgram((GLuint)was), glDeleteProgram(gl);
    }
    while (glGetError()) {
    }
}
// How fast the GPU and the processor run just now, every twenty seconds: the same sum each time (a clock that is lowered shows), and how much
// of each core was idle since.
static void speed_look(void) {
    static u64 last;
    static u32 gl, buf, state;
    const u64 now = armGetSystemTick();
    if (picture < 70 || state == 2 || (last && armTicksToNs(now - last) < 8000000000ull)) return;
    GLint was = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &was);
    if (!state) {
        const char *text = "#version 320 es\nlayout(local_size_x=64) in;layout(std430,binding=0) buffer B{uint b[];};\nvoid main(){float x=float(gl_GlobalInvocationID.x);for(int k=0;k<512;k++)x=x*0.99999+0.5;if(x==1.5)b[0]=1u;}\n";
        const u32 sh = glCreateShader(GL_COMPUTE_SHADER);
        gl = glCreateProgram();
        glShaderSource(sh, 1, &text, NULL), glCompileShader(sh), glAttachShader(gl, sh), glLinkProgram(gl), glDeleteShader(sh);
        GLint ok = 0;
        glGetProgramiv(gl, GL_LINK_STATUS, &ok);
        state = ok ? 1 : 2;
        glGenBuffers(1, &buf), glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf), glBufferData(GL_SHADER_STORAGE_BUFFER, 256, NULL, GL_DYNAMIC_DRAW);
    }
    if (state == 1) {
        glUseProgram(gl), glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buf);
        glDispatchCompute(1, 1, 1), glFinish();
        const u64 t0 = armGetSystemTick();
        glDispatchCompute(4096, 1, 1), glFinish();
        const u64 t1 = armGetSystemTick();
        u64 n = 2000000;
        __asm__ volatile("1: subs %0, %0, #1\n\tb.ne 1b" : "+r"(n)::"cc");
        const u64 t2 = armGetSystemTick();
        static u64 idle_was[8];
        u64 idle[8] = {0};
        char cores[96];
        int at = 0;
        for (u32 c = 0; c < 8; c++) {
            if (R_FAILED(svcGetInfo(&idle[c], InfoType_IdleTickCount, INVALID_HANDLE, c))) continue;
            if (last && at < 80) at += snprintf(cores + at, sizeof cores - (size_t)at, " %u: %u%%;", (unsigned)c, (unsigned)((idle[c] - idle_was[c]) * 100 / (now - last)));
            idle_was[c] = idle[c];
        }
        cores[at] = 0;
        nx2_log("[speed] the GPU's sum took %u us (512 multiply-adds, 262144 times), the processor's %u us for two million steps; idle of each core since:%s\n", armTicksToNs(t1 - t0) / 1000, armTicksToNs(t2 - t1) / 1000, at ? cores : " (not told)");
        glUseProgram((GLuint)was);
    }
    last = armGetSystemTick();
}
#include "gpubench.h"
static void gpu_end(void) {
    static u64 last;
    static int tried;
    extern int nx2_log_waits(void);
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
    extern int nx2_api_on;
    const int api = nx2_api_on;
#else
    const int api = 0;
#endif
    if (nx2_vulkan || !(diag_shots || nx2_debug || nx2_log_waits() || api)) return;
    if (!tried) {
        tried = 1;
        gpu_counter = (void (*)(GLuint, GLenum))eglGetProcAddress("glQueryCounterEXT");
        gpu_value = (void (*)(GLuint, GLenum, u64 *))eglGetProcAddress("glGetQueryObjectui64vEXT");
        if (gpu_counter && gpu_value) glGenQueries(GPU_MARKS + 1, gpu_query);
        else gpu_counter = NULL;
    }
    if (!gpu_counter) return;
    if (nx2_log_waits()) gpu_memory(), speed_look();
    if (api) bench_look(), speed_look();
    if (gpu_state == 1) {
        gpu_counter(gpu_query[gpu_marks], 0x8E28);
        gpu_state = 2, gpu_asked_at = picture;
        return;
    }
    if (gpu_state == 2 && picture - gpu_asked_at > 5) {
        static u64 at[GPU_MARKS + 1];
        static GpuRow row[GPU_ROWS];
        for (u32 k = 0; k <= gpu_marks; k++) gpu_value(gpu_query[k], GL_QUERY_RESULT, &at[k]);
        const u32 rows = gpu_rows(at, gpu_marks, (int)gpu_whole, row);
        if (gpu_marks) nx2_log("[gpu] picture %u: %u us by the GPU, from its first target to its end; %u %s\n", (u64)gpu_asked_at, (at[gpu_marks] - at[0]) / 1000, (u64)gpu_marks, gpu_whole ? "draws, steps and copies, by program and target" : "targets and steps in turn");
        for (u32 r = 0; r < rows && (r < 14 || api) && (row[r].took > 100000 || (api && row[r].took > 4000)); r++) {
            const s32 f = row[r].fbo;
            const u32 ti = f >= 0 && (u32)f < fbo_count ? (fbos[f].n ? fbos[f].color[0] : fbos[f].depth) : NO_TEXTURE;
            const Texture *t = ti != NO_TEXTURE ? &textures[ti] : NULL;
            nx2_log("[gpu]   %u us: %u of kind %u (the first the %uth), program %d (OpenGL's %u), %s%dx%d, format %d, %u colors\n", row[r].took / 1000, (u64)row[r].n, (u64)row[r].op, (u64)row[r].first + 1, (s64)row[r].id, (u64)row[r].gl,
                    f < 0 ? "the window, " : f >= 0 && (u32)f < fbo_count && !fbos[f].n ? "depth alone, " : "", (s64)(t ? t->w : 0), (s64)(t ? t->h : 0), (s64)(t ? t->format : 0), (u64)(f >= 0 && (u32)f < fbo_count ? fbos[f].n : 1));
            if (gpu_whole && r < 4 && row[r].took > 4000000) gpu_text(row[r].gl);
        }
        gpu_state = 0;
    }
    if (!gpu_state && armTicksToNs(armGetSystemTick() - last) > 5000000000ull) last = armGetSystemTick(), gpu_marks = 0, gpu_whole = !gpu_whole, gpu_state = 1;
}
static void window_show(void) {
    if (!origin_upper || !window_fbo) return;
    GLint was = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &was);
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, window_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    s32 cx = window_crop[0], cy = window_crop[1], cw = window_crop[2], ch = window_crop[3];
    if (cx < 0 || cy < 0 || cw <= 0 || ch <= 0 || cx + cw > (s32)window_w || cy + ch > (s32)window_h) cx = cy = 0, cw = (s32)window_w, ch = (s32)window_h;
    if (nx2_vulkan) glBlitFramebuffer(cx, cy, cx + cw, cy + ch, 0, 0, gl_w ? gl_w : (GLint)window_w, gl_h ? gl_h : (GLint)window_h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    else glBlitFramebuffer(cx, cy, cx + cw, cy + ch, 0, gl_h ? gl_h : (GLint)window_h, gl_w ? gl_w : (GLint)window_w, 0, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    flick_look();
    // (The picture as it is shown, kept on the card every five seconds, a quarter as wide and as high: <folder>/shot-NN.rgba,
    // 480x270 texels of four bytes, forty at most. What is wrong with a picture is then seen on a PC, not told of; 2026-11-27.)
    {
        static u32 shot_fbo, shot_texture, shots;
        static u64 shot_at;
        static u8 texels[480 * 270 * 4];
        const u64 now = armGetSystemTick();
        // (Only with the frame capture chosen for the game, the launcher's setting or framego in <folder>/try: each picture
        // kept stops the game for a moment, the framebuffers kept twice stop it for seconds, and the picture's commands
        // written to the log after them for longer still. With nothing asked for, they were "random freezes"; 2026-11-28.)
        if (!nx2_vulkan && (diag_shots || diag_dumps) && shots < 40 && (!shot_at || armTicksToNs(now - shot_at) > 5000000000ull)) {
            shot_at = now;
            if (!shot_fbo) {
                glGenTextures(1, &shot_texture);
                glBindTexture(GL_TEXTURE_2D, shot_texture);
                glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 480, 270);
                glGenFramebuffers(1, &shot_fbo);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, shot_fbo);
                glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, shot_texture, 0);
            }
            while (glGetError()) {
            }
            glBindFramebuffer(GL_READ_FRAMEBUFFER, window_fbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, shot_fbo);
            glBlitFramebuffer(0, 0, (GLint)window_w, (GLint)window_h, 0, 0, 480, 270, GL_COLOR_BUFFER_BIT, GL_LINEAR);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, shot_fbo);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(0, 0, 480, 270, GL_RGBA, GL_UNSIGNED_BYTE, texels);
            const u32 error = glGetError();
            char name[128];
            snprintf(name, sizeof name, nx2_log_at("shot-%02u.rgba"), (unsigned)shots);
            FILE *f = error || !diag_shots ? NULL : fopen(name, "wb");
            if (f) fwrite(texels, 1, sizeof texels, f), fclose(f);
            if (diag_shots) nx2_log("[nvn] picture %u kept as %s%s (OpenGL's error %x)\n", (u64)picture, name, f ? "" : ": NOT written", (u64)error);
            shots++;
            // (And, twice, in a picture of many draws: each color of each large framebuffer that picture drew to, the same way,
            // <folder>/part-D-fFFF-cC.rgba. Where a picture goes wrong on its way to the window is seen so.)
            static u32 drawn_before, shown_before, dumps;
            const u32 drawn = n_draws - drawn_before, shown = picture - shown_before;
            shown_before = picture;
            if (diag_dumps && shown && drawn / shown > 300 && dumps < 2) {
                u32 files = 0;
                for (u32 k = 0; k < fbo_count && files < 60; k++) {
                    if (fbo_asked_at[k] + 3 < picture + 1 || !fbos[k].fbo) continue;
                    for (u32 c = 0; c < fbos[k].n && c < 8 && files < 60; c++) {
                        if (fbos[k].color[c] == NO_TEXTURE) continue;
                        const Texture *t = &textures[fbos[k].color[c]];
                        if (t->w < 480 || t->gl_target != GL_TEXTURE_2D) continue;
                        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbos[k].fbo);
                        glReadBuffer(GL_COLOR_ATTACHMENT0 + c);
                        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, shot_fbo);
                        glBlitFramebuffer(0, 0, (GLint)t->w, (GLint)t->h, 0, 0, 480, 270, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                        glReadBuffer(GL_COLOR_ATTACHMENT0);
                        glBindFramebuffer(GL_READ_FRAMEBUFFER, shot_fbo);
                        glReadPixels(0, 0, 480, 270, GL_RGBA, GL_UNSIGNED_BYTE, texels);
                        const u32 e = glGetError();
                        snprintf(name, sizeof name, nx2_log_at("part-%u-f%03u-c%u.rgba"), (unsigned)dumps, (unsigned)k, (unsigned)c);
                        FILE *g = e ? NULL : fopen(name, "wb");
                        if (g) fwrite(texels, 1, sizeof texels, g), fclose(g);
                        nx2_log("[nvn]   framebuffer %u, color %u: texture %u (%dx%d, format %d)%s (OpenGL's error %x)\n", (u64)k, (u64)c, (u64)fbos[k].color[c], (s64)t->w, (s64)t->h, (s64)t->format, g ? ", kept" : ": NOT kept", (u64)e);
                        files++;
                    }
                }
                dumps++;
                // (a picture's commands were written to the log after the second, unasked: only on ZL and ZR now, with the setting)
            }
            drawn_before = n_draws;
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, (u32)was);
    if (scissor) glEnable(GL_SCISSOR_TEST);
}

// what a vertex attribute's NVN format is, to OpenGL: how many components, their type, whether they are scaled to 0..1
// (*whole: 0 when the shader is given it as a float, 1 as an unsigned whole number, 2 as a signed one)
static int attrib_format(u32 f, GLint *n, u32 *type, GLboolean *norm, int *whole) {
    // NVN's formats 1 to 48 are twelve kinds, of one to four parts: R8, R8SN, R8UI, R8I, R16F, R16, R16SN, R16UI, R16I, R32F, R32UI, R32I
    static const struct {
        u32 type;
        u8 norm, whole;
    } kinds[12] = {{GL_UNSIGNED_BYTE, 1, 0}, {GL_BYTE, 1, 0}, {GL_UNSIGNED_BYTE, 0, 1}, {GL_BYTE, 0, 2}, {GL_HALF_FLOAT, 0, 0}, {GL_UNSIGNED_SHORT, 1, 0},
                   {GL_SHORT, 1, 0}, {GL_UNSIGNED_SHORT, 0, 1}, {GL_SHORT, 0, 2}, {GL_FLOAT, 0, 0}, {GL_UNSIGNED_INT, 0, 1}, {GL_INT, 0, 2}};
    *norm = GL_FALSE, *whole = 0;
    // (61 RGB10A2, 62 the same as whole numbers, 105 its signed kind, 107 and 108 those two as plain numbers; 81 to 104 are whole
    // numbers given to the shader as floats of the same worth: six kinds, of one to four parts)
    if (f == 61 || f == 62 || f == 105 || f == 107 || f == 108) {
        *n = 4, *type = f == 105 || f == 108 ? GL_INT_2_10_10_10_REV : GL_UNSIGNED_INT_2_10_10_10_REV, *norm = f == 61 || f == 105, *whole = f == 62;
        return 1;
    }
    if (f >= 81 && f <= 104) {
        static const u32 types[6] = {GL_UNSIGNED_BYTE, GL_BYTE, GL_UNSIGNED_SHORT, GL_SHORT, GL_UNSIGNED_INT, GL_INT};
        *n = (GLint)((f - 81) / 6 + 1), *type = types[(f - 81) % 6];
        return 1;
    }
    if (f < 1 || f > 48) return 0;
    *n = (GLint)((f - 1) / 12 + 1), *type = kinds[(f - 1) % 12].type, *norm = kinds[(f - 1) % 12].norm, *whole = kinds[(f - 1) % 12].whole;
    return 1;
}
// Which of a draw's attributes are whole numbers, for the program about to be built from its translation: a translated shader has
// every attribute a vec4 whose bits it takes, and one of whole numbers (the bones a vertex hangs from) has to be declared so.
// A game's models with bones had theirs left out as a format not known: the shader read 1.0's bits as a bone's
// number, far past the end of the table of bones, and the GPU's work failed ("completion join failed"; 2026-11-24).
static void whole_of(const u32 *attrib, u32 count) {
    for (u32 k = 0; k < 16; k++) {
        GLint parts;
        u32 type;
        GLboolean norm;
        int whole = 0;
        if (k < count && (attrib[k] & 255)) attrib_format(attrib[k] & 255, &parts, &type, &norm, &whole);
        build_whole[k] = (u8)whole;
    }
}
// (frame=N: what a draw goes by, as OpenGL has it: the attributes' formats, blending, depth, the faces culled, the viewport)
static void frame_draw(const u32 *attrib, u32 count) {
    char line[200];
    int at = 0;
    for (u32 k = 0; k < count && k < 16 && at < 180; k++)
        if (attrib[k] & 255) at += snprintf(line + at, sizeof line - (size_t)at, " %u:%u/%u+%u", k, attrib[k] & 255, attrib[k] >> 8 & 15, attrib[k] >> 13 & 0xFFFF);
    line[at] = 0;
    GLint v[4] = {0}, src = 0, dst = 0, srca = 0, dsta = 0, eq = 0, func = 0, face = 0, front = 0;
    GLboolean write = 0, mask[4] = {0};
    glGetIntegerv(GL_VIEWPORT, v), glGetIntegerv(GL_BLEND_SRC_RGB, &src), glGetIntegerv(GL_BLEND_DST_RGB, &dst), glGetIntegerv(GL_BLEND_SRC_ALPHA, &srca);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &dsta), glGetIntegerv(GL_BLEND_EQUATION_RGB, &eq), glGetIntegerv(GL_DEPTH_FUNC, &func);
    glGetIntegerv(GL_CULL_FACE_MODE, &face), glGetIntegerv(GL_FRONT_FACE, &front), glGetBooleanv(GL_DEPTH_WRITEMASK, &write), glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    nx2_log("[frame]   attributes (format/stream+offset):%s\n", line);
    nx2_log("[frame]   viewport %d,%d %dx%d; blending %u (%x %x, %x %x; %x); depth test %u (%x) write %u; cull %u (%x), front %x; scissor %u; mask %u%u%u%u\n", (s64)v[0],
            (s64)v[1], (s64)v[2], (s64)v[3], (u64)glIsEnabled(GL_BLEND), (u64)src, (u64)dst, (u64)srca, (u64)dsta, (u64)eq, (u64)glIsEnabled(GL_DEPTH_TEST), (u64)func,
            (u64)write, (u64)glIsEnabled(GL_CULL_FACE), (u64)face, (u64)front, (u64)glIsEnabled(GL_SCISSOR_TEST), (u64)mask[0], (u64)mask[1], (u64)mask[2], (u64)mask[3]);
}
// (frame=N: the color at one place of what is being drawn to, read back after a draw or a clear: pixel=X,Y names the place, as
// of a picture 1920 wide and 1080 high counted from the first row kept; the middle when not given. What a draw leaves is seen so.)
static int try_pixel[2] = {960, 540};
// --- conditions begin
// Drawing on a condition (nvnCommandBufferSetRenderEnableConditional): two reports of 16 bytes lie one after the other, and what
// follows is drawn where the first eight bytes of them are equal (mode 0) or aren't (mode 1), as the GPU finds them when it comes to
// the command. It was taken as yes: a game whose targets are each cleared "if need be", the two kept equal where there is none, had
// its picture cleared every time it went back to it, and all of it was black (Animal Crossing, 2026-11-29).
// The reports a condition is made of are written in the commands' order; others as they are recorded, as they were.
#define REPORT_COUNT 0x100000ull  // what is told of a count: nothing is counted here, so a condition on one is taken as yes
#define CONDITIONS 4096
static u64 condition_at[CONDITIONS];
static void condition_note(u64 at) {
    for (u32 k = (u32)((at >> 4) * 0x9E3779B1u) % CONDITIONS, n = 0; n < 64; n++, k = (k + 1) % CONDITIONS) {
        u64 was = __atomic_load_n(&condition_at[k], __ATOMIC_RELAXED);
        if (was == at) return;
        if (!was && __atomic_compare_exchange_n(&condition_at[k], &was, at, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return;
        if (was == at) return;
    }
}
static int condition_noted(u64 at) {
    for (u32 k = (u32)((at >> 4) * 0x9E3779B1u) % CONDITIONS, n = 0; n < 64; n++, k = (k + 1) % CONDITIONS) {
        const u64 was = __atomic_load_n(&condition_at[k], __ATOMIC_RELAXED);
        if (was == at) return 1;
        if (!was) return 0;
    }
    return 0;
}
static int condition_holds(u32 mode, u64 at) {
    if (try_nocondition || mode > 1 || !at || !pool_holds((const void *)at, 32)) return 1;
    u64 two[4];
    memcpy(two, (const void *)at, 32);
    if (two[0] == REPORT_COUNT || two[2] == REPORT_COUNT) return 1;
    return (two[0] == two[2]) == (mode == 0);
}
// (what is reported of a counter: 0 and 16 are times (NVN_COUNTER_TYPE_TIMESTAMP and _TOP): the time is in the report's second eight
// bytes, and its first hold nothing, zero. A game tells so that a target has been cleared. Of 0 the first eight are told as the
// time too, as games have had it, but where a condition is made of it: report_run. Of the others a count.)
static u64 report_value(u32 counter, u64 at) { return counter == 0 ? at : counter == 16 ? 0 : REPORT_COUNT; }
static void report_run(u64 address, u64 value, u64 at) {
    if (!condition_noted(address) || !pool_holds((const void *)address, 16)) return;
    const u64 answer[2] = {value == at ? 0 : value, at};
    memcpy((void *)address, answer, 16);
}
// --- conditions end
// Transform feedback: the buffers the game names for a vertex shader's outputs to be kept in, and whether it is on. A draw made
// while it is on, with a program that has outputs to keep (build_translated), has them written to buffers of the host's and
// copied from there into the game's memory, where its later draws take their vertices from. Nothing is drawn by such a draw.
// (One draw at a time, each waited for: slow, and right first.)
static struct {
    u8 *ptr;
    u64 size;
    u32 gl, room, done;  // the host's buffer, how large it is, and how many bytes this turn of feedback has written so far
} xfb[4];
static int xfb_on;
static u32 xfb_query, xfb_passes;
// (before the draw: 1 when its outputs are being kept)
static int xfb_before(const Program *p, u32 mode) {
    if (!xfb_on || !p || !p->nxfb || nx2_vulkan) return 0;
    for (u32 k = 0; k < p->nxfb; k++) {
        if (!xfb[k].ptr || xfb[k].size <= xfb[k].done || !pool_holds(xfb[k].ptr, xfb[k].size)) return 0;
        if (!xfb[k].gl) glGenBuffers(1, &xfb[k].gl);
        glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, xfb[k].gl);
        if (xfb[k].room < xfb[k].size) {
            xfb[k].room = (u32)((xfb[k].size + 0xFFFF) & ~0xFFFFull);
            glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, (GLsizeiptr)xfb[k].room, NULL, GL_DYNAMIC_READ);
        }
        glBindBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, k, xfb[k].gl, (GLintptr)xfb[k].done, (GLsizeiptr)((xfb[k].size - xfb[k].done) & ~3ull));
    }
    if (!xfb_query) glGenQueries(1, &xfb_query);
    glEnable(GL_RASTERIZER_DISCARD);
    glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, xfb_query);
    glBeginTransformFeedback(mode);
    return 1;
}
// (after it: what was written is copied to the game's memory)
static void xfb_after(const Program *p, u32 mode) {
    glEndTransformFeedback();
    glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
    glDisable(GL_RASTERIZER_DISCARD);
    GLuint made = 0;
    glGetQueryObjectuiv(xfb_query, GL_QUERY_RESULT, &made);
    const u32 vertices = made * (mode == GL_POINTS ? 1u : mode == GL_LINES ? 2u : 3u);
    const u32 error = glGetError();
    for (u32 k = 0; k < p->nxfb; k++) {
        u64 bytes = (u64)vertices * p->xfb_bytes[k];
        if (bytes > xfb[k].size - xfb[k].done) bytes = xfb[k].size - xfb[k].done;
        if (bytes) {
            glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, xfb[k].gl);
            const void *from = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, (GLintptr)xfb[k].done, (GLsizeiptr)bytes, GL_MAP_READ_BIT);
            if (from) memcpy(xfb[k].ptr + xfb[k].done, from, bytes), glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
        }
        if (xfb_passes < 6)
            nx2_log("[nvn] a vertex shader's output %u is kept (transform feedback): %u vertices, %u bytes to %p (the game's buffer of %u bytes, from byte %u); it begins %x %x %x %x; OpenGL's error %x\n",
                    (u64)k, (u64)vertices, bytes, (u64)xfb[k].ptr, xfb[k].size, (u64)xfb[k].done, (u64)(bytes >= 16 ? ((const u32 *)(xfb[k].ptr + xfb[k].done))[0] : 0),
                    (u64)(bytes >= 16 ? ((const u32 *)(xfb[k].ptr + xfb[k].done))[1] : 0), (u64)(bytes >= 16 ? ((const u32 *)(xfb[k].ptr + xfb[k].done))[2] : 0),
                    (u64)(bytes >= 16 ? ((const u32 *)(xfb[k].ptr + xfb[k].done))[3] : 0), (u64)error);
        xfb[k].done += (u32)bytes;
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, k, 0);
    }
    xfb_passes++;
}
// In the one picture whose commands are written to the log: what the scene's framebuffer of several colors holds, kept every few
// draws as <folder>/step-NNN.rgba (its color 1, 480x270; NNN the draw's number among that framebuffer's in the picture), so that the
// draw which puts something wrong into it can be found between two of them. 24 at most.
static void step_keep(int index) {
    static u32 fbo, texture, kept, nth;
    static int of = -2;
    static u8 texels[480 * 270 * 4];
    if (index < 0 || (u32)index >= fbo_count || fbos[index].n < 4 || !fbos[index].fbo || fbos[index].color[1] == NO_TEXTURE) return;
    const Texture *t = &textures[fbos[index].color[1]];
    if (t->w < 480 || t->gl_target != GL_TEXTURE_2D) return;
    if (of != index) of = index, nth = 0;
    nth++;
    if (kept >= 24 || (nth % 9 != 0 && nth != 1)) return;
    GLint was_read = 0, was_draw = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &was_read);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &was_draw);
    const GLboolean cut = glIsEnabled(GL_SCISSOR_TEST);
    if (!fbo) {
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 480, 270);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    }
    while (glGetError()) {
    }
    if (cut) glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbos[index].fbo);
    glReadBuffer(GL_COLOR_ATTACHMENT1);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
    glBlitFramebuffer(0, 0, (GLint)t->w, (GLint)t->h, 0, 0, 480, 270, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, 480, 270, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    const u32 e = glGetError();
    char name[128];
    snprintf(name, sizeof name, nx2_log_at("step-%03u.rgba"), (unsigned)nth);
    FILE *g = e ? NULL : fopen(name, "wb");
    if (g) fwrite(texels, 1, sizeof texels, g), fclose(g);
    nx2_log("[frame]   the scene after draw %u into framebuffer %d is kept as %s%s (OpenGL's error %x)\n", (u64)nth, (s64)index, name, g ? "" : ": NOT written", (u64)e);
    kept++;
    if (cut) glEnable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (u32)was_read);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (u32)was_draw);
}
// Where a captured picture's draw changed what it draws into, and from which colors to which: the target read small, before and after.
static void frame_changed(void) {
    enum { W = 160, H = 90 };
    static float texels[2][W * H * 4];
    static u32 fbo, texture, at, of = ~0u;
    GLint was_read = 0, was_draw = 0, v[4];
    if (nx2_vulkan) return;
    glGetIntegerv(GL_VIEWPORT, v);
    if (v[2] < 960) return;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &was_read), glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &was_draw);
    GLint bound = 0, pack = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound), glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
    const GLboolean cut = glIsEnabled(GL_SCISSOR_TEST), thrown = glIsEnabled(GL_RASTERIZER_DISCARD);
    glDisable(GL_SCISSOR_TEST), glDisable(GL_RASTERIZER_DISCARD);
    if (!fbo) {
        glGenTextures(1, &texture), glBindTexture(GL_TEXTURE_2D, texture), glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA16F, W, H), glBindTexture(GL_TEXTURE_2D, (u32)bound);
        glGenFramebuffers(1, &fbo), glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    }
    while (glGetError()) {
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
    glBlitFramebuffer(v[0], v[1], v[0] + v[2], v[1] + v[3], 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo), glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    at ^= 1;
    glReadPixels(0, 0, W, H, GL_RGBA, GL_FLOAT, texels[at]);
    const u32 error = glGetError();
    glBindBuffer(GL_PIXEL_PACK_BUFFER, (u32)pack), glBindFramebuffer(GL_READ_FRAMEBUFFER, (u32)was_read), glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (u32)was_draw);
    if (cut) glEnable(GL_SCISSOR_TEST);
    if (thrown) glEnable(GL_RASTERIZER_DISCARD);
    if (!error && of == (u32)was_read) {
        const float *a = texels[at ^ 1], *b = texels[at];
        u32 n = 0, x0 = W, x1 = 0, y0 = H, y1 = 0;
        double from[3] = {0, 0, 0}, to[3] = {0, 0, 0};
        for (u32 k = 0; k < W * H; k++, a += 4, b += 4) {
            if (a[0] == b[0] && a[1] == b[1] && a[2] == b[2]) continue;
            const u32 x = k % W, y = k / W;
            n++, x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
            for (int c = 0; c < 3; c++) from[c] += a[c], to[c] += b[c];
        }
        if (n)
            nx2_log("[frame]   it changed %u of 14400 places, across %u to %u and down %u to %u of 160x90: from %d %d %d to %d %d %d (thousandths)\n", (u64)n, (u64)x0, (u64)x1, (u64)y0, (u64)y1, (s64)(from[0] / n * 1000),
                    (s64)(from[1] / n * 1000), (s64)(from[2] / n * 1000), (s64)(to[0] / n * 1000), (s64)(to[1] / n * 1000), (s64)(to[2] / n * 1000));
    }
    of = error ? ~0u : (u32)was_read;
}
static void frame_pixel(const char *after, int colors) {
    if (colors <= 0) return;
    frame_changed();
    GLint v[4] = {0};
    glGetIntegerv(GL_VIEWPORT, v);
    const GLint x = v[0] + try_pixel[0] * v[2] / 1920, y = v[1] + try_pixel[1] * v[3] / 1080;
    char line[240];
    int at = 0;
    for (int k = 0; k < colors && k < 8 && at < 200; k++) {  // (each of the colors drawn to at once)
        GLint kind = 0;
        if (colors > 1) glReadBuffer(GL_COLOR_ATTACHMENT0 + (u32)k);
        glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_TYPE, &kind);
        if (kind == GL_FLOAT || kind == GL_HALF_FLOAT || kind == GL_UNSIGNED_INT_10F_11F_11F_REV) {
            float c[4] = {0};
            glReadPixels(x, y, 1, 1, GL_RGBA, GL_FLOAT, c);
            at += snprintf(line + at, sizeof line - (size_t)at, " [%d %d %d %d]", (int)(c[0] * 1000), (int)(c[1] * 1000), (int)(c[2] * 1000), (int)(c[3] * 1000));
        } else {
            u8 c[4] = {0};
            glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, c);
            at += snprintf(line + at, sizeof line - (size_t)at, " (%u %u %u %u)", c[0], c[1], c[2], c[3]);
        }
    }
    if (colors > 1) glReadBuffer(GL_COLOR_ATTACHMENT0);
    // (and of the first color, at 45 places spread over the viewport: how many aren't all zero, which says whether anything is there)
    int lit = 0;
    for (int gy = 0; try_grid && gy < 5; gy++)
        for (int gx = 0; gx < 9; gx++) {
            u32 c[4] = {0};
            glReadPixels(v[0] + (2 * gx + 1) * v[2] / 18, v[1] + (2 * gy + 1) * v[3] / 10, 1, 1, GL_RGBA, GL_FLOAT, c);
            if (glGetError()) glReadPixels(v[0] + (2 * gx + 1) * v[2] / 18, v[1] + (2 * gy + 1) * v[3] / 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, c);
            lit += (c[0] | c[1] | c[2]) != 0;
        }
    GLint box[4] = {0};
    glGetIntegerv(GL_SCISSOR_BOX, box);
    while (glGetError()) {}
    nx2_log("[frame]   %s, at %d,%d:%s   ([..] thousandths, (..) of 255); lit %d of 45; scissor %d,%d %dx%d\n", after, (s64)x, (s64)y, line, (s64)lit, (s64)box[0], (s64)box[1],
            (s64)box[2], (s64)box[3]);
}
static u32 blend_factor(u32 f) {
    static const u32 to[20] = {GL_ONE, GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA,
                               GL_ONE_MINUS_DST_ALPHA, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA_SATURATE, GL_ONE, GL_ONE, GL_ONE, GL_ONE,
                               0x88F9, 0x88FA, 0x8589, 0x88FB};  // (16 on: the shader's second color. They were taken for the constant ones, which are 0x61 on and were taken for one.)
    static const u32 constant[4] = {GL_CONSTANT_COLOR, GL_ONE_MINUS_CONSTANT_COLOR, GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA};
    if (f >= 0x61 && f <= 0x64) return constant[f - 0x61];
    return f < 20 ? to[f] : GL_ONE;
}
static u32 stencil_op(u32 o) {
    static const u32 to[9] = {GL_KEEP, GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP};
    return o < 9 ? to[o] : GL_KEEP;
}
static u32 gl_face(u32 f) { return f == 1 ? GL_FRONT : f == 2 ? GL_BACK : GL_FRONT_AND_BACK; }

#define QUADS 16384
static u32 quad_index[QUADS * 6];

// ---------------------------------------------------------------- compute shaders
// A game's compute shaders, translated on a PC (tools/compute.py) and kept in <folder>/shaders-compute.bin: "NX2K", a version,
// how many, a zero; a row of 24 bytes for each (the shader's number, where its text is, how long); the texts. A text begins
// with lines saying what it reads and writes ("//nx2 group", "//nx2 cbuf N", "//nx2 ssbo B OFFSET W", "//nx2 tex WORD").
static u8 *compute_pack;
static u32 compute_count;
static const char *compute_text(u64 key) {
    static int tried;
    if (!tried) {
        tried = 1;
        FILE *f = fopen(nx2_at("shaders-compute.bin"), "rb");
        long size = 0;
        if (f && !fseek(f, 0, SEEK_END)) size = ftell(f);
        if (f && size >= 16 && size < (64l << 20) && !fseek(f, 0, SEEK_SET)) {
            compute_pack = malloc((size_t)size + 1);
            if (compute_pack && fread(compute_pack, 1, (size_t)size, f) == (size_t)size) {
                u32 head[4];
                memcpy(head, compute_pack, 16);
                compute_pack[size] = 0;
                if (head[0] == 0x4B32584E && head[1] == 1 && 16 + 24ull * head[2] <= (u64)size) compute_count = head[2];
            }
        }
        if (f) fclose(f);
        const char *ext = (const char *)glGetString(GL_EXTENSIONS);
        nx2_log("[nvn] the translated compute shaders (<folder>/shaders-compute.bin): %u; the host's OpenGL %s what a group's threads tell one another (GL_KHR_shader_subgroup)\n",
                (u64)compute_count, ext && strstr(ext, "GL_KHR_shader_subgroup") ? "has" : "has NOT");
    }
    for (u32 k = 0; k < compute_count; k++) {
        u64 row[2];
        memcpy(row, compute_pack + 16 + 24 * k, 16);
        if (row[0] == key) return (const char *)compute_pack + row[1];
    }
    const PackEntry *made = added_find(key, ~0ull);
    if (made) return added[(u32)(((const u8 *)made - (const u8 *)added) / sizeof *added)].text;
    return NULL;
}
// How the host's OpenGL groups a compute shader's threads, asked once by running one: a game's compute shaders have their
// threads, 32 to a group as on its console, count one another to say where each writes. Were the host to run each thread as a
// group of its own (which it may), every thread would find itself the first and write over the others. Said in the log.
static void subgroup_probe(void) {
    static const char text[] =
        "#version 320 es\n"
        "#extension GL_KHR_shader_subgroup_basic : require\n"
        "#extension GL_KHR_shader_subgroup_ballot : require\n"
        "precision highp float;\nprecision highp int;\n"
        "layout(local_size_x=64,local_size_y=1,local_size_z=1) in;\n"
        "layout(std430,binding=0) buffer probe_b{uint v[];};\n"
        "void main(){\n"
        "uint i=gl_LocalInvocationID.x*4u;\n"
        "v[i]=gl_SubgroupSize;v[i+1u]=gl_SubgroupInvocationID;v[i+2u]=subgroupBallot(true).x;v[i+3u]=gl_SubgroupLtMask.x;\n"
        "}\n";
    const u32 shader = compile(GL_COMPUTE_SHADER, text, -1);
    if (!shader) {
        nx2_log("[nvn] how the host groups a compute shader's threads couldn't be asked: the asking shader didn't compile\n");
        return;
    }
    const u32 gl = glCreateProgram();
    glAttachShader(gl, shader);
    glLinkProgram(gl);
    GLint ok = 0;
    glGetProgramiv(gl, GL_LINK_STATUS, &ok);
    glDeleteShader(shader);
    u32 buffer = 0;
    static u32 zero[256];
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof zero, zero, GL_DYNAMIC_COPY);
    if (ok) {
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
        glUseProgram(gl);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_ALL_BARRIER_BITS);
        const u32 *got = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof zero, GL_MAP_READ_BIT);
        if (got) {
            u32 most = 0;
            for (u32 k = 0; k < 64; k++)
                if (got[k * 4 + 1] > most) most = got[k * 4 + 1];
            nx2_log("[nvn] the host's groups of a compute shader's threads: %u to a group (the largest number of a thread in its group: %u). "
                    "Thread 0: number %u, the running ones %x, those before it %x; thread 1: %u, %x, %x; thread 33: %u, %x, %x; thread 63: %u, %x, %x\n",
                    (u64)got[0], (u64)most, (u64)got[1], (u64)got[2], (u64)got[3], (u64)got[5], (u64)got[6], (u64)got[7], (u64)got[33 * 4 + 1], (u64)got[33 * 4 + 2],
                    (u64)got[33 * 4 + 3], (u64)got[63 * 4 + 1], (u64)got[63 * 4 + 2], (u64)got[63 * 4 + 3]);
            glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
        }
    } else nx2_log("[nvn] how the host groups a compute shader's threads couldn't be asked: the asking program didn't link\n");
    glDeleteBuffers(1, &buffer);
    glDeleteProgram(gl);
}
// A program of a compute shader, built: 1 built, -1 not to be had.
static void compute_build(Program *p, int id) {
    for (const KnownStep *n = known_steps; n; n = n->next)
        if (n->p.lone_key == p->lone_key) {
            p->cgl = n->p.cgl, p->cn_cbuf = n->p.cn_cbuf, p->cn_ssbo = n->p.cn_ssbo, p->cn_tex = n->p.cn_tex;
            memcpy(p->c_cbuf, n->p.c_cbuf, sizeof p->c_cbuf), memcpy(p->c_ssbo, n->p.c_ssbo, sizeof p->c_ssbo), memcpy(p->c_tex, n->p.c_tex, sizeof p->c_tex);
            p->cstate = 1;
            return;
        }
    p->cstate = -1;
    const char *text = compute_text(p->lone_key);
    if (!text) {
        SAY(12, "[nvn] program %d's compute shader (%x) has no translation in <folder>/shaders-compute.bin: its dispatches aren't done\n", (s64)id, p->lone_key);
        return;
    }
    const u32 shader = compile(GL_COMPUTE_SHADER, text, id);
    if (!shader) return;
    const u32 gl = glCreateProgram();
    glAttachShader(gl, shader);
    glLinkProgram(gl);
    GLint ok = 0;
    glGetProgramiv(gl, GL_LINK_STATUS, &ok);
    glDeleteShader(shader);
    if (!ok) {
        static char info[600];
        glGetProgramInfoLog(gl, sizeof info - 1, NULL, info);
        SAY(8, "[nvn] program %d's compute shader doesn't link: %s\n", (s64)id, info);
        glDeleteProgram(gl);
        return;
    }
    p->cgl = gl, p->cn_cbuf = p->cn_ssbo = p->cn_tex = 0;
    // (the lines of its head: they end at the first line that isn't one)
    for (const char *at = strstr(text, "//nx2 "); at && at - text < 4096; at = strstr(at + 1, "//nx2 ")) {
        unsigned a = 0, b = 0, c = 0;
        if (sscanf(at, "//nx2 cbuf %u", &a) == 1 && a < 18 && p->cn_cbuf < 8) p->c_cbuf[p->cn_cbuf++] = (u8)a;
        else if (sscanf(at, "//nx2 ssbo %u %u %u", &a, &b, &c) == 3 && a < 16 && p->cn_ssbo < 16) {
            // (NVN keeps a compute shader's storage buffers' addresses from 0x310 of the driver's constants, 16 bytes each)
            // (and the uniform blocks past the hardware's eight banks, which it reads by address, the same way from 0x260: the fifth on. Slots from 32.)
            const int slot = b >= 0x310 && b < 0x410 && !((b - 0x310) & 15) ? (int)((b - 0x310) >> 4) : b >= 0x260 && b < 0x2F0 && !(b & 15) ? 32 + (int)((b - 0x210) >> 4) : -1;
            p->c_ssbo[p->cn_ssbo].binding = (u8)a, p->c_ssbo[p->cn_ssbo].slot = (s8)slot, p->c_ssbo[p->cn_ssbo].written = (u8)c, p->c_ssbo[p->cn_ssbo].offset = (u16)b;
            p->cn_ssbo++;
        } else if (sscanf(at, "//nx2 texb %u %u", &a, &b) == 2 && a >= 3 && a < 3 + 14 && b < 16384 && p->cn_tex < 16) {
            char name[32];
            snprintf(name, sizeof name, "ctexb%uw%u", a, b);
            p->c_tex[p->cn_tex].word = 8, p->c_tex[p->cn_tex].bank = (u8)(a - 2), p->c_tex[p->cn_tex].at = (u16)(b * 4), p->c_tex[p->cn_tex].loc = glGetUniformLocation(gl, name);
            p->cn_tex++;
        } else if (sscanf(at, "//nx2 tex %u", &a) == 1 && ((a >= 8 && a < 72) || (a >= 90 && a < 256)) && p->cn_tex < 8) {
            char name[24];
            snprintf(name, sizeof name, "ctex%u", a);
            p->c_tex[p->cn_tex].word = (u8)a, p->c_tex[p->cn_tex].bank = 0, p->c_tex[p->cn_tex].loc = glGetUniformLocation(gl, name);
            p->cn_tex++;
        }
    }
    p->cstate = 1;
    {
        KnownStep *n = malloc(sizeof *n);
        const Drawn d_ = {{p->lone_key, 0}, {0}, 0, 256};
        if (n) n->p = *p, n->next = known_steps, known_steps = n, drawn_note(&d_);
    }
    SAY(40, "[nvn] program %d's compute shader (%x) is built: %u uniform blocks, %u storage blocks, %u textures\n", (s64)id, p->lone_key, (u64)p->cn_cbuf, (u64)p->cn_ssbo, (u64)p->cn_tex);
}
static u32 n_dispatches;
// What a texture holds, for a captured picture: read in eight places by a program of the port's own (a cube: the middle of each of its six
// faces, and of two of its second level), said in thousandths. Once for each texture of a capture.
static u32 frame_looked[512], frame_looks;
static void frame_look(u32 kind, u32 gl, s64 id, int depth) {
    if (!gl || nx2_vulkan || frame_looks >= 512) return;
    for (u32 k = 0; k < frame_looks; k++)
        if (frame_looked[k] == gl) return;
    const int which = kind == GL_TEXTURE_2D ? 0 : kind == GL_TEXTURE_2D_ARRAY ? 1 : kind == GL_TEXTURE_CUBE_MAP ? 2 : -1;
    if (which < 0) return;
    static u32 made[3], fbo, target, sampler, array;
    GLint program = 0, draw = 0, read = 0, port[4], vao_ = 0, pack = 0, unit = 0, was_sampler = 0, was = 0;
    GLboolean mask[4], on[8];
    static const GLenum caps[8] = {GL_SCISSOR_TEST, GL_DEPTH_TEST, GL_BLEND, GL_CULL_FACE, GL_STENCIL_TEST, GL_RASTERIZER_DISCARD, GL_PRIMITIVE_RESTART_FIXED_INDEX, GL_POLYGON_OFFSET_FILL};
    frame_looked[frame_looks++] = gl;
    glGetIntegerv(GL_CURRENT_PROGRAM, &program), glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw), glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read), glGetIntegerv(GL_VIEWPORT, port);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao_), glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack), glGetIntegerv(GL_ACTIVE_TEXTURE, &unit), glGetIntegerv(GL_SAMPLER_BINDING, &was_sampler);
    glGetIntegerv(kind == GL_TEXTURE_2D ? GL_TEXTURE_BINDING_2D : kind == GL_TEXTURE_2D_ARRAY ? GL_TEXTURE_BINDING_2D_ARRAY : GL_TEXTURE_BINDING_CUBE_MAP, &was);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    for (int k = 0; k < 8; k++) on[k] = glIsEnabled(caps[k]), glDisable(caps[k]);
    GLboolean cut[8];
    for (u32 k = 0; k < 8; k++) cut[k] = glIsEnabled(0x3000 + k), glDisable(0x3000 + k);
    if (!array) {
        glGenVertexArrays(1, &array), glGenFramebuffers(1, &fbo), glGenTextures(1, &target), glGenSamplers(1, &sampler);
        glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST), glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, target), glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, 8, 1);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo), glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    }
    if (!made[which]) {
        static const char *const v = "#version 320 es\nprecision highp float;void main(){gl_Position=vec4(gl_VertexID==1?3.0:-1.0,gl_VertexID==2?3.0:-1.0,0.0,1.0);}";
        static const char *const f[3] = {
            "#version 320 es\nprecision highp float;uniform highp sampler2D t;layout(location=0)out vec4 o;void main(){float x=floor(gl_FragCoord.x);o=textureLod(t,vec2((x+0.5)/8.0,fract(x*0.37+0.1)),0.0);}",
            "#version 320 es\nprecision highp float;precision highp sampler2DArray;uniform sampler2DArray t;uniform float d;layout(location=0)out vec4 o;void main(){float x=floor(gl_FragCoord.x);o=textureLod(t,vec3(0.4,fract(x*0.37+0.1),floor(x*d/8.0)),0.0);}",
            "#version 320 es\nprecision highp float;uniform highp samplerCube t;layout(location=0)out vec4 o;void main(){int x=int(gl_FragCoord.x);o=textureLod(t,x==0?vec3(1,0,0):x==1?vec3(-1,0,0):x==2?vec3(0,1,0):x==3?vec3(0,-1,0):x==4||x==6?vec3(0,0,1):vec3(0,0,-1),x>5?1.0:0.0);}"};
        GLuint a = glCreateShader(GL_VERTEX_SHADER), b = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(a, 1, &v, NULL), glCompileShader(a), glShaderSource(b, 1, &f[which], NULL), glCompileShader(b);
        made[which] = glCreateProgram(), glAttachShader(made[which], a), glAttachShader(made[which], b), glLinkProgram(made[which]), glDeleteShader(a), glDeleteShader(b);
    }
    while (glGetError()) {
    }
    glBindVertexArray(array), glBindFramebuffer(GL_FRAMEBUFFER, fbo), glViewport(0, 0, 8, 1), glColorMask(1, 1, 1, 1);
    glUseProgram(made[which]), glActiveTexture(GL_TEXTURE0);
    GLint zero_texture = 0, zero_sampler = 0;
    glGetIntegerv(kind == GL_TEXTURE_2D ? GL_TEXTURE_BINDING_2D : kind == GL_TEXTURE_2D_ARRAY ? GL_TEXTURE_BINDING_2D_ARRAY : GL_TEXTURE_BINDING_CUBE_MAP, &zero_texture), glGetIntegerv(GL_SAMPLER_BINDING, &zero_sampler);
    glBindTexture(kind, gl), glBindSampler(0, sampler);
    if (which == 1) glUniform1f(glGetUniformLocation(made[which], "d"), (float)(depth > 0 ? depth : 1));
    glDrawArrays(GL_TRIANGLES, 0, 3);
    float got[32] = {0};
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glReadPixels(0, 0, 8, 1, GL_RGBA, GL_FLOAT, got);
    const u32 error = glGetError();
    s64 w[32];
    for (int k = 0; k < 32; k++) w[k] = (s64)(got[k] * 1000.0f);
    for (int k = 0; k < 8; k += 4)
        nx2_log("[frame]     texture %d (OpenGL's %u) holds: %d %d %d %d, %d %d %d %d, %d %d %d %d, %d %d %d %d (error %x)\n", id, (u64)gl, w[k * 4], w[k * 4 + 1], w[k * 4 + 2], w[k * 4 + 3], w[k * 4 + 4], w[k * 4 + 5], w[k * 4 + 6], w[k * 4 + 7],
                w[k * 4 + 8], w[k * 4 + 9], w[k * 4 + 10], w[k * 4 + 11], w[k * 4 + 12], w[k * 4 + 13], w[k * 4 + 14], w[k * 4 + 15], (u64)error);
    glBindTexture(kind, (u32)zero_texture), glBindSampler(0, (u32)zero_sampler);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, (u32)pack), glBindVertexArray((u32)vao_), glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (u32)draw), glBindFramebuffer(GL_READ_FRAMEBUFFER, (u32)read);
    glViewport(port[0], port[1], port[2], port[3]), glUseProgram((u32)program), glActiveTexture((u32)unit);
    for (u32 k = 0; k < 8; k++) glColorMaski(k, channel_mask >> (k * 4) & 1, channel_mask >> (k * 4 + 1) & 1, channel_mask >> (k * 4 + 2) & 1, channel_mask >> (k * 4 + 3) & 1);
    for (int k = 0; k < 8; k++)
        if (on[k]) glEnable(caps[k]);
    for (u32 k = 0; k < 8; k++)
        if (cut[k]) glEnable(0x3000 + k);
    glBindTexture(kind, (u32)was), glBindSampler((u32)unit - GL_TEXTURE0, (u32)was_sampler);
}
static u32 frame_whole[256];  // (the programs whose uniforms were said whole in this capture)
static int frame_whole_new(u32 id) {
    if (frame_whole[id >> 5 & 255] >> (id & 31) & 1) return 0;
    frame_whole[id >> 5 & 255] |= 1u << (id & 31);
    return 1;
}
static void frame_uniforms(const u8 *at, u64 have) {
    if (have > 1024) have = 1024;
    for (u64 k = 64; k + 16 <= have && pool_holds(at, have); k += 32) {
        u32 w[8] = {0};
        memcpy(w, at + k, have - k < 32 ? 16 : 32);
        nx2_log("[frame]     +%u: %x %x %x %x  %x %x %x %x\n", k, (u64)w[0], (u64)w[1], (u64)w[2], (u64)w[3], (u64)w[4], (u64)w[5], (u64)w[6], (u64)w[7]);
    }
}
// --- back begin
// What a compute step of one group wrote, a few hundred bytes at most (a picture's brightness, for the next one's): brought back to
// the game's memory once the GPU has come to it, a picture or two later, and not waited for. The wait was 14 ms of a picture of
// Animal Crossing's island (the profiler, 2026-11-30). A program's first steps are waited for, so that what it begins with is there.
// (<folder>/try: "nolater".)
// (Into a buffer that is mapped for good, read when its fence has passed: to map it then, as it was, the driver hands over what it has and
// waits; and of eight of them the ninth waited for the first. Ten milliseconds a picture in Super Mario Bros. Wonder; 2026-11-30.)
enum { BACKS = 256, BACK_MOST = 1024, BACK_FIRST = 8 };
static struct {
    u32 gl, size, picture, serial;
    u8 *to;
    const u8 *map;  // (NULL: nothing is on its way here)
} backs[BACKS];
static u64 compute_spent[3];  // (made ready; handed over; its answer)
static u32 back_serial, back_passed, back_waited, answers_later, answers_now, answers_mapped;
static u32 n_backs;
// (1: it has been taken, or there is none)
static void bury(u32 gl);
static int back_take(u32 k, int at_once) {
    if (!backs[k].map) return 1;
    // (Four pictures on the GPU has come to it: it is never further behind than that.)
    if (!at_once && picture - backs[k].picture < 4) return 0;
    if (at_once) glFinish(), back_waited++;
    // (an older answer for a place doesn't come after a newer one's)
    int newer = 0;
    for (u32 n = 0; n < BACKS && !newer; n++) newer = n != k && backs[n].to == backs[k].to && !backs[n].map && backs[n].serial > backs[k].serial;
    if (!newer && pool_holds(backs[k].to, backs[k].size)) memcpy(backs[k].to, backs[k].map, backs[k].size);
    backs[k].map = NULL;
    bury(backs[k].gl), backs[k].gl = 0;
    back_passed++;
    return 1;
}
static void backs_look(void) {
    for (u32 n = 0; n < BACKS; n++) back_take((n_backs + n) % BACKS, 0);  // (the oldest first)
}
// Is a step of so few that what it writes may come a few pictures later? (A program's first steps are waited for, so that what it begins
// with is there.)
// (Counted for the shader, not for the game's record of it: one that is made anew for every picture was always at its first steps, and waited
// for, eight milliseconds a picture in Super Mario Bros. Wonder; 2026-11-30.)
static u8 back_first[1024];
static u32 back_row(u64 key) { return (u32)(key * 0x9E3779B97F4A7C15ull >> 54); }
static int back_may(u64 size, u64 key) {
    const u8 *row = &back_first[back_row(key)];
    if (try_nolater || !size || size > BACK_MOST) return 0;
    if (*row < BACK_FIRST) return 0;
    return 1;
}
// (the buffer the step writes into, mapped for good, is kept until its answer is taken: it was copied on the GPU into another, and that
// alone was most of nine milliseconds a picture; 2026-11-30)
static void back_later(u32 gl, const u8 *map, const u8 *to, u64 size) {
    const u32 k = n_backs++ % BACKS;
    if (!back_take(k, 0)) back_take(k, 1);
    backs[k].gl = gl, backs[k].map = map, backs[k].to = (u8 *)(u64)to, backs[k].size = (u32)size, backs[k].picture = picture, backs[k].serial = ++back_serial;
}
// --- back end
// (OpenGL cuts by a clip distance only where it is told to: as many as the program writes)
static int place_reads(u64 at, u64 size);
static void clips_on(u32 n) {
    static u32 on;
    for (; on < n; on++) glEnable(0x3000 + on);
    for (; on > n; on--) glDisable(0x3000 + on - 1);
}
// The commands of one list, done. What the draws need (the program, its buffers, the vertex layout) is kept as it is set, and
// given to OpenGL at each draw.
// With the launcher's Crash log on: where in a list the drawing is, put into a file before each step (<folder>/step.bin, eight words:
// the picture, the list, how far in it, the command, the program, the framebuffer, how many draws, and the part of a draw). Not waited
// for as the log's lines are: what is written is the system's at once, and stays when the program ends. A fault leaves no other
// word of where in a list it was (Super Mario Bros. Wonder, 2026-11-30). build/readstep.py on a PC.
static int step_on;
static FsFile step_file;
static int step_long;
extern volatile int nx2_slices;
static void step_open(void) {
    extern int nx2_log_waits(void);
    if (step_on) return;
    step_on = -1;
    if (!nx2_log_waits() || !try_steps) return;  // (and "steps" in <folder>/try: each is a write to the card)
    static const u8 none[64];
    FILE *f = fopen(nx2_log_at("step.bin"), "wb");
    if (!f) return;
    fwrite(none, 1, sizeof none, f), fclose(f);
    FsFileSystem *card = fsdevGetDeviceFileSystem("sdmc");
    char path[FS_MAX_PATH] = {0};
    const char *colon = strchr(nx2_log_at(""), ':');
    snprintf(path, sizeof path, "%sstep.bin", colon ? colon + 1 : "");
    if (card && R_SUCCEEDED(fsFsOpenFile(card, path, FsOpenMode_Write, &step_file))) step_on = 1;
    nx2_log("[nvn] where the drawing is goes into <folder>/step.bin: %s\n", step_on > 0 ? "yes" : "NO");
}
static void step_put(u32 list, u64 in, u32 op, s64 program, s64 fbo, u32 part) {
    u64 w[8] = {picture, list, in, op, (u64)program, (u64)fbo, n_draws, part};
    // (Flushed in a long list, and at each list's start: what was only written was lost with the program after all, and the place kept was
    // the last list's end; Super Mario Bros. Wonder, 2026-11-30.)
    static u32 in_list;
    const int first = list != in_list;
    in_list = list;
    fsFileWrite(&step_file, 0, w, sizeof w, first || (step_long && !nx2_slices) ? FsWriteOption_Flush : FsWriteOption_None);
}
// A texture as a descriptor's view sees it: some of its levels or layers, another kind or format, its channels otherwise, its stencil. (Views
// weren't followed: a level or a layer seen alone was the whole texture, so what was read was its first.) 0: the texture as it is will do.
enum { VIEWS = 16384 };
typedef struct {
    u32 number, gl, kind, internal;
    u16 level, levels, layer, layers, swizzle, stencil;
} ViewKey;
static struct {
    ViewKey key;
    u32 name, used;
} vk_views[VIEWS];
static u32 vk_views_made, vk_views_gone;
static u32 vk_view(u32 descriptor, const Texture *t, const Texture *named, u32 kind) {  // (named: the record the game read it by, where another of the same memory is given)
    if (!nx2_vulkan || !t->gl || t->window) return 0;
    const ViewAt *v = &view_at[descriptor & 32767];
    const int stencil = (v->said & 8) || named->depth_mode == 1;
    const u16 plain = (u16)((named->swizzle[0] & 7) | (named->swizzle[1] & 7) << 3 | (named->swizzle[2] & 7) << 6 | (named->swizzle[3] & 7) << 9), channels = v->said & 4 ? v->swizzle : plain;
    enum { AS_IT_IS = 2 | 3 << 3 | 4 << 6 | 5 << 9 };
    if (!(v->said & 11) && !v->format && channels == AS_IT_IS && named->format == t->format && !stencil && t->gl_target == kind) return 0;
    const u32 all_levels = t->gl_levels ? t->gl_levels : 1, all_layers = t->gl_target == GL_TEXTURE_CUBE_MAP ? 6 : t->gl_target == GL_TEXTURE_2D || t->gl_target == GL_TEXTURE_3D ? 1 : t->depth > 0 ? (u32)t->depth : 1;
    const u32 level = v->said & 1 ? (v->level < all_levels ? v->level : all_levels - 1) : 0, levels_ = v->said & 1 && v->levels ? v->levels : all_levels, levels = levels_ < all_levels - level ? levels_ : all_levels - level;
    const u32 layer = v->said & 2 && t->gl_target != GL_TEXTURE_3D ? (v->layer < all_layers ? v->layer : all_layers - 1) : 0;
    u32 layers = v->said & 2 && v->layers ? v->layers : all_layers;
    if (layers > all_layers - layer) layers = all_layers - layer;
    if (t->gl_target == GL_TEXTURE_3D) {
        if (kind != GL_TEXTURE_3D) return 0;
        layers = 1;
    } else if (kind == GL_TEXTURE_3D) return 0;
    else if (kind == GL_TEXTURE_2D) layers = 1;
    else if (kind == GL_TEXTURE_CUBE_MAP || kind == GL_TEXTURE_CUBE_MAP_ARRAY) {
        layers = kind == GL_TEXTURE_CUBE_MAP ? 6 : layers / 6 * 6;
        if (!layers || layer + layers > all_layers) return 0;
    }
    u32 internal = t->gl_internal;
    const u32 seen_as_ = v->format ? v->format : (u32)named->format;
    if (seen_as_ != (u32)t->format && !(t->format >= F_DEPTH16 && t->format <= F_DEPTH32F_STENCIL8) && !whole_kind(t->format) && !whole_kind((int)seen_as_)) {
        const Format *f = format_of((int)seen_as_), *own = format_of(t->format);
        if (f && own && f->bytes == own->bytes && f->bw == own->bw && f->bh == own->bh) internal = f->internal;
    }
    if (!level && levels == all_levels && !layer && layers == all_layers && internal == t->gl_internal && kind == t->gl_target && channels == AS_IT_IS && !stencil) return 0;
    ViewKey key;
    memset(&key, 0, sizeof key);
    key.number = glvk_number(t->gl), key.gl = t->gl, key.kind = kind, key.internal = internal, key.level = (u16)level, key.levels = (u16)levels, key.layer = (u16)layer, key.layers = (u16)layers, key.swizzle = channels, key.stencil = (u16)stencil;
    u32 h = 2166136261u;
    for (u32 k = 0; k < sizeof key / 4; k++) h = (h ^ ((const u32 *)&key)[k]) * 16777619u, h ^= h >> 13;
    u32 at = (h ^ h >> 15) & (VIEWS - 1), old = at;
    for (u32 tries = 0; tries < 16; tries++, at = (at + 1) & (VIEWS - 1)) {
        if (vk_views[at].name && !memcmp(&vk_views[at].key, &key, sizeof key)) {
            vk_views[at].used = picture;
            return vk_views[at].name;
        }
        if (!vk_views[old].name) continue;
        if (!vk_views[at].name || vk_views[at].used < vk_views[old].used) old = at;
    }
    if (vk_views[old].name) {
        if (picture - vk_views[old].used < 3) SAY(12, "[nvn] a texture's view in use is given up for another (%u made so far)\n", (u64)vk_views_made);
        vk_glDeleteTextures(1, &vk_views[old].name), vk_views_gone++;
    }
    vk_glGenTextures(1, &vk_views[old].name);
    vk_glTextureView(vk_views[old].name, kind, t->gl, internal, level, levels, layer, layers);
    if (!glvk_number(vk_views[old].name)) {
        vk_glDeleteTextures(1, &vk_views[old].name);
        vk_views[old].name = 0;
        return 0;
    }
    static const GLint from[6] = {GL_ZERO, GL_ONE, GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA};
    vk_glBindTexture(kind, vk_views[old].name);
    for (u32 k = 0; k < 4; k++) vk_glTexParameteri(kind, GL_TEXTURE_SWIZZLE_R + k, from[(channels >> (3 * k) & 7) < 6 ? channels >> (3 * k) & 7 : 2 + k]);
    if (stencil) glvk_stencil_read(vk_views[old].name);
    vk_views[old].key = key, vk_views[old].used = picture;
    vk_views_made++;
    SAY(60, "[nvn] a texture (%dx%d, format %d, %u levels, %u layers) is read by a view: kind %x, levels %u from %u, layers %u from %u, channels %x, format %x%s\n", (s64)t->w, (s64)t->h, (s64)t->format, (u64)all_levels,
        (u64)all_layers, (u64)kind, (u64)levels, (u64)level, (u64)layers, (u64)layer, (u64)channels, (u64)internal, stencil ? ", its stencil" : "");
    return vk_views[old].name;
}
// (a few are looked at each picture: those of textures that are no more, or unused for five seconds, are let go)
static void vk_views_sweep(void) {
    static u32 at;
    for (u32 k = 0; k < 256; k++, at = (at + 1) & (VIEWS - 1))
        if (vk_views[at].name && (glvk_number(vk_views[at].key.gl) != vk_views[at].key.number || picture - vk_views[at].used > 300)) {
            vk_glDeleteTextures(1, &vk_views[at].name);
            vk_views[at].name = 0, vk_views_gone++;
        }
}
static u32 look_sky;       // (so many more draws into the sky's map are said)
int glvk_read(u32 tex, u32 level, u32 layer, int w, int h, u32 bytes, void *to);
static void look_dump(u32 which) {
    char path[160];
    snprintf(path, sizeof path, "%slook%u.bin", nx2_log_at(""), (unsigned)which);
    FILE *f = fopen(path, "wb");
    u8 *room = f ? malloc(16u << 20) : NULL;
    u32 count = 0, failed = 0;
    u64 total = 0;
    for (u32 k = 0; room && k < texture_top; k++) {
        const Texture *t = &textures[k];
        const Format *q = t->used && t->gl ? format_of(t->format) : NULL;
        if (!q || !q->given || t->format < 1 || (t->format >= F_DEPTH16 && t->format <= F_DEPTH32F_STENCIL8) || picture + 1 - t->asked > 4) continue;
        const int three = t->gl_target == GL_TEXTURE_3D, table = three || t->format == 41;
        if (!table && !t->drawn_to && !(t->flags & 8)) continue;
        const u32 layers = three ? (u32)t->depth : t->gl_target == GL_TEXTURE_CUBE_MAP ? 6 : t->gl_target == GL_TEXTURE_2D ? 1 : t->depth > 0 ? (u32)t->depth : 1;
        const u64 one = (u64)t->w * (u64)t->h * q->bytes;
        for (u32 l = 0; l < layers && l < 64; l++) {
            if (!one || one > (16u << 20) || total + one > (160ull << 20)) continue;
            if (!glvk_read(t->gl, 0, l, t->w, t->h, q->bytes, room)) {
                failed++;
                continue;
            }
            const u32 head[12] = {0x4B4F4F4C, k, (u32)t->w, (u32)t->h, (u32)t->format, q->bytes, l, layers, (u32)t->flags, (u32)t->drawn_to, (u32)t->target, (u32)one};
            fwrite(head, 1, sizeof head, f), fwrite(room, 1, (size_t)one, f);
            count++, total += one;
        }
    }
    free(room);
    if (f) fclose(f);
    nx2_log("[look] picture %u: %u pieces of textures (%u MB) are in look%u.bin; %u couldn't be read\n", (u64)picture, (u64)count, total >> 20, (u64)which, (u64)failed);
}
static const int try_dumps = 0;
static void look_picture(void) {  // (a picture has been drawn)
    static u32 drawn, wide, done, at;
    const u32 now = n_draws - drawn;
    drawn = n_draws;
    if (!nx2_vulkan || done >= 2 || picture < 900) return;
    if (now > 2800) wide++;
    if (wide == 1 && !at) {
        extern void nx2_profile_start(void);
        at = picture, look_sky = 8;
        nx2_profile_start();
    }
    if (at && picture - at == 60 && try_dumps) look_dump(1), done = 1, look_sky = 4;
    if (at && done == 1 && picture - at > 900 && now > 2800) look_dump(2), done = 2, look_sky = 4;
}
static u32 skins_said;  // (draws with bones said in the log so far, since the way was changed)
static const u32 *vk_step_from;  // (the next step's groups are in the game's memory here)
static int vk_numbers_there;     // (the next draw's numbers are in the game's memory, and the GPU reads them)
static void h_run(const u64 *c, u32 count) {
    static struct {
        Program *program;
        Program *stages[2];
        int program_id;
        u32 attrib[16], nattrib;
        u64 stream[16];
        struct {
            const u8 *ptr;
            u64 size;
        } vertices[16], uniforms[32];
        struct {
            const u8 *ptr;
            u64 size;
        } storage[32];  // storage buffers (a stage's sixteen in a row), which a translated shader reads as whole words
        u64 tex[3][TEXTURE_BINDINGS];  // (the third: a compute shader's, those bound apart only)
        u32 samp[3][SEPARATES];        // the samplers bound apart
        u64 img[8];  // the images bound (nvnCommandBufferBindImage), by their number; 0: none
        int discard;         // nothing is drawn (rasterizer discard)
        int restart;         // primitive restart is on, and the index that means it
        u32 restart_index;
        u32 first_instance;  // the next draw's first instance (0: none), and whether the last draw was given constants of its own
        int own_constants;
        int cprogram;  // the compute program bound (+1; 0: none), and what a compute shader is given: uniform and storage buffers, textures
        struct {
            const u8 *ptr;
            u64 size;
        } cuniforms[16], cstorage[16];
        u64 ctex[32];
        struct {
            const u8 *ptr;
            u64 size;
            u32 serial;
        } loaded[16];
        u32 stencil_ref[2], stencil_vmask[2], stencil_func[2], draws, skipped;
        int offscreen;  // the targets aren't the window
        int render_off;  // the game has said nothing is to be drawn for now (nvnCommandBufferSetRenderEnable)
        int colors;      // how many colors the targets are
        int depth_test;  // the depth test is on
        int depth_write; // and what passes it is written
        int reads_depth; // a texture the draw reads is the targets' depth
        int undepthed;   // the draw goes to the targets without their depth (see PREPARE), to be put back after it
        int into_3d;     // the first of them is a 3D texture's slice
        int fbo;        // which framebuffer they are, by the order made in (-1: the window)
    } s;
    // (The stencil's value mask is all ones until the game says otherwise, as NVN has it. Begun at zero, a comparison of the
    // stencil with a number compared nothing with nothing: a game that never sets the mask draws its rooms where the stencil is
    // NOT EQUAL to 2, which then never passed, and most of each room wasn't drawn. Found with a picture's commands written to
    // the log and each draw asked of OpenGL again with its tests off, 2026-11-28.)
    static int stencil_begun;
    if (!stencil_begun) stencil_begun = 1, s.stencil_vmask[0] = s.stencil_vmask[1] = 0xFF;
    submit_serial++;
    const u64 *end = c + count;
    if (nx2_vulkan) glvk_flip(origin_upper && !try_noflip), glvk_depth_zero(depth_zero && !try_nodepthmode);
    const u64 tick_run = armGetSystemTick();
    spent.lists++;
    flow_turn++;
    if (framing) nx2_log("[frame] a list begins: %u words at %p\n", (u64)count, (u64)c);
#define PREPARE(last_vertex) \
    n_asked++; \
    { \
        extern volatile u32 nx2_profile_draws; \
        nx2_profile_draws = n_asked; \
    } \
    const u64 tick0_ = armGetSystemTick(); \
    if (framing) \
        nx2_log("[frame] draw: program %d (%x, %x; %s), framebuffer %d, %u vertices, %s\n", (s64)s.program_id, s.program ? s.program->key[0] : 0, \
                s.program ? s.program->key[1] : 0, !s.program ? "none" : s.program->state > 0 ? "built" : s.program->state < 0 ? "NOT built" : "new", (s64)s.fbo, \
                (u64)(last_vertex), s.render_off ? "drawing off" : "drawing on"); \
    if (s.render_off || (s.discard && !xfb_on)) { \
        s.skipped++, skip_off++; \
        break; \
    } \
    if (try_trailat >= 0 && n_asked == (u32)try_trailat + 1) trail = 600, nx2_log_wait(1); \
    if (try_key && trail <= 0 && s.program && (s.program->key[0] == try_key || s.program->key[1] == try_key)) try_key = 0, trail = 400, nx2_log_wait(1); \
    if (trail > 0) { \
        nx2_log("[trail] draw %u asked for: program %d, framebuffer %d, %u attributes\n", (u64)n_asked - 1, (s64)s.program_id, (s64)s.fbo, (u64)s.nattrib); \
        for (u32 k = 0; k < 16; k++) \
            if (s.storage[k].ptr) nx2_log("[trail]   storage %u: %u bytes at %p (%s)\n", (u64)k, s.storage[k].size, (u64)s.storage[k].ptr, pool_holds(s.storage[k].ptr, s.storage[k].size) ? "in a pool" : "NOT in a pool"); \
        for (u32 k = 0; k < s.nattrib && k < 16; k++) \
            if (s.attrib[k] & 255) nx2_log("[trail]   attribute %u: format %u, stream %u, offset %u; the stream %u bytes at %p, stride %u\n", (u64)k, (u64)(s.attrib[k] & 255), \
                    (u64)(s.attrib[k] >> 8 & 15), (u64)(s.attrib[k] >> 13 & 0xFFFF), s.vertices[s.attrib[k] >> 8 & 15].size, (u64)s.vertices[s.attrib[k] >> 8 & 15].ptr, \
                    (u64)(u32)s.stream[s.attrib[k] >> 8 & 15]); \
    } \
    if ((try_drawlimit >= 0 && n_asked > (u32)try_drawlimit && s.offscreen) || (try_drawskip >= 0 && n_asked == (u32)try_drawskip + 1)) { \
        static u32 said_limit; \
        if (said_limit++ < 3) \
            nx2_log("[nvn] draw %u asked for isn't done (<folder>/try): program %d (shaders %x, %x), framebuffer %d, %d textures\n", (u64)n_asked - 1, \
                    (s64)s.program_id, s.program ? s.program->key[0] : 0, s.program ? s.program->key[1] : 0, (s64)s.fbo, (s64)(s.program ? s.program->ntex : 0)); \
        s.skipped++; \
        break; \
    } \
    if (s.offscreen && ((try_fbolimit >= 0 && s.fbo >= try_fbolimit) || s.fbo == try_fboskip)) { \
        s.skipped++; \
        break; \
    } \
    if (try_nooffscreen && s.offscreen) { \
        s.skipped++; \
        break; \
    } \
    if (!s.program || s.program->state < 0) { \
        static u32 said_skip; \
        if (said_skip++ < 24) \
            nx2_log("[nvn] a draw left out: program %d %s (its shaders' numbers %x, %x; the vertex stage %s, the fragment stage %s)\n", (s64)s.program_id, \
                    !s.program ? "isn't one made here" : "couldn't be built", s.program ? s.program->key[0] : s.stages[0] ? s.stages[0]->key[0] : 0, \
                    s.program ? s.program->key[1] : s.stages[1] ? s.stages[1]->key[1] : 0, s.stages[0] ? "has a shader" : "has none", s.stages[1] ? "has a shader" : "has none"); \
        s.skipped++, skip_unbuilt++; \
        break; \
    } \
    if (!s.program->state) { \
        build_packed = s.offscreen && s.fbo >= 0 ? fbos[s.fbo].pack_mask : 0; \
        /* (left for later only where a picture drawn without it is put right by the next: not what may be drawn once and kept) */ \
        build_later = later_on == 1 && picture > 300 && s.offscreen && s.fbo >= 0 && !s.into_3d && !xfb_on && (u32)(last_vertex) > 6 && fbos[s.fbo].n && fbos[s.fbo].color[0] < TEXTURES && \
                      textures[fbos[s.fbo].color[0]].w >= 640; \
        const u64 tick_build_ = armGetSystemTick(); \
        whole_of(s.attrib, s.nattrib), build(s.program, s.program_id); \
        build_later = 0; \
        build_note(s.program, (u32)(armTicksToNs(armGetSystemTick() - tick_build_) / 1000)); \
    } \
    if (s.program->state == 2 && !later_ready(s.program, s.program_id)) { \
        s.skipped++; \
        break; \
    } \
    if (s.program->state < 0) { \
        s.skipped++, skip_unbuilt++; \
        break; \
    } \
    if (s.program->attrs) { \
        whole_of(s.attrib, s.nattrib); \
        if (program_misfit(s.program, s.program->whole, s.attrib)) { \
            build_packed = s.offscreen && s.fbo >= 0 ? fbos[s.fbo].pack_mask : 0; \
            program_other(s.program, s.program_id, s.attrib); \
        } \
    } \
    { \
        static int six_on_; \
        static u32 six_; \
        if (six_on_) six_on_ = framing = 0; \
        if (0 && six_) six_++, six_on_ = framing = 1; \
    } \
    if (nx2_vulkan) /* (left for a picture only where the next one puts it right, as above) */ \
        glvk_may_wait(picture > 300 && s.offscreen && s.fbo >= 0 && !s.into_3d && (u32)(last_vertex) > 6 && fbos[s.fbo].n && fbos[s.fbo].color[0] < TEXTURES && textures[fbos[s.fbo].color[0]].w >= 640); \
    glUseProgram(s.program->gl); \
    clips_on(s.program->clips); \
    if (framing) frame_draw(s.attrib, s.nattrib); \
    if (framing) /* (and what each attribute's stream holds: where, how long, its stride and divisor, its first sixteen bytes) */ \
        for (u32 k_ = 0; k_ < s.nattrib && k_ < 16; k_++) { \
            const u32 a_ = s.attrib[k_], st_ = a_ >> 8 & 15, off_ = a_ >> 13 & 0xFFFF; \
            if (!(a_ & 255)) continue; \
            u32 w_[4] = {0, 0, 0, 0}; \
            const int there_ = s.vertices[st_].ptr && s.vertices[st_].size >= off_ + 16 && pool_holds(s.vertices[st_].ptr + off_, 16); \
            if (there_) memcpy(w_, s.vertices[st_].ptr + off_, 16); \
            nx2_log("[frame]   attribute %u: stream %u at %p, %u bytes, stride %u, divisor %u; it begins %x %x %x %x%s\n", (u64)k_, (u64)st_, (u64)s.vertices[st_].ptr, \
                    s.vertices[st_].size, (u64)(u32)s.stream[st_], s.stream[st_] >> 32, (u64)w_[0], (u64)w_[1], (u64)w_[2], (u64)w_[3], there_ ? "" : " (NOT read: not there)"); \
        } \
    if (s.into_3d) { \
        static u32 told_draw; \
        if (told_draw++ < 12) { \
            nx2_log("[nvn] a draw into a 3D texture: program %d (%x, %x), %u vertices, channel masks %x\n", (s64)s.program_id, s.program->key[0], s.program->key[1], (u64)(last_vertex), (u64)channel_mask); \
            frame_draw(s.attrib, s.nattrib); \
        } \
    } \
    if (trail > 0) nx2_log("[trail]   program in use (%d textures, %d by handle; its shaders' numbers %x, %x)\n", (s64)s.program->ntex, (s64)s.program->nsamp, s.program->key[0], s.program->key[1]); \
    if (nx2_debug && s.draws < 12) { \
        GLint fb = 0, vp[4] = {0}; \
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb), glGetIntegerv(GL_VIEWPORT, vp); \
        nx2_log("[nvn] draw %u: program %d, framebuffer %d, viewport %d,%d %dx%d, %u attributes, blending %u, depth test %u\n", (u64)s.draws, \
                (s64)s.program_id, (s64)fb, (s64)vp[0], (s64)vp[1], (s64)vp[2], (s64)vp[3], (u64)s.nattrib, (u64)glIsEnabled(GL_BLEND), \
                (u64)glIsEnabled(GL_DEPTH_TEST)); \
        for (u32 k = 0; k < 32; k++) \
            if (s.uniforms[k].ptr) { \
                const u64 *w = (const u64 *)s.uniforms[k].ptr; \
                const u32 n = (u32)(s.uniforms[k].size / 8); \
                nx2_log("[nvn]   uniforms %u at %p: %u bytes: %x %x %x %x %x %x %x %x %x %x\n", (u64)k, (u64)w, s.uniforms[k].size, n > 0 ? w[0] : 0, n > 1 ? w[1] : 0, \
                        n > 2 ? w[2] : 0, n > 3 ? w[3] : 0, n > 4 ? w[4] : 0, n > 5 ? w[5] : 0, n > 6 ? w[6] : 0, n > 7 ? w[7] : 0, n > 8 ? w[8] : 0, \
                        n > 9 ? w[9] : 0); \
                u32 first = 0; \
                while (first < n && !w[first]) first++; \
                if (first && first < n) \
                    nx2_log("[nvn]     its first number that isn't zero is at byte %u: %x %x %x %x\n", (u64)first * 8, w[first], first + 1 < n ? w[first + 1] : 0, \
                            first + 2 < n ? w[first + 2] : 0, first + 3 < n ? w[first + 3] : 0); \
                else if (first) nx2_log("[nvn]     all of it is zero (%s)\n", pool_holding((u64)w) ? "in a pool" : "in NO pool known"); \
            } \
        if (s.vertices[0].ptr && s.vertices[0].size >= 64) { \
            const u32 *v = (const u32 *)s.vertices[0].ptr; \
            nx2_log("[nvn]   the vertices begin: %x %x %x %x  %x %x %x %x  %x %x %x %x\n", (u64)v[0], (u64)v[1], (u64)v[2], (u64)v[3], (u64)v[4], (u64)v[5], \
                    (u64)v[6], (u64)v[7], (u64)v[8], (u64)v[9], (u64)v[10], (u64)v[11]); \
        } \
        for (u32 k = 0; k < 2; k++) \
            for (u32 j = 0; j < 32; j++) \
                if (s.tex[k][j]) { \
                    const u32 ti = texture_of[s.tex[k][j] & 32767]; \
                    nx2_log("[nvn]   texture bound for stage %u, number %u: handle %x, which is texture %d (%ux%u, format %u)\n", (u64)k, (u64)j, s.tex[k][j], \
                            (s64)ti - 1, ti ? (u64)textures[ti - 1].w : 0, ti ? (u64)textures[ti - 1].h : 0, ti ? (u64)textures[ti - 1].format : 0); \
                } \
        for (u32 k = 0; k < s.nattrib; k++) \
            nx2_log("[nvn]   attribute %u: format %u, stream %u, offset %u; the stream: %p, %u bytes, stride %u\n", (u64)k, (u64)(s.attrib[k] & 255), \
                    (u64)(s.attrib[k] >> 8 & 15), (u64)(s.attrib[k] >> 13 & 0xFFFF), (u64)s.vertices[s.attrib[k] >> 8 & 15].ptr, \
                    s.vertices[s.attrib[k] >> 8 & 15].size, (u64)(u32)s.stream[s.attrib[k] >> 8 & 15]); \
    } \
    const u64 tick1_ = armGetSystemTick(); \
    if (step_on > 0) step_put(submit_serial, (u64)(c - step_from_), op, s.program_id, s.fbo, 1); \
    spent.program += tick1_ - tick0_; \
    const bool exact_uniforms = s.program->key[0] && !s.program->src[0]; \
    u32 reserve = 0; \
    if (!try_oldubo && !nx2_vulkan) { \
        /* Keep each draw in one stream buffer so its fence covers every bound range. */ \
        for (u32 k = 0; k < 32; k++) { \
            const u64 need = s.program->need[k]; \
            if (exact_uniforms && !need) continue; \
            u64 have = s.uniforms[k].size; \
            uniform_source(s.program, k, s.uniforms[k].ptr, &have); \
            const u64 room = exact_uniforms || need > have ? need : have; \
            if (!have && room <= sizeof uniform_zeros) continue; \
            if (room > GL_FLOW_ROOM) { reserve = GL_FLOW_ROOM + 1; break; } \
            reserve += (u32)((room + 255) & ~255ull); \
        } \
    } \
    const bool stream_uniforms = !try_oldubo && reserve <= GL_FLOW_ROOM; \
    if (!nx2_vulkan && !try_oldubo && !stream_uniforms) glFinish(); \
    if (!nx2_vulkan && stream_uniforms && reserve && \
        (flow_new_frame || !flow_allocated[flow_now] || flow_at + reserve > GL_FLOW_ROOM) && !flow_next()) { \
        s.skipped++; \
        break; \
    } \
    bool uniform_storage = true; \
    static int frame_first; \
    for (u32 k = 0; k < 32; k++) { \
        const u64 need = s.program->need[k]; \
        if (exact_uniforms && !need) continue; \
        u64 have = s.uniforms[k].size; \
        const u8 *uniform = uniform_source(s.program, k, s.uniforms[k].ptr, &have); \
        if (have && !pool_holds(uniform, have)) { \
            SAY(12, "[nvn] a draw's uniform buffer (%u bytes at %p) isn't in memory the game gave: taken for none\n", have, (u64)uniform); \
            if (need) { \
                n_uniform_misses++; \
                static u32 said_needed; \
                if (said_needed++ < 6) { \
                    nx2_log("[nvn] program %d needs %u bytes of uniform buffer %u, and what the game bound (%u bytes at %p) isn't in memory it gave\n", (s64)s.program_id, need, (u64)k, have, (u64)uniform); \
                    pools_near((u64)uniform); \
                } \
            } \
            have = 0; \
        } \
        /* (A translated program says how large each of its blocks is, and no more than that is given: a game may bind 64 KB to  \
           every program it uses, as a game's engine does, and given whole at each draw the host's OpenGL was made a \
           new 64 KB buffer hundreds of times a picture. The game ended inside this step; a Switch 2, 2026-11-23.) */ \
        const bool exact = exact_uniforms; \
        if (exact ? !need : !have && !need) continue; \
        if (exact && have > need) have = need; \
        /* Some model shaders index bones beyond the bound range in the same pool. */ \
        if (exact && need == 65536 && have && have < need && uniform == s.uniforms[k].ptr && !try_nomorebones) { \
            u64 more = ((have + 4095) & ~4095ull) + 4096; \
            if (more > need) more = need; \
            if (!pool_holds(uniform, more)) { \
                const u64 left = pool_left(uniform); \
                more = left > have ? (left < more ? left : more) : have; \
            } \
            have = more; \
        } \
        if (framing && !k) frame_first = frame_whole_new((u32)s.program_id); \
        if (framing && need) nx2_log("[frame]   uniform slot %u: %u bytes supplied, %u required\n", (u64)k, have, need); \
        if (framing && need && have >= 64 && pool_holds(uniform, 64)) { /* (and what it begins with: sixteen words) */ \
            const u32 *w_ = (const u32 *)uniform; \
            nx2_log("[frame]     at %p: %x %x %x %x  %x %x %x %x  %x %x %x %x  %x %x %x %x\n", (u64)uniform, (u64)w_[0], (u64)w_[1], (u64)w_[2], (u64)w_[3], (u64)w_[4], (u64)w_[5], \
                    (u64)w_[6], (u64)w_[7], (u64)w_[8], (u64)w_[9], (u64)w_[10], (u64)w_[11], (u64)w_[12], (u64)w_[13], (u64)w_[14], (u64)w_[15]); \
            if (frame_first) frame_uniforms(uniform, have); \
        } else if (framing && need && have >= 16 && pool_holds(uniform, 16)) { \
            const u32 *w_ = (const u32 *)uniform; \
            nx2_log("[frame]     at %p: %x %x %x %x\n", (u64)uniform, (u64)w_[0], (u64)w_[1], (u64)w_[2], (u64)w_[3]); \
        } \
        if (trail > 0) nx2_log("[trail]   uniforms %u: %u bytes at %p, %u wanted\n", (u64)k, have, (u64)uniform, need); \
        /* (The buffer is made once, as large as has been wanted of it, and written into at each draw: made anew at each, as it  \
           was, a program whose block is 64 KB (one whose shader reads its block by a number worked out as it runs) had the      \
           host's OpenGL make a 64 KB buffer at every draw, and the game ended in that step again.) */ \
        if (nx2_vulkan && vk_way != 1 && have && !((u64)uniform & 255) && gpu_wrote_any(uniform, have)) { /* (the GPU writes there: read where it is, when the draw comes) */ \
            u32 at_ = 0; \
            const u32 name_ = vk_direct(uniform, have, &at_); \
            if (name_) { \
                glBindBufferRange(GL_UNIFORM_BUFFER, k, name_, (GLintptr)at_, (GLsizeiptr)have); \
                flow_bound[k].buf = 0; \
                continue; \
            } \
        } \
        const u64 room = need > have ? need : have; \
        if (stream_uniforms && room <= GL_FLOW_ROOM) { \
            if (!have) { /* (a block the program has and the game gave nothing for: zeros) */ \
                if (!flow_zero) { \
                    glGenBuffers(1, &flow_zero); \
                    glBindBuffer(GL_UNIFORM_BUFFER, flow_zero); \
                    glBufferData(GL_UNIFORM_BUFFER, sizeof uniform_zeros, uniform_zeros, GL_STATIC_DRAW); \
                } \
                if (room <= sizeof uniform_zeros) { \
                    glBindBufferRange(GL_UNIFORM_BUFFER, k, flow_zero, 0, (GLsizeiptr)room); \
                    flow_bound[k].buf = 0; \
                    continue; \
                } \
            } \
            const u32 take = (u32)((room + 255) & ~255ull); \
            if (n_residents && have) { Resident *const r_ = resident_any(uniform, have); if (r_) resident_fetch(r_, 0); } \
            if (flown_list != flow_list) { /* (another list: the game may have written there between the two, in one picture) */ \
                flown_list = flow_list; \
                for (u32 f_ = 0; f_ < FLOWN; f_++) flown[f_].turn = 0; \
            } \
            const u32 row_ = (u32)((((u64)uniform >> 4) * 0x9E3779B1u) >> 24) & (FLOWN - 1); \
            if (have && !try_nocache && flown[row_].ptr == uniform && flown[row_].turn == flow_turn && flown[row_].have == have && flown[row_].room >= room) { \
                n_blocks_shared++; \
                if (flow_bound[k].buf != flow[flow_now] || flow_bound[k].at != flown[row_].at || flow_bound[k].room != (u32)room) { \
                    if (nx2_vulkan) glBindBufferRange(GL_UNIFORM_BUFFER, k, flow[flow_now], (GLintptr)flown[row_].at, (GLsizeiptr)room); \
                    else flow_due |= 1u << k; \
                    flow_bound[k].buf = flow[flow_now], flow_bound[k].at = flown[row_].at, flow_bound[k].room = (u32)room, n_blocks_bound++; \
                } \
                continue; \
            } \
            if (nx2_vulkan && (!flow[0] || flow_at + take > FLOW_ROOM) && !flow_next()) { uniform_storage = false; break; } \
            if (nx2_vulkan || !flow_map[flow_now]) glBindBuffer(GL_UNIFORM_BUFFER, flow[flow_now]); \
            flow_write(uniform, (u32)have, (u32)room); \
            if (nx2_vulkan) glBindBufferRange(GL_UNIFORM_BUFFER, k, flow[flow_now], (GLintptr)flow_at, (GLsizeiptr)room); \
            else flow_due |= 1u << k; \
            flow_bound[k].buf = flow[flow_now], flow_bound[k].at = flow_at, flow_bound[k].room = (u32)room, n_blocks_given++, n_blocks_bound++, n_block_bytes += have; \
            if (have) flown[row_].ptr = uniform, flown[row_].have = (u32)have, flown[row_].room = (u32)room, flown[row_].at = flow_at, flown[row_].turn = flow_turn; \
            flow_at += take; \
            continue; \
        } \
        glBindBuffer(GL_UNIFORM_BUFFER, ubo[k]); \
        if (ubo_room[k] < room) { \
            ubo_room[k] = (u32)(room < 4096 ? 4096 : room); \
            glBufferData(GL_UNIFORM_BUFFER, (GLsizeiptr)ubo_room[k], NULL, GL_DYNAMIC_DRAW); \
        } \
        if (have) glBufferSubData(GL_UNIFORM_BUFFER, 0, (GLsizeiptr)have, uniform); \
        glBindBufferBase(GL_UNIFORM_BUFFER, k, ubo[k]); \
        flow_bound[k].buf = 0; \
    } \
    /* (What is written into the mapped buffer is waited for at the next lock the driver takes, and it takes one to bind a block: \
       written and bound in turn, a draw waited once for each of its blocks; written together, it waits once. 2026-11-30.) */ \
    for (u32 due_ = flow_due; due_; due_ &= due_ - 1) { \
        const u32 k = (u32)__builtin_ctz(due_); \
        glBindBufferRange(GL_UNIFORM_BUFFER, k, flow_bound[k].buf, (GLintptr)flow_bound[k].at, (GLsizeiptr)flow_bound[k].room); \
    } \
    flow_due = 0; \
    if (!uniform_storage) { s.skipped++; break; } \
    /* (A draw's first instance: the console's driver puts it in its own constants, at 0x644 of a shader's bank 0, and a \
       vertex shader that draws many things from one list adds it to the number of the instance to find a thing's place. \
       OpenGL ES has no first instance, and the bank was all zeros: every such draw took its things' places from the list's \
       beginning, and a game's world had huge triangles across it; 2026-11-27. Such a draw is given constants of its own.) */ \
    if (s.first_instance && stream_uniforms && !nx2_vulkan && flow_at + 1792 <= GL_FLOW_ROOM) { \
        static u8 own_[1792]; \
        memcpy(own_ + 0x644, &s.first_instance, 4); \
        { const float points_ = 2047.0f; memcpy(own_ + 0x610, &points_, 4); } \
        glBindBuffer(GL_UNIFORM_BUFFER, flow[flow_now]); \
        flow_write(own_, sizeof own_, sizeof own_); \
        glBindBufferRange(GL_UNIFORM_BUFFER, 32, flow[flow_now], (GLintptr)flow_at, sizeof own_); \
        flow_at += sizeof own_, s.own_constants = 1; \
        { static u32 told_; if (told_ < 10) { told_++; nx2_log("[compute] a draw (program %d) with first instance %u: the vertex stage's buffer 13 at %p, %u bytes; buffer 15 at %p, %u bytes\n", (s64)s.program_id, (u64)s.first_instance, (u64)s.storage[13].ptr, s.storage[13].size, (u64)s.storage[15].ptr, s.storage[15].size); } } \
    } else if (s.own_constants && zeros) { \
        glBindBufferBase(GL_UNIFORM_BUFFER, 32, zeros); \
        s.own_constants = 0; \
    } \
    if (nx2_vulkan) glvk_instances_from(s.first_instance); \
    s.first_instance = 0; \
    if (trail > 0) nx2_log("[trail]   uniforms given\n"); \
    const u64 tick2_ = armGetSystemTick(); \
    if (step_on > 0) step_put(submit_serial, (u64)(c - step_from_), op, s.program_id, s.fbo, 2); \
    spent.uniforms += tick2_ - tick1_; \
    /* (A storage buffer is bound at every place, the game's or an empty one: a shader that reads one with none bound has the GPU  \
       read nowhere, and its work fails. A game's text is drawn so, and with its first line of text the driver said \
       "completion join failed" and the game ended; found by leaving draws out one at a time, 2026-11-24.) */ \
    for (u32 n_ = 0; n_ < (s.program->nssbo ? s.program->nssbo : 16u) && s.program->nstorage; n_++) { \
        /* (a program whose translation says which buffer each block is: that buffer, at that block's binding; one that \
           doesn't, an older translation: block k is the game's buffer k, as it was) */ \
        const u32 k = s.program->nssbo ? s.program->ssbo[n_].binding : n_; \
        const int from_ = s.program->nssbo ? s.program->ssbo[n_].source : (int)(n_ < 8 ? n_ : n_ + 8); \
        const int have = !try_nostorage && from_ >= 0 && s.storage[from_].ptr && s.storage[from_].size && pool_holds(s.storage[from_].ptr, s.storage[from_].size); \
        const u64 room = have ? s.storage[from_].size : 4096; \
        if (framing) \
            nx2_log("[frame]   storage block at binding %u: the game's buffer %d, %u bytes at %p (%s); first instance %u; it begins %x %x %x %x\n", (u64)k, (s64)from_, \
                    (u64)(from_ >= 0 ? s.storage[from_].size : 0), (u64)(from_ >= 0 ? s.storage[from_].ptr : 0), have ? "given" : "NOT in memory the game gave: an empty one", (u64)s.first_instance, \
                    (u64)(have && room >= 16 ? ((const u32 *)s.storage[from_].ptr)[0] : 0), (u64)(have && room >= 16 ? ((const u32 *)s.storage[from_].ptr)[1] : 0), \
                    (u64)(have && room >= 16 ? ((const u32 *)s.storage[from_].ptr)[2] : 0), (u64)(have && room >= 16 ? ((const u32 *)s.storage[from_].ptr)[3] : 0)); \
        if (have && nx2_vulkan && vk_way != 3 && !((u64)s.storage[from_].ptr & (glvk_storage_align() - 1))) { \
            u32 at_ = 0; \
            const u32 name_ = vk_direct(s.storage[from_].ptr, room, &at_); \
            if (name_) { \
                /* (a draw that writes into storage: the game may read it when the fence is passed, as its ambient light is worked out) */ \
                if (s.program->ssbo_written >> n_ & 1) { \
                    gpu_wrote(s.storage[from_].ptr, room); \
                    SAY(8, "[nvn] a draw (program %d) writes into storage: the game's buffer %d, %u bytes at %p\n", (s64)s.program_id, (s64)from_, room, (u64)s.storage[from_].ptr); \
                } \
                glBindBufferRange(GL_SHADER_STORAGE_BUFFER, k, name_, (GLintptr)at_, (GLsizeiptr)room); \
                continue; \
            } \
        } \
        if (have && n_residents) { \
            Resident *r_ = resident_all(s.storage[from_].ptr, room); \
            if (!r_) r_ = resident_join(s.storage[from_].ptr, room); \
            if (r_ && !((s.storage[from_].ptr - r_->from) & 15)) { \
                resident_check(r_), r_->used = picture, resident_bound++; \
                glBindBufferRange(GL_SHADER_STORAGE_BUFFER, k, r_->gl, (GLintptr)(s.storage[from_].ptr - r_->from), (GLsizeiptr)room); \
                continue; \
            } \
            resident_out(s.storage[from_].ptr, room, 1); \
        } \
        if (have) { \
            u32 block_at_ = 0; \
            const u32 block_gl_ = block_piece(s.storage[from_].ptr, room, !n_, &block_at_); \
            if (block_gl_) { \
                glBindBufferRange(GL_SHADER_STORAGE_BUFFER, k, block_gl_, (GLintptr)block_at_, (GLsizeiptr)((room + 15) & ~15ull)); \
                continue; \
            } \
        } else if (sbo_room[k]) { /* (an empty one: it is there already) */ \
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, k, sbo[k]); \
            continue; \
        } \
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, sbo[k]); \
        if (sbo_room[k] < room) { \
            sbo_room[k] = (u32)(room < 65536 ? 65536 : room); \
            glBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)sbo_room[k], NULL, GL_DYNAMIC_DRAW); \
            static const u8 nothing_there[65536]; \
            glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof nothing_there, nothing_there); \
        } \
        if (have) glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)s.storage[from_].size, s.storage[from_].ptr); \
        else SAY(6, "[nvn] a program reads the storage block at binding %u (the game's buffer %d), and the game has bound none there: given an empty one\n", (u64)k, (s64)from_); \
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, k, sbo[k]); \
    } \
    /* (The images a fragment shader stores into: the game's, in the order of their numbers, at the bindings the shader has, in \
       the order it declares them. Only textures of one whole number of 32 bits a texel, which is what the shaders are declared \
       for: build_translated.) */ \
    for (u32 k = 0, j = 0; k < s.program->nimage; k++) { \
        while (j < 8 && !s.img[j]) j++; \
        if (j >= 8) { \
            SAY(6, "[nvn] program %d stores into an image, and the game has bound none: its stores go nowhere\n", (s64)s.program_id); \
            break; \
        } \
        const u32 ti = texture_of[s.img[j++] & 32767]; \
        if (!ti) continue; \
        Texture *it = &textures[ti - 1]; \
        const Format *itf = format_of(it->format); \
        if (!itf || itf->internal != GL_R32UI) { \
            SAY(6, "[nvn] program %d stores into texture %d, of format %d: not a kind bound as an image here yet\n", (s64)s.program_id, (s64)ti - 1, (s64)it->format); \
            continue; \
        } \
        texture_ready(it, (int)ti - 1); \
        it->dirty = 0, it->drawn_to = 1; \
        while (glGetError()) { \
        } \
        glBindImageTexture(s.program->image_at[k], it->gl, 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI); \
        const u32 image_error = glGetError(); \
        SAY(12, "[nvn] program %d: texture %d (%dx%d, %d deep) is bound as its image at binding %u%s\n", (s64)s.program_id, (s64)ti - 1, (s64)it->w, (s64)it->h, (s64)it->depth, \
            (u64)s.program->image_at[k], image_error ? ": OpenGL REFUSED it" : ""); \
    } \
    s.reads_depth = 0; \
    const u64 tick2b_ = armGetSystemTick(); \
    for (int k = 0; k < s.program->ntex; k++) { \
        u64 handle = s.tex[s.program->tex[k][0]][s.program->tex[k][1]]; \
        if (s.program->tex_bank[k]) { \
            /* (the handle as the game put it among its numbers: read now, as the draw's blocks are) */ \
            const u32 bank_ = s.program->tex_bank[k] - 1u, at_ = s.program->tex_at[k]; \
            handle = 0; \
            if (bank_ < 32 && s.uniforms[bank_].ptr && (u64)at_ + 8 <= s.uniforms[bank_].size && pool_holds(s.uniforms[bank_].ptr + at_, 8)) memcpy(&handle, s.uniforms[bank_].ptr + at_, 8); \
            else if (bank_ < 32 && s.uniforms[bank_].ptr && (u64)at_ + 4 <= s.uniforms[bank_].size && pool_holds(s.uniforms[bank_].ptr + at_, 4)) memcpy(&handle, s.uniforms[bank_].ptr + at_, 4); \
        } else if (s.program->tex[k][1] >= SEPARATE_FROM && handle >> 63) handle &= ~(1ull << 63); \
        else if (s.program->tex[k][1] >= SEPARATE_FROM) /* (put together with its sampler, as the shader does) */ \
            handle = (handle & 0xFFFFF) < 32768 ? (handle & 0x7FFF) | (u64)(s.program->tex_samp[k] < SEPARATES ? s.samp[s.program->tex[k][0]][s.program->tex_samp[k]] : 0) << 32 : 0; \
        const u32 named = texture_of[handle & 32767], ti = try_noalias ? named : target_newest(named), si = sampler_of[handle >> 32 & 4095]; \
        glActiveTexture(GL_TEXTURE0 + (u32)k); \
        if (trail > 0) \
            nx2_log("[trail]   sampler %d (stage %d, number %d): handle %x, texture %d: %dx%d, format %d, target %d, %d levels, depth %d\n", (s64)k, (s64)s.program->tex[k][0], \
                    (s64)s.program->tex[k][1], handle, (s64)ti - 1, (s64)(ti ? textures[ti - 1].w : 0), (s64)(ti ? textures[ti - 1].h : 0), (s64)(ti ? textures[ti - 1].format : 0), \
                    (s64)(ti ? textures[ti - 1].target : 0), (s64)(ti ? textures[ti - 1].levels : 0), (s64)(ti ? textures[ti - 1].depth : 0)); \
        /* (A sampler is given a texture of the kind it reads, or an empty one of that kind: a shader that reads an array, given a \
           plain texture, has the GPU's work fail. A game's text is drawn from an array of glyphs, which this had as  \
           a plain texture: found by leaving that program out, 2026-11-24.) */ \
        const u32 kind = s.program->tex_kind[k] ? s.program->tex_kind[k] : GL_TEXTURE_2D; \
        if (ti) texture_ready(&textures[ti - 1], (int)ti - 1); \
        if (ti && s.offscreen && s.fbo >= 0 && fbos[s.fbo].depth_gl && textures[ti - 1].gl == fbos[s.fbo].depth_gl && kind == GL_TEXTURE_2D && !(nx2_vulkan && (vk_way == 7 || (view_at[handle & 32767].said & 8)))) { \
            const u32 copy = depth_copy(&textures[fbos[s.fbo].depth]); \
            if (copy) { \
                glActiveTexture(GL_TEXTURE0 + (u32)k); \
                glBindTexture(GL_TEXTURE_2D, copy); \
                if (si) sampler_ready(&samplers[si - 1]); \
                glBindSampler((u32)k, si && !try_nosampler ? samplers[si - 1].gl : 0); \
                continue; \
            } \
            s.reads_depth = 1; \
        } \
        const bool resident = ti && textures[ti - 1].gl; \
        const u32 by_view = resident && nx2_vulkan ? vk_view((u32)handle & 32767, &textures[ti - 1], named ? &textures[named - 1] : &textures[ti - 1], kind) : 0; \
        if (by_view) glActiveTexture(GL_TEXTURE0 + (u32)k); \
        const u32 seen_as = resident && !by_view && textures[ti - 1].gl_target != kind ? texture_as(&textures[ti - 1], kind) : 0; \
        if (by_view) { \
            glBindTexture(kind, by_view); \
        } else if (resident && textures[ti - 1].gl_target == kind) { \
            glBindTexture(kind, textures[ti - 1].gl); \
        } else if (seen_as) { \
            glBindTexture(kind, seen_as); \
        } else { \
            const u32 plain_ = resident ? plain_texture(&textures[ti - 1], kind) : 0; \
            if (resident && !plain_) SAY(12, "[nvn] a sampler reads a texture of kind %x and the game's texture %d is of kind %x: given an empty one\n", (u64)kind, (s64)ti - 1, (u64)textures[ti - 1].gl_target); \
            glBindTexture(kind, plain_ ? plain_ : empty_texture(kind)); \
        } \
        if (si) sampler_ready(&samplers[si - 1]); \
        if (framing && resident && named) frame_look(kind, resident && textures[ti - 1].gl_target == kind ? textures[ti - 1].gl : seen_as, (s64)ti - 1, textures[ti - 1].depth); \
        glBindSampler((u32)k, si && !try_nosampler ? samplers[si - 1].gl : 0); \
        if (framing && named && (textures[named - 1].flags & 8)) nx2_log("[frame]     (unit %u: named texture %d, its memory %p, offset %x)\n", (u64)k, (s64)named - 1, (u64)textures[named - 1].mem, textures[named - 1].offset); \
        if (framing) \
            nx2_log("[frame]   texture unit %u: handle %x, texture %d (%dx%d, format %d, target %d, %d levels, channels from %u%u%u%u, OpenGL's %u), sampler %d (filters %u %u, compared %u)\n", \
                    (u64)k, handle, (s64)ti - 1, (s64)(ti ? textures[ti - 1].w : 0), (s64)(ti ? textures[ti - 1].h : 0), (s64)(ti ? textures[ti - 1].format : 0), \
                    (s64)(ti ? textures[ti - 1].target : 0), (s64)(ti ? textures[ti - 1].levels : 0), (u64)(ti ? textures[ti - 1].swizzle[0] : 0), \
                    (u64)(ti ? textures[ti - 1].swizzle[1] : 0), (u64)(ti ? textures[ti - 1].swizzle[2] : 0), (u64)(ti ? textures[ti - 1].swizzle[3] : 0), \
                    (u64)(ti ? textures[ti - 1].gl : 0), (s64)si - 1, (u64)(si ? samplers[si - 1].b.min : 0), (u64)(si ? samplers[si - 1].b.mag : 0), \
                    (u64)(si ? samplers[si - 1].b.compare : 0)); \
    } \
    if (trail > 0) nx2_log("[trail]   textures bound\n"); \
    for (int k = 0; k < s.program->nsamp; k++) { \
        const int slot = s.program->samp[k].slot, at = s.program->samp[k].offset; \
        u64 handle = 0; \
        if (s.uniforms[slot].ptr && (u64)at + 8 <= s.uniforms[slot].size) memcpy(&handle, s.uniforms[slot].ptr + at, 8); \
        const u32 named = texture_of[handle & 32767], ti = try_noalias ? named : target_newest(named), si = sampler_of[handle >> 32 & 4095]; \
        if (nx2_debug && s.draws < 12) \
            nx2_log("[nvn]   draw %u: sampler %d reads its handle at %d of slot %d (%p, %u bytes): %x -> texture %d, sampler %d\n", (u64)s.draws, (s64)k, \
                    (s64)at, (s64)slot, (u64)s.uniforms[slot].ptr, s.uniforms[slot].size, handle, (s64)ti - 1, (s64)si - 1); \
        glActiveTexture(GL_TEXTURE0 + (u32)k); \
        if (ti) { \
            texture_ready(&textures[ti - 1], (int)ti - 1); \
            if (s.offscreen && s.fbo >= 0 && fbos[s.fbo].depth_gl && textures[ti - 1].gl == fbos[s.fbo].depth_gl) s.reads_depth = 1; \
            const u32 target = textures[ti - 1].gl_target; \
            glBindTexture(target, textures[ti - 1].gl ? textures[ti - 1].gl : empty_texture(target)); \
        } else { \
            SAY(6, "[nvn] a draw's texture handle %x names no registered texture\n", handle); \
            glBindTexture(GL_TEXTURE_2D, 0); \
        } \
        if (si) sampler_ready(&samplers[si - 1]); \
        glBindSampler((u32)k, si && !try_nosampler ? samplers[si - 1].gl : 0); \
        if (framing && named && (textures[named - 1].flags & 8)) nx2_log("[frame]     (unit %u: named texture %d, its memory %p, offset %x)\n", (u64)k, (s64)named - 1, (u64)textures[named - 1].mem, textures[named - 1].offset); \
        if (framing) \
            nx2_log("[frame]   texture unit %u: handle %x, texture %d (%dx%d, format %d, target %d, %d levels, channels from %u%u%u%u, OpenGL's %u), sampler %d (filters %u %u, compared %u)\n", \
                    (u64)k, handle, (s64)ti - 1, (s64)(ti ? textures[ti - 1].w : 0), (s64)(ti ? textures[ti - 1].h : 0), (s64)(ti ? textures[ti - 1].format : 0), \
                    (s64)(ti ? textures[ti - 1].target : 0), (s64)(ti ? textures[ti - 1].levels : 0), (u64)(ti ? textures[ti - 1].swizzle[0] : 0), \
                    (u64)(ti ? textures[ti - 1].swizzle[1] : 0), (u64)(ti ? textures[ti - 1].swizzle[2] : 0), (u64)(ti ? textures[ti - 1].swizzle[3] : 0), \
                    (u64)(ti ? textures[ti - 1].gl : 0), (s64)si - 1, (u64)(si ? samplers[si - 1].b.min : 0), (u64)(si ? samplers[si - 1].b.mag : 0), \
                    (u64)(si ? samplers[si - 1].b.compare : 0)); \
    } \
    if (trail > 0) nx2_log("[trail]   textures by handle bound\n"); \
    const u64 tick3_ = armGetSystemTick(); \
    if (step_on > 0) step_put(submit_serial, (u64)(c - step_from_), op, s.program_id, s.fbo, 3); \
    spent.textures += tick3_ - tick2b_, spent.blocks += tick2b_ - tick2_; \
    /* (A draw that reads the depth it is also given as a target, and doesn't test against it, is drawn to the same colors with \
       no depth: read and drawn to at once, the host's GPU had the depth wrong over a part of the picture. A game \
       works out how far each pixel is so, and a quarter of its picture lay in shadow; 2026-11-24.) */ \
    if (s.depth_test && s.depth_write && s.offscreen && s.fbo >= 0 && fbos[s.fbo].depth != NO_TEXTURE) textures[fbos[s.fbo].depth].serial++; \
    if (s.reads_depth && !s.depth_test && s.offscreen && s.fbo >= 0 && fbos[s.fbo].n) { \
        const int last = fbo_last; \
        u32 colors_[8], where_[8]; \
        const u32 n_ = fbos[s.fbo].n; \
        memcpy(colors_, fbos[s.fbo].color, sizeof colors_), memcpy(where_, fbos[s.fbo].color_where, sizeof where_); \
        glBindFramebuffer(GL_FRAMEBUFFER, fbo_for(n_, colors_, where_, NO_TEXTURE, 0)); \
        fbo_last = last, s.undepthed = 1; \
    } else if (s.reads_depth) { \
        SAY(6, "[nvn] a draw reads the depth it also tests against (program %d): not followed, it may come out wrong\n", (s64)s.program_id); \
    } \
    if (nx2_vulkan && skins_said < 60 && (s.program->need[2] == 65536) && s.nattrib > 6) { \
        static u32 seen_[64], seens_; \
        int known_ = 0; \
        if (!skins_said) seens_ = 0; \
        for (u32 q_ = 0; q_ < seens_; q_++) known_ |= seen_[q_] == (u32)s.program_id; \
        if (!known_ && seens_ < 64) { \
            u64 hb_ = s.uniforms[2].size; \
            seen_[seens_++] = (u32)s.program_id, skins_said++; \
            nx2_log("[skin] program %d (%x): bones %u bytes at %p (written by the GPU %d), %u attributes; storage 3 %u at %p, 4 %u at %p; first instance %u\n", (s64)s.program_id, s.program->key[0], hb_, (u64)s.uniforms[2].ptr, (s64)gpu_wrote_any(s.uniforms[2].ptr, hb_), (u64)s.nattrib, s.storage[3].size, (u64)s.storage[3].ptr, s.storage[4].size, (u64)s.storage[4].ptr, (u64)s.first_instance); \
            for (u32 q_ = 0; q_ < s.nattrib && q_ < 16; q_++) { \
                const u32 a_ = s.attrib[q_], st_ = a_ >> 8 & 15, of_ = a_ >> 13 & 0xFFFF; \
                u32 w_[4] = {0}; \
                if (!(a_ & 255)) continue; \
                if (s.vertices[st_].ptr && s.vertices[st_].size >= of_ + 16 && pool_holds(s.vertices[st_].ptr + of_, 16)) memcpy(w_, s.vertices[st_].ptr + of_, 16); \
                nx2_log("[skin]   attribute %u: format %u, stream %u at %p + %u, %u bytes, stride %u, divisor %u, the GPU's %d: %x %x %x %x\n", (u64)q_, (u64)(a_ & 255), (u64)st_, (u64)s.vertices[st_].ptr, (u64)of_, s.vertices[st_].size, (u64)(u32)s.stream[st_], s.stream[st_] >> 32, (s64)(s.vertices[st_].ptr ? gpu_wrote_any(s.vertices[st_].ptr, 64) : 0), (u64)w_[0], (u64)w_[1], (u64)w_[2], (u64)w_[3]); \
            } \
        } \
    } \
    if (look_sky && s.fbo >= 0 && s.offscreen && fbos[s.fbo].n == 1 && fbos[s.fbo].color[0] < TEXTURES && textures[fbos[s.fbo].color[0]].format == 41 && textures[fbos[s.fbo].color[0]].w == 256) { \
        look_sky--; \
        GLint vp_[4] = {0}, cut_[4] = {0}; \
        glGetIntegerv(GL_VIEWPORT, vp_), glGetIntegerv(GL_SCISSOR_BOX, cut_); \
        nx2_log("[look] picture %u: a draw into the sky's map: program %d (%x, %x), %u vertices, viewport %d,%d %dx%d, scissor %u %d,%d %dx%d, channels %x, depth test %d, blending %d, cull %d\n", (u64)picture, (s64)s.program_id, s.program->key[0], s.program->key[1], \
                (u64)(last_vertex), (s64)vp_[0], (s64)vp_[1], (s64)vp_[2], (s64)vp_[3], (u64)glIsEnabled(GL_SCISSOR_TEST), (s64)cut_[0], (s64)cut_[1], (s64)cut_[2], (s64)cut_[3], (u64)channel_mask, (s64)s.depth_test, (s64)glIsEnabled(GL_BLEND), (s64)glIsEnabled(GL_CULL_FACE)); \
        for (u32 k_ = 0; k_ < 32; k_++) { \
            if (!s.program->need[k_]) continue; \
            const u32 *w_ = (const u32 *)s.uniforms[k_].ptr; \
            const u64 has_ = w_ && pool_holds(w_, s.uniforms[k_].size) ? s.uniforms[k_].size : 0; \
            nx2_log("[look]   uniform block %u: %u bytes needed, %u bound at %p (written by the GPU %d)\n", (u64)k_, (u64)s.program->need[k_], (u64)s.uniforms[k_].size, (u64)w_, (s64)(has_ ? gpu_wrote_any((const u8 *)w_, has_) : 0)); \
            for (u32 q_ = 0; q_ < 16 && q_ * 32 + 32 <= has_; q_++) \
                nx2_log("[look]     %u: %x %x %x %x %x %x %x %x\n", (u64)q_ * 8, (u64)w_[q_ * 8], (u64)w_[q_ * 8 + 1], (u64)w_[q_ * 8 + 2], (u64)w_[q_ * 8 + 3], (u64)w_[q_ * 8 + 4], (u64)w_[q_ * 8 + 5], (u64)w_[q_ * 8 + 6], (u64)w_[q_ * 8 + 7]); \
        } \
        for (int k_ = 0; k_ < s.program->ntex; k_++) { \
            const u64 h_ = s.tex[s.program->tex[k_][0]][s.program->tex[k_][1]]; \
            const u32 t_ = texture_of[h_ & 32767], m_ = sampler_of[h_ >> 32 & 4095]; \
            nx2_log("[look]   texture %d: handle %x, texture %d (%dx%dx%d, format %d, kind %x, read as %x), sampler %d\n", (s64)k_, h_, (s64)t_ - 1, (s64)(t_ ? textures[t_ - 1].w : 0), (s64)(t_ ? textures[t_ - 1].h : 0), (s64)(t_ ? textures[t_ - 1].depth : 0), \
                    (s64)(t_ ? textures[t_ - 1].format : 0), (u64)(t_ ? textures[t_ - 1].gl_target : 0), (u64)s.program->tex_kind[k_], (s64)m_ - 1); \
        } \
        for (u32 k_ = 0; k_ < s.nattrib && k_ < 4; k_++) { \
            const u32 st_ = s.attrib[k_] >> 8 & 15; \
            const u32 *w_ = (const u32 *)s.vertices[st_].ptr; \
            if (w_ && s.vertices[st_].size >= 48 && pool_holds(w_, 48)) nx2_log("[look]   attribute %u (%x): %x %x %x %x %x %x %x %x %x %x %x %x\n", (u64)k_, (u64)s.attrib[k_], (u64)w_[0], (u64)w_[1], (u64)w_[2], (u64)w_[3], (u64)w_[4], (u64)w_[5], (u64)w_[6], (u64)w_[7], (u64)w_[8], (u64)w_[9], (u64)w_[10], (u64)w_[11]); \
        } \
    } \
    ring_ready(); \
    for (u32 k = 0; k < 16; k++) { \
        const u32 a = k < s.nattrib ? s.attrib[k] : 0, format = a & 255, stream = a >> 8 & 15, offset = a >> 13 & 0xFFFF; \
        GLint parts = 0; /* (not "n": that is the draw's count of vertices, which this macro is given by name) */ \
        u32 type = 0; \
        GLboolean norm = 0; \
        int whole = 0; \
        const int wants = s.program->whole[k]; /* (how the program built has it: whole numbers, or not) */ \
        if (!format || !attrib_format(format, &parts, &type, &norm, &whole) || !s.vertices[stream].ptr) { \
            if (format && s.vertices[stream].ptr) SAY(6, "[nvn] a vertex attribute has format %u, which isn't known here: left out\n", (u64)format); \
            attrib_off(k, wants); \
            continue; \
        } \
        const u32 stride = (u32)s.stream[stream]; \
        /* (What OpenGL is given is never shorter than what the draw reads: a stream the game bound with fewer bytes than its     \
           vertices take is filled out with zeros. A game draws four vertices from streams of sixteen bytes, one     \
           vertex's worth; given as they were, the GPU read past them and its work failed, the game ending with the driver's      \
           "completion join failed". Found with the trail, 2026-11-24.) */ \
        u64 reads = (s.stream[stream] >> 32) || (u64)(last_vertex) * stride <= s.vertices[stream].size ? 0 : (u64)(last_vertex) * stride + 32; \
        if (reads > BUFFER_FILL_MOST) { \
            SAY(24, "[nvn] a draw (program %d) reads %u bytes of a vertex stream the game bound with %u (%u vertices, stride %u): filled out no further than %u\n", (s64)s.program_id, reads, s.vertices[stream].size, (u64)(last_vertex), (u64)stride, (u64)BUFFER_FILL_MOST); \
            reads = BUFFER_FILL_MOST; \
        } \
        u64 need = (u64)(last_vertex) * stride; \
        /* (A stream that goes on by the instance is read once for each of them, however few the vertices; and an attribute may lie \
           further in than a whole vertex is long. What lay past the end was zeros while each stream had a buffer of its own.) */ \
        const u32 by_ = (u32)(s.stream[stream] >> 32); \
        if (by_) need = (u64)((instances + by_ - 1) / by_) * stride; \
        if (need && offset >= stride) need += (u64)offset + 16; \
        if (!need || need > s.vertices[stream].size) need = s.vertices[stream].size; \
        if (!pool_holds(s.vertices[stream].ptr, need)) { \
            SAY(12, "[nvn] a draw's vertices (%u bytes at %p) aren't in memory the game gave: left out\n", need, (u64)s.vertices[stream].ptr); \
            attrib_off(k, wants); \
            continue; \
        } \
        if (reads > need) SAY(6, "[nvn] a draw reads %u bytes of a vertex stream the game bound with %u: filled out\n", reads, s.vertices[stream].size); \
        u32 begins_; \
        u32 from_ = 0; \
        if (nx2_vulkan) { /* (as much as the game bound, so far as it is the pool's: nothing of it is copied) */ \
            const u64 all_ = s.vertices[stream].size, left_ = all_ && pool_holds(s.vertices[stream].ptr, all_) ? all_ : need; \
            if (vk_way != 2) from_ = vk_direct(s.vertices[stream].ptr, left_, &begins_); \
            if (!from_) need = left_; \
        } \
        if (n_residents && !nx2_vulkan) { \
            Resident *r_ = resident_all(s.vertices[stream].ptr, need); \
            if (!r_) r_ = resident_join(s.vertices[stream].ptr, need); \
            if (r_) resident_check(r_), from_ = r_->gl, begins_ = (u32)(s.vertices[stream].ptr - r_->from), r_->used = picture, resident_bound++; \
            else resident_out(s.vertices[stream].ptr, need, 2); \
        } \
        if (!from_) from_ = buffer_kept(GL_ARRAY_BUFFER, s.vertices[stream].ptr, need, reads, s.vertices[stream].size, &begins_); \
        if (!nx2_vulkan && (wants != 0) != (whole != 0)) { \
            /* (the program was built for a draw that had this attribute the other way: not followed, the attribute is left out) */ \
            SAY(8, "[nvn] program %d: attribute %u is %s here, and the program was built with it %s: left out\n", (s64)s.program_id, (u64)k, whole ? "whole numbers" : "floats", wants ? "whole numbers" : "floats"); \
            attrib_off(k, wants); \
            continue; \
        } \
        attrib_on(k, from_, parts, type, norm, whole, stride, (u64)begins_ + offset, (u32)(s.stream[stream] >> 32)); \
    } \
    if (try_bones && s.nattrib > 6 && (s.attrib[6] & 255)) { \
        for (u32 k = 0; k < 16; k++) \
            if (s.program->need[k] == 65536) { \
                const u64 have_ = s.uniforms[k].ptr ? s.uniforms[k].size : 0; \
                bones_draws++; \
                if (!have_ || !pool_holds(s.uniforms[k].ptr, have_)) bones_none++; \
                else if (have_ >= 48) { \
                    float m[12]; \
                    int zero = 1, odd = 0; \
                    for (u64 at_ = 0; at_ + 48 <= have_; at_ += 48) { \
                        memcpy(m, s.uniforms[k].ptr + at_, 48); \
                        int z = 1; \
                        for (int i = 0; i < 12; i++) { \
                            if (m[i] != 0.0f) z = 0; \
                            if (m[i] != m[i] || m[i] > 1e7f || m[i] < -1e7f) odd = 1; \
                        } \
                        if (!z) zero = 0; \
                        else if (at_) odd = 1; /* (a bone that is all zero among others that aren't) */ \
                    } \
                    if (zero) bones_zero++; \
                    else if (odd) { \
                        bones_odd++; \
                        static u32 said_odd; \
                        if (said_odd++ < 24) { \
                            memcpy(m, s.uniforms[k].ptr, 48); \
                            nx2_log("[bones] program %d (%x), %u vertices: block %u (%u bytes at %p) has bones that are zero or wild; the first: %d %d %d %d, %d %d %d %d (thousandths)\n", \
                                    (s64)s.program_id, s.program->key[0], (u64)(last_vertex), (u64)k, have_, (u64)s.uniforms[k].ptr, (s64)(m[0] * 1000), (s64)(m[1] * 1000), \
                                    (s64)(m[2] * 1000), (s64)(m[3] * 1000), (s64)(m[4] * 1000), (s64)(m[5] * 1000), (s64)(m[6] * 1000), (s64)(m[7] * 1000)); \
                        } \
                    } \
                } \
            } \
        static const u8 *told[96]; \
        static u32 told_count; \
        const u32 a = s.attrib[6], format = a & 255, stream = a >> 8 & 15, offset = a >> 13 & 0xFFFF, stride = (u32)s.stream[stream]; \
        const u32 parts = format == 3 ? 1 : format == 15 ? 2 : format == 27 ? 3 : format == 39 ? 4 : 0; \
        const u8 *v = s.vertices[stream].ptr; \
        int known = 0; \
        for (u32 i = 0; i < told_count; i++) known |= told[i] == v; \
        if (parts && v && !known && told_count < 96 && stride && pool_holds(v, (u64)(last_vertex) * stride)) { \
            told[told_count++] = v; \
            u32 top = 0; \
            for (u32 i = 0; i < (u32)(last_vertex); i++) \
                for (u32 j = 0; j < parts; j++) \
                    if (v[(u64)i * stride + offset + j] > top) top = v[(u64)i * stride + offset + j]; \
            nx2_log("[bones] program %d (%x): %u vertices, bones up to %u (of %u parts); blocks:", (s64)s.program_id, s.program->key[0], (u64)(last_vertex), (u64)top, (u64)parts); \
            for (u32 k = 0; k < 16; k++) \
                if (s.program->need[k]) nx2_log(" %u: %u of %u at %p;", (u64)k, s.uniforms[k].ptr ? s.uniforms[k].size : 0, (u64)s.program->need[k], (u64)s.uniforms[k].ptr); \
            nx2_log("\n"); \
        } \
    }
    u32 op_before = 0;
    u64 op_tick = armGetSystemTick();
    step_open();
    const u64 *const step_from_ = c;
    if (count > 24) step_long = count > 2000;
    while (c < end) {
        const u32 op = (u32)*c++;
        if (step_on > 0) step_put(submit_serial, (u64)(c - step_from_), op, s.program_id, s.fbo, 0);
        if (gpu_whole && gpu_state == 1 && gpu_worth(op)) gpu_mark(s.fbo, s.program_id, op);
        {  // (each kind of command's time, for the line said every 600 pictures)
            const u64 now_ = armGetSystemTick();
            op_time[op_before & 63] += now_ - op_tick, op_count[op_before & 63]++, op_tick = now_, op_before = op;
        }
        if (trail > 0) {
            if (!--trail) nx2_log_wait(0);
            nx2_log("[trail] command %u (program %d)\n", (u64)op, (s64)s.program_id);
        }
        switch (op) {
        case OP_BLEND: {  // (of one target: each has its own way of blending)
            static const u32 how[6] = {GL_FUNC_ADD, GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT, GL_MIN, GL_MAX};
            const u64 b = *c++;
            const u32 target = (u32)(b & 7), ec = (u32)(b >> 40 & 255), ea = (u32)(b >> 48 & 255);
            glBlendFuncSeparatei(target, blend_factor(b >> 8 & 255), blend_factor(b >> 16 & 255), blend_factor(b >> 24 & 255), blend_factor(b >> 32 & 255));
            glBlendEquationSeparatei(target, how[ec < 6 ? ec : 1], how[ea < 6 ? ea : 1]);
            SAY(6, "[nvn] blending set: %x\n", b);
            break;
        }
        case OP_COLOR: {
            const u32 on = (u32)*c++;
            for (u32 k = 0; k < 8; k++) {
                if (on >> k & 1) glEnablei(GL_BLEND, k);
                else glDisablei(GL_BLEND, k);
            }
            break;
        }
        case OP_DEPTH_STENCIL: {
            const u64 d = *c++;
            s.depth_test = (int)(d & 1), s.depth_write = (int)(d >> 1 & 1);
            if (d & 1) glEnable(GL_DEPTH_TEST);
            else glDisable(GL_DEPTH_TEST);
            glDepthMask(d >> 1 & 1);
            const u32 func = (u32)(d >> 2 & 15);
            glDepthFunc(func >= 1 && func <= 8 ? GL_NEVER + func - 1 : GL_LESS);
            if (d >> 6 & 1) glEnable(GL_STENCIL_TEST);
            else glDisable(GL_STENCIL_TEST);
            for (u32 face = 0; face < 2; face++) {
                const u32 f = (u32)(d >> (8 + face * 4) & 15);
                s.stencil_func[face] = f >= 1 && f <= 8 ? GL_NEVER + f - 1 : GL_ALWAYS;
                glStencilFuncSeparate(face ? GL_BACK : GL_FRONT, s.stencil_func[face], (GLint)s.stencil_ref[face], s.stencil_vmask[face]);
                const u32 o = (u32)(d >> (16 + face * 9));
                glStencilOpSeparate(face ? GL_BACK : GL_FRONT, stencil_op(o & 7), stencil_op(o >> 3 & 7), stencil_op(o >> 6 & 7));
            }
            break;
        }
        case OP_POLYGON: {
            const u32 p = (u32)*c++, cull = p & 3;
            SAY(6, "[nvn] polygons: face culled %u, front face %u\n", (u64)cull, (u64)(p >> 2 & 1));
            if (cull) glEnable(GL_CULL_FACE), glCullFace(gl_face(cull));
            else glDisable(GL_CULL_FACE);
            glFrontFace((int)(p >> 2 & 1) != (origin_upper && !try_noflip) ? GL_CW : GL_CCW);  // (turned over with the picture: see build_translated)
            if (p >> 5 & 1) glEnable(GL_POLYGON_OFFSET_FILL);
            else glDisable(GL_POLYGON_OFFSET_FILL);
            break;
        }
        case OP_PROGRAM: {
            const u64 binding = *c++;
            const u32 id = (u32)binding, stages = (u32)(binding >> 32);
            Program *program = id < PROGRAMS && programs[id].used ? &programs[id] : NULL;
            for (unsigned stage = 0; stage < 2; stage++)
                if ((stages >> stage) & 1)
                    s.stages[stage] = program && (program->src[stage] || program->key[stage]) ? program : NULL;
            if (stages & 32) s.cprogram = program && program->lone_key ? (int)id + 1 : 0;  // (NVN's stage 5: compute)
            if (!(stages & 3)) break;
            s.program = pair_programs(s.stages[0], s.stages[1]);
            s.program_id = (int)id;
            break;
        }
        case OP_UPDATE: {  // bytes written into a buffer, in the commands' order: the address, how many, then the bytes themselves
            u8 *to = (u8 *)*c++;
            const u64 size = *c++;
            if (nx2_vulkan && size && (vk_way == 4 || gpu_wrote_any(to, size)) && pool_holds(to, size)) {
                u32 at_ = 0;
                const u32 name_ = vk_direct(to, size, &at_);
                if (glvk_update(name_, at_, size, c)) {
                    if (vk_way == 4) gpu_wrote(to, size);
                    c += (size + 7) / 8;
                    break;
                }
            }
            if (pool_holding((u64)to) && pool_holding((u64)to + size - 1)) memcpy(to, c, size), late_forget(to, size), resident_wrote(to, size), blocks_epoch++, nx2_vulkan ? (glvk_cache_lines((u64)to, size), glvk_cache_done()) : (void)0;
            for (u32 k = 0; k < FLOWN; k++)  // (what was given of the bytes written over is given anew when next drawn with)
                if (flown[k].turn == flow_turn && flown[k].ptr < to + size && to < flown[k].ptr + flown[k].have) flown[k].turn = 0;
            c += (size + 7) / 8;
            break;
        }
        case OP_UNIFORMS: {
            const u32 slot = (u32)*c++ & 31;
            s.uniforms[slot].ptr = (const u8 *)*c++;
            s.uniforms[slot].size = *c++;
            if (framing && slot == 4) nx2_log("[frame] bones' block bound: %u bytes at %p\n", s.uniforms[slot].size, (u64)s.uniforms[slot].ptr);
            break;
        }
        case OP_COPY_TO_TEXTURE: {
            const u8 *from = (const u8 *)*c++;
            const u32 ti = (u32)*c++, where = (u32)*c++;
            const int x = (int)(s32)*c++, y = (int)(s32)*c++, z = (int)(s32)*c++, w = (int)(s32)*c++, h = (int)(s32)*c++, d = (int)(s32)*c++;
            Texture *t = &textures[ti];
            const Format *f = format_of(t->format);
            static u32 said;
            if (!from || !f || !t->used) {
                if (said++ < 8) nx2_log("[nvn] a copy into texture %u (format %d) isn't done: its format isn't known here\n", (u64)ti, (s64)t->format);
                break;
            }
            t->dirty = 0;  // (what it is given now is its contents: the memory it was made over isn't read after)
            texture_ready(t, (int)ti);
            if (nx2_vulkan && f->given && f->bytes != 3 && d == 1 && !whole_kind(t->format) && w > 0 && h > 0 && gpu_wrote_any(from, (u64)w * (u64)h * f->bytes) && pool_holds(from, (u64)w * (u64)h * f->bytes)) {
                u32 at_ = 0;  // (the GPU itself writes there: it is the one to read it, when it has)
                const u32 name_ = vk_direct(from, (u64)w * (u64)h * f->bytes, &at_);
                if (glvk_copy_in(t->gl, where & 255, (where >> 8) + (u32)z, x, y, w, h, (u32)f->bytes, name_, at_)) {
                    t->dirty = 0, t->drawn_to = 1;
                    if (t->flags & 8) target_wrote(ti);
                    if (t->share) shared[t->share - 1].drawn = 1;
                    break;
                }
            }
            t->dirty = 0, t->drawn_to = 1;
            if (t->flags & 8) target_wrote(ti);
            if (t->share) shared[t->share - 1].drawn = 1;
            glBindTexture(t->gl_target, t->gl);
            const u32 bytes = (u32)((w + f->bw - 1) / f->bw) * (u32)((h + f->bh - 1) / f->bh) * f->bytes;
            for (int k = 0; k < (d > 0 ? d : 1); k++) level_give(t, f, (int)(where & 255), (int)(where >> 8) + z + k, x, y, w, h, from + (u64)bytes * (u32)k, bytes);
            // (a video's planes, one or two bytes a texel: what the bytes given come to, and which channels they are read from; for a video
            // that came out green, Silksong, 2026-11-29)
            if ((t->format == 1 || t->format == 13) && w >= 320 && h >= 160 && !(t->flags & 8)) {
                static u32 planes;
                if (planes < 24 || (planes < 4000 && !(planes % 200))) {
                    u64 sum[2] = {0, 0}, n = 0;
                    u32 lo = 255, hi = 0;
                    for (u64 at = 0; at + 1 < (u64)w * (u64)h * f->bytes; at += 254, n++) {
                        sum[0] += from[at], sum[1] += from[at + 1];
                        if (from[at] < lo) lo = from[at];
                        if (from[at] > hi) hi = from[at];
                    }
                    nx2_log("[nvn] a video's plane, texture %u (%dx%d, format %d) from %p: bytes %u to %u, averages %u and %u; its channels are read from %u %u %u %u; OpenGL's %u, shared %d (error %x)\n", (u64)ti, (s64)w, (s64)h,
                            (s64)t->format, (u64)from, (u64)lo, (u64)hi, n ? sum[0] / n : 0, n ? sum[1] / n : 0, (u64)t->swizzle[0], (u64)t->swizzle[1], (u64)t->swizzle[2], (u64)t->swizzle[3], (u64)t->gl,
                            (s64)t->share, (u64)glGetError());
                }
                planes++;
            }
            const u32 error = glGetError();
            if (said < 300) said++, nx2_log("[nvn] a copy into texture %u: level %u, at %d,%d,%d, %dx%dx%d, format %d%s\n", (u64)ti, (u64)(where & 255), (s64)x, (s64)y, (s64)z, (s64)w, (s64)h, (s64)d, (s64)t->format, error ? ": OpenGL REFUSED it" : "");
            break;
        }
        case OP_COPY_TEXTURE: {  // part of one texture into part of another, of the same size
            const u32 si = (u32)*c++, sw = (u32)*c++, di = (u32)*c++, dw = (u32)*c++;
            int b[12];
            for (int k = 0; k < 12; k++) b[k] = (int)(s32)*c++;
            Texture *from = &textures[si], *to = &textures[di];
            static u32 said;
            if (!from->used || !to->used) break;
            // (To another size, a game's way of making a picture's smaller copies: through two framebuffers. It was left undone at
            // first, and a game made seven such copies a picture, its depth and color at a half and a quarter; 2026-11-27.)
            if ((b[3] != b[9] || b[4] != b[10]) && !try_noclear) {
                const int deep = from->format >= F_DEPTH16 && from->format <= F_DEPTH32F_STENCIL8, deep_to = to->format >= F_DEPTH16 && to->format <= F_DEPTH32F_STENCIL8;
                static u32 said_sized;
                if (deep != deep_to) {
                    if (said_sized++ < 20) nx2_log("[nvn] a copy from texture %u (format %d) to texture %u (format %d), to another size, isn't done: one is depth and the other isn't\n", (u64)si, (s64)from->format, (u64)di, (s64)to->format);
                    break;
                }
                texture_ready(from, (int)si);
                to->dirty = 0;
                texture_ready(to, (int)di);
                to->dirty = 0, to->drawn_to = 1;
                if (to->share) shared[to->share - 1].drawn = 1;
                GLint was_draw = 0, was_read = 0;
                const int last = fbo_last;
                const GLboolean cut = glIsEnabled(GL_SCISSOR_TEST);
                const u32 w_from = (sw & 255) | (sw >> 8) << 16, w_to = (dw & 255) | (dw >> 8) << 16;
                glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &was_draw);
                glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &was_read);
                const u32 f_from = deep ? fbo_for(0, NULL, NULL, si, w_from) : fbo_for(1, &si, &w_from, NO_TEXTURE, 0);
                const u32 f_to = deep ? fbo_for(0, NULL, NULL, di, w_to) : fbo_for(1, &di, &w_to, NO_TEXTURE, 0);
                target_wrote(di);
                while (glGetError()) {
                }
                glBindFramebuffer(GL_READ_FRAMEBUFFER, f_from);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, f_to);
                if (cut) glDisable(GL_SCISSOR_TEST);
                if (!deep) glColorMaski(0, 1, 1, 1, 1);
                glBlitFramebuffer(b[0], b[1], b[0] + b[3], b[1] + b[4], b[6], b[7], b[6] + b[9], b[7] + b[10], deep ? GL_DEPTH_BUFFER_BIT : GL_COLOR_BUFFER_BIT, deep ? GL_NEAREST : GL_LINEAR);
                const u32 error = glGetError();
                if (!deep) glColorMaski(0, channel_mask & 1, channel_mask >> 1 & 1, channel_mask >> 2 & 1, channel_mask >> 3 & 1);
                if (cut) glEnable(GL_SCISSOR_TEST);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, (u32)was_read);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (u32)was_draw);
                fbo_last = last;
                if (said_sized++ < 20) nx2_log("[nvn] a copy from texture %u (format %d) to texture %u (format %d): %dx%d into %dx%d%s (OpenGL's error %x)\n", (u64)si, (s64)from->format, (u64)di, (s64)to->format, (s64)b[3], (s64)b[4], (s64)b[9], (s64)b[10], error ? ": OpenGL REFUSED it" : "", (u64)error);
                break;
            }
            if (b[3] != b[9] || b[4] != b[10]) {
                if (said++ < 40) nx2_log("[nvn] a copy from texture %u to texture %u isn't done: %dx%d into %dx%d, and a copy to another size isn't had yet\n", (u64)si, (u64)di, (s64)b[3], (s64)b[4], (s64)b[9], (s64)b[10]);
                break;
            }
            texture_ready(from, (int)si);
            to->dirty = 0;  // (what it is given now is its contents, as with a copy from a buffer)
            texture_ready(to, (int)di);
            to->dirty = 0, to->drawn_to = 1;
            if (to->share) shared[to->share - 1].drawn = 1;
            const int sz = from->gl_target == GL_TEXTURE_2D ? 0 : (int)(sw >> 8) + b[2], dz = to->gl_target == GL_TEXTURE_2D ? 0 : (int)(dw >> 8) + b[8];
            while (glGetError()) {
            }
            glCopyImageSubData(from->gl, from->gl_target, (GLint)(sw & 255), b[0], b[1], sz, to->gl, to->gl_target, (GLint)(dw & 255), b[6], b[7], dz, b[3], b[4], b[5] > 0 ? b[5] : 1);
            const u32 error = glGetError();
            if (said < 40) said++, nx2_log("[nvn] a copy from texture %u (format %d, level %u) to texture %u (format %d, level %u): %dx%dx%d from %d,%d,%d to %d,%d,%d%s\n", (u64)si, (s64)from->format, (u64)(sw & 255), (u64)di, (s64)to->format, (u64)(dw & 255), (s64)b[3], (s64)b[4], (s64)b[5], (s64)b[0], (s64)b[1], (s64)sz, (s64)b[6], (s64)b[7], (s64)dz, error ? ": OpenGL REFUSED it" : "");
            break;
        }
        case OP_IMAGE: {
            const u64 binding = *c++, handle = *c++;
            if ((u32)binding < 8) s.img[(u32)binding] = handle;
            break;
        }
        // A draw whose numbers the game leaves in a buffer for the GPU to read (nvnCommandBufferDrawElementsIndirect): how many
        // indices, how many instances, the first index, the vertex its indices count from, the first instance. A game's world
        // has a compute shader decide what is seen and write those numbers; the draws that read them weren't had here, and
        // what they draw was missing (2026-11-27). The numbers are read as the list is run, after the compute shaders before
        // it have been, and the draw is made as one with indices.
        case OP_DRAW_INDIRECT: {
            const u32 prim = (u32)*c++, type = (u32)*c++;
            const u64 index_buffer = *c++;
            const u32 *numbers = (const u32 *)*c++;
            static u32 said;
            if (!numbers || !pool_holds(numbers, 20)) {
                if (said++ < 8) nx2_log("[nvn] an indirect draw's numbers (at %p) aren't in memory the game gave: left out\n", (u64)numbers);
                break;
            }
            if (n_residents) { Resident *const r_ = resident_any((const u8 *)numbers, 20); if (r_) resident_fetch(r_, 3); }
            if (nx2_vulkan && prim != 7) {
                // (Read by the GPU as it comes to the draw, what steps before it wrote too. Only where its vertices and instances begin is read here,
                // which the shader is told and steps don't change.)
                u32 at_ = 0;
                const u32 name_ = vk_direct(numbers, 20, &at_);
                if (name_) {
                    const u64 made_[5] = {OP_DRAW_ELEMENTS, (u64)prim | (u64)numbers[3] << 32, type, 3, index_buffer};
                    s.first_instance = numbers[4];
                    vk_numbers_there = 1;
                    glvk_indirect(name_, at_, gpu_wrote_any((const u8 *)numbers, 20) ? 12 : 0);
                    h_run(made_, 5);
                    vk_numbers_there = 0;
                    glvk_indirect(0, 0, 0);
                    break;
                }
            }
            const u32 count = numbers[0], instances = numbers[1], first = numbers[2], base_vertex = numbers[3], first_instance = numbers[4];
            if (said < 24) said++, nx2_log("[nvn] an indirect draw: %u indices, %u instances, from index %u, vertex %d, instance %u\n", (u64)count, (u64)instances, (u64)first, (s64)(s32)base_vertex, (u64)first_instance);
            if (!count || !instances || count > (16u << 20) || instances > 65536 || (u64)count * instances > (256u << 20)) break;
            const u32 size = type == 0 ? 1 : type == 1 ? 2 : 4;
            const u64 made[5] = {OP_DRAW_ELEMENTS, (u64)(prim | (instances > 1 ? instances << 8 : 0)) | (u64)base_vertex << 32, type, count, index_buffer + (u64)first * size};
            s.first_instance = first_instance;
            h_run(made, 5);
            break;
        }
        case OP_COPY_BUFFER:    // bytes of one buffer into another, in the commands' order
        case OP_FILL_BUFFER: {  // a buffer filled with a word
            const int fill = op == OP_FILL_BUFFER;
            const u64 from = *c++;
            u8 *to = (u8 *)*c++;
            const u64 size = *c++;
            if (!to || !size || !pool_holds(to, size) || (!fill && !pool_holds((const void *)from, size))) {
                SAY(8, "[nvn] a buffer's %s of %u bytes to %p isn't in memory the game gave: left out\n", fill ? "filling" : "copy", size, (u64)to);
                break;
            }
            if (nx2_vulkan) {  // (in the commands' order, after what the GPU has written there and before what reads it)
                u32 a_ = 0, b_ = 0;
                const u32 to_ = vk_direct(to, size, &b_), from_ = fill || !to_ ? 0 : vk_direct((const void *)from, size, &a_);
                if (fill ? glvk_fill(to_, b_, size & ~3ull, (u32)from) : glvk_copy(from_, a_, to_, b_, size)) {
                    gpu_wrote(to, size);
                    break;
                }
            }
            if (n_residents) {
                if (!fill) { Resident *const r_ = resident_any((const u8 *)from, size); if (r_) resident_fetch(r_, 4); }
                resident_wrote(to, size);
            }
            if (fill)
                for (u64 k = 0; k + 4 <= size; k += 4) *(u32 *)(to + k) = (u32)from;
            else memmove(to, (const void *)from, size);
            if (nx2_vulkan) glvk_cache_lines((u64)to, size), glvk_cache_done();
            blocks_epoch++;
            for (u32 k = 0; k < FLOWN; k++)
                if (flown[k].turn == flow_turn && flown[k].ptr < to + size && to < flown[k].ptr + flown[k].have) flown[k].turn = 0;
            break;
        }
        case OP_COPY_FROM_TEXTURE: {  // part of a texture into a buffer, its rows one after the other
            const u32 ti = (u32)*c++, where = (u32)*c++;
            const int x = (int)(s32)*c++, y = (int)(s32)*c++, w = (int)(s32)*c++, h = (int)(s32)*c++;
            u8 *to = (u8 *)*c++;
            Texture *t = &textures[ti];
            const Format *f = format_of(t->format);
            const u64 bytes = f && w > 0 && h > 0 ? (u64)w * (u64)h * f->bytes : 0;
            if (!t->used || !bytes || !f->given || t->window || !pool_holds(to, bytes)) {
                SAY(8, "[nvn] a copy out of texture %u (format %d, %dx%d) isn't done\n", (u64)ti, (s64)t->format, (s64)w, (s64)h);
                break;
            }
            texture_ready(t, (int)ti);
            if (nx2_vulkan) {
                u32 at_ = 0;
                const u32 name_ = vk_direct(to, bytes, &at_);
                if (glvk_copy_out(t->gl, where & 0xFFFF, where >> 16 & 0x7FFF, x, y, w, h, (u32)f->bytes, name_, at_)) gpu_wrote(to, bytes);
                else SAY(12, "[nvn] a copy out of texture %u (format %d, %dx%d) isn't done over Vulkan\n", (u64)ti, (s64)t->format, (s64)w, (s64)h);
                break;
            }
            GLint was = 0;
            const int last = fbo_last, drawn_to = t->drawn_to, drawn = t->share ? shared[t->share - 1].drawn : 0;
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &was);
            while (glGetError()) {
            }
            glBindFramebuffer(GL_FRAMEBUFFER, fbo_for(1, &ti, &where, NO_TEXTURE, 0));
            target_wrote(ti);
            t->drawn_to = drawn_to;
            if (t->share) shared[t->share - 1].drawn = drawn;
            GLint align = 4;
            glGetIntegerv(GL_PACK_ALIGNMENT, &align);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(x, y, w, h, f->given, f->type, to);
            glPixelStorei(GL_PACK_ALIGNMENT, align);
            const u32 error = glGetError();
            glBindFramebuffer(GL_FRAMEBUFFER, (u32)was);
            fbo_last = last;
            SAY(12, "[nvn] a copy out of texture %u (format %d): %d,%d %dx%d (OpenGL's error %x)\n", (u64)ti, (s64)t->format, (s64)x, (s64)y, (s64)w, (s64)h, (u64)error);
            break;
        }
        case OP_DRAW_ARRAYS_INDIRECT: {  // (the vertices, the instances, the first vertex, the first instance)
            const u32 prim = (u32)*c++;
            const u32 *n = (const u32 *)*c++;
            if (nx2_vulkan && prim != 7 && pool_holds(n, 16)) {
                u32 at_ = 0;
                const u32 name_ = vk_direct(n, 16, &at_);
                if (name_) {
                    const u64 made_[4] = {OP_DRAW_ARRAYS, (u64)prim, n[2], 3};
                    s.first_instance = n[3];
                    glvk_indirect(name_, at_, gpu_wrote_any((const u8 *)n, 16) ? 8 : 0);
                    h_run(made_, 4);
                    glvk_indirect(0, 0, 0);
                    break;
                }
            }
            if (n_residents) { Resident *const r_ = resident_any((const u8 *)n, 16); if (r_) resident_fetch(r_, 3); }
            if (!pool_holds(n, 16) || !n[0] || !n[1] || n[0] > (16u << 20) || n[1] > 65536 || (u64)n[0] * n[1] > (256u << 20)) break;
            const u64 made[4] = {OP_DRAW_ARRAYS, (u64)(prim | (n[1] > 1 ? n[1] << 8 : 0)), n[2], n[0]};
            s.first_instance = n[3];
            h_run(made, 4);
            break;
        }
        case OP_DISPATCH_INDIRECT: {
            const u32 *n = (const u32 *)*c++;
            if (nx2_vulkan && pool_holds(n, 12)) {  // (how many groups: the GPU reads that itself, what a step before it wrote too)
                static const u64 made_[4] = {OP_DISPATCH, 1, 1, 1};
                vk_step_from = n;
                h_run(made_, 4);
                vk_step_from = NULL;
                break;
            }
            if (n_residents) { Resident *const r_ = resident_any((const u8 *)n, 12); if (r_) resident_fetch(r_, 3); }
            if (!pool_holds(n, 12) || n[0] > 65535 || n[1] > 65535 || n[2] > 65535 || (u64)n[0] * n[1] * n[2] > (1u << 24)) break;
            const u64 made[4] = {OP_DISPATCH, n[0], n[1], n[2]};
            h_run(made, 4);
            break;
        }
        case OP_XFB_BUFFER: {
            const u32 k = (u32)*c++ & 3;
            xfb[k].ptr = (u8 *)*c++, xfb[k].size = *c++, xfb[k].done = 0;
            break;
        }
        case OP_XFB_ON:
            xfb_on = (int)*c++;
            if (xfb_on)
                for (u32 k = 0; k < 4; k++) xfb[k].done = 0;
            break;
        case OP_DEPTH_CLAMP: {
            static int has = -1;
            const u64 on = *c++;
            if (has < 0) {
                const char *ext = nx2_vulkan ? "GL_EXT_depth_clamp" : (const char *)glGetString(GL_EXTENSIONS);
                has = ext && (strstr(ext, "GL_EXT_depth_clamp") || strstr(ext, "GL_ARB_depth_clamp"));
                nx2_log("[nvn] the game has depths kept at the near and far planes: %s\n", has ? "the host's OpenGL can" : "the host's OpenGL can't");
            }
            if (has && on) glEnable(0x864F);
            else if (has) glDisable(0x864F);
            break;
        }
        case OP_DISCARD:  // (draws are left out; clears and copies aren't. Transform feedback goes on: that is what it is for.)
            s.discard = (int)*c++;
            break;
        case OP_RESTART:  // (on, or not; the index that begins a strip anew)
            s.restart = (int)*c++;
            s.restart_index = (u32)*c++;
            break;
        case OP_FIRST_INSTANCE:
            s.first_instance = (u32)*c++;
            break;
        case OP_C_UNIFORMS: {
            const u32 slot = (u32)*c++ & 15;
            s.cuniforms[slot].ptr = (const u8 *)*c++;
            s.cuniforms[slot].size = *c++;
            break;
        }
        case OP_C_STORAGE: {
            const u32 slot = (u32)*c++ & 15;
            s.cstorage[slot].ptr = (const u8 *)*c++;
            s.cstorage[slot].size = *c++;
            break;
        }
        case OP_C_TEXTURE: {
            const u32 slot = (u32)*c++ & 31;
            s.ctex[slot] = *c++;
            break;
        }
        // A compute dispatch: the program's shader run so many groups of times, on the game's buffers. Each storage buffer it
        // reads is given to OpenGL from the game's memory before, and each it writes is copied back into the game's memory
        // after: the game, and its other shaders, find the results where the console's GPU would have put them. (A game's
        // world: its lights are sorted into the screen's tiles so, and the places of what it draws many of worked out; with
        // none of it done the scene was lit by no light and its many-times-drawn things were huge triangles; 2026-11-27.)
        case OP_DISPATCH: {
            int gx = (int)(s32)*c++, gy = (int)(s32)*c++, gz = (int)(s32)*c++;
            Program *cp = s.cprogram > 0 && (u32)s.cprogram <= PROGRAMS ? &programs[s.cprogram - 1] : NULL;
            const u64 step0_ = armGetSystemTick();
            blocks_epoch++;
            if (nx2_vulkan && cp && cp->lone_key && cp->cstate >= 0) {
                static OwnStep steps_[1024];
                if (!cp->cstate) {
                    u32 five[5] = {1, 1, 1, 0, 0}, head_ = 0;
                    OwnStep told_;
                    memcpy(five, cp->lone_control + 0x748, 12), memcpy(five + 3, cp->lone_control + 0x710, 4), memcpy(five + 4, cp->lone_control + 0x754, 4);
                    memcpy(&head_, cp->lone_raw, 4);
                    const int bare_ = head_ != 0x12345679;
                    const u8 *raw_ = cp->lone_raw;
                    if (bare_) {  // (a header is put before its code)
                        u8 *whole_ = malloc((size_t)cp->lone_size + 0x100);
                        head_ = 0x12345679;
                        if (whole_) memset(whole_, 0, 0x100), memcpy(whole_, &head_, 4), memcpy(whole_ + 0x100, cp->lone_raw, cp->lone_size);
                        raw_ = whole_;
                    }
                    const u32 constants_ = cp->lone_constants && cp->lone_constants < cp->lone_size ? cp->lone_constants + (bare_ ? 0x100 : 0) : 0;
                    const u32 id_ = raw_ ? glvk_step(cp->lone_key, raw_, cp->lone_size + (bare_ ? 0x100 : 0), constants_, 0x100, five, &told_) : 0;
                    cp->cgl = id_, cp->cstate = id_ ? 1 : -1;
                    if (id_ && id_ < 1024) steps_[id_] = told_;
                    if (id_) SAY(40, "[nvn] program %d's compute shader (%x) is made straight into Vulkan: %u uniform blocks, %u storage blocks, %u textures\n", (s64)s.cprogram - 1, cp->lone_key, (u64)told_.blocks, (u64)told_.storages, (u64)told_.units);
                    else SAY(12, "[nvn] program %d's compute shader (%x) couldn't be made into Vulkan's: its steps aren't done\n", (s64)s.cprogram - 1, cp->lone_key);
                }
                if (cp->cstate < 0) break;
                const OwnStep *const os = &steps_[cp->cgl & 1023];
                static u8 vbank[4096];
                const u32 align_ = glvk_storage_align();
                memset(vbank, 0, sizeof vbank);
                { const u32 groups_[3] = {vk_step_from ? vk_step_from[0] : (u32)gx, vk_step_from ? vk_step_from[1] : (u32)gy, vk_step_from ? vk_step_from[2] : (u32)gz}; memcpy(vbank + 0x200, groups_, 12); }
                int left_ = 0;
                for (u32 k = 0; k < os->storages && k < 16; k++) {
                    const int slot = os->storage[k].slot;
                    const u8 *ptr = slot >= 32 ? s.cuniforms[slot - 32].ptr : slot >= 0 ? s.cstorage[slot].ptr : NULL;
                    const u64 size = slot >= 32 ? s.cuniforms[slot - 32].size : slot >= 0 ? s.cstorage[slot].size : 0;
                    u32 at_ = 0;
                    const u32 off_ = (u32)((u64)ptr & (align_ - 1));  // (the shader takes away where it begins, but for what is less than a block may begin at)
                    const u32 name_ = ptr && size && size <= (1u << 30) && pool_holds(ptr, size) ? vk_direct(ptr - off_, size + off_, &at_) : 0;
                    glvk_step_storage(k, name_, at_, name_ ? (u32)size + off_ : 0);
                    const u32 whole_ = (u32)size;
                    if (os->storage[k].offset + 12u <= sizeof vbank && name_) memcpy(vbank + os->storage[k].offset, &off_, 4), memcpy(vbank + os->storage[k].offset + 8, &whole_, 4);
                    if (!name_ && slot >= 0 && size) left_ = 1;
                    if (!name_) SAY(12, "[nvn] a step (program %d) has no storage at binding %u (the game's %s %d, %u bytes at %p)%s\n", (s64)s.cprogram - 1, (u64)k, slot >= 32 ? "uniform block" : "buffer", (s64)(slot >= 32 ? slot - 32 : slot), size, (u64)ptr,
                                    left_ ? ": the GPU can't have it as it is, the step is left out" : ": an empty one");
                }
                if (left_) break;
                for (u32 k = 0; k < os->blocks; k++) {
                    const u32 n_ = os->block[k];
                    if (n_ == 0) glvk_step_numbers(0, vbank, sizeof vbank);
                    else if (n_ == 1) {
                        const int own_ = cp->lone_constants && cp->lone_constants < cp->lone_size;
                        glvk_step_numbers(1, own_ ? cp->lone_raw + cp->lone_constants : NULL, own_ ? cp->lone_size - cp->lone_constants : 0);
                    } else if (n_ >= 3 && n_ < 19 && s.cuniforms[n_ - 3].ptr && pool_holds(s.cuniforms[n_ - 3].ptr, s.cuniforms[n_ - 3].size)) {
                        const u8 *const ptr_ = s.cuniforms[n_ - 3].ptr;
                        const u64 size_ = s.cuniforms[n_ - 3].size;
                        u32 at_ = 0;
                        const u32 name_ = !((u64)ptr_ & 255) && gpu_wrote_any(ptr_, size_) ? vk_direct(ptr_, size_, &at_) : 0;
                        if (name_) glvk_step_block(n_, name_, at_, size_ < 65536 ? (u32)size_ : 65536);
                        else glvk_step_numbers(n_, ptr_, size_ < 65536 ? (u32)size_ : 65536);
                    } else glvk_step_numbers(n_, NULL, 0);
                }
                for (u32 k = 0; k < os->units && k < 16; k++) {
                    u64 handle = 0;
                    const u32 bank_ = os->unit[k].bank, at_ = os->unit[k].at, index_ = os->unit[k].index;
                    if (bank_) {
                        if (bank_ <= 16 && s.cuniforms[bank_ - 1].ptr && at_ + 8u <= s.cuniforms[bank_ - 1].size && pool_holds(s.cuniforms[bank_ - 1].ptr + at_, 8)) memcpy(&handle, s.cuniforms[bank_ - 1].ptr + at_, 8);
                    } else if (index_ >= SEPARATE_FROM) {
                        const u32 apart_ = index_ - SEPARATE_FROM;
                        if (apart_ < SEPARATES && (s.tex[2][index_] & 0xFFFFF) < 32768) handle = (s.tex[2][index_] & 0x7FFF) | (u64)s.samp[2][apart_] << 32;
                    } else if (index_ < 32) handle = s.ctex[index_];
                    const u32 ti = texture_of[handle & 32767], si = sampler_of[handle >> 32 & 4095], kind_ = os->unit[k].gl_kind;
                    u32 gl_ = 0;
                    if (ti) {
                        texture_ready(&textures[ti - 1], (int)ti - 1);
                        gl_ = vk_view((u32)handle & 32767, &textures[ti - 1], &textures[ti - 1], kind_);
                        if (!gl_) gl_ = textures[ti - 1].gl && textures[ti - 1].gl_target != kind_ ? texture_as(&textures[ti - 1], kind_) : textures[ti - 1].gl;
                    }
                    if (si) sampler_ready(&samplers[si - 1]);
                    glvk_step_unit(k, gl_ ? gl_ : empty_texture(kind_), si ? samplers[si - 1].gl : 0);
                }
                u32 from_at_ = 0;
                const u32 from_name_ = vk_step_from ? vk_direct(vk_step_from, 12, &from_at_) : 0;
                if (vk_step_from && !from_name_) gx = (int)vk_step_from[0], gy = (int)vk_step_from[1], gz = (int)vk_step_from[2];
                vk_step_from = NULL;
                static u32 vk_steps, vk_left;
                if ((from_name_ || (gx > 0 && gy > 0 && gz > 0)) && glvk_step_run(cp->cgl, (u32)gx, (u32)gy, (u32)gz, from_name_, from_at_)) {
                    vk_steps++;
                    for (u32 k = 0; k < os->storages && k < 16; k++) {
                        const int slot = os->storage[k].slot;
                        if (os->storage[k].written && slot >= 0 && slot < 16 && s.cstorage[slot].ptr) gpu_wrote(s.cstorage[slot].ptr, s.cstorage[slot].size);
                    }
                } else vk_left++;
                if ((vk_steps + vk_left) % 4096 == 1) nx2_log("[nvn] steps of compute handed to Vulkan: %u, left out %u\n", (u64)vk_steps, (u64)vk_left);
                break;
            }
            vk_step_from = NULL;
            if (nx2_vulkan || !cp || !cp->lone_key || gx <= 0 || gy <= 0 || gz <= 0) {
                static u32 skipped;
                if (++skipped > 6 && !(skipped & (skipped - 1))) nx2_log("[nvn] %u compute dispatches not done so far (%d x %d x %d groups the last)\n", (u64)skipped, (s64)gx, (s64)gy, (s64)gz);
                SAY(6, "[nvn] a compute dispatch with no compute program bound (%d): not done\n", (s64)s.cprogram - 1);
                break;
            }
            {
                static int probed;
                if (!probed) probed = 1, subgroup_probe();
            }
            if (!cp->cstate) compute_build(cp, s.cprogram - 1);
            if (cp->cstate < 0) break;
            static u32 cubo[18], csbo[16], cbank;
            static u8 csbo_given[16];
            static u8 *csbo_map[16];  // (it has storage that can't be given anew)
            static u8 bank[4096];
            static const u8 nothing[4096];
            if (!cbank) glGenBuffers(1, &cbank), glGenBuffers(18, cubo), glGenBuffers(16, csbo);
            memset(bank, 0, sizeof bank);
            { const u32 groups_[3] = {(u32)gx, (u32)gy, (u32)gz}; memcpy(bank + 0x200, groups_, 12); }
            u64 part_[8] = {0}, tick_ = armGetSystemTick();  // (built, errors, looked up, checked, taken out, given small, given large, uniforms)
            part_[0] = tick_ - step0_;
#define PART(k) (part_[k] -= tick_, tick_ = armGetSystemTick(), part_[k] += tick_)
            while (glGetError()) {
            }
            PART(1);
            const u8 *from[16] = {0};
            u64 sizes[16] = {0};
            Resident *stays[16] = {0};
            // (room in the ring for all of a step's blocks before the first is put there: 18 of 64 KB at most, and its storage)
            if (ring_state > 0 && ring_at + (20u << 20) / 10 > RING_ROOM) ring_turns();
            for (u32 k = 0; k < cp->cn_ssbo; k++) {
                const int slot = cp->c_ssbo[k].slot;
                const u8 *ptr = slot >= 32 ? s.cuniforms[slot - 32].ptr : slot >= 0 ? s.cstorage[slot].ptr : NULL;
                const u64 size = slot >= 32 ? s.cuniforms[slot - 32].size : slot >= 0 ? s.cstorage[slot].size : 0;
                const int have = ptr && size && size <= (256u << 20) && pool_holds(ptr, size);
                from[k] = have ? ptr : NULL, sizes[k] = have ? size : 0;
                Resident *const stays_ = !have || try_nolater || plain_buffers ? NULL : cp->c_ssbo[k].written ? resident_for(ptr, size) : resident_all(ptr, size) ? resident_all(ptr, size) : resident_join(ptr, size);
                stays[k] = NULL;
                if (have && cp->c_ssbo[k].offset + 12u <= sizeof bank) {
                    const u32 length_ = (u32)size;
                    memcpy(bank + cp->c_ssbo[k].offset + 8, &length_, 4);
                }
                PART(2);
                if (stays_ && !((ptr - stays_->from) & 15)) {
                    resident_check(stays_), stays_->used = picture, resident_bound++;
                    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, cp->c_ssbo[k].binding, stays_->gl, (GLintptr)(ptr - stays_->from), (GLsizeiptr)size);
                    stays[k] = stays_;
                    PART(3);
                    continue;
                }
                if (have && n_residents) resident_out(ptr, size, 5);
                PART(4);
                if (!cp->c_ssbo[k].written && (!have || size <= 65536)) {  // (only read, or nothing)
                    u32 ring_at_ = 0;
                    const u32 room_ = have ? ((u32)size + 15) & ~15u : 256, gl_ = ring_piece(ptr, have ? (u32)size : 0, room_, &ring_at_);
                    if (gl_) {
                        glBindBufferRange(GL_SHADER_STORAGE_BUFFER, cp->c_ssbo[k].binding, gl_, (GLintptr)ring_at_, (GLsizeiptr)room_);
                        PART(5);
                        continue;
                    }
                }
                if (!csbo[k]) glGenBuffers(1, &csbo[k]);
                glBindBuffer(GL_SHADER_STORAGE_BUFFER, csbo[k]);
                if (buffer_storage && (!have || size <= 4096)) {
                    // (small: a new one each time, written as it is made, so that nothing is copied or waited for; the old one is let go
                    // once the picture has been shown)
                    if (csbo_given[k]) bury(csbo[k]), glGenBuffers(1, &csbo[k]), glBindBuffer(GL_SHADER_STORAGE_BUFFER, csbo[k]);
                    const u32 room_ = have ? (u32)(size + 15) & ~15u : (u32)sizeof nothing;
                    buffer_storage(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)room_, NULL, GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | 0x0040 | 0x0080);
                    u8 *map_ = glGetError() ? NULL : glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)room_, GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | 0x0040 | 0x0080);
                    if (map_) memcpy(map_, have ? (const void *)ptr : (const void *)nothing, have ? size : sizeof nothing);
                    csbo_given[k] = 1, csbo_map[k] = map_;
                } else {
                    if (csbo_given[k]) bury(csbo[k]), glGenBuffers(1, &csbo[k]), glBindBuffer(GL_SHADER_STORAGE_BUFFER, csbo[k]), csbo_given[k] = 0, csbo_map[k] = NULL;
                    glBufferData(GL_SHADER_STORAGE_BUFFER, have ? (GLsizeiptr)size : (GLsizeiptr)sizeof nothing, have ? (const void *)ptr : (const void *)nothing, GL_DYNAMIC_COPY);
                }
                glBindBufferBase(GL_SHADER_STORAGE_BUFFER, cp->c_ssbo[k].binding, csbo[k]);
                PART(6);
                // (the driver's constants: the buffer's address, which the shader takes away again from what it adds to it, and
                // after it how long the buffer is)
                if (cp->c_ssbo[k].offset + 12u <= sizeof bank) {
                    const u32 length = (u32)sizes[k];
                    memcpy(bank + cp->c_ssbo[k].offset + 8, &length, 4);
                }
                if (!have) SAY(8, "[nvn] a compute shader's storage block at binding %u (the game's buffer %d, its address at %x): the game has bound none: given an empty one\n",
                               (u64)cp->c_ssbo[k].binding, (s64)slot, (u64)cp->c_ssbo[k].offset);
            }
            for (u32 k = 0; k < cp->cn_cbuf; k++) {
                const u32 bank_n = cp->c_cbuf[k];
                const u8 *ptr = NULL;
                u64 size = 0;
                if (bank_n == 0) ptr = bank, size = sizeof bank;
                else if (bank_n == 1) {  // (the shader's own constants)
                    if (cp->lone_constants && cp->lone_constants < cp->lone_size) ptr = cp->lone_raw + cp->lone_constants, size = cp->lone_size - cp->lone_constants;
                } else if (bank_n >= 3 && s.cuniforms[bank_n - 3].ptr && pool_holds(s.cuniforms[bank_n - 3].ptr, s.cuniforms[bank_n - 3].size))
                    ptr = s.cuniforms[bank_n - 3].ptr, size = s.cuniforms[bank_n - 3].size;
                if (size > 65536) size = 65536;
                {
                    // (each was 64 KB given anew, and then written: the driver made room for it, or waited for the GPU to be done with some,
                    // 6 ms a picture in Super Mario Bros. Wonder for three steps, 2026-11-30)
                    u32 ring_at_ = 0;
                    const u32 gl_ = ring_piece(ptr, ptr ? (u32)size : 0, 65536, &ring_at_);
                    if (gl_) {
                        glBindBufferRange(GL_UNIFORM_BUFFER, 48 + bank_n, gl_, (GLintptr)ring_at_, 65536);
                        continue;
                    }
                }
                glBindBuffer(GL_UNIFORM_BUFFER, cubo[bank_n]);
                glBufferData(GL_UNIFORM_BUFFER, 65536, uniform_zeros, GL_STREAM_DRAW);
                if (ptr && size) glBufferSubData(GL_UNIFORM_BUFFER, 0, (GLsizeiptr)size, ptr);
                glBindBufferBase(GL_UNIFORM_BUFFER, 48 + bank_n, cubo[bank_n]);
            }
            static u32 told;
            const int tell = told < 9;
            if (tell) {
                told++;
                nx2_log("[compute] dispatch of program %d (%x): %d x %d x %d groups\n", (s64)s.cprogram - 1, cp->lone_key, (s64)gx, (s64)gy, (s64)gz);
                for (u32 k = 0; k < cp->cn_ssbo; k++) {
                    const u32 *w = (const u32 *)from[k];
                    nx2_log("[compute]   storage block %u: the game's buffer %d, at %p, %u bytes, %s; it begins %x %x %x %x %x %x %x %x\n", (u64)cp->c_ssbo[k].binding, (s64)cp->c_ssbo[k].slot, (u64)from[k], sizes[k], cp->c_ssbo[k].written ? "written" : "read", w ? (u64)w[0] : 0, w ? (u64)w[1] : 0, w ? (u64)w[2] : 0, w ? (u64)w[3] : 0, w ? (u64)w[4] : 0, w ? (u64)w[5] : 0, w ? (u64)w[6] : 0, w ? (u64)w[7] : 0);
                }
                for (u32 k = 0; k < cp->cn_cbuf; k++) {
                    const u32 n = cp->c_cbuf[k];
                    const u32 *w = n >= 3 && s.cuniforms[n - 3].ptr && pool_holds(s.cuniforms[n - 3].ptr, 32) ? (const u32 *)s.cuniforms[n - 3].ptr : NULL;
                    if (n >= 3) nx2_log("[compute]   uniform block %u: the game's buffer %u, at %p, %u bytes; it begins %x %x %x %x %x %x %x %x\n", (u64)n, (u64)n - 3, (u64)s.cuniforms[n - 3].ptr, s.cuniforms[n - 3].size, w ? (u64)w[0] : 0, w ? (u64)w[1] : 0, w ? (u64)w[2] : 0, w ? (u64)w[3] : 0, w ? (u64)w[4] : 0, w ? (u64)w[5] : 0, w ? (u64)w[6] : 0, w ? (u64)w[7] : 0);
                }
            }
            PART(7);
            const u64 step_blocks_ = armGetSystemTick();
            glUseProgram(cp->cgl);
            for (u32 k = 0; k < cp->cn_tex; k++) {
                const u32 slot = (cp->c_tex[k].word - 8u) / 2;
                // (one bound apart: read with the sampler of the same number, the translation not saying which)
                const u32 apart = cp->c_tex[k].word >= 90 ? (cp->c_tex[k].word - 90u) / 2 : 0;
                const u64 bound_ = cp->c_tex[k].word >= 90 ? ((s.tex[2][SEPARATE_FROM + apart] & 0xFFFFF) < 32768 ? (s.tex[2][SEPARATE_FROM + apart] & 0x7FFF) | (u64)s.samp[2][apart] << 32 : 0)
                                   : slot < 32 ? s.ctex[slot] : 0;
                u64 own_ = 0;
                const u32 bank_ = cp->c_tex[k].bank, at_ = cp->c_tex[k].at;
                if (bank_ && bank_ <= 16 && s.cuniforms[bank_ - 1].ptr && at_ + 8u <= s.cuniforms[bank_ - 1].size && pool_holds(s.cuniforms[bank_ - 1].ptr + at_, 8)) memcpy(&own_, s.cuniforms[bank_ - 1].ptr + at_, 8);
                const u64 handle = bank_ ? own_ : bound_;
                const u32 ti = texture_of[handle & 32767], si = sampler_of[handle >> 32 & 4095];
                if (!ti || cp->c_tex[k].loc < 0) continue;
                texture_ready(&textures[ti - 1], (int)ti - 1);
                glActiveTexture(GL_TEXTURE0 + k);
                glBindTexture(textures[ti - 1].gl_target, textures[ti - 1].gl);
                if (si) sampler_ready(&samplers[si - 1]);
                glBindSampler(k, si ? samplers[si - 1].gl : 0);
                glUniform1i(cp->c_tex[k].loc, (GLint)k);
            }
            const u64 step1_ = armGetSystemTick();
            if (step1_ - step0_ > armGetSystemTickFreq() / 125) {
                static u32 said_, all_;
                all_++;
                if (picture > 600 && (said_++ < 40 || !(all_ & 63))) nx2_log("[compute] picture %u: a step took %u us to make ready (%u its buffers, %u its textures): program %d, %u storage blocks, %u uniform blocks, %u textures; %u such so far\n", (u64)picture,
                    armTicksToNs(step1_ - step0_) / 1000, armTicksToNs(step_blocks_ - step0_) / 1000, armTicksToNs(step1_ - step_blocks_) / 1000, (s64)s.cprogram - 1, (u64)cp->cn_ssbo, (u64)cp->cn_cbuf, (u64)cp->cn_tex, (u64)all_),
                    nx2_log("[compute]   of that: built %u us, errors asked %u, looked up and made %u, checked %u, taken out %u, given %u and %u, uniforms %u; %u stay with the GPU (%u made, %u given, %u fetched)\n", armTicksToNs(part_[0]) / 1000, armTicksToNs(part_[1]) / 1000,
                        armTicksToNs(part_[2]) / 1000, armTicksToNs(part_[3]) / 1000, armTicksToNs(part_[4]) / 1000, armTicksToNs(part_[5]) / 1000, armTicksToNs(part_[6]) / 1000, armTicksToNs(part_[7]) / 1000, (u64)n_residents, (u64)resident_made, (u64)resident_given, (u64)resident_fetched);
            }
            CRUMB("draw: step of program %d\n", (s64)s.cprogram - 1);
            gpu_mark(s.fbo, (s32)s.cprogram - 1, OP_DISPATCH);
            glDispatchCompute((u32)gx, (u32)gy, (u32)gz);
            CRUMB("draw:  step given\n");
            glMemoryBarrier(GL_ALL_BARRIER_BITS);
            const u64 step2_ = armGetSystemTick();
            u64 back = 0;
            u32 firsts_ = 0;
            for (u32 k = 0; k < cp->cn_ssbo; k++) {
                if (!cp->c_ssbo[k].written || !from[k]) continue;
                if (stays[k]) {
                    // (a shader's first steps: what it begins with is there at once)
                    if (back_first[back_row(cp->lone_key)] < BACK_FIRST && sizes[k] <= BACK_MOST && stays[k]->from && resident_all(from[k], sizes[k]) == stays[k]) {
                        // (all of a step's answers are waited for once)
                        if (!firsts_++ || stays[k]->mirror) resident_fetch(stays[k], 6);
                        else stays[k]->gave_from = stays[k]->gave_to = 0, resident_arrives(stays[k], 1);
                    }
                    continue;
                }
                if (csbo_given[k] && csbo_map[k]) {
                    if (back_may(sizes[k], cp->lone_key)) {
                        back_later(csbo[k], csbo_map[k], from[k], sizes[k]);
                        csbo[k] = 0, csbo_given[k] = 0, csbo_map[k] = NULL, answers_later++;
                    } else {
                        glFinish();
                        {
                            static u32 said_;
                            if (picture > 600 && said_ < 12) said_++, nx2_log("[compute] an answer waited for: program %d, %d x %d x %d groups, %u bytes, its %uth step\n", (s64)s.cprogram - 1, (s64)gx, (s64)gy, (s64)gz, sizes[k], (u64)back_first[back_row(cp->lone_key)]);
                        }
                        memcpy((void *)(u64)from[k], csbo_map[k], sizes[k]), back += sizes[k], answers_now++;
                    }
                    continue;
                }
                answers_mapped++;
                glBindBuffer(GL_SHADER_STORAGE_BUFFER, csbo[k]);
                const void *got = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)sizes[k], GL_MAP_READ_BIT);
                if (got && tell) {
                    const u32 *was = (const u32 *)from[k], *now = got;
                    u64 changed = 0, first = ~0ull, last = 0;
                    for (u64 i = 0; i + 4 <= sizes[k]; i += 4)
                        if (was[i / 4] != now[i / 4]) changed++, first = first == ~0ull ? i : first, last = i;
                    nx2_log("[compute]   after it, storage block %u: %u words changed, from byte %x to %x; it begins %x %x %x %x %x %x %x %x\n", (u64)cp->c_ssbo[k].binding, changed, first == ~0ull ? 0 : first, last, (u64)now[0], (u64)now[1], (u64)now[2], (u64)now[3], (u64)now[4], (u64)now[5], (u64)now[6], (u64)now[7]);
                }
                if (got) memcpy((void *)(u64)from[k], got, sizes[k]), glUnmapBuffer(GL_SHADER_STORAGE_BUFFER), back += sizes[k];
            }
            glActiveTexture(GL_TEXTURE0);
            const u32 error = glGetError();
            if (back_first[back_row(cp->lone_key)] < 255) back_first[back_row(cp->lone_key)]++;
            n_dispatches++;
            compute_spent[0] += step1_ - step0_, compute_spent[1] += step2_ - step1_, compute_spent[2] += armGetSystemTick() - step2_;
            SAY(40, "[nvn] compute dispatch %u: program %d, %d x %d x %d groups; %u bytes copied back to the game (OpenGL's error %x)\n", (u64)n_dispatches, (s64)s.cprogram - 1,
                (s64)gx, (s64)gy, (s64)gz, back, (u64)error);
            break;
        }
        case OP_STORAGE: {
            const u32 slot = (u32)*c++ & 31;
            s.storage[slot].ptr = (const u8 *)*c++;
            s.storage[slot].size = *c++;
            break;
        }
        case OP_TEXTURE: {
            const u64 binding = *c++;
            const u32 stage = binding >> 32, index = (u32)binding;
            const u64 handle = *c++;
            if (stage < 2 && index < 64) s.tex[stage][index] = index < SEPARATE_FROM ? handle : handle | 1ull << 63;  // (from 41 on the place is one a texture bound apart has too: marked as having its sampler)
            break;
        }
        case OP_TEXTURES_LATER: {
            const u64 what = *c++, at = *c++;
            const u32 stage = what >> 32 & 7, first = (u32)what & 0xFFFF, count = (u32)(what >> 16) & 0xFFFF;
            if (!place_reads(at, count * 8ull)) {
                SAY(12, "[nvn] the handles of textures bound to be looked up later, at %p, can't be read\n", at);
                break;
            }
            for (u32 k = 0; k < count; k++) {
                u64 handle = 0;
                memcpy(&handle, (const u8 *)at + k * 8ull, 8);
                const u32 index = first + k;
                if (stage < 2 && index < 64) s.tex[stage][index] = index < SEPARATE_FROM ? handle : handle | 1ull << 63;
                else if (stage == 5 && index < 32) s.ctex[index] = handle;
                if (framing) nx2_log("[frame] texture number %u of stage %u, looked up now: handle %x\n", (u64)index, (u64)stage, handle);
            }
            break;
        }
        case OP_SEPARATE: {  // a texture, or a sampler, bound by itself
            const u64 what = *c++;
            const u64 handle = *c++;
            const u32 stage = what >> 32 & 3, index = (u32)what & 127;
            if (stage < 3 && what >> 40) s.samp[stage][index] = (u32)handle & 4095;
            else if (stage < 3) s.tex[stage][SEPARATE_FROM + index] = handle;
            break;
        }
        case OP_ATTRIBS: {
            s.nattrib = (u32)*c++ & 31;
            for (u32 k = 0; k < s.nattrib; k++) {
                const u32 a = (u32)*c++;
                if (k < 16) s.attrib[k] = a;
            }
            if (s.nattrib > 16) s.nattrib = 16;
            break;
        }
        case OP_STREAMS: {
            const u32 n = (u32)*c++ & 31;
            for (u32 k = 0; k < n; k++) {
                const u64 v = *c++;
                if (k < 16) s.stream[k] = v;
            }
            break;
        }
        case OP_VERTICES: {
            const u32 k = (u32)*c++ & 15;
            s.vertices[k].ptr = (const u8 *)*c++;
            s.vertices[k].size = *c++;
            break;
        }
        case OP_CLEAR_COLOR: {
            const u32 index = (u32)*c++, mask = (u32)*c++;
            float color[4];
            memcpy(color, c, 16);
            c += 2;
            if (framing) nx2_log("[frame] color %u to be cleared (mask %x)%s\n", (u64)index, (u64)mask, s.render_off ? ": NOT, drawing is off" : "");
            if (try_noclear || s.render_off || index > 7) break;
            glColorMaski(index, mask & 1, mask >> 1 & 1, mask >> 2 & 1, mask >> 3 & 1);
            // (All of the target is cleared, whatever the scissor is: a game clears a 1440x810 target with the
            // scissor still at its 1024x1024 shadows', which OpenGL would clear only that much of. "scissorclear" has it OpenGL's way.)
            if (!try_scissorclear) glDisable(GL_SCISSOR_TEST);
            glClearBufferfv(GL_COLOR, (GLint)index, color);
            if (!try_scissorclear) glEnable(GL_SCISSOR_TEST);
            glColorMaski(index, channel_mask >> (index * 4) & 1, channel_mask >> (index * 4 + 1) & 1, channel_mask >> (index * 4 + 2) & 1, channel_mask >> (index * 4 + 3) & 1);
            if (framing) {
                nx2_log("[frame] color %u cleared to %d %d %d %d (thousandths)\n", (u64)index, (s64)(color[0] * 1000), (s64)(color[1] * 1000), (s64)(color[2] * 1000), (s64)(color[3] * 1000));
                if (!index) frame_pixel("cleared", s.colors);
            }
            break;
        }
        case OP_CLEAR_DEPTH_STENCIL: {
            float depth;
            memcpy(&depth, c++, 4);
            const u32 depth_mask = (u32)*c++, value = (u32)*c++, mask = (u32)*c++;
            if (try_noclear || s.render_off) break;
            if (framing) nx2_log("[frame] depth cleared (%u), stencil (%x)\n", (u64)depth_mask, (u64)mask);
            GLboolean was = 1;
            glGetBooleanv(GL_DEPTH_WRITEMASK, &was);
            if (!try_scissorclear) glDisable(GL_SCISSOR_TEST);
            if (s.offscreen && s.fbo >= 0 && fbos[s.fbo].depth != NO_TEXTURE) textures[fbos[s.fbo].depth].serial++;
            if (depth_mask) glDepthMask(1), glClearBufferfv(GL_DEPTH, 0, &depth);
            if (mask) {
                const GLint v = (GLint)value;
                glStencilMask(mask);
                glClearBufferiv(GL_STENCIL, 0, &v);
            }
            if (!try_scissorclear) glEnable(GL_SCISSOR_TEST);
            glDepthMask(was);
            break;
        }
        case OP_DRAW_ARRAYS: {
            const u32 kind = (u32)*c++, first = (u32)*c++, n = (u32)*c++;
            const u32 prim = kind & 255, instances = kind >> 8 ? kind >> 8 : 1;
            if ((nx2_debug && s.draws < 12) || prim > 8) SAY(24, "[nvn] draw %u is of kind %u: %u vertices from %u\n", (u64)s.draws, (u64)prim, (u64)n, (u64)first);
            if (trail > 0) nx2_log("[trail]   %u vertices from %u, kind %u\n", (u64)n, (u64)first, (u64)prim);
            PREPARE(first + n)
            const u64 tick4_ = armGetSystemTick();
            if (step_on > 0) step_put(submit_serial, (u64)(c - step_from_), op, s.program_id, s.fbo, 4);
            if (gpu_whole) gpu_mark(s.fbo, s.program_id, op);
            spent.vertices += tick4_ - tick3_;
            if (trail > 0) nx2_log("[trail]   vertices given: to be drawn\n");
            if (prim == 7) {  // quads, which OpenGL ES hasn't: each is drawn as its two triangles
                u32 quads = n / 4;
                if (quads > QUADS) quads = QUADS;
                for (u32 q = 0; q < quads; q++) {
                    const u32 v = first + q * 4;
                    u32 *t = quad_index + q * 6;
                    t[0] = v, t[1] = v + 1, t[2] = v + 2, t[3] = v, t[4] = v + 2, t[5] = v + 3;
                }
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
                glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(quads * 24), quad_index, GL_STREAM_DRAW);
                glDrawElements(GL_TRIANGLES, (GLsizei)(quads * 6), GL_UNSIGNED_INT, NULL);
            } else {
                const u32 mode_ = prim < 7 ? prim : prim == 8 ? GL_TRIANGLE_STRIP : GL_TRIANGLES, kept_as_ = mode_ == GL_POINTS ? GL_POINTS : mode_ < 4 ? GL_LINES : GL_TRIANGLES;
                const int kept_ = xfb_before(s.program, kept_as_);
                glDrawArraysInstanced(prim < 7 ? prim : prim == 8 ? GL_TRIANGLE_STRIP : GL_TRIANGLES, (GLint)first, (GLsizei)n, (GLsizei)instances);
                if (kept_) xfb_after(s.program, kept_as_);
            }
            if (trail > 0) nx2_log("[trail]   drawn (OpenGL's error %x)\n", (u64)glGetError());
            s.draws++, n_draws++;
            spent.draw += armGetSystemTick() - tick4_, spent.draws++;
            if (s.undepthed) s.undepthed = 0, glBindFramebuffer(GL_FRAMEBUFFER, fbos[s.fbo].fbo);
            if (framing || (s.into_3d && n_3d_said++ < 12)) frame_pixel("drawn", s.colors); if (framing) step_keep(s.fbo);
            if (try_sync >= 0 && n_draws == (u32)try_sync) nx2_log_wait(1), nx2_log("[nvn] from here each line is on the card before the next thing\n");
            break;
        }
        case OP_DRAW_ELEMENTS: {
            // (The vertex the indices count from, "base vertex": a model's parts share one buffer of vertices, each part's indices
            // counting from where its own begin. It was left out, every part drawn with the buffer's first vertices: a game's kart and driver came out as a blob with spikes whenever their finer or coarser forms were drawn; 2026-11-24.)
            const u64 kind64 = *c++;
            const u32 kind = (u32)kind64, type = (u32)*c++, n = (u32)*c++;
            const s32 base_vertex = (s32)(kind64 >> 32);
            const u32 prim = kind & 255, instances = kind >> 8 ? kind >> 8 : 1;
            const u8 *indices = (const u8 *)*c++;
            const u8 *const indices_at_ = indices;
            if (base_vertex) SAY(4, "[nvn] a draw counts its vertices from %d (base vertex), %u indices\n", (s64)base_vertex, (u64)n);
            const u32 size = type == 0 ? 1 : type == 1 ? 2 : 4;
            if (trail > 0) nx2_log("[trail]   %u indices of %u bytes at %p, kind %u\n", (u64)n, (u64)size, (u64)indices, (u64)prim);
            if (!pool_holds(indices, (u64)n * size)) {
                SAY(12, "[nvn] a draw's indices (%u of %u bytes at %p) aren't in memory the game gave: the draw is left out\n", (u64)n, (u64)size, (u64)indices);
                pools_near((u64)indices);
                s.skipped++;
                break;
            }
            const int vk_indices_ = nx2_vulkan && prim != 7 && (vk_numbers_there || vk_direct(indices, (u64)n * size, &(u32){0}));
            const u32 top = vk_indices_ ? n : index_top(indices, size, n, s.restart, s.restart_index);  // the last vertex the indices name: as much of the vertex buffers is given to OpenGL
            // (The index that begins a strip anew isn't a vertex. Taken for one, 65535 of them were looked for in each such buffer,
            // which was made as long as that, two megabytes for a few hundred bytes, until there was no memory: Luigi's Mansion 3,
            // 2026-11-29. OpenGL ES has only the largest index of a kind for it: NVN's is taken where it is that one.)
            {
                static int restart_on;
                const int wanted = s.restart && s.restart_index == (size == 1 ? 0xFFu : size == 2 ? 0xFFFFu : 0xFFFFFFFFu);
                if (s.restart && !wanted && size != 1) SAY(6, "[nvn] strips begin anew at index %x, of %u bytes each: not one OpenGL ES has\n", (u64)s.restart_index, (u64)size);
                if (wanted && !restart_on) glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
                if (!wanted && restart_on) glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
                restart_on = wanted;
            }
            if ((nx2_debug && s.draws < 12) || prim > 8) SAY(24, "[nvn] draw %u is of kind %u: %u indices of %u bytes\n", (u64)s.draws, (u64)prim, (u64)n, (u64)size);
            PREPARE(top + 1 + (base_vertex > 0 ? (u32)base_vertex : 0))
            const u64 tick4_ = armGetSystemTick();
            if (step_on > 0) step_put(submit_serial, (u64)(c - step_from_), op, s.program_id, s.fbo, 4);
            if (gpu_whole) gpu_mark(s.fbo, s.program_id, op);
            spent.vertices += tick4_ - tick3_;
            if (try_bones && s.nattrib > 6 && (s.attrib[6] & 255) && prim != 7) {
                // (the largest bone the draw's own vertices name, against how many bones the game gave it)
                const u32 a6 = s.attrib[6], f6 = a6 & 255, st6 = a6 >> 8 & 15, off6 = a6 >> 13 & 0xFFFF, stride6 = (u32)s.stream[st6];
                const u32 parts6 = f6 == 3 ? 1 : f6 == 15 ? 2 : f6 == 27 ? 3 : f6 == 39 ? 4 : 0;
                const u8 *v6 = s.vertices[st6].ptr;
                u64 bones_have = 0;
                u32 bones_block = 99;
                for (u32 k = 0; k < 16; k++)
                    if (s.program->need[k] == 65536) bones_have = s.uniforms[k].ptr ? s.uniforms[k].size : 0, bones_block = k;
                if (parts6 && v6 && stride6 && bones_block != 99) {
                    u32 most = 0, beyond = 0;
                    for (u32 k = 0; k < n; k++) {
                        const u32 vi = (size == 1 ? indices[k] : size == 2 ? ((const u16 *)indices)[k] : ((const u32 *)indices)[k]) + (u32)base_vertex;
                        if ((u64)vi * stride6 + off6 + parts6 > s.vertices[st6].size) {
                            beyond++;
                            continue;
                        }
                        for (u32 j = 0; j < parts6; j++)
                            if (v6[(u64)vi * stride6 + off6 + j] > most) most = v6[(u64)vi * stride6 + off6 + j];
                    }
                    static u32 said_most, said_fine;
                    const int bad = (u64)(most + 1) * 48 > bones_have || beyond;
                    if (bad ? said_most++ < 40 : ((n > 3000 || base_vertex) && said_fine++ < 60))
                        nx2_log("[bones] %s: program %d (%x), %u indices from vertex %d: bones up to %u, the block (%u) has %u bytes (%u bones); %u indices past the stream (%u bytes, stride %u, offset %u)\n",
                                bad ? "TOO FEW" : "fine", (s64)s.program_id, s.program->key[0], (u64)n, (s64)base_vertex, (u64)most, (u64)bones_block, bones_have, bones_have / 48,
                                (u64)beyond, s.vertices[st6].size, (u64)stride6, (u64)off6);
                }
            }
            if (trail > 0) nx2_log("[trail]   vertices given: to be drawn\n");
            if (prim == 7) {  // quads: see above
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
                u32 quads = n / 4;
                if (quads > QUADS) quads = QUADS;
                for (u32 q = 0; q < quads; q++) {
                    u32 v[4];
                    for (u32 k = 0; k < 4; k++)
                        v[k] = size == 1 ? indices[q * 4 + k] : size == 2 ? ((const u16 *)indices)[q * 4 + k] : ((const u32 *)indices)[q * 4 + k];
                    u32 *t = quad_index + q * 6;
                    t[0] = v[0], t[1] = v[1], t[2] = v[2], t[3] = v[0], t[4] = v[2], t[5] = v[3];
                }
                glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(quads * 24), quad_index, GL_STREAM_DRAW);
                glDrawElements(GL_TRIANGLES, (GLsizei)(quads * 6), GL_UNSIGNED_INT, NULL);
            } else {
                u32 begins_;
                if (n_residents) resident_out(indices_at_, (u64)n * size, 7);
                u32 from_ = vk_indices_ ? vk_direct(indices, (u64)n * size, &begins_) : 0;
                if (!from_) from_ = buffer_kept(GL_ELEMENT_ARRAY_BUFFER, indices, (u64)n * size, 0, (u64)n * size, &begins_);
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, from_);
                const void *const first_ = (const void *)(u64)begins_;
                const u32 mode_ = prim < 7 ? prim : prim == 8 ? GL_TRIANGLE_STRIP : GL_TRIANGLES, kept_as_ = mode_ == GL_POINTS ? GL_POINTS : mode_ < 4 ? GL_LINES : GL_TRIANGLES;
                const int kept_ = xfb_before(s.program, kept_as_);
                if (base_vertex)
                    glDrawElementsInstancedBaseVertex(prim < 7 ? prim : prim == 8 ? GL_TRIANGLE_STRIP : GL_TRIANGLES, (GLsizei)n,
                               size == 1 ? GL_UNSIGNED_BYTE : size == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, first_, (GLsizei)instances, base_vertex);
                else
                    glDrawElementsInstanced(prim < 7 ? prim : prim == 8 ? GL_TRIANGLE_STRIP : GL_TRIANGLES, (GLsizei)n,
                               size == 1 ? GL_UNSIGNED_BYTE : size == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, first_, (GLsizei)instances);
                if (kept_) xfb_after(s.program, kept_as_);
                // (A picture's commands written to the log: whether the draw put anything down, and if not, why. It is made
                // again four times with nothing written, each time asking OpenGL whether any sample passed: as it is; with
                // no depth test, which says whether the shader throws everything away or the thing is off the picture;
                // where it is nearer than the depth already there; and where it is farther. A game's rooms were drawn where
                // the depth is EQUAL to one laid down before, and nothing of them came out; 2026-11-28.)
                if (framing && !nx2_vulkan && !kept_) {
                    static GLuint asked_;
                    if (!asked_) glGenQueries(1, &asked_);
                    GLint func_ = GL_LESS;
                    GLboolean deep_ = 0;
                    glGetIntegerv(GL_DEPTH_FUNC, &func_), glGetBooleanv(GL_DEPTH_WRITEMASK, &deep_);
                    const GLboolean tested_ = glIsEnabled(GL_DEPTH_TEST);
                    for (u32 k = 0; k < 8; k++) glColorMaski(k, 0, 0, 0, 0);
                    glDepthMask(0);
                    GLuint passed_[5] = {0, 0, 0, 0, 0};
                    const GLboolean culled_ = glIsEnabled(GL_CULL_FACE), stenciled_ = glIsEnabled(GL_STENCIL_TEST), cut_ = glIsEnabled(GL_SCISSOR_TEST);
                    GLint sfunc_ = 0, sref_ = 0, smask_ = 0;
                    glGetIntegerv(GL_STENCIL_FUNC, &sfunc_), glGetIntegerv(GL_STENCIL_REF, &sref_), glGetIntegerv(GL_STENCIL_VALUE_MASK, &smask_);
                    for (int way = 0; way < 5; way++) {
                        if (way == 1) glDisable(GL_DEPTH_TEST);
                        if (way == 2) glEnable(GL_DEPTH_TEST), glDepthFunc(GL_LESS);
                        if (way == 3) glDepthFunc(GL_GREATER);
                        if (way == 4) glDisable(GL_DEPTH_TEST), glDisable(GL_CULL_FACE), glDisable(GL_STENCIL_TEST), glDisable(GL_SCISSOR_TEST);
                        glBeginQuery(GL_ANY_SAMPLES_PASSED, asked_);
                        if (base_vertex)
                            glDrawElementsInstancedBaseVertex(mode_, (GLsizei)n, size == 1 ? GL_UNSIGNED_BYTE : size == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, first_,
                                                              (GLsizei)instances, base_vertex);
                        else glDrawElementsInstanced(mode_, (GLsizei)n, size == 1 ? GL_UNSIGNED_BYTE : size == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, first_, (GLsizei)instances);
                        glEndQuery(GL_ANY_SAMPLES_PASSED);
                        glGetQueryObjectuiv(asked_, GL_QUERY_RESULT, &passed_[way]);
                    }
                    if (tested_) glEnable(GL_DEPTH_TEST);
                    else glDisable(GL_DEPTH_TEST);
                    glDepthFunc((GLenum)func_), glDepthMask(deep_);
                    if (culled_) glEnable(GL_CULL_FACE);
                    if (stenciled_) glEnable(GL_STENCIL_TEST);
                    if (cut_) glEnable(GL_SCISSOR_TEST);
                    nx2_log("[frame]   with no depth test, no faces culled, no stencil test and no scissor: %s (faces culled %u; stencil test %u, comparison %x with %x under %x)\n",
                            passed_[4] ? "YES" : "no", (u64)culled_, (u64)stenciled_, (u64)sfunc_, (u64)sref_, (u64)smask_);
                    for (u32 k = 0; k < 8; k++) glColorMaski(k, channel_mask >> (k * 4) & 1, channel_mask >> (k * 4 + 1) & 1, channel_mask >> (k * 4 + 2) & 1, channel_mask >> (k * 4 + 3) & 1);
                    nx2_log("[frame]   does anything come of it: as it is %s; with no depth test %s; where nearer than the depth there %s; where farther %s (%u instances, OpenGL's error %x)\n",
                            passed_[0] ? "YES" : "no", passed_[1] ? "YES" : "no", passed_[2] ? "YES" : "no", passed_[3] ? "YES" : "no", (u64)instances, (u64)glGetError());
                }
            }
            if (trail > 0) nx2_log("[trail]   drawn (OpenGL's error %x)\n", (u64)glGetError());
            s.draws++, n_draws++;
            spent.draw += armGetSystemTick() - tick4_, spent.draws++;
            if (s.undepthed) s.undepthed = 0, glBindFramebuffer(GL_FRAMEBUFFER, fbos[s.fbo].fbo);
            if (framing || (s.into_3d && n_3d_said++ < 12)) frame_pixel("drawn", s.colors); if (framing) step_keep(s.fbo);
            if (try_sync >= 0 && n_draws == (u32)try_sync) nx2_log_wait(1), nx2_log("[nvn] from here each line is on the card before the next thing\n");
            break;
        }
        case OP_SHOW:
            if (step_on > 0) step_put(submit_serial, 0, op, 0, 0, 5);
            CRUMB("draw: picture %u: answers (%u)\n", (u64)picture, (u64)n_backs);
            if (n_backs) backs_look();
            CRUMB("draw:  what stays (%u)\n", (u64)n_residents);
            residents_look();
            CRUMB("draw:  ring\n");
            ring_between();
            {
                static u64 at_, was_[6], job_was_[5];
                static u32 said_;
                const u64 now_ = armGetSystemTick(), all_[6] = {spent.program, spent.uniforms, spent.textures, spent.vertices, spent.draw, compute_spent[0] + compute_spent[2]};
                u64 d_[6];
                for (int k = 0; k < 6; k++) d_[k] = all_[k] >= was_[k] ? all_[k] - was_[k] : all_[k], was_[k] = all_[k];
                const u64 us_ = at_ ? armTicksToNs(now_ - at_) / 1000 : 0;
                at_ = now_;
                if (picture > 600 && us_ > 40000 && said_ < 300)
                    said_++, nx2_log("[late] picture %u: %u us since the one before. Programs %u, uniforms %u, textures %u, vertices %u, draw calls %u, steps %u; fetched %u, grown %u; nothing to do %u, the lock %u, commands and showing %u, of it the showing %u and the rings' fences %u\n", (u64)picture, us_, armTicksToNs(d_[0]) / 1000,
                        armTicksToNs(d_[1]) / 1000, armTicksToNs(d_[2]) / 1000, armTicksToNs(d_[3]) / 1000, armTicksToNs(d_[4]) / 1000, armTicksToNs(d_[5]) / 1000, (u64)resident_fetched, (u64)resident_grown,
                        armTicksToNs(job_idle - job_was_[0]) / 1000, armTicksToNs(job_lock - job_was_[1]) / 1000, armTicksToNs(job_run - job_was_[2]) / 1000, armTicksToNs(job_show - job_was_[3]) / 1000, armTicksToNs(job_fence - job_was_[4]) / 1000);
                job_was_[0] = job_idle, job_was_[1] = job_lock, job_was_[2] = job_run, job_was_[3] = job_show, job_was_[4] = job_fence;
            }
            {
                extern volatile int nx2_loading;
                nx2_loading = 0;
            }
            early_look();
            late_check();
            busy_picture(job_run);
            gpu_end();
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
            {
                extern void nx2_api_picture(u32 n);
                nx2_api_picture(picture);
            }
#endif
            CRUMB("draw:  shown\n");
            if (framing) nx2_log("[frame] the picture is shown\n");
            if (!try_oldubo) {
                if (nx2_vulkan) flow_next();
                else flow_new_frame = true;
            }
            {
                // (every 600 pictures, or every five seconds where they come slower than that: a game in its world showed
                // fewer than 600 in a whole run, and nothing was said of where its time went; 2026-11-27)
                static u32 shown;
                static u64 said_at;
                const u64 now_ = armGetSystemTick();
                if (!said_at) said_at = now_;
                if (++shown >= 600 || armTicksToNs(now_ - said_at) > 5000000000ull) {
                    const u64 n = shown;
                    shown = 0, said_at = now_;
#define US(t) (armTicksToNs((t) / n) / 1000)
                    nx2_log("[time] a picture's commands: %u us in all (%u lists, %u draws). Making draws ready: program %u, uniforms %u, textures %u, vertices %u; the draw calls %u; targets %u; the rest %u\n",
                            US(spent.all), (u64)(spent.lists / n), (u64)(spent.draws / n), US(spent.program), US(spent.uniforms), US(spent.textures), US(spent.vertices), US(spent.draw), US(spent.targets),
                            US(spent.all - spent.program - spent.uniforms - spent.textures - spent.blocks - spent.vertices - spent.draw - spent.targets));
#undef US
                    nx2_log("[time]   beside those: storage blocks %u us (put in the ring %u, there already %u, given the old way %u in all), depths copied %u (%u us)\n", armTicksToNs(spent.blocks / n) / 1000, (u64)n_blocks_put, (u64)n_blocks_again, (u64)n_blocks_old,
                            (u64)(spent.depth_copies / n), armTicksToNs(spent.depths / n) / 1000);
                    memset(&spent, 0, sizeof spent);
                    for (int k = 0; k < 64; k++)
                        if (op_time[k] / n > armNsToTicks(150000)) nx2_log("[time]   commands of kind %d: %u a picture, %u us\n", (s64)k, (u64)(op_count[k] / n), armTicksToNs(op_time[k] / n) / 1000);
                    memset(op_time, 0, sizeof op_time), memset(op_count, 0, sizeof op_count);
                    if (compute_spent[1]) nx2_log("[time] compute steps, a picture: %u us to make them ready, %u to hand them over, %u for their answers\n", armTicksToNs(compute_spent[0] / n) / 1000, armTicksToNs(compute_spent[1] / n) / 1000, armTicksToNs(compute_spent[2] / n) / 1000);
                    memset(compute_spent, 0, sizeof compute_spent);
                    if (resident_bound + resident_fetched) nx2_log("[time] what stays with the GPU: %u places; used %u times, %u parts given anew, fetched %u times\n", (u64)n_residents, (u64)resident_bound, (u64)resident_given, (u64)resident_fetched),
                        nx2_log("[time]   grown with no waiting %u; waited for: uniforms %u, storage %u, vertices %u, indirect %u, copies %u, a step's block %u, first steps %u, indices %u, no place %u\n", (u64)resident_grown,
                            (u64)resident_why[0], (u64)resident_why[1], (u64)resident_why[2], (u64)resident_why[3], (u64)resident_why[4], (u64)resident_why[5], (u64)resident_why[6], (u64)resident_why[7], (u64)resident_why[8]);
                    resident_bound = resident_given = resident_fetched = resident_grown = 0, memset(resident_why, 0, sizeof resident_why);
                    if (answers_later + answers_now + answers_mapped) nx2_log("[time] compute steps' answers: %u left for later (%u taken, %u waited for), %u waited for at once, %u mapped (too large)\n", (u64)answers_later, (u64)back_passed, (u64)back_waited, (u64)answers_now, (u64)answers_mapped);
                    back_passed = back_waited = answers_later = answers_now = answers_mapped = 0;
                    nx2_log("[time] uniform blocks, a picture: %u given (%u bytes), %u found given already, %u bound\n", (u64)(n_blocks_given / n), n_block_bytes / n, (u64)(n_blocks_shared / n), (u64)(n_blocks_bound / n));
                    n_blocks_given = n_blocks_shared = n_blocks_bound = 0, n_block_bytes = 0;
                    struct ouncevk_profile vk;
                    if (ouncevk_profile_read(&vk, true)) {
                        nx2_log("[time] the driver, a picture: %u batches to the GPU (%u bytes), %u flushes, %u syncs; most in flight %u\n", vk.execs / n, vk.exec_bytes / n, vk.flushes / n, vk.syncs / n,
                                (u64)vk.peak_inflight_submissions);
                        for (int k = 0; k < OUNCEVK_PROFILE_TIMER_COUNT; k++)
                            nx2_log("[time]   %s: %u times a picture, %u us a picture (the longest %u us)\n", ouncevk_profile_timer_name((enum ouncevk_profile_timer)k), vk.timers[k].count / n,
                                    vk.timers[k].total_us / n, vk.timers[k].max_us);
                    } else nx2_log("[time] the driver's own counts can't be read\n");
                }
            }
            framing = (try_frame >= 0 && frame_from != ~0u && picture + 1 == frame_from + (u32)try_frame) || (try_frameat >= 0 && picture + 1 == (u32)try_frameat);
            if (try_framego && !nx2_vulkan) {
                // (With the launcher's Frame capture on, three times, in pictures of a game's world and not of its title or menus: of more
                // than 230 draws. The first after eight seconds of such pictures, the others after twenty and after forty of them.)
                static u32 made_, drawn_;
                static u64 spent_, last_;
                const u64 now_ = armGetSystemTick(), gone_ = last_ ? armTicksToNs(now_ - last_) : 0;
                last_ = now_;
                if (n_draws - drawn_ > 230 && gone_ < 300000000ull) spent_ += gone_;
                drawn_ = n_draws;
                if (made_ < 3 && spent_ > (made_ == 0 ? 8ull : made_ == 1 ? 20ull : 40ull) * 1000000000ull) {
                    made_++;
                    if (frame_wanted != 1) frame_wanted = 1;
                    nx2_log("[frame] capture %u of 3, by what is drawn (picture %u)\n", (u64)made_, (u64)picture);
                }
            }
            if (frame_wanted == 1) frame_wanted = 2, framing = 1;
            if (try_frametime > 0 && !framing) {  // (frametime=S: the first picture so many seconds after the first one)
                static u64 first_tick;
                static int done;
                if (!first_tick) first_tick = armGetSystemTick();
                if (!done && armTicksToNs(armGetSystemTick() - first_tick) / 1000000000ull >= (u64)try_frametime) done = 1, framing = 1;
            }
            if (framing) frame_looks = 0, memset(frame_whole, 0, sizeof frame_whole);
            if (framing) nx2_log("[frame] picture %u, the %dth after the first model with bones:\n", (u64)picture + 1, (s64)try_frame);
            CRUMB("picture %u: to be shown\n", (u64)picture);
            window_show();
            note_draw();
            if (nx2_vulkan) look_picture(), vk_views_sweep(), glvk_show();
            graves_empty();
            CRUMB("picture %u: what is old is let go\n", (u64)picture);
            sweep();
            CRUMB("picture %u: done\n", (u64)picture);
            picture++;
            break;
        case OP_TARGETS: {
            if (nx2_vulkan) {
                static u32 last_;
                if (n_draws - last_ >= 220) last_ = n_draws, glvk_give(), jobs_look();
            }
            // how many colors, then each one's record (+1; 0: none) and its level (16 bits) and layer; then the depth's the same way
            const u32 n = (u32)*c++;
            u32 color[8], where[8];
            for (u32 k = 0; k < n && k < 8; k++) {
                const u32 v = (u32)*c++;
                color[k] = v ? v - 1 : NO_TEXTURE, where[k] = (u32)*c++;
            }
            const u32 dv = (u32)*c++, depth_where = (u32)*c++;
            const u32 depth = dv && !try_nodepth ? dv - 1 : NO_TEXTURE;
            const int window = n && color[0] != NO_TEXTURE && textures[color[0]].window;
            if (s.offscreen && s.fbo >= 0 && fbos[s.fbo].pack_mask) packed_copy((u32)s.fbo);  // (what was drawn for compressed textures goes into them)
            if (window) window_bind((u32)textures[color[0]].w, (u32)textures[color[0]].h, (int)(where[0] >> 31) != (textures[color[0]].format == 56 || textures[color[0]].format == 55));  // (the window's textures are the screen)
            else if (!n && depth == NO_TEXTURE && nx2_vulkan) glvk_no_target();
            else if (!n && depth == NO_TEXTURE) glBindFramebuffer(GL_FRAMEBUFFER, 0);
            else {
                const u64 tick_t = armGetSystemTick();
                glBindFramebuffer(GL_FRAMEBUFFER, fbo_for(n, color, where, depth, depth_where));
                for (u32 k_ = 0; k_ < n; k_++) target_wrote(color[k_]);
                target_wrote(depth);
                spent.targets += armGetSystemTick() - tick_t;
            }
            s.offscreen = !window && (n || depth != NO_TEXTURE);
            s.colors = (int)n;
            s.into_3d = n && color[0] != NO_TEXTURE && textures[color[0]].target == 2;
            if (s.into_3d) {
                static u32 told;
                if (told++ < 12) {
                    nx2_log("[nvn] the targets are a 3D texture's: %u colors, texture %u (%dx%dx%d, format %d), framebuffer %d, status %x\n", (u64)n, (u64)color[0],
                            (s64)textures[color[0]].w, (s64)textures[color[0]].h, (s64)textures[color[0]].depth, (s64)textures[color[0]].format, (s64)s.fbo,
                            (u64)glCheckFramebufferStatus(GL_FRAMEBUFFER));
                    for (u32 k = 0; k < n && k < 8; k++) nx2_log("[nvn]   color %u: texture %d, level %u, layer %u\n", (u64)k, (s64)(int)color[k], (u64)(where[k] & 0xFFFF), (u64)(where[k] >> 16));
                }
            }
            s.fbo = s.offscreen ? fbo_last : -1;
            gpu_mark(s.fbo, s.program_id, OP_TARGETS);
            SAY(8, "[nvn] render targets: %u colors, the first %d%s, depth %d\n", (u64)n, (s64)(n ? (int)color[0] : -1), window ? " (the window)" : "", (s64)(int)depth);
            if (framing) {
                nx2_log("[frame] targets: %u colors, depth %d, framebuffer %d%s\n", (u64)n, (s64)(int)depth, (s64)s.fbo, window ? " (the window)" : "");
                for (u32 k = 0; k < n && k < 8; k++)
                    if (color[k] != NO_TEXTURE)
                        nx2_log("[frame]   color %u: texture %u, %dx%d, format %d, target %d, level %u, layer %u\n", (u64)k, (u64)color[k], (s64)textures[color[k]].w,
                                (s64)textures[color[k]].h, (s64)textures[color[k]].format, (s64)textures[color[k]].target, (u64)(where[k] & 0xFFFF), (u64)(where[k] >> 16));
                if (depth != NO_TEXTURE)
                    nx2_log("[frame]   depth: texture %u, %dx%d, format %d, target %d\n", (u64)depth, (s64)textures[depth].w, (s64)textures[depth].h,
                            (s64)textures[depth].format, (s64)textures[depth].target);
            }
            break;
        }
        case OP_CHANNEL_MASK: {
            channel_mask = (u32)*c++;
            if (framing) nx2_log("[frame] channel masks: %x\n", (u64)channel_mask);
            for (u32 k = 0; k < 8; k++) glColorMaski(k, channel_mask >> (k * 4) & 1, channel_mask >> (k * 4 + 1) & 1, channel_mask >> (k * 4 + 2) & 1, channel_mask >> (k * 4 + 3) & 1);
            break;
        }
        case OP_POLYGON_OFFSET: {
            float two[2];
            memcpy(two, c++, 8);
            glPolygonOffset(two[0], two[1]);
            break;
        }
        case OP_BARRIER: {
            const u32 bits = (u32)*c++;
            if (nx2_vulkan) glvk_barrier(bits);
            break;
        }
        case OP_DEPTH_BOUNDS: {
            float two[2];
            const int on = (int)*c++;
            memcpy(two, c++, 8);
            if (nx2_vulkan) glvk_depth_bounds(on, two[0], two[1]);
            break;
        }
        case OP_DEPTH_RANGE: {
            float two[2];
            memcpy(two, c++, 8);
            glDepthRangef(two[0], two[1]);
            break;
        }
        case OP_CONDITION: {
            c++;  // (the next mark)
            const u32 mode = (u32)*c++;
            const u64 at = *c++, answered = *c++;
            static u32 yes, no;
            s.render_off = async_gl || vk_later() ? !answered : !condition_holds(mode, at);  // (answered as it was handed over: marks_resolve)
            if (s.render_off) no++;
            else yes++;
            if (yes + no <= 8 || !((yes + no) & (yes + no - 1)))
                nx2_log("[nvn] what follows is drawn on a condition (mode %u, %p): %s; %u were met so far, %u weren't\n", (u64)mode, at, s.render_off ? "not met" : "met", (u64)yes, (u64)no);
            if (framing) nx2_log("[frame] drawing on a condition (mode %u, %p): %s\n", (u64)mode, at, s.render_off ? "off" : "on");
            break;
        }
        case OP_REPORT: {
            c++;  // (the next mark)
            const u64 address = *c++, value = *c++, at = *c++;
            if (!async_gl && !vk_later()) report_run(address, value, at);  // (else written as it was handed over)
            break;
        }
        case OP_RENDER_ENABLE:
            s.render_off = !*c++;
            if (framing) nx2_log("[frame] drawing is turned %s\n", s.render_off ? "off" : "on");
            break;
        case OP_BLEND_COLOR: {
            float four[4];
            memcpy(four, c, 16);
            c += 2;
            glBlendColor(four[0], four[1], four[2], four[3]);
            break;
        }
        case OP_CLEAR_TEXTURE: {  // a texture's level filled with a color, whatever the targets are
            const u32 texture = (u32)*c++, where = (u32)*c++, mask = (u32)*c++;
            const s32 x = (s32)*c++, y = (s32)*c++, w = (s32)*c++, h = (s32)*c++;
            float color[4];
            memcpy(color, c, 16);
            c += 2;
            if (try_noclear || !texture || textures[texture - 1].window) break;
            GLint was = 0, box[4] = {0};
            const int last = fbo_last;
            const u32 one = texture - 1;
            const GLboolean cut = glIsEnabled(GL_SCISSOR_TEST);
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &was);
            glGetIntegerv(GL_SCISSOR_BOX, box);
            glBindFramebuffer(GL_FRAMEBUFFER, fbo_for(1, &one, &where, NO_TEXTURE, 0));
            glEnable(GL_SCISSOR_TEST);
            glScissor(x, y, w, h);
            glColorMaski(0, mask & 1, mask >> 1 & 1, mask >> 2 & 1, mask >> 3 & 1);
            glClearBufferfv(GL_COLOR, 0, color);
            glColorMaski(0, channel_mask & 1, channel_mask >> 1 & 1, channel_mask >> 2 & 1, channel_mask >> 3 & 1);
            glScissor(box[0], box[1], box[2], box[3]);
            if (!cut) glDisable(GL_SCISSOR_TEST);
            glBindFramebuffer(GL_FRAMEBUFFER, (u32)was);
            fbo_last = last;
            if (framing) nx2_log("[frame] texture %u filled with a color (%d,%d %dx%d)\n", (u64)one, (s64)x, (s64)y, (s64)w, (s64)h);
            break;
        }
        case OP_SCISSOR: {
            const s32 x = (s32)*c++, y = (s32)*c++, w = (s32)*c++, h = (s32)*c++;
            glScissor(x, y, w, h);
            break;
        }
        case OP_VIEWPORT: {
            const s32 x = (s32)*c++, y = (s32)*c++, w = (s32)*c++, h = (s32)*c++;
            glViewport(x, y, w, h);
            SAY(4, "[nvn] viewport %d, %d, %dx%d\n", (s64)x, (s64)y, (s64)w, (s64)h);
            break;
        }
        case OP_STENCIL_MASK: {
            const u32 face = (u32)*c++, v = (u32)*c++;
            glStencilMaskSeparate(gl_face(face), v);
            break;
        }
        case OP_STENCIL_REF:
        case OP_STENCIL_VALUE_MASK: {
            const u32 face = (u32)*c++, v = (u32)*c++;
            for (u32 f = 0; f < 2; f++)
                if (face & (1u << f)) {
                    if (op == OP_STENCIL_REF) s.stencil_ref[f] = v;
                    else s.stencil_vmask[f] = v;
                    glStencilFuncSeparate(f ? GL_BACK : GL_FRONT, s.stencil_func[f] ? s.stencil_func[f] : GL_ALWAYS, (GLint)s.stencil_ref[f], s.stencil_vmask[f]);
                }
            break;
        }
        default:
            nx2_log("[nvn] a command of an unknown kind (%u) in the list: the rest of it is left\n", (u64)op);
            c = end;
        }
    }
    op_time[op_before & 63] += armGetSystemTick() - op_tick, op_count[op_before & 63]++;
#undef PREPARE
    spent.all += armGetSystemTick() - tick_run;
    const u32 err = glGetError();
    {
        static int begun;
        extern int nx2_log_waits(void);
        if (err == 0x501 && !begun && nx2_log_waits()) begun = 1, trail = 30000, nx2_log_wait(1), nx2_log("[trail] an invalid value: from here each draw is said\n");
    }
    static u32 runs;
    if (runs < 6 || err || runs % 1800 == 0)
        nx2_log("[nvn] list %u: %u words, %u draws so far (%u left out: %u with drawing off, %u with no program); OpenGL's error: %x\n", (u64)runs, (u64)count, (u64)s.draws, (u64)s.skipped, (u64)skip_off, (u64)skip_unbuilt, (u64)err);
    runs++;
}

// ---------------------------------------------------------------- NVN's functions (these run as the game: nothing of the host's here)
static void (*host_start)(int, int);
static void (*host_run)(const u64 *, u32);

static u32 texture_index(const Named *t) { return t && t->magic == NVN_MAGIC && t->id < TEXTURES && textures[t->id].used ? t->id + 1 : 0; }

static void nothing(void) {}
static u64 yes(void) { return 1; }
static u64 zero(void) { return 0; }

volatile int nx2_nvn_calls_armed;  // (1: <folder>/try has "calls"; 2: the calls are to be said from now)
static void device_get_integer(void *device, u32 name, int *value) {
    (void)device;
    static const int known[24] = {53, 1000, 14, 65536, 256, 8, 16, 4, 16, 32, 4, 4, 32, 4, 16, 32, 32, 256, 256, 4, 8, 0x200, 0x100, 0};
    *value = name < 24 ? known[name] : 0;
    // (NVN's version, 0 and 1: what a game is made for goes by its SDK, and a game may refuse to go on when told less. Super Mario
    // Bros. Wonder wants 55.15, SDK 16, and Super Mario 3D World 53.313. From SDK 11 on it is told 55.15, as nxnative (MIT) found; those
    // that were played here before are told what they were. 2026-11-30.)
    if (NX2_SWITCH1_CODE && name < 2) {
        extern u32 nx2_sdk_major;
        static const u64 as_before[] = {0x01006f8002326000ull, 0x0100a00019de0000ull, 0x0100dca0064a6000ull, 0x010093801237c000ull, 0x010013c00e930000ull, 0x0100646009fbe000ull};
        int before = 0;
#ifdef NX2_BUILT_NUP
        for (u32 k = 0; k < sizeof as_before / sizeof *as_before; k++) before |= nx2_built_config.title_id == as_before[k];
#endif
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
        extern u32 nx2_recover_way(void);
        if (nx2_recover_way() == 3) before = !before && nx2_sdk_major > 10;  // (the other version, after crashes: recover.h)
        const u32 sdk_ = nx2_recover_way() == 3 && !before ? 11 : nx2_sdk_major;
#else
        const u32 sdk_ = nx2_sdk_major;
#endif
        if (sdk_ > 10 && !before) *value = name ? 15 : 55;
        static u32 told;
        if (told++ < 1) nx2_log("[nvn] the game's SDK is of version %u: told of NVN %d\n", (u64)nx2_sdk_major, (s64)(sdk_ > 10 && !before ? 55 : 53));
    }
    // (36, 37: the most descriptors a pool of textures, of samplers, may have. Told 0, a game made both its pools of none, and
    // ended in a fault when its level's textures were more than it had room to name: 1024 of them; log, 2026-11-28. As many as
    // this port keeps: texture_of, sampler_of.)
    if (name == 36) *value = 32768;
    if (name == 37) *value = 4096;
    {  // (<folder>/try "calls": from the first ask for value 4, the next calls of NVN are each said)
        extern volatile int nx2_nvn_calls_armed;
    }
    // (57 is an alignment: a game rounds a buffer's size up to it, and told 0 it made buffers of no size and was
    // ended soon after; a Switch 2, 2026-11-23. Which alignment isn't known: a page is a multiple of any it could be.)
    // (It is how a linear render target's rows are aligned, and the answer is 128, as measured on a Switch (nxnative, MIT). The page told
    // in its place for a week had Super Mario Bros. Wonder put the rows of the player's picture, 1024 bytes each, 4096 apart: 768 KB
    // past the end of what it had for it, over its own objects, and it ended in a fault some moments later; 2026-11-30.)
    if (name == 57) *value = 128;
    // (94, how many separate textures a shader may have; 26 to 31 and 62, the limits Silksong asks that were told as 0: a Switch's own, from the list its driver's answers
    // were measured in, as nxnative (MIT) has it; 2026-11-29)
    static const struct {
        u8 name;
        int value;
    } more[] = {{26, 131072}, {27, 16}, {28, 1536}, {29, 1024}, {30, 64}, {31, 1536}, {62, 134217728}, {94, SEPARATES},
                // (the sizes and the alignments any game may ask, of the same list: told 0, a game rounds up to nothing and divides by it.
                // Luigi's Mansion 3 asks 25 and 56 as it starts its graphics; one run ended at that line, 2026-11-29. What a GPU can
                // do, yes or no, is left as it was: this port hasn't all of it.)
                {24, 256}, {25, 4096}, {38, 16}, {39, 4096}, {45, 2048}, {51, 8}, {52, 8}, {53, 4}, {54, 32}, {55, 128}, {56, 32}, {58, 65536}, {60, 4}, {81, 65536}, {85, 262144},
                // (and the rest of the sizes and the limits, of the same list)
                {23, 2}, {32, 65535}, {33, 65535}, {34, 65535}, {35, 8}, {43, 262144}, {44, 15}, {61, 16384}, {63, 2048}, {64, 16384}, {65, 16384}, {70, 5},
                {78, 1024}, {79, 32}, {80, 4096}, {82, 65536}, {83, 256}, {84, 16384}, {86, 4096}, {88, 4}, {89, 2}, {91, 4096}, {92, 16384}, {93, 4096}, {95, 32}, {96, 65535},
                {99, 256}, {100, 16}, {103, 256}};
    for (u32 k = 0; NX2_SWITCH1_CODE && !try_nolimits && k < sizeof more / sizeof *more; k++)
        if (more[k].name == name) *value = more[k].value;
    static u8 said[128];
    if (name < 128 && said[name] < 2 && said[name]++ < 2) nx2_log("[nvn] the device is asked for value %u: told %d%s\n", (u64)name, (s64)*value, name < 23 || name == 36 || name == 37 ? "" : " (not a value known here)");
}
static u64 device_get_texture_handle(void *device, u32 texture_id, u32 sampler_id) {
    (void)device;
    return (u64)sampler_id << 32 | texture_id;
}
static u64 device_get_fetch_handle(void *device, u32 texture) { return (u64)device_get_texture_handle(device, texture, 0); }

static void pool_builder_defaults(PoolBuilder *b) { b->mem = NULL, b->size = 0, b->flags = 0; }
static void pool_builder_flags(PoolBuilder *b, u32 flags) { b->flags = flags; }
static void pool_builder_storage(PoolBuilder *b, void *mem, u64 size) { b->mem = mem, b->size = size; }
// The game's memory pools, in order of where they begin, each put in its place as it is made. (There was room for 4096, gone through one by
// one or put in order anew: Tears of the Kingdom has more at once as its world comes in, and what lay in those past the last was left out,
// models, textures and steps of compute alike: things missing, and a black picture now and then; 2026-12-01.)
// `best`: of this one and all before it, which goes on the furthest. Read without a lock: pools_turn is odd while they are being changed.
#define POOLS 32768u
static struct {
    u64 from, to;
    u32 flags, best;
} pools_at[POOLS];
static volatile u32 pools_count, pools_turn;
static volatile int pools_lock;  // (held while a place in the list is taken or let go)
static void pools_changing(void) { __atomic_store_n(&pools_turn, pools_turn + 1, __ATOMIC_RELAXED), __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static void pools_changed(u32 from) {
    for (u32 k = from; k < pools_count; k++) pools_at[k].best = k && pools_at[pools_at[k - 1].best].to >= pools_at[k].to ? pools_at[k - 1].best : k;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&pools_turn, pools_turn + 1, __ATOMIC_RELEASE);
}
static u32 pools_after(u64 a) {  // (the first pool that begins after the address)
    u32 lo = 0, hi = pools_count < POOLS ? pools_count : POOLS;
    while (lo < hi) {
        const u32 mid = (lo + hi) / 2;
        if (pools_at[mid].from <= a) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}
static int pools_put(u64 from, u64 to, u32 flags) {  // (with pools_lock held)
    if (pools_count >= POOLS) return 0;
    const u32 at = pools_after(from);
    pools_changing();
    memmove(&pools_at[at + 1], &pools_at[at], (size_t)(pools_count - at) * sizeof *pools_at);
    pools_at[at].from = from, pools_at[at].to = to, pools_at[at].flags = flags;
    pools_count++;
    pools_changed(at);
    return 1;
}
static void pools_out(u64 from, u64 to) {  // (with pools_lock held)
    for (u32 k = pools_after(from); k-- > 0 && pools_at[k].from == from;)
        if (pools_at[k].to == to) {
            pools_changing();
            memmove(&pools_at[k], &pools_at[k + 1], (size_t)(pools_count - k - 1) * sizeof *pools_at);
            pools_count--;
            pools_changed(k);
            return;
        }
}
// the pool that begins at or before an address and goes on the furthest (0: none that holds it)
static int pools_find(u64 a, u64 *from, u64 *to, u32 *flags) {
    for (;;) {
        const u32 turn = __atomic_load_n(&pools_turn, __ATOMIC_ACQUIRE);
        if (turn & 1) {
            svcSleepThread(1000);
            continue;
        }
        const u32 k = pools_after(a);
        const u32 b = k ? pools_at[k - 1].best & (POOLS - 1) : 0;
        const u64 f = k ? pools_at[b].from : 0, t = k ? pools_at[b].to : 0;
        const u32 g = k ? pools_at[b].flags : 0;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&pools_turn, __ATOMIC_RELAXED) != turn) continue;
        if (!k || a >= t) return 0;
        *from = f, *to = t, *flags = g;
        return 1;
    }
}
// the whole of a stretch lies in memory the game has given NVN (what is read of the game's is read only there)
// (Asked by every draw of each of its buffers: what was found last is kept by the page it was asked of, with a word that says it is whole.)
static int pool_holds(const void *at, u64 size) {
    static struct {
        u64 from, to, whole;
    } kept[1024];
    const u64 a = (u64)at;
    if (!size) return 0;
    const u32 row = (u32)(((a >> 12) * 0x9E3779B97F4A7C15ull) >> 54), turn = __atomic_load_n(&pools_turn, __ATOMIC_ACQUIRE);
    {
        const u64 f = __atomic_load_n(&kept[row].from, __ATOMIC_RELAXED), t = __atomic_load_n(&kept[row].to, __ATOMIC_RELAXED);
        if (__atomic_load_n(&kept[row].whole, __ATOMIC_RELAXED) == ((f ^ (t * 0x9E3779B97F4A7C15ull)) + turn + 1) && !(turn & 1) && a >= f && a + size <= t) return 1;
    }
    u64 f = 0, t = 0;
    u32 g = 0;
    if (!pools_find(a, &f, &t, &g) || a + size > t) return 0;
    __atomic_store_n(&kept[row].from, f, __ATOMIC_RELAXED), __atomic_store_n(&kept[row].to, t, __ATOMIC_RELAXED);
    __atomic_store_n(&kept[row].whole, (f ^ (t * 0x9E3779B97F4A7C15ull)) + turn + 1, __ATOMIC_RELAXED);
    return 1;
}
static int pool_holding(u64 address) { return pool_holds((const void *)address, 1); }
// how far the pool an address lies in goes on from it (0: it lies in none)
static u64 pool_left(const void *from) {
    u64 f = 0, t = 0;
    u32 g = 0;
    return pools_find((u64)from, &f, &t, &g) ? t - (u64)from : 0;
}
static struct {
    u64 from, to;
} pools_virtual[64];
static u32 pools_virtual_count;
static void queue_run_now(void);
// (said with a draw left out for where its indices lie: which pools are nearest that place)
static void pools_near(u64 address) {
    static u32 said_near;
    if (said_near++ >= 9) return;
    u64 below = 0, below_to = 0, above = ~0ull;
    for (u32 k = 0; k < pools_count; k++) {
        if (pools_at[k].from <= address && pools_at[k].from >= below) below = pools_at[k].from, below_to = pools_at[k].to;
        if (pools_at[k].from > address && pools_at[k].from < above) above = pools_at[k].from;
    }
    nx2_log("[nvn]   %u pools' places are kept; the nearest below is %p to %p, the nearest above begins at %p\n", (u64)pools_count, below, below_to, above);
    for (u32 k = 0; k < pools_virtual_count; k++)
        if (address >= pools_virtual[k].from && address < pools_virtual[k].to)
            nx2_log("[nvn]   the place is %x into a virtual pool taken to lie at %p to %p\n", address - pools_virtual[k].from, pools_virtual[k].from, pools_virtual[k].to);
}
// The game's memory as a buffer of the GPU's, whole pools of it: the buffer's name and where in it; 0 when it can't be had so.
static u32 vk_flags[16384];  // (a pool's flags, by its buffer's name: whether the CPU has it cached)
static u32 vk_direct(const void *at, u64 size, u32 *offset) {
    u32 name = glvk_direct(at, size, 0, 0, offset);
    if (!name) {
        const u64 a = (u64)at;
        u64 from = 0, to = 0;
        u32 flags = 0;
        if (pools_find(a, &from, &to, &flags) && a + size > to) to = 0;
        name = to ? glvk_direct(at, size, from, to, offset) : 0;
        if (!name) return 0;
        vk_flags[name & 16383] = flags;
    }
    if (!(vk_flags[name & 16383] & 5)) glvk_out(at, size);  // (uncached, or not said: what the CPU wrote is there at once, as the game has it)
    return name;
}
// Where the GPU has been told to write: numbers there are read by it as it comes to the draw, not copied as the draw is recorded.
enum { WROTE = 1 << 17 };
static struct {
    u32 page, at;  // (the page's number, and 1 + the picture it was last written in)
} wrote[WROTE];
static u32 wrote_place(u64 page) { return (u32)((page * 0x9E3779B97F4A7C15ull) >> 47) & (WROTE - 1); }
static void gpu_wrote(const u8 *from, u64 size) {
    const u64 a = (u64)from;
    if (!size) return;
    glvk_back(a, size);
    for (u64 page = a >> 12; page <= (a + size - 1) >> 12; page++) {
        const u32 k = wrote_place(page);
        wrote[k].page = (u32)page, wrote[k].at = picture + 1;
    }
}
static int gpu_wrote_any(const u8 *from, u64 size) {
    const u64 a = (u64)from;
    for (u64 page = a >> 12; size && page <= (a + size - 1) >> 12; page++) {
        const u32 k = wrote_place(page);
        if (wrote[k].page == (u32)page && wrote[k].at && picture + 1 - wrote[k].at < 120) return 1;
    }
    return 0;
}
static void pool_finalize(Pool *p) {
    // (One place in the list is let go, not every one with this memory: a game may make a pool over memory another pool of its
    // has, and end the older one after. Both were let go, and what was drawn from the newer one's memory was left out, as not in
    // memory the game gave: a game's passes over the whole picture among them, the table its colors go through too.)
    if (p->magic != NVN_MAGIC) return;
    // (The lists the game has handed over are run first: they are run later than they are handed over, and a game ends a pool
    // once it has handed over the last list that draws from it. A game's passes over the whole picture have their
    // four vertices in pools ended so; they were left out as "not in memory the game gave", the table its colors are passed
    // through was never drawn, and the scene came out as noise; 2026-11-24.)
    queue_run_now();
    while (__atomic_exchange_n(&pools_lock, 1, __ATOMIC_ACQUIRE)) svcSleepThread(20000);  // (it sleeps: a thread above the one that has it, on its core, would keep it from ever giving it back)
    if (p->mem) pools_out((u64)p->mem, (u64)p->mem + p->size);
    __atomic_store_n(&pools_lock, 0, __ATOMIC_RELEASE);
    if (p->mem) residents_ended(p->mem, p->size), early_ended();
    if (p->mem && nx2_vulkan) {  // (the GPU gives the memory up before the game has it back; by the port's thread)
        if (async_on) job_push(JOB_GONE, (u64)p->mem, (u64)p->mem + p->size), jobs_wait();
        else glvk_direct_gone((u64)p->mem, (u64)p->mem + p->size);
    }
    CRUMB("pool ended: %x bytes at %p, of %x\n", p->size, (u64)p->mem, (u64)armGetTls());
    SAY(8, "[nvn] a memory pool is ended: %x bytes at %p\n", p->size, (u64)p->mem);
    p->magic = 0;
}
// nvnMemoryPoolMapVirtual: a pool with no memory of its own is given another's, piece by piece. What is in such a pool is where
// the other's memory is: taken from the first piece (the game's pools of this kind are mapped whole, as far as seen).
typedef struct {
    Pool *physical;
    s64 physical_offset, virtual_offset;
    u64 size;
    u32 storage_class;
} Mapping;
static u64 pool_map_virtual(Pool *p, int count, const Mapping *m) {
    static u32 said;
    {
        static u32 said_all;
        for (int k = 0; k < count && m && said_all < 60; k++, said_all++)
            nx2_log("[nvn] a virtual pool (%p, %x bytes, at %p) is given piece %d of %d: %x bytes at %x of it, from %x of the pool at %p (%x bytes)\n", (u64)p, p->size, (u64)p->mem,
                    (s64)k, (s64)count, m[k].size, (u64)m[k].virtual_offset, (u64)m[k].physical_offset, (u64)(m[k].physical ? m[k].physical->mem : NULL),
                    m[k].physical ? m[k].physical->size : 0);
    }
    if (count > 0 && m && m[0].physical && m[0].physical->mem && !p->mem) p->mem = m[0].physical->mem + m[0].physical_offset - m[0].virtual_offset;
    if (p->mem && pools_virtual_count < 64) {
        u32 at = 0;
        while (at < pools_virtual_count && pools_virtual[at].from != (u64)p->mem) at++;
        pools_virtual[at].from = (u64)p->mem, pools_virtual[at].to = (u64)p->mem + p->size;
        if (at == pools_virtual_count) pools_virtual_count++;
    }
    if (nx2_debug && said++ < 6)
        nx2_log("[nvn] a pool with no memory of its own is given another's: %d pieces; the first, %x bytes of it at %x from %x of the other; it is at %p now\n",
                (s64)count, count > 0 && m ? m[0].size : 0, count > 0 && m ? (u64)m[0].virtual_offset : 0, count > 0 && m ? (u64)m[0].physical_offset : 0, (u64)p->mem);
    return 1;
}
static u64 pool_initialize(Pool *p, const PoolBuilder *b) {
    CRUMB("pool made: %x bytes at %p, of %x\n", b->size, (u64)b->mem, (u64)armGetTls());
    {
        // (Tears of the Kingdom ends with a fault as it loads its first models, about its 516th pool: from a little before, with Crash log
        // on, its threads go on one at a time, and which one is on the card before it does)
        static u32 made;
        extern volatile int nx2_slices;
        if (0 && __atomic_add_fetch(&made, 1, __ATOMIC_RELAXED) == 490 && nx2_log_waits() && nx2_built_config.title_id == 0x0100f2c0115b6000ull) nx2_log("[at] from here one thread at a time\n"), nx2_slices = 1;
    }
    p->magic = NVN_MAGIC, p->flags = b->flags, p->mem = b->mem, p->size = b->size;
    if (b->mem) {
        // (One thread at a time: a game makes pools from several threads at once, two took the same free place, and the pool
        // that lost it was known nowhere: the textures in it, a game's text among them, were left empty as "not in memory the
        // game gave". 275 places were kept and the textures' pool was in none; log, 2026-11-27.)
        while (__atomic_exchange_n(&pools_lock, 1, __ATOMIC_ACQUIRE)) svcSleepThread(20000);  // (it sleeps: a thread above the one that has it, on its core, would keep it from ever giving it back)
        const int put_ = pools_put((u64)b->mem, (u64)b->mem + b->size, b->flags);
        const u32 pools_ = pools_count;
        __atomic_store_n(&pools_lock, 0, __ATOMIC_RELEASE);
        if (!put_) SAY(4, "[nvn] no room to keep another memory pool's place (%u are kept): what is drawn from it is left out\n", (u64)pools_);
        static u32 most_;
        if (pools_ >= most_ + 1024) most_ = pools_, nx2_log("[nvn] %u memory pools are kept now\n", (u64)pools_);
    }
    SAY(12, "[nvn] a memory pool: %x bytes at %p, flags %x\n", b->size, (u64)b->mem, (u64)b->flags);
    return 1;
}
// the game has written to a stretch of a pool: the textures whose texels are there are to be given to OpenGL again
static void pool_flush(Pool *p, s64 offset, u64 size) {
    const u8 *a = p->mem + offset, *b = a + size;
    if (nx2_vulkan && a && pool_holds(a, size)) glvk_cache_lines((u64)a, size), glvk_cache_done();
    // (A compressed one was taken for four bytes a texel: Zelda's atlas of 5120x5120, twelve megabytes, for a hundred, and whatever was flushed
    // in the eighty-eight after it had the atlas given anew, whole, a tenth of a second each time, from memory the GPU's copies aren't in.)
    for (u32 k = 0; k < texture_top; k++) {  // (as far as records have been given, not all the room there is)
        Texture *t = &textures[k];
        if (!t->used || !t->mem || t->mem >= b) continue;
        const u64 span = t->storage ? t->storage : (u64)(t->stride > 0 ? t->stride : t->w * (s64)texel_bytes(t->format)) * (u64)t->h;
        if (t->mem + span <= a) continue;
        const u64 from = a > t->mem ? (u64)(a - t->mem) : 0, to = b < t->mem + span ? (u64)(b - t->mem) : span;
        part_take();
        if (!t->dirty) t->part_from = from, t->part_to = to, t->why = 4;
        else if (t->why == 4) {
            if (from < t->part_from) t->part_from = from;
            if (to > t->part_to) t->part_to = to;
        }
        t->dirty = 1;
        part_give();
    }
}

// (the game's word that it will read what the GPU wrote, or that it has written what the GPU will read: over Vulkan, the CPU's cache)
static void pool_invalidate(Pool *p, s64 offset, u64 size) {
    if (nx2_vulkan && p && p->mem && pool_holds(p->mem + offset, size)) glvk_cache_lines((u64)p->mem + (u64)offset, size), glvk_cache_done();
}
static void buffer_flush(Buffer *b, s64 offset, u64 size) {
    if (b && b->pool) pool_invalidate(b->pool, (s64)b->offset + offset, size);
}
static void buffer_builder_defaults(BufferBuilder *b) { b->pool = NULL, b->offset = 0, b->size = 0; }
static void buffer_builder_storage(BufferBuilder *b, Pool *pool, s64 offset, u64 size) { b->pool = pool, b->offset = offset, b->size = size; }
static u64 buffer_initialize(Buffer *buf, const BufferBuilder *b) {
    buf->pool = b->pool, buf->offset = b->offset, buf->size = b->size;
    return b->pool && b->pool->mem;
}
static void *buffer_map(const Buffer *buf) { return buf->pool && buf->pool->mem ? buf->pool->mem + buf->offset : NULL; }
static u64 buffer_address(const Buffer *buf) { return (u64)buffer_map(buf); }
static Pool *buffer_get_pool(const Buffer *buf) { return buf->pool; }
static s64 buffer_get_offset(const Buffer *buf) { return buf->offset; }

static void texture_builder_defaults(TextureBuilder *b) { memset(b, 0, sizeof *b), b->target = 1, b->format = F_RGBA8, b->depth = 1, b->levels = 1, b->block = -1, b->swizzle[0] = 2, b->swizzle[1] = 3, b->swizzle[2] = 4, b->swizzle[3] = 5; }
// (a texture from the game's files says how it is laid out: eight bytes, of which the first's low bits are the block height's log2)
static void texture_builder_packaged(TextureBuilder *b, const u8 *layout) { b->block = layout ? layout[0] & 7 : -1, b->deep = layout ? layout[0] >> 4 & 7 : 0; }
// (... and may say where its texels are, outside any pool: the driver copies them into the texture's memory when it is made. A
// Switch game's text came from such textures, and with this call unanswered they showed what their memory held before; 2026-11-28.)
static void texture_builder_packaged_data(TextureBuilder *b, const u8 *data) { b->data = data; }
static u64 texture_builder_storage_size(const TextureBuilder *b);
// (What a builder was told, read back: a game makes its smaller targets of the sizes it reads from the builder of the full one.
// Answered 0, as a call this port hadn't, those were textures of 0x0 that OpenGL refused, 37 of them; a game, 2026-11-26.)
static s32 texture_builder_get_width(const TextureBuilder *b) { return b->w; }
static s32 texture_builder_get_height(const TextureBuilder *b) { return b->h; }
static s32 texture_builder_get_depth(const TextureBuilder *b) { return b->depth; }
static s32 texture_builder_get_levels(const TextureBuilder *b) { return b->levels; }
static u32 texture_builder_get_format(const TextureBuilder *b) { return b->format; }
static u64 buffer_builder_get_size(const BufferBuilder *b) { return b->size; }
static u64 buffer_get_size(const Buffer *b) { return b->size; }
static void texture_builder_width(TextureBuilder *b, s32 v) { b->w = v; }
// (A game's glyphs are a texture of one channel read as alpha: without this its text was white boxes)
static void texture_builder_swizzle(TextureBuilder *b, u32 r, u32 g, u32 bl, u32 a) { b->swizzle[0] = (u8)r, b->swizzle[1] = (u8)g, b->swizzle[2] = (u8)bl, b->swizzle[3] = (u8)a; }
static void texture_builder_height(TextureBuilder *b, s32 v) { b->h = v; }
static void texture_builder_depth(TextureBuilder *b, s32 v) { b->depth = v; }
static void texture_builder_levels(TextureBuilder *b, s32 v) { b->levels = v; }
static void texture_builder_size1(TextureBuilder *b, s32 w) { b->w = w, b->h = 1; }
static void texture_builder_size3(TextureBuilder *b, s32 w, s32 h, s32 d) { b->w = w, b->h = h, b->depth = d; }
static u32 texture_builder_get_flags(const TextureBuilder *b) { return b->flags; }
static u32 texture_builder_get_target(const TextureBuilder *b) { return b->target; }
static Pool *texture_builder_get_pool(const TextureBuilder *b) { return b->pool; }
static void texture_builder_flags(TextureBuilder *b, u32 v) { b->flags = v; }
static void texture_builder_format(TextureBuilder *b, u32 v) { b->format = v; }
static void texture_builder_target(TextureBuilder *b, u32 v) { b->target = v; }
static void texture_builder_size(TextureBuilder *b, s32 w, s32 h) { b->w = w, b->h = h; }
static void texture_builder_storage(TextureBuilder *b, Pool *pool, s64 offset) { b->pool = pool, b->offset = offset; }
static void texture_builder_stride(TextureBuilder *b, s64 stride) { b->stride = stride; }
static void texture_builder_samples(TextureBuilder *b, s32 n) { b->samples = (u8)n; }
static void texture_builder_depth_mode(TextureBuilder *b, s32 m) { b->depth_mode = (u8)m; }
static s32 texture_builder_get_samples(const TextureBuilder *b) { return b->samples; }
static s32 texture_builder_get_depth_mode(const TextureBuilder *b) { return b->depth_mode; }
static s64 texture_builder_get_offset(const TextureBuilder *b) { return b->offset; }
static s64 texture_builder_get_stride(const TextureBuilder *b) { return b->stride; }
// (A linear texture's is its rows; any other's is worked out as the GPU lays it out, a layer padded to whole blocks. A kind this
// doesn't lay out, a 3D one or an unknown format, is given a size that is surely enough.)
volatile int nx2_nvn_calls_whole;  // (a thread's every call is being said: what the sizes asked for come to is said too)
// The block height a Switch 1 driver picks for a texture that doesn't say: one and a half times its rows are what must fill a block
// more than half (40 rows: 4 pieces, not 8), and with the flag 0x200 (a minimal layout, Tears of the Kingdom's) none at all when it would
// cost memory. (After nxnative's nvn_tex.c, whose shapes are measured from the driver's; MIT.)
static int block_picked(const TextureBuilder *b) {
    const Format *f = format_of((int)b->format);
    if (!NX2_SWITCH1_CODE || b->block >= 0 || !f || b->target == 2 || (b->flags & TEX_LINEAR)) return b->block;
    const int w = b->w > 0 ? b->w : 1, h = b->h > 0 ? b->h : 1, levels = b->levels > 0 ? b->levels : 1;
    const u32 rows = ((u32)h + f->bh - 1) / f->bh * 3 / 16;
    const int block = rows >= 16 ? 4 : rows >= 8 ? 3 : rows >= 4 ? 2 : rows >= 2 ? 1 : 0;
    if ((b->flags & 0x200) && block) {
        const int layered = b->target == 4 || b->target == 8 || b->target == 9;
        u32 first = 0, none = 0;
        u64 large = texture_layout(f, w, h, levels, block, NULL, &first), small = texture_layout(f, w, h, levels, 0, NULL, &none);
        if (layered) large = layer_pad(large, first, (int)b->target), small = layer_pad(small, none, (int)b->target);
        if (large != small) return 0;
    }
    return block;
}
// --- exact begin
// What a texture's texels take, to the byte (as nxnative has it of Nintendo's driver, MIT): its levels, each in whole blocks; a layer of an
// array or a face of a cube filled up to a whole block; one whose rows lie one after another, its rows.
static u64 level_begins_3d(const Format *f, int w, int h, int d, int level, u32 high, u32 deep);
static u64 storage_exact(const TextureBuilder *b, const Format *f) {
    const int w = b->w > 0 ? b->w : 1, h = b->h > 0 ? b->h : 1, d = b->depth > 0 ? b->depth : 1, levels = b->levels > 0 ? b->levels : 1;
    if (b->flags & TEX_LINEAR) {
        const u64 align = b->flags & 0x40 ? 128 : 32, row = b->stride > 0 ? (u64)b->stride : ((u64)((u32)w + f->bw - 1) / f->bw * f->bytes + align - 1) & ~(align - 1);
        return row * (u64)h;
    }
    if (b->target == 2) {
        u8 high = 0, deep = 0;
        blocks_3d(f, w, h, d, levels, b->block, b->deep, b->flags, &high, &deep);
        return level_begins_3d(f, w, h, d, levels, high, deep);
    }
    u32 first = 0;
    const u64 one = texture_layout(f, w, h, levels, block_picked(b), NULL, &first);
    if (b->target == 4 || b->target == 8 || b->target == 9) return layer_pad(one, first, (int)b->target) * (u64)(b->target == 8 ? 6 : d);
    return one;
}
// --- exact end
static u64 texture_builder_storage_size(const TextureBuilder *b) {
    if (NX2_SWITCH1_CODE && sizes_exact() && b->samples <= 1) {
        const Format *const f_ = format_of((int)b->format);
        // (a plain one, an array, a cube or a 3D one; of depth, the texel's own size)
        if (f_ && (b->target == 1 || b->target == 2 || b->target == 4 || b->target == 8) && !whole_kind((int)b->format)) return storage_exact(b, f_);
    }
    const u64 w = b->w > 0 ? (u64)b->w : 1, h = b->h > 0 ? (u64)b->h : 1, d = b->depth > 0 ? (u64)b->depth : 1;
    const Format *f = format_of((int)b->format);
    if ((b->flags & TEX_LINEAR) || !f || b->target == 2) {
        const u64 row = b->stride > 0 ? (u64)b->stride : w * texel_bytes((int)b->format);
        u64 size = row * h;
        if (d > 1 || b->levels > 1 || b->target != 1) size = (size * d * (b->target == 8 || b->target == 9 ? 6 : 1) * 4 / 3 + 0xFFFF) & ~0xFFFFull;
        return (size + 0xFFF) & ~0xFFFull;
    }
    u32 first = 0;
    const u64 one = texture_layout(f, (int)w, (int)h, b->levels > 0 ? b->levels : 1, block_picked(b), NULL, &first);
    const u64 layer = layer_pad(one, first, (int)b->target);
    const u64 answer = (layer * (NX2_SWITCH1_CODE && b->target == 8 ? 6 : b->target == 1 ? 1 : d) + 0xFFF) & ~0xFFFull;
    extern volatile int nx2_nvn_calls_whole;
    if (nx2_nvn_calls_whole) nx2_log("[call]   the storage size told: %x (%dx%dx%d, %d levels, format %d, target %d, flags %x, block %d, its pool %p at %x)\n", answer, (s64)b->w, (s64)b->h,
                                     (s64)b->depth, (s64)b->levels, (s64)b->format, (s64)b->target, (u64)b->flags, (s64)b->block, (u64)b->pool, (u64)b->offset);
    return answer;
}
static u64 texture_builder_alignment(const TextureBuilder *b) {
    if (NX2_SWITCH1_CODE && sizes_exact()) return b->flags & 0x40 ? 128 : b->flags & TEX_LINEAR ? 32 : 512;
    return 0x1000;
}
static u64 texture_initialize(Named *t, const TextureBuilder *b) {
    static u32 next;  // (where the search for a free record starts: after the last one given)
    for (u32 tries = 0; tries < TEXTURES; tries++) {
        const u32 k = __atomic_fetch_add(&next, 1, __ATOMIC_RELAXED) % TEXTURES;
        if (!__atomic_exchange_n(&textures[k].used, 1, __ATOMIC_ACQ_REL)) {
            Texture *x = &textures[k];
            x->renew = 1;
            x->retry_picture = 0;
            x->times = 0, x->why = 0;
            {  // (texels written into the one this number was before, and never given: not this one's)
                writes_take();
                for (int w = 0; w < WRITES; w++)
                    if (writes[w].texels && writes[w].texture == (int)k) writes[w].texels = NULL;
                x->written = 0;
                writes_give();
            }
            if (k >= texture_top) texture_top = k + 1;
            x->w = b->w, x->h = b->h, x->format = (int)b->format, x->flags = (int)b->flags, x->window = 0, x->stride = b->stride;
            x->depth = b->depth > 0 ? b->depth : 1, x->levels = b->levels > 0 ? b->levels : 1, x->target = (int)b->target;
            x->mem = b->pool ? b->pool->mem + b->offset : NULL;
            x->pool = b->pool, x->offset = (u64)b->offset;
            x->room = b->pool && (u64)b->offset < b->pool->size ? b->pool->size - (u64)b->offset : 0;
            x->block = block_picked(b), x->drawn_to = 0;
            if (b->target == 2 && format_of((int)b->format)) blocks_3d(format_of((int)b->format), x->w, x->h, x->depth, x->levels, b->block, b->deep, b->flags, &x->high3, &x->deep3);
            x->samples = b->samples, x->depth_mode = b->depth_mode, x->storage = texture_builder_storage_size(b);
            memcpy(x->swizzle, b->swizzle, 4);
            if (x->format == 109 || x->format == 113 || x->format == 118 || x->format == 55 || x->format == 153)  // (RGBX and the like: what lies where alpha would isn't it)
                for (u32 k_ = 0; k_ < 4; k_++)
                    if (x->swizzle[k_] == 5) x->swizzle[k_] = 1;
            if (b->data && x->mem) {
                u64 bytes = texture_builder_storage_size(b);
                if (bytes > x->room) bytes = x->room;
                static u32 said;
                if (said < 12) said++, nx2_log("[nvn] a packaged texture (%dx%d, format %d): %u bytes of its texels copied from %p into its memory\n", (s64)b->w, (s64)b->h, (s64)b->format, bytes, (u64)b->data);
                {  // (no more than is there to read: the game's own block may end before the size worked out here)
                    MemoryInfo mi;
                    u32 pi;
                    if (R_FAILED(svcQueryMemory(&mi, &pi, (u64)b->data)) || !(mi.perm & Perm_R)) bytes = 0;
                    else if ((u64)b->data + bytes > mi.addr + mi.size) bytes = mi.addr + mi.size - (u64)b->data;
                }
                memcpy(x->mem, b->data, bytes);
            }
            x->dirty = 1;
            t->magic = NVN_MAGIC, t->id = k;
            return 1;
        }
    }
    SAY(4, "[nvn] no room for another texture\n");
    return 0;
}
static void texture_ended(u32 id) { textures[id].mem = NULL, textures[id].dirty = 0, textures[id].window = 0, textures[id].used = 0; }
static void texture_finalize(Named *t) {
    // (its OpenGL texture is deleted by the host when the record is next used: texture_ready)
    if (texture_index(t)) {
        if (async_on) job_push(JOB_TEXTURE_END, t->id, 0);  // (after the lists handed over so far, which may draw with it)
        else texture_ended(t->id);
    }
    t->magic = 0;
}
static Texture *texture_record(const Named *t) { return texture_index(t) ? &textures[t->id] : NULL; }
static s32 texture_get_width(const Named *t) { return texture_record(t) ? texture_record(t)->w : 0; }
static s32 texture_get_height(const Named *t) { return texture_record(t) ? texture_record(t)->h : 0; }
static s32 texture_get_depth(const Named *t) { return texture_record(t) ? texture_record(t)->depth : 0; }
static s32 texture_get_levels(const Named *t) { return texture_record(t) ? texture_record(t)->levels : 0; }
static s32 texture_get_format(const Named *t) { return texture_record(t) ? texture_record(t)->format : 0; }
static s32 texture_get_target(const Named *t) { return texture_record(t) ? texture_record(t)->target : 0; }
static s32 texture_get_flags(const Named *t) { return texture_record(t) ? texture_record(t)->flags : 0; }
// (Where a texture's texels are: a game finds the block of its own memory the texture took by them, to free it or to see it
// as another texture. Answered 0, Silksong read 0x178 bytes into no pool at all and was closed for it, at its first
// texture let go (its code at main+11d2654; 2026-11-29).)
static const Pool *texture_get_pool(const Named *t) { return texture_record(t) ? texture_record(t)->pool : NULL; }
static s64 texture_get_offset(const Named *t) { return texture_record(t) ? (s64)texture_record(t)->offset : 0; }
static s32 texture_get_samples(const Named *t) { return texture_record(t) ? texture_record(t)->samples : 0; }
static s32 texture_get_depth_mode(const Named *t) { return texture_record(t) ? texture_record(t)->depth_mode : 0; }
static s64 texture_get_stride(const Named *t) { return texture_record(t) ? texture_record(t)->stride : 0; }
// --- view offset begin
// Where in a texture's memory what a view sees of it begins: its first level, and its first layer. (A game that puts a texture's levels
// into its memory as they are read asks it of each: answered 0, as a call this port hadn't, each went over the first level, or, of another
// texture's size, past its end. Tears of the Kingdom asks it thousands of times. What it is made of is nxnative's, MIT: view_offset.)
static u64 level_begins_3d(const Format *f, int w, int h, int d, int level, u32 high, u32 deep) {
    u64 at = 0;
    for (int l = 0; l < level; l++) {
        const u32 lw = (u32)(w >> l) ? (u32)(w >> l) : 1, lh = (u32)(h >> l) ? (u32)(h >> l) : 1, ld = (u32)(d >> l) ? (u32)(d >> l) : 1;
        const u32 tw = (lw + f->bw - 1) / f->bw, th = (lh + f->bh - 1) / f->bh, gobs = (tw * f->bytes + 63) / 64;
        u32 by = 1u << high, bz = 1u << deep;
        while (by > 1 && th <= 8 * (by / 2)) by /= 2;
        while (bz > 1 && ld <= bz / 2) bz /= 2;
        at += (u64)((ld + bz - 1) / bz) * ((th + 8 * by - 1) / (8 * by)) * 512 * by * bz * gobs;
    }
    return at;
}
static void blocks_3d(const Format *f, int w, int h, int d, int levels, int block, int deep, u32 flags, u8 *high3, u8 *deep3) {
    const u32 z = d > 0 ? (u32)d + (u32)d / 2 : 1;
    *high3 = (u8)(block >= 0 ? block : 0), *deep3 = (u8)(block >= 0 ? deep : z >= 16 ? 4 : z >= 8 ? 3 : z >= 4 ? 2 : z >= 2 ? 1 : 0);
    if (block < 0 && (flags & 0x200) && *deep3 && level_begins_3d(f, w, h, d, levels, 0, 0) != level_begins_3d(f, w, h, d, levels, 0, *deep3)) *deep3 = 0;
}
static s64 view_begins(const Texture *t, int level, int layer) {
    const Format *f = format_of(t->format);
    if (!f || (t->flags & TEX_LINEAR) || level < 0 || layer < 0 || level > 15) return 0;
    if (t->target == 2) return (s64)level_begins_3d(f, t->w, t->h, t->depth, level, t->high3, t->deep3);
    u32 first = 0;
    const u64 one = texture_layout(f, t->w, t->h, t->levels < 16 ? t->levels : 16, t->block, NULL, &first);
    const u64 at = level ? texture_layout(f, t->w, t->h, level, t->block, NULL, NULL) : 0;
    return (s64)(at + layer_pad(one, first, t->target) * (u64)layer);
}
// --- view offset end
static s64 texture_get_view_offset(const Named *t, const void *view);
static u64 texture_get_storage(const Named *t) { return texture_record(t) ? texture_record(t)->storage : 0; }
static u64 texture_get_address(const Named *t) { return texture_record(t) ? (u64)texture_record(t)->mem : 0; }
static void texture_get_swizzle(const Named *t, s32 *r, s32 *g, s32 *b, s32 *a) {
    static const u8 plain[4] = {2, 3, 4, 5};
    const u8 *w = texture_record(t) ? texture_record(t)->swizzle : plain;
    if (r) *r = w[0];
    if (g) *g = w[1];
    if (b) *b = w[2];
    if (a) *a = w[3];
}
static void *pool_map(const Pool *p) { return p->mem; }
static u64 pool_address(const Pool *p) { return (u64)p->mem; }
static u64 pool_size(const Pool *p) { return p->size; }
static u32 pool_flags(const Pool *p) { return p->flags; }
static u64 big(void) { return 0x1000000; }
static u64 zcull(void) { return 0x10000; }
static u64 clock_now(void) { return armTicksToNs(armGetSystemTick()); }
// (the moment a report of a counter was made, in nanoseconds: the report says it, the clock doesn't)
static u64 clock_of(void *device, const u64 *report) {
    (void)device;
    return NX2_SWITCH1_CODE && !try_nogputime && report ? report[1] : clock_now();
}

static u64 texture_pool_initialize(void *pool, const Pool *memory, s64 offset, int count) {
    (void)pool, (void)memory, (void)offset;
    nx2_log("[nvn] a texture pool of %d descriptors\n", (s64)count);
    return 1;
}
// (16 bytes and no more: that is what a game's SDK 20 has of them. Silksong steps through an array of them 0x10 apart
// (main+11fe594); with the 24 this was, each wrote over the one after it, or over the caller's stack; 2026-11-29.)
typedef struct {
    u32 magic;
    u16 layer, layers, format;  // the first layer, how many; the format it is to be seen in (NVN's number), or 0: its own
    u16 swizzle;                // which channel each of the four is read from, when the view says: three bits each (NVN's numbers)
    u8 level, levels;           // the first level, how many (0: not said)
    u8 target;                  // the kind of texture it is to be seen as (NVN's number + 1), or 0: its own
    u8 said;                    // which of them the game has set: 1 levels, 2 layers, 4 the swizzle
} View;
_Static_assert(sizeof(View) == 16, "a view is the game's memory, 16 bytes of it");
// (said once for each pair: which formats the game's views see its textures in)
static void view_said(const Named *t, const View *v, const char *where) {
    static u32 pairs[48], count;
    if (!v || v->magic != NVN_MAGIC || (!v->format && !v->target) || !texture_index(t)) return;
    const Texture *x = &textures[t->id];
    const u32 pair = (u32)x->format | (u32)v->format << 10 | (u32)v->target << 20 | (u32)x->target << 24;
    for (u32 k = 0; k < count; k++)
        if (pairs[k] == pair) return;
    if (count >= 48) return;
    pairs[count++] = pair;
    nx2_log("[nvn] a view (%s) sees a texture of format %d, target %d as format %d, target %d (0: its own)\n", where, (s64)x->format, (s64)x->target, (s64)v->format, (s64)v->target - 1);
}
static void texture_pool_register(void *pool, u32 id, const Named *t, const void *view) {
    (void)pool;
    if (id < 32768) {
        const View *w = view;
        ViewAt at_ = {0};
        if (w && w->magic == NVN_MAGIC) at_ = (ViewAt){w->level, w->levels, w->target, w->said, w->layer, w->layers, w->format, w->swizzle};
        if (async_on) job_push(JOB_TEXTURE_AT, id | (u64)at_.layer << 16 | (u64)at_.layers << 32 | (u64)at_.format << 48, texture_index(t) | (u64)at_.level << 16 | (u64)at_.levels << 24 | (u64)at_.target << 32 | (u64)at_.said << 40 | (u64)at_.swizzle << 48);
        else texture_of[id] = (u16)texture_index(t), view_at[id] = at_;
        if (texture_index(t)) early_ask(&textures[texture_index(t) - 1]);
    }
    // (A view's swizzle is taken for the texture's own: OpenGL has it of a texture, not of a view of one, and a texture seen two
    // ways at once isn't followed. A game's glyphs are one channel, seen as alpha through their view.)
    const View *v = view;
    view_said(t, v, "read");
    if (!nx2_vulkan && v && v->magic == NVN_MAGIC && (v->said & 4) && texture_index(t)) {
        Texture *x = &textures[t->id];
        const u8 four[4] = {v->swizzle & 7, v->swizzle >> 3 & 7, v->swizzle >> 6 & 7, v->swizzle >> 9 & 7};
        if (memcmp(x->swizzle, four, 4)) memcpy(x->swizzle, four, 4), x->swizzle_new = 1;
    }
    SAY(8, "[nvn] descriptor %u is texture %d\n", (u64)id, (s64)texture_index(t) - 1);
    if (frame_watch && picture - frame_watch < 3 && texture_index(t) && (textures[t->id].flags & 8)) nx2_log("[frame] (picture %u) descriptor %x is told to be texture %d (%dx%d, format %d)\n", (u64)picture, (u64)id,
                (s64)t->id, (s64)textures[t->id].w, (s64)textures[t->id].h, (s64)textures[t->id].format);
}
static void sampler_builder_defaults(SamplerBuilder *b) {
    memset(b, 0, sizeof *b);
    b->min = b->mag = 1, b->ws = b->wt = b->wr = 1, b->compare_func = 2, b->lod_max = 1000.0f, b->anisotropy = 1.0f;  // (as NVN has them, by nxnative's notes: filtered, repeated)
}
static void sampler_builder_filter(SamplerBuilder *b, u32 min, u32 mag) { b->min = min, b->mag = mag; }
static void sampler_builder_wrap(SamplerBuilder *b, u32 s, u32 t, u32 r) { b->ws = s, b->wt = t, b->wr = r; }
static void sampler_builder_compare(SamplerBuilder *b, u32 mode, u32 func) { b->compare = mode, b->compare_func = func; }
static void sampler_builder_lod_clamp(SamplerBuilder *b, float min, float max) { b->lod_min = min, b->lod_max = max; }
static void sampler_builder_lod_bias(SamplerBuilder *b, float bias) { b->lod_bias = bias; }
static void sampler_builder_anisotropy(SamplerBuilder *b, float most) { b->anisotropy = most; }
static void sampler_builder_reduction(SamplerBuilder *b, u32 r) { b->reduction = r; }
static void sampler_builder_border(SamplerBuilder *b, const float *color) {
    if (color) memcpy(b->border, color, 16);
}
static u64 sampler_initialize(Named *s, const SamplerBuilder *b) {
    // (One sampler for all that say the same, and none is ever let go: a game makes them by the thousand, of a few dozen kinds.
    // Each had a place of its own, the 256 places ran out, and a texture read with a sampler past those was read with none:
    // nearest texel, and repeated past its edges. A game's table of colors was read so; 2026-11-24.)
    for (u32 k = 0; k < SAMPLERS; k++)
        if (samplers[k].used && !memcmp(&samplers[k].b, b, sizeof *b)) {
            s->magic = NVN_MAGIC, s->id = k;
            return 1;
        }
    for (u32 k = 0; k < SAMPLERS; k++)
        if (!__atomic_exchange_n(&samplers[k].used, 1, __ATOMIC_ACQ_REL)) {
            samplers[k].b = *b, samplers[k].pooled = 0;
            s->magic = NVN_MAGIC, s->id = k;
            SAY(8, "[nvn] a sampler: filters %u, %u; wrap %u, %u; compared %u (%u)\n", (u64)b->min, (u64)b->mag, (u64)b->ws, (u64)b->wt, (u64)b->compare, (u64)b->compare_func);
            return 1;
        }
    static int said;
    if (!said++) nx2_log("[nvn] no room for another sampler (%d are kept)\n", (s64)SAMPLERS);
    return 0;
}
static void sampler_pool_register(void *pool, u32 id, const Named *s) {
    (void)pool;
    if (id < 4096) {
        const u16 record = s && s->magic == NVN_MAGIC && s->id < SAMPLERS ? (u16)(s->id + 1) : 0;
        if (async_on) job_push(JOB_SAMPLER_AT, id, record);
        else sampler_of[id] = record;
    }
}
static void sampler_pool_register_builder(void *pool, u32 id, const SamplerBuilder *b) {  // (a sampler made on the spot, of the pool's own)
    Named made = {0, 0};
    // (one sampler for all the builders that say the same: a game registers them anew as it goes, and there aren't that many kinds)
    for (u32 k = 0; k < SAMPLERS; k++)
        if (samplers[k].used && samplers[k].pooled && !memcmp(&samplers[k].b, b, sizeof *b)) {
            made.magic = NVN_MAGIC, made.id = k;
            sampler_pool_register(pool, id, &made);
            return;
        }
    if (sampler_initialize(&made, b)) samplers[made.id].pooled = 1, sampler_pool_register(pool, id, &made);
}

static u64 program_initialize(Named *p, void *device) {
    (void)device;
    for (u32 k = 0; k < PROGRAMS; k++)
        if (!__atomic_exchange_n(&programs[k].used, 1, __ATOMIC_ACQ_REL)) {
            programs[k].state = 0, programs[k].src[0] = programs[k].src[1] = NULL, programs[k].gl = 0, programs[k].gl_other = 0, programs[k].later = NULL, programs[k].key[0] = programs[k].key[1] = 0, programs[k].ntex = programs[k].nsamp = 0;
            p->magic = NVN_MAGIC, p->id = k;
            return 1;
        }
    nx2_log("[nvn] no room for another program\n");
    return 0;
}
// A compiled shader's number: a sum over all of its data, as tools/maxwell.py does it (fnv), eight bytes at a time.
static u64 shader_key(const u8 *data, u32 size) {
    u64 h = 0xCBF29CE484222325ull;
    for (u32 i = 0; i + 8 <= size; i += 8) {
        u64 w;
        memcpy(&w, data + i, 8);
        h = (h ^ w) * 0x100000001B3ull;
    }
    return h;
}
// The compiled shaders the port's file has no translation of are written to the card, each once, as the game gives them:
// <folder>/shaders-unknown.bin, which tools/shaders.py on a PC translates and adds to <folder>/shaders.bin. So a game needs no
// reading of its own archives. A record: "NX2V", the data's size, the shader's number, where in the data its own constants begin (0: nowhere known), a word of zero, the data. The file is added to from one
// run to the next: what it holds already is read first (and a last record cut short by the game's end is written over).
#define UNKNOWN_SET (1u << 18)
static void unknown_write(u64 key, const u8 *data, u32 size, u32 constants) {
    static FILE *f;
    static u64 *set, bytes;
    static int tried;
    static u32 held, written;
    if (!key || !data) return;
    if (!tried) {
        tried = 1;
        set = calloc(UNKNOWN_SET, sizeof *set);
        f = set ? fopen(nx2_at("shaders-unknown.bin"), "r+b") : NULL;
        if (!f && set) f = fopen(nx2_at("shaders-unknown.bin"), "w+b");
        long total = 0, at = 0;
        if (f && !fseek(f, 0, SEEK_END)) total = ftell(f);
        while (f && at + 24 <= total) {
            u32 head[2] = {0};
            u64 k = 0;
            if (fseek(f, at, SEEK_SET) || fread(head, 4, 2, f) != 2 || fread(&k, 8, 1, f) != 1) break;
            if (head[0] != 0x5632584E /* NX2V */ || head[1] > (4u << 20) || at + 24 + (long)head[1] > total) break;
            at += 24 + (long)head[1];
            u32 i = (u32)(k * 0x9E3779B97F4A7C15ull >> 46);
            while (set[i] && set[i] != k) i = (i + 1) & (UNKNOWN_SET - 1);
            if (!set[i]) set[i] = k, held++;
        }
        if (f) fseek(f, at, SEEK_SET);
        bytes = (u64)at;
        nx2_log("[nvn] shaders with no translation are written to <folder>/shaders-unknown.bin (%s; it holds %u from before, %u KB)\n",
                f ? "for tools/shaders.py on a PC" : "which could NOT be opened", (u64)held, bytes >> 10);
    }
    if (f && held < UNKNOWN_SET / 4 * 3 && bytes + size < (2040ull << 20)) {
        u32 i = (u32)(key * 0x9E3779B97F4A7C15ull >> 46);
        while (set[i] && set[i] != key) i = (i + 1) & (UNKNOWN_SET - 1);
        if (!set[i]) {
            const u32 head[2] = {0x5632584E, size}, tail[2] = {constants, 0};
            set[i] = key, held++;
            if (fwrite(head, 4, 2, f) == 2 && fwrite(&key, 8, 1, f) == 1 && fwrite(tail, 4, 2, f) == 2 && fwrite(data, 1, size, f) == size) {
                bytes += 24 + size, written++;
                fflush(f);
                // (on the card, in case the game is ended with no warning: each of the first ones, then every 64th)
                if (written <= 64 || !(written & 63)) fsync(fileno(f));
                if (written == 1 || written == 10 || written == 100 || !(written % 1000))
                    nx2_log("[nvn] %u shaders with no translation written this run (the file: %u shaders, %u KB)\n", (u64)written, (u64)held, bytes >> 10);
            } else {
                nx2_log("[nvn] <folder>/shaders-unknown.bin couldn't be written to (after %u KB): no more is\n", bytes >> 10);
                fclose(f), f = NULL;
            }
        }
    }
}
static void pack_open(void);
static const PackEntry *pack_find(u64 vs, u64 fs);
// A shader given alone, of the other kind of header (0x12345679; a game's compute shaders, as far as known): written to
// <folder>/shaders-lone.bin for a PC to look at, each once. A record: "NX2L", the data's size, the shader's number, the size of
// what follows the data of its control section (0x800 bytes of it), a zero, the data, the control section's bytes.
static void lone_write(Program *g) {
    static u64 seen[1024];
    static u32 count;
    static FILE *f;
    static int tried;
    if (!tried) {
        tried = 1;
        f = fopen(nx2_at("shaders-lone.bin"), "r+b");
        if (!f) f = fopen(nx2_at("shaders-lone.bin"), "w+b");
        long total = 0, at = 0;
        if (f && !fseek(f, 0, SEEK_END)) total = ftell(f);
        while (f && at + 24 <= total && count < 1024) {
            u32 head[2] = {0}, tail[2] = {0};
            u64 k = 0;
            if (fseek(f, at, SEEK_SET) || fread(head, 4, 2, f) != 2 || fread(&k, 8, 1, f) != 1 || fread(tail, 4, 2, f) != 2) break;
            if (head[0] != 0x4C32584E || at + 24 + (long)head[1] + (long)tail[0] > total) break;
            at += 24 + (long)head[1] + (long)tail[0];
            seen[count++] = k;
        }
        if (f) fseek(f, at, SEEK_SET);
    }
    for (u32 k = 0; k < count; k++)
        if (seen[k] == g->lone_key) return;
    if (!f || count >= 1024) return;
    const u32 head[2] = {0x4C32584E, g->lone_size}, tail[2] = {0x780, 0};
    seen[count++] = g->lone_key;
    fwrite(head, 4, 2, f), fwrite(&g->lone_key, 8, 1, f), fwrite(tail, 4, 2, f), fwrite(g->lone_raw, 1, g->lone_size, f), fwrite(g->lone_control, 1, 0x780, f);
    fflush(f), fsync(fileno(f));
    nx2_log("[nvn] a shader given alone (%x, %u bytes) is written to <folder>/shaders-lone.bin: %u there now\n", g->lone_key, (u64)g->lone_size, (u64)count);
}
// (As the host: the game gives a program its shaders on threads of its own, where the C library's files can't be used. One
// thread at a time.)
static void h_unknown(Program *g) {
    static int busy;
    while (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(100000);
    CRUMB("load: program %u of %x: key %x (%u), %x (%u), lone %x (%u, bare %d)\n", (u64)(g - programs), (u64)armGetTls(), g->key[0], (u64)g->raw_size[0], g->key[1], (u64)g->raw_size[1], g->lone_key, (u64)g->lone_size, (s64)g->lone_bare);
    pack_open();
    if (g->lone_bare) {
        lone_write(g);
#ifdef NX2_TRANSLATOR
        // (a header is put before its code for the translator; its own constants begin so much later)
        u8 *whole = compute_text(g->lone_key) ? NULL : malloc((size_t)g->lone_size + 0x100);
        if (whole) {
            u32 five[5] = {1, 1, 1, 0, 0};
            const u32 header = 0x12345679;
            memset(whole, 0, 0x100), memcpy(whole, &header, 4), memcpy(whole + 0x100, g->lone_raw, g->lone_size);
            memcpy(five, g->lone_control + 0x748, 12), memcpy(five + 3, g->lone_control + 0x710, 4), memcpy(five + 4, g->lone_control + 0x754, 4);
            const int made = added_translate(g->lone_key, whole, g->lone_size + 0x100, g->lone_constants < g->lone_size ? g->lone_constants + 0x100 : 0, five);
            nx2_log("[nvn] a compute shader given with no header (%x, %u bytes, %u x %u x %u to a group): %s\n", g->lone_key, (u64)g->lone_size, (u64)five[0], (u64)five[1],
                    (u64)five[2], made ? "translated" : "NOT translated");
            free(whole);
        }
        if (!compute_text(g->lone_key))
#endif
            g->lone_key = 0;
        g->lone_bare = 0;
    } else
    if (g->lone_key) {
        lone_write(g);
#ifdef NX2_TRANSLATOR
        if (!compute_text(g->lone_key)) {
            u32 five[5] = {1, 1, 1, 0, 0};
            memcpy(five, g->lone_control + 0x748, 12), memcpy(five + 3, g->lone_control + 0x710, 4), memcpy(five + 4, g->lone_control + 0x754, 4);
            added_translate(g->lone_key, g->lone_raw, g->lone_size, g->lone_constants < g->lone_size ? g->lone_constants : 0, five);
        }
#endif
    }
    if (!pack_find(g->key[0], g->key[1])) {
        for (int k = 0; k < 2; k++) {
            if (!g->key[k] || pack_find(k ? 0 : g->key[0], k ? g->key[1] : 0)) continue;
#ifdef NX2_TRANSLATOR
            if (added_translate(g->key[k], g->raw[k], g->raw_size[k], g->constant_offset[k], NULL)) continue;
#endif
            CRUMB("load:  stage %d unknown\n", (s64)k);
            unknown_write(g->key[k], g->raw[k], g->raw_size[k], g->constant_offset[k]);
        }
    }
    CRUMB("load:  it is known\n");
    n_shaders_set++;
#if defined(NX2_TRANSLATOR) && defined(NX2_BUILT_NUP)
    loading_by_game();
#endif
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}
static void (*host_unknown)(Program *);
#ifdef NX2_BUILT_NUP
#include "prepare.h"
#endif
#if !defined(NX2_BUILT_NUP) || !defined(NX2_TRANSLATOR)
static int drawn_open(void) { return 0; }
static void drawn_again(void) {}
#endif
// What a program is given: for each stage, where the compiled shader's data is (a buffer's address: here, a pointer) and its
// control section, which says the data's size at 0x704. The data: 0x30 bytes of header, then the shader's own header, whose
// first word says the stage (bits 10 to 13: 1 vertex, 5 fragment), then the code.
typedef struct {
    const u8 *data, *control;
} ShaderData;
volatile int nx2_loading;  // (the game makes its programs, and has shown no picture: what would be said of each isn't)
static u64 program_set_shaders(Named *p, int count, const ShaderData *data) {
    nx2_loading = picture < 1;
    CRUMB("load: shaders of program %u: %d stages, at %p (data %p, control %p), called from %x\n", (u64)p->id, (s64)count, (u64)data, data ? (u64)data->data : 0, data ? (u64)data->control : 0, (u64)__builtin_return_address(0));
    if (p->magic == NVN_MAGIC && p->id < PROGRAMS) {
        Program *g = &programs[p->id];
        g->src[0] = pending[0], g->src[1] = pending[1], g->state = 0, g->gl_other = 0, g->later = NULL, g->key[0] = g->key[1] = 0;
        g->constant_offset[0] = g->constant_offset[1] = 0;
        g->shader_constants = 0;
        g->lone_key = 0, g->lone_bare = 0;
        for (int k = 0; data && k < count && k < 6 && !(pending[0] && pending[1]); k++) {
            // (A later SDK's entries are three words each, the third a zero: seen so when, read as two words each, the second
            // entry would have no data and yet a control section. A game, 2026-11-26: its fragment shaders were all passed over.)
            const u64 *w = (const u64 *)data;
            const int wide = count >= 2 && !w[2] && w[3];
            const u8 *d = wide ? (const u8 *)w[3 * k] : data[k].data, *ctl = wide ? (const u8 *)w[3 * k + 1] : data[k].control;
            u32 magic = 0, ctl_magic = 0, size = 0, head = 0;
            if (!d || !ctl) {
                const u64 *w = (const u64 *)data;  // (what the game gave in place of the stage: asked of a game, 2026-11-26)
                SAY(6, "[nvn]   shader %d of %d of program %u has no data or no control section (%p, %p); the eight words given: %x %x %x %x %x %x %x %x\n", (s64)k, (s64)count, (u64)p->id,
                    (u64)d, (u64)ctl, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
                continue;
            }
            memcpy(&magic, d, 4), memcpy(&ctl_magic, ctl, 4);
            if (magic != 0x12345678 && ctl_magic == 0x98761234 && pool_holding((u64)d - 0x80)) {
                // (the address may be that of the code itself, 0x80 bytes into the data: a game's programs made of
                // the archives in its own code are given so; a Switch 2, 2026-11-23)
                u32 before = 0;
                memcpy(&before, d - 0x80, 4);
                if (before == 0x12345678) d -= 0x80, magic = before;
            }
            if (magic != 0x12345678 && magic != 0x12345679 && ctl_magic == 0x98761234 && pool_holding((u64)d - 0x100)) {
                // (the same of a compute shader: its code is 0x100 bytes into its data. Silksong's are given so, 2026-11-29)
                u32 before = 0;
                memcpy(&before, d - 0x100, 4);
                if (before == 0x12345679) d -= 0x100, magic = before;
            }
            if (magic == 0x12345679 && ctl_magic == 0x98761234) {
                u32 lone = 0;
                memcpy(&lone, ctl + 0x704, 4);
                if (lone >= 0x40 && lone <= (4u << 20) && pool_holds(d, lone))  // (its control section is the game's own memory, in no pool)
                    g->lone_key = shader_key(d, lone), g->lone_raw = d, g->lone_control = ctl, g->lone_size = lone, memcpy(&g->lone_constants, ctl + 0x700, 4), g->cstate = 0;
            }
            if (ctl_magic == 0x98761234 && magic != 0x12345678 && magic != 0x12345679) {
                // (code with no header before it, as Luigi's Mansion 3 gives its compute shaders: kept for a PC to look at, not run yet)
                u32 bare = 0;
                memcpy(&bare, ctl + 0x704, 4);
                if (bare >= 0x40 && bare <= (1u << 20) && pool_holds(d, bare))
                    g->lone_key = shader_key(d, bare), g->lone_raw = d, g->lone_control = ctl, g->lone_size = bare, g->lone_bare = 1, g->cstate = 0, memcpy(&g->lone_constants, ctl + 0x700, 4);
            }
            if (magic != 0x12345678 || ctl_magic != 0x98761234) {
                SAY(4, "[nvn] a program's shader isn't laid out as this port knows compiled ones (%x, %x)\n", (u64)magic, (u64)ctl_magic);
                for (u32 back = 0x10; ctl_magic == 0x98761234 && back <= 0x1000 && pool_holding((u64)d - back); back += 0x10) {
                    u32 w = 0;
                    memcpy(&w, d - back, 4);
                    if (w == 0x12345678 || w == 0x12345679) {
                        SAY(6, "[nvn]   the nearest header before it: %x, %x bytes back\n", (u64)w, (u64)back);
                        break;
                    }
                }
                static u32 shown;
                if (shown++ < 6 && ctl_magic == 0x98761234) {  // (what lies around it: asked of a game, 2026-11-23)
                    u32 w[12] = {0}, cs[2] = {0};
                    const int before = pool_holding((u64)d - 0x80);
                    if (before) memcpy(w, d - 0x80, 16), memcpy(w + 4, d - 0x50, 16);
                    memcpy(w + 8, d, 16), memcpy(cs, ctl + 0x700, 8);
                    nx2_log("[nvn]   shader %d of %d at %p (%s; 0x80 before it %s): there %x %x %x %x; 0x80 before %x %x %x %x; 0x50 before %x %x %x %x; its code ends at %x of %x\n",
                            (s64)k, (s64)count, (u64)d, pool_holding((u64)d) ? "in a pool" : "in NO pool known", before ? "too" : "isn't", (u64)w[8], (u64)w[9],
                            (u64)w[10], (u64)w[11], (u64)w[0], (u64)w[1], (u64)w[2], (u64)w[3], (u64)w[4], (u64)w[5], (u64)w[6], (u64)w[7], (u64)cs[0], (u64)cs[1]);
                }
                continue;
            }
            memcpy(&size, ctl + 0x704, 4), memcpy(&head, d + 0x30, 4);
            const u32 stage = head >> 10 & 15;
            if (size < 0x80 || size > (4u << 20) || (stage != 1 && stage != 5)) {
                SAY(8, "[nvn]   shader %d of %d of program %u is passed over: stage %u, %x bytes (its header's first word %x)\n", (s64)k, (s64)count, (u64)p->id, (u64)stage, (u64)size, (u64)head);
                continue;
            }
            if (g->key[stage == 5]) SAY(8, "[nvn]   shader %d of %d of program %u is a second one of stage %u: it takes the first's place\n", (s64)k, (s64)count, (u64)p->id, (u64)stage);
            g->key[stage == 5] = shader_key(d, size);
            g->raw[stage == 5] = d, g->raw_size[stage == 5] = size;
            u32 constants = 0;
            memcpy(&constants, ctl + 0x700, sizeof constants);
            if (constants >= 0x80 && constants < size) g->constant_offset[stage == 5] = constants;
        }
        if (!nx2_vulkan && host_unknown && (g->key[0] || g->key[1] || g->lone_key)) host_unknown(g);
        SAY(6, "[nvn] program %u is given its shaders (%d stages): %s (%x, %x)\n", (u64)p->id, (s64)count,
            pending[0] && pending[1] ? "GLSL seen at its compile, kept" : g->key[0] && g->key[1] ? "compiled ones, known by number" : "NOT known",
            g->key[0], g->key[1]);
    }
    pending[0] = pending[1] = NULL;
    CRUMB("load: shaders set\n");
    static u32 last_pair;
    if (p->magic == NVN_MAGIC && p->id < PROGRAMS && 0 && nx2_log_waits() && nx2_built_config.title_id == 0x010015100b514000ull && programs[p->id].key[0] == 0x8d3dc19843072947ull && programs[p->id].key[1] == 0xc1105ee2f16c92f6ull &&
        __atomic_add_fetch(&last_pair, 1, __ATOMIC_SEQ_CST) == 18) {
        // (Super Mario Bros. Wonder ends with a fault just after its program 7218, in every run: from here this thread goes on for some
        // microseconds at a time, and where it is, is on the card before each)
        extern volatile int nx2_slices;
        extern volatile u64 nx2_slice_thread;
        extern volatile int nx2_slices_begun;
        u64 id = 0;
        svcGetThreadId(&id, CUR_THREAD_HANDLE);
        if (!nx2_slices) {
            nx2_log("[at] from here this thread (%x) a little at a time\n", id);
            nx2_slice_thread = id, nx2_slices = 1;
            for (int k = 0; k < 2000 && !nx2_slices_begun; k++) svcSleepThread(1000000);
        }
    }
    return 1;
}

// The game's compile of a pair of shaders (glslcCompile, in one of its modules): the text is copied on its way in. Where the text is
// in the compile's record is this SDK's layout, read from the game's own code: the sources' array at 168, their stages' at 176, the
// count at 184.
static u8 (*real_compile)(u8 *);
static u8 compile_watched(u8 *object) {
    const char *const *sources = *(const char *const **)(object + 168);
    const u32 *stages = *(const u32 **)(object + 176);
    const u32 count = object[184];
    pending[0] = pending[1] = NULL;
    for (u32 k = 0; sources && stages && k < count && k < 6; k++) {
        const char *s = sources[k];
        if (!s || stages[k] > 1) continue;
        const u32 len = (u32)strlen(s);
        if (text_at + len + 1 > sizeof text) {
            SAY(1, "[nvn] no room left to keep the shaders' text\n");
            break;
        }
        memcpy(text + text_at, s, len + 1);
        pending[stages[k]] = text + text_at;
        text_at += len + 1;
    }
    SAY(4, "[nvn] the game compiles %u shaders: vertex text %s, fragment text %s\n", (u64)count, pending[0] ? "kept" : "none", pending[1] ? "kept" : "none");
    return real_compile ? real_compile(object) : 1;
}

static void window_builder_defaults(WindowBuilder *b) { memset(b, 0, sizeof *b); }
static void window_builder_textures(WindowBuilder *b, u32 count, Named *const *t) {
    b->count = count < 4 ? count : 4;
    for (u32 k = 0; k < b->count; k++) b->tex[k] = t[k];
}
static u64 window_initialize(Window *w, const WindowBuilder *b) {
    w->magic = NVN_MAGIC, w->count = b->count, w->current = 0;
    int pw = 1280, ph = 720;
    for (u32 k = 0; k < b->count; k++) {
        const u32 i = texture_index(b->tex[k]);
        w->tex[k] = i;
        if (i) textures[i - 1].window = 1, pw = textures[i - 1].w, ph = textures[i - 1].h;
    }
    nx2_log("[nvn] the window: %u textures of %dx%d\n", (u64)b->count, (s64)pw, (s64)ph);
    host_start(pw, ph);
    return 1;
}
static u32 queue_acquire(void *queue, Window *w, int *index) {
    (void)queue;
    if (w->count) w->current = (w->current + 1) % w->count;
    *index = (int)w->current;
    return 0;
}
// Where a picture's time goes, said every so often: the time from one picture to the next, and of that, the time the commands took
// to run and the time showing the picture took (which includes waiting for the screen). A game that is steady at 60 pictures a
// second has 16.7 ms between them.
static struct {
    u64 last, run, show, between, worst;
    u32 frames;
    u32 steady, slow, slower;  // how many of them came within 18 ms of the one before, within 34, and later still
} pace;
// (the picture is shown on a stack of the port's too: the same thread's 16 KB, and the game ended at its first picture shown, once
// out of two; a Switch 2, 2026-11-23. 1 MB, apart from the lists' so that neither waits for the other.)
void nx2_on_stack(const u64 *c, u32 count, void (*fn)(const u64 *, u32), void *top);
static void present_here(const u64 *c, u32 count) {
    (void)c, (void)count;
    nx2_present(display, surface);
}
static void present_roomy(void) {
    if (nx2_vulkan) return;  // (shown already, as the list's last step was run: glvk_show)
    enum { ROOM = 1 << 20 };
    static u8 stack[ROOM] __attribute__((aligned(16)));  // (not asked of the host's heap: this runs as the game)
    static int inside;
    if (__atomic_exchange_n(&inside, 1, __ATOMIC_ACQUIRE)) {
        nx2_present(display, surface);
        return;
    }
    nx2_on_stack(NULL, 0, present_here, stack + ROOM - 64);
    __atomic_store_n(&inside, 0, __ATOMIC_RELEASE);
}
static void queue_run(void);
static void gl_take(void);
static void gl_give(void);
static void gpu_time_picture(void);
static u32 shown_at[2];
static volatile int window_interval = 1;
static int interval_said;
// --- pace begin
// The present interval: a picture stays on the screen for so many sixtieths of a second. A game of thirty pictures a second that takes
// one step a picture ran at twice its speed wherever sixty could be drawn. `due` is when the next picture may be shown; given are the
// time now, and how long this picture is to stay, and returned is how long to wait first. A picture a little late leaves the next
// one's time as it was, a later one begins anew. (An interval of 0 or 1: nothing to wait for beyond the screen itself.)
static u64 pace_wait(u64 *due, u64 now, int interval) {
    const u64 sixtieth = 16666667;
    u64 wait = 0;
    if (interval > 4) interval = 4;
    if (interval < 2) {
        // (the picture before this one may have asked to stay longer)
        if (*due > now) wait = *due - now;
        *due = 0;
    } else {
        if (*due > now) wait = *due - now;
        const u64 at = now + wait, from = *due && at - *due < sixtieth / 2 ? *due : at;
        *due = from + (u64)interval * sixtieth;
    }
    return wait;
}
// --- pace end
#ifdef NX2_BUILT_NUP
#define OWN_PACES (nx2_built_config.title_id == 0x0100f2c0115b6000ull)  // (its speed goes by what it says here: whole.c, zelda_frame)
#else
#define OWN_PACES 0
#endif
static u64 game_fence[4], game_present, game_paced;
static u32 game_fences[4];
static void queue_present(void *queue, Window *w, int index) {
    (void)queue, (void)w, (void)index;
    if (NX2_SWITCH1_CODE) {
        static u64 due;
        const u64 wait = pace_wait(&due, armTicksToNs(armGetSystemTick()), fps_60 && !OWN_PACES && window_interval > 1 ? 1 : window_interval);
        game_paced += wait;
        if (wait) svcSleepThread((s64)wait);
    }
    gpu_time_picture();
    const u64 t0 = armGetSystemTick();
    if (async_on) {
        // (one picture at most is on its way: the last one's drawing is waited for, then this one's is handed over)
        const u64 shown_ = armGetSystemTick();
        while (shows_pushed != shows_done) svcSleepThread(50000);
        game_present += armGetSystemTick() - shown_;
        if (async_gl) {
            extern void nx2_vsync_now(void);
            nx2_vsync_now();  // (the picture before this one is on the screen)
        }
        queue_run();
        job_push(JOB_SHOW, 0, 0);
        shown_at[1] = shown_at[0], shown_at[0] = jobs_pushed;
        __atomic_store_n(&shows_pushed, shows_pushed + 1, __ATOMIC_RELEASE);
    } else {
        queue_run();
        gl_take();
        {
            static const u64 show[1] = {OP_SHOW};
            host_run(show, 1);
        }
        present_roomy();
        gl_give();
    }
    const u64 t1 = armGetSystemTick();
    pace.show += t1 - t0;
    if (pace.last) {
        const u64 d = t1 - pace.last;
        pace.between += d;
        if (d > pace.worst) pace.worst = d;
        const u64 us = armTicksToNs(d) / 1000;
        if (us <= 18000) pace.steady++;
        else if (us <= 34000) pace.slow++;
        else pace.slower++;
    }
    pace.last = t1;
    static u32 total;
    total++;
    static u64 pace_said;
    if (!pace_said) pace_said = t1;
    if (++pace.frames >= (total <= 600 ? 5u : 600u) || armTicksToNs(t1 - pace_said) > 5000000000ull) {
        pace_said = t1;
        const u64 n = pace.frames;
        nx2_log("[nvn] pictures %u to %u: %u us apart on average (the worst %u), %u us running their commands, %u us showing them\n", (u64)(total - pace.frames),
                (u64)total, armTicksToNs(pace.between / n) / 1000, armTicksToNs(pace.worst) / 1000, armTicksToNs(pace.run / n) / 1000,
                armTicksToNs(pace.show / n) / 1000);
        nx2_log("[nvn]   of those pictures, %u came within 18 ms of the one before (sixty a second), %u within 34 ms, %u later\n", (u64)pace.steady, (u64)pace.slow, (u64)pace.slower);
        if (nx2_vulkan)
            nx2_log("[wait] a picture, in us: the game's present waits %u for the picture before to be recorded, %u for its pace; its fences %u (%u times), %u (%u), %u (%u), others %u (%u)\n", armTicksToNs(game_present / n) / 1000, game_paced / n / 1000,
                    armTicksToNs(game_fence[0] / n) / 1000, (u64)game_fences[0], armTicksToNs(game_fence[1] / n) / 1000, (u64)game_fences[1], armTicksToNs(game_fence[2] / n) / 1000, (u64)game_fences[2], armTicksToNs(game_fence[3] / n) / 1000, (u64)game_fences[3]);
        game_present = game_paced = 0, memset(game_fence, 0, sizeof game_fence), memset(game_fences, 0, sizeof game_fences);
        pace.steady = pace.slow = pace.slower = 0;
        nx2_log("[nvn]   made so far: %u textures (%u let go), %u framebuffers, %u programs; %u levels of texels given (%u KB); %u draws of %u asked for\n",
                (u64)n_textures, (u64)n_textures_gone, (u64)n_framebuffers, (u64)n_programs, (u64)n_uploads, n_upload_bytes >> 10, (u64)n_draws, (u64)n_asked);
        {
            extern u32 nx2_host_waits(void);
            nx2_log("[nvn]   a thread of the game's waited for another to be done being the host: %u times so far\n", (u64)nx2_host_waits());
        }
        nx2_log("[nvn]   by way of the ring so far: %u pieces, %u KB; %u buffers made for places that stay as they are\n", (u64)n_ring_given, n_ring_bytes >> 10, (u64)n_kept_made);
        nx2_log("[nvn]   vertices and indices given so far: %u KB; draws that lacked a uniform buffer they needed: %u\n", n_given_bytes >> 10, (u64)n_uniform_misses);
        if (try_bones) nx2_log("[bones] draws with bones so far: %u; with no block of bones %u, with one all zero %u, with zero or wild bones in it %u\n", (u64)bones_draws, (u64)bones_none, (u64)bones_zero, (u64)bones_odd);
        pace.frames = 0, pace.run = pace.show = pace.between = pace.worst = 0;
    }
}
// Lists submitted are kept, and run when the queue is flushed or finished, or a picture is shown or asked for: not at once. NVN
// only queues at a submit, and a game may still write what its commands read before it flushes: a game's first
// pictures were drawn with a uniform buffer all zero (64 KB of them) at the submit (a Switch 2, 2026-11-23; whether it is filled
// later is what this is to show).
static u64 waiting[256];
static u32 waiting_count;
// (One thread at a time: the lists are run with the host's OpenGL, which is one context, and by whichever thread flushes, shows a
// picture or submits. Two ran the same list at once: a game, 2026-11-23.)
static int gl_busy;
static void gl_take(void) {
    while (__atomic_exchange_n(&gl_busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(50000);
}
static void gl_give(void) { __atomic_store_n(&gl_busy, 0, __ATOMIC_RELEASE); }
static void h_run(const u64 *c, u32 count);
// the port's own thread: each job in its turn
void nx2_jobs_run(void *unused) {
    (void)unused;
        if (nx2_vulkan) {
            extern volatile u32 nx2_profile_handle;
            nx2_profile_handle = threadGetCurHandle();
        }
    if (async_gl) {
        const EGLBoolean ok = eglMakeCurrent(display, surface, surface, gl_context);
        if (try_profile) {
            extern volatile u32 nx2_profile_handle;
            extern void nx2_profile_start(void);
            nx2_profile_handle = threadGetCurHandle();
            nx2_profile_start();
        }
        nx2_log("[nvn] the drawing thread takes the OpenGL context: %u (error %x)\n", (u64)ok, (u64)eglGetError());
    }
    for (;;) {
        static u64 began_;
        if (!began_) began_ = armGetSystemTick();
        if (nx2_vulkan) {
            static u64 looked_;
            const u64 now_ = armGetSystemTick();
            if (jobs_done != jobs_pushed || now_ - looked_ > armNsToTicks(200000)) looked_ = now_, jobs_look();
        }
        if (jobs_done == jobs_pushed) {
#if defined(NX2_TRANSLATOR) && defined(NX2_BUILT_NUP)
            if (async_gl && loading_due()) {
                gl_take();
                loading_here(NULL, 0);
                gl_give();
            }
#endif
            svcSleepThread(30000);
            continue;
        }
        const u64 taken_ = armGetSystemTick();
        job_idle += taken_ - began_;
        const u64 kind = jobs[jobs_done % JOBS].kind, a = jobs[jobs_done % JOBS].a, b = jobs[jobs_done % JOBS].b;
        gl_take();
        const u64 run_ = armGetSystemTick();
        job_lock += run_ - taken_;
        if (kind == JOB_RUN) {
            u32 n = 0;
            const u64 *words = list_of(a, &n);
            CRUMB("a list of %u words is run\n", (u64)n);
            flow_list++;
            if (nx2_vulkan) glvk_list();
            if (words) h_run(words, n);
            CRUMB("it was\n");
        } else if (kind == JOB_SHOW) {
            static const u64 show[1] = {OP_SHOW};
            h_run(show, 1);
            if (async_gl) {
                extern u32 nx2_present_direct(void *d, void *s);
                const u64 show_ = armGetSystemTick();
                nx2_present_direct(display, surface);
                job_show += armGetSystemTick() - show_;
            }
        } else if (kind == JOB_FENCE) {
            glvk_give();
        } else if (kind == JOB_GONE) {
            glvk_direct_gone(a, b);
        } else if (kind == JOB_TEXTURE_END) {
            texture_ended((u32)a);
        } else if (kind == JOB_TEXTURE_AT) {
            texture_of[a & 32767] = (u16)b;
            view_at[a & 32767] = (ViewAt){(u8)(b >> 16), (u8)(b >> 24), (u8)(b >> 32), (u8)(b >> 40), (u16)(a >> 16), (u16)(a >> 32), (u16)(a >> 48), (u16)(b >> 48)};
        } else if (kind == JOB_SAMPLER_AT) {
            sampler_of[a] = (u16)b;
        }
        gl_give();
        began_ = armGetSystemTick();
        job_run += began_ - run_;
        if (nx2_vulkan) {
            job_given[jobs_done % JOBS] = glvk_given();
            if (jobs_done - jobs_gpu >= JOBS / 2) glvk_wait(job_given[jobs_gpu % JOBS], 1000000000ull), jobs_look();
        }
        if (kind == JOB_SHOW) __atomic_store_n(&shows_done, shows_done + 1, __ATOMIC_RELEASE);
        __atomic_store_n(&jobs_done, jobs_done + 1, __ATOMIC_RELEASE);
    }
}
// (those waiting to be handed over: with the port's thread, a lock of their own; the one the lists are run under is the thread's
// for as long as a list takes, and the game waited for it at every list it submitted)
static volatile int wq_busy;
static void wq_take(void) {
    if (!async_on) {
        gl_take();
        return;
    }
    while (__atomic_exchange_n(&wq_busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(5000);
}
static void wq_give(void) {
    if (!async_on) gl_give();
    else __atomic_store_n(&wq_busy, 0, __ATOMIC_RELEASE);
}
// a list's reports and conditions, as it is handed to the port's thread (mark_put has the story)
static void marks_resolve(u64 handle) {
    const u32 row = (u32)handle & (LISTS - 1);
    while (__atomic_exchange_n(&kept_busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(10000);
    if ((handle >> 62 & 1) && !(handle >> 48 & 0x3FFF) && lists[row].n && (lists[row].turn & 0xFFFFFFFu) == (u32)(handle >> 20 & 0xFFFFFFFu)) {
        u64 *words = store + lists[row].at;
        const u32 n = lists[row].n;
        for (u32 at = lists[row].mark_first, steps = 0; at && at + 4 <= n && steps < 200000; steps++) {
            u64 *m = words + at - 1;
            if (m[0] == OP_REPORT) report_run(m[2], m[3], m[4]);
            else if (m[0] == OP_CONDITION) m[4] = (u64)condition_holds((u32)m[2], m[3]);
            else break;
            const u32 further = (u32)m[1];
            at = further ? at + further : 0;
        }
        lists[row].used = picture;  // (it waits to be run: not let go meanwhile)
    }
    __atomic_store_n(&kept_busy, 0, __ATOMIC_RELEASE);
}
static void queue_run(void) {
    if (async_on) {  // (handed to the port's thread, in the order they were submitted)
        u64 mine[256];
        wq_take();
        const u32 count = waiting_count;
        memcpy(mine, waiting, count * sizeof *mine);
        waiting_count = 0;
        // (with the lock held until all are handed over: two threads of the game's here at once handed theirs over in either order, and
        // a picture's commands were run before those they go on from; Animal Crossing with the drawing thread, 2026-11-30)
        for (u32 k = 0; k < count; k++) {
            marks_resolve(mine[k]);
            job_push(JOB_RUN, mine[k], 0);
        }
        wq_give();
        return;
    }
    gl_take();
    const u64 t0 = armGetSystemTick();
    const u32 count = waiting_count;
    for (u32 k = 0; k < count; k++) {
        u32 n = 0;
        const u64 *words = list_of(waiting[k], &n);
        CRUMB("list %u of %u, %u words, is run\n", (u64)k, (u64)count, (u64)n);
        flow_list++;
        if (words) host_run(words, n);
        CRUMB("it was\n");
    }
    waiting_count = 0;
    pace.run += armGetSystemTick() - t0;
    gl_give();
}
static void queue_run_now(void) {
    if (waiting_count) queue_run();
    jobs_wait();
}
static void queue_submit(void *queue, int count, const u64 *handles) {
    (void)queue;
    for (int k = 0; k < count; k++) {
        if (waiting_count == sizeof waiting / sizeof *waiting) queue_run();
        wq_take();
        waiting[waiting_count++] = handles[k];
        wq_give();
        static u32 said;
        if (nx2_debug && said++ < 40) {
            u32 n = 0;
            const u64 *words = list_of(handles[k], &n);
            nx2_log("[nvn] a list submitted: row %u, %u words%s\n", handles[k] & (LISTS - 1), (u64)n, words ? "" : " (NOT a list this port can find)");
        }
    }
}
static void queue_flush(void *queue) {
    (void)queue;
    queue_run();
    if (vk_later()) job_push(JOB_FENCE, 0, 0);
}
static void queue_finish(void *queue) {  // (nvnQueueFinish: until all that was handed over has been drawn)
    (void)queue;
    queue_run();
    if (vk_later()) {
        job_push(JOB_FENCE, 0, 0);
        const u32 upto = jobs_pushed;
        while ((s32)(jobs_gpu - upto) < 0) svcSleepThread(50000);
        return;
    }
    jobs_wait();
}

static u64 command_initialize(Named *c, void *device) {
    (void)device;
    // (one that a command buffer since ended had is taken first: a game may make and end them all the time)
    const u32 made = __atomic_fetch_add(&recorders_made, 1, __ATOMIC_RELAXED);
    u32 n = RECORDERS;
    // (A command buffer made anew where one already is, with no word that the old one ended: it keeps the old one's place. A
    // game in its world made them so without end, each took a new place, all 4096 were gone and the rest shared one: their
    // commands ran into one another, lists held commands of no known kind, and the picture all but stopped; log, 2026-11-27.)
    if (c->magic == NVN_MAGIC && c->id < RECORDERS && recorders[c->id].used && recorders[c->id].owner == c) n = c->id;
    static u32 next;
    for (u32 k = 0; n == RECORDERS && k < RECORDERS; k++) {
        const u32 at = (next + k) % RECORDERS;
        if (!__atomic_exchange_n(&recorders[at].used, 1, __ATOMIC_ACQ_REL)) {
            n = at, next = at + 1;
            break;
        }
    }
    if (n < RECORDERS) recorders[n].owner = c;
    if (n < RECORDERS) recorders[n].control = 0, recorders[n].more = NULL, recorders[n].more_data = NULL, recorders[n].more_off = recorders[n].asking = recorders[n].declined = 0;
    c->magic = NVN_MAGIC, c->id = n < RECORDERS ? n : RECORDERS - 1;
    if (n < RECORDERS) recorders[n].at = recorders[n].start = 0, recorders[n].full = 0, recorders[n].total = recorders[n].memory_from = recorders[n].control_from = 0, recorders[n].memory_size = recorders[n].control_size = 0;
    else SAY(2, "[nvn] the game has %u command buffers at once: more than are kept apart here, the rest share one\n", (u64)RECORDERS);
    if (nx2_debug && (made == 63 || made == 255 || made == 1023 || made == 4095)) nx2_log("[nvn] %u command buffers made so far\n", (u64)made + 1);
    return 1;
}
static Recorder *recorder_of(const Named *c) { return &recorders[c->id < RECORDERS ? c->id : 0]; }
static void command_finalize(Named *c) {
    if (c->magic != NVN_MAGIC || c->id >= RECORDERS) return;
    c->magic = 0;
    recorder_let_go(&recorders[c->id]);
    __atomic_store_n(&recorders[c->id].used, 0, __ATOMIC_RELEASE);
}
static void command_begin(Named *c) {
    Recorder *r = recorder_of(c);
    r->at = r->start = 0, r->full = 0;
    r->mark_first = r->mark_last = 0;
    r->list_from = r->total;
}
static u64 command_end(Named *c) {
    Recorder *r = recorder_of(c);
    // (where the list lies in the game's memory, by the count the game is told its commands take: see command_memory_used)
    u64 from = 0, to = 0;
    if (r->memory_at && r->memory_size) {
        from = (s32)(r->list_from - r->memory_from) < 0 ? 0 : command_bytes(r->list_from - r->memory_from), to = command_bytes(r->total - r->memory_from);
        if (from > r->memory_size) from = r->memory_size;
        if (to > r->memory_size) to = r->memory_size;
        from += r->memory_at, to += r->memory_at;
    }
    if (sizes_exact() && to > from) given_note(from, to - from);
    const u64 handle = r->full ? 0 : list_keep(r->words, r->at, from, (u32)(to - from));
    if (handle) lists[(u32)handle & (LISTS - 1)].mark_first = r->mark_first, lists[(u32)handle & (LISTS - 1)].mark_last = r->mark_last;
    r->at = 0, r->mark_first = r->mark_last = 0;
    r->control += 8;
    recorder_let_go(r);
    return handle;
}
// nvnCommandBufferAddCommandMemory: the lists made so far are done with (those still waiting are run first), and its words begin again
static void queue_run_now(void);
static void command_memory(Named *c, void *pool, s64 offset, u64 size) {
    Recorder *r = recorder_of(c);
    r->memory_from = r->total, r->memory_size = size, r->declined = 0;
    // (the lists recorded in this memory before are done with from here on: those handed over and not yet run are run first)
    const Pool *p = pool;
    if (!try_oldlists && p && p->magic == NVN_MAGIC && p->mem && offset >= 0) {
        // (the lists are copies of the port's own once ended: with a thread of the port's running them, nothing is waited for here)
        if (!async_on) queue_run_now();
        else queue_run();  // (handed over at the moments they were run at: what their conditions find is the same)
        r->memory_at = (u64)p->mem + (u64)offset;
        // (A game may give each of its lists a place just as long as it is and say it is 512 bytes, as Tears of the Kingdom does: what was
        // said reached over the lists after it, they were taken for recorded over, let go, and what they draw was missing. What a list
        // was recorded over is what was recorded: noted as it ends, where what is told of sizes is the console's own.)
        if (!sizes_exact()) given_note(r->memory_at, size);
    }
}
static void command_control_memory(Named *c, void *memory, u64 size) {
    (void)memory;
    Recorder *r = recorder_of(c);
    r->control_from = r->total, r->control_size = size, r->control = 0;
}
// How much of the memory it was given a command buffer has used. A game asks to know whether anything was recorded and how much
// room is left: answered 0, as this did, a game took every one of its lists for empty and joined none to the list it
// submits, which then held the last step alone (a Switch 2, 2026-11-23). The count is of this port's words, 4 bytes for each:
// near what NVN's own commands take, and never more than was given.
static void command_more(Named *c, void (*more)(void *, u32, u64, void *)) {
    static int off = -1;
    if (off < 0) off = !NX2_SWITCH1_CODE || try_nomore;
    if (!off) recorder_of(c)->more = more, recorder_of(c)->declined = 0;
}
static void command_more_data(Named *c, void *data) { recorder_of(c)->more_data = data; }
static void command_more_on(Named *c, u32 on) { recorder_of(c)->more_off = !(on & 1); }
static u64 command_memory_used(const Named *c) {
    const Recorder *r = recorder_of(c);
    const u64 used = command_bytes(r->total - r->memory_from);
    CRUMB("used: %u bytes of %u asked by %x\n", used, (u64)r->memory_size, (u64)__builtin_return_address(0));
    return r->memory_size && used > r->memory_size ? r->memory_size : used;
}
static u64 command_control_used(const Named *c) {
    const Recorder *r = recorder_of(c);
    const u64 used = NX2_SWITCH1_CODE ? r->control : (u64)(u32)(r->total - r->control_from);
    return r->control_size && used > r->control_size ? r->control_size : used;
}
static u64 command_memory_size(const Named *c) { return recorder_of(c)->memory_size; }
static u64 command_memory_free(const Named *c) { return recorder_of(c)->memory_size - command_memory_used(c); }
static u64 command_control_free(const Named *c) { return recorder_of(c)->control_size - command_control_used(c); }
static void command_blend(Named *c, const u64 *state) { (void)c, put(OP_BLEND), put(*state); }
static void command_color(Named *c, const u32 *state) { (void)c, put(OP_COLOR), put(*state); }
static void command_depth_stencil(Named *c, const u64 *state) { (void)c, put(OP_DEPTH_STENCIL), put(*state); }
static void command_polygon(Named *c, const u32 *state) { (void)c, put(OP_POLYGON), put(*state); }
static void command_program(Named *c, const Named *p, int stages) {
    (void)c;
    if (p && p->magic == NVN_MAGIC && p->id < PROGRAMS && programs[p->id].lone_key)
        SAY(24, "[nvn] a program of a shader given alone is bound: program %u (%x), stages %x\n", (u64)p->id, programs[p->id].lone_key, (u64)(u32)stages);
    if (!p || p->magic != NVN_MAGIC) {
        static u32 said;
        if (nx2_debug && said++ < 8)
            nx2_log("[nvn] a program bound that isn't one made here: %p%s, stages %x; it begins %x %x\n", (u64)p, p ? "" : " (none)", (u64)(u32)stages,
                    p ? *(const u64 *)p : 0, p ? ((const u64 *)p)[1] : 0);
    }
    const u32 id = p && p->magic == NVN_MAGIC ? p->id : ~0u;
    put(OP_PROGRAM), put((u64)(u32)stages << 32 | id);
}
static void command_uniforms(Named *c, u32 stage, u32 index, u64 address, u64 size) {
    (void)c;
    if (stage == 5 && index < 16) {  // (a compute shader's)
        put(OP_C_UNIFORMS), put(index), put(address), put(size);
        return;
    }
    if (stage > 1 || index > 15) {
        SAY(4, "[nvn] a uniform buffer for stage %u, number %u: beyond what is kept here\n", (u64)stage, (u64)index);
        return;
    }
    static u32 said;
    static u32 said_big;
    if (nx2_debug && (said++ < 24 || (size >= 0x10000 && said_big++ < 12))) {  // (what is bound, and what lies there as the command is recorded: asked of a game, 2026-11-23)
        const u64 *w = (const u64 *)address;
        const int in_pool = pool_holding(address);
        nx2_log("[nvn] uniform buffer bound: stage %u, number %u, at %p (%s), %u bytes; there now: %x %x %x %x %x %x\n", (u64)stage, (u64)index, address,
                in_pool ? "in a pool" : "in NO pool known", size, in_pool ? w[0] : 0, in_pool ? w[1] : 0, in_pool ? w[2] : 0, in_pool ? w[3] : 0,
                in_pool ? w[4] : 0, in_pool ? w[5] : 0);
    }
    put(OP_UNIFORMS), put(stage * 16 + index), put(address), put(size);
}
// nvnCommandBufferUpdateUniformBuffer: a part of a uniform buffer written from the commands themselves, in their order (so one
// buffer serves many draws, each with its own numbers). A game's engine hands every loose uniform over so: without
// this its shaders read a buffer that is all zero, and its first pictures were drawn to nothing (a Switch 2, 2026-11-23). The
// bytes are copied into the list, and written to the buffer when the list is run.
static void command_update_uniforms(Named *c, u64 buffer, u64 buffer_size, s64 offset, u64 size, const void *data) {
    (void)c;
    static u32 said;
    if (nx2_debug && said++ < 6) {
        const u32 *w = data;
        nx2_log("[nvn] a uniform buffer written from the commands: %u bytes at %d of the %u at %p: %x %x %x %x\n", size, offset, buffer_size, buffer,
                size >= 4 ? (u64)w[0] : 0, size >= 8 ? (u64)w[1] : 0, size >= 12 ? (u64)w[2] : 0, size >= 16 ? (u64)w[3] : 0);
    }
    Recorder *r = recorder_of(c);
    if (!data || !size || size > 0x10000 || offset < 0 || (u64)offset + size > buffer_size || !recorder_room(r, 3 + (u32)((size + 7) / 8))) return;
    put(OP_UPDATE), put(buffer + (u64)offset), put(size);
    r->words[r->at + (size + 7) / 8 - 1] = 0;
    memcpy(r->words + r->at, data, size);
    r->at += (u32)((size + 7) / 8), r->total += (u32)((size + 7) / 8);
}
// a texture bound by number (what a compiled shader's samplers read): stage 0 is the vertex shader's, 1 the fragment's
static void command_texture(Named *c, u32 stage, u32 index, u64 handle) {
    (void)c;
    if (stage < 2 && index < 64) put(OP_TEXTURE), put((u64)stage << 32 | index), put(handle);
    else if (stage == 5 && index < 32) put(OP_C_TEXTURE), put(index), put(handle);
}
// Textures bound by number whose handles are read when the commands are run, from where the game says: it records the commands once and
// writes the handles there afterwards. (nvnCommandBufferBindTexturesDeferred; what it does as nxnative has it, MIT. Without it the places
// kept what they had, and the shade, the shadows and the mirroring of Super Mario Bros. Wonder's people and trees were its black texture's.)
static void command_textures_later(Named *c, u32 stage, u32 first, s32 count, const u64 *handles) {
    (void)c;
    if ((stage < 2 || stage == 5) && first < 64 && count > 0 && count <= 64 && handles) put(OP_TEXTURES_LATER), put((u64)stage << 32 | (u64)(u32)count << 16 | first), put((u64)handles);
    SAY(12, "[nvn] %d textures bound to be looked up when they are drawn with: stage %u, from number %u, handles at %p\n", (s64)count, (u64)stage, (u64)first, (u64)handles);
}
// (is all of a place the game names to be read? asked of the system once for each stretch)
static int place_reads(u64 at, u64 size) {
    static u64 from_, to_;
    if (at >= from_ && at + size <= to_) return 1;
    MemoryInfo mi;
    u32 page = 0;
    if (at < 0x10000 || R_FAILED(svcQueryMemory(&mi, &page, at)) || !(mi.perm & Perm_R) || at + size > mi.addr + mi.size) return 0;
    from_ = mi.addr, to_ = mi.addr + mi.size;
    return 1;
}
// A texture, or a sampler, bound by itself: a shader that has them apart puts the two handles together. Unity's are all so since
// its SDK 20; told that a shader may have none of them (nvnDeviceGetInteger, 94), it found no shader of the game's fit to use
// and drew everything with its own pink one; Silksong, 2026-11-29.
static void command_separate(Named *c, u32 stage, u32 index, u64 handle, int sampler) {
    (void)c;
    const u32 at = stage < 2 ? stage : stage == 5 ? 2 : 3;
    if (at > 2 || index >= SEPARATES) {
        SAY(4, "[nvn] a texture or a sampler bound by itself for stage %u, number %u: beyond what is kept here\n", (u64)stage, (u64)index);
        return;
    }
    put(OP_SEPARATE), put((u64)sampler << 40 | (u64)at << 32 | index), put(handle);
}
static void command_separate_texture(Named *c, u32 stage, u32 index, u64 h) { command_separate(c, stage, index, h, 0); }
static void command_separate_sampler(Named *c, u32 stage, u32 index, u64 h) { command_separate(c, stage, index, h, 1); }
static void command_separate_textures(Named *c, u32 stage, u32 first, u32 count, const u64 *h) {
    for (u32 k = 0; h && k < count; k++) command_separate(c, stage, first + k, h[k], 0);
}
static void command_separate_samplers(Named *c, u32 stage, u32 first, u32 count, const u64 *h) {
    for (u32 k = 0; h && k < count; k++) command_separate(c, stage, first + k, h[k], 1);
}
// nvnCommandBufferBindImage: a texture a shader stores into (and reads) by place, not through a sampler
static void command_image(Named *c, u32 stage, u32 index, u64 handle) {
    (void)c, (void)stage;
    if (index < 8) put(OP_IMAGE), put(index), put(handle);
}
// nvnCommandBufferDispatchCompute
static void command_dispatch(Named *c, int x, int y, int z) {
    (void)c;
    put(OP_DISPATCH), put((u64)(s64)x), put((u64)(s64)y), put((u64)(s64)z);
}
static void command_storage(Named *c, u32 stage, u32 index, u64 address, u64 size) {
    (void)c;
    // (sixteen a stage: a game's vertex shaders read their bones from its buffers 13 and 15, and with eight kept those were
    // dropped; 2026-11-27)
    if (stage < 2 && index < 16) put(OP_STORAGE), put(stage * 16 + index), put(address), put(size);
    else if (stage == 5 && index < 16) put(OP_C_STORAGE), put(index), put(address), put(size);
}
typedef struct {
    u64 address, size;
} BufferRange;

static void command_storage_many(Named *c, u32 stage, u32 first, u32 count, const BufferRange *ranges) {
    for (u32 k = 0; ranges && k < count; k++) command_storage(c, stage, first + k, ranges[k].address, ranges[k].size);
}
static void command_textures(Named *c, u32 stage, u32 first, u32 count, const u64 *handles) {
    for (u32 k = 0; k < count; k++) command_texture(c, stage, first + k, handles[k]);
}
// A view of a texture, as the game makes one to say which level or layer it means. The record is the game's memory; what this
// keeps in it: a mark, the first level, the first layer.
static void view_defaults(View *v) { memset(v, 0, sizeof *v), v->magic = NVN_MAGIC; }
// what a view was told, asked back (each answers whether it was told at all): a game asks
static int view_get_levels(const View *v, int *base, int *count) {
    if (!v || v->magic != NVN_MAGIC || !(v->said & 1)) return 0;
    if (base) *base = v->level;
    if (count) *count = v->levels;
    return 1;
}
static int view_get_layers(const View *v, int *first, int *count) {
    if (!v || v->magic != NVN_MAGIC || !(v->said & 2)) return 0;
    if (first) *first = v->layer;
    if (count) *count = v->layers;
    return 1;
}
static int view_get_target(const View *v, int *target) {
    if (!v || v->magic != NVN_MAGIC || !v->target) return 0;
    if (target) *target = v->target - 1;
    return 1;
}
static int view_get_format(const View *v, int *format) {
    if (!v || v->magic != NVN_MAGIC || !v->format) return 0;
    if (format) *format = v->format;
    return 1;
}
static void view_format(View *v, u32 format) {
    if (v->magic != NVN_MAGIC) view_defaults(v);
    v->format = (u16)format;
}
static void view_target(View *v, u32 target) {
    if (v->magic != NVN_MAGIC) view_defaults(v);
    v->target = (u8)(target + 1);
}
static void view_swizzle(View *v, u32 r, u32 g, u32 b, u32 a) {
    if (v->magic != NVN_MAGIC) view_defaults(v);
    v->swizzle = (u16)((r & 7) | (g & 7) << 3 | (b & 7) << 6 | (a & 7) << 9), v->said |= 4;
}
// (1: what is read of it is its stencil)
static void view_depth_mode(View *v, u32 mode) {
    if (v->magic != NVN_MAGIC) view_defaults(v);
    v->said = (u8)((v->said & ~8u) | (mode == 1 ? 8 : 0));
}
static s64 texture_get_view_offset(const Named *t, const void *view) {
    const View *v = view;
    const Texture *x = texture_record(t);
    if (!x || !v || v->magic != NVN_MAGIC) return 0;
    return view_begins(x, v->said & 1 ? v->level : 0, v->said & 2 ? v->layer : 0);
}
static void view_levels(View *v, int base, int count) {
    if (v->magic != NVN_MAGIC) view_defaults(v);
    v->level = (u8)base, v->levels = (u8)count, v->said |= 1;
}
static void view_layers(View *v, int first, int count) {
    if (v->magic != NVN_MAGIC) view_defaults(v);
    v->layer = (u16)first, v->layers = (u16)count, v->said |= 2;
}
// texels in a buffer (plain rows, or compressed blocks in rows), copied into part of a texture
typedef struct {
    s32 x, y, z, w, h, d;
} Region;
// (and the other way about: Tears of the Kingdom fills its materials' textures itself, reads them back so, and puts their blocks together in the
// one its ground and stone read how rough they are from. Not had, that was zeros: everything shone. nxnative's notes of the game.)
// (The whole texture was given anew for a flush of any part of it, and for an invalidation too, which is of what the GPU wrote.)
static void texture_invalidated(const Named *texture, const View *view, const Region *r) { (void)texture, (void)view, (void)r; }
static void texture_flushed(const Named *texture, const View *view, const Region *r) {
    Texture *t = texture_record(texture);
    if (!t) return;
    const Format *f = t->format >= F_DEPTH16 && t->format <= F_DEPTH32F_STENCIL8 ? NULL : format_of(t->format);
    const int level = view && view->magic == NVN_MAGIC ? view->level : 0, layer = (view && view->magic == NVN_MAGIC ? view->layer : 0) + (r ? r->z : 0);
    u64 from = 0, to = ~0ull;
    if (nx2_vulkan && f && r && t->mem && t->target != 2 && !(t->flags & TEX_LINEAR) && level >= 0 && level < t->levels && level < 16 && layer >= 0 && r->y >= 0 && r->h > 0) {
        Level levels[16];
        u32 first = 0;
        const u64 one = layer_pad(texture_layout(f, t->w, t->h, t->levels < 16 ? t->levels : 16, t->block, levels, &first), first, t->target);
        const Level *v = &levels[level];
        const u64 tall = (u64)v->pitch * (8u << v->block);
        const u32 y0 = (u32)r->y / f->bh / (8u << v->block), y1 = ((u32)(r->y + r->h) + f->bh - 1) / f->bh, last = layer + (r->d > 1 ? r->d - 1 : 0);
        from = one * (u32)layer + v->at + tall * y0;
        to = one * last + v->at + tall * ((y1 + (8u << v->block) - 1) / (8u << v->block));
        if (to > from && pool_holds(t->mem + from, to - from)) glvk_cache_lines((u64)t->mem + from, to - from), glvk_cache_done();
    }
    part_take();
    if (!t->dirty) t->part_from = from, t->part_to = to, t->why = 4;
    else if (t->why == 4) {
        if (from < t->part_from) t->part_from = from;
        if (to > t->part_to) t->part_to = to;
    }
    t->dirty = 1;
    part_give();
}
static void texture_read(const Named *texture, const View *view, const Region *r, void *texels) {
    if (!texture_index(texture) || !r || !texels || r->w <= 0 || r->h <= 0) return;
    Texture *t = &textures[texture->id];
    const Format *kind = t->format >= F_DEPTH16 && t->format <= F_DEPTH32F_STENCIL8 ? NULL : format_of(t->format);
    u8 *mem = t->pool && t->pool->magic == NVN_MAGIC && t->pool->mem ? t->pool->mem + t->offset : t->mem;
    const int level = view && view->magic == NVN_MAGIC && (view->said & 1) ? view->level : 0, first_layer = (view && view->magic == NVN_MAGIC && (view->said & 2) ? view->layer : 0) + r->z;
    int got = 0;
    static u32 told, all, none;
    if (mem && kind && t->target != 2 && level < 16 && r->x >= 0 && r->y >= 0 && first_layer >= 0) {
        const u32 bx = (u32)r->x / kind->bw * kind->bytes, by = (u32)r->y / kind->bh, row = (u32)((r->w + kind->bw - 1) / kind->bw) * kind->bytes, rows = (u32)((r->h + kind->bh - 1) / kind->bh), deep = (u32)(r->d > 0 ? r->d : 1);
        got = 1;
        if (t->flags & TEX_LINEAR) {
            const u64 stride = t->stride > 0 ? (u64)t->stride : (u64)((t->w + kind->bw - 1) / kind->bw) * kind->bytes, last = (by + (u64)rows) * stride;
            got = level == 0 && first_layer == 0 && deep == 1 && bx + row <= stride && pool_holds(mem, last);
            for (u32 y = 0; got && y < rows; y++) memcpy((u8 *)texels + (u64)row * y, mem + (by + (u64)y) * stride + bx, row);
        } else {
            Level levels[16];
            u32 first = 0;
            const int count = t->levels < 16 ? t->levels : 16;
            const u64 layer_size = layer_pad(texture_layout(kind, t->w, t->h, count, t->block, levels, &first), first, t->target);
            const Level *v = &levels[level];
            got = level < count && bx + row <= v->tw * kind->bytes && by + rows <= v->th;
            const u64 span = got ? (u64)v->pitch * ((v->th + (8u << v->block) - 1) & ~((8u << v->block) - 1)) : 0;
            for (u32 k = 0; got && k < deep; k++) {
                const u64 at = layer_size * (u64)(first_layer + (int)k) + v->at;
                if (!pool_holds(mem + at, span)) got = 0;
                else blocks_get(mem + at, v, bx, by, row, rows, (u8 *)texels + (u64)row * rows * k, row);
            }
        }
    }
    if (got) all++;
    else none++;
    if (told < 24) told++, nx2_log("[nvn] texels a game reads back (texture %d, %dx%d, format %d: level %d, %d,%d,%d %dx%dx%d; drawn to: %d): %s (%u so far, %u not)\n", (s64)texture->id, (s64)t->w, (s64)t->h, (s64)t->format, (s64)level, (s64)r->x, (s64)r->y,
        (s64)first_layer, (s64)r->w, (s64)r->h, (s64)r->d, (s64)t->drawn_to, got ? "given" : "NOT given", (u64)all, (u64)none);
}
static void texture_write(const Named *texture, const View *view, const Region *r, const void *texels) {
    if (!texture_index(texture) || !r || !texels) return;
    Texture *t = &textures[texture->id];
    // (compressed, in blocks: a game's small ASTC textures are written so, and were refused, all zero, which ASTC shows as pink)
    const Format *kind = t->format >= F_DEPTH16 && t->format <= F_DEPTH32F_STENCIL8 ? NULL : format_of(t->format);
    const u64 bytes = r->w <= 0 || r->h <= 0 ? 0 : kind && !kind->given ? (u64)((r->w + kind->bw - 1) / kind->bw) * (u64)((r->h + kind->bh - 1) / kind->bh) * (u64)(r->d > 0 ? r->d : 1) * kind->bytes
                                                 : (u64)r->w * (u64)r->h * (u64)(r->d > 0 ? r->d : 1) * texel_bytes(t->format);
    if (!bytes || bytes > (64u << 20)) return;
    // (Into the texture's own memory, as NVN does: it is read from there as any other's. They were kept aside until the texture was
    // drawn with, sixty-four at most, and with more the first was let go unsaid: a menu's font was what its memory had held
    // before; Silksong, 2026-11-29. A texture OpenGL has drawn into isn't read from its memory, so it is given them as before.)
    u8 *mem = t->pool && t->pool->magic == NVN_MAGIC && t->pool->mem ? t->pool->mem + t->offset : NULL;
    const int level = view && view->magic == NVN_MAGIC ? view->level : 0, first_layer = (view && view->magic == NVN_MAGIC ? view->layer : 0) + r->z;
    const int kept_by_gl = t->drawn_to || t->window || (t->flags & 8) || (t->share && shared[t->share - 1].drawn);
    int backed = 0;
    if (!try_nowritemem && mem && kind && t->target != 2 && level < 16 && r->x >= 0 && r->y >= 0 && first_layer >= 0) {
        const u32 bx = (u32)r->x / kind->bw * kind->bytes, by = (u32)r->y / kind->bh, row = (u32)((r->w + kind->bw - 1) / kind->bw) * kind->bytes,
                  rows = (u32)((r->h + kind->bh - 1) / kind->bh), layers_w = (u32)(r->d > 0 ? r->d : 1);
        int put_there = 1;
        if (t->flags & TEX_LINEAR) {
            const u64 stride = t->stride > 0 ? (u64)t->stride : (u64)((t->w + kind->bw - 1) / kind->bw) * kind->bytes, last = (by + (u64)rows) * stride;
            put_there = level == 0 && first_layer == 0 && layers_w == 1 && bx + row <= stride && last <= t->room && pool_holds(mem, last);
            for (u32 y = 0; put_there && y < rows; y++) memcpy(mem + (by + (u64)y) * stride + bx, (const u8 *)texels + (u64)row * y, row);
        } else {
            Level levels[16];
            u32 first = 0;
            const int count = t->levels < 16 ? t->levels : 16;
            const u64 layer_size = layer_pad(texture_layout(kind, t->w, t->h, count, t->block, levels, &first), first, t->target);
            const Level *v = &levels[level];
            put_there = level < count && bx + row <= v->tw * kind->bytes && by + rows <= v->th;
            const u64 span = put_there ? (u64)v->pitch * ((v->th + (8u << v->block) - 1) & ~((8u << v->block) - 1)) : 0;
            for (u32 k = 0; put_there && k < layers_w; k++) {
                const u64 at = layer_size * (u64)(first_layer + (int)k) + v->at;
                if (at + span > t->room || !pool_holds(mem + at, span)) put_there = 0;
                else blocks_put(mem + at, v, bx, by, row, rows, (const u8 *)texels + (u64)row * rows * k, row);
            }
        }
        if (!put_there) SAY(12, "[nvn] texels a game writes (texture %d, level %d, %d,%d %dx%d) don't fit its memory as it is known here: kept aside\n", (s64)texture->id, (s64)level, (s64)r->x, (s64)r->y, (s64)r->w, (s64)r->h);
        else {
            // (One OpenGL has been given already is given this part alone: read whole for every part, a game that writes a texel at
            // a time had 6.5 GB given to OpenGL where it had 0.13 GB, and half the pictures; Metroid Dread, 2026-11-29. One not
            // given yet, or to be given anew, is read whole when it is drawn with, these texels with the rest.)
            const int whole = !kept_by_gl && (!t->gl || t->renew || t->dirty);
            if (whole) t->dirty = 1, t->why = 5;
            else if (!kept_by_gl) backed = 1, t->sum_picture = 0, t->hot = picture + 120;
            SAY(12, "[nvn] texels a game writes (texture %d, %dx%d, format %d: level %d, %d,%d %dx%d) are put into its memory\n", (s64)texture->id, (s64)t->w, (s64)t->h, (s64)t->format, (s64)level, (s64)r->x, (s64)r->y, (s64)r->w, (s64)r->h);
            if (whole) return;
        }
    }
    writes_take();
    if (writes_at + bytes > sizeof writes_room) {
        writes_give();
        if (backed) t->dirty = 1, t->why = 5;
        else SAY(4, "[nvn] texels a game wrote (%u bytes) are let go: too many wait to be given\n", bytes);
        return;
    }
    u8 *copy = writes_room + writes_at;
    writes_at += (u32)((bytes + 15) & ~15ull);
    memcpy(copy, texels, bytes);
    int at = -1;
    for (int k = 0; k < WRITES; k++) {  // (the same box of the same texture written again takes the earlier one's place)
        if (writes[k].texels && writes[k].texture == (int)texture->id && writes[k].level == level && writes[k].box[0] == r->x && writes[k].box[1] == r->y && writes[k].box[2] == first_layer &&
            writes[k].box[3] == r->w && writes[k].box[4] == r->h) {
            at = k;
            break;
        }
        if (!writes[k].texels && at < 0) at = k;
    }
    if (at < 0) {
        at = 0;  // (all taken: the first is given up, and its texture read whole from its memory if they are there)
        if (writes[0].backed && (u32)writes[0].texture < TEXTURES) textures[writes[0].texture].dirty = 1, textures[writes[0].texture].why = 5;
        else SAY(8, "[nvn] texels a game wrote into texture %d are let go: %u waited to be given already\n", (s64)writes[0].texture, (u64)WRITES);
    }
    writes[at].texels = copy, writes[at].texture = (int)texture->id, writes[at].level = level, writes[at].backed = backed;
    writes[at].box[0] = r->x, writes[at].box[1] = r->y, writes[at].box[2] = first_layer, writes[at].box[3] = r->w, writes[at].box[4] = r->h, writes[at].box[5] = r->d > 0 ? r->d : 1;
    t->written = 1;
    if (t->target == 2 || r->d > 1) SAY(20, "[nvn] texture %u (target %d) is written by the game: at %d,%d,%d, %dx%dx%d\n", (u64)texture->id, (s64)t->target, (s64)r->x, (s64)r->y, (s64)r->z, (s64)r->w, (s64)r->h, (s64)r->d);
    writes_give();
}
// (with so many bytes from one row, or one layer, to the next; 0: one after the other. A row at a time.)
static void texture_strided(const Named *texture, const View *view, const Region *r, u8 *texels, s64 row, s64 image, int write) {
    if (!texture_index(texture) || !r) return;
    const Format *kind = format_of(textures[texture->id].format);
    const u32 bh = kind ? kind->bh : 1, bw = kind ? kind->bw : 1, bytes = kind ? kind->bytes : texel_bytes(textures[texture->id].format), tight = (u32)((r->w + (int)bw - 1) / (int)bw) * bytes, rows = (u32)((r->h + (int)bh - 1) / (int)bh);
    if (!row) row = tight;
    if (!image) image = row * rows;
    if (row == (s64)tight && image == (s64)tight * rows) {
        if (write) texture_write(texture, view, r, texels);
        else texture_read(texture, view, r, texels);
        return;
    }
    for (s32 z = 0; z < (r->d > 0 ? r->d : 1); z++)
        for (u32 y = 0; y < rows; y++) {
            const Region one = {r->x, r->y + (s32)(y * bh), r->z + z, r->w, r->h - (s32)(y * bh) < (s32)bh ? r->h - (s32)(y * bh) : (s32)bh, 1};
            if (write) texture_write(texture, view, &one, texels + image * z + row * (s64)y);
            else texture_read(texture, view, &one, texels + image * z + row * (s64)y);
        }
}
static void texture_write_strided(const Named *t, const View *v, const Region *r, const void *texels, s64 row, s64 image) { texture_strided(t, v, r, (u8 *)(u64)texels, row, image, 1); }
static void texture_read_strided(const Named *t, const View *v, const Region *r, void *texels, s64 row, s64 image) { texture_strided(t, v, r, texels, row, image, 0); }
static void command_copy_to_texture(Named *c, u64 buffer, const Named *texture, const View *view, const Region *r, int flags) {
    (void)c, (void)flags;
    const u32 ti = texture_index(texture);
    if (!ti || !r) return;
    const u32 where = view && view->magic == NVN_MAGIC ? (u32)(view->level & 255) | (u32)view->layer << 8 : 0;
    put(OP_COPY_TO_TEXTURE), put(buffer), put(ti - 1), put(where);
    put((u64)(s64)r->x), put((u64)(s64)r->y), put((u64)(s64)r->z), put((u64)(s64)r->w), put((u64)(s64)r->h), put((u64)(s64)r->d);
}
static void command_copy_texture(Named *c, const Named *from, const View *fv, const Region *fr, const Named *to, const View *tv, const Region *tr, int flags) {
    (void)c, (void)flags;
    const u32 si = texture_index(from), di = texture_index(to);
    if (!si || !di || !fr || !tr) return;
    put(OP_COPY_TEXTURE);
    put(si - 1), put(fv && fv->magic == NVN_MAGIC ? (u32)(fv->level & 255) | (u32)fv->layer << 8 : 0);
    put(di - 1), put(tv && tv->magic == NVN_MAGIC ? (u32)(tv->level & 255) | (u32)tv->layer << 8 : 0);
    put((u64)(s64)fr->x), put((u64)(s64)fr->y), put((u64)(s64)fr->z), put((u64)(s64)fr->w), put((u64)(s64)fr->h), put((u64)(s64)fr->d);
    put((u64)(s64)tr->x), put((u64)(s64)tr->y), put((u64)(s64)tr->z), put((u64)(s64)tr->w), put((u64)(s64)tr->h), put((u64)(s64)tr->d);
}
static void command_copy_buffer(Named *c, u64 from, u64 to, u64 size, int flags) { (void)c, (void)flags, put(OP_COPY_BUFFER), put(from), put(to), put(size); }
static void command_fill_buffer(Named *c, u64 to, u64 size, u32 word) { (void)c, put(OP_FILL_BUFFER), put(word), put(to), put(size); }
static void command_copy_from_texture(Named *c, const Named *texture, const View *view, const Region *r, u64 buffer, int flags) {
    (void)c, (void)flags;
    const u32 ti = texture_index(texture);
    if (!ti || !r) return;
    // (one layer: of more, the first)
    const u64 where = view && view->magic == NVN_MAGIC ? (u64)view->level | (u64)(view->layer + r->z) << 16 : (u64)r->z << 16;
    put(OP_COPY_FROM_TEXTURE), put(ti - 1), put(where), put((u64)(s64)r->x), put((u64)(s64)r->y), put((u64)(s64)r->w), put((u64)(s64)r->h), put(buffer);
}
// (Nothing is kept here with more than one sample a texel, so a resolve is a copy.)
static void command_downsample_view(Named *c, const Named *from, const View *fv, const Named *to, const View *tv) {
    if (!texture_index(from) || !texture_index(to)) return;
    const Texture *a = &textures[from->id], *b = &textures[to->id];
    const Region ra = {0, 0, 0, a->w, a->h, 1}, rb = {0, 0, 0, b->w, b->h, 1};
    command_copy_texture(c, from, fv, &ra, to, tv, &rb, 0);
}
static void command_downsample(Named *c, const Named *from, const Named *to) { command_downsample_view(c, from, NULL, to, NULL); }
static void command_draw_arrays_indirect(Named *c, u32 prim, u64 numbers) { (void)c, put(OP_DRAW_ARRAYS_INDIRECT), put(prim), put(numbers); }
static void command_dispatch_indirect(Named *c, u64 numbers) { (void)c, put(OP_DISPATCH_INDIRECT), put(numbers); }
static void command_images(Named *c, u32 stage, u32 first, u32 count, const u64 *handles) {
    for (u32 k = 0; handles && k < count; k++) command_image(c, stage, first + k, handles[k]);
}
static void command_clear_texture(Named *c, const Named *texture, const View *view, const Region *r, const float *color, u32 mask) {
    (void)c;
    u64 two[2];
    memcpy(two, color, 16);
    const Texture *t = texture_index(texture) ? &textures[texture->id] : NULL;
    put(OP_CLEAR_TEXTURE), put(texture_index(texture)), put(view && view->magic == NVN_MAGIC ? (u64)view->level | (u64)view->layer << 16 : 0), put(mask);
    put((u64)(r ? r->x : 0)), put((u64)(r ? r->y : 0)), put((u64)(r ? r->w : t ? t->w : 0)), put((u64)(r ? r->h : t ? t->h : 0));
    put(two[0]), put(two[1]);
}
static void command_attribs(Named *c, u32 count, const u32 *states) {
    (void)c;
    put(OP_ATTRIBS), put(count & 31);
    for (u32 k = 0; k < (count & 31); k++) put(states[k]);
}
static void command_streams(Named *c, u32 count, const u64 *states) {
    (void)c;
    put(OP_STREAMS), put(count & 31);
    for (u32 k = 0; k < (count & 31); k++) put(states[k]);
}
static void command_vertices(Named *c, u32 index, u64 address, u64 size) { (void)c, put(OP_VERTICES), put(index), put(address), put(size); }
static void command_clear_color(Named *c, u32 index, const float *color, u32 mask) {
    (void)c;
    u64 two[2];
    memcpy(two, color, 16);
    put(OP_CLEAR_COLOR), put(index), put(mask), put(two[0]), put(two[1]);
}
static void command_clear_depth_stencil(Named *c, float depth, u32 depth_mask, u32 stencil, u32 stencil_mask) {
    (void)c;
    u64 d = 0;
    memcpy(&d, &depth, 4);
    put(OP_CLEAR_DEPTH_STENCIL), put(d), put(depth_mask & 1), put(stencil), put(stencil_mask);
}
static void command_draw_arrays(Named *c, u32 prim, u32 first, u32 count) { (void)c, put(OP_DRAW_ARRAYS), put(prim), put(first), put(count); }
static void command_draw_elements_from(Named *c, u64 prim, u32 type, u32 count, u64 indices) {
    (void)c, put(OP_DRAW_ELEMENTS), put(prim), put(type), put(count), put(indices);
}
static void command_draw_elements(Named *c, u32 prim, u32 type, u32 count, u64 indices) { command_draw_elements_from(c, prim, type, count, indices); }
static void command_targets(Named *c, int colors, const Named *const *color, const void *views, const Named *depth, const void *depth_view) {
    // (a target's view says which level and which layer of the texture is drawn to: none, the first of each)
    const View *const *color_views = views;
    {
        extern volatile int nx2_nvn_calls_whole;
        if (nx2_nvn_calls_whole) {
            nx2_log("[call]   targets: %d colors at %p, their views at %p, depth %p, its view %p\n", (s64)colors, color, views, depth, depth_view);
            for (int k = 0; k < colors && k < 8 && color; k++) nx2_log("[call]   target %d: texture %p, view %p\n", (s64)k, color[k], color_views ? color_views[k] : NULL);
        }
    }
    const View *cv = colors > 0 && color_views ? color_views[0] : NULL, *dv = depth_view;
    const u64 cw = cv && cv->magic == NVN_MAGIC ? (u64)cv->level | (u64)cv->layer << 16 : 0;
    const u64 dw = dv && dv->magic == NVN_MAGIC ? (u64)dv->level | (u64)(dv->layer & 0x7FFF) << 16 : 0;
    (void)cw;
    const int n = colors > 0 && color ? (colors < 8 ? colors : 8) : 0;
    put(OP_TARGETS), put((u64)n);
    for (int k = 0; k < n; k++) {
        const View *v = color_views ? color_views[k] : NULL;
        if (color[k]) view_said(color[k], v, "drawn to");
        u64 gamma = 0;
        if (color[k] && v && v->magic == NVN_MAGIC && v->format && texture_index(color[k])) {
            const int own = textures[color[k]->id].format, seen = v->format;
            gamma = (own == 37 && (seen == 56 || seen == 55)) || ((own == 56 || own == 55) && seen == 37);
        }
        put(color[k] ? texture_index(color[k]) : 0), put(v && v->magic == NVN_MAGIC ? (u64)v->level | (u64)(v->layer & 0x7FFF) << 16 | gamma << 31 : 0);
    }
    put(texture_index(depth)), put(dw);
    {
        extern volatile int nx2_nvn_calls_whole;
        if (nx2_nvn_calls_whole) nx2_log("[call]   targets written to the list\n");
        // (A game's fault came, three runs alike, just after its first picture with several targets was begun, and its main
        // thread's last call had returned: which thread ends it isn't known. From such a call on, every thread's calls are said,
        // and where each of the game's threads is, every few milliseconds. 2026-11-28.)
        extern void nx2_nvn_everyone_go(void);
        if (nx2_nvn_calls_whole && colors >= 4) nx2_nvn_everyone_go();
    }
}
static void command_channel_mask(Named *c, const u32 *state) { (void)c, put(OP_CHANNEL_MASK), put(*state); }
static void command_polygon_offset(Named *c, float factor, float units, float clamp) {
    (void)c, (void)clamp;
    const float two[2] = {factor, units};
    u64 w = 0;
    memcpy(&w, two, 8);
    put(OP_POLYGON_OFFSET), put(w);
}
static void command_depth_range(Named *c, float near, float far) {
    (void)c;
    const float two[2] = {near, far};
    u64 w = 0;
    memcpy(&w, two, 8);
    put(OP_DEPTH_RANGE), put(w);
}
// nvnCommandBufferReportCounter: a count the GPU keeps (how many samples of what was drawn since the count was begun passed the
// depth test, most of all) is written into the game's buffer, with the time: 16 bytes. Nothing is counted here; the game is
// told a large count, at once. (A game draws a thing's box with nothing shown, asks how much of it was seen, and leaves the thing
// out when none was: with no answer written, the buffer said none, and in a game's races nearly nothing of the
// course was drawn; 2026-11-24.)
static u64 gpu_time_base, gpu_time_last;  // (the base: the clock when the last picture was handed over)
static u64 gpu_time(void) {
    u64 base = __atomic_load_n(&gpu_time_base, __ATOMIC_RELAXED), was = __atomic_load_n(&gpu_time_last, __ATOMIC_RELAXED), next;
    if (!base) __atomic_store_n(&gpu_time_base, base = armTicksToNs(armGetSystemTick()), __ATOMIC_RELAXED);
    if (!was) __atomic_compare_exchange_n(&gpu_time_last, &was, base, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED), was = __atomic_load_n(&gpu_time_last, __ATOMIC_RELAXED);
    do next = was + 2000;  // (never moved on to the clock: two reports of one picture, made on either side of another's end, were a whole picture apart; lm7)
    while (!__atomic_compare_exchange_n(&gpu_time_last, &was, next, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    return next;
}
static void gpu_time_picture(void) { __atomic_store_n(&gpu_time_base, armTicksToNs(armGetSystemTick()), __ATOMIC_RELAXED); }
static void command_report_counter(Named *c, u32 counter, u64 address) {
    (void)c;
    static u32 said;
    if (said++ < 4) nx2_log("[nvn] a count is asked for (kind %u) at %p: told a large one (nothing is counted here)\n", (u64)counter, address);
    if (!pool_holds((const void *)address, 16)) return;
    // (The times: those of a GPU that has room to spare, a few microseconds from one report of a picture to the next. They were the
    // clock's as the command was recorded, which says nothing of the GPU: a game that sets its picture's size by them went from
    // 1920 across to 1721 and back, a size for nearly every picture, with a full set of targets for each, until there was no
    // memory left; Luigi's Mansion 3, 2026-11-29. They go on with the clock from picture to picture.)
    u64 at = armTicksToNs(armGetSystemTick());
    if (NX2_SWITCH1_CODE && !try_nogputime) at = gpu_time();
    const u64 answer[2] = {report_value(counter, at), at};
    if (mark_put(&recorders[c->id < RECORDERS ? c->id : 0], OP_REPORT)) put(address), put(answer[0]), put(at);
    if (!condition_noted(address)) memcpy((void *)address, answer, 16);
}
static void command_report_value(Named *c, u32 value, u64 address) {
    (void)c;
    if (!pool_holds((const void *)address, 16)) return;
    const u64 at = NX2_SWITCH1_CODE && !try_nogputime ? gpu_time() : armTicksToNs(armGetSystemTick());
    const u64 answer[2] = {value, at};
    if (mark_put(&recorders[c->id < RECORDERS ? c->id : 0], OP_REPORT)) put(address), put(answer[0]), put(at);
    if (!condition_noted(address)) memcpy((void *)address, answer, 16);
}
static void command_render_enable(Named *c, u32 on) { (void)c, put(OP_RENDER_ENABLE), put(on & 1); }
static void command_render_enable_if(Named *c, u32 mode, u64 address) {
    (void)c;
    if (NX2_SWITCH1_CODE) {
        condition_note(address), condition_note(address + 16);
        if (mark_put(&recorders[c->id < RECORDERS ? c->id : 0], OP_CONDITION)) put(mode), put(address), put(1);
    }
    else put(OP_RENDER_ENABLE), put(1);
}
static void command_blend_color(Named *c, const float *color) {
    (void)c;
    u64 two[2];
    memcpy(two, color, 16);
    put(OP_BLEND_COLOR), put(two[0]), put(two[1]);
}
static void command_scissor(Named *c, s32 x, s32 y, s32 w, s32 h) { (void)c, put(OP_SCISSOR), put((u64)x), put((u64)y), put((u64)w), put((u64)h); }
static void command_viewport(Named *c, s32 x, s32 y, s32 w, s32 h) { (void)c, put(OP_VIEWPORT), put((u64)x), put((u64)y), put((u64)w), put((u64)h); }
// the forms that set several at once, or draw with more said: done as the plain ones (instances and a base vertex aren't yet)
static void command_uniforms_many(Named *c, u32 stage, u32 first, u32 count, const BufferRange *ranges) {
    for (u32 k = 0; ranges && k < count; k++) command_uniforms(c, stage, first + k, ranges[k].address, ranges[k].size);
}
static void command_vertices_many(Named *c, u32 first, u32 count, const BufferRange *ranges) {
    for (u32 k = 0; ranges && k < count; k++) command_vertices(c, first + k, ranges[k].address, ranges[k].size);
}
static void command_xfb_buffer(Named *c, u32 index, u64 address, u64 size) {
    (void)c;
    if (index < 4) put(OP_XFB_BUFFER), put(index), put(address), put(size);
}
static void command_xfb_buffers(Named *c, u32 first, u32 count, const BufferRange *ranges) {
    for (u32 k = 0; ranges && k < count; k++) command_xfb_buffer(c, first + k, ranges[k].address, ranges[k].size);
}
static void command_xfb_begin(Named *c, u32 prim) { (void)c, (void)prim, put(OP_XFB_ON), put(1); }
static void command_xfb_end(Named *c) { (void)c, put(OP_XFB_ON), put(0); }
static void command_draw_elements_indirect(Named *c, u32 prim, u32 type, u64 index_buffer, u64 numbers) {
    (void)c, put(OP_DRAW_INDIRECT), put(prim), put(type), put(index_buffer), put(numbers);
}
static void command_draw_arrays_instanced(Named *c, u32 prim, u32 first, u32 count, u32 base, u32 instances) {
    if (base) put(OP_FIRST_INSTANCE), put(base);
    command_draw_arrays(c, prim | (instances > 1 ? instances << 8 : 0), first, count);
}
static void command_draw_elements_instanced(Named *c, u32 prim, u32 type, u32 count, u64 indices, u32 base_vertex, u32 base, u32 instances) {
    if (base) put(OP_FIRST_INSTANCE), put(base);
    command_draw_elements_from(c, (u64)(prim | (instances > 1 ? instances << 8 : 0)) | (u64)base_vertex << 32, type, count, indices);
}
static void command_draw_elements_base(Named *c, u32 prim, u32 type, u32 count, u64 indices, u32 base_vertex) {
    command_draw_elements_from(c, (u64)prim | (u64)base_vertex << 32, type, count, indices);
}
static void command_viewports(Named *c, u32 first, u32 count, const float *v) {
    if (!first && count) command_viewport(c, (s32)v[0], (s32)v[1], (s32)v[2], (s32)v[3]);
}
static void command_scissors(Named *c, u32 first, u32 count, const s32 *v) {
    if (!first && count) command_scissor(c, v[0], v[1], v[2], v[3]);
}
// another list's commands, as part of this one: copied in
static void command_call(Named *c, int count, const u64 *handles) {
    for (int k = 0; k < count; k++) {
        u32 n = 0;
        // (Held while it is copied: another of the game's threads, ending a list for which there was no room, has all of them
        // moved together, and what was copied from where this one had lain was another's words. 2026-11-30.)
        while (__atomic_exchange_n(&kept_busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(10000);
        const u64 *words = list_of(handles[k], &n);
        Recorder *r = &recorders[c->id < RECORDERS ? c->id : 0];
        const u32 base = r->at, row = (u32)handles[k] & (LISTS - 1);
        // (How much of the game's memory it takes is told as NVN's own call does, a few words: not as all that is copied here. A game
        // measures a recording it makes for trial, and has its models' memory by that: told of each list called in full, the memory
        // it set aside for a model was used up by it, and the next thing it made there was none at all. nxnative (MIT) has it as
        // "model heaps sized by the host's command record sizes", of Breath of the Wild and Super Mario Bros. Wonder; 2026-11-30.)
        // And of command memory a call takes none: that holds only what the GPU reads. The ends of lists, their links and their calls
        // are eight bytes each of control memory (nxnative, "A recording's end and links are in control memory").
        const u32 told_ = r->total;
        const int asking_ = r->asking;
        r->asking = 1;  // (the game isn't asked for memory with the lists held)
        for (u32 i = 0; words && i < n; i++) put(words[i]);
        r->asking = asking_;
        if (words && NX2_SWITCH1_CODE) r->total = told_;
        r->control += 8;
        if (words && r->at == base + n) mark_join(r, base, lists[row].mark_first, lists[row].mark_last);
        __atomic_store_n(&kept_busy, 0, __ATOMIC_RELEASE);
    }
}
// nvnWindowAcquireTexture (window, sync, index): the sync, which says when the texture may be drawn to, comes before the
// index. (Taken as (window, index), the index was written into the game's sync object and the game's own index stayed as it
// began, -1: a game read its "current target" one row before its table, where its last list's handle is kept, and used that as
// a texture, at its first picture with a depth target of the window's: a fault, with no word. Found by the checks on the game's
// own code, whole.c; 2026-11-28.) A second value that isn't a place in memory the index can go to is taken as the old form.
// --- fences begin
// What tells the game that work it handed over has been done (an NVNsync). The lists were run as they were handed over, so it was
// always done; with the drawing thread it isn't yet, and a game told so wrote its next picture's data over what was still being
// drawn from: a text box that flickered (Animal Crossing, 2026-11-29). A fence keeps how many jobs had been handed to the thread.
#define SYNC_MAGIC 0x53324E56u
typedef struct {
    u32 magic, set, serial;
} Sync;
static u64 game_fence[4], game_present, game_paced;
static u32 game_fences[4];
static u32 n_fences, n_sync_waits, n_sync_waited, n_acquires_sync;
static int sync_done(const Sync *y) { return !y || y->magic != SYNC_MAGIC || !y->set || (s32)((nx2_vulkan ? jobs_gpu : jobs_done) - y->serial) >= 0; }
static u32 sync_initialize(Sync *y, void *device) {
    (void)device;
    if (y) y->magic = SYNC_MAGIC, y->set = 0, y->serial = 0;
    return 1;
}
static void sync_finalize(Sync *y) {
    if (y) y->magic = 0, y->set = 0;
}
// (NVN's: 0 done already, 1 done now, 2 the time was up; 1 and 2 were the other way about. The time in nanoseconds, all ones for as long as it takes.)
static u32 sync_wait(const Sync *y, u64 timeout) {
    n_sync_waits++;
    if ((!async_gl && !vk_later()) || sync_done(y)) return 0;
    n_sync_waited++;
    if (!timeout) return 2;
    static const void *which_[4];
    u32 row_ = 0;
    while (row_ < 3 && which_[row_] && which_[row_] != (const void *)y) row_++;
    which_[row_] = y;
    const u64 began = armGetSystemTick();
    while (!sync_done(y)) {
        if (timeout != ~0ull && armTicksToNs(armGetSystemTick() - began) >= timeout) return 2;
        svcSleepThread(50000);
    }
    game_fence[row_] += armGetSystemTick() - began, game_fences[row_]++;
    return 1;
}
static u32 shown_at[2];  // how many jobs had been handed over at the last picture's end, and at the one's before
static void queue_fence(void *queue, Sync *y, u32 condition, u32 flags) {
    (void)queue, (void)condition, (void)flags;
    n_fences++;
    // (Without the drawing thread too: what was handed over waits for the picture's end, and a game whose fence was "passed" at once wrote
    // its next picture's data over what hadn't been drawn yet.)
    if (NX2_SWITCH1_CODE && !async_gl && !vk_later() && waiting_count) queue_run_now();
    if ((!async_gl && !vk_later()) || !y) return;
    queue_run();  // (what was submitted before it)
    if (vk_later()) job_push(JOB_FENCE, 0, 0);
    y->magic = SYNC_MAGIC, y->serial = jobs_pushed, y->set = 1;
}
// (a window's picture is free again once the one after it has been shown: the one before the last is what is waited for)
static void sync_acquired(Sync *y) {
    n_acquires_sync++;
    if (NX2_SWITCH1_CODE && n_acquires_sync % 1200 == 0)
        nx2_log("[nvn] the game's waiting so far: %u fences made, %u waits for one (%u of them waited), %u pictures acquired with one\n", (u64)n_fences, (u64)n_sync_waits, (u64)n_sync_waited, (u64)n_acquires_sync);
    if ((async_gl || vk_later()) && y && (u64)y > 0x10000) y->magic = SYNC_MAGIC, y->serial = shown_at[1], y->set = shown_at[1] != 0;
}
// --- fences end
static u32 window_acquire(Window *w, void *sync, int *index) {
    if (NX2_SWITCH1_CODE) sync_acquired(sync);
    if (!NX2_SWITCH1_CODE && (u64)index < 0x10000) return queue_acquire(NULL, w, (int *)sync);
    return queue_acquire(NULL, w, index);
}

static void command_stencil_mask(Named *c, u32 face, u32 v) { (void)c, put(OP_STENCIL_MASK), put(face), put(v); }
// Depths beyond the near and far planes kept at them (and what lies there drawn), and nothing drawn at all.
static void command_barrier(Named *c, u32 bits) {
    if (nx2_vulkan) (void)c, put(OP_BARRIER), put(bits);
}
static void command_depth_bounds(Named *c, u32 on, float least, float most) {
    const float two[2] = {least, most};
    u64 word;
    memcpy(&word, two, 8);
    (void)c, put(OP_DEPTH_BOUNDS), put(on & 1), put(word);
}
static void command_depth_clamp(Named *c, u32 on) { (void)c, put(OP_DEPTH_CLAMP), put(on & 1); }
static void command_discard(Named *c, u32 on) { (void)c, put(OP_DISCARD), put(on & 1); }
static void command_restart(Named *c, u32 on, u32 index) { (void)c, put(OP_RESTART), put(on & 1), put(index); }
static void command_stencil_ref(Named *c, u32 face, u32 v) { (void)c, put(OP_STENCIL_REF), put(face), put(v); }
static void command_stencil_value_mask(Named *c, u32 face, u32 v) { (void)c, put(OP_STENCIL_VALUE_MASK), put(face), put(v); }

// The small state objects, their values packed in the object itself.
//   blend (8 bytes): the target, then the four factors (color source and destination, alpha source and destination), a byte each
//   color (4): bit 0, blending on for target 0
//   depth and stencil (8): bit 0 test, 1 write, 2-5 the depth comparison, 6 stencil test; from bit 8, each face's comparison (4 bits);
//     from bit 16, each face's three operations (3 bits each)
//   polygon (4): bits 0-1 the face culled, bit 2 the front face
//   a vertex attribute (4): bits 0-7 format, 8-12 stream, 13-28 offset; a vertex stream (8): its stride, and above it its divisor
//   (blend, further: bits 40-47 and 48-55, how the color and the alpha are put together: 1 added, 2 and 3 subtracted, 4 the least, 5 the most)
//   channel mask (4): four bits for each of eight targets, red green blue alpha; polygon, further: bits 3-5, offset on for points, lines, faces
static void blend_defaults(u64 *s) { *s = 2ull << 8 | 1ull << 16 | 2ull << 24 | 1ull << 32 | 1ull << 40 | 1ull << 48; }
static void blend_target(u64 *s, u32 target) { *s = (*s & ~255ull) | (target & 7); }
static void blend_equation(u64 *s, u32 color, u32 alpha) { *s = (*s & ~(0xFFFFull << 40)) | (u64)(color & 255) << 40 | (u64)(alpha & 255) << 48; }
static void mask_defaults(u32 *s) { *s = ~0u; }
static void mask_set(u32 *s, u32 index, u32 r, u32 g, u32 b, u32 a) {
    const u32 at = (index & 7) * 4;
    *s = (*s & ~(15u << at)) | ((r & 1) | (g & 1) << 1 | (b & 1) << 2 | (a & 1) << 3) << at;
}
static void polygon_offset_on(u32 *s, u32 kinds) { *s = (*s & ~0x38u) | (kinds & 7) << 3; }
static void blend_func(u64 *s, u32 src, u32 dst, u32 src_a, u32 dst_a) {
    *s = (*s & 255) | (u64)(src & 255) << 8 | (u64)(dst & 255) << 16 | (u64)(src_a & 255) << 24 | (u64)(dst_a & 255) << 32;
}
static void color_defaults(u32 *s) { *s = 0; }
static void color_blend_enable(u32 *s, u32 index, u32 on) { *s = (*s & ~(1u << (index & 7))) | (on & 1) << (index & 7); }
static void ds_defaults(u64 *s) { *s = 2 | 2ull << 2 | 8ull << 8 | 8ull << 12 | 0x49ull << 16 | 0x49ull << 25; }  // (write on, LESS; ALWAYS; KEEP)
static void ds_depth_func(u64 *s, u32 f) { *s = (*s & ~(15ull << 2)) | (u64)(f & 15) << 2; }
static void ds_depth_test(u64 *s, u32 on) { *s = (*s & ~1ull) | (on & 1); }
static void ds_depth_write(u64 *s, u32 on) { *s = (*s & ~2ull) | (u64)(on & 1) << 1; }
static void ds_stencil_test(u64 *s, u32 on) { *s = (*s & ~(1ull << 6)) | (u64)(on & 1) << 6; }
static void ds_stencil_func(u64 *s, u32 faces, u32 f) {
    for (u32 k = 0; k < 2; k++)
        if (faces & (1u << k)) *s = (*s & ~(15ull << (8 + k * 4))) | (u64)(f & 15) << (8 + k * 4);
}
static void ds_stencil_op(u64 *s, u32 faces, u32 fail, u32 depth_fail, u32 pass) {
    const u64 ops = (fail & 7) | (depth_fail & 7) << 3 | (pass & 7) << 6;
    for (u32 k = 0; k < 2; k++)
        if (faces & (1u << k)) *s = (*s & ~(0x1FFull << (16 + k * 9))) | ops << (16 + k * 9);
}
static void polygon_defaults(u32 *s) { *s = 0; }
static void polygon_cull(u32 *s, u32 face) { *s = (*s & ~3u) | (face & 3); }
static void polygon_front(u32 *s, u32 face) { *s = (*s & ~4u) | (face == 0 ? 4u : 0); }  // (0: clockwise; the default is the other)
static void attrib_stream(u32 *s, u32 stream) { *s = (*s & ~0x1F00u) | (stream & 31) << 8; }
static void stream_divisor(u64 *s, u32 divisor) { *s = (*s & 0xFFFFFFFFull) | (u64)divisor << 32; }
static void attrib_defaults(u32 *s) { *s = 0; }
static void attrib_format_set(u32 *s, u32 format, u64 offset) { *s = (*s & 0x1F00) | (format & 255) | (u32)(offset & 0xFFFF) << 13; }
static void stream_defaults(u64 *s) { *s = 0; }
static void stream_stride(u64 *s, s64 stride) { *s = (*s & ~0xFFFFFFFFull) | (u32)stride; }

// which corner a window's pictures begin at (window_bind)
static void device_origin(void *device, int mode) {
    (void)device;
    origin_upper = mode == 1;
    nx2_log("[nvn] the window's origin mode is set to %d (0: the lower left corner, 1: the upper left)\n", (s64)mode);
}
static void device_depth_mode(void *device, int mode) {
    (void)device;
    depth_zero = mode == 1;
    nx2_log("[nvn] the depth mode is set to %d (0: clip space's depth from -w, 1: from 0)\n", (s64)mode);
}
static void window_set_crop(void *w, s32 x, s32 y, s32 width, s32 height) {
    (void)w;
    if (window_crop[0] != x || window_crop[1] != y || window_crop[2] != width || window_crop[3] != height)
        SAY(12, "[nvn] the window's crop: %d, %d, %dx%d\n", (s64)x, (s64)y, (s64)width, (s64)height);
    window_crop[0] = x, window_crop[1] = y, window_crop[2] = width, window_crop[3] = height;
}
static void window_get_crop(const void *w, s32 *four) {
    (void)w;
    if (four) memcpy(four, window_crop, 16);
}
static void window_set_interval(void *w, int n) {
    (void)w;
    if (n != window_interval || !interval_said) SAY(24, "[nvn] the game's present interval: %d (a picture stays for so many sixtieths of a second)\n", (s64)n);
    interval_said = 1, window_interval = n;
}
static int window_get_interval(const void *w) { return (void)w, window_interval; }
static int window_get_count(const Window *w) { return (int)w->count; }
static u64 device_separate_handle(void *device, u32 id) { return (void)device, (u64)id; }
static void *get_proc(void *device, const char *name);
static const struct {
    const char *name;
    void *fn;
} functions[] = {
    {"nvnDeviceGetProcAddress", get_proc},
    {"nvnDeviceGetSeparateTextureHandle", device_separate_handle}, {"nvnDeviceGetSeparateSamplerHandle", device_separate_handle},
    {"nvnCommandBufferBindSeparateTexture", command_separate_texture}, {"nvnCommandBufferBindSeparateSampler", command_separate_sampler},
    {"nvnCommandBufferBindSeparateTextures", command_separate_textures}, {"nvnCommandBufferBindSeparateSamplers", command_separate_samplers},
    {"nvnTextureGetMemoryPool", texture_get_pool}, {"nvnTextureGetMemoryOffset", texture_get_offset}, {"nvnTextureGetSamples", texture_get_samples},
    {"nvnTextureGetViewOffset", texture_get_view_offset}, {"nvnTextureGetDepthStencilMode", texture_get_depth_mode}, {"nvnTextureGetStride", texture_get_stride}, {"nvnTextureGetStorageSize", texture_get_storage},
    {"nvnTextureGetTextureAddress", texture_get_address}, {"nvnTextureGetSwizzle", texture_get_swizzle},
    {"nvnTextureBuilderSetSamples", texture_builder_samples}, {"nvnTextureBuilderSetDepthStencilMode", texture_builder_depth_mode},
    {"nvnTextureBuilderGetSamples", texture_builder_get_samples}, {"nvnTextureBuilderGetDepthStencilMode", texture_builder_get_depth_mode},
    {"nvnTextureBuilderGetMemoryOffset", texture_builder_get_offset}, {"nvnTextureBuilderGetStride", texture_builder_get_stride},
    {"nvnBufferGetMemoryPool", buffer_get_pool}, {"nvnBufferGetMemoryOffset", buffer_get_offset}, {"nvnBufferFlushMappedRange", buffer_flush},
    {"nvnBufferInvalidateMappedRange", buffer_flush}, {"nvnMemoryPoolInvalidateMappedRange", pool_invalidate},
    {"nvnQueueWaitSync", yes}, {"nvnWindowBuilderSetPresentInterval", window_set_interval}, {"nvnWindowSetPresentInterval", window_set_interval},
    {"nvnWindowGetPresentInterval", window_get_interval}, {"nvnWindowSetCrop", window_set_crop}, {"nvnWindowGetCrop", window_get_crop}, {"nvnWindowGetNumTextures", window_get_count}, {"nvnWindowGetNumActiveTextures", window_get_count},
    {"nvnCommandBufferCopyBufferToBuffer", command_copy_buffer}, {"nvnCommandBufferClearBuffer", command_fill_buffer},
    {"nvnCommandBufferCopyTextureToBuffer", command_copy_from_texture}, {"nvnCommandBufferDownsample", command_downsample},
    {"nvnCommandBufferDownsampleTextureView", command_downsample_view}, {"nvnCommandBufferDrawArraysIndirect", command_draw_arrays_indirect},
    {"nvnCommandBufferDispatchComputeIndirect", command_dispatch_indirect}, {"nvnCommandBufferBindImages", command_images},
    {"nvnDeviceBuilderSetDefaults", nothing}, {"nvnDeviceBuilderSetFlags", nothing}, {"nvnDeviceInitialize", yes}, {"nvnDeviceFinalize", nothing},
    {"nvnDeviceGetInteger", device_get_integer}, {"nvnDeviceSetWindowOriginMode", device_origin}, {"nvnDeviceSetDepthMode", device_depth_mode}, {"nvnDeviceGetTextureHandle", device_get_texture_handle},
    {"nvnQueueBuilderSetDefaults", nothing}, {"nvnQueueBuilderSetDevice", nothing}, {"nvnQueueInitialize", yes}, {"nvnQueueFinalize", nothing},
    {"nvnQueueSubmitCommands", queue_submit}, {"nvnQueueFlush", queue_flush}, {"nvnQueueFinish", queue_finish}, {"nvnQueuePresentTexture", queue_present},
    {"nvnQueueAcquireTexture", queue_acquire}, {"nvnQueueFenceSync", queue_fence}, {"nvnQueueSetTimesliceNVX", nothing},
    {"nvnSyncInitialize", sync_initialize}, {"nvnSyncFinalize", sync_finalize}, {"nvnSyncWait", sync_wait},
    {"nvnWindowBuilderSetDefaults", window_builder_defaults}, {"nvnWindowBuilderSetDevice", nothing}, {"nvnWindowBuilderSetNativeWindow", nothing},
    {"nvnWindowBuilderSetTextures", window_builder_textures}, {"nvnWindowInitialize", window_initialize}, {"nvnWindowFinalize", nothing},
    {"nvnMemoryPoolBuilderSetDefaults", pool_builder_defaults}, {"nvnMemoryPoolBuilderSetDevice", nothing}, {"nvnMemoryPoolBuilderSetFlags", pool_builder_flags},
    {"nvnMemoryPoolBuilderSetStorage", pool_builder_storage}, {"nvnMemoryPoolInitialize", pool_initialize}, {"nvnMemoryPoolFinalize", pool_finalize},
    {"nvnMemoryPoolFlushMappedRange", pool_flush}, {"nvnMemoryPoolSetDebugLabel", nothing},
    {"nvnBufferBuilderSetDefaults", buffer_builder_defaults}, {"nvnBufferBuilderSetDevice", nothing}, {"nvnBufferBuilderSetStorage", buffer_builder_storage},
    {"nvnBufferInitialize", buffer_initialize}, {"nvnBufferFinalize", nothing}, {"nvnBufferMap", buffer_map}, {"nvnBufferGetAddress", buffer_address},
    {"nvnTextureBuilderSetDefaults", texture_builder_defaults}, {"nvnTextureBuilderSetDevice", nothing}, {"nvnTextureBuilderSetFlags", texture_builder_flags},
    {"nvnTextureBuilderSetFormat", texture_builder_format}, {"nvnTextureBuilderSetTarget", texture_builder_target},
    {"nvnTextureBuilderSetSize2D", texture_builder_size}, {"nvnTextureBuilderSetStorage", texture_builder_storage},
    {"nvnTextureBuilderSetStride", texture_builder_stride}, {"nvnTextureBuilderGetStorageSize", texture_builder_storage_size},
    {"nvnTextureBuilderGetStorageAlignment", texture_builder_alignment}, {"nvnTextureInitialize", texture_initialize}, {"nvnTextureFinalize", texture_finalize},
    {"nvnTexturePoolInitialize", texture_pool_initialize}, {"nvnTexturePoolFinalize", nothing}, {"nvnTexturePoolRegisterTexture", texture_pool_register},
    {"nvnTexturePoolRegisterImage", texture_pool_register}, {"nvnCommandBufferBindImage", command_image},
    {"nvnCommandBufferDispatchCompute", command_dispatch},
    {"nvnSamplerPoolInitialize", texture_pool_initialize}, {"nvnSamplerPoolFinalize", nothing}, {"nvnSamplerPoolRegisterSampler", sampler_pool_register},
    {"nvnSamplerBuilderSetDefaults", sampler_builder_defaults}, {"nvnSamplerBuilderSetDevice", nothing}, {"nvnSamplerBuilderSetMinMagFilter", sampler_builder_filter}, {"nvnSamplerBuilderSetMaxAnisotropy", sampler_builder_anisotropy},
    {"nvnSamplerBuilderSetWrapMode", sampler_builder_wrap}, {"nvnSamplerBuilderSetCompare", sampler_builder_compare},
    {"nvnSamplerBuilderSetLodClamp", sampler_builder_lod_clamp}, {"nvnSamplerBuilderSetLodBias", sampler_builder_lod_bias}, {"nvnSamplerBuilderSetReductionFilter", sampler_builder_reduction}, {"nvnSamplerBuilderSetBorderColor", sampler_builder_border}, {"nvnSamplerInitialize", sampler_initialize}, {"nvnSamplerFinalize", nothing},
    {"nvnProgramInitialize", program_initialize}, {"nvnProgramFinalize", nothing}, {"nvnProgramSetShaders", program_set_shaders},
    {"nvnCommandBufferInitialize", command_initialize}, {"nvnCommandBufferFinalize", command_finalize}, {"nvnCommandBufferAddCommandMemory", command_memory},
    {"nvnCommandBufferAddControlMemory", command_control_memory}, {"nvnCommandBufferGetCommandMemoryUsed", command_memory_used}, {"nvnCommandBufferGetControlMemoryUsed", command_control_used}, {"nvnCommandBufferBeginRecording", command_begin}, {"nvnCommandBufferEndRecording", command_end},
    {"nvnCommandBufferBarrier", command_barrier}, {"nvnCommandBufferBindBlendState", command_blend}, {"nvnCommandBufferBindColorState", command_color},
    {"nvnCommandBufferBindDepthStencilState", command_depth_stencil}, {"nvnCommandBufferBindPolygonState", command_polygon},
    {"nvnCommandBufferBindProgram", command_program}, {"nvnCommandBufferUpdateUniformBuffer", command_update_uniforms}, {"nvnCommandBufferBindUniformBuffer", command_uniforms},
    {"nvnCommandBufferBindVertexAttribState", command_attribs}, {"nvnCommandBufferBindVertexStreamState", command_streams},
    {"nvnCommandBufferBindVertexBuffer", command_vertices}, {"nvnCommandBufferClearColor", command_clear_color},
    {"nvnCommandBufferClearDepthStencil", command_clear_depth_stencil}, {"nvnCommandBufferDrawArrays", command_draw_arrays},
    {"nvnCommandBufferDrawElements", command_draw_elements}, {"nvnCommandBufferSetRenderTargets", command_targets},
    {"nvnCommandBufferSetSamplerPool", nothing}, {"nvnCommandBufferSetTexturePool", nothing}, {"nvnCommandBufferSetScissor", command_scissor},
    {"nvnCommandBufferSetViewport", command_viewport}, {"nvnCommandBufferSetStencilMask", command_stencil_mask},
    {"nvnCommandBufferSetPrimitiveRestart", command_restart},
    {"nvnCommandBufferSetStencilRef", command_stencil_ref}, {"nvnCommandBufferSetStencilValueMask", command_stencil_value_mask},
    {"nvnTextureBuilderSetSwizzle", texture_builder_swizzle}, {"nvnTextureBuilderSetWidth", texture_builder_width}, {"nvnTextureBuilderSetHeight", texture_builder_height},
    {"nvnTextureBuilderSetDepth", texture_builder_depth}, {"nvnTextureBuilderSetLevels", texture_builder_levels},
    {"nvnTextureBuilderSetSize1D", texture_builder_size1}, {"nvnTextureBuilderSetSize3D", texture_builder_size3},
    {"nvnTextureBuilderGetFlags", texture_builder_get_flags}, {"nvnTextureBuilderGetTarget", texture_builder_get_target},
    {"nvnTextureBuilderGetMemoryPool", texture_builder_get_pool},
    {"nvnTextureBuilderGetWidth", texture_builder_get_width}, {"nvnTextureBuilderGetHeight", texture_builder_get_height},
    {"nvnTextureBuilderGetDepth", texture_builder_get_depth}, {"nvnTextureBuilderGetLevels", texture_builder_get_levels},
    {"nvnTextureBuilderGetFormat", texture_builder_get_format},
    {"nvnBufferBuilderGetSize", buffer_builder_get_size}, {"nvnBufferGetSize", buffer_get_size},
    {"nvnTextureGetWidth", texture_get_width}, {"nvnTextureGetHeight", texture_get_height}, {"nvnTextureGetDepth", texture_get_depth},
    {"nvnTextureGetLevels", texture_get_levels}, {"nvnTextureGetFormat", texture_get_format}, {"nvnTextureGetTarget", texture_get_target},
    {"nvnTextureGetFlags", texture_get_flags}, {"nvnTextureFlushTexels", texture_flushed}, {"nvnTextureInvalidateTexels", texture_invalidated},
    {"nvnMemoryPoolMap", pool_map}, {"nvnMemoryPoolGetBufferAddress", pool_address}, {"nvnMemoryPoolGetSize", pool_size},
    {"nvnMemoryPoolGetFlags", pool_flags}, {"nvnMemoryPoolMapVirtual", pool_map_virtual},
    // (what a texture's depth culling data would take: a size, not zero, for a game that sets as much aside. A game was ended right after being told 0; a Switch 2, 2026-11-23)
    {"nvnTextureGetZCullStorageSize", zcull}, {"nvnTextureBuilderGetZCullStorageSize", zcull},
    {"nvnQueueBuilderGetQueueMemorySize", big}, {"nvnCommandBufferGetCommandMemorySize", command_memory_size}, {"nvnCommandBufferGetCommandMemoryFree", command_memory_free},
    {"nvnCommandBufferGetControlMemoryFree", command_control_free},
    {"nvnDeviceGetCurrentTimestampInNanoseconds", clock_now}, {"nvnDeviceGetTimestampInNanoseconds", clock_of},
    {"nvnDeviceGetTexelFetchHandle", device_get_fetch_handle}, {"nvnDeviceGetImageHandle", device_get_texture_handle},
    {"nvnSyncInitializeFromFencedGLSync", yes}, {"nvnSyncInitializeFromNvRmSyncNVX", yes},
    {"nvnWindowAcquireTexture", window_acquire}, {"nvnProgramSetShadersExt", program_set_shaders},
    {"nvnSamplerPoolRegisterSamplerBuilder", sampler_pool_register_builder},
    {"nvnCommandBufferSetMemoryCallback", command_more}, {"nvnCommandBufferSetMemoryCallbackData", command_more_data}, {"nvnCommandBufferSetCommandMemoryCallbackEnabled", command_more_on},
    {"nvnCommandBufferSetDepthClamp", command_depth_clamp}, {"nvnCommandBufferSetRasterizerDiscard", command_discard},
    {"nvnPolygonStateSetFrontFace", polygon_front}, {"nvnVertexAttribStateSetStreamIndex", attrib_stream},
    {"nvnVertexStreamStateSetDivisor", stream_divisor},
    {"nvnCommandBufferBindUniformBuffers", command_uniforms_many}, {"nvnCommandBufferBindVertexBuffers", command_vertices_many},
    {"nvnCommandBufferDrawElementsIndirect", command_draw_elements_indirect},
    {"nvnCommandBufferDrawArraysInstanced", command_draw_arrays_instanced}, {"nvnCommandBufferDrawElementsInstanced", command_draw_elements_instanced},
    {"nvnCommandBufferDrawElementsBaseVertex", command_draw_elements_base}, {"nvnCommandBufferSetViewports", command_viewports},
    {"nvnCommandBufferSetScissors", command_scissors}, {"nvnCommandBufferCallCommands", command_call}, {"nvnCommandBufferCopyCommands", command_call},
    {"nvnTextureBuilderSetPackagedTextureLayout", texture_builder_packaged}, {"nvnTextureBuilderSetPackagedTextureData", texture_builder_packaged_data},
    {"nvnTextureViewSetSwizzle", view_swizzle}, {"nvnTextureViewSetDefaults", view_defaults}, {"nvnTextureViewGetLevels", view_get_levels}, {"nvnTextureViewGetLayers", view_get_layers},
    {"nvnTextureViewSetDepthStencilMode", view_depth_mode}, {"nvnTextureViewGetTarget", view_get_target}, {"nvnTextureViewGetFormat", view_get_format}, {"nvnTextureViewSetFormat", view_format}, {"nvnTextureViewSetTarget", view_target}, {"nvnTextureWriteTexels", texture_write}, {"nvnTextureReadTexels", texture_read}, {"nvnTextureWriteTexelsStrided", texture_write_strided}, {"nvnTextureReadTexelsStrided", texture_read_strided}, {"nvnTextureViewSetLevels", view_levels}, {"nvnTextureViewSetLayers", view_layers},
    {"nvnCommandBufferCopyBufferToTexture", command_copy_to_texture},
    {"nvnCommandBufferCopyTextureToTexture", command_copy_texture},
    {"nvnCommandBufferBindTransformFeedbackBuffer", command_xfb_buffer}, {"nvnCommandBufferBindTransformFeedbackBuffers", command_xfb_buffers},
    {"nvnCommandBufferBeginTransformFeedback", command_xfb_begin}, {"nvnCommandBufferEndTransformFeedback", command_xfb_end},
    {"nvnCommandBufferBindStorageBuffer", command_storage}, {"nvnCommandBufferBindStorageBuffers", command_storage_many},
    {"nvnCommandBufferBindTexture", command_texture}, {"nvnCommandBufferBindTextures", command_textures}, {"nvnCommandBufferBindTexturesDeferred", command_textures_later},
    {"nvnBlendStateSetDefaults", blend_defaults}, {"nvnBlendStateSetBlendTarget", blend_target}, {"nvnBlendStateSetBlendEquation", blend_equation},
    {"nvnChannelMaskStateSetDefaults", mask_defaults}, {"nvnChannelMaskStateSetChannelMask", mask_set}, {"nvnCommandBufferBindChannelMaskState", command_channel_mask},
    {"nvnPolygonStateSetPolygonOffsetEnables", polygon_offset_on}, {"nvnCommandBufferSetPolygonOffsetClamp", command_polygon_offset},
    {"nvnCommandBufferSetDepthRange", command_depth_range}, {"nvnCommandBufferSetDepthBounds", command_depth_bounds}, {"nvnCommandBufferSetRenderEnable", command_render_enable},
    {"nvnCommandBufferSetRenderEnableConditional", command_render_enable_if}, {"nvnCommandBufferSetBlendColor", command_blend_color},
    {"nvnCommandBufferClearTexture", command_clear_texture}, {"nvnCommandBufferReportCounter", command_report_counter},
    {"nvnSamplerGetMinMagFilter", sampler_get_filter}, {"nvnSamplerGetWrapMode", sampler_get_wrap}, {"nvnSamplerGetLodClamp", sampler_get_lod},
    {"nvnSamplerGetCompare", sampler_get_compare}, {"nvnSamplerGetBorderColor", sampler_get_border}, {"nvnSamplerGetLodBias", sampler_get_bias},
    {"nvnSamplerGetMaxAnisotropy", sampler_get_anisotropy}, {"nvnSamplerGetReductionFilter", sampler_get_reduction},
    {"nvnCommandBufferResetCounter", nothing}, {"nvnCommandBufferReportValue", command_report_value}, {"nvnBlendStateSetBlendFunc", blend_func}, {"nvnColorStateSetDefaults", color_defaults},
    {"nvnColorStateSetBlendEnable", color_blend_enable}, {"nvnDepthStencilStateSetDefaults", ds_defaults}, {"nvnDepthStencilStateSetDepthFunc", ds_depth_func},
    {"nvnDepthStencilStateSetDepthTestEnable", ds_depth_test}, {"nvnDepthStencilStateSetDepthWriteEnable", ds_depth_write},
    {"nvnDepthStencilStateSetStencilTestEnable", ds_stencil_test}, {"nvnDepthStencilStateSetStencilFunc", ds_stencil_func},
    {"nvnDepthStencilStateSetStencilOp", ds_stencil_op}, {"nvnPolygonStateSetDefaults", polygon_defaults}, {"nvnPolygonStateSetCullFace", polygon_cull},
    {"nvnVertexAttribStateSetDefaults", attrib_defaults}, {"nvnVertexAttribStateSetFormat", attrib_format_set},
    {"nvnVertexStreamStateSetDefaults", stream_defaults}, {"nvnVertexStreamStateSetStride", stream_stride},
};

// A function of NVN's, by name. One this file has is the game's through a slot that says its first call in the log; one it hasn't
// is a function that does nothing and returns 0, whose first call is said the same way: that is how a missing one is known.
// A function of NVN's that this port doesn't have: the game is given one that answers 0 and says so, the first time it is called.
// (Each has its own, so that the name can be said: the log's own way of saying a first call runs out of room in a large game, and
// A game called two such for a day unseen: the one its uniforms go through, and the one it joins its lists with.)
static const char *absent_name[400];
static u8 absent_said[400];
static u32 absent_calls[400];
static u32 absent_count;
static u64 absent(u32 k) {
    __atomic_add_fetch(&absent_calls[k], 1, __ATOMIC_RELAXED);
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
    if (!absent_said[k]) {
        extern void nx2_recover_missing(void);
        nx2_recover_missing();
    }
#endif
    if (!__atomic_exchange_n(&absent_said[k], 1, __ATOMIC_RELAXED)) nx2_log("[nvn] %s is called, which this port doesn't have: answered 0\n", absent_name[k]);
    return 0;
}
#define S(k) static u64 absent_##k(void) { return absent(k); }
S(0)
S(1)
S(2)
S(3)
S(4)
S(5)
S(6)
S(7)
S(8)
S(9)
S(10)
S(11)
S(12)
S(13)
S(14)
S(15)
S(16)
S(17)
S(18)
S(19)
S(20)
S(21)
S(22)
S(23)
S(24)
S(25)
S(26)
S(27)
S(28)
S(29)
S(30)
S(31)
S(32)
S(33)
S(34)
S(35)
S(36)
S(37)
S(38)
S(39)
S(40)
S(41)
S(42)
S(43)
S(44)
S(45)
S(46)
S(47)
S(48)
S(49)
S(50)
S(51)
S(52)
S(53)
S(54)
S(55)
S(56)
S(57)
S(58)
S(59)
S(60)
S(61)
S(62)
S(63)
S(64)
S(65)
S(66)
S(67)
S(68)
S(69)
S(70)
S(71)
S(72)
S(73)
S(74)
S(75)
S(76)
S(77)
S(78)
S(79)
S(80)
S(81)
S(82)
S(83)
S(84)
S(85)
S(86)
S(87)
S(88)
S(89)
S(90)
S(91)
S(92)
S(93)
S(94)
S(95)
S(96)
S(97)
S(98)
S(99)
S(100)
S(101)
S(102)
S(103)
S(104)
S(105)
S(106)
S(107)
S(108)
S(109)
S(110)
S(111)
S(112)
S(113)
S(114)
S(115)
S(116)
S(117)
S(118)
S(119)
S(120)
S(121)
S(122)
S(123)
S(124)
S(125)
S(126)
S(127)
S(128)
S(129)
S(130)
S(131)
S(132)
S(133)
S(134)
S(135)
S(136)
S(137)
S(138)
S(139)
S(140)
S(141)
S(142)
S(143)
S(144)
S(145)
S(146)
S(147)
S(148)
S(149)
S(150)
S(151)
S(152)
S(153)
S(154)
S(155)
S(156)
S(157)
S(158)
S(159)
S(160)
S(161)
S(162)
S(163)
S(164)
S(165)
S(166)
S(167)
S(168)
S(169)
S(170)
S(171)
S(172)
S(173)
S(174)
S(175)
S(176)
S(177)
S(178)
S(179)
S(180)
S(181)
S(182)
S(183)
S(184)
S(185)
S(186)
S(187)
S(188)
S(189)
S(190)
S(191)
S(192)
S(193)
S(194)
S(195)
S(196)
S(197)
S(198)
S(199)
S(200)
S(201)
S(202)
S(203)
S(204)
S(205)
S(206)
S(207)
S(208)
S(209)
S(210)
S(211)
S(212)
S(213)
S(214)
S(215)
S(216)
S(217)
S(218)
S(219)
S(220)
S(221)
S(222)
S(223)
S(224)
S(225)
S(226)
S(227)
S(228)
S(229)
S(230)
S(231)
S(232)
S(233)
S(234)
S(235)
S(236)
S(237)
S(238)
S(239)
S(240)
S(241)
S(242)
S(243)
S(244)
S(245)
S(246)
S(247)
S(248)
S(249)
S(250)
S(251)
S(252)
S(253)
S(254)
S(255)
S(256)
S(257)
S(258)
S(259)
S(260)
S(261)
S(262)
S(263)
S(264)
S(265)
S(266)
S(267)
S(268)
S(269)
S(270)
S(271)
S(272)
S(273)
S(274)
S(275)
S(276)
S(277)
S(278)
S(279)
S(280)
S(281)
S(282)
S(283)
S(284)
S(285)
S(286)
S(287)
S(288)
S(289)
S(290)
S(291)
S(292)
S(293)
S(294)
S(295)
S(296)
S(297)
S(298)
S(299)
S(300)
S(301)
S(302)
S(303)
S(304)
S(305)
S(306)
S(307)
S(308)
S(309)
S(310)
S(311)
S(312)
S(313)
S(314)
S(315)
S(316)
S(317)
S(318)
S(319)
S(320)
S(321)
S(322)
S(323)
S(324)
S(325)
S(326)
S(327)
S(328)
S(329)
S(330)
S(331)
S(332)
S(333)
S(334)
S(335)
S(336)
S(337)
S(338)
S(339)
S(340)
S(341)
S(342)
S(343)
S(344)
S(345)
S(346)
S(347)
S(348)
S(349)
S(350)
S(351)
S(352)
S(353)
S(354)
S(355)
S(356)
S(357)
S(358)
S(359)
S(360)
S(361)
S(362)
S(363)
S(364)
S(365)
S(366)
S(367)
S(368)
S(369)
S(370)
S(371)
S(372)
S(373)
S(374)
S(375)
S(376)
S(377)
S(378)
S(379)
S(380)
S(381)
S(382)
S(383)
S(384)
S(385)
S(386)
S(387)
S(388)
S(389)
S(390)
S(391)
S(392)
S(393)
S(394)
S(395)
S(396)
S(397)
S(398)
S(399)
#undef S
#define S(k) absent_##k,
static u64 (*const absent_fn[400])(void) = {
S(0)
S(1)
S(2)
S(3)
S(4)
S(5)
S(6)
S(7)
S(8)
S(9)
S(10)
S(11)
S(12)
S(13)
S(14)
S(15)
S(16)
S(17)
S(18)
S(19)
S(20)
S(21)
S(22)
S(23)
S(24)
S(25)
S(26)
S(27)
S(28)
S(29)
S(30)
S(31)
S(32)
S(33)
S(34)
S(35)
S(36)
S(37)
S(38)
S(39)
S(40)
S(41)
S(42)
S(43)
S(44)
S(45)
S(46)
S(47)
S(48)
S(49)
S(50)
S(51)
S(52)
S(53)
S(54)
S(55)
S(56)
S(57)
S(58)
S(59)
S(60)
S(61)
S(62)
S(63)
S(64)
S(65)
S(66)
S(67)
S(68)
S(69)
S(70)
S(71)
S(72)
S(73)
S(74)
S(75)
S(76)
S(77)
S(78)
S(79)
S(80)
S(81)
S(82)
S(83)
S(84)
S(85)
S(86)
S(87)
S(88)
S(89)
S(90)
S(91)
S(92)
S(93)
S(94)
S(95)
S(96)
S(97)
S(98)
S(99)
S(100)
S(101)
S(102)
S(103)
S(104)
S(105)
S(106)
S(107)
S(108)
S(109)
S(110)
S(111)
S(112)
S(113)
S(114)
S(115)
S(116)
S(117)
S(118)
S(119)
S(120)
S(121)
S(122)
S(123)
S(124)
S(125)
S(126)
S(127)
S(128)
S(129)
S(130)
S(131)
S(132)
S(133)
S(134)
S(135)
S(136)
S(137)
S(138)
S(139)
S(140)
S(141)
S(142)
S(143)
S(144)
S(145)
S(146)
S(147)
S(148)
S(149)
S(150)
S(151)
S(152)
S(153)
S(154)
S(155)
S(156)
S(157)
S(158)
S(159)
S(160)
S(161)
S(162)
S(163)
S(164)
S(165)
S(166)
S(167)
S(168)
S(169)
S(170)
S(171)
S(172)
S(173)
S(174)
S(175)
S(176)
S(177)
S(178)
S(179)
S(180)
S(181)
S(182)
S(183)
S(184)
S(185)
S(186)
S(187)
S(188)
S(189)
S(190)
S(191)
S(192)
S(193)
S(194)
S(195)
S(196)
S(197)
S(198)
S(199)
S(200)
S(201)
S(202)
S(203)
S(204)
S(205)
S(206)
S(207)
S(208)
S(209)
S(210)
S(211)
S(212)
S(213)
S(214)
S(215)
S(216)
S(217)
S(218)
S(219)
S(220)
S(221)
S(222)
S(223)
S(224)
S(225)
S(226)
S(227)
S(228)
S(229)
S(230)
S(231)
S(232)
S(233)
S(234)
S(235)
S(236)
S(237)
S(238)
S(239)
S(240)
S(241)
S(242)
S(243)
S(244)
S(245)
S(246)
S(247)
S(248)
S(249)
S(250)
S(251)
S(252)
S(253)
S(254)
S(255)
S(256)
S(257)
S(258)
S(259)
S(260)
S(261)
S(262)
S(263)
S(264)
S(265)
S(266)
S(267)
S(268)
S(269)
S(270)
S(271)
S(272)
S(273)
S(274)
S(275)
S(276)
S(277)
S(278)
S(279)
S(280)
S(281)
S(282)
S(283)
S(284)
S(285)
S(286)
S(287)
S(288)
S(289)
S(290)
S(291)
S(292)
S(293)
S(294)
S(295)
S(296)
S(297)
S(298)
S(299)
S(300)
S(301)
S(302)
S(303)
S(304)
S(305)
S(306)
S(307)
S(308)
S(309)
S(310)
S(311)
S(312)
S(313)
S(314)
S(315)
S(316)
S(317)
S(318)
S(319)
S(320)
S(321)
S(322)
S(323)
S(324)
S(325)
S(326)
S(327)
S(328)
S(329)
S(330)
S(331)
S(332)
S(333)
S(334)
S(335)
S(336)
S(337)
S(338)
S(339)
S(340)
S(341)
S(342)
S(343)
S(344)
S(345)
S(346)
S(347)
S(348)
S(349)
S(350)
S(351)
S(352)
S(353)
S(354)
S(355)
S(356)
S(357)
S(358)
S(359)
S(360)
S(361)
S(362)
S(363)
S(364)
S(365)
S(366)
S(367)
S(368)
S(369)
S(370)
S(371)
S(372)
S(373)
S(374)
S(375)
S(376)
S(377)
S(378)
S(379)
S(380)
S(381)
S(382)
S(383)
S(384)
S(385)
S(386)
S(387)
S(388)
S(389)
S(390)
S(391)
S(392)
S(393)
S(394)
S(395)
S(396)
S(397)
S(398)
S(399)
};
#undef S
// (the slots: each keeps the call's registers, tells nx2_nvn_called which function it is, and goes on to it)
static volatile int calls_left;
// (<folder>/try "calls": nothing is said until ZL and ZR are held together; then the next 30000 calls are, each on the card
// before it is done. For a fault at a moment the player can point at: held just before the save is chosen.)
void nx2_nvn_calls_go(void) {
    extern volatile int nx2_nvn_calls_armed;
    if (try_framego) {
        static u32 last;
        if (frame_wanted != 1 && (!last || picture - last > 120)) {
            last = picture ? picture : 1, frame_wanted = 1, frame_watch = last;
            if (nx2_vulkan) {
                vk_way = (vk_way + 1) & 7, frame_wanted = 0, skins_said = 0;
                nx2_log("[way] %u from picture %u\n", (u64)vk_way, (u64)picture);
                return;
            }
            nx2_log("[frame] ZL and ZR are held: the next picture's commands are written here (picture %u)\n", (u64)picture);
        }
    }
    if (nx2_nvn_calls_armed != 1 || __atomic_exchange_n(&nx2_nvn_calls_armed, 2, __ATOMIC_ACQ_REL) != 1) return;
    calls_left = 30000;
    if (try_trail) trail = 400000;  // (<folder>/try "trail" too: each command the lists' thread runs, and each texture it makes ready)
    nx2_log_wait(1);
    nx2_log("[call] ZL and ZR are held: the calls of NVN are said from here\n");
}
// A look at one game's own things, at the last call it made before a fault that left no line (a Switch 2 has never logged a
// fault): the game's code after that call looks a shader up by name and uses what it finds, with no call of NVN in between. What
// it will read is read here first, each word only where the memory can be read, and said. The addresses are that game's
// (main+1d6e18 is where it goes on); nothing is done for another. 2026-11-28.
static volatile int everyone;
void nx2_nvn_everyone_go(void) {
    if (__atomic_exchange_n(&everyone, 1, __ATOMIC_ACQ_REL)) return;
    nx2_log("[call] several targets at once: from here every thread's calls are said, and where the game's threads are\n");
    // (the looking is done by a thread made at the start, loader.c: one made here, on the game's thread, ended the program)
    extern volatile int nx2_everyone_look;
    nx2_everyone_look = 1;
    extern volatile int nx2_checks_armed;  // (svc.c: the checks on the game's own code, <folder>/checks)
    nx2_checks_armed = 1;
}
static int look_ok(u64 a, u64 n) {
    MemoryInfo mi = {0};
    u32 page = 0;
    if (a < 0x10000 || R_FAILED(svcQueryMemory(&mi, &page, a))) return 0;
    return (mi.perm & Perm_R) && a + n <= mi.addr + mi.size;
}
static u64 look(const char *what, u64 a, int bytes) {
    if (!look_ok(a, (u64)bytes)) {
        nx2_log("[look]   %s: at %x, which CAN'T be read\n", what, a);
        return 0;
    }
    const u64 v = bytes == 8 ? *(const u64 *)a : bytes == 4 ? *(const u32 *)a : *(const u8 *)a;
    nx2_log("[look]   %s: at %x, %x\n", what, a, v);
    return v;
}
static void look_after_targets(u64 base, u64 sp) {
    nx2_log("[look] the game's things, before it goes on from main+1d6e18 (its code at %x)\n", base);
    const u64 r = look("the renderer (kept register)", sp + 168, 8);
    const u64 slot = look("where the shaders' table is kept (1)", base + 0x1c6c000 + 3688, 8);
    const u64 table = slot ? look("the shaders' table", slot, 8) : 0;
    const u64 key = look("the name looked up", base + 0x6e53cb88, 8);
    u64 found = 0;
    if (table && key) {
        const u64 buckets = look("the table's rows", table + 24, 8);
        const u64 count = look("the table's count", table + 32, 4), size = look("the table's size", table + 36, 4);
        const u64 h0 = look("the name's number (1)", key + 48, 4), h1 = look("the name's number (2)", key + 52, 4);
        if (size && buckets) {
            const u64 h = (u32)(h0 ^ h1) % (u32)size;
            if (count <= h) nx2_log("[look]   the row %x is past the count %x: the game stops itself here\n", h, count);
            else {
                u64 node = look("the row's first", buckets + h * 8, 8);
                for (int k = 0; node && k < 64; k++) {
                    if (!look_ok(node, 40)) {
                        nx2_log("[look]   a row's entry at %x CAN'T be read\n", node);
                        break;
                    }
                    if (*(const u64 *)node == key) {
                        found = *(const u64 *)(node + 8);
                        break;
                    }
                    node = *(const u64 *)(node + 32);
                }
                nx2_log("[look]   the shader found for the name: %x\n", found);
            }
        }
    }
    if (found) {
        look("the shader's chosen kind", found + 44, 4);
        const u64 index = look("the shader's chosen index", found + 48, 4);
        const u64 set = look("the shader's set", found + 56, 8);
        if (set) {
            const u64 n = look("the set's count", set + 4720, 4);
            look("the set's count of kinds", set + 4736, 4);
            const u64 usual = look("the set's usual index", set + 4740, 4);
            const u64 rows = look("the set's rows", set + 4744, 8);
            look("the set's kinds", set + 4752, 8);
            const u64 which[2] = {usual, index};
            for (int w = 0; w < 2; w++) {
                if (!rows || which[w] >= n) continue;
                const u64 variant = look(w ? "the chosen row's first word" : "the usual row's first word", rows + (u64)(s64)(s32)which[w] * 56, 8);
                if (!variant) continue;
                const u64 program = look("  its program", variant, 8);
                if (!program) continue;
                const u64 vertex = look("  the program's first shader", program, 8);
                look("  the program's second shader", program + 8, 8);
                look("  the program's stages", program + 24, 4);
                if (vertex) look("  the first shader's count of inputs", vertex + 76, 4);
            }
        }
    }
    if (r) {
        look("the renderer's flag", r + 0x317af7c, 1);
        look("the renderer's shader in use", r + 0x317add8 + 408, 8);
        look("the renderer's program in use", r + 0x317add8 + 400, 8);
        look("the renderer's kind", r + 0x317add8 + 416, 4);
        look("the renderer's pass", r + 0x317a99c, 4);
    }
    nx2_log("[look] that was all: the game goes on\n");
}
void *nx2_nvn_called(u32 k, u64 a0, u64 a1, u64 a2, u64 lr, u64 sp) {
    // (<folder>/try "calls": said from the start, but not the calls made for every draw or every picture, nor a builder's: the
    // ones that make or end a thing, and the rarer ones. Each is on the card before it is done, with synclog.)
    if (calls_left > 0) {
        // (A game's fault came, twice, right after the 1024th texture its loading thread made from here on. From the 1020th,
        // every call of that thread is said, whatever its kind: what it does next is the question. 2026-11-28.)
        static volatile u32 made;
        static volatile u64 whole_thread;
        static volatile int whole_left = 20000;
        const u64 me = (u64)armGetTls();
        if (functions[k].fn == (void *)texture_initialize && __atomic_add_fetch(&made, 1, __ATOMIC_RELAXED) == 1020) whole_thread = me, nx2_nvn_calls_whole = 1;
        if (whole_thread == me && __atomic_fetch_sub(&whole_left, 1, __ATOMIC_RELAXED) > 0) {
            // (from where in the game it is called, and how deep its stack is: a fault that leaves no line of its own is looked
            // for in the game's code after the last call said; 2026-11-28)
            static int bounds_said;
            if (!bounds_said++) {
                MemoryInfo mi = {0};
                u32 page = 0;
                svcQueryMemory(&mi, &page, sp);
                nx2_log("[call] this thread's stack: the stretch of memory around %x is %x to %x (kind %x, access %x)\n", sp, mi.addr, mi.addr + mi.size, (u64)mi.type, (u64)mi.perm);
            }
            const char *lm = "?";
            u64 lo = lr;
            nx2_where(lr, &lm, &lo);
            nx2_log("[call] %s (%x, %x, %x), from %s+%x, sp %x\n", functions[k].name, a0, a1, a2, lm, lo, sp);
            if (functions[k].fn == (void *)command_targets) {  // (who called, up the game's frames)
                const u64 *frame = (const u64 *)*(const u64 *)(sp - 176);
                for (int f = 0; f < 10 && frame && !((u64)frame & 15) && (u64)frame >= sp && (u64)frame - sp < 0x10000; f++) {
                    const char *m = "?";
                    u64 o = frame[1];
                    nx2_where(frame[1], &m, &o);
                    nx2_log("[call]   called from %s+%x (frame at %x)\n", m, o, (u64)frame);
                    if (frame[0] <= (u64)frame) break;
                    frame = (const u64 *)frame[0];
                }
            }
            if (functions[k].fn == (void *)command_targets && lo == 0x15c174 && !strcmp(lm, "main") && look_ok(sp + 184, 8) &&
                *(const u64 *)(sp + 184) - (lr - lo) == 0x1d6e18)
                look_after_targets(lr - lo, sp);
            return functions[k].fn;
        }
        if (everyone) {
            static volatile int everyone_left = 30000;
            if (__atomic_fetch_sub(&everyone_left, 1, __ATOMIC_RELAXED) > 0) {
                const char *lm = "?";
                u64 lo = lr;
                nx2_where(lr, &lm, &lo);
                nx2_log("[call] %s (%x, %x, %x), from %s+%x, sp %x, thread %x\n", functions[k].name, a0, a1, a2, lm, lo, sp, me >> 12 & 0xFFFF);
            }
            return functions[k].fn;
        }
        static u8 kind[640];  // (1: said; 2: not)
        if (!kind[k]) {
            const char *n = functions[k].name;
            static const char *const quiet[] = {"nvnCommandBuffer", "nvnBufferBuilder", "nvnTextureBuilder", "nvnSamplerBuilder", "nvnBufferGetAddress", "nvnBufferMap", "nvnSync",
                                                "nvnQueue", "nvnWindow", "nvnDeviceGetInteger", "nvnTextureView", "nvnMemoryPoolBuilder", "nvnVertexStreamState", "nvnVertexAttribState",
                                                "nvnTextureGet", "nvnTextureWriteTexels", "nvnBlendState", "nvnColorState", "nvnPolygonState", "nvnDepthStencilState",
                                                "nvnDeviceGetTextureHandle", "nvnChannelMaskState", "nvnMultisampleState", "nvnDeviceGetTexelBufferHandle"};
            kind[k] = 1;
            for (u32 q = 0; q < sizeof quiet / sizeof *quiet; q++)
                if (!strncmp(n, quiet[q], strlen(quiet[q]))) kind[k] = 2;
        }
        static u16 times[640];  // (each function its first 4000 times: one made for every picture doesn't use up the others' lines)
        if (kind[k] == 1 && times[k] < 4000 && ++times[k])
            nx2_log("[call] %s (%x, %x, %x), thread %x\n", functions[k].name, a0, a1, a2, (u64)armGetTls() >> 12 & 0xFFFF);
    }
    return functions[k].fn;
}
extern void *const nx2_nvn_slots[640];
__asm__(".text\n.altmacro\n.macro NX2_NVN_SLOT k\nnx2_nvn_slot_\\k:\n"
        "    stp x29, x30, [sp, #-176]!\n    mov x29, sp\n    stp x0, x1, [sp, #16]\n    stp x2, x3, [sp, #32]\n    stp x4, x5, [sp, #48]\n"
        "    stp x6, x7, [sp, #64]\n    str x8, [sp, #80]\n    stp d0, d1, [sp, #96]\n    stp d2, d3, [sp, #112]\n    stp d4, d5, [sp, #128]\n"
        "    stp d6, d7, [sp, #144]\n    mov x4, x30\n    add x5, sp, #176\n    mov x3, x2\n    mov x2, x1\n    mov x1, x0\n    mov w0, #\\k\n    bl nx2_nvn_called\n    mov x16, x0\n"
        "    ldp x0, x1, [sp, #16]\n    ldp x2, x3, [sp, #32]\n    ldp x4, x5, [sp, #48]\n    ldp x6, x7, [sp, #64]\n    ldr x8, [sp, #80]\n"
        "    ldp d0, d1, [sp, #96]\n    ldp d2, d3, [sp, #112]\n    ldp d4, d5, [sp, #128]\n    ldp d6, d7, [sp, #144]\n"
        "    ldp x29, x30, [sp], #176\n    br x16\n.endm\n.set nx2_i, 0\n.rept 640\n    NX2_NVN_SLOT %nx2_i\n    .set nx2_i, nx2_i + 1\n.endr\n"
        ".macro NX2_NVN_ROW k\n    .quad nx2_nvn_slot_\\k\n.endm\n.section .data.rel.ro\n.balign 8\n.global nx2_nvn_slots\nnx2_nvn_slots:\n"
        ".set nx2_i, 0\n.rept 640\n    NX2_NVN_ROW %nx2_i\n    .set nx2_i, nx2_i + 1\n.endr\n.noaltmacro\n.text\n");
static void *api_wrapped(const char *name, void *fn) {
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
    extern void *nx2_api_wrap(const char *name, const char *module, void *real);
    return nx2_api_wrap(name, "nvn", fn);
#else
    return (void)name, fn;
#endif
}
u32 nx2_nvn_absent(u32 k, const char **name, u32 *calls) {
    if (k >= absent_count || k >= 400 || !absent_name[k]) return 0;
    *name = absent_name[k], *calls = absent_calls[k];
    return 1;
}
static void *get_proc(void *device, const char *name) {
    (void)device;
    for (u32 k = 0; k < sizeof functions / sizeof *functions; k++)
        if (!strcmp(functions[k].name, name)) return api_wrapped(functions[k].name, NX2_SWITCH1_CODE && k < 640 ? nx2_nvn_slots[k] : functions[k].fn);
    for (u32 k = 0; k < absent_count && k < 400; k++)
        if (!strcmp(absent_name[k], name)) return api_wrapped(absent_name[k], absent_fn[k]);
    const u32 k = __atomic_fetch_add(&absent_count, 1, __ATOMIC_RELAXED);
    if (k >= 400) return zero;
    absent_name[k] = name;  // (the game's own text, which stays where it is)
    return api_wrapped(name, absent_fn[k]);
}
static void *bootstrap(const char *name) {
    SAY(4, "[nvn] the game asks NVN's loader for %s: the port's own NVN, over the host's OpenGL\n", name);
    return get_proc(NULL, name);
}

// A list run on a stack of the port's own. The host's OpenGL runs on the stack of whichever of the game's threads submits, and
// A game's "Presentation Thread" has 16 KB: the game ended, with an error of the system's, the moment the first
// translated shader was to be compiled there (a Switch 2, 2026-11-23; the cause is taken to be that stack, which the compiler of
// shaders overruns: not seen, a Switch 2 hands the port no faults). 4 MB, one list at a time.
void nx2_on_stack(const u64 *c, u32 count, void (*fn)(const u64 *, u32), void *top);
__asm__(".text\n.global nx2_on_stack\n.type nx2_on_stack, %function\nnx2_on_stack:\n"
        "    stp x29, x30, [sp, #-32]!\n    mov x29, sp\n    str x19, [sp, #16]\n    mov x19, sp\n    mov sp, x3\n    blr x2\n"
        "    mov sp, x19\n    ldr x19, [sp, #16]\n    ldp x29, x30, [sp], #32\n    ret\n");
static void h_run_roomy(const u64 *c, u32 count) {
    // (101: the call has come; 102: its first and last words can be read; 103: on the stack of its own next; 104: it came back)
    const int long_ = step_on > 0 && count > 2000;
    if (long_) step_put(submit_serial, count, 0, 0, 0, 101), step_long = 1;
    if (long_) step_put(submit_serial, c[0] & 63, (u32)(c[count - 1] & 63), 0, 0, 102);
    static u8 *stack;
    static int inside;
    enum { ROOM = 4 << 20 };
    if (!stack) {
        stack = malloc(ROOM);
        nx2_log("[nvn] the stack lists are run on: %u MB of the port's%s\n", (u64)(ROOM >> 20), stack ? "" : " (not to be had: the thread's own)");
    }
    if (!stack || __atomic_exchange_n(&inside, 1, __ATOMIC_ACQUIRE)) {  // (none, or one is being run on it: the thread's own stack)
        h_run(c, count);
        return;
    }
    if (long_) step_put(submit_serial, (u64)(size_t)stack >> 12, 0, 0, 0, 103);
    nx2_on_stack(c, count, h_run, stack + ROOM - 64);
    if (long_) {
        step_put(submit_serial, count, 0, 0, 0, 104);
        extern volatile int nx2_slices;
        nx2_slices = try_slices;  // ("slices" in <folder>/try; from the first long list's end on: one thread at a time, loader.c)
    }
    __atomic_store_n(&inside, 0, __ATOMIC_RELEASE);
}

// The three large rooms, once, before the game is handed anything of this file. 0 when the heap has no room for them.
static int nvn_rooms(void) {
    static int state;
    if (state) return state > 0;
    arena = calloc(ARENA, sizeof *arena), store = calloc(STORE, sizeof *store), lists = calloc(LISTS, sizeof *lists);
    programs = calloc(PROGRAMS, sizeof *programs);
    state = arena && store && lists && programs ? 1 : -1;
    nx2_log("[nvn] the rooms for command words and kept lists (%u MB): %s\n",
            ((u64)ARENA * sizeof *arena + (u64)STORE * sizeof *store + (u64)LISTS * sizeof *lists + (u64)PROGRAMS * sizeof *programs) >> 20, state > 0 ? "made" : "NO MEMORY FOR THEM: the game's graphics are not replaced");
    return state > 0;
}

void *nx2_nvn_override(const char *name) {
    // (a game whose graphics are Eden's keeps its SDK's own NVN: nothing of it is the port's; eden.c)
    {
        extern int nx2_eden_on;
        extern void nx2_eden_look(void);
        nx2_eden_look();
        if (nx2_eden_on) return NULL;
    }
    if (!nvn_rooms()) return NULL;
    if (!host_start) {
        host_start = (void (*)(int, int))nx2_through_host(h_start);
        host_unknown = (void (*)(Program *))nx2_through_host(h_unknown);
        if (!nx2_vulkan) {
            extern int nx2_host_locks;
            nx2_host_locks = 1;
        }
        host_run = (void (*)(const u64 *, u32))nx2_through_host(h_run_roomy);
    }
    if (!strcmp(name, "nvnBootstrapLoader")) return bootstrap;
    if (!strcmp(name, "glslcCompile")) {
        real_compile = (u8 (*)(u8 *))nx2_symbol("glslcCompile");
        return compile_watched;
    }
    return NULL;
}
#endif
