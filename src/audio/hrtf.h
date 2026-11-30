/* A structural model of one ear's head-related transfer function, after
 * Brown and Duda (1998, CREDITS.md): head shadow, interaural delay, a
 * shoulder echo and pinna echoes, all from the head's radius. It needs
 * no measured data, so no files ship, and it designs itself for any
 * sample rate.
 *
 * Each ear is designed once for a fixed direction (the binaural decoder
 * gives every virtual loudspeaker a pair); moving sources are panned on
 * the ambisonic bus, never by redesigning these. */
#ifndef MC_HRTF_H
#define MC_HRTF_H

#include <stdint.h>

#define HRTF_HEAD_RADIUS 0.0875f /* m, an average adult head */
#define HRTF_RING 256            /* the delay line: ITD + shoulder up to 96 kHz */
#define HRTF_PINNA_RING 64       /* the pinna echoes, up to 96 kHz */
#define HRTF_PINNA 5

typedef struct hrtf_ear {
    float ring[HRTF_RING], pinna[HRTF_PINNA_RING];
    int pos, ppos;
    float delay, sh_delay, sh_gain; /* samples, samples, gain */
    float b0, b1, a1, z1;           /* the head-shadow pole and zero */
    float p_delay[HRTF_PINNA], p_gain[HRTF_PINNA];
    float hf_delay;           /* samples: the delay above the crossover (= delay unless aligned) */
    float xb0, xb1, xa1, xa2; /* the crossover's Butterworth low pass (b2 = b0) */
    float xs[6];              /* its two low-pass stages and the allpass */
} hrtf_ear;

/* Designs one ear (right = 0 left, 1 right) for a source at (az, el) in
 * radians, the ambi.h convention, for a head of `radius` m at `rate` Hz.
 * Clears the state. */
void hrtf_design(hrtf_ear *e, float az, float el, int right, float radius, uint32_t rate);

/* Gives the ear a common delay of `hf_delay` samples above `fc` Hz,
 * keeping its own below. A binaural decoder sums many virtual
 * loudspeakers whose interaural delays differ; above about 1.5 kHz,
 * where hearing no longer follows the delay, those sums comb-filter
 * the presence band away. Sharing one delay there keeps the head
 * model's tone (time alignment, Zaunschirm et al. 2018, CREDITS.md).
 * Call after hrtf_design. */
void hrtf_align(hrtf_ear *e, float hf_delay, float fc, uint32_t rate);

/* One sample through the ear. */
float hrtf_process(hrtf_ear *e, float x);

/* Silences the delay lines and filter state. */
void hrtf_clear(hrtf_ear *e);

#endif
