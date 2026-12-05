/* RAM framebuffer (160x128 RGB565, panel coordinates) + dirty-rectangle flush to the LCD. */
#ifndef CFW_GFX_H
#define CFW_GFX_H
#include <stdint.h>
#include <stdbool.h>

#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
/* fixed colours (stock colour lists, anything that must not follow the theme) */
#define K_BLACK  RGB(0, 0, 0)
#define K_WHITE  RGB(255, 255, 255)
#define K_GREY   RGB(110, 110, 110)
#define K_DGREY  RGB(40, 40, 48)
#define K_BLUE   RGB(30, 80, 200)
#define K_CYAN   RGB(0, 200, 220)
#define K_GREEN  RGB(40, 200, 60)
#define K_YELLOW RGB(250, 210, 0)
#define K_ORANGE RGB(255, 140, 0)
#define K_RED    RGB(230, 30, 30)

/* Theme roles (app/theme.c fills g_theme; order = cfw_cps/cps/theme.py ROLES, default = the K_ colour in brackets).
 * UI code draws with these names, never with K_ or RGB() values. */
enum { TH_BG, TH_TEXT, TH_DIM, TH_ACCENT, TH_VALUE, TH_HEADER, TH_TITLE, TH_HEADER_TEXT, TH_BAR, TH_BAR_TEXT, TH_HL,
       TH_HL_TEXT, TH_RX, TH_TX, TH_WARN, TH_MODE_OK, TH_MODE_PART, TH_MODE_NO, TH_BADGE_OFF, TH_BADGE_TEXT, TH_TX_TEXT,
       TH_ICON, TH_ICON_OFF, TH_POPUP, TH_LINE, TH_N };
extern uint16_t g_theme[TH_N];
#define C_BLACK      g_theme[TH_BG]            /* background [black] */
#define C_WHITE      g_theme[TH_TEXT]          /* text [white] */
#define C_GREY       g_theme[TH_DIM]           /* dim text [grey] */
#define C_CYAN       g_theme[TH_ACCENT]        /* accent, info popups [cyan] */
#define C_YELLOW     g_theme[TH_VALUE]         /* highlighted values [yellow] */
#define C_BLUE       g_theme[TH_HEADER]        /* header / status bar [blue] */
#define C_DGREY      g_theme[TH_LINE]          /* separator lines [dark grey] */
#define C_GREEN      g_theme[TH_RX]            /* RX / OK [green] */
#define C_RED        g_theme[TH_TX]            /* TX / error [red] */
#define C_ORANGE     g_theme[TH_WARN]          /* warning [orange] */
#define C_TITLE      g_theme[TH_TITLE]         /* header title [yellow] */
#define C_HDR_TXT    g_theme[TH_HEADER_TEXT]   /* clock, volts, icons on the header [white] */
#define C_BAR        g_theme[TH_BAR]           /* soft-key bar [dark grey] */
#define C_BAR_TXT    g_theme[TH_BAR_TEXT]      /* soft-key text [white] */
#define C_HL         g_theme[TH_HL]            /* list highlight [cyan] */
#define C_HL_TXT     g_theme[TH_HL_TEXT]       /* text on the highlight [black] */
#define C_MODE_OK    g_theme[TH_MODE_OK]       /* mode badge / RX badge with carrier [green] */
#define C_MODE_PART  g_theme[TH_MODE_PART]     /* [orange] */
#define C_MODE_NO    g_theme[TH_MODE_NO]       /* [red] */
#define C_BADGE_OFF  g_theme[TH_BADGE_OFF]     /* RX badge, no carrier [grey] */
#define C_BADGE_TXT  g_theme[TH_BADGE_TEXT]    /* text on the RX / mode badges [black] */
#define C_TX_TXT     g_theme[TH_TX_TEXT]       /* text on the TX badge [white] */
#define C_ICON       g_theme[TH_ICON]          /* battery frame [white] */
#define C_ICON_OFF   g_theme[TH_ICON_OFF]      /* empty battery segment [dark grey] */
#define C_POPUP      g_theme[TH_POPUP]         /* popup background [black] */

void gfx_clear(uint16_t c);
void gfx_rect(int x, int y, int w, int h, uint16_t c);          /* filled */
void gfx_frame(int x, int y, int w, int h, uint16_t c);         /* outline */
int  gfx_text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int scale);   /* returns end x */
int  gfx_text_width(const char *s, int scale);
void gfx_text_center(int y, const char *s, uint16_t fg, uint16_t bg, int scale);
void gfx_flush(void);                                           /* push the dirty area */
void gfx_invalidate(void);
void gfx_palette_reset(void);                                   /* theme changed: full redraw (PAL8: palette rebuilt) */

/* tiny formatting helpers (no libc printf) */
char *fmt_u(char *p, uint32_t v, int min_digits);
char *fmt_s(char *p, const char *s);
char *fmt_hex(char *p, uint32_t v, int digits);

#endif
