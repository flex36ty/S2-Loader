// The game's own memory given to the GPU as it is, steps of compute on it, and what tells when the GPU is done (part of glvk.c, and of a PC's test,
// build/vkdirect/t_direct.c, which declares what this needs before it: device, cmd, frames and the rest).
//
// A Switch game hands NVN memory of its own and the GPU reads and writes it there. Vulkan can do the same here (VK_EXT_external_memory_host): each
// pool of the game's is one buffer of Vulkan's over the game's memory, nothing of it is copied or looked over for changes, and what a step writes
// is where the game looks for it. So the game's own fences have to be the GPU's: each list of the game's is handed over as it ends, with a number,
// and a fence is passed when the GPU has come to it.

// ---------------------------------------------------------------- when the GPU is done
static VkSemaphore timeline;
static u64 given_out, seen_done;  // (the last number handed over; the last the GPU is known to have come to)
static void timeline_make(void) {
    const VkSemaphoreTypeCreateInfo ti = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
    const VkSemaphoreCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &ti};
    CHECK("the counter of what the GPU has done", vkCreateSemaphore(device, &si, NULL, &timeline));
}
int glvk_done(u64 number) {
    if (number <= __atomic_load_n(&seen_done, __ATOMIC_RELAXED)) return 1;
    u64 now = 0;
    if (!timeline || vkGetSemaphoreCounterValue(device, timeline, &now) < 0) return 0;
    __atomic_store_n(&seen_done, now, __ATOMIC_RELAXED);
    return number <= now;
}
int glvk_wait(u64 number, u64 ns) {
    if (glvk_done(number)) return 1;
    const VkSemaphoreWaitInfo wi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &timeline, .pValues = &number};
    return vkWaitSemaphores(device, &wi, ns) == VK_SUCCESS;
}
u64 glvk_given(void) { return __atomic_load_n(&given_out, __ATOMIC_ACQUIRE); }

