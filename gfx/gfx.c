#include <string.h>
#include "gfx.h"
#include "hal.h"

extern const uint8_t g_font5x7[95][7];
typedef uint32_t __attribute__((may_alias)) u32a;      /* word access to pixel rows without breaking aliasing rules */

/* Draw into `back`; gfx_flush() diffs it against `front` (= what the panel shows) and sends only the
 * bounding box of changed pixels. Lets the UI redraw everything each frame without bus traffic. */
#ifdef CFW_GFX_PAL8
/* small-RAM boards (D168UV): the back buffer holds 8-bit indexes into a palette of the RGB565 colours in use (the
 * UI draws a handful of solid colours, so every colour stays exact); half the RAM of an RGB565 buffer. The palette
 * fills as colours are first drawn; when all 256 entries are taken, entries no pixel uses any more are freed, and
 * only if that frees none is the nearest existing colour used. Needs CFW_GFX_ROWHASH and lcd_blit_pal8(). */
static uint8_t back[LCD_H][LCD_W] __attribute__((aligned(4)));   /* rows hashed as words */
static uint16_t s_pal[256];
static uint16_t s_npal;
static uint8_t s_last_i;
static uint32_t s_pal_gen;                             /* bumped when a freed entry gets a new colour */
void lcd_blit_pal8(int x0, int y0, int x1, int y1, const uint8_t *fb, int stride, const uint16_t *pal);

static int pal_dist(uint16_t a, uint16_t b)
{
    int dr = (int)(a >> 11) - (int)(b >> 11), dg = (int)((a >> 5) & 63) - (int)((b >> 5) & 63), db = (int)(a & 31) - (int)(b & 31);
    return 4 * dr * dr + dg * dg + 4 * db * db;
}

static uint8_t pal_index(uint16_t c)
{
    if(s_npal && s_pal[s_last_i] == c) { return s_last_i; }
    for(unsigned i = 0; i < s_npal; i++) {
        if(s_pal[i] == c) { s_last_i = (uint8_t)i; return s_last_i; }
    }
    if(s_npal == 256) {                                /* full: keep only the entries still on screen */
        static uint8_t used[32];
        memset(used, 0, sizeof used);
        used[s_last_i >> 3] |= (uint8_t)(1u << (s_last_i & 7));   /* the caller may still hold the previous index */
        for(int y = 0; y < LCD_H; y++) {
            for(int x = 0; x < LCD_W; x++) { used[back[y][x] >> 3] |= (uint8_t)(1u << (back[y][x] & 7)); }
        }
        for(unsigned i = 0; i < 256; i++) {
            if(!(used[i >> 3] & (1u << (i & 7)))) { s_pal[i] = c; s_pal_gen++; s_last_i = (uint8_t)i; return s_last_i; }
        }
        unsigned best = 0;
        for(unsigned i = 1; i < 256; i++) { if(pal_dist(s_pal[i], c) < pal_dist(s_pal[best], c)) { best = i; } }
        s_last_i = (uint8_t)best;
        return s_last_i;
    }
    s_pal[s_npal] = c;
    s_last_i = (uint8_t)s_npal++;
    return s_last_i;
}
#define PIX_T uint8_t
#define PIX(c) pal_index(c)
#else
static uint16_t back[LCD_H][LCD_W] __attribute__((aligned(4)));   /* rows compared / filled as words */
#define PIX_T uint16_t
#define PIX(c) (c)
#endif
#ifndef CFW_GFX_ROWHASH
static uint16_t front[LCD_H][LCD_W] __attribute__((aligned(4)));
#else
/* small-RAM boards (D168UV): one hash per row instead of a copy of the panel; changed rows go out whole */
static uint32_t s_rowhash[LCD_H];
#endif
static bool s_force;

#ifdef CFW_GFX_PAL8
static bool s_pal_reset;
#endif
void gfx_clear(uint16_t c)
{
#ifdef CFW_GFX_PAL8
    if(s_pal_reset) {                                  /* theme changed: start the palette again with this screen */
        s_pal_reset = false;
        s_npal = 0;
        s_last_i = 0;
        s_pal_gen++;
    }
#endif
    gfx_rect(0, 0, LCD_W, LCD_H, c);
}

