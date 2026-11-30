/* Real spherical harmonics in closed form, SN3D (Zotter and Frank 2019,
 * table 4.1, see CREDITS.md). Closed forms cost a few multiplies per
 * voice per block, cheaper and steadier than a recursion at order 3. */
#include "ambi.h"

#include <math.h>

int ambi_channels(int order) { return (order + 1) * (order + 1); }

void ambi_encode(int order, float az, float el, float *g)
{
    float ce = cosf(el);
    float x = ce * cosf(az), y = ce * sinf(az), z = sinf(el);
    g[0] = 1.0f;
    if (order < 1) return;
    g[1] = y;
    g[2] = z;
    g[3] = x;
    if (order < 2) return;
    const float s3 = 1.7320508f; /* sqrt(3) */
    g[4] = s3 * x * y;
    g[5] = s3 * y * z;
    g[6] = 0.5f * (3.0f * z * z - 1.0f);
    g[7] = s3 * x * z;
    g[8] = 0.5f * s3 * (x * x - y * y);
    if (order < 3) return;
    const float c58 = 0.7905694f;  /* sqrt(5/8) */
    const float c15 = 3.8729833f;  /* sqrt(15) */
    const float c38 = 0.61237244f; /* sqrt(3/8) */
    g[9] = c58 * y * (3.0f * x * x - y * y);
    g[10] = c15 * x * y * z;
    g[11] = c38 * y * (5.0f * z * z - 1.0f);
    g[12] = 0.5f * z * (5.0f * z * z - 3.0f);
    g[13] = c38 * x * (5.0f * z * z - 1.0f);
    g[14] = 0.5f * c15 * z * (x * x - y * y);
    g[15] = c58 * x * (x * x - 3.0f * y * y);
}

void ambi_max_re(int order, float *w)
{
    /* w_n = P_n(cos(137.9 deg / (N + 1.51))), the closed-form max-rE
     * approximation for 3D (Zotter and Frank 2019, eq. 4.62). */
    float t = cosf(137.9f / ((float)order + 1.51f) * 3.14159265f / 180.0f);
    w[0] = 1.0f;
    if (order >= 1) w[1] = t;
    if (order >= 2) w[2] = 0.5f * (3.0f * t * t - 1.0f);
    if (order >= 3) w[3] = 0.5f * t * (5.0f * t * t - 3.0f);
}

#define AX (1.0f / 21.0f)
#define ED (4.0f / 105.0f)
#define CO (9.0f / 280.0f)
#define H 0.70710678f /* 1/sqrt(2) */
#define T 0.57735027f /* 1/sqrt(3) */

/* Lebedev 1976 (CREDITS.md): the axes, the edge midpoints and the cube
 * corners, exact for polynomials to degree 7, so products of harmonics up
 * to order 3 integrate exactly. */
static const ambi_point LEBEDEV26[26] = {
    {1, 0, 0, AX},   {-1, 0, 0, AX},  {0, 1, 0, AX},   {0, -1, 0, AX},  {0, 0, 1, AX},   {0, 0, -1, AX},
    {H, H, 0, ED},   {H, -H, 0, ED},  {-H, H, 0, ED},  {-H, -H, 0, ED}, {H, 0, H, ED},   {H, 0, -H, ED},
    {-H, 0, H, ED},  {-H, 0, -H, ED}, {0, H, H, ED},   {0, H, -H, ED},  {0, -H, H, ED},  {0, -H, -H, ED},
    {T, T, T, CO},   {T, T, -T, CO},  {T, -T, T, CO},  {T, -T, -T, CO}, {-T, T, T, CO},  {-T, T, -T, CO},
    {-T, -T, T, CO}, {-T, -T, -T, CO},
};

int ambi_lebedev26(const ambi_point **pts)
{
    *pts = LEBEDEV26;
    return 26;
}
