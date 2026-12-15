/*
 * museStopWatch: LVGL fonts whose glyph bitmaps sit in a single flash
 * partition (msw_font, MSWF v2 container), mapped in place on first use
 * (muse_font_part.c). The firmware runs from PSRAM, so bitmaps in the image
 * would take that much PSRAM.
 *
 * A generated font (tools/muse/split_cjk_noto_jp_font.py) defines
 * MSW_FONT_ID, MSW_FONT_BITMAP_SIZE and MSW_FONT_BITMAP_HASH, includes this,
 * puts MSW_FONT_PART_DEFINE(font_dsc) before its lv_font_t, and uses
 * msw_font_get_glyph_dsc as the font's get_glyph_dsc.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

LV_FONT_DECLARE(muse_font_cjk_noto_jp_16)
LV_FONT_DECLARE(muse_font_cjk_noto_jp_20)
LV_FONT_DECLARE(muse_font_cjk_noto_jp_24)

/* Pick the Noto Sans JP size (16 / 20 / 24 px) whose kanji height best matches
 * `base` (chosen from base->line_height). */
const lv_font_t *muse_font_cjk_jp_for(const lv_font_t *base);

/* The bitmaps for entry `id` inside the msw_font partition, or NULL when the
 * partition is missing or holds another pack (wrong size or hash). The
 * partition is mapped once; each id is verified once. Any task may call it. */
const uint8_t *muse_font_part_map(uint32_t id, uint32_t size, uint32_t hash);

#define MSW_FONT_PART_DEFINE(dsc)                                                                           \
    static bool msw_font_get_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *out,                     \
                                       uint32_t letter, uint32_t next)                                      \
    {                                                                                                       \
        if (!(dsc).glyph_bitmap) {                                                                          \
            (dsc).glyph_bitmap = muse_font_part_map(MSW_FONT_ID, MSW_FONT_BITMAP_SIZE, MSW_FONT_BITMAP_HASH); \
            if (!(dsc).glyph_bitmap) {                                                                      \
                return false;                                                                               \
            }                                                                                               \
        }                                                                                                   \
        return lv_font_get_glyph_dsc_fmt_txt(font, out, letter, next);                                      \
    }

#ifdef __cplusplus
}
#endif