// ---------------------------------------------------------------- the game's memory
#define IMPORTS 4096u
static struct {
    u64 from, to;
    VkBuffer buffer;
    VkDeviceMemory memory;
    u32 name, failed, used;
} imports[IMPORTS];
void glvk_cache_lines(u64 from, u64 size);
void glvk_cache_done(void);
void glvk_back_look(void);
static u32 nimports, import_align = 4096, import_last;
static PFN_vkGetMemoryHostPointerPropertiesEXT host_pointer_of;
static int import_here;
static void import_start(void) {
    VkPhysicalDeviceExternalMemoryHostPropertiesEXT h = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 p = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &h};
    vkGetPhysicalDeviceProperties2(physical, &p);
    import_align = h.minImportedHostPointerAlignment >= 4096 && h.minImportedHostPointerAlignment <= (1u << 21) ? (u32)h.minImportedHostPointerAlignment : 4096;
    host_pointer_of = (PFN_vkGetMemoryHostPointerPropertiesEXT)vkGetDeviceProcAddr(device, "vkGetMemoryHostPointerPropertiesEXT");
    import_here = host_pointer_of != NULL;
}
// The game's memory is the CPU's cached memory, and the GPU doesn't look into that cache (the driver has it as memory that isn't coherent). So what
// the CPU wrote is put out of its cache before the GPU reads it, and what the GPU wrote is taken out of it before the CPU does. NVN's own rules say
// when: memory the game has cached (its pool's flag 4) it flushes and invalidates itself; memory it has uncached (2) is as it is at once, so here it
// is put out as it is handed to the GPU, a page at a time and each page once for each time commands are handed over; memory the CPU has no access
// to (1) is the GPU's alone.
static u32 cache_epoch = 1;
static u64 cache_pages, cache_passed;
static u64 cache_had[32768];
static void cache_out(u64 a, u64 size) {
    u64 page = a >> 12;
    const u64 last = (a + size - 1) >> 12;
    int any = 0;
    for (; size && page <= last; page++) {
        const u64 mark = page << 20 | (cache_epoch & 0xFFFFF);
        u64 *const had = &cache_had[(page * 0x9E3779B97F4A7C15ull) >> 49];
        if (*had == mark) {
            cache_passed++;
            continue;
        }
        *had = mark, any = 1, cache_pages++;
        glvk_cache_lines(page << 12, 4096);
    }
    if (any) glvk_cache_done();
}
// (memory the GPU has been told to write: taken out of the CPU's cache once it has, before the game is told)
static struct {
    u64 from, size, number;
} cache_back[1024];
static u32 cache_back_in, cache_back_out;
void glvk_back(u64 from, u64 size) {
    if (!size || size > (512u << 20)) return;
    for (u32 k = cache_back_in; k != cache_back_out && cache_back_in - k < 16; k--)  // (the same stretch over and over)
        if (cache_back[(k - 1) % 1024].from == from && cache_back[(k - 1) % 1024].size == size && cache_back[(k - 1) % 1024].number == given_out + 1) return;
    if (cache_back_in - cache_back_out >= 1024) {  // (more at once than there is room for: all of them now, and none is left out)
        glvk_wait(cache_back[cache_back_out % 1024].number, 1000000000ull);
        glvk_back_look();
        if (cache_back_in - cache_back_out >= 1024) cache_back_out++;
    }
    cache_back[cache_back_in % 1024].from = from, cache_back[cache_back_in % 1024].size = size, cache_back[cache_back_in % 1024].number = given_out + 1;
    cache_back_in++;
    glvk_cache_lines(from, size), glvk_cache_done();  // (nothing of the CPU's is left to be written over it later)
}
void glvk_back_look(void) {
    int any = 0;
    while (cache_back_out != cache_back_in && glvk_done(cache_back[cache_back_out % 1024].number)) {
        glvk_cache_lines(cache_back[cache_back_out % 1024].from, cache_back[cache_back_out % 1024].size);
        cache_back_out++, any = 1;
    }
    if (any) glvk_cache_done();
}
static u32 imports_gone;
static void import_drop(u32 k);
static u32 import_make(u64 from, u64 to) {
    if (nimports >= IMPORTS - 400) {  // (the driver has 4096 pieces of memory at most: those unused for four seconds are given up)
        static u32 looked;
        if (looked != serial) {
            looked = serial;
            for (u32 j = nimports; j-- > 0;)
                if (serial - imports[j].used > 240) import_drop(j), imports_gone++;
            SAY(12, "[vk] stretches of the game's memory long unused are given up: %u so far, %u left\n", (u64)imports_gone, (u64)nimports);
        }
    }
    if (nimports >= IMPORTS) return IMPORTS;
    const u32 k = nimports++;
    imports[k].from = from & ~(u64)(import_align - 1), imports[k].to = (to + import_align - 1) & ~(u64)(import_align - 1);
    imports[k].failed = 1, imports[k].name = 0, imports[k].used = serial;
    const u64 size = imports[k].to - imports[k].from;
    VkMemoryHostPointerPropertiesEXT hp = {.sType = VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
    VkResult r = host_pointer_of(device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, (void *)(size_t)imports[k].from, &hp);
    if (r >= 0 && hp.memoryTypeBits && size < (1ull << 32)) {
        const VkExternalMemoryBufferCreateInfo ei = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT};
        const VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .pNext = &ei, .size = size, .usage = every_use | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT};
        r = vkCreateBuffer(device, &bi, NULL, &imports[k].buffer);
        VkMemoryRequirements req = {0};
        if (r >= 0) vkGetBufferMemoryRequirements(device, imports[k].buffer, &req);
        const VkImportMemoryHostPointerInfoEXT ii = {.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT, .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
                                                     .pHostPointer = (void *)(size_t)imports[k].from};
        u32 type = 0;
        while (type < 32 && !(hp.memoryTypeBits & req.memoryTypeBits & (1u << type))) type++;
        const VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &ii, .allocationSize = size, .memoryTypeIndex = type};
        if (r >= 0) r = type < 32 ? vkAllocateMemory(device, &ai, NULL, &imports[k].memory) : VK_ERROR_FORMAT_NOT_SUPPORTED;
        if (r >= 0) r = vkBindBufferMemory(device, imports[k].buffer, imports[k].memory, 0);
        if (r >= 0) {
            vk_glGenBuffers(1, &imports[k].name);
            if (imports[k].name) bufs[imports[k].name].own = imports[k].buffer, bufs[imports[k].name].size = (u32)size, imports[k].failed = 0;
            glvk_cache_lines(imports[k].from, size), glvk_cache_done();  // (what the game had put there before)
        }
    }
    static u32 told, bytes;
    bytes += imports[k].failed ? 0 : (u32)(size >> 10);
    if (told++ < 40) nx2_log("[vk] the game's memory at %p, %u KB: %s (%d, %x; %u KB so far)\n", imports[k].from, size >> 10, imports[k].failed ? "the GPU CAN'T have it as it is" : "the GPU has it as it is", (s64)r, (u64)hp.memoryTypeBits, (u64)bytes);
    return k;
}
// Which of OpenGL's buffers is this place of the game's memory, and where in it: 0 when the GPU can't have it as it is. (pool_from and pool_to: the
// pool of the game's it lies in, which is taken as a whole.)
u32 glvk_direct(const void *at, u64 size, u64 pool_from, u64 pool_to, u32 *offset) {
    const u64 a = (u64)(size_t)at;
    if (!import_here || !size) return 0;
    static u16 hints[4096];
    u16 *const hint = &hints[(a >> 12) * 0x9E3779B97F4A7C15ull >> 52];
    u32 k = import_last;
    if (k >= nimports || imports[k].from > a || a + size > imports[k].to) k = *hint;
    if (k >= nimports || imports[k].from > a || a + size > imports[k].to) {
        for (k = 0; k < nimports; k++)
            if (imports[k].to && imports[k].from <= a && a + size <= imports[k].to) break;
        if (k == nimports) {
            if (pool_from > a || a + size > pool_to) return 0;
            k = import_make(pool_from, pool_to);
            if (k >= IMPORTS) return 0;
        }
    }
    import_last = k, *hint = (u16)k, imports[k].used = serial;
    if (imports[k].failed) return 0;
    *offset = (u32)(a - imports[k].from);
    return imports[k].name;
}
static void commands_flush(void);
u32 glvk_storage_align(void) { return spv_host.ssbo_alignment ? spv_host.ssbo_alignment : 16; }
static void import_drop(u32 k) {
    if (imports[k].name) bufs[imports[k].name].own = VK_NULL_HANDLE, bufs[imports[k].name].used = 0;
    if (imports[k].buffer) vkDestroyBuffer(device, imports[k].buffer, NULL);
    if (imports[k].memory) vkFreeMemory(device, imports[k].memory, NULL);
    for (u32 j = cache_back_out; j != cache_back_in; j++)  // (it may be no memory of the game's any more: nothing of it is touched later)
        if (cache_back[j % 1024].from < imports[k].to && imports[k].from < cache_back[j % 1024].from + cache_back[j % 1024].size) cache_back[j % 1024].size = 0;
    imports[k] = imports[--nimports];
    memset(&imports[nimports], 0, sizeof imports[0]);
    import_last = 0;
}
// (the game ends a pool: the GPU is done with it first, and it is the game's alone again)
void glvk_direct_gone(u64 from, u64 to) {
    int waited = 0;
    for (u32 k = 0; k < nimports; k++) {
        if (!imports[k].to || imports[k].from >= to || from >= imports[k].to) continue;
        if (!waited && !imports[k].failed && serial - imports[k].used <= FRAMES + 1) waited = 1, commands_flush(), vkDeviceWaitIdle(device), glvk_back_look();
        import_drop(k);
        k--;
    }
}

