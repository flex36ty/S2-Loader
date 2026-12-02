// Programs and pipelines made beside the drawing, and kept on the card (part of glvk.c). Each takes the recompiler some milliseconds and the driver
// tens the first time; a list of them, with the shaders' own code, is kept in <name>.vko, and at the next start they are all made again from it on
// threads of their own while the game begins. A draw that can wait for a picture (glvk_may_wait) is left out until its pipeline is there; one that
// may be drawn once and kept, or everything before the game has got going, waits for it.
enum { W_NONE, W_QUEUED, W_BUILDING, W_READY, W_FAILED };
typedef struct OwnProg {
    u64 key[2];
    u8 *copy[2];  // (the shaders' code, the port's own copy: the game may let its own go)
    u32 size[2], constants[2];
    SpvProg *spv;
    SpvTold told;
    int state, busy, kept;
} OwnProg;
#define OWNS 32768u
static OwnProg *owns[OWNS];
#define PIPES 32768u
static struct {
    PipeKey key;
    VkPipeline pipeline;
    VkPipelineLayout layout;
    OwnProg *own;
    int state;
} pipes[PIPES];
#define WORKS 65536u
static u32 works[WORKS];
static u32 works_in, works_out;
static int works_busy, table_busy, file_busy, work_threads, draw_may_wait;
static u32 npipes, nowns, work_waited, work_left, work_inline, work_loaded_programs, work_loaded_pipes;
static char own_path[80];
static FILE *own_file;
static void spin_take(int *l) {
    while (__atomic_exchange_n(l, 1, __ATOMIC_ACQUIRE)) svcSleepThread(10000);
}
static void spin_give(int *l) { __atomic_store_n(l, 0, __ATOMIC_RELEASE); }
static void work_put(u32 item) {
    spin_take(&works_busy);
    if (works_in - works_out < WORKS) works[works_in++ % WORKS] = item;
    spin_give(&works_busy);
}
static int work_take(u32 *item) {
    spin_take(&works_busy);
    const int have = works_in != works_out;
    if (have) *item = works[works_out++ % WORKS];
    spin_give(&works_busy);
    return have;
}
static u32 record_sum(const void *from, u32 size) {
    u32 h = 0x811C9DC5u;
    for (u32 k = 0; k < size; k++) h = (h ^ ((const u8 *)from)[k]) * 0x01000193u;
    return h;
}
// (a record: what it is, how many bytes, their sum, the bytes)
static void record_write(u32 kind, const void *a, u32 na, const void *b, u32 nb, const void *c, u32 nc) {
    if (!own_path[0]) return;
    spin_take(&file_busy);
    if (!own_file) own_file = fopen(own_path, "ab");
    if (own_file) {
        const u32 head[4] = {0x314F584Eu /* NXO1 */, kind, na + nb + nc, record_sum(a, na) ^ record_sum(b, nb) * 3u ^ record_sum(c, nc) * 5u};
        fwrite(head, 4, 4, own_file), fwrite(a, 1, na, own_file);
        if (nb) fwrite(b, 1, nb, own_file);
        if (nc) fwrite(c, 1, nc, own_file);
        fflush(own_file);
    }
    spin_give(&file_busy);
}
// the program's place, made if it isn't there (its code copied)
static OwnProg *own_for(const u64 key[2], const u8 *const raw[2], const u32 size[2], const u32 constants[2], int *made) {
    const u32 h = (u32)((key[0] * 0x9E3779B97F4A7C15ull ^ key[1] * 0xC2B2AE3D27D4EB4Full) >> 40);
    for (u32 at = h % OWNS, tries = 0; tries < OWNS; tries++, at = (at + 1) % OWNS) {
        OwnProg *o = __atomic_load_n(&owns[at], __ATOMIC_ACQUIRE);
        if (o) {
            if (o->key[0] == key[0] && o->key[1] == key[1]) return o;
            continue;
        }
        if (!raw || nowns > OWNS - 64) return NULL;
        spin_take(&table_busy);
        if (owns[at]) {  // (another was put there meanwhile)
            spin_give(&table_busy);
            at = (at + OWNS - 1) % OWNS;
            continue;
        }
        o = calloc(1, sizeof *o);
        for (u32 k = 0; o && k < 2; k++) {
            o->key[k] = key[k], o->size[k] = size[k], o->constants[k] = constants[k];
            if (raw[k] && size[k]) {
                o->copy[k] = malloc(size[k] + 16);
                if (o->copy[k]) memcpy(o->copy[k], raw[k], size[k]), memset(o->copy[k] + size[k], 0, 16);
            }
        }
        if (o) o->state = W_QUEUED, nowns++, *made = 1, __atomic_store_n(&owns[at], o, __ATOMIC_RELEASE);
        spin_give(&table_busy);
        return o;
    }
    return NULL;
}
static int claim(int *state) {
    int was = W_QUEUED;
    return __atomic_compare_exchange_n(state, &was, W_BUILDING, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}
static void own_build(OwnProg *o) {
    if (!claim(&o->state)) return;
    const u8 *const raw[2] = {o->copy[0], o->copy[1]};
    o->spv = raw[0] ? spv_program(o->key, raw, o->size, o->constants, &o->told) : NULL;
    if (o->spv && !o->kept) {
        struct {
            u64 key[2];
            u32 size[2], constants[2];
        } row = {{o->key[0], o->key[1]}, {o->copy[0] ? o->size[0] : 0, o->copy[1] ? o->size[1] : 0}, {o->constants[0], o->constants[1]}};
        o->kept = 1, record_write(1, &row, sizeof row, o->copy[0], row.size[0], o->copy[1], row.size[1]);
    }
    __atomic_store_n(&o->state, o->spv ? W_READY : W_FAILED, __ATOMIC_RELEASE);
}
static int settled(const int *state) { return __atomic_load_n(state, __ATOMIC_ACQUIRE) >= W_READY; }
static void own_there(OwnProg *o) {
    own_build(o);
    while (!settled(&o->state)) svcSleepThread(100000);
}
static VkPipeline pipeline_make(VkPipelineLayout layout, const PipeKey *key, const SpvWay *way, const VkPipelineShaderStageCreateInfo *stages, u32 nstages);
static void pipe_build(u32 at, int keep) {
    if (!claim(&pipes[at].state)) return;
    OwnProg *const o = pipes[at].own;
    VkPipeline made = VK_NULL_HANDLE;
    own_there(o);
    if (o->state == W_READY) {
        const PipeKey *const key = &pipes[at].key;
        u32 flags = (u32)(key->depth_zero & 1) | (key->topology == VK_PRIMITIVE_TOPOLOGY_POINT_LIST ? 2u : 0) | (key->depth_zero & 2 ? 4u : 0);
        for (u32 k = 0; k < key->ncolor && k < 8; k++) {
            const u32 f = key->color[k];
            if (f == VK_FORMAT_R8_UINT || f == VK_FORMAT_R16_UINT || f == VK_FORMAT_R32_UINT || f == VK_FORMAT_R16G16_UINT || f == VK_FORMAT_R32G32_UINT || f == VK_FORMAT_R8G8B8A8_UINT || f == VK_FORMAT_R16G16B16A16_UINT || f == VK_FORMAT_R32G32B32A32_UINT) flags |= 256u << k;
            else if (f == VK_FORMAT_R16G16B16A16_SINT || f == VK_FORMAT_R32G32B32A32_SINT || f == VK_FORMAT_R32_SINT) flags |= 65536u << k;
        }
        spin_take(&o->busy);  // (its modules are made by one thread at a time)
        const SpvWay *const way = spv_way(o->spv, key->whole, flags);
        spin_give(&o->busy);
        if (way) made = pipeline_make(o->spv->layout, key, way, NULL, 0);
    }
    pipes[at].pipeline = made;
    if (made && keep) record_write(2, &pipes[at].key, sizeof pipes[at].key, NULL, 0, NULL, 0);
    __atomic_store_n(&pipes[at].state, made ? W_READY : W_FAILED, __ATOMIC_RELEASE);
}
// the pipeline's place: PIPES when there is no room
static u32 pipe_for(const PipeKey *key, OwnProg *o, int *made) {
    u64 h = 0xCBF29CE484222325ull;
    for (u32 k = 0; k < sizeof *key; k++) h = (h ^ ((const u8 *)key)[k]) * 0x100000001B3ull;
    for (u32 at = (u32)(h >> 20) % PIPES, tries = 0; tries < PIPES; tries++, at = (at + 1) % PIPES) {
        if (!__atomic_load_n(&pipes[at].state, __ATOMIC_ACQUIRE)) {
            if (npipes > PIPES - 64) return PIPES;
            spin_take(&table_busy);
            if (!pipes[at].state) {
                pipes[at].key = *key, pipes[at].own = o, npipes++, *made = 1;
                __atomic_store_n(&pipes[at].state, W_QUEUED, __ATOMIC_RELEASE);
                spin_give(&table_busy);
                return at;
            }
            spin_give(&table_busy);
        }
        if (!memcmp(&pipes[at].key, key, sizeof *key)) return at;
    }
    return PIPES;
}
static VkPipeline pipe_own(OwnProg *o, const PipeKey *key) {
    int fresh = 0;
    const u32 at = pipe_for(key, o, &fresh);
    if (at == PIPES) return VK_NULL_HANDLE;
    if (fresh && work_threads && draw_may_wait) work_put(0x80000000u | at);
    if (!settled(&pipes[at].state)) {
        if (draw_may_wait && work_threads) {
            work_left++;
            return VK_NULL_HANDLE;
        }
        const u64 from = armGetSystemTick();
        work_inline++;
        pipe_build(at, 1);
        while (!settled(&pipes[at].state)) svcSleepThread(50000);
        work_waited += (u32)(armTicksToNs(armGetSystemTick() - from) / 1000);
    }
    return pipes[at].pipeline;
}
static void store_write(void);
static void own_load(void) {
    FILE *f = fopen(own_path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    const long all = ftell(f);
    fseek(f, 0, SEEK_SET);
    u8 *data = all > 0 ? malloc((size_t)all) : NULL;
    const int whole = data && fread(data, 1, (size_t)all, f) == (size_t)all;
    fclose(f);
    size_t at = 0;
    while (whole && at + 16 <= (size_t)all) {
        u32 head[4];
        memcpy(head, data + at, 16);
        if (head[0] != 0x314F584Eu || head[2] > (size_t)all - at - 16) break;
        const u8 *p = data + at + 16;
        if (head[1] == 1 && head[2] >= 32) {
            u64 key[2];
            u32 size[2], constants[2];
            memcpy(key, p, 16), memcpy(size, p + 16, 8), memcpy(constants, p + 24, 8);
            if ((u64)size[0] + size[1] + 32 != head[2] || (record_sum(p, 32) ^ record_sum(p + 32, size[0]) * 3u ^ record_sum(p + 32 + size[0], size[1]) * 5u) != head[3]) break;
            const u8 *const raw[2] = {size[0] ? p + 32 : NULL, size[1] ? p + 32 + size[0] : NULL};
            int made = 0;
            spin_take(&file_busy), spin_give(&file_busy);
            OwnProg *o = own_for(key, raw, size, constants, &made);
            if (o && made) o->kept = 1, work_loaded_programs++;
        } else if (head[1] == 2 && head[2] == sizeof(PipeKey)) {
            PipeKey key;
            memcpy(&key, p, sizeof key);
            if ((record_sum(p, head[2]) ^ record_sum(p, 0) * 3u ^ record_sum(p, 0) * 5u) != head[3]) break;
            const u64 two[2] = {key.vs, key.fs};
            int made = 0;
            OwnProg *o = own_for(two, NULL, NULL, NULL, &made);
            const u32 k = o ? pipe_for(&key, o, &made) : PIPES;
            if (k != PIPES && made) work_put(0xC0000000u | k), work_loaded_pipes++;
        }
        at += 16 + head[2];
    }
    if (whole && at < (size_t)all) {  // (cut short by the last run's end: what is whole is written anew, so that what comes after it can be read)
        spin_take(&file_busy);
        if (!own_file && (f = fopen(own_path, "wb"))) fwrite(data, 1, at, f), fclose(f);
        spin_give(&file_busy);
        nx2_log("[vk] the list of programs was cut short at byte %u of %u: kept up to there\n", (u64)at, (u64)all);
    }
    free(data);
    nx2_log("[vk] from the card: %u programs of the game's own and %u pipelines, to be made again beside the game\n", (u64)work_loaded_programs, (u64)work_loaded_pipes);
}
static void work_thread(void *which) {
    u32 quiet = 0, saved = 0, done = 0;
    if (!which) own_load();
    for (;;) {
        u32 item;
        if (!work_take(&item)) {
            svcSleepThread(2000000);
            // (the driver's store goes to the card when nothing has been made for five seconds, by this thread and not the one that draws)
            if (!which && ++quiet == 2500 && saved != npipes) saved = npipes, store_write();
            continue;
        }
        quiet = 0;
        pipe_build(item & 0x3FFFFFFFu, !(item >> 30 & 1));
        if (!which && ++done % 200 == 0) nx2_log("[vk] %u pipelines known, %u waiting to be made\n", (u64)npipes, (u64)(works_in - works_out));
    }
}
static void work_start(const char *pack) {
    static Thread threads[2];
    const size_t n = strlen(pack);
    if (n >= 5 && n + 1 <= sizeof own_path) memcpy(own_path, pack, n + 1), memcpy(own_path + n - 3, "vko", 3);
    for (u32 k = 0; k < 2; k++) {
        // (cores 4 and 3: not the game's three, and not the one that draws; after whatever else is there)
        Result rc = threadCreate(&threads[k], work_thread, (void *)(size_t)k, NULL, 4u << 20, 0x2E, k ? 3 : 4);
        if (R_FAILED(rc)) rc = threadCreate(&threads[k], work_thread, (void *)(size_t)k, NULL, 4u << 20, 0x2E, -2);
        if (R_SUCCEEDED(rc)) rc = threadStart(&threads[k]);
        if (R_FAILED(rc)) break;
        work_threads++;
    }
    nx2_log("[vk] programs are made beside the drawing by %u threads\n", (u64)work_threads);
}
