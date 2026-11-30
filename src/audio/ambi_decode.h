/* Decoders from the ambisonic bus (ambi.h) to what the listener has:
 * headphones (26 virtual loudspeakers on a Lebedev sphere, each through
 * the Brown-Duda head model in hrtf.h), stereo, 5.1 and 7.1 speakers
 * (AllRAD), or the bus itself as AmbiX for tools.
 *
 * A decoder is built once, off the audio thread; switching its order
 * after that allocates nothing, so the mixer can shed load in the audio
 * callback. A new output format is a new decoder here, and nothing
 * upstream changes. It does no level control: the limiter is sound.c's. */
#ifndef MC_AMBI_DECODE_H
#define MC_AMBI_DECODE_H

#include <stdint.h>

typedef enum {
    AMBI_OUT_HEADPHONES,
    AMBI_OUT_STEREO,
    AMBI_OUT_51,
    AMBI_OUT_71,
    AMBI_OUT_AMBIX,
    AMBI_OUT_COUNT
} ambi_out;

typedef struct ambi_decoder ambi_decoder;

/* Builds a decoder for orders 1..max_order at `rate` Hz, starting at
 * max_order. */
ambi_decoder *ambi_decoder_create(ambi_out out, int max_order, uint32_t rate);
void ambi_decoder_destroy(ambi_decoder *d);

/* Output channels: 2 (headphones, stereo), 6 (5.1), 8 (7.1) or 16
 * (AmbiX), in SDL3's (and WAVE's) channel order. */
int ambi_decoder_channels(const ambi_decoder *d);

/* Decodes at a lower (or the full) order from now on; channels above it
 * are ignored. Safe on the audio thread. */
void ambi_decoder_set_order(ambi_decoder *d, int order);

/* Decodes `frames` of the planar bus (one array per ACN channel) into
 * interleaved `out`, which it overwrites. */
void ambi_decode(ambi_decoder *d, float *const *bus, int frames, float *out);

#endif
