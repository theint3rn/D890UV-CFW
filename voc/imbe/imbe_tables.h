/* IMBE 7200x4400 dequantisation tables (imbe_tables.c, generated from mbelib, ISC). Index [L-9]. */
#ifndef IMBE_TABLES_H
#define IMBE_TABLES_H
#include <stdint.h>

extern const float   imbe_quantstep[10];   /* step for B bits: [B-1] */
extern const float   imbe_standdev[9];     /* std dev of DCT coefficient k: [k-2] */
extern const float   imbe_b2[64];          /* G1 (b2) codebook */
extern const uint8_t imbe_ba_bits[48][5];  /* bits of b3..b7 (G2..G6) */
extern const float   imbe_ba_step[48][5];  /* step of b3..b7 */
extern const uint8_t imbe_hoba_pk[636];   /* bits of b8.. (higher-order DCT coefficients), packed: imbe_hoba_at() */
static inline unsigned imbe_hoba_at(int L9, int i)     /* = mbelib hoba[L9][i] */
{
    if ((unsigned)i > (unsigned)(L9 + 2)) return 0;
    unsigned n = (unsigned)(L9 * (L9 + 5) / 2 + i);
    return (imbe_hoba_pk[n >> 1] >> ((n & 1u) * 4u)) & 15u;
}
/* bit prioritisation (info bit 6+i -> b_m, bit): computed by imbe_order.h, no table */
extern const uint8_t imbe_ji[48][6];       /* residual block lengths J_1..J_6 */

#endif
