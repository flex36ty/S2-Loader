// SPDX-License-Identifier: MIT
#if defined(NX2_LAUNCHER) || defined(NX2_BUILT_NUP)
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>
#include "nupseek.h"

#define SEEK_MAGIC 0x314b534e
#define SEEK_CACHE (1ull << 63)
#define SEEK_REPEAT (1ull << 62)
#define SEEK_STREAM (SEEK_CACHE | SEEK_REPEAT)
#define SEEK_OFFSET_MASK (SEEK_REPEAT - 1)
enum { SEEK_MAX_BLOCKS = 2 << 20, SEEK_CACHE_LIMIT = 384 << 20, SEEK_INPUT_SIZE = 2 << 20 };

typedef struct {
    u64 table_at, plain_size, packed_size;
    u32 magic, file, count, stream_blocks;
    u8 digest[32];
} SeekHeader;

typedef struct {
    u64 end;     // Exclusive end of this block in the decompressed file.
    u64 source;  // NUP payload offset, decoded-cache offset, repeated byte, or stream marker.
} SeekBlock;

static void seek_path(char *path, const char *folder, u32 file) {
    snprintf(path, FS_MAX_PATH, "%s/nup-seek-%u.bin", folder, file);
}

static bool seek_header(const Nup *n, u32 file, const NupFile *entry, const SeekHeader *h, u64 size) {
    return h->magic == SEEK_MAGIC && h->file == file && !memcmp(h->digest, n->digest, sizeof h->digest) &&
           h->plain_size == entry->size && h->packed_size == entry->packed &&
           h->count && h->count <= SEEK_MAX_BLOCKS && h->table_at >= sizeof *h &&
           h->table_at <= sizeof *h + SEEK_CACHE_LIMIT && h->table_at <= size &&
           size - h->table_at == (u64)h->count * sizeof(SeekBlock);
}

#ifdef NX2_LAUNCHER
typedef struct {
    const Nup *nup;
    const NupFile *entry;
    u8 *buffer;
    u64 at;
    size_t used, available;
} SeekInput;

static bool take_bytes(SeekInput *input, u8 *out, size_t left) {
    while (left) {
        if (input->used == input->available) {
            const u64 remaining = input->entry->packed - input->at;
            input->available = remaining < SEEK_INPUT_SIZE ? (size_t)remaining : SEEK_INPUT_SIZE;
            if (!input->available ||
                !nup_read_bytes(input->nup, input->entry->offset + input->at, input->buffer, input->available))
                return false;
            input->used = 0;
        }
        size_t take = input->available - input->used;
        if (take > left) take = left;
        memcpy(out, input->buffer + input->used, take);
        input->used += take;
        input->at += take;
        out += take;
        left -= take;
    }
    return true;
}

static bool feed_block(ZSTD_DStream *decoder, const void *bytes, size_t size, u8 *decoded, size_t *plain, size_t *next) {
    ZSTD_inBuffer in = {bytes, size, 0};
    ZSTD_outBuffer out = {decoded, ZSTD_BLOCKSIZE_MAX, 0};
    while (in.pos < in.size) {
        const size_t pos = in.pos, written = out.pos;
        *next = ZSTD_decompressStream(decoder, &out, &in);
        if (ZSTD_isError(*next) || (pos == in.pos && written == out.pos)) return false;
    }
    *plain = out.pos;
    return true;
}

