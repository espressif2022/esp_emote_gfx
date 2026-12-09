/*
 * SPDX-FileCopyrightText: 2024-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * NOTE: This file contains code derived from LVGL v8.4
 * Copyright (c) 2024 LVGL LLC
 * Used for Unicode glyph index search and font format decoding
 */

/*********************
 *      INCLUDES
 *********************/
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include "esp_log.h"
#include "esp_check.h"
#define GFX_LOG_MODULE GFX_LOG_MODULE_FONT_LV
#include "common/gfx_log_priv.h"
#include "widget/gfx_font_lvgl.h"
#include "widget/font/gfx_font_priv.h"

/**********************
 *  STATIC VARIABLES
 **********************/

static const char *TAG = "font_lv";

/**********************
 *   STATIC PROTOTYPES
 **********************/

static int unicode_list_compare(const void *ref, const void *element);
static void *lv_use_utils_bsearch(const void *key, const void *base, uint32_t n, uint32_t size,
                                  int (*cmp)(const void *pRef, const void *pElement));

static uint32_t gfx_font_lv_get_glyph_index(const lv_font_t *font, uint32_t unicode);
static bool gfx_font_lv_get_glyph_dsc(gfx_font_handle_t font_adapter, void *glyph_dsc, uint32_t unicode, uint32_t unicode_next);
static const uint8_t *gfx_font_lv_get_glyph_bitmap(gfx_font_handle_t font_adapter, uint32_t unicode, void *glyph_dsc);
static int gfx_font_lv_get_glyph_width(gfx_font_handle_t font_adapter, uint32_t unicode);
static int gfx_font_lv_get_line_height(gfx_font_handle_t font_adapter);
static int gfx_font_lv_get_base_line(gfx_font_handle_t font_adapter);
static uint8_t gfx_font_lv_get_pixel_value(gfx_font_handle_t font_adapter, const uint8_t *bitmap, int32_t x, int32_t y, int32_t box_w);
static int gfx_font_lv_adjust_baseline_offset(gfx_font_handle_t font_adapter, void *glyph_dsc);
static int gfx_font_lv_get_advance_width(gfx_font_handle_t font_adapter, void *glyph_dsc);

static void *malloc_cpy(void *src, size_t sz);
static void addr_add(void **addr, uintptr_t add);

/**********************
 *   STATIC FUNCTIONS
 **********************/

static void *malloc_cpy(void *src, size_t sz)
{
    void *p = malloc(sz);
    if (!p) {
        GFX_LOGE(TAG, "load lvgl font: allocate memory failed");
        return NULL;
    }
    memcpy(p, src, sz);
    return p;
}

static void addr_add(void **addr, uintptr_t add)
{
    if (*addr) {
        *addr = (void *)((uintptr_t) * addr + add);
    }
}

static int unicode_list_compare(const void *ref, const void *element)
{
    uint16_t ref_val = *(const uint16_t *)ref;
    uint16_t element_val = *(const uint16_t *)element;

    if (ref_val < element_val) {
        return -1;
    }
    if (ref_val > element_val) {
        return 1;
    }
    return 0;
}

static void *lv_use_utils_bsearch(const void *key, const void *base, uint32_t n, uint32_t size,
                                  int (*cmp)(const void *pRef, const void *pElement))
{
    const char *middle;
    int32_t c;

    for (middle = base; n != 0;) {
        middle += (n / 2) * size;
        if ((c = (*cmp)(key, middle)) > 0) {
            n    = (n / 2) - ((n & 1) == 0);
            base = (middle += size);
        } else if (c < 0) {
            n /= 2;
            middle = base;
        } else {
            return (char *)middle;
        }
    }
    return NULL;
}

/**********************
 *   INTERNAL FONT INTERFACE FUNCTIONS
 **********************/

