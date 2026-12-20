/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sdkconfig.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The script families in the Lambda Noto set. LATIN is also the primary font
 * for digits and ordinary punctuation. Kana and Japanese text use the TC
 * family: TC includes kana and common CJK forms, though some Japanese
 * shinjitai glyphs remain unsupported. */
typedef enum {
    LAMBDA_FONTS_SCRIPT_LATIN = 0,
    LAMBDA_FONTS_SCRIPT_TC,
    LAMBDA_FONTS_SCRIPT_THAI,
} lambda_fonts_script_t;

/* What non-Latin scripts a UTF-8 string contains. */
typedef struct {
    bool han;    /* CJK ideographs */
    bool kana;   /* hiragana, katakana (including halfwidth) */
    bool thai;   /* Thai letters, vowels and combining marks */
    bool cjk;    /* any CJK ideograph, kana, punctuation or fullwidth form */
} lambda_fonts_scripts_t;

/* A target pixel size and its magnification. Extra large is 16 px doubled. */
typedef struct {
    int px;      /* 16 or 20 */
    int scale;   /* 1, or 2 for Extra large */
} lambda_fonts_size_t;

/* Where a scaled label's LVGL transform pivots. */
typedef enum {
    LAMBDA_FONTS_PIVOT_TOP_LEFT = 0,
    LAMBDA_FONTS_PIVOT_CENTER,
    LAMBDA_FONTS_PIVOT_TOP_CENTER,
    LAMBDA_FONTS_PIVOT_BOTTOM_CENTER,
} lambda_fonts_pivot_t;

/* How resolve_words() gets span `index`: a pointer and byte length, not
 * necessarily NUL-terminated. */
typedef const char *(*lambda_fonts_word_t)(void *ctx, int index, size_t *len);

#if CONFIG_LAMBDA_FONTS_ENABLE

/* Initialize the normalized wrapper fonts. Safe to call more than once;
 * resolver calls also initialize lazily. Call it on the UI task before another
 * task can query the resolver. */
void lambda_fonts_init(void);

bool lambda_fonts_is_han(uint32_t cp);
bool lambda_fonts_is_kana(uint32_t cp);
bool lambda_fonts_is_thai(uint32_t cp);
lambda_fonts_scripts_t lambda_fonts_scan(const char *text);
lambda_fonts_scripts_t lambda_fonts_scan_n(const char *text, size_t len);

/* Primary script for `text`: TH when Thai is present, TC for other CJK
 * including kana/Japanese, otherwise Latin. */
lambda_fonts_script_t lambda_fonts_classify(const char *text);

/* Noto Sans Latin primary at `px`, with a script fallback chain selected from
 * `text`: TC for CJK including kana/Japanese, TH for Thai. The TC->TH and
 * TH->TC chains keep mixed lines drawing; TC has no Japanese-only fallback, so
 * shinjitai glyphs missing from TC remain unsupported. At a given size every
 * script wrapper reports the same normalized line height and base line. `px`
 * is 16 or 20. */
const lv_font_t *lambda_fonts_resolve(const char *text, int px);

/* As lambda_fonts_resolve(), from already-scanned script content. */
const lv_font_t *lambda_fonts_resolve_scripts(lambda_fonts_scripts_t scripts, int px);

/* As lambda_fonts_resolve(), scanning `count` spans (a live-call subtitle's
 * revealed words, for example). */
const lv_font_t *lambda_fonts_resolve_words(int count, lambda_fonts_word_t word, void *ctx, int px);

/* Just the script chain for `text`, or NULL when it is Latin-only. Useful for
 * appending the CJK/Thai fallback to an existing UI font (#13) and for
 * compositors that resolve glyphs themselves (#12). */
const lv_font_t *lambda_fonts_script_chain(const char *text, int px);

/* Text size setting order matches MUSE_TEXT_XSMALL..MUSE_TEXT_XLARGE:
 * XSMALL/SMALL -> 16 px, MEDIUM/LARGE -> 20 px, XLARGE -> 16 px doubled. */