static bool index_blocks(const Nup *n, const NupFile *entry, FILE *out, SeekHeader *h,
                         Nx2BuildProgress progress, void *context) {
    SeekInput input = {.nup = n, .entry = entry, .buffer = memalign(0x1000, SEEK_INPUT_SIZE)};
    u8 *encoded = malloc(ZSTD_BLOCKSIZE_MAX + 3), *decoded = malloc(ZSTD_BLOCKSIZE_MAX);
    ZSTD_DStream *decoder = ZSTD_createDStream();
    u32 capacity = 4096;
    SeekBlock *blocks = malloc(capacity * sizeof *blocks);
    u64 plain_at = 0, cached_at = sizeof *h, next_update = 0;
    bool ok = input.buffer && encoded && decoded && decoder && blocks &&
              !ZSTD_isError(ZSTD_DCtx_setMaxWindowSize(decoder, 8 << 20)) &&
              fwrite(h, sizeof *h, 1, out) == 1;
    while (ok && input.at < entry->packed) {
        u8 header[ZSTD_FRAMEHEADERSIZE_MAX];
        size_t head_size = 5, next = 0, plain = 0;
        ZSTD_frameHeader frame;
        ok = take_bytes(&input, header, head_size);
        while (ok && (next = ZSTD_getFrameHeader(&frame, header, head_size)) != 0) {
            if (ZSTD_isError(next) || next <= head_size || next > sizeof header) {
                ok = false;
                break;
            }
            ok = take_bytes(&input, header + head_size, next - head_size);
            head_size = next;
        }
        if (!ok || frame.frameType != ZSTD_frame || frame.dictID ||
            !feed_block(decoder, header, head_size, decoded, &plain, &next) || plain) {
            ok = false;
            break;
        }
        bool last = false;
        while (ok && !last) {
            if (input.at >= next_update) {
                progress(context, "Preparing compressed archive index", input.at, entry->packed);
                next_update = input.at + (32 << 20);
            }
            if (!take_bytes(&input, encoded, 3)) { ok = false; break; }
            const u32 bits = (u32)encoded[0] | (u32)encoded[1] << 8 | (u32)encoded[2] << 16;
            const u32 type = (bits >> 1) & 3, block_size = bits >> 3;
            const size_t stored = type == 1 ? 1 : block_size;
            const u64 raw_at = input.at;
            last = bits & 1;
            if (type == 3 || block_size > ZSTD_BLOCKSIZE_MAX ||
                !take_bytes(&input, encoded + 3, stored) ||
                !feed_block(decoder, encoded, stored + 3, decoded, &plain, &next) ||
                plain > entry->size - plain_at || (type < 2 && plain != block_size)) {
                ok = false;
                break;
            }
            if (!plain) continue;
            if (h->count == capacity) {
                if (capacity == SEEK_MAX_BLOCKS) { ok = false; break; }
                SeekBlock *grown = realloc(blocks, 2 * capacity * sizeof *blocks);
                if (!grown) { ok = false; break; }
                blocks = grown;
                capacity *= 2;
            }
            u64 source = raw_at;
            if (type == 1) source = SEEK_REPEAT | encoded[3];
            if (type == 2) {
                if (plain <= sizeof *h + SEEK_CACHE_LIMIT - cached_at) {
                    if (fwrite(decoded, 1, plain, out) != plain) { ok = false; break; }
                    source = SEEK_CACHE | cached_at;
                    cached_at += plain;
                } else {
                    source = SEEK_STREAM;
                    h->stream_blocks++;
                }
            }
            plain_at += plain;
            blocks[h->count++] = (SeekBlock){plain_at, source};
        }
        if (ok && frame.checksumFlag)
            ok = take_bytes(&input, encoded, 4) && feed_block(decoder, encoded, 4, decoded, &plain, &next) && !plain;
        if (ok && next) ok = false;
    }
    h->table_at = cached_at;
    ok = ok && plain_at == entry->size && h->count &&
         fwrite(blocks, sizeof *blocks, h->count, out) == h->count &&
         fseeko(out, 0, SEEK_SET) == 0 && fwrite(h, sizeof *h, 1, out) == 1;
    free(blocks);
    ZSTD_freeDStream(decoder);
    free(decoded);
    free(encoded);
    free(input.buffer);
    return ok;
}

