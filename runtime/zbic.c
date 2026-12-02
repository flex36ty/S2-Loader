// SPDX-License-Identifier: MIT
#ifdef NX2_LAUNCHER
#include "zbic.h"

#include <stdlib.h>
#include <string.h>
#include <zstd.h>

// ZBIC changes how Zstandard's probability tables are encoded. Convert one
// block at a time using the same rules as tools/zbic.py, then let libzstd decode it.
enum { BLOCK_SIZE = 128 << 10, MAX_SYMBOL = 52 };

typedef struct {
    const uint8_t *data;
    size_t size;
} Input;

typedef struct {
    uint8_t *data;
    size_t size, capacity;
} Output;

static const uint8_t *take(Input *in, size_t count) {
    if (count > in->size) return NULL;
    const uint8_t *bytes = in->data;
    in->data += count;
    in->size -= count;
    return bytes;
}

static bool append(Output *out, const uint8_t *bytes, size_t count) {
    if (count > out->capacity - out->size) return false;
    memcpy(out->data + out->size, bytes, count);
    out->size += count;
    return true;
}

static uint64_t read_le(const uint8_t *bytes, unsigned count) {
    uint64_t value = 0;
    for (unsigned i = 0; i < count; ++i) value |= (uint64_t)bytes[i] << (8 * i);
    return value;
}

static bool append_le(Output *out, uint64_t value, unsigned count) {
    uint8_t bytes[5];
    for (unsigned i = 0; i < count; ++i) bytes[i] = (uint8_t)(value >> (8 * i));
    return append(out, bytes, count);
}

typedef struct {
    const uint8_t *bytes;
    size_t left;
    uint64_t value;
} Digits;

static void fill_digits(Digits *digits) {
    while (digits->left && digits->value < (UINT64_C(1) << 40))
        digits->value = digits->value << 8 | digits->bytes[--digits->left];
}

static unsigned next_digit(Digits *digits, unsigned radix) {
    const unsigned digit = (unsigned)(digits->value % radix);
    digits->value /= radix;
    fill_digits(digits);
    return digit;
}

static void read_sums(Digits *digits, unsigned *sums, unsigned low, unsigned high) {
    if (high - low < 2) return;
    const unsigned mid = (low + high) / 2;
    const unsigned range = sums[high] - sums[low];
    sums[mid] = sums[low] + (range ? next_digit(digits, range + 1) : 0);
    read_sums(digits, sums, mid, high);
    read_sums(digits, sums, low, mid);
}

typedef struct {
    Output *out;
    uint32_t value;
    unsigned used;
} Bits;

static bool put_bits(Bits *bits, unsigned value, unsigned width) {
    bits->value |= (uint32_t)value << bits->used;
    bits->used += width;
    while (bits->used >= 8) {
        if (!append_le(bits->out, bits->value, 1)) return false;
        bits->value >>= 8;
        bits->used -= 8;
    }
    return true;
}

static bool write_table(Output *out, const int *counts, unsigned symbols, unsigned log) {
    Bits bits = { .out = out };
    if (!put_bits(&bits, log - 5, 4)) return false;
    unsigned threshold = 1u << log;
    unsigned remaining = threshold + 1, width = log + 1, symbol = 0;
    while (remaining > 1) {
        if (symbol >= symbols) return false;
        const int count = counts[symbol++];
        unsigned value = (unsigned)(count + 1);
        const unsigned limit = 2 * threshold - 1 - remaining;
        if (value >= threshold) value += limit;
        if (!put_bits(&bits, value, value < limit ? width - 1 : width)) return false;
        remaining -= (unsigned)abs(count);
        while (remaining < threshold) {
            --width;
            threshold >>= 1;
        }
        if (count == 0) {
            unsigned run = 0;
            while (symbol < symbols && counts[symbol] == 0) {
                ++run;
                ++symbol;
            }
            while (run >= 3) {
                if (!put_bits(&bits, 3, 2)) return false;
                run -= 3;
            }
            if (!put_bits(&bits, run, 2)) return false;
        }
    }
    return !bits.used || append_le(out, bits.value, 1);
}

