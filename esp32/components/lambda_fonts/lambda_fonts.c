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

#include "esp_log.h"

LV_FONT_DECLARE(lambda_font_latin_16)
LV_FONT_DECLARE(lambda_font_latin_20)
LV_FONT_DECLARE(lambda_font_tc_16)
LV_FONT_DECLARE(lambda_font_tc_20)
LV_FONT_DECLARE(lambda_font_thai_16)
LV_FONT_DECLARE(lambda_font_thai_20)

#if CONFIG_MUSE_EMOJI
LV_FONT_DECLARE(muse_font_emoji_16)
#endif

#define SIZES 2
#define SCRIPTS 3   /* LATIN, TC, THAI */
#define TAG "lambda_fonts"

typedef struct {
    lv_font_t font;
} wrapper_t;

/* One normalized Latin primary per size and script classification, plus the
 * script-only chains that follow it. Each chain is linear, never cyclic. */
static wrapper_t s_heads[SIZES][SCRIPTS];
static wrapper_t s_chains[SIZES][2][2];   /* [size][primary TC/THAI][position] */
static int s_line_height[SIZES];
static int s_base_line[SIZES];
static bool s_ready;
#if CONFIG_MUSE_EMOJI
static lv_font_t s_emoji[SIZES];
#endif

/* Label fallback cache. Entries are keyed by (primary, script chain, primary's
 * existing fallback). The chain copy cache is separate because one chain can
 * be shared by many primaries. On exhaustion the shared Noto chain is
 * returned, never the unwrapped primary. */
#define LABEL_CHAIN_NODES 3   /* two script fonts, plus normalised emoji */
#define LABEL_CHAIN_COPIES 12
#define LABEL_FONT_COPIES 32

typedef struct {
    lv_font_t nodes[LABEL_CHAIN_NODES];
    const lv_font_t *root;
    const lv_font_t *tail;
} label_chain_copy_t;

typedef struct {
    lv_font_t font;
    const lv_font_t *base;
    const lv_font_t *chain;
    const lv_font_t *tail;
} label_font_copy_t;

static label_chain_copy_t s_label_chains[LABEL_CHAIN_COPIES];
static int s_label_chain_count;
static label_font_copy_t s_label_fonts[LABEL_FONT_COPIES];
static int s_label_font_count;

/* App UI font wrapper cache, keyed by (primary, size bucket). On exhaustion
 * the shared TC->Thai chain head is returned, never the bare primary. */
#define APP_FONT_COPIES 8

typedef struct {
    lv_font_t font;
    const lv_font_t *base;
    int bucket;   /* 0 = 16 px chain, 1 = 20 px chain */
} app_font_copy_t;

static app_font_copy_t s_app_fonts[APP_FONT_COPIES];
static int s_app_font_count;

static lambda_fonts_size_t s_pager_size = {.px = 16, .scale = 1};

static const lv_font_t *raw_font(int size, lambda_fonts_script_t script)
{
    static const lv_font_t *const FONTS[SIZES][SCRIPTS] = {
        { &lambda_font_latin_16, &lambda_font_tc_16, &lambda_font_thai_16 },
        { &lambda_font_latin_20, &lambda_font_tc_20, &lambda_font_thai_20 },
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
#if CONFIG_MUSE_EMOJI
        s_emoji[size] = muse_font_emoji_16;
        s_emoji[size].line_height = line;
        s_emoji[size].base_line = base;
        s_emoji[size].fallback = NULL;
#endif
    }
    static const int ORDER[2][2] = {
        { LAMBDA_FONTS_SCRIPT_TC, LAMBDA_FONTS_SCRIPT_THAI },
        { LAMBDA_FONTS_SCRIPT_THAI, LAMBDA_FONTS_SCRIPT_TC },
    };
    for (int size = 0; size < SIZES; size++) {
        copy_normalized(&s_heads[size][LAMBDA_FONTS_SCRIPT_LATIN].font,
                        raw_font(size, LAMBDA_FONTS_SCRIPT_LATIN), size);
#if CONFIG_MUSE_EMOJI
        s_heads[size][LAMBDA_FONTS_SCRIPT_LATIN].font.fallback = &s_emoji[size];
#endif
        for (int primary = 0; primary < 2; primary++) {
            for (int pos = 0; pos < 2; pos++) {
                copy_normalized(&s_chains[size][primary][pos].font,
                                raw_font(size, (lambda_fonts_script_t)ORDER[primary][pos]), size);
            }
            s_chains[size][primary][0].font.fallback = &s_chains[size][primary][1].font;
#if CONFIG_MUSE_EMOJI
            s_chains[size][primary][1].font.fallback = &s_emoji[size];
#endif
            lambda_fonts_script_t script = (lambda_fonts_script_t)(primary + 1);
            copy_normalized(&s_heads[size][script].font,
                            raw_font(size, LAMBDA_FONTS_SCRIPT_LATIN), size);
            s_heads[size][script].font.fallback = &s_chains[size][primary][0].font;
        }
    }
    s_ready = true;
}