static uint32_t gfx_font_lv_get_glyph_index(const lv_font_t *font, uint32_t unicode)
{
    if (!font) {
        return 0;
    }

    const lv_font_fmt_txt_dsc_t *dsc = font->dsc;

    for (uint16_t i = 0; i < dsc->cmap_num; i++) {
        const lv_font_fmt_txt_cmap_t *cmap = &dsc->cmaps[i];

        uint32_t rcp = unicode - cmap->range_start;
        if (rcp > cmap->range_length) {
            continue;
        }

        if (cmap->type == LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY) {
            if (unicode >= cmap->range_start &&
                    unicode < cmap->range_start + cmap->range_length) {
                return cmap->glyph_id_start + (unicode - cmap->range_start);
            }
        } else if (cmap->type == LV_FONT_FMT_TXT_CMAP_FORMAT0_FULL) {
            const uint8_t *gid_ofs_8 = cmap->glyph_id_ofs_list;
            return cmap->glyph_id_start + gid_ofs_8[rcp];
        } else if (cmap->type == LV_FONT_FMT_TXT_CMAP_SPARSE_TINY) {
            if (cmap->unicode_list && cmap->list_length > 0) {
                uint16_t key = (uint16_t)rcp;
                uint16_t *found = (uint16_t *)lv_use_utils_bsearch(&key, cmap->unicode_list, cmap->list_length,
                                  sizeof(cmap->unicode_list[0]), unicode_list_compare);
                if (found) {
                    uintptr_t offset = found - cmap->unicode_list;
                    return cmap->glyph_id_start + offset;
                }
            }
        } else if (dsc->cmaps[i].type == LV_FONT_FMT_TXT_CMAP_SPARSE_FULL) {
            uint16_t key = rcp;
            uint16_t *p = lv_use_utils_bsearch(&key, dsc->cmaps[i].unicode_list, dsc->cmaps[i].list_length,
                                               sizeof(dsc->cmaps[i].unicode_list[0]), unicode_list_compare);

            if (p) {
                uintptr_t ofs = p - dsc->cmaps[i].unicode_list;
                const uint16_t *gid_ofs_16 = dsc->cmaps[i].glyph_id_ofs_list;
                return dsc->cmaps[i].glyph_id_start + gid_ofs_16[ofs];
            }
        }
    }

    return 0;
}

static bool gfx_font_lv_get_glyph_dsc(gfx_font_handle_t font_adapter, void *glyph_dsc, uint32_t unicode, uint32_t unicode_next)
{
    if (!font_adapter || !glyph_dsc) {
        return false;
    }

    const lv_font_t *lvgl_font = (const lv_font_t *)font_adapter->font;
    if (!lvgl_font || !lvgl_font->dsc) {
        return false;
    }

    uint32_t glyph_index = gfx_font_lv_get_glyph_index(lvgl_font, unicode);
    if (glyph_index == 0) {
        return false;
    }

    const lv_font_fmt_txt_dsc_t *dsc = lvgl_font->dsc;
    if (glyph_index >= 65536 || !dsc->glyph_dsc) {
        return false;
    }

    const lv_font_fmt_txt_glyph_dsc_t *src_glyph = &dsc->glyph_dsc[glyph_index];

    gfx_glyph_dsc_t *out_glyph = (gfx_glyph_dsc_t *)glyph_dsc;
    out_glyph->bitmap_index = src_glyph->bitmap_index;
    out_glyph->adv_w = src_glyph->adv_w;
    out_glyph->box_w = src_glyph->box_w;
    out_glyph->box_h = src_glyph->box_h;
    out_glyph->ofs_x = src_glyph->ofs_x;
    out_glyph->ofs_y = src_glyph->ofs_y;

    return true;
}

static const uint8_t *gfx_font_lv_get_glyph_bitmap(gfx_font_handle_t font_adapter, uint32_t unicode, void *glyph_dsc)
{
    if (!font_adapter || !font_adapter->font) {
        return NULL;
    }

    lv_font_t *lvgl_font = (lv_font_t *)font_adapter->font;
    gfx_glyph_dsc_t *glyph = (gfx_glyph_dsc_t *)glyph_dsc;

    lv_font_fmt_txt_dsc_t *dsc = (lv_font_fmt_txt_dsc_t *)lvgl_font->dsc;
    if (!dsc || !dsc->glyph_bitmap) {
        return NULL;
    }

    return &dsc->glyph_bitmap[glyph->bitmap_index];
}