static bool convert_table(Input *in, Output *out, unsigned max_symbol) {
    const uint8_t *header = take(in, 1);
    if (!header) return false;
    const unsigned size = *header & 0x7f;
    const unsigned shift = *header >> 7;
    const uint8_t *encoded = take(in, size);
    if (!encoded) return false;

    Digits digits = { .bytes = encoded, .left = size };
    fill_digits(&digits);
    const unsigned last = next_digit(&digits, MAX_SYMBOL) + 1;
    if (last > max_symbol) return false;
    const unsigned log = next_digit(&digits, 8) + 5;
    const unsigned total = 1u << log;
    unsigned span = 2;
    while (span <= last) span *= 2;
    unsigned sums[65] = {0};
    sums[span] = next_digit(&digits, total) + 1 + shift * (last + 1);
    read_sums(&digits, sums, 0, span);
    if (sums[1]) next_digit(&digits, sums[1] + 1);

    int counts[MAX_SYMBOL + 1];
    unsigned normalized = 0;
    for (unsigned symbol = 0; symbol <= last; ++symbol) {
        counts[symbol] = (int)(sums[symbol + 1] - sums[symbol]) - (int)shift;
        normalized += (unsigned)abs(counts[symbol]);
    }
    return !digits.left && normalized == total && write_table(out, counts, last + 1, log);
}

static bool copy_bytes(Input *in, Output *out, size_t count) {
    const uint8_t *bytes = take(in, count);
    return bytes && append(out, bytes, count);
}

static bool convert_literals(Input *in, Output *out) {
    if (!in->size) return false;
    const unsigned kind = in->data[0] & 3;
    unsigned form = (in->data[0] >> 2) & 3;
    if (kind < 2) {
        const unsigned width = form == 1 ? 2 : form == 3 ? 3 : 1;
        if (in->size < width) return false;
        const size_t size = (size_t)read_le(in->data, width) >> (width == 1 ? 3 : 4);
        return copy_bytes(in, out, width + (kind == 0 ? size : 1));
    }

    static const unsigned widths[] = {3, 3, 4, 5};
    static const unsigned size_bits[] = {10, 10, 14, 18};
    const uint8_t *header = take(in, widths[form]);
    if (!header) return false;
    const unsigned bits = size_bits[form];
    const uint64_t fields = read_le(header, widths[form]);
    const unsigned mask = (1u << bits) - 1;
    const unsigned unpacked = (fields >> 4) & mask;
    const unsigned packed = (fields >> (4 + bits)) & mask;
    const uint8_t *body = take(in, packed);
    if (!body) return false;
    if (kind != 2 || !packed || body[0] >= 128)
        return append(out, header, widths[form]) && append(out, body, packed);

    const unsigned weight_size = body[0];
    if (weight_size >= packed) return false;
    Input weights = {body + 1, weight_size};
    uint8_t weight_bytes[127];
    Output converted = {weight_bytes, 0, sizeof weight_bytes};
    if (!convert_table(&weights, &converted, MAX_SYMBOL) || !copy_bytes(&weights, &converted, weights.size)) return false;
    const size_t tail_size = packed - 1 - weight_size;
    const size_t new_size = converted.size + 1 + tail_size;
    while (form > 0 && form < 3 && (unpacked >> size_bits[form] || new_size >> size_bits[form])) ++form;
    const unsigned new_bits = size_bits[form];
    if (unpacked >> new_bits || new_size >> new_bits) return false;
    const uint64_t new_header = kind | (form << 2) | ((uint64_t)unpacked << 4) |
                                ((uint64_t)new_size << (4 + new_bits));
    return append_le(out, new_header, widths[form]) && append_le(out, converted.size, 1) &&
           append(out, weight_bytes, converted.size) && append(out, body + 1 + weight_size, tail_size);
}

