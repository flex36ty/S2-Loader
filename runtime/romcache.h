// A game's data read from a package on the card (nspread.c), kept in memory by the block: what was read lately is given again
// from memory, and a game that reads on through a file has the next blocks read with the one it asked for, in one trip to the
// card. Without it every read a game made was a trip to the card and a decryption, on whichever of its threads asked: a game
// that takes in a room's pictures as the room comes into view stood still for each (asked for, 2026-11-28).
//
// The blocks are 128 KB, 256 of them (32 MB), each in the place its number falls on, two to a place: of the two the one read
// longer ago gives way. A read of a megabyte or more goes straight to the card, into the game's own memory: nothing is gained
// by a copy of it here. One reader at a time (ROMCACHE_LOCK and ROMCACHE_UNLOCK, the includer's).
//
// Nothing of the system's is used here, so that it can be tried on a computer against a file read plainly (build/romcache_test.c).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { ROMCACHE_BLOCK = 128 << 10, ROMCACHE_PLACES = 128, ROMCACHE_WAYS = 2, ROMCACHE_AHEAD = 4, ROMCACHE_STRAIGHT = 1 << 20 };
typedef bool (*RomCacheRead)(void *from, uint64_t offset, void *out, size_t size);
typedef struct {
    uint8_t *bytes;                                  // every block, one after the other
    uint64_t block[ROMCACHE_PLACES * ROMCACHE_WAYS];  // which block of the data is in each (+1; 0: none)
    uint64_t used[ROMCACHE_PLACES * ROMCACHE_WAYS];   // when it was last read from
    uint64_t clock, next;                             // (next: the block after the last one read from the card)
    uint64_t hits, misses, trips, straight;           // how many blocks were there, how many weren't, the trips to the card
    bool failed;                                      // no memory for it: every read goes straight to the card
} RomCache;

// where a block is kept, or NULL
static uint8_t *romcache_find(RomCache *c, uint64_t block) {
    const uint64_t place = block % ROMCACHE_PLACES;
    for (int way = 0; way < ROMCACHE_WAYS; way++) {
        const uint64_t slot = place * ROMCACHE_WAYS + (uint64_t)way;
        if (c->block[slot] == block + 1) {
            c->used[slot] = ++c->clock;
            return c->bytes + slot * ROMCACHE_BLOCK;
        }
    }
    return NULL;
}
// the place a block is to be put in: the one of its two that was read from longer ago
static uint8_t *romcache_place(RomCache *c, uint64_t block) {
    const uint64_t place = block % ROMCACHE_PLACES;
    uint64_t slot = place * ROMCACHE_WAYS;
    for (int way = 1; way < ROMCACHE_WAYS; way++)
        if (c->used[place * ROMCACHE_WAYS + (uint64_t)way] < c->used[slot]) slot = place * ROMCACHE_WAYS + (uint64_t)way;
    c->block[slot] = block + 1, c->used[slot] = ++c->clock;
    return c->bytes + slot * ROMCACHE_BLOCK;
}
// `size` bytes of the data from `offset`, of `total` in all: from the blocks kept where they are there, from the card where not
static bool romcache_read(RomCache *c, RomCacheRead read, void *from, uint64_t total, uint64_t offset, void *out, size_t size) {
    if (offset > total || size > total - offset) return false;
    if (!size) return true;
    if (!c->bytes && !c->failed) {
        c->bytes = malloc((size_t)ROMCACHE_PLACES * ROMCACHE_WAYS * ROMCACHE_BLOCK + (size_t)ROMCACHE_AHEAD * ROMCACHE_BLOCK);
        c->failed = !c->bytes;
    }
    if (c->failed || size >= ROMCACHE_STRAIGHT) {
        c->straight++;
        return read(from, offset, out, size);
    }
    uint8_t *to = out;
    while (size) {
        const uint64_t block = offset / ROMCACHE_BLOCK, skip = offset % ROMCACHE_BLOCK;
        const size_t take = size < ROMCACHE_BLOCK - skip ? size : (size_t)(ROMCACHE_BLOCK - skip);
        uint8_t *kept = romcache_find(c, block);
        if (kept) c->hits++;
        else {
            // (read from the card: this block, and with it the next ones when the game is reading on from where the last
            // trip ended, as far as they aren't kept already and the data goes; into a stretch at the end, then to their places)
            uint64_t count = 1;
            if (block == c->next)
                while (count < ROMCACHE_AHEAD && (block + count) * ROMCACHE_BLOCK < total && !romcache_find(c, block + count)) count++;
            const uint64_t at = block * ROMCACHE_BLOCK, left = total - at;
            const uint64_t bytes = count * ROMCACHE_BLOCK < left ? count * ROMCACHE_BLOCK : left;
            uint8_t *stage = c->bytes + (size_t)ROMCACHE_PLACES * ROMCACHE_WAYS * ROMCACHE_BLOCK;
            c->misses++, c->trips++;
            if (!read(from, at, stage, (size_t)bytes)) return false;
            for (uint64_t k = 0; k < count; k++) {
                const uint64_t have = bytes - k * ROMCACHE_BLOCK < ROMCACHE_BLOCK ? bytes - k * ROMCACHE_BLOCK : ROMCACHE_BLOCK;
                uint8_t *place = romcache_place(c, block + k);
                memcpy(place, stage + k * ROMCACHE_BLOCK, (size_t)have);
                if (have < ROMCACHE_BLOCK) memset(place + have, 0, (size_t)(ROMCACHE_BLOCK - have));
            }
            c->next = block + count;
            kept = romcache_find(c, block);
            if (!kept) return false;
        }
        memcpy(to, kept + skip, take);
        to += take, offset += take, size -= take;
    }
    return true;
}
