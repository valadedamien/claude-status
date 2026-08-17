#ifndef CLAUDE_STATUS_FONTS_H
#define CLAUDE_STATUS_FONTS_H

// Custom LVGL bitmap fonts, converted with lv_font_conv from the same
// Google Fonts used by the design mockup (_ds/organic-.../styles.css):
// Caprasimo for headings (clock, account names), Figtree for body text
// (session labels, status text, idle caption). ASCII printable + Latin-1
// supplement range, so French accents (é, è, à...) render correctly —
// unlike LVGL's built-in Montserrat, which is ASCII-only.
#include "lvgl.h"

LV_FONT_DECLARE(caprasimo_56)
LV_FONT_DECLARE(caprasimo_13)
LV_FONT_DECLARE(figtree_12)
LV_FONT_DECLARE(figtree_11)
LV_FONT_DECLARE(figtree_13_bold)

#endif