static bool convert_block(Input in, Output *out) {
    if (!convert_literals(&in, out) || !in.size) return false;
    const unsigned first = in.data[0];
    const unsigned count_width = first < 128 ? 1 : first < 255 ? 2 : 3;
    if (!copy_bytes(&in, out, count_width)) return false;
    if (first) {
        const uint8_t *modes = take(&in, 1);
        if (!modes || !append(out, modes, 1)) return false;
        static const unsigned limits[] = {35, 31, 52};
        for (unsigned i = 0; i < 3; ++i) {
            const unsigned mode = (*modes >> (6 - 2 * i)) & 3;
            if (mode == 1 && !copy_bytes(&in, out, 1)) return false;
            if (mode == 2 && !convert_table(&in, out, limits[i])) return false;
        }
    }
    return copy_bytes(&in, out, in.size);
}

static bool feed(ZSTD_DStream *stream, ZSTD_outBuffer *out, const uint8_t *data, size_t size, size_t *pending) {
    ZSTD_inBuffer in = {data, size, 0};
    while (in.pos < in.size) {
        const size_t before = in.pos, written = out->pos;
        *pending = ZSTD_decompressStream(stream, out, &in);
        if (ZSTD_isError(*pending) || (in.pos == before && out->pos == written)) return false;
    }
    return true;
}

static bool decode_frame(Input *in, ZSTD_DStream *stream, ZSTD_outBuffer *out, uint8_t *block) {
    const uint8_t *magic = take(in, 4);
    if (!magic || memcmp(magic, "ZBIC", 4) || !in->size) return false;
    const unsigned flags = in->data[0];
    const bool single = (flags & 32) != 0;
    static const unsigned dict_sizes[] = {0, 1, 2, 4};
    const unsigned size_lengths[] = {single ? 1 : 0, 2, 4, 8};
    const unsigned header_size = 1 + !single + dict_sizes[flags & 3] + size_lengths[flags >> 6];
    const uint8_t *header = take(in, header_size);
    if (!header) return false;
    uint8_t frame[18] = {0x28, 0xb5, 0x2f, 0xfd};
    memcpy(frame + 4, header, header_size);
    size_t pending;
    if (!feed(stream, out, frame, 4 + header_size, &pending)) return false;

    bool last;
    do {
        const uint8_t *block_header = take(in, 3);
        if (!block_header) return false;
        const unsigned fields = (unsigned)read_le(block_header, 3);
        last = (fields & 1) != 0;
        const unsigned type = (fields >> 1) & 3, size = fields >> 3;
        if (type == 3 || size > BLOCK_SIZE) return false;
        const size_t stored = type == 1 ? 1 : size;
        const uint8_t *body = take(in, stored);
        if (!body) return false;
        if (type == 2) {
            Input compressed = {body, stored};
            Output converted = {block + 3, 0, BLOCK_SIZE};
            if (!convert_block(compressed, &converted)) return false;
            Output new_header = {block, 0, 3};
            if (!append_le(&new_header, (converted.size << 3) | 4 | last, 3) ||
                !feed(stream, out, block, 3 + converted.size, &pending)) return false;
        } else if (!feed(stream, out, block_header, 3 + stored, &pending)) return false;
    } while (!last);

    if (flags & 4) {
        const uint8_t *checksum = take(in, 4);
        if (!checksum || !feed(stream, out, checksum, 4, &pending)) return false;
    }
    return pending == 0;
}

bool zbic_decompress(const uint8_t *source, size_t size, uint8_t *output, size_t output_size) {
    Input in = {source, size};
    ZSTD_outBuffer out = {output, output_size, 0};
    ZSTD_DStream *stream = ZSTD_createDStream();
    uint8_t *block = malloc(BLOCK_SIZE + 3);
    bool ok = size && stream && block && !ZSTD_isError(ZSTD_initDStream(stream)) &&
              !ZSTD_isError(ZSTD_DCtx_setParameter(stream, ZSTD_d_windowLogMax, 28));
    while (ok && in.size) ok = decode_frame(&in, stream, &out, block);
    free(block);
    ZSTD_freeDStream(stream);
    return ok && out.pos == output_size;
}
#endif