void glvk_list(void) { cache_epoch++; }  // (another list of the game's: what it wrote for this one it may have written since the last)
void glvk_out(const void *at, u64 size) { cache_out((u64)(size_t)at, size); }
// ---------------------------------------------------------------- what comes before what
static int anything;
static u32 wrote_memory;  // (something recorded may have written memory that what comes next reads)
static void memory_barrier(void) {
    rendering_end();
    const VkMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &b, 0, NULL, 0, NULL);
    wrote_memory = 0;
}
static void memory_settled(void) {
    if (wrote_memory) memory_barrier();
}
// bytes from one place of the game's memory to another, or a word over a stretch of it, in the commands' order: 0 when it isn't the GPU's to do
int glvk_copy(u32 from, u32 from_at, u32 to, u32 to_at, u64 size) {
    if (!from || !to || !bufs[from].own || !bufs[to].own || (from == to && from_at < to_at + size && to_at < from_at + size)) return 0;
    rendering_end(), memory_barrier();
    const VkBufferCopy c = {from_at, to_at, size};
    vkCmdCopyBuffer(cmd, bufs[from].own, bufs[to].own, 1, &c);
    anything = wrote_memory = 1;
    return 1;
}
// (bytes of the list's own, into memory the GPU writes too)
int glvk_update(u32 to, u32 to_at, u64 size, const void *from) {
    if (!to || !bufs[to].own || (to_at & 3) || (size & 3) || !size || size > 65536) return 0;
    rendering_end(), memory_barrier();
    vkCmdUpdateBuffer(cmd, bufs[to].own, to_at, size, from);
    anything = wrote_memory = 1;
    return 1;
}
int glvk_fill(u32 to, u32 to_at, u64 size, u32 word) {
    if (!to || !bufs[to].own || (to_at & 3) || (size & 3)) return 0;
    rendering_end(), memory_barrier();
    vkCmdFillBuffer(cmd, bufs[to].own, to_at, size, word);
    anything = wrote_memory = 1;
    return 1;
}

