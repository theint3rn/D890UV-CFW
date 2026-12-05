/* IMBE 7200x4400 bit prioritisation: which parameter b_m and which bit of it each of the 79 info bits after b0's
 * top 6 carries. Computed per frame from the bit allocation (imbe_ba_bits, imbe_hoba) instead of two 48 x 79 tables
 * (7.6 KB of flash): b2 bits 5..3, then a scan by bit position (high to low) over b3..b_L+1 for 39 bits, then all
 * voicing bits b1 (K, MSB first), b2 bits 2..1, the rest of the scan, b2 bit 0. Same order as mbelib's tables for
 * all 48 L (checked against them when the tables were dropped). */
#ifndef IMBE_ORDER_H
#define IMBE_ORDER_H
#include <stdint.h>
#include "imbe_tables.h"

static inline unsigned imbe_param_bits(int L9, int m)   /* bits of b_m, m = 3 .. L+1 */
{
    return m <= 7 ? imbe_ba_bits[L9][m - 3] : imbe_hoba_at(L9, m - 8);
}

static inline void imbe_bit_order(int L9, uint8_t om[79], uint8_t ob[79])
{
    int L = L9 + 9, K = L < 37 ? (L + 2) / 3 : 12, n = 0, scanned = 0;
    om[n] = 2; ob[n++] = 5; om[n] = 2; ob[n++] = 4; om[n] = 2; ob[n++] = 3;
    for(int pass = 0; pass < 2; pass++) {
        int skip = pass ? 39 : 0, s = 0;
        for(int k = 9; k >= 0; k--) {
            for(int m = 3; m <= L + 1; m++) {
                if((unsigned)k >= imbe_param_bits(L9, m)) { continue; }
                if(s++ < skip) { continue; }
                if(!pass && scanned == 39) { goto done; }
                om[n] = (uint8_t)m; ob[n++] = (uint8_t)k; scanned++;
            }
        }
    done:
        if(!pass) {
            for(int k = K - 1; k >= 0; k--) { om[n] = 1; ob[n++] = (uint8_t)k; }
            om[n] = 2; ob[n++] = 2; om[n] = 2; ob[n++] = 1;
        }
    }
    om[n] = 2; ob[n++] = 0;
}
#endif