static int gfx_font_lv_get_glyph_width(gfx_font_handle_t font_adapter, uint32_t unicode)
{
    if (!font_adapter || !font_adapter->font) {
        return -1;
    }

    gfx_glyph_dsc_t glyph_dsc;

    if (!gfx_font_lv_get_glyph_dsc(font_adapter, &glyph_dsc, unicode, 0)) {
        return -1;
    }

    int advance_pixels = (glyph_dsc.adv_w >> 4);
    int actual_width = glyph_dsc.box_w + glyph_dsc.ofs_x;
    return (advance_pixels > actual_width) ? advance_pixels : actual_width;
}

static int gfx_font_lv_get_line_height(gfx_font_handle_t font_adapter)
{
    const lv_font_t *lvgl_font = (const lv_font_t *)font_adapter->font;
    return lvgl_font->line_height;
}

static int gfx_font_lv_get_base_line(gfx_font_handle_t font_adapter)
{
    const lv_font_t *lvgl_font = (const lv_font_t *)font_adapter->font;
    return lvgl_font->base_line;
}

static uint8_t gfx_font_lv_get_pixel_value(gfx_font_handle_t font_adapter, const uint8_t *bitmap, int32_t x, int32_t y, int32_t box_w)
{
    const lv_font_t *lvgl_font = (const lv_font_t *)font_adapter->font;
    if (!bitmap || x < 0 || y < 0 || x >= box_w) {
        return 0;
    }

    uint8_t bpp = 1;
    if (lvgl_font && lvgl_font->dsc) {
        const lv_font_fmt_txt_dsc_t *dsc = (const lv_font_fmt_txt_dsc_t *)lvgl_font->dsc;
        bpp = dsc->bpp;
    }

    uint8_t pixel_value = 0;

    if (bpp == 1) {
        uint32_t bit_index = y * box_w + x;
        uint32_t byte_index = bit_index / 8;
        uint8_t bit_pos = bit_index % 8;
        pixel_value = (bitmap[byte_index] >> (7 - bit_pos)) & 0x01;
        pixel_value = pixel_value ? 255 : 0;
    } else if (bpp == 2) {
        uint32_t bit_index = (y * box_w + x) * 2;
        uint32_t byte_index = bit_index / 8;
        uint8_t bit_pos = bit_index % 8;
        pixel_value = (bitmap[byte_index] >> (6 - bit_pos)) & 0x03;
        pixel_value = pixel_value * 85;
    } else if (bpp == 4) {
        uint32_t bit_index = (y * box_w + x) * 4;
        uint32_t byte_index = bit_index / 8;
        uint8_t bit_pos = bit_index % 8;
        if (bit_pos == 0) {
            pixel_value = (bitmap[byte_index] >> 4) & 0x0F;
        } else {
            pixel_value = bitmap[byte_index] & 0x0F;
        }
        pixel_value = pixel_value * 17;
    } else if (bpp == 8) {
        pixel_value = bitmap[y * box_w + x];
    }

    return pixel_value;
}

static int gfx_font_lv_adjust_baseline_offset(gfx_font_handle_t font_adapter, void *glyph_dsc)
{
    const lv_font_t *lvgl_font = (const lv_font_t *)font_adapter->font;
    if (!lvgl_font) {
        GFX_LOGE(TAG, "query lvgl font: lvgl font is NULL");
        return 0;
    }

    gfx_glyph_dsc_t *dsc = (gfx_glyph_dsc_t *)glyph_dsc;

    int line_height = gfx_font_lv_get_line_height(font_adapter);
    int base_line = gfx_font_lv_get_base_line(font_adapter);
    int adjusted_ofs_y = line_height - base_line - dsc->box_h - dsc->ofs_y;

    return adjusted_ofs_y;
}

static int gfx_font_lv_get_advance_width(gfx_font_handle_t font_adapter, void *glyph_dsc)
{
    if (!font_adapter || !glyph_dsc) {
        return 0;
    }

    gfx_glyph_dsc_t *dsc = (gfx_glyph_dsc_t *)glyph_dsc;
    int advance_pixels = (dsc->adv_w >> 4);
    int actual_width = dsc->box_w + dsc->ofs_x;
    return (advance_pixels > actual_width) ? advance_pixels : actual_width;
}

/**********************
 *   PUBLIC FUNCTIONS
 **********************/

