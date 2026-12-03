/* 14 px Twemoji image glyphs used as the final fallback for UI text fonts. */
#include "lvgl.h"
#include <stdint.h>

extern const uint16_t lv_emoji_count;
extern const uint32_t lv_emoji_cps[];
extern const lv_image_dsc_t lv_emoji_img[];

#define EMOJI_PX 14
#define FLAG_BASE 0xF0000u

static bool zero_width(uint32_t u)
{
    return u == 0x200D || u == 0xFE0E || u == 0xFE0F || u == 0x20E3 ||
           (u >= 0x1F3FB && u <= 0x1F3FF) || (u >= 0xE0020 && u <= 0xE007F);
}

static int find_glyph(uint32_t u)
{
    if (lv_emoji_count == 0 || u < lv_emoji_cps[0] || u > lv_emoji_cps[lv_emoji_count - 1]) return -1;
    int lo = 0, hi = (int)lv_emoji_count - 1;
    while (lo <= hi) {
        const int mid = lo + (hi - lo) / 2;
        if (lv_emoji_cps[mid] < u) lo = mid + 1;
        else if (lv_emoji_cps[mid] > u) hi = mid - 1;
        else return mid;
    }
    return -1;
}

bool lv_font_emoji_has_codepoint(uint32_t codepoint)
{
    return find_glyph(codepoint) >= 0;
}

static bool emoji_get_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *g,
                                uint32_t u, uint32_t next)
{
    LV_UNUSED(next);
    g->is_placeholder = 0;
    g->ofs_x = 0;
    if (zero_width(u)) {
        g->adv_w = g->box_w = g->box_h = 0;
        g->ofs_y = 0;
        g->format = LV_FONT_GLYPH_FORMAT_NONE;
        return true;
    }
    const int i = find_glyph(u);
    if (i < 0) return false;
    g->adv_w = EMOJI_PX + 2;
    g->box_w = g->box_h = EMOJI_PX;
    g->ofs_x = 1;
    g->ofs_y = (int16_t)(intptr_t)font->user_data;
    g->format = LV_FONT_GLYPH_FORMAT_IMAGE;
    g->gid.src = &lv_emoji_img[i];
    return true;
}

static const void *emoji_get_bitmap(lv_font_glyph_dsc_t *g, lv_draw_buf_t *buf)
{
    LV_UNUSED(buf);
    return g->gid.src;
}

#define EMOJI_FONT(name, lh, bl) \
    const lv_font_t name = { \
        .get_glyph_dsc = emoji_get_glyph_dsc, \
        .get_glyph_bitmap = emoji_get_bitmap, \
        .line_height = (lh), .base_line = (bl), \
        .user_data = (void *)(intptr_t)(((lh) - (bl)) - EMOJI_PX - ((lh) - EMOJI_PX) / 2), \
    }

EMOJI_FONT(lv_font_emoji_10, 11, 2);
EMOJI_FONT(lv_font_emoji_12, 15, 3);
EMOJI_FONT(lv_font_emoji_14, 17, 3);
EMOJI_FONT(lv_font_emoji_16, 18, 3);
