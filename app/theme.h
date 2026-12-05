/* Colour themes (both radios). The UI draws with the roles of gfx/gfx.h (C_* names = g_theme[TH_*]); this module fills
 * g_theme from a built-in preset or from the codeplug theme record (section 17, written by the CPS; layout in
 * cfw_cps/docs/CODEPLUG.md "Theme"). Generator and presets: cfw_cps/cps/theme.py (app/theme_presets.h is generated).
 * Default = the cfw colours before themes existed, so the default screens are unchanged. */
#ifndef CFW_THEME_H
#define CFW_THEME_H
#include <stdint.h>
#include <stdbool.h>

enum { TH_SEL_CUSTOM = 0, TH_SEL_DEFAULT, TH_SEL_DARK, TH_SEL_LIGHT, TH_SEL_CONTRAST, TH_SEL_N };
#define CP_SEC_THEME   17u
#define CP_THEME_SIZE  64u

void        theme_refresh(void);           /* (re)load the selected theme: boot, CPS write, menu (rset_theme()) */
int         theme_active(void);            /* preset in use (TH_SEL_*; custom falls back to default when bad) */
bool        theme_custom_ok(void);         /* the codeplug has a valid theme record */
int         theme_codeplug_select(void);   /* the record's select byte, -1 = no valid record */
const char *theme_name(int sel);
#endif