lambda_fonts_size_t lambda_fonts_size_for_text_setting(int setting);

/* The shared normalized line height for a pixel size (each font wrapper also
 * reports the same base line). */
int lambda_fonts_line_height(int px);

/* Label surfaces keep the existing primary font for Latin text and wrap it
 * with the 16 px Noto script fallback when `text` has Han, kana or Thai. The
 * wrapper keeps `primary`'s line height and base line and any existing
 * fallback; passing a font this function returned returns the same wrapper.
 * The cache is bounded; if it or its chain copies are exhausted, the shared
 * Noto script chain is returned rather than unwrapped primary (so fallback is
 * never silently lost). */
const lv_font_t *lambda_fonts_label_font(const char *text, const lv_font_t *primary);

/* Wrap an app UI `primary` font with the shared Traditional Chinese->Thai
 * Noto fallback chain selected by `px`: the 16 px chain below 20 and the
 * 20 px chain at or above. The wrapper keeps `primary`'s line height and base
 * line. Returns NULL when `primary` is NULL. Lookups are cached by primary
 * pointer and size bucket (at most eight wrappers), so repeated calls return
 * the same pointer; on cache exhaustion the shared chain head is returned,
 * never the bare primary. */
const lv_font_t *lambda_fonts_app_font(const lv_font_t *primary, int px);

/* Set a label's font and logical box, and magnify it around `pivot` for the
 * Text size setting's scale (1 or 2). width/height are the label's unscaled
 * dimensions; 0 leaves that dimension unchanged. */
void lambda_fonts_style_scaled_label(lv_obj_t *label, const lv_font_t *font, int logical_w, int logical_h, int scale,
                                     lambda_fonts_pivot_t pivot);

/* The caption pager's current size and font callback. The UI calls these from
 * its small pager hook; the pager itself stays in muse_chat_text.c. */
void lambda_fonts_pager_configure(lambda_fonts_size_t size);
const lv_font_t *lambda_fonts_pager_font(const char *text);

#else

/* With Lambda fonts off, existing UI primaries are returned unchanged and
 * the scaled-label helper stays a plain LVGL style call (scale 1). */
static inline const lv_font_t *lambda_fonts_label_font(const char *text, const lv_font_t *primary)
{
    (void)text;
    return primary;
}

static inline const lv_font_t *lambda_fonts_app_font(const lv_font_t *primary, int px)
{
    (void)px;
    return primary;
}

static inline void lambda_fonts_style_scaled_label(lv_obj_t *label, const lv_font_t *font, int logical_w,
                                                    int logical_h, int scale, lambda_fonts_pivot_t pivot)
{
    if (!label) {
        return;
    }
    if (scale < 1) {
        scale = 1;
    }
    if (font) {
        lv_obj_set_style_text_font(label, font, 0);
    }
    if (logical_w > 0) {
        lv_obj_set_width(label, logical_w);
    }
    if (logical_h > 0) {
        lv_obj_set_height(label, logical_h);
    }
    lv_obj_set_style_transform_scale_x(label, scale * 256, 0);
    lv_obj_set_style_transform_scale_y(label, scale * 256, 0);
    int px = 0, py = 0;
    switch (pivot) {
    case LAMBDA_FONTS_PIVOT_CENTER:
        px = logical_w / 2;
        py = logical_h / 2;
        break;
    case LAMBDA_FONTS_PIVOT_TOP_CENTER:
        px = logical_w / 2;
        break;
    case LAMBDA_FONTS_PIVOT_BOTTOM_CENTER:
        px = logical_w / 2;
        py = logical_h;
        break;
    case LAMBDA_FONTS_PIVOT_TOP_LEFT:
    default:
        break;
    }
    lv_obj_set_style_transform_pivot_x(label, px, 0);
    lv_obj_set_style_transform_pivot_y(label, py, 0);
}

#endif

#ifdef __cplusplus
}
#endif