/* Existing resolver callers use exact 16/20 px sizes; keep their mapping
 * unchanged. */
static int size_index(int px)
{
    return px == 20 ? 1 : 0;
}

/* App UI fonts pick their fallback chain by threshold: 14, 16 and 17-19 use
 * the 16 px chain, while 20 and larger (including 28 px) use the 20 px chain.
 * This intentionally differs from size_index()'s exact 20 px check. */
static int app_chain_bucket(int px)
{
    return px >= 20 ? 1 : 0;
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

/* decode() bounded by `avail` bytes (for spans that are not NUL-terminated). */
static int32_t decode_n(const char *s, size_t avail, size_t *len)
{
    const unsigned char *u = (const unsigned char *)s;
    if (avail == 0) {
        *len = 0;
        return -1;
    }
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
    for (; i < n && i < avail && (u[i] & 0xC0) == 0x80; i++) {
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

static void scan_cp(lambda_fonts_scripts_t *found, int32_t cp)
{
    if (cp < 0) {
        return;
    }
    if (lambda_fonts_is_han((uint32_t)cp)) {
        found->han = true;
        found->cjk = true;
    } else if (lambda_fonts_is_kana((uint32_t)cp)) {
        found->kana = true;
        found->cjk = true;
    } else if (lambda_fonts_is_thai((uint32_t)cp)) {
        found->thai = true;
    } else if (is_cjk((uint32_t)cp)) {
        found->cjk = true;
    }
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
        scan_cp(&found, cp);
    }
    return found;
}

lambda_fonts_scripts_t lambda_fonts_scan_n(const char *text, size_t len)
{
    lambda_fonts_scripts_t found = {0};
    if (!text) {
        return found;
    }
    size_t at = 0;
    while (at < len) {
        size_t n;
        int32_t cp = decode_n(text + at, len - at, &n);
        at += n;
        scan_cp(&found, cp);
    }
    return found;
}

static lambda_fonts_script_t classify_scripts(lambda_fonts_scripts_t found)
{
    if (found.thai) {
        return LAMBDA_FONTS_SCRIPT_THAI;
    }
    if (found.cjk || found.han) {
        /* Kana is CJK too; TC covers kana and common Japanese forms. */
        return LAMBDA_FONTS_SCRIPT_TC;
    }
    return LAMBDA_FONTS_SCRIPT_LATIN;
}

lambda_fonts_script_t lambda_fonts_classify(const char *text)
{
    return classify_scripts(lambda_fonts_scan(text));
}

const lv_font_t *lambda_fonts_resolve_scripts(lambda_fonts_scripts_t scripts, int px)
{
    lambda_fonts_init();
    return &s_heads[size_index(px)][classify_scripts(scripts)].font;
}

const lv_font_t *lambda_fonts_resolve(const char *text, int px)
{
    return lambda_fonts_resolve_scripts(lambda_fonts_scan(text), px);
}

const lv_font_t *lambda_fonts_resolve_words(int count, lambda_fonts_word_t word, void *ctx, int px)
{
    lambda_fonts_scripts_t found = {0};
    if (!word) {
        return lambda_fonts_resolve_scripts(found, px);
    }
    for (int i = 0; i < count; i++) {
        size_t len = 0;
        const char *text = word(ctx, i, &len);
        lambda_fonts_scripts_t sc = lambda_fonts_scan_n(text, len);
        found.han |= sc.han;
        found.kana |= sc.kana;
        found.thai |= sc.thai;
        found.cjk |= sc.cjk;
    }
    return lambda_fonts_resolve_scripts(found, px);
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

/* A private copy of the Noto script chain ending at `tail` (the primary's
 * existing fallback), so a label's primary fallback is not lost. With
 * CONFIG_MUSE_EMOJI, a normalised emoji node comes before `tail` so emoji stay
 * reachable through the wrapped chain. */
static const lv_font_t *label_chain_with_tail(const lv_font_t *root, const lv_font_t *tail, int size)
{
    (void)size;
    for (int i = 0; i < s_label_chain_count; i++) {
        if (s_label_chains[i].root == root && s_label_chains[i].tail == tail) {
            return &s_label_chains[i].nodes[0];
        }
    }
    if (s_label_chain_count >= LABEL_CHAIN_COPIES) {
        ESP_LOGW(TAG, "label chain cache full; using shared Noto chain");
        return root;
    }
    label_chain_copy_t *copy = &s_label_chains[s_label_chain_count++];
    copy->root = root;
    copy->tail = tail;
    const lv_font_t *src = root;
    int n = 0;
    while (src && n < LABEL_CHAIN_NODES) {
        copy->nodes[n] = *src;
        src = src->fallback;
        n++;
    }
#if CONFIG_MUSE_EMOJI
    if (n > 0 && n < LABEL_CHAIN_NODES) {
        copy->nodes[n] = s_emoji[size];
        n++;
    }
#endif
    for (int i = 0; i < n; i++) {
        copy->nodes[i].fallback = i + 1 < n ? &copy->nodes[i + 1] : tail;
    }
    return &copy->nodes[0];
}

static const lv_font_t *label_font_with_fallback(const char *text, const lv_font_t *plain)
{
    const lv_font_t *base = plain;
    for (int i = 0; i < s_label_font_count; i++) {
        if (plain == &s_label_fonts[i].font) {
            base = s_label_fonts[i].base;
            break;
        }
    }
    const lv_font_t *chain = lambda_fonts_script_chain(text, 16);
    if (!chain) {
        return base;
    }
    const lv_font_t *tail = base->fallback;
    for (int i = 0; i < s_label_font_count; i++) {
        label_font_copy_t *copy = &s_label_fonts[i];
        if (copy->base == base && copy->chain == chain && copy->tail == tail) {
            return &copy->font;
        }
    }
    if (s_label_font_count >= LABEL_FONT_COPIES) {
        /* Never fall back to the unwrapped primary: that would draw boxes for
         * the CJK/Thai text that brought us here. Noto covers Latin too. */
        ESP_LOGW(TAG, "label font cache full; using shared Noto chain");
        return chain;
    }
    label_font_copy_t *copy = &s_label_fonts[s_label_font_count++];
    copy->base = base;
    copy->chain = chain;
    copy->tail = tail;
    copy->font = *base;
    copy->font.fallback =
        tail ? label_chain_with_tail(chain, tail, 0) : chain;
    return &copy->font;
}

const lv_font_t *lambda_fonts_label_font(const char *text, const lv_font_t *primary)
{
    if (!primary) {
        return NULL;
    }
    return label_font_with_fallback(text, primary);
}

const lv_font_t *lambda_fonts_app_font(const lv_font_t *primary, int px)
{
    if (!primary) {
        return NULL;
    }
    lambda_fonts_init();
    int bucket = app_chain_bucket(px);
    /* s_chains[bucket][0] is the shared TC->Thai chain head (primary 0 = TC). */
    const lv_font_t *chain = &s_chains[bucket][0][0].font;
    for (int i = 0; i < s_app_font_count; i++) {
        if (s_app_fonts[i].base == primary && s_app_fonts[i].bucket == bucket) {
            return &s_app_fonts[i].font;
        }
    }
    if (s_app_font_count >= APP_FONT_COPIES) {
        ESP_LOGW(TAG, "app font cache full; using shared Noto chain");
        return chain;
    }
    app_font_copy_t *copy = &s_app_fonts[s_app_font_count++];
    copy->base = primary;
    copy->bucket = bucket;
    copy->font = *primary;
    copy->font.fallback = chain;
    return &copy->font;
}

void lambda_fonts_style_scaled_label(lv_obj_t *label, const lv_font_t *font, int logical_w, int logical_h, int scale,
                                     lambda_fonts_pivot_t pivot)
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

void lambda_fonts_pager_configure(lambda_fonts_size_t size)
{
    if (size.px != 16 && size.px != 20) {
        size.px = 16;
    }
    if (size.scale < 1) {
        size.scale = 1;
    }
    s_pager_size = size;
}

const lv_font_t *lambda_fonts_pager_font(const char *text)
{
    return lambda_fonts_resolve(text, s_pager_size.px);
}
