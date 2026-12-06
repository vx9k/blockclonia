/* The body model's chance: a small seedable stream for the deterministic
 * simulation, the same on every machine. Each draw steps a Weyl sequence
 * (the state plus 2^32 over the golden ratio) and mixes it through a
 * 32-bit integer hash (lowbias32), so every state is valid, zero included,
 * and successive draws are independent even from a seed like 1 or 40.
 * Plain xorshift32, which this replaces, keeps a small state small for
 * several steps and hands out runs of near-zero draws, and a roll against
 * a small hazard comes up in each of them.
 * Not for anything that has to stay secret. */
#ifndef HM_CHANCE_H
#define HM_CHANCE_H

#include <stdint.h>

/* Spreads a small or sequential value (1, 2, 3, ...) over all 32 bits. */
static inline uint32_t chance_hash(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

static inline uint32_t chance_next(uint32_t *s)
{
    *s += 0x9E3779B9u;
    return chance_hash(*s);
}

/* Uniform in [0, 1), 24 bits. */
static inline float chance_unit(uint32_t *s) { return (float)(chance_next(s) >> 8) * (1.0f / 16777216.0f); }

#endif
