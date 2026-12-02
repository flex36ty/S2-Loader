// SPDX-License-Identifier: MIT
#ifdef NX2_BUILT_NUP
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>
#include "nuprom.h"
#include "nupseek.h"
#include "nupsettings.h"

enum { BLOCK_SIZE = 256 << 10, BLOCK_COUNT = 16, LARGE_BLOCK_COUNT = 96, WINDOW_SIZE = 8 << 20 };
enum { LARGE_RAW_COUNT = 4 };
#define READ_ERROR 0x2EE202

typedef struct {
    u64 at, age;
    u32 file, size;
    u8 *data;
} CacheBlock;

typedef struct {
    u8 *data;
    u64 at, age;
    u32 file;
    size_t size;
} RawBlock;

typedef struct {
    u64 packed_at, decoded_at, age;
    ZSTD_inBuffer buffer;
    ZSTD_DStream *decoder;
    void *workspace;
    u8 *input, *output;
    u32 file;
    bool busy;
} DecodeStream;

unsigned nx2_nup_stream_limit = 1;
static Nup *source;
static NupRomIndex index_data;
static NupRomSpan *spans;
static NupSeek **seek_indexes;
static u8 *tables;
static u8 first_input[BLOCK_SIZE] __attribute__((aligned(0x1000)));
static u8 scratch[BLOCK_SIZE + 1] __attribute__((aligned(0x1000)));
static CacheBlock blocks[LARGE_BLOCK_COUNT];
static unsigned block_count, stream_count, raw_count, parallel_decodes;
static DecodeStream streams[NUP_STREAMS_MAX];
static RawBlock raw[LARGE_RAW_COUNT];
static u8 *block_data, *raw_data;
static u64 cache_clock, stream_clock, raw_clock;
static unsigned decoding;
static u32 cache_lock, stream_lock, raw_lock, sd_lock;

static void lock(u32 *value) {
    while (__atomic_exchange_n(value, 1, __ATOMIC_ACQUIRE)) svcSleepThread(50000);
}

static void unlock(u32 *value) {
    __atomic_store_n(value, 0, __ATOMIC_RELEASE);
}

static bool read_sd(u64 at, void *output, size_t size) {
    lock(&sd_lock);
    const bool ok = nup_read_bytes(source, at, output, size);
    unlock(&sd_lock);
    return ok;
}

static bool open_decode_stream(size_t bytes) {
    DecodeStream *stream = &streams[stream_count];
    stream->workspace = malloc(bytes);
    stream->decoder = stream->workspace ? ZSTD_initStaticDStream(stream->workspace, bytes) : NULL;
    if (stream->decoder && !ZSTD_isError(ZSTD_DCtx_setMaxWindowSize(stream->decoder, WINDOW_SIZE))) {
        stream->input = stream_count ? memalign(0x1000, BLOCK_SIZE) : first_input;
        stream->output = stream->input ? malloc(BLOCK_SIZE + 1) : NULL;
        if (stream->output) {
            stream_count++;
            return true;
        }
        if (stream_count) free(stream->input);
    }
    free(stream->workspace);
    return false;
}

static bool open_decode_cache(unsigned requested) {
    const size_t bytes = ZSTD_estimateDStreamSize(WINDOW_SIZE);
    if (ZSTD_isError(bytes) || !open_decode_stream(bytes)) return false;
    block_count = nx2_nup_stream_limit > 1 ? LARGE_BLOCK_COUNT : BLOCK_COUNT;
    block_data = malloc(block_count * (BLOCK_SIZE + 1));
    if (!block_data && block_count > BLOCK_COUNT) {
        block_count = BLOCK_COUNT;
        block_data = malloc(block_count * (BLOCK_SIZE + 1));
    }
    if (!block_data) {
        free(streams[0].output);
        free(streams[0].workspace);
        stream_count = 0;
        return false;
    }
    for (unsigned i = 0; i < block_count; i++) blocks[i].data = block_data + i * (BLOCK_SIZE + 1);
    unsigned target = requested > NX2_ROM_LARGE_STREAMS ? requested : NX2_ROM_LARGE_STREAMS;
    if (target > nx2_nup_stream_limit) target = nx2_nup_stream_limit;
    while (stream_count < target && open_decode_stream(bytes)) {}
    parallel_decodes = requested < stream_count ? requested : stream_count;
    return true;
}

