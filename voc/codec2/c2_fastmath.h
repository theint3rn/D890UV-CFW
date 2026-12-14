/*
 * c2_fastmath.h - cheap single-precision pow / sincos / atan2 for the Codec 2 decoder (cfw, CFW_C2_FAST).
 *
 * lpc_post_filter() raises 256 spectrum samples per 10 ms to a fixed power (beta = 0.2): newlib's powf took ~250
 * instructions per call there, 6 % of the CPU on M17 receive; the phase synthesis (phase.c) and synthesise() (sine.c)
 * take a sin, a cos and an atan2 per harmonic (~3 %). These are polynomial versions: pow relative error ~1e-6,
 * sin / cos / atan2 absolute ~1e-7 .. 3e-7 (tests/test_c2_fastmath.c), well inside the Codec 2 vector tolerances
 * (tests/test_c2_vectors.c). Inputs outside the ranges they are made for go to libm.
 *
 * Copyright (C) 2026 cfw contributors. GPL-3.0-or-later (cfw own code, see README.md).
 */
#ifndef C2_FASTMATH_H
#define C2_FASTMATH_H

#include <math.h>
#include <stdint.h>
#include <string.h>

/* log2(x), x positive normal: x = m * 2^e with m in [sqrt(1/2), sqrt(2)), log2(m) = 2/ln2 * atanh(t), t = (m-1)/(m+1),
 * |t| <= 0.1716; series to t^9 (next term < 4e-10). */
static inline float c2_log2f_pos(float x)
{
    uint32_t b;
    memcpy(&b, &x, 4);
    int e = (int)(b >> 23) - 127;
    b = (b & 0x007FFFFFu) | 0x3F800000u;               /* m in [1, 2) */
    float m;
    memcpy(&m, &b, 4);
    if(m > 1.41421356f) { m *= 0.5f; e++; }
    float t = (m - 1.0f) / (m + 1.0f), t2 = t * t;
    float s = t * (2.88539008f + t2 * (0.961796694f + t2 * (0.577078016f + t2 * (0.412198583f + t2 * 0.320598898f))));
    return (float)e + s;
}

/* 2^y, |y| < 125: y = n + f, f in [-0.5, 0.5], 2^f by its Taylor series to f^7 (relative error < 1e-8) */
static inline float c2_exp2f(float y)
{
    int ni = (int)(y + 128.5f) - 128;                  /* round(y); no floorf (a libm call on the M4F) */
    float n = (float)ni, f = y - n;
    float p = 1.0f + f * (0.693147181f + f * (0.240226507f + f * (0.0555041087f + f * (0.00961812911f
              + f * (0.00133335581f + f * (0.000154035304f + f * 0.0000152527338f))))));
    uint32_t b = (uint32_t)(ni + 127) << 23;
    float s;
    memcpy(&s, &b, 4);
    return p * s;
}

/* x^y for positive finite normal x and a result in the normal range, else powf */
static inline float c2_powf_pos(float x, float y)
{
    if(!(x >= 1.17549435e-38f && x <= 3.40282347e+38f)) { return powf(x, y); }
    float l = y * c2_log2f_pos(x);
    if(!(l > -125.0f && l < 125.0f)) { return powf(x, y); }
    return c2_exp2f(l);
}

/* sin and cos of x, |x| < 1e4 (else libm): x = k pi/2 + r, |r| <= pi/4 (Cody-Waite, 3-part pi/2: exact k * part 1),
 * cephes single-precision polynomials on r (abs error ~1e-7 for the phase arguments here, |x| < ~300) */
static inline void c2_sincosf(float x, float *s, float *c)
{
    if(!(x > -1e4f && x < 1e4f)) { *s = sinf(x); *c = cosf(x); return; }
    int k = (int)(x * 0.636619772f + 8192.5f) - 8192;   /* round(x 2/pi), |x 2/pi| < 6400; no floorf */
    float kf = (float)k;
    float r = ((x - kf * 1.5703125f) - kf * 4.83751296997070312e-4f) - kf * 7.54978995489188216e-8f;
    float r2 = r * r;
    float sr = r + r * r2 * (-1.6666654611e-1f + r2 * (8.3321608736e-3f + r2 * -1.9515295891e-4f));
    float cr = 1.0f - 0.5f * r2 + r2 * r2 * (4.166664568298827e-2f + r2 * (-1.388731625493765e-3f + r2 * 2.443315711809948e-5f));
    switch(k & 3) {
    case 0: *s = sr; *c = cr; break;
    case 1: *s = cr; *c = -sr; break;
    case 2: *s = -sr; *c = -cr; break;
    default: *s = -cr; *c = sr; break;
    }
}

/* atan2(y, x) as libm for finite inputs (atan2(0, 0) = 0 with the signs of the zeros); cephes atanf polynomial
 * after reduction to |z| <= tan(pi/8) (abs error ~1e-7) */
static inline float c2_atan2f(float y, float x)
{
    float ax = fabsf(x), ay = fabsf(y);
    if(!(ax <= 3.4e38f && ay <= 3.4e38f)) { return atan2f(y, x); }
    if(ax == 0 && ay == 0) { return atan2f(y, x); }
    int swap = ay > ax;
    float t = swap ? ax / ay : ay / ax;          /* 0 .. 1 */
    float base = 0, z = t;
    if(t > 0.414213562f) { base = 0.785398163f; z = (t - 1.0f) / (t + 1.0f); }
    float z2 = z * z;
    float a = base + z + z * z2 * (-3.33329491539e-1f + z2 * (1.99777106478e-1f + z2 * (-1.38776856032e-1f + z2 * 8.05374449538e-2f)));
    if(swap) { a = 1.57079633f - a; }
    if(x < 0) { a = 3.14159265f - a; }
    return y < 0 || (y == 0 && signbit(y)) ? -a : a;
}

#endif
