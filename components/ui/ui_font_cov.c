#include "ui.h"
#include "ui_font_cjk_table.h"

size_t ui_font_glyph_count(void)
{
    return (size_t)UI_FONT_CJK_ASCII_LEN + (size_t)UI_FONT_CJK_EXTRA_COUNT;
}

bool ui_font_has_codepoint(uint32_t cp)
{
    if (cp >= UI_FONT_CJK_ASCII_START &&
        cp - UI_FONT_CJK_ASCII_START <= UI_FONT_CJK_ASCII_RANGE_LEN) {
        return true;
    }
    if (cp < UI_FONT_CJK_EXTRA_START) return false;
    uint32_t rcp = cp - UI_FONT_CJK_EXTRA_START;
    if (rcp > UI_FONT_CJK_EXTRA_RANGE_LEN) return false;

    uint16_t key = (uint16_t)rcp;
    size_t lo = 0;
    size_t hi = UI_FONT_CJK_EXTRA_COUNT;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint16_t v = ui_font_cjk_unicode_list[mid];
        if (v == key) return true;
        if (v < key) lo = mid + 1;
        else hi = mid;
    }
    return false;
}