static void open_raw_cache(void) {
    raw[0].data = scratch;
    raw_count = 1;
    if (nx2_nup_stream_limit > 1) raw_data = memalign(0x1000, LARGE_RAW_COUNT * BLOCK_SIZE);
    if (raw_data) {
        raw_count = LARGE_RAW_COUNT;
        for (unsigned i = 0; i < raw_count; i++) raw[i].data = raw_data + i * BLOCK_SIZE;
    }
}

bool nup_rom_open(const char *path, const char *index, u64 title_id, s64 *size) {
    if (nup_open(path, &source)) {
        nx2_log("[rom] cannot open NUP %s\n", path);
        return false;
    }
    FILE *f = fopen(index, "rb");
    NupRomIndex *h = &index_data;
    bool ok = f && fread(h, sizeof *h, 1, f) == 1 && h->magic == NX2_ROM_INDEX_MAGIC &&
              !memcmp(h->digest, source->digest, sizeof h->digest) &&
              h->count && h->count <= NX2_ROM_MAX_FILES && h->tables_at >= NX2_ROM_DATA_START &&
              h->size > h->tables_at && h->size <= INT64_MAX && h->size - h->tables_at <= NX2_ROM_MAX_TABLES &&
              h->header[0] == 0x50 && h->header[1] == h->tables_at && h->header[9] == NX2_ROM_DATA_START;
    bool compressed = false;
    if (ok) {
        const size_t table_size = h->size - h->tables_at;
        spans = malloc(h->count * sizeof *spans);
        tables = malloc(table_size);
        ok = spans && tables && fread(spans, sizeof *spans, h->count, f) == h->count &&
             fread(tables, 1, table_size, f) == table_size && fgetc(f) == EOF && !ferror(f);
        u64 previous_end = NX2_ROM_DATA_START;
        for (u32 i = 0; ok && i < h->count; i++) {
            const NupRomSpan *s = &spans[i];
            NupFile entry;
            ok = s->at >= previous_end && s->at <= h->tables_at && s->size <= h->tables_at - s->at &&
                 nup_file_info(source, s->file, &entry) && entry.size == s->size;
            if (ok) {
                previous_end = s->at + s->size;
                if (entry.codec && entry.size >= NUP_SEEK_MIN_SIZE) {
                    if (!seek_indexes) seek_indexes = calloc(h->count, sizeof *seek_indexes);
                    if (seek_indexes) seek_indexes[i] = nup_seek_open(source, s->file, nx2_home());
                }
                compressed |= entry.codec && nup_seek_needs_stream(seek_indexes ? seek_indexes[i] : NULL);
            }
        }
    }
    if (f) fclose(f);
    const unsigned requested = ok && compressed ? nup_parallel_load(title_id) : NUP_PARALLEL_DEFAULT;
    if (ok && compressed) ok = open_decode_cache(requested);
    if (!ok) {
        nx2_log("[rom] invalid NUP index or unavailable read buffers: %s\n", index);
        if (seek_indexes) {
            for (u32 i = 0; i < h->count; i++) nup_seek_close(seek_indexes[i]);
            free(seek_indexes);
            seek_indexes = NULL;
        }
        free(tables);
        free(spans);
        nup_close(source);
        source = NULL;
        return false;
    }
    open_raw_cache();
    *size = h->size;
    nx2_log("[rom] NUP-backed RomFS: %s (%u files, %u MB virtual image)\n", path, (u64)h->count, h->size >> 20);
    if (source->part_size) nx2_log("[rom] reading split NUP in %u parts\n", (u64)source->extra_parts + 1);
    nx2_log("[rom] %u MiB decoded cache, %u Zstd streams, %u raw read buffers\n",
            (u64)block_count * BLOCK_SIZE >> 20, (u64)stream_count, (u64)raw_count);
    if (stream_count) nx2_log("[rom] parallel loading requested %u, using %u concurrent compressed reads, one SD request at a time\n",
                              (u64)requested, (u64)parallel_decodes);
    return true;
}

static DecodeStream *take_stream(u32 file) {
    lock(&stream_lock);
    if (decoding >= parallel_decodes) {
        unlock(&stream_lock);
        return NULL;
    }
    DecodeStream *stream = NULL;
    for (unsigned i = 0; i < stream_count; i++) {
        DecodeStream *candidate = &streams[i];
        if ((candidate->age || candidate->busy) && candidate->file == file) {
            stream = candidate->busy ? NULL : candidate;
            break;
        }
        if (!candidate->busy && (!stream || candidate->age < stream->age)) stream = candidate;
    }
    if (stream) {
        if (stream->file != file) stream->age = 0;
        stream->file = file;
        stream->busy = true;
        decoding++;
    }
    unlock(&stream_lock);
    return stream;
}

