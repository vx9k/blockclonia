/* Ambisonic encoding: real spherical harmonics up to third order in the
 * AmbiX convention (ACN channel order, SN3D normalisation), the max-rE
 * weights and the 26-point Lebedev sphere the decoders sample.
 *
 * Directions are listener-relative: azimuth in radians counter-clockwise
 * from straight ahead (+x front, +y left, +z up), elevation in radians,
 * up positive. This module only computes gains; mixing lives in sound.c
 * and decoding in ambi_decode.c. */
#ifndef HM_AMBI_H
#define HM_AMBI_H

#define AMBI_MAX_ORDER 3
#define AMBI_MAX_CH 16 /* (AMBI_MAX_ORDER + 1)^2 */

typedef struct {
    float x, y, z, w; /* unit direction and quadrature weight */
} ambi_point;

/* Channels an order uses: (order + 1)^2. */
int ambi_channels(int order);

/* Fills g[0 .. ambi_channels(order)) with the SN3D gains of a plane
 * wave from (az, el). */
void ambi_encode(int order, float az, float el, float *g);

/* Per-degree max-rE weights w[0..order], which narrow the decoded
 * energy spread to its minimum (Zotter and Frank 2019, §4.4). */
void ambi_max_re(int order, float *w);

/* The 26-point Lebedev rule, exact to degree 7; weights sum to 1.
 * Returns the count and points *pts at a static table. */
int ambi_lebedev26(const ambi_point **pts);

#endif