// ---------------------------------------------------------------- the driver's own numbers, and sets given out
// (Bank 0 of a shader's constants is the console's driver's: it puts there where a draw's vertices and instances begin, from which the shader works
// its numbers out, the recompiled one too. A piece for each pair of them that is met in a picture.)
#define SMALL_ROOM (16u << 20)
#define SMALL_EACH 2048u
static struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    u8 *at;
    u32 used;
    VkDescriptorPool pool;
    u32 sets;
} small[FRAMES];
static struct {
    u32 first, instance, at, serial;
} small_had[256];
static void small_start(void) {
    for (u32 k = 0; k < FRAMES; k++) {
        const VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = SMALL_ROOM, .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        CHECK("a buffer of the driver's numbers", vkCreateBuffer(device, &bi, NULL, &small[k].buffer));
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(device, small[k].buffer, &req);
        const VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                                         .memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
        void *at = NULL;
        CHECK("its memory", vkAllocateMemory(device, &ai, NULL, &small[k].memory));
        vkBindBufferMemory(device, small[k].buffer, small[k].memory, 0);
        vkMapMemory(device, small[k].memory, 0, SMALL_ROOM, 0, &at);
        small[k].at = at;
        const VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4096}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2048}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8192}};
        const VkDescriptorPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 512, .poolSizeCount = 3, .pPoolSizes = sizes};
        CHECK("sets of descriptors", vkCreateDescriptorPool(device, &pi, NULL, &small[k].pool));
    }
}
static void small_turn(void) {  // (a picture is begun: what was given out at this turn is free again)
    small[frame].used = 0, small[frame].sets = 0;
    vkResetDescriptorPool(device, small[frame].pool, 0);
}
static int bank0_at(u32 first, u32 instance, VkDescriptorBufferInfo *to) {
    const u32 h = (first * 0x9E3779B1u ^ instance * 0x85EBCA6Bu) >> 24;
    if (small_had[h].serial != serial || small_had[h].first != first || small_had[h].instance != instance) {
        if (small[frame].used + SMALL_EACH > SMALL_ROOM) return 0;
        u8 *at = small[frame].at + small[frame].used;
        const float points = 2047.0f;  // (the largest point: a shader that says how large its points are takes no more than this)
        memset(at, 0, SMALL_EACH);
        memcpy(at + 0x610, &points, 4);
        memcpy(at + 0x640, &first, 4), memcpy(at + 0x644, &instance, 4);
        small_had[h].first = first, small_had[h].instance = instance, small_had[h].serial = serial, small_had[h].at = small[frame].used;
        small[frame].used += SMALL_EACH;
    }
    *to = (VkDescriptorBufferInfo){small[frame].buffer, small_had[h].at, SMALL_EACH};
    return 1;
}
// (the same, of a draw whose numbers the GPU itself has written: they are put there by it, as it comes to them)
static int bank0_from(u32 name, u32 name_at, VkDescriptorBufferInfo *to) {
    if (small[frame].used + SMALL_EACH > SMALL_ROOM || !bufs[name].own) return 0;
    const float points = 2047.0f;
    u8 *at = small[frame].at + small[frame].used;
    memset(at, 0, SMALL_EACH), memcpy(at + 0x610, &points, 4);
    rendering_end(), memory_barrier();
    const VkBufferCopy c = {name_at, small[frame].used + 0x640, 8};
    vkCmdCopyBuffer(cmd, bufs[name].own, small[frame].buffer, 1, &c);
    anything = wrote_memory = 1;
    *to = (VkDescriptorBufferInfo){small[frame].buffer, small[frame].used, SMALL_EACH};
    small[frame].used += SMALL_EACH;
    return 1;
}
// (any other numbers of so many bytes)
static int small_put(const void *from, u32 size, u32 room, VkDescriptorBufferInfo *to) {
    const u32 take = (room + 255) & ~255u;
    if (small[frame].used + take > SMALL_ROOM) return 0;
    u8 *at = small[frame].at + small[frame].used;
    memcpy(at, from, size), memset(at + size, 0, take - size);
    *to = (VkDescriptorBufferInfo){small[frame].buffer, small[frame].used, room};
    small[frame].used += take;
    return 1;
}
// what a program reads, said to the GPU: beside the commands, or in a set of its own where it is more than can be said so
static int things_said(VkPipelineBindPoint point, const SpvProg *p, u32 n, VkWriteDescriptorSet *writes) {
    if (!n) return 1;
    if (p->pushed) {
        push_descriptors(cmd, point, p->layout, 0, n, writes);
        return 1;
    }
    VkDescriptorSet set;
    const VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = small[frame].pool, .descriptorSetCount = 1, .pSetLayouts = p->layouts};
    if (vkAllocateDescriptorSets(device, &ai, &set) < 0) {
        SAY(8, "[vk] there are no more sets of descriptors for this picture (%u were given)\n", (u64)small[frame].sets);
        return 0;
    }
    small[frame].sets++;
    for (u32 k = 0; k < n; k++) writes[k].dstSet = set;
    vkUpdateDescriptorSets(device, n, writes, 0, NULL);
    vkCmdBindDescriptorSets(cmd, point, p->layout, 0, 1, &set, 0, NULL);
    return 1;
}

