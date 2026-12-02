// Memory for images: blocks of 64 MB, each cut into stretches (part of glvk.c). A driver gives out some four thousand pieces of memory and no more,
// and a game has more textures than that.
#define HEAP_BLOCK (64u << 20)
#define HEAPS 128u
static struct {
    VkDeviceMemory memory;
    u32 type, nfree, room, live;
    struct {
        u32 at, size;
    } *free;
} heaps[HEAPS];
static u32 nheaps, heap_alone;
static u64 heap_bytes;
// the memory, and where in it; *which: 1 + the block (0: a piece of its own)
static VkResult heap_take(const VkMemoryRequirements *req, u32 type, VkDeviceMemory *memory, u32 *at, u32 *size, u32 *which) {
    *which = 0, *at = 0, *size = 0;
    if (req->size > HEAP_BLOCK / 4) {
        const VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req->size, .memoryTypeIndex = type};
        const VkResult r = vkAllocateMemory(device, &mai, NULL, memory);
        if (r >= 0) heap_alone++, heap_bytes += req->size;
        return r;
    }
    const u32 want = (u32)((req->size + 4095) & ~4095ull), align = req->alignment > 4096 ? (u32)req->alignment : 4096;
    for (u32 h = 0; h <= nheaps; h++) {
        if (h == nheaps) {
            if (nheaps == HEAPS) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
            const VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = HEAP_BLOCK, .memoryTypeIndex = type};
            const VkResult r = vkAllocateMemory(device, &mai, NULL, &heaps[h].memory);
            if (r < 0) return r;
            heaps[h].room = 64, heaps[h].free = malloc(64 * sizeof *heaps[h].free), heaps[h].type = type, heaps[h].nfree = 1, heaps[h].live = 0;
            heaps[h].free[0].at = 0, heaps[h].free[0].size = HEAP_BLOCK;
            nheaps++, heap_bytes += HEAP_BLOCK;
        }
        if (heaps[h].type != type) continue;
        for (u32 k = 0; k < heaps[h].nfree; k++) {
            const u32 from = heaps[h].free[k].at, all = heaps[h].free[k].size, begin = (from + align - 1) / align * align;
            if (begin < from || begin - from > all || all - (begin - from) < want) continue;
            const u32 before = begin - from, after = all - before - want;
            if (before && after && heaps[h].nfree == heaps[h].room) {
                heaps[h].room *= 2;
                heaps[h].free = realloc(heaps[h].free, heaps[h].room * sizeof *heaps[h].free);
            }
            if (before) {
                heaps[h].free[k].size = before;
                if (after) heaps[h].free[heaps[h].nfree].at = begin + want, heaps[h].free[heaps[h].nfree++].size = after;
            } else if (after) heaps[h].free[k].at = begin + want, heaps[h].free[k].size = after;
            else heaps[h].free[k] = heaps[h].free[--heaps[h].nfree];
            heaps[h].live++;
            *memory = heaps[h].memory, *at = begin, *size = want, *which = h + 1;
            return VK_SUCCESS;
        }
    }
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}
static void heap_give(u32 which, u32 at, u32 size) {
    if (!which || which > nheaps) return;
    __typeof__(heaps[0]) *h = &heaps[which - 1];
    for (u32 k = 0; k < h->nfree;) {  // (joined with what lies free beside it)
        if (h->free[k].at + h->free[k].size == at) at = h->free[k].at, size += h->free[k].size, h->free[k] = h->free[--h->nfree], k = 0;
        else if (at + size == h->free[k].at) size += h->free[k].size, h->free[k] = h->free[--h->nfree], k = 0;
        else k++;
    }
    if (h->nfree == h->room) h->room *= 2, h->free = realloc(h->free, h->room * sizeof *h->free);
    h->free[h->nfree].at = at, h->free[h->nfree++].size = size;
    h->live--;
}
