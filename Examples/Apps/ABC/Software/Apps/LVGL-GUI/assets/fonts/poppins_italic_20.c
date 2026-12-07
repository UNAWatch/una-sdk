/*******************************************************************************
 * Size: 20 px
 * Bpp: 2
 * Opts: --font Examples/Apps/Timer/Software/Apps/TouchGFX-GUI/assets/fonts/Poppins-Italic.ttf --size 20 --bpp 2 --format lvgl --no-compress -r 0x45,0x4E,0x53,0x57 -o Examples/Apps/ABC/Software/Apps/LVGL-GUI/assets/fonts/poppins_italic_20.c
 ******************************************************************************/

#ifdef LV_LVGL_H_INCLUDE_SIMPLE
#include "lvgl.h"
#else
#include "lvgl/lvgl.h"
#endif

#ifndef POPPINS_ITALIC_20
#define POPPINS_ITALIC_20 1
#endif

#if POPPINS_ITALIC_20

/*-----------------
 *    BITMAPS
 *----------------*/

/*Store the image of the glyphs*/
static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {
    /* U+0045 "E" */
    0x3, 0xff, 0xf4, 0x1e, 0x55, 0x40, 0x74, 0x0,
    0x2, 0xc0, 0x0, 0xf, 0x0, 0x0, 0x3c, 0x0,
    0x0, 0xff, 0xf8, 0x7, 0x95, 0x40, 0x2d, 0x0,
    0x0, 0xb0, 0x0, 0x3, 0xc0, 0x0, 0xf, 0x0,
    0x0, 0x3d, 0x55, 0x1, 0xff, 0xfc, 0x0,

    /* U+004E "N" */
    0x3, 0xc0, 0x0, 0xf0, 0x7e, 0x0, 0xe, 0x7,
    0xf0, 0x1, 0xe0, 0xbb, 0x80, 0x1d, 0xf, 0x3c,
    0x2, 0xc0, 0xf1, 0xd0, 0x3c, 0xe, 0xf, 0x3,
    0xc1, 0xd0, 0x74, 0x38, 0x2d, 0x3, 0xc7, 0x42,
    0xc0, 0x2d, 0xb4, 0x3c, 0x0, 0xfb, 0x3, 0xc0,
    0xb, 0xf0, 0x38, 0x0, 0x3e, 0x7, 0x40, 0x2,
    0xe0,

    /* U+0053 "S" */
    0x0, 0xbf, 0x80, 0x1f, 0xab, 0xd0, 0xf0, 0x7,
    0xc3, 0x80, 0x9, 0xf, 0x0, 0x0, 0x3f, 0x0,
    0x0, 0x2f, 0xd0, 0x0, 0x1b, 0xf0, 0x0, 0x2,
    0xf0, 0x0, 0x3, 0xc3, 0x80, 0xf, 0xf, 0x0,
    0x3c, 0x1f, 0xab, 0xc0, 0x1b, 0xf8, 0x0,

    /* U+0057 "W" */
    0x3c, 0x0, 0x3d, 0x0, 0x2d, 0x3c, 0x0, 0x7d,
    0x0, 0x3c, 0x3c, 0x0, 0xfe, 0x0, 0xb4, 0x2c,
    0x1, 0xee, 0x0, 0xf0, 0x2c, 0x3, 0xce, 0x1,
    0xd0, 0x2d, 0x7, 0x4f, 0x3, 0xc0, 0x1d, 0xb,
    0xf, 0x7, 0x40, 0x1d, 0xd, 0xf, 0xb, 0x0,
    0xe, 0x2c, 0xb, 0xe, 0x0, 0xe, 0x38, 0xb,
    0x2c, 0x0, 0xe, 0xb0, 0x7, 0x78, 0x0, 0xf,
    0xe0, 0x7, 0xf0, 0x0, 0xf, 0xc0, 0x3, 0xe0,
    0x0, 0xb, 0x80, 0x3, 0xc0, 0x0
};


/*---------------------
 *  GLYPH DESCRIPTION
 *--------------------*/

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {
    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0} /* id = 0 reserved */,
    {.bitmap_index = 0, .adv_w = 164, .box_w = 11, .box_h = 14, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 39, .adv_w = 225, .box_w = 14, .box_h = 14, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 88, .adv_w = 186, .box_w = 11, .box_h = 14, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 127, .adv_w = 312, .box_w = 20, .box_h = 14, .ofs_x = 1, .ofs_y = 0}
};

/*---------------------
 *  CHARACTER MAPPING
 *--------------------*/

static const uint16_t unicode_list_0[] = {
    0x0, 0x9, 0xe, 0x12
};

/*Collect the unicode lists and glyph_id offsets*/
static const lv_font_fmt_txt_cmap_t cmaps[] =
{
    {
        .range_start = 69, .range_length = 19, .glyph_id_start = 1,
        .unicode_list = unicode_list_0, .glyph_id_ofs_list = NULL, .list_length = 4, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY
    }
};



/*--------------------
 *  ALL CUSTOM DATA
 *--------------------*/

#if LVGL_VERSION_MAJOR == 8
/*Store all the custom data of the font*/
static  lv_font_fmt_txt_glyph_cache_t cache;
#endif

#if LVGL_VERSION_MAJOR >= 8
static const lv_font_fmt_txt_dsc_t font_dsc = {
#else
static lv_font_fmt_txt_dsc_t font_dsc = {
#endif
    .glyph_bitmap = glyph_bitmap,
    .glyph_dsc = glyph_dsc,
    .cmaps = cmaps,
    .kern_dsc = NULL,
    .kern_scale = 0,
    .cmap_num = 1,
    .bpp = 2,
    .kern_classes = 0,
    .bitmap_format = 0,
#if LVGL_VERSION_MAJOR == 8
    .cache = &cache
#endif
};



/*-----------------
 *  PUBLIC FONT
 *----------------*/

/*Initialize a public general font descriptor*/
#if LVGL_VERSION_MAJOR >= 8
const lv_font_t poppins_italic_20 = {
#else
lv_font_t poppins_italic_20 = {
#endif
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,    /*Function pointer to get glyph's data*/
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,    /*Function pointer to get glyph's bitmap*/
    .line_height = 14,          /*The maximum line height required by the font*/
    .base_line = 0,             /*Baseline measured from the bottom of the line*/
#if !(LVGL_VERSION_MAJOR == 6 && LVGL_VERSION_MINOR == 0)
    .subpx = LV_FONT_SUBPX_NONE,
#endif
#if LV_VERSION_CHECK(7, 4, 0) || LVGL_VERSION_MAJOR >= 8
    .underline_position = -1,
    .underline_thickness = 1,
#endif
    .dsc = &font_dsc,          /*The custom font data. Will be accessed by `get_glyph_bitmap/dsc` */
#if LV_VERSION_CHECK(8, 2, 0) || LVGL_VERSION_MAJOR >= 9
    .fallback = NULL,
#endif
    .user_data = NULL,
};



#endif /*#if POPPINS_ITALIC_20*/