static void rect_v(int x, int y, int w, int h, PIX_T v)
{
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > LCD_W ? LCD_W : x + w, y1 = y + h > LCD_H ? LCD_H : y + h;
    for(int j = y0; j < y1; j++) {
#ifdef CFW_GFX_PAL8
        PIX_T *p = &back[j][x0];
        int n = x1 - x0;
        for(; n > 0 && ((uintptr_t)p & 3u); n--) { *p++ = v; }      /* then four pixels per word store */
        u32a *w = (u32a *)(void *)p; uint32_t v4 = (uint32_t)v * 0x01010101u;
        for(; n >= 4; n -= 4) { *w++ = v4; }
        for(p = (PIX_T *)(void *)w; n > 0; n--) { *p++ = v; }
#else
        PIX_T *p = &back[j][x0];
        int n = x1 - x0;
        if(n > 0 && ((uintptr_t)p & 2u)) { *p++ = v; n--; }          /* then two pixels per word store */
        u32a *w = (u32a *)(void *)p; uint32_t v2 = (uint32_t)v | ((uint32_t)v << 16);
        for(; n >= 2; n -= 2) { *w++ = v2; }
        if(n) { *(PIX_T *)(void *)w = v; }
#endif
    }
}

void gfx_rect(int x, int y, int w, int h, uint16_t c)
{
    if(w <= 0 || h <= 0 || x >= LCD_W || y >= LCD_H || x + w <= 0 || y + h <= 0) { return; }
    rect_v(x, y, w, h, PIX(c));
}

void gfx_frame(int x, int y, int w, int h, uint16_t c)
{
    gfx_rect(x, y, w, 1, c);
    gfx_rect(x, y + h - 1, w, 1, c);
    gfx_rect(x, y, 1, h, c);
    gfx_rect(x + w - 1, y, 1, h, c);
}

int gfx_text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int scale)
{
    PIX_T vf = PIX(fg), vb = PIX(bg);                  /* colour lookup once per string */
    for(; *s; s++) {
        unsigned ch = (unsigned char)*s;
        const uint8_t *g = g_font5x7[(ch >= 0x20 && ch <= 0x7E) ? ch - 0x20 : '?' - 0x20];
        if(x >= 0 && y >= 0 && x + 6 * scale <= LCD_W && y + 8 * scale <= LCD_H) {
            /* glyph cell fully on screen: write the rows directly (same pixels as the clipped path below) */
            if(scale == 1) {                                /* the common case, unrolled */
                for(int r = 0; r < 8; r++) {
                    uint32_t bits = r < 7 ? g[r] : 0;
                    PIX_T *p = &back[y + r][x];
                    p[0] = (bits & 0x10u) ? vf : vb; p[1] = (bits & 0x08u) ? vf : vb; p[2] = (bits & 0x04u) ? vf : vb;
                    p[3] = (bits & 0x02u) ? vf : vb; p[4] = (bits & 0x01u) ? vf : vb; p[5] = vb;
                }
                x += 6;
                continue;
            }
            for(int r = 0; r < 8; r++) {
                uint8_t bits = r < 7 ? g[r] : 0;
                for(int k = 0; k < scale; k++) {
                    PIX_T *p = &back[y + r * scale + k][x];
                    for(int c = 0; c < 6; c++) {
                        PIX_T v = (c < 5 && (bits & (0x10 >> c))) ? vf : vb;
                        for(int q = 0; q < scale; q++) { *p++ = v; }
                    }
                }
            }
            x += 6 * scale;
            continue;
        }
        for(int r = 0; r < 8; r++) {
            uint8_t bits = r < 7 ? g[r] : 0;
            for(int c = 0; c < 6; c++) {
                bool on = c < 5 && (bits & (0x10 >> c));
                rect_v(x + c * scale, y + r * scale, scale, scale, on ? vf : vb);
            }
        }
        x += 6 * scale;
    }
    return x;
}