// ---------------------------------------------------------------- steps of compute
typedef struct {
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
} StepTold;
// (a storage's slot from 32 on: the game's uniform block of that number less 32. A step's hardware has eight banks and no more, so a block from the
// fifth on is read by its address, which the driver leaves from 0x260 of its own constants: the same 16 bytes each, beside the storage's from 0x310.)
typedef struct {
    SpvProg *p;
    VkPipeline pipeline;
    u64 key;
    StepTold told;
} Step;
#define STEPS 1024u
static Step steps[STEPS];
static u32 nsteps;
static struct {
    u32 name, at, size;
    const void *small;
    u32 small_size;
} step_block[18], step_storage[16];
static struct {
    u32 tex, samp;
} step_unit[16];
// The step's program, by its shader: 0 when it can't be made.
u32 glvk_step(u64 key, const u8 *raw, u32 size, u32 constants, u32 start, const u32 numbers[5], StepTold *told) {
    Nx2SpirvOut out;
    memset(&out, 0, sizeof out);
    memset(told, 0, sizeof *told);
    for (u32 k = 1; k <= nsteps; k++)
        if (steps[k].p && steps[k].key == key) {
            *told = steps[k].told;
            return k;
        }
    if (nsteps + 1 >= STEPS) return 0;
    const Nx2SpirvIn in = {.data = raw, .size = size, .constants = constants, .texture_bank = 2, .compute = numbers, .start = start};
    Nx2SpirvState s;
    memset(&s, 0, sizeof s);
    s.topology = 3;
    SpvProg *p = calloc(1, sizeof *p);
    if (!p) return 0;
    if (nx2_spirv_make(&in, 1, &s, &spv_host, &out)) SPV_NO("[vk] the step's shader %llx can't be made into Vulkan's: %s\n", (unsigned long long)key, out.why);
    VkDescriptorSetLayoutBinding b[SPV_ROOM];
    for (u32 k = 0; k < out.things; k++) {
        const Nx2SpirvThing *t = &out.thing[k];
        for (u32 j = 0; j < t->count; j++) {
            if (p->things >= SPV_ROOM) SPV_NO("[vk] the step's shader %llx reads more than %u things\n", (unsigned long long)key, SPV_ROOM);
            SpvThing x = {.kind = t->kind, .stage = 2, .binding = t->binding + j, .size = t->b};
            if (t->kind == NX2_SPIRV_BLOCK) {
                if (t->a + j >= 18) SPV_NO("[vk] the step's shader %llx reads bank %u\n", (unsigned long long)key, t->a + j);
                x.at = (u8)(t->a + j), told->block[told->blocks < 18 ? told->blocks++ : 17] = x.at;
            } else if (t->kind == NX2_SPIRV_STORAGE) {
                const u32 where = t->b + j * 16;
                if (told->storages >= 16) SPV_NO("[vk] the step's shader %llx has more than sixteen storage buffers\n", (unsigned long long)key);
                x.at = (u8)told->storages;
                told->storage[told->storages].written = (u8)t->c, told->storage[told->storages].offset = (u16)where;
                told->storage[told->storages].slot = (s8)(t->a == 0 && where >= 0x310 && where < 0x410 && !((where - 0x310) & 15) ? (int)(where - 0x310) >> 4
                                                              : t->a == 0 && where >= 0x260 && where < 0x2F0 && !(where & 15) ? 32 + ((int)(where - 0x210) >> 4) : -1);
                told->storages++;
            } else if (t->kind == NX2_SPIRV_TEXTURE && t->count == 1) {
                const u32 word = t->b / 4, u = told->units;
                if (u >= 16) SPV_NO("[vk] the step's shader %llx reads more than sixteen textures\n", (unsigned long long)key);
                told->unit[u].gl_kind = spv_kind(t->c), told->unit[u].sampler = 255;
                if (t->a >= 3) told->unit[u].bank = (u8)(t->a - 2), told->unit[u].at = t->b;
                else if (word >= 90) told->unit[u].index = (u8)(41 + (word - 90) / 2);
                else if (word >= 8) told->unit[u].index = (u8)((word - 8) / 2);
                x.at = (u8)u, told->units++;
            } else {
                SPV_NO("[vk] the step's shader %llx has a thing of kind %u, which there is no place for yet\n", (unsigned long long)key, t->kind);
            }
            b[p->things] = (VkDescriptorSetLayoutBinding){x.binding, x.kind == NX2_SPIRV_BLOCK ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : x.kind == NX2_SPIRV_STORAGE ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                          1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
            p->thing[p->things++] = x;
        }
    }
    p->pushed = p->things <= SPV_PUSHED;
    const VkDescriptorSetLayoutCreateInfo si = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .flags = p->pushed ? VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR : 0, .bindingCount = p->things, .pBindings = b};
    const VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = p->layouts};
    const VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = (size_t)out.stage[0].count * 4, .pCode = out.stage[0].words};
    VkShaderModule module = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkResult r = vkCreateDescriptorSetLayout(device, &si, NULL, &p->layouts[0]);
    if (r >= 0) r = vkCreatePipelineLayout(device, &li, NULL, &p->layout);
    if (r >= 0) r = vkCreateShaderModule(device, &mi, NULL, &module);
    const VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = p->layout,
                                            .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"}};
    if (r >= 0) r = vkCreateComputePipelines(device, pipeline_cache, 1, &ci, NULL, &pipeline);
    if (module) vkDestroyShaderModule(device, module, NULL);
    nx2_spirv_free(&out);
    if (r < 0) SPV_NO("[vk] the step's shader %llx isn't made: %d\n", (unsigned long long)key, (int)r);
    steps[++nsteps].p = p, steps[nsteps].pipeline = pipeline, steps[nsteps].key = key, steps[nsteps].told = *told;
    return nsteps;