bool gfx_is_lvgl_font(const void *font)
{
    if (!font) {
        return false;
    }

    const lv_font_t *lvgl_font = (const lv_font_t *)font;

    if (lvgl_font->line_height > 0 && lvgl_font->line_height < 1000 &&
            lvgl_font->base_line >= 0 && lvgl_font->base_line <= lvgl_font->line_height &&
            lvgl_font->dsc != NULL) {

        const lv_font_fmt_txt_dsc_t *dsc = (const lv_font_fmt_txt_dsc_t *)lvgl_font->dsc;
        if (dsc->glyph_bitmap != NULL && dsc->glyph_dsc != NULL &&
                dsc->cmaps != NULL && dsc->cmap_num > 0 && dsc->cmap_num < 100) {
            return true;
        }
    }

    return false;
}

void gfx_font_lv_init_adapter(gfx_font_handle_t font_adapter, const void *font)
{
    font_adapter->font = (void *)font;
    font_adapter->get_glyph_dsc = gfx_font_lv_get_glyph_dsc;
    font_adapter->get_glyph_bitmap = gfx_font_lv_get_glyph_bitmap;
    font_adapter->get_glyph_width = gfx_font_lv_get_glyph_width;
    font_adapter->get_line_height = gfx_font_lv_get_line_height;
    font_adapter->get_base_line = gfx_font_lv_get_base_line;
    font_adapter->get_pixel_value = gfx_font_lv_get_pixel_value;
    font_adapter->adjust_baseline_offset = gfx_font_lv_adjust_baseline_offset;
    font_adapter->get_advance_width = gfx_font_lv_get_advance_width;
}

/**********************
 *   BINARY FONT CREATION FUNCTIONS
 **********************/

/*
 * The following code (gfx_font_lv_load_from_binary and gfx_font_lv_delete)
 * is derived from 78/xiaozhi-fonts project.
 * Original source: https://github.com/78/xiaozhi-fonts
 */

/* The asset pack stores the ESP32, little-endian LVGL 9 font layout.
 * Offsets are relative to their containing header, not runtime pointers. */
typedef struct {
    uint32_t callbacks[3];
    int32_t line_height;
    int32_t base_line;
    uint8_t flags;
    int8_t underline_position;
    int8_t underline_thickness;
    uint8_t reserved;
    uint32_t descriptor_offset;
} gfx_bin_font_header_t;

typedef struct {
    uint32_t bitmap_offset;
    uint32_t glyph_offset;
    uint32_t cmap_offset;
    uint32_t kern_offset;
    uint16_t kern_scale;
    uint16_t format;
    uint8_t stride;
} gfx_bin_font_descriptor_t;

