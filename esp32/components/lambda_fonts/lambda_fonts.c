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

#include "lambda_fonts.h"

#include <string.h>

LV_FONT_DECLARE(lambda_font_latin_16)
LV_FONT_DECLARE(lambda_font_latin_20)
LV_FONT_DECLARE(lambda_font_tc_16)
LV_FONT_DECLARE(lambda_font_tc_20)
LV_FONT_DECLARE(lambda_font_jp_16)
LV_FONT_DECLARE(lambda_font_jp_20)
LV_FONT_DECLARE(lambda_font_thai_16)
LV_FONT_DECLARE(lambda_font_thai_20)

#define SIZES 2
#define SCRIPTS 4   /* LATIN, TC, JP, THAI */

typedef struct {
    lv_font_t font;
} wrapper_t;

/* One normalized Latin primary per size and script classification, plus the
 * script-only chains that follow it. Each chain is linear, never cyclic. */
static wrapper_t s_heads[SIZES][SCRIPTS];
static wrapper_t s_chains[SIZES][3][3];   /* [size][primary TC/JP/TH][position] */
static int s_line_height[SIZES];
static int s_base_line[SIZES];
static bool s_ready;

static const lv_font_t *raw_font(int size, lambda_fonts_script_t script)
{
    static const lv_font_t *const FONTS[SIZES][SCRIPTS] = {
        { &lambda_font_latin_16, &lambda_font_tc_16, &lambda_font_jp_16, &lambda_font_thai_16 },
        { &lambda_font_latin_20, &lambda_font_tc_20, &lambda_font_jp_20, &lambda_font_thai_20 },
    };
    return FONTS[size][script];
}

static void copy_normalized(lv_font_t *dst, const lv_font_t *raw, int size)
{
    *dst = *raw;
    dst->line_height = s_line_height[size];
    dst->base_line = s_base_line[size];
    dst->fallback = NULL;
}

void lambda_fonts_init(void)
{
    if (s_ready) {
        return;
    }
    for (int size = 0; size < SIZES; size++) {
        int line = 0, base = 0;
        for (int script = 0; script < SCRIPTS; script++) {
            const lv_font_t *raw = raw_font(size, script);
            line = raw->line_height > line ? raw->line_height : line;
            base = raw->base_line > base ? raw->base_line : base;
        }
        s_line_height[size] = line;
        s_base_line[size] = base;
    }
    static const int ORDER[3][3] = {
        { LAMBDA_FONTS_SCRIPT_TC, LAMBDA_FONTS_SCRIPT_JP, LAMBDA_FONTS_SCRIPT_THAI },
        { LAMBDA_FONTS_SCRIPT_JP, LAMBDA_FONTS_SCRIPT_TC, LAMBDA_FONTS_SCRIPT_THAI },
        { LAMBDA_FONTS_SCRIPT_THAI, LAMBDA_FONTS_SCRIPT_TC, LAMBDA_FONTS_SCRIPT_JP },
    };
    for (int size = 0; size < SIZES; size++) {
        copy_normalized(&s_heads[size][LAMBDA_FONTS_SCRIPT_LATIN].font,
                        raw_font(size, LAMBDA_FONTS_SCRIPT_LATIN), size);
        for (int primary = 0; primary < 3; primary++) {
            for (int pos = 0; pos < 3; pos++) {
                copy_normalized(&s_chains[size][primary][pos].font,
                                raw_font(size, (lambda_fonts_script_t)ORDER[primary][pos]), size);
            }
            for (int pos = 0; pos < 3; pos++) {
                if (pos + 1 < 3) {
                    s_chains[size][primary][pos].font.fallback = &s_chains[size][primary][pos + 1].font;
                }
            }
            lambda_fonts_script_t script = (lambda_fonts_script_t)(primary + 1);
            copy_normalized(&s_heads[size][script].font,
                            raw_font(size, LAMBDA_FONTS_SCRIPT_LATIN), size);
            s_heads[size][script].font.fallback = &s_chains[size][primary][0].font;
        }
    }
    s_ready = true;
}

static int size_index(int px)
{
    return px == 20 ? 1 : 0;
}

/* The UTF-8 code point at s, and its byte length in *len; -1 for a broken
 * sequence (advanced by one byte). */
static int32_t decode(const char *s, size_t *len)
{
    const unsigned char *u = (const unsigned char *)s;
    if (u[0] < 0x80) {
        *len = 1;
        return u[0];
    }
    if ((u[0] & 0xC0) == 0x80) {
        *len = 1;
        return -1;
    }
    size_t n = u[0] >= 0xF0 ? 4 : u[0] >= 0xE0 ? 3 : 2;
    int32_t cp = u[0] & (0x7F >> n);
    size_t i = 1;
    for (; i < n && (u[i] & 0xC0) == 0x80; i++) {
        cp = cp << 6 | (u[i] & 0x3F);
    }
    *len = i;
    return i == n ? cp : -1;
}

