/* Brown and Duda's structural HRTF (1998, CREDITS.md). Every constant
 * below is from that paper; the pinna delays are given there in samples
 * at 44.1 kHz and are rescaled to the device's rate. */
#include "hrtf.h"

#include <math.h>
#include <string.h>

#define SPEED 343.0f /* m/s, air at 20 °C */
#define PI_F 3.14159265f
#define DEG (PI_F / 180.0f)

static const float PINNA_RHO[HRTF_PINNA] = {0.5f, -1.0f, 0.5f, -0.25f, 0.25f};
static const float PINNA_A[HRTF_PINNA] = {1.0f, 5.0f, 5.0f, 5.0f, 5.0f};
static const float PINNA_B[HRTF_PINNA] = {2.0f, 4.0f, 7.0f, 11.0f, 13.0f};
static const float PINNA_D[HRTF_PINNA] = {1.0f, 0.5f, 0.5f, 0.5f, 0.5f};

void hrtf_design(hrtf_ear *e, float az, float el, int right, float radius, uint32_t rate)
{
    memset(e, 0, sizeof *e);
    float fs = (float)rate;
    /* The angle between the source and this ear's axis (+y is left). */
    float dy = cosf(el) * sinf(az) * (right ? -1.0f : 1.0f);
    float theta = acosf(fmaxf(-1.0f, fminf(1.0f, dy)));

    /* Interaural delay: a plane wave reaches the near ear early and wraps
     * round the sphere to the far one (eq. 2), offset so it is never
     * negative. */
    float t = theta < PI_F / 2.0f ? -cosf(theta) : theta - PI_F / 2.0f;
    e->delay = (t + 1.0f) * radius / SPEED * fs;

    /* Head shadow: one pole at 2 w0 and a zero that moves with the angle,
     * +6 dB facing the ear, about -11 dB behind it (eq. 3), designed with
     * the bilinear transform. */
    const float alpha_min = 0.1f, theta_min = 150.0f;
    float alpha = (1.0f + alpha_min / 2.0f) + (1.0f - alpha_min / 2.0f) * cosf(theta / DEG / theta_min * PI_F);
    float k = fs * radius / SPEED; /* fs / w0 */
    e->b0 = (1.0f + alpha * k) / (1.0f + k);
    e->b1 = (1.0f - alpha * k) / (1.0f + k);
    e->a1 = (1.0f - k) / (1.0f + k);

    /* The shoulder echo, longest from straight ahead and below (eq. 13). */
    float th = fabsf(az) / DEG, ph = el / DEG;
    float q = (ph - 80.0f) * 180.0f / (180.0f + th);
    float tsh = 1.2f * (180.0f - th) / 180.0f * (1.0f - 0.00004f * q * q); /* ms */
    e->sh_delay = fmaxf(2.0f, tsh * 1e-3f * fs);
    e->sh_gain = 0.5f;

    /* The pinna's five echoes (eq. 14 and table 1). */
    float scale = fs / 44100.0f;
    for (int i = 0; i < HRTF_PINNA; i++) {
        float tau = PINNA_A[i] * cosf(az / 2.0f) * sinf(PINNA_D[i] * (90.0f * DEG - el)) + PINNA_B[i];
        e->p_delay[i] = fminf(fmaxf(1.0f, tau * scale), (float)(HRTF_PINNA_RING - 2));
        e->p_gain[i] = PINNA_RHO[i];
    }
    float most = (float)(HRTF_RING - 2);
    e->delay = fminf(e->delay, most / 2.0f);
    e->sh_delay = fminf(e->sh_delay, most / 2.0f);
    e->hf_delay = e->delay;
}

void hrtf_align(hrtf_ear *e, float hf_delay, float fc, uint32_t rate)
{
    e->hf_delay = fminf(fmaxf(hf_delay, 0.0f), (float)(HRTF_RING - 2) / 2.0f);
    /* A Butterworth low pass (Q = 1/sqrt 2): the bands meet at -3 dB in
     * phase where the delays agree, and the split costs one biquad. */
    double w = 2.0 * 3.14159265358979 * (double)fc / (double)rate, cw = cos(w), al = sin(w) / (2.0 * 0.70710678);
    double a0 = 1.0 + al;
    e->xb0 = (float)((1.0 - cw) / 2.0 / a0);
    e->xb1 = (float)((1.0 - cw) / a0);
    e->xa1 = (float)(-2.0 * cw / a0);
    e->xa2 = (float)((1.0 - al) / a0);
    e->x1 = e->x2 = 0.0f;
}

/* Reads a ring `d` samples back from the last write, linearly
 * interpolated: the delays are fractional. */
static float tap(const float *ring, int size, int pos, float d)
{
    int i = (int)d;
    float f = d - (float)i;
    float a = ring[(pos - i + size) & (size - 1)], b = ring[(pos - i - 1 + size) & (size - 1)];
    return a + f * (b - a);
}

float hrtf_process(hrtf_ear *e, float x)
{
    e->pos = (e->pos + 1) & (HRTF_RING - 1);
    e->ring[e->pos] = x;
    float s = tap(e->ring, HRTF_RING, e->pos, e->delay) +
              e->sh_gain * tap(e->ring, HRTF_RING, e->pos, e->delay + e->sh_delay);
    if (e->hf_delay != e->delay) {
        /* hi + LP(lo - hi): the ear's own delay below the crossover and
         * the common one above, with a single filter. */
        float hi = tap(e->ring, HRTF_RING, e->pos, e->hf_delay) +
                   e->sh_gain * tap(e->ring, HRTF_RING, e->pos, e->hf_delay + e->sh_delay);
        float u = s - hi, lp = e->xb0 * u + e->x1;
        e->x1 = e->xb1 * u - e->xa1 * lp + e->x2;
        e->x2 = e->xb0 * u - e->xa2 * lp;
        if (fabsf(e->x1) < 1e-20f) e->x1 = e->x2 = 0.0f;
        s = hi + lp;
    }

    float h = e->b0 * s + e->z1;
    e->z1 = e->b1 * s - e->a1 * h;
    /* Flush the state once it decays below hearing, before it turns
     * subnormal and a silent tail costs a hundred times a loud one. */
    if (fabsf(e->z1) < 1e-20f) e->z1 = 0.0f;

    e->ppos = (e->ppos + 1) & (HRTF_PINNA_RING - 1);
    e->pinna[e->ppos] = h;
    float y = h;
    for (int i = 0; i < HRTF_PINNA; i++) y += e->p_gain[i] * tap(e->pinna, HRTF_PINNA_RING, e->ppos, e->p_delay[i]);
    return y;
}

void hrtf_clear(hrtf_ear *e)
{
    memset(e->ring, 0, sizeof e->ring);
    memset(e->pinna, 0, sizeof e->pinna);
    e->z1 = 0.0f;
    e->x1 = e->x2 = 0.0f;
}