int gfx_text_width(const char *s, int scale)
{
    int n = 0;
    while(*s++) { n++; }
    return n * 6 * scale;
}

void gfx_text_center(int y, const char *s, uint16_t fg, uint16_t bg, int scale)
{
    gfx_text((LCD_W - gfx_text_width(s, scale)) / 2, y, s, fg, bg, scale);
}

void gfx_invalidate(void) { s_force = true; }

/* The palette is rebuilt at the next gfx_clear() (every screen starts with one): until then the old indexes keep their
 * colours, so a frame drawn half before and half after the change is still valid. */
void gfx_palette_reset(void)
{
#ifdef CFW_GFX_PAL8
    s_pal_reset = true;
#endif
    s_force = true;
}

#ifdef CFW_GFX_ROWHASH
static uint32_t row_hash(const PIX_T *r)
{
    uint32_t h = 2166136261u;
#if defined(CFW_GFX_PAL8) && (LCD_W % 4) == 0
    const u32a *w = (const u32a *)(const void *)r;     /* 4 pixels per step (rows are word aligned) */
    for(int x = 0; x < LCD_W / 4; x++) { h = (h ^ w[x]) * 16777619u; h ^= h >> 15; }
#else
    for(int x = 0; x < LCD_W; x++) { h = (h ^ r[x]) * 16777619u; }
#endif
#ifdef CFW_GFX_PAL8
    h = (h ^ s_pal_gen) * 16777619u;                   /* a freed index got a new colour: every row goes out again */
#endif
    return h;
}

void gfx_flush(void)
{
    int y0 = -1;
    for(int y = 0; y <= LCD_H; y++) {
        bool changed = false;
        if(y < LCD_H) {
            uint32_t h = row_hash(back[y]);
            changed = h != s_rowhash[y] || s_force;
            s_rowhash[y] = h;
        }
        if(changed && y0 < 0) { y0 = y; }
#ifdef CFW_GFX_PAL8
        if(!changed && y0 >= 0) { lcd_blit_pal8(0, y0, LCD_W - 1, y - 1, &back[0][0], LCD_W, s_pal); y0 = -1; }
#else
        if(!changed && y0 >= 0) { lcd_blit(0, y0, LCD_W - 1, y - 1, &back[0][0], LCD_W); y0 = -1; }
#endif
    }
    s_force = false;
}
#else
void gfx_flush(void)
{
    int x0 = LCD_W, y0 = LCD_H, x1 = -1, y1 = -1;
    for(int y = 0; y < LCD_H; y++) {
        if(!s_force && (LCD_W % 2) == 0) {                     /* unchanged row: word compare (newlib memcmp is bytewise) */
            const u32a *a = (const u32a *)(const void *)back[y], *b = (const u32a *)(const void *)front[y];
            int k = 0;
            while(k < LCD_W / 2 && a[k] == b[k]) { k++; }
            if(k == LCD_W / 2) { continue; }
        }
        for(int x = 0; x < LCD_W; x++) {
            if(back[y][x] != front[y][x] || s_force) {
                front[y][x] = back[y][x];
                if(x < x0) { x0 = x; }
                if(x > x1) { x1 = x; }
                if(y < y0) { y0 = y; }
                if(y > y1) { y1 = y; }
            }
        }
    }
    s_force = false;
    if(x1 >= 0) { lcd_blit(x0, y0, x1, y1, &front[0][0], LCD_W); }
}
#endif

char *fmt_u(char *p, uint32_t v, int min_digits)
{
    char t[12];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while(v);
    while(n < min_digits) { t[n++] = '0'; }
    while(n) { *p++ = t[--n]; }
    *p = 0;
    return p;
}

char *fmt_s(char *p, const char *s)
{
    while(*s) { *p++ = *s++; }
    *p = 0;
    return p;
}

char *fmt_hex(char *p, uint32_t v, int digits)
{
    for(int i = digits - 1; i >= 0; i--) { *p++ = "0123456789ABCDEF"[(v >> (4 * i)) & 0xF]; }
    *p = 0;
    return p;
}