bool lambda_fonts_is_han(uint32_t cp)
{
    return (cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF)
           || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0x20000 && cp <= 0x2FA1F)
           || cp == 0x3005 || cp == 0x3007;
}

bool lambda_fonts_is_kana(uint32_t cp)
{
    return (cp >= 0x3040 && cp <= 0x309F) || (cp >= 0x30A0 && cp <= 0x30FF)
           || (cp >= 0x31F0 && cp <= 0x31FF) || (cp >= 0xFF66 && cp <= 0xFF9F);
}

bool lambda_fonts_is_thai(uint32_t cp)
{
    return cp >= 0x0E00 && cp <= 0x0E7F;
}

static bool is_cjk(uint32_t cp)
{
    return (cp >= 0x2E80 && cp <= 0x30FF) || (cp >= 0x3100 && cp <= 0x312F)
           || (cp >= 0x31A0 && cp <= 0x31BF) || (cp >= 0x3400 && cp <= 0x4DBF)
           || (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF)
           || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFF00 && cp <= 0xFFEF)
           || (cp >= 0x20000 && cp <= 0x2FA1F);
}

lambda_fonts_scripts_t lambda_fonts_scan(const char *text)
{
    lambda_fonts_scripts_t found = {0};
    if (!text) {
        return found;
    }
    while (*text) {
        size_t len;
        int32_t cp = decode(text, &len);
        text += len;
        if (cp < 0) {
            continue;
        }
        if (lambda_fonts_is_han((uint32_t)cp)) {
            found.han = true;
            found.cjk = true;
        } else if (lambda_fonts_is_kana((uint32_t)cp)) {
            found.kana = true;
            found.cjk = true;
        } else if (lambda_fonts_is_thai((uint32_t)cp)) {
            found.thai = true;
        } else if (is_cjk((uint32_t)cp)) {
            found.cjk = true;
        }
    }
    return found;
}

lambda_fonts_script_t lambda_fonts_classify(const char *text)
{
    lambda_fonts_scripts_t found = lambda_fonts_scan(text);
    if (found.kana) {
        return LAMBDA_FONTS_SCRIPT_JP;
    }
    if (found.thai) {
        return LAMBDA_FONTS_SCRIPT_THAI;
    }
    if (found.cjk) {
        return LAMBDA_FONTS_SCRIPT_TC;
    }
    return LAMBDA_FONTS_SCRIPT_LATIN;
}

const lv_font_t *lambda_fonts_resolve(const char *text, int px)
{
    lambda_fonts_init();
    return &s_heads[size_index(px)][lambda_fonts_classify(text)].font;
}

const lv_font_t *lambda_fonts_script_chain(const char *text, int px)
{
    lambda_fonts_script_t script = lambda_fonts_classify(text);
    if (script == LAMBDA_FONTS_SCRIPT_LATIN) {
        return NULL;
    }
    lambda_fonts_init();
    return &s_chains[size_index(px)][(int)script - 1][0].font;
}

const lv_font_t *lambda_fonts_script_font(lambda_fonts_script_t script, int px)
{
    if (script < LAMBDA_FONTS_SCRIPT_LATIN || script > LAMBDA_FONTS_SCRIPT_THAI) {
        return NULL;
    }
    lambda_fonts_init();
    if (script == LAMBDA_FONTS_SCRIPT_LATIN) {
        return &s_heads[size_index(px)][LAMBDA_FONTS_SCRIPT_LATIN].font;
    }
    return &s_chains[size_index(px)][(int)script - 1][0].font;
}

lambda_fonts_size_t lambda_fonts_size_for_text_setting(int setting)
{
    switch (setting) {
    case 2:   /* MUSE_TEXT_MEDIUM */
    case 3:   /* MUSE_TEXT_LARGE */
        return (lambda_fonts_size_t){ .px = 20, .scale = 1 };
    case 4:   /* MUSE_TEXT_XLARGE */
        return (lambda_fonts_size_t){ .px = 16, .scale = 2 };
    case 0:   /* MUSE_TEXT_XSMALL */
    case 1:   /* MUSE_TEXT_SMALL */
    default:
        return (lambda_fonts_size_t){ .px = 16, .scale = 1 };
    }
}

int lambda_fonts_line_height(int px)
{
    lambda_fonts_init();
    return s_line_height[size_index(px)];
}

int lambda_fonts_base_line(int px)
{
    lambda_fonts_init();
    return s_base_line[size_index(px)];
}