no:
    nx2_spirv_free(&out);
    if (p->layout) vkDestroyPipelineLayout(device, p->layout, NULL);
    if (p->layouts[0]) vkDestroyDescriptorSetLayout(device, p->layouts[0], NULL);
    free(p);
    return 0;
}
void glvk_step_block(u32 bank, u32 name, u32 at, u32 size) {
    if (bank < 18) step_block[bank].name = name, step_block[bank].at = at, step_block[bank].size = size, step_block[bank].small = NULL;
}
void glvk_step_numbers(u32 bank, const void *from, u32 size) {  // (copied as the step is recorded)
    if (bank < 18) step_block[bank].name = 0, step_block[bank].small = from, step_block[bank].small_size = size;
}
void glvk_step_storage(u32 k, u32 name, u32 at, u32 size) {
    if (k < 16) step_storage[k].name = name, step_storage[k].at = at, step_storage[k].size = size;
}
void glvk_step_unit(u32 k, u32 tex, u32 samp) {
    if (k < 16) step_unit[k].tex = tex, step_unit[k].samp = samp;
}
// 1: the step is recorded
int glvk_step_run(u32 id, u32 gx, u32 gy, u32 gz, u32 indirect, u32 indirect_at) {
    if (!id || id > nsteps) return 0;
    const Step *s = &steps[id];
    static const u8 nothing[256];
    VkWriteDescriptorSet writes[SPV_ROOM];
    VkDescriptorBufferInfo ranges[SPV_ROOM];
    VkDescriptorImageInfo images[16];
    u32 n = 0;
    rendering_end();
    for (u32 j = 0; j < s->p->things; j++) {
        const SpvThing *x = &s->p->thing[j];
        writes[n] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = x->binding, .descriptorCount = 1};
        if (x->kind == NX2_SPIRV_TEXTURE) {
            if (!step_image(step_unit[x->at].tex, step_unit[x->at].samp, &images[x->at])) return 0;
            writes[n].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, writes[n].pImageInfo = &images[x->at];
        } else {
            const int block = x->kind == NX2_SPIRV_BLOCK;
            writes[n].descriptorType = block ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, writes[n].pBufferInfo = &ranges[n];
            const u32 name = block ? step_block[x->at].name : step_storage[x->at].name, at = block ? step_block[x->at].at : step_storage[x->at].at, size = block ? step_block[x->at].size : step_storage[x->at].size;
            VkDeviceSize base = 0;
            const VkBuffer buffer = name ? buffer_read(name, at + size, &base) : VK_NULL_HANDLE;
            if (buffer) ranges[n] = (VkDescriptorBufferInfo){buffer, base + at, block && size > 65536 ? 65536 : size};
            else if (block && step_block[x->at].small) {
                const u32 have = step_block[x->at].small_size < 65536 ? step_block[x->at].small_size : 65536, room = x->size && x->size < 65536 ? x->size : 65536;
                if (!small_put(step_block[x->at].small, have < room ? have : room, room, &ranges[n])) return 0;
                if (x->at == 0 && room >= 0x20C && indirect && bufs[indirect].own) {  // (how many groups there are: where the GPU finds them, it puts them too)
                    memory_barrier();
                    const VkBufferCopy c = {indirect_at, ranges[n].offset + 0x200, 12};
                    vkCmdCopyBuffer(cmd, bufs[indirect].own, ranges[n].buffer, 1, &c);
                    anything = wrote_memory = 1;
                }
            } else if (block) {
                if (!small_put(nothing, sizeof nothing, x->size && x->size < 65536 ? x->size : 65536, &ranges[n])) return 0;
            } else {
                VkDeviceSize none = 0;
                ranges[n] = (VkDescriptorBufferInfo){zeros_buffer(&none), none, 64};
            }
        }
        n++;
    }
    memory_barrier();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s->pipeline);
    if (!things_said(VK_PIPELINE_BIND_POINT_COMPUTE, s->p, n, writes)) return 0;
    if (indirect && bufs[indirect].own) vkCmdDispatchIndirect(cmd, bufs[indirect].own, indirect_at);
    else vkCmdDispatch(cmd, gx, gy, gz);
    anything = wrote_memory = 1;
    return 1;
}
