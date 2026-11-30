/* The ambisonic bus pieces: spherical-harmonic encoding (ambi.c), the
 * head model (hrtf.c), the decoders (ambi_decode.c) and loudness
 * (loudness.c). All offline, no audio device. */
#include "ambi.h"
#include "test_util.h"

#include <math.h>

#define PI_F 3.14159265f

static int near(float a, float b, float tol) { return fabsf(a - b) <= tol; }

static void test_ambi_known_values(void)
{
    float g[AMBI_MAX_CH] = {0};
    CHECK(ambi_channels(1) == 4 && ambi_channels(2) == 9 && ambi_channels(3) == 16);
    ambi_encode(3, 0.0f, 0.0f, g);
    CHECK(near(g[0], 1.0f, 1e-5f) && near(g[1], 0.0f, 1e-5f) && near(g[2], 0.0f, 1e-5f) && near(g[3], 1.0f, 1e-5f));
    ambi_encode(3, PI_F / 2.0f, 0.0f, g);
    CHECK(near(g[1], 1.0f, 1e-5f) && near(g[3], 0.0f, 1e-5f));
    ambi_encode(3, 0.0f, PI_F / 2.0f, g);
    CHECK(near(g[2], 1.0f, 1e-5f) && near(g[6], 1.0f, 1e-5f) && near(g[12], 1.0f, 1e-5f));
}

/* SN3D harmonics are orthogonal with a mean square of 1/(2n+1); the
 * Lebedev rule integrates their products (degree <= 6) exactly. */
static void test_ambi_orthogonal(void)
{
    const ambi_point *p = NULL;
    int n = ambi_lebedev26(&p);
    double m[AMBI_MAX_CH][AMBI_MAX_CH] = {{0}};
    for (int k = 0; k < n; k++) {
        float g[AMBI_MAX_CH] = {0};
        float az = atan2f(p[k].y, p[k].x), el = asinf(p[k].z);
        ambi_encode(3, az, el, g);
        for (int i = 0; i < AMBI_MAX_CH; i++)
            for (int j = 0; j < AMBI_MAX_CH; j++) m[i][j] += (double)(p[k].w * g[i] * g[j]);
    }
    int bad = 0;
    for (int i = 0; i < AMBI_MAX_CH; i++)
        for (int j = 0; j < AMBI_MAX_CH; j++) {
            int deg = (int)sqrtf((float)i);
            double want = i == j ? 1.0 / (2.0 * deg + 1.0) : 0.0;
            if (fabs(m[i][j] - want) > 1e-4) bad++;
        }
    CHECK(bad == 0);
}

static void test_ambi_lebedev(void)
{
    const ambi_point *p = NULL;
    int n = ambi_lebedev26(&p);
    CHECK(n == 26);
    double sum = 0.0;
    int unit = 1;
    for (int k = 0; k < n; k++) {
        sum += (double)p[k].w;
        if (fabsf(p[k].x * p[k].x + p[k].y * p[k].y + p[k].z * p[k].z - 1.0f) > 1e-5f) unit = 0;
    }
    CHECK(unit);
    CHECK(fabs(sum - 1.0) < 1e-6);
}

static void test_ambi_max_re(void)
{
    float w[AMBI_MAX_ORDER + 1] = {0};
    ambi_max_re(3, w);
    CHECK(near(w[0], 1.0f, 1e-6f));
    CHECK(w[1] < w[0] && w[2] < w[1] && w[3] < w[2]);
    CHECK(near(w[1], 0.861f, 0.002f));
}

void test_ambi_all(void)
{
    test_ambi_known_values();
    test_ambi_orthogonal();
    test_ambi_lebedev();
    test_ambi_max_re();
}