static void release_stream(DecodeStream *stream, bool valid) {
    lock(&stream_lock);
    stream->age = valid ? ++stream_clock : 0;
    stream->busy = false;
    decoding--;
    unlock(&stream_lock);
}

static CacheBlock *cache_slot(u32 file, u64 at) {
    CacheBlock *oldest = &blocks[0];
    for (unsigned i = 0; i < block_count; i++) {
        CacheBlock *block = &blocks[i];
        if (block->age && block->file == file && block->at == at) return block;
        if (block->age < oldest->age) oldest = block;
    }
    return oldest;
}

static void copy_block(const u8 *data, size_t size, size_t skip, u8 *out, size_t *take) {
    if (*take > size - skip) *take = size - skip;
    memcpy(out, data + skip, *take);
}

static bool read_cached(u32 file, u64 at, size_t skip, u8 *out, size_t *take) {
    lock(&cache_lock);
    CacheBlock *block = cache_slot(file, at);
    const bool hit = block->age && block->file == file && block->at == at;
    if (hit) {
        block->age = ++cache_clock;
        copy_block(block->data, block->size, skip, out, take);
    }
    unlock(&cache_lock);
    return hit;
}

static bool decode_block(DecodeStream *stream, const NupFile *entry, u64 at, size_t skip, u8 *dest, size_t *length) {
    if (!stream->age || stream->decoded_at > at) {
        if (ZSTD_isError(ZSTD_DCtx_reset(stream->decoder, ZSTD_reset_session_only))) return false;
        stream->packed_at = stream->decoded_at = 0;
        stream->buffer = (ZSTD_inBuffer){stream->input, 0, 0};
    }
    const unsigned lookback = block_count > BLOCK_COUNT ? 8 : 2;
    while (stream->decoded_at <= at) {
        const u64 left = entry->size - stream->decoded_at;
        const u32 want = left < BLOCK_SIZE ? (u32)left : BLOCK_SIZE;
        const bool last = left <= BLOCK_SIZE;
        ZSTD_outBuffer out = {stream->output, want + last, 0};
        size_t remaining = 1;
        do {
            if (stream->buffer.pos == stream->buffer.size && stream->packed_at < entry->packed) {
                const u64 pending = entry->packed - stream->packed_at;
                const size_t take = pending < BLOCK_SIZE ? (size_t)pending : BLOCK_SIZE;
                if (!read_sd(entry->offset + stream->packed_at, stream->input, take)) return false;
                stream->packed_at += take;
                stream->buffer = (ZSTD_inBuffer){stream->input, take, 0};
            }
            const size_t before_in = stream->buffer.pos, before_out = out.pos;
            remaining = ZSTD_decompressStream(stream->decoder, &out, &stream->buffer);
            if (ZSTD_isError(remaining) || out.pos > want ||
                (before_in == stream->buffer.pos && before_out == out.pos)) return false;
        } while (out.pos < want || (last && remaining));
        if (last && (stream->packed_at != entry->packed || stream->buffer.pos != stream->buffer.size)) return false;
        // Publish nearby blocks only after decoding them. Other files can decode while this one reads the SD.
        if (at - stream->decoded_at <= (u64)lookback * BLOCK_SIZE) {
            lock(&cache_lock);
            CacheBlock *block = cache_slot(stream->file, stream->decoded_at);
            memcpy(block->data, stream->output, want);
            block->at = stream->decoded_at;
            block->file = stream->file;
            block->size = want;
            block->age = ++cache_clock;
            unlock(&cache_lock);
        }
        if (stream->decoded_at == at) copy_block(stream->output, want, skip, dest, length);
        stream->decoded_at += want;
    }
    return true;
}

