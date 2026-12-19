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
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The script families in the Lambda Noto set. LATIN is also the primary font
 * for digits and ordinary punctuation. */
typedef enum {
    LAMBDA_FONTS_SCRIPT_LATIN = 0,
    LAMBDA_FONTS_SCRIPT_TC,
    LAMBDA_FONTS_SCRIPT_JP,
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

/* Initialize the normalized wrapper fonts. Safe to call more than once;
 * resolver calls also initialize lazily. Call it on the UI task before another
 * task can query the resolver. */
void lambda_fonts_init(void);

bool lambda_fonts_is_han(uint32_t cp);
bool lambda_fonts_is_kana(uint32_t cp);
bool lambda_fonts_is_thai(uint32_t cp);
lambda_fonts_scripts_t lambda_fonts_scan(const char *text);

/* Primary script for `text`: JP when kana is present, TH when Thai is present,
 * TC for other CJK, otherwise Latin. */
lambda_fonts_script_t lambda_fonts_classify(const char *text);

/* Noto Sans Latin primary at `px`, with a script fallback chain selected from
 * `text`: JP for kana, TH for Thai, TC otherwise, and JP as the fallback for
 * Han glyphs missing from TC. At a given size every script wrapper reports the
 * same normalized line height and base line. `px` is 16 or 20. */
const lv_font_t *lambda_fonts_resolve(const char *text, int px);

/* Just the script chain for `text`, or NULL when it is Latin-only. Useful for
 * appending the CJK/Thai fallback to an existing UI font (#13) and for
 * compositors that resolve glyphs themselves (#12). */
const lv_font_t *lambda_fonts_script_chain(const char *text, int px);

/* A script's normalized font with its script fallback chain (TC/JP/TH).
 * LATIN returns the Latin primary wrapper. */
const lv_font_t *lambda_fonts_script_font(lambda_fonts_script_t script, int px);

/* Text size setting order matches MUSE_TEXT_XSMALL..MUSE_TEXT_XLARGE:
 * XSMALL/SMALL -> 16 px, MEDIUM/LARGE -> 20 px, XLARGE -> 16 px doubled. */
lambda_fonts_size_t lambda_fonts_size_for_text_setting(int setting);

/* The shared normalized metrics for a pixel size. */
int lambda_fonts_line_height(int px);
int lambda_fonts_base_line(int px);

#ifdef __cplusplus
}
#endif
