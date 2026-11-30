/* ITU-R BS.1770-5 (CREDITS.md). The standard gives the K-weighting
 * filters' coefficients only at 48 kHz; these are the analogue
 * prototypes behind them (a high shelf for the head's acoustic effect
 * and a high pass for the ear's low-frequency roll-off), designed for
 * any rate with the bilinear transform. */
#include "loudness.h"

#include "mem.h"

#include <math.h>

typedef struct {
    double b0, b1, b2, a1, a2;
} biquad;

/* The prototypes as libebur128 parametrises them (prewarped with tan,
 * the shelf's low-frequency gain from Vh^0.49967), which reproduce the
 * standard's 48 kHz coefficients to about 1e-6. The cookbook shelf with
 * the same f0, G and Q reads 0.2 dB low at 1 kHz. */
static biquad k_shelf(double fs)
{
    const double f0 = 1681.974450955533, gain_db = 3.999843853973347, q = 0.7071752369554196;
    double k = tan(3.14159265358979323846 * f0 / fs);
    double vh = pow(10.0, gain_db / 20.0), vb = pow(vh, 0.4996667741545416);
    double a0 = 1.0 + k / q + k * k;
    biquad f = {(vh + vb * k / q + k * k) / a0, 2.0 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0,
                2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0};
    return f;
}

static biquad k_highpass(double fs)
{
    const double f0 = 38.13547087602444, q = 0.5003270373238773;
    double k = tan(3.14159265358979323846 * f0 / fs);
    double a0 = 1.0 + k / q + k * k;
    biquad f = {1.0, -2.0, 1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0};
    return f;
}

static double run(const biquad *f, double x, double *z1, double *z2)
{
    double y = f->b0 * x + *z1;
    *z1 = f->b1 * x - f->a1 * y + *z2;
    *z2 = f->b2 * x - f->a2 * y;
    return y;
}

#define SILENT (-120.0f)

static double to_lufs(double power) { return -0.691 + 10.0 * log10(power); }

float loudness_lufs(const float *x, int channels, uint32_t frames, uint32_t rate)
{
    if (frames == 0 || channels < 1) return SILENT;
    double fs = (double)rate;
    biquad sh = k_shelf(fs), hp = k_highpass(fs);
    /* Prefix sums of the K-weighted power summed over the channels, so
     * every overlapping block is one subtraction. */
    double *sum = mem_alloc(mem_array_size((size_t)frames + 1, sizeof *sum));
    sum[0] = 0.0;
    double *st = mem_calloc(mem_array_size((size_t)channels, 4), sizeof *st); /* two biquads per channel */
    for (uint32_t i = 0; i < frames; i++) {
        double p = 0.0;
        for (int c = 0; c < channels; c++) {
            double *s = st + 4 * c;
            double v = run(&sh, (double)x[(size_t)i * (size_t)channels + (size_t)c], &s[0], &s[1]);
            v = run(&hp, v, &s[2], &s[3]);
            p += v * v;
        }
        sum[i + 1] = sum[i] + p;
    }

    uint32_t block = (uint32_t)(0.4 * fs), step = (uint32_t)(0.1 * fs);
    if (block > frames) block = step = frames; /* one block over the whole clip */
    uint32_t nblocks = (frames - block) / step + 1;
    /* Absolute gate at -70 LUFS, then a relative one 10 LU below the
     * loudness of what passed it. */
    double abs_gate = pow(10.0, (-70.0 + 0.691) / 10.0);
    double total = 0.0;
    uint32_t count = 0;
    for (uint32_t b = 0; b < nblocks; b++) {
        double z = (sum[b * step + block] - sum[b * step]) / (double)block;
        if (z > abs_gate) {
            total += z;
            count++;
        }
    }
    float out = SILENT;
    if (count > 0) {
        double rel_gate = total / (double)count * pow(10.0, -10.0 / 10.0);
        double t2 = 0.0;
        uint32_t c2 = 0;
        for (uint32_t b = 0; b < nblocks; b++) {
            double z = (sum[b * step + block] - sum[b * step]) / (double)block;
            if (z > abs_gate && z > rel_gate) {
                t2 += z;
                c2++;
            }
        }
        if (c2 > 0) out = (float)to_lufs(t2 / (double)c2);
    }
    mem_free(st);
    mem_free(sum);
    return out;
}