u64 nup_seek_prepare(Nup *n, u32 file, const char *folder, Nx2BuildProgress progress, void *context) {
    NupFile entry;
    if (!nup_file_info(n, file, &entry) || !entry.codec || entry.size < NUP_SEEK_MIN_SIZE ||
        entry.packed > SEEK_OFFSET_MASK) return 0;
    char path[FS_MAX_PATH], temp[FS_MAX_PATH];
    seek_path(path, folder, file);
    const int length = snprintf(temp, sizeof temp, "%s.building", path);
    if (length < 0 || (size_t)length >= sizeof temp) return 0;
    SeekHeader h;
    FILE *f = fopen(path, "rb");
    if (f) {
        const bool valid = fread(&h, sizeof h, 1, f) == 1 && fseeko(f, 0, SEEK_END) == 0 &&
                           seek_header(n, file, &entry, &h, ftello(f));
        fclose(f);
        if (valid) return (u64)h.count * sizeof(SeekBlock);
    }

    f = fopen(temp, "wb");
    if (!f) return 0;
    h = (SeekHeader){.plain_size = entry.size, .packed_size = entry.packed, .magic = SEEK_MAGIC, .file = file};
    memcpy(h.digest, n->digest, sizeof h.digest);
    bool ok = index_blocks(n, &entry, f, &h, progress, context);
    if (fclose(f)) ok = false;
    if (ok && rename(temp, path)) {
        remove(path);  // A stale cache belongs to this generated port.
        ok = rename(temp, path) == 0;
    }
    if (!ok) {
        remove(temp);
        nx2_log("[build] NUP file %u could not use the bounded seek cache; using streaming reads\n", (u64)file);
        return 0;
    }
    nx2_log("[build] NUP file %u indexed: %u blocks, %u MiB of cached decoded blocks, %u streamed blocks\n",
            (u64)file, (u64)h.count, (h.table_at - sizeof h) >> 20, (u64)h.stream_blocks);
    return (u64)h.count * sizeof(SeekBlock);
}
#endif

#ifdef NX2_BUILT_NUP
struct NupSeek {
    FsFile file;
    u64 packed_at;
    u32 count, stream_blocks;
    SeekBlock blocks[];
};

NupSeek *nup_seek_open(const Nup *n, u32 file, const char *folder) {
    NupFile entry;
    if (!nup_file_info(n, file, &entry) || !entry.codec || entry.size < NUP_SEEK_MIN_SIZE) return NULL;
    char path[FS_MAX_PATH];
    seek_path(path, folder, file);
    FsFile cached;
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    if (!sd || R_FAILED(fsFsOpenFile(sd, path + 5, FsOpenMode_Read, &cached))) return NULL;
    SeekHeader h;
    s64 size = 0;
    u64 got = 0;
    NupSeek *seek = NULL;
    if (R_FAILED(fsFileGetSize(&cached, &size)) || size < (s64)sizeof h ||
        R_FAILED(fsFileRead(&cached, 0, &h, sizeof h, FsReadOption_None, &got)) || got != sizeof h ||
        !seek_header(n, file, &entry, &h, size)) goto fail;
    const size_t table_size = h.count * sizeof(SeekBlock);
    seek = malloc(sizeof *seek + table_size);
    if (!seek ||
        R_FAILED(fsFileRead(&cached, h.table_at, seek->blocks, table_size, FsReadOption_None, &got)) ||
        got != table_size) goto fail;
    u64 end = 0;
    u32 stream_blocks = 0;
    for (u32 i = 0; i < h.count; i++) {
        const SeekBlock *block = &seek->blocks[i];
        const u64 loc = block->source & SEEK_OFFSET_MASK, flag = block->source & ~SEEK_OFFSET_MASK;
        const u64 len = block->end - end;
        if (block->end <= end || len > ZSTD_BLOCKSIZE_MAX || block->end > entry.size) goto fail;
        if (flag == 0) {
            if (loc > entry.packed || len > entry.packed - loc) goto fail;
        } else if (flag == SEEK_CACHE) {
            if (loc < sizeof h || loc > h.table_at || len > h.table_at - loc) goto fail;
        } else if (flag == SEEK_REPEAT) {
            if (loc > 255) goto fail;
        } else if (flag == SEEK_STREAM && !loc) {
            stream_blocks++;
        } else goto fail;
        end = block->end;
    }
    if (end != entry.size || stream_blocks != h.stream_blocks) goto fail;
    seek->file = cached;
    seek->packed_at = entry.offset;
    seek->count = h.count;
    seek->stream_blocks = h.stream_blocks;
    nx2_log("[rom] NUP file %u: using direct seeks with %u indexed blocks\n", (u64)file, (u64)h.count);
    return seek;
fail:
    free(seek);
    fsFileClose(&cached);
    return NULL;
}

