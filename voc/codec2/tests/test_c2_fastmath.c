/* c2_fastmath.h against libm (double): pow on the post-filter's range, sincos on phase arguments, atan2 everywhere. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "c2_fastmath.h"

static int s_fail;
static void check(const char *what, double err, double lim)
{
    int ok = err <= lim;
    printf("%-34s max err %.2e (limit %.0e)  %s\n", what, err, lim, ok ? "ok" : "FAIL");
    if(!ok) { s_fail++; }
}

static unsigned s_rng = 777u;
static float u01(void) { s_rng = s_rng * 1103515245u + 12345u; return (float)((s_rng >> 8) & 0xFFFFFF) / 16777216.0f; }

int main(void)
{
    double e = 0;
    for(int i = 0; i < 1000000; i++) {
        float x = powf(10.0f, u01() * 24.0f - 12.0f);
        double r = pow((double)x, 0.4);
        double d = fabs(c2_powf_pos(x, 0.4f) - r) / r;
        if(d > e) { e = d; }
    }
    check("pow(x, 0.4), x 1e-12 .. 1e12, rel", e, 2e-6);
    double es = 0, ec = 0;
    for(int i = 0; i < 1000000; i++) {
        float x = (u01() * 2.0f - 1.0f) * (i & 1 ? 300.0f : 3.5f);
        float s, c;
        c2_sincosf(x, &s, &c);
        double ds = fabs(s - sin((double)x)), dc = fabs(c - cos((double)x));
        if(ds > es) { es = ds; }
        if(dc > ec) { ec = dc; }
    }
    check("sin, |x| <= 300, abs", es, 3e-7);
    check("cos, |x| <= 300, abs", ec, 3e-7);
    double ea = 0;
    for(int i = 0; i < 2000000; i++) {
        float y = (u01() * 2.0f - 1.0f) * powf(10.0f, u01() * 8 - 4), x = (u01() * 2.0f - 1.0f) * powf(10.0f, u01() * 8 - 4);
        if(i % 97 == 0) { x = 0; }
        if(i % 89 == 0) { y = 0; }
        double d = fabs(c2_atan2f(y, x) - atan2((double)y, (double)x));
        if(d > ea) { ea = d; }
    }
    check("atan2, random signs and scales, abs", ea, 3e-7);
    int sz = c2_atan2f(0.0f, 0.0f) == 0.0f && c2_atan2f(0.0f, -1.0f) > 3.14f && c2_atan2f(-0.0f, -1.0f) < -3.14f;
    check("atan2 zeros / axis", sz ? 0 : 1, 0);
    printf("%s\n", s_fail ? "c2_fastmath: FAIL" : "c2_fastmath: PASS");
    return s_fail != 0;
}
