/* Programme loudness after ITU-R BS.1770 (CREDITS.md): K-weighting,
 * 400 ms blocks overlapping by 75%, and the absolute and relative gates.
 * The synthesizer levels every sound family with it, and the listening
 * tool reports it. It measures; it changes no samples. */
#ifndef MC_LOUDNESS_H
#define MC_LOUDNESS_H

#include <stdint.h>

/* Integrated loudness in LUFS of `frames` interleaved frames of
 * `channels` channels (all weighted 1: front channels only) at `rate`
 * Hz. A clip shorter than one block is measured as a single block, so
 * short impacts can be levelled. Silence returns -120. */
float loudness_lufs(const float *x, int channels, uint32_t frames, uint32_t rate);

#endif