void nup_seek_close(NupSeek *seek) {
    if (!seek) return;
    fsFileClose(&seek->file);
    free(seek);
}

bool nup_seek_needs_stream(const NupSeek *seek) {
    return !seek || seek->stream_blocks != 0;
}

static u64 block_start(const NupSeek *seek, u32 i) {
    return i ? seek->blocks[i - 1].end : 0;
}

NupSeekResult nup_seek_read(const NupSeek *seek, const Nup *n, u64 offset, u8 *out,
                            size_t *size, u8 *scratch, size_t capacity) {
    u32 low = 0, high = seek->count;
    while (low < high) {
        const u32 mid = low + (high - low) / 2;
        if (seek->blocks[mid].end <= offset) low = mid + 1;
        else high = mid;
    }
    if (low == seek->count) return NUP_SEEK_ERROR;
    const SeekBlock *first = &seek->blocks[low];
    const u64 flag = first->source & ~SEEK_OFFSET_MASK;
    const u64 source = (first->source & SEEK_OFFSET_MASK) + offset - block_start(seek, low);
    const u64 request_end = offset + *size;
    if (flag == SEEK_REPEAT || flag == SEEK_STREAM) {
        if (*size > first->end - offset) *size = first->end - offset;
        if (flag == SEEK_STREAM) return NUP_SEEK_USE_STREAM;
        memset(out, first->source & 255, *size);
        return NUP_SEEK_OK;
    }

    // Raw blocks have a three-byte Zstandard header between them. Coalesce
    // adjacent blocks into one SD read, then copy around those headers.
    const u64 gap = flag == SEEK_CACHE ? 0 : 3;
    u32 last = low;
    u64 end = first->end, stored = end - offset;
    while (end < request_end && last + 1 < seek->count) {
        const SeekBlock *next = &seek->blocks[last + 1];
        if ((next->source & ~SEEK_OFFSET_MASK) != flag ||
            (next->source & SEEK_OFFSET_MASK) != source + stored + gap ||
            stored + gap + next->end - end > capacity) break;
        stored += gap + next->end - end;
        end = next->end;
        last++;
    }
    if (*size > end - offset) *size = end - offset;
    stored -= end - (offset + *size);
    if (stored > capacity) return NUP_SEEK_ERROR;
    if (flag == SEEK_CACHE) {
        u64 got = 0;
        if (R_FAILED(fsFileRead((FsFile *)&seek->file, source, scratch, stored, FsReadOption_None, &got)) ||
            got != stored) return NUP_SEEK_ERROR;
    } else if (!nup_read_bytes(n, seek->packed_at + source, scratch, stored)) {
        return NUP_SEEK_ERROR;
    }

    size_t copied = 0, at = 0;
    for (u32 i = low; copied < *size && i <= last; i++) {
        const u64 available = seek->blocks[i].end - offset - copied;
        const size_t take = available < *size - copied ? (size_t)available : *size - copied;
        memcpy(out + copied, scratch + at, take);
        copied += take;
        at += take + gap;
    }
    return copied == *size ? NUP_SEEK_OK : NUP_SEEK_ERROR;
}
#endif
#endif