lv_font_t *gfx_font_lv_load_from_binary(uint8_t *bin_addr)
{
    if (!bin_addr) {
        GFX_LOGE(TAG, "load lvgl font: binary address is NULL");
        return NULL;
    }

    gfx_bin_font_header_t header;
    memcpy(&header, bin_addr, sizeof(header));
    if (!header.descriptor_offset || header.line_height <= 0) {
        return NULL;
    }

    lv_font_t *font = calloc(1, sizeof(*font));
    if (!font) {
        return NULL;
    }

    font->get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt;
    font->get_glyph_bitmap = lv_font_get_bitmap_fmt_txt;

    font->line_height = header.line_height;
    font->base_line = header.base_line;
    font->subpx = header.flags & 3;
    font->kerning = (header.flags >> 2) & 1;
    font->underline_position = header.underline_position;
    font->underline_thickness = header.underline_thickness;
#if LV_VERSION_CHECK(9, 3, 0)
    font->static_bitmap = (header.flags >> 3) & 1;
#endif

    bin_addr += header.descriptor_offset;
    gfx_bin_font_descriptor_t descriptor;
    memcpy(&descriptor, bin_addr, sizeof(descriptor));
    lv_font_fmt_txt_dsc_t *dsc = calloc(1, sizeof(*dsc));
    if (!dsc) {
        free(font);
        return NULL;
    }
    font->dsc = dsc;

    dsc->glyph_bitmap = bin_addr + descriptor.bitmap_offset;
    dsc->glyph_dsc = (const lv_font_fmt_txt_glyph_dsc_t *)(bin_addr + descriptor.glyph_offset);
    dsc->kern_scale = descriptor.kern_scale;
    dsc->cmap_num = descriptor.format & 0x1ff;
    dsc->bpp = (descriptor.format >> 9) & 0xf;
    dsc->kern_classes = (descriptor.format >> 13) & 1;
    dsc->bitmap_format = descriptor.format >> 14;
#if LV_VERSION_CHECK(9, 3, 0)
    dsc->stride = descriptor.stride;
#endif

    if (dsc->cmap_num) {
        uint8_t *cmaps_addr = bin_addr + descriptor.cmap_offset;
        dsc->cmaps = (lv_font_fmt_txt_cmap_t *)malloc(sizeof(lv_font_fmt_txt_cmap_t) * dsc->cmap_num);
        if (!dsc->cmaps) {
            GFX_LOGE(TAG, "load lvgl font: allocate cmaps failed");
            free(dsc);
            free(font);
            return NULL;
        }

        uint8_t *ptr = cmaps_addr;
        for (int i = 0; i < dsc->cmap_num; i++) {
            lv_font_fmt_txt_cmap_t *cm = (lv_font_fmt_txt_cmap_t *)&dsc->cmaps[i];
            cm->range_start = *(uint32_t *)ptr;
            ptr += 4;
            cm->range_length = *(uint16_t *)ptr;
            ptr += 2;
            cm->glyph_id_start = *(uint16_t *)ptr;
            ptr += 2;
            cm->unicode_list = (const uint16_t *)(*(uint32_t *)ptr);
            ptr += 4;
            cm->glyph_id_ofs_list = (const void *)(*(uint32_t *)ptr);
            ptr += 4;
            cm->list_length = *(uint16_t *)ptr;
            ptr += 2;
            cm->type = (lv_font_fmt_txt_cmap_type_t) * (uint8_t *)ptr;
            ptr += 1;
            ptr += 1; // padding

            addr_add((void **)&cm->unicode_list, (uintptr_t)cmaps_addr);
            addr_add((void **)&cm->glyph_id_ofs_list, (uintptr_t)cmaps_addr);
        }
    }

    if (descriptor.kern_offset) {
        uint8_t *kern_addr = bin_addr + descriptor.kern_offset;
        if (dsc->kern_classes == 1) {
            lv_font_fmt_txt_kern_classes_t *kcl = (lv_font_fmt_txt_kern_classes_t *)malloc_cpy(kern_addr, sizeof(lv_font_fmt_txt_kern_classes_t));
            if (!kcl) {
                if (dsc->cmaps) {
                    free((void *)dsc->cmaps);
                }
                free(dsc);
                free(font);
                return NULL;
            }
            dsc->kern_dsc = kcl;
            addr_add((void **)&kcl->class_pair_values, (uintptr_t)kern_addr);
            addr_add((void **)&kcl->left_class_mapping, (uintptr_t)kern_addr);
            addr_add((void **)&kcl->right_class_mapping, (uintptr_t)kern_addr);
        } else if (dsc->kern_classes == 0) {
            lv_font_fmt_txt_kern_pair_t *kp = (lv_font_fmt_txt_kern_pair_t *)malloc_cpy(kern_addr, sizeof(lv_font_fmt_txt_kern_pair_t));
            if (!kp) {
                if (dsc->cmaps) {
                    free((void *)dsc->cmaps);
                }
                free(dsc);
                free(font);
                return NULL;
            }
            dsc->kern_dsc = kp;
            addr_add((void **)&kp->glyph_ids, (uintptr_t)kern_addr);
            addr_add((void **)&kp->values, (uintptr_t)kern_addr);
        }
    }

    return font;
}

void gfx_font_lv_delete(lv_font_t *font)
{
    if (!font) {
        return;
    }

    lv_font_fmt_txt_dsc_t *dsc = (lv_font_fmt_txt_dsc_t *)font->dsc;
    if (dsc) {
        if (dsc->cmaps) {
            free((void *)dsc->cmaps);
        }
        if (dsc->kern_dsc) {
            free((void *)dsc->kern_dsc);
        }
        free((void *)dsc);
    }
    free((void *)font);
}