static bool read_compressed(u32 file, const NupFile *entry, u64 offset, u8 *out, size_t *take) {
    const u64 at = offset & ~(u64)(BLOCK_SIZE - 1);
    const size_t skip = offset - at;
    DecodeStream *stream;
    while (!read_cached(file, at, skip, out, take)) {
        stream = take_stream(file);
        if (stream) {
            if (read_cached(file, at, skip, out, take)) {
                release_stream(stream, stream->age != 0);
                return true;
            }
            const bool ok = decode_block(stream, entry, at, skip, out, take);
            release_stream(stream, ok);
            if (!ok) nx2_log("[rom] could not decompress NUP file %u at %x\n", (u64)file, at);
            return ok;
        }
        svcSleepThread(50000);
    }
    return true;
}

static bool raw_contains(const RawBlock *block, u32 file, u64 at) {
    return block->file == file && at >= block->at && at - block->at < block->size;
}

static bool read_raw(u32 file, const NupFile *entry, u64 at, u8 *out, size_t *take) {
    RawBlock *block = &raw[0];
    for (unsigned i = 0; i < raw_count; i++) {
        if (raw_contains(&raw[i], file, at)) {
            block = &raw[i];
            break;
        }
        if (raw[i].age < block->age) block = &raw[i];
    }
    if (!raw_contains(block, file, at)) {
        // Use the aligned bounce buffer for IPC. Small sequential reads can share one SD request.
        const u64 remaining = entry->size - at;
        const size_t ahead = raw_count > 1 ? 64 << 10 : 16 << 10;
        size_t size = remaining < ahead ? (size_t)remaining : ahead;
        if (size < *take) size = *take;
        block->size = 0;
        block->age = 0;
        if (!read_sd(entry->offset + at, block->data, size)) {
            if (size == *take || !read_sd(entry->offset + at, block->data, *take)) return false;
            size = *take;
        }
        block->file = file;
        block->at = at;
        block->size = size;
    }
    block->age = ++raw_clock;
    const size_t skip = at - block->at;
    copy_block(block->data, block->size, skip, out, take);
    return true;
}

static bool read_payload(const NupRomSpan *s, u64 at, u8 *out, u64 length) {
    NupFile entry;
    if (!nup_file_info(source, s->file, &entry)) return false;
    const NupSeek *seek = seek_indexes ? seek_indexes[s - spans] : NULL;
    while (length) {
        size_t take = length < BLOCK_SIZE ? (size_t)length : BLOCK_SIZE;
        if (!entry.codec) {
            lock(&raw_lock);
            const bool ok = read_raw(s->file, &entry, at, out, &take);
            unlock(&raw_lock);
            if (!ok) return false;
        } else if (seek) {
            lock(&raw_lock);
            if (raw[0].data == scratch) raw[0].size = 0;
            lock(&sd_lock);
            const NupSeekResult rc = nup_seek_read(seek, source, at, out, &take, scratch, BLOCK_SIZE);
            unlock(&sd_lock);
            unlock(&raw_lock);
            if (rc == NUP_SEEK_ERROR ||
                (rc == NUP_SEEK_USE_STREAM && !read_compressed(s->file, &entry, at, out, &take))) return false;
        } else if (!read_compressed(s->file, &entry, at, out, &take)) return false;
        at += take;
        out += take;
        length -= take;
    }
    return true;
}

u32 nup_rom_read(u64 at, void *output, u64 length, u64 *got) {
    *got = 0;
    const NupRomIndex *h = &index_data;
    u8 *out = output;
    if (!source || at > h->size || length > h->size - at) return READ_ERROR;
    while (length) {
        u64 take = length;
        if (at < NX2_ROM_DATA_START) {
            if (take > NX2_ROM_DATA_START - at) take = NX2_ROM_DATA_START - at;
            memcpy(out, (const u8 *)h->header + at, take);
        } else if (at >= h->tables_at) {
            memcpy(out, tables + at - h->tables_at, take);
        } else {
            u32 low = 0, high = h->count;
            while (low < high) {
                const u32 mid = low + (high - low) / 2;
                if (spans[mid].at + spans[mid].size <= at) low = mid + 1;
                else high = mid;
            }
            const NupRomSpan *s = low < h->count ? &spans[low] : NULL;
            if (s && s->at <= at) {
                if (take > s->at + s->size - at) take = s->at + s->size - at;
                if (!read_payload(s, at - s->at, out, take)) return READ_ERROR;
            } else {
                const u64 next = s ? s->at : h->tables_at;
                if (take > next - at) take = next - at;
                memset(out, 0, take);
            }
        }
        out += take;
        at += take;
        *got += take;
        length -= take;
    }
    return 0;
}
#endif
