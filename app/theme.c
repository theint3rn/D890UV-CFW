/* Colour themes: see theme.h. */
#include <string.h>
#include "theme.h"
#include "theme_presets.h"
#include "gfx.h"
#include "cfwcp.h"
#include "rset.h"
#include "dbg.h"

_Static_assert(TH_N == 25, "theme_presets.h and the codeplug record hold 25 roles (cfw_cps/cps/theme.py ROLES)");

static const uint16_t k_presets[TH_SEL_N - 1][TH_N] = { TH_PRESET_DEFAULT, TH_PRESET_DARK, TH_PRESET_LIGHT, TH_PRESET_CONTRAST };
static const char *const k_names[TH_SEL_N] = TH_PRESET_NAMES;
uint16_t g_theme[TH_N] = TH_PRESET_DEFAULT;
static int s_active = TH_SEL_DEFAULT;

/* section 17 record: u16 version 1, u8 count 25, u8 flags, u32 base, u16 colors[25], u8 select, u8 pad, u32 CRC-32 of 0..59 */
static const uint8_t *record(void)
{
    uint32_t n = 0;
    const uint8_t *r = cfwcp_valid() ? cfwcp_section(CP_SEC_THEME, CP_THEME_SIZE, &n) : NULL;
    if(!r || n < 1u) { return NULL; }
    uint32_t crc;
    memcpy(&crc, r + 60, 4);
    if(r[0] != 1u || r[1] != 0u || r[2] != TH_N || crc != cfwcp_crc32(r, 60)) { return NULL; }
    return r;
}

bool theme_custom_ok(void) { return record() != NULL; }
int theme_codeplug_select(void) { const uint8_t *r = record(); return r ? (r[58] < TH_SEL_N ? r[58] : TH_SEL_CUSTOM) : -1; }
int theme_active(void) { return s_active; }
const char *theme_name(int sel) { return sel >= 0 && sel < TH_SEL_N ? k_names[sel] : "?"; }

void theme_refresh(void)
{
    int sel = rset_theme();
    const uint8_t *r = sel == TH_SEL_CUSTOM ? record() : NULL;
    uint16_t t[TH_N];
    if(r) {
        memcpy(t, r + 8, sizeof t);
    } else {
        if(sel == TH_SEL_CUSTOM || sel < 0 || sel >= TH_SEL_N) {
            if(sel == TH_SEL_CUSTOM) { dbg_puts("theme: no valid codeplug theme, default used\n"); }
            sel = TH_SEL_DEFAULT;
        }
        memcpy(t, k_presets[sel - 1], sizeof t);
    }
    s_active = sel;
    if(memcmp(t, g_theme, sizeof t) != 0) {
        memcpy(g_theme, t, sizeof t);
        gfx_palette_reset();                       /* PAL8 boards: drop the old colours; every board: full redraw */
    }
}
