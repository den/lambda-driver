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

/* The Lambda Noto font resolver, generated fonts, and production reply and
 * caption selection in the real LVGL UI:
 *   lambda_fonts_harness resolver  - classification, shared metrics, glyphs
 *   lambda_fonts_harness ui        - full-layout read/heard/status captions
 *   lambda_fonts_harness compact   - compact band and full-screen replies
 *   lambda_fonts_harness long      - tall compact long layout
 *   lambda_fonts_harness latest    - Latest Reply page and unchanged UI fonts
 *   lambda_fonts_harness labels    - label fallback wrapping
 *   lambda_fonts_harness app       - cached app UI font wrapper
 *   lambda_fonts_harness subs      - Live call subtitle band, wrapping and
 *                                    manual glyph compositor
 */

#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim_board.h"
#include "sim_platform.h"
#include "sim_services.h"
#include "../../components/muse/muse_ui.c"
#include "../../components/muse/muse_latest_reply.c"
#include "../../components/muse/muse_chat_priv.h"
#include "../../components/muse/muse_subs.h"
#include "../../components/muse/muse_subs_core.h"
#include "muse_review.h"
#include "muse_type.h"

static const char *const SAMPLE_TC = "你好，世界！今天天氣很好。";
static const char *const SAMPLE_JP = "こんにちは世界、今日はいい天気です。";
static const char *const SAMPLE_TH = "สวัสดีครับ วันนี้อากาศดี";
static const char *const SAMPLE_CANTONESE = "佢哋話攞嘢畀我，啱唔啱？嗌埋你去揸車，真係好攰。";
static const char *const SAMPLE_LATIN = "Hello 123! cafe";

static bool dummy_get_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter, uint32_t next)
{
    (void)font;
    (void)dsc;
    (void)letter;
    (void)next;
    return false;
}
static lv_font_t dummies[64];

static uint32_t decode_cp(const char **text)
{
    const unsigned char *u = (const unsigned char *)*text;
    if (!*u) {
        return 0;
    }
    int n = u[0] < 0x80 ? 1 : u[0] < 0xE0 ? 2 : u[0] < 0xF0 ? 3 : 4;
    uint32_t cp = n == 1 ? u[0] : u[0] & (0x7F >> n);
    for (int i = 1; i < n && u[i]; i++) {
        cp = cp << 6 | (u[i] & 0x3F);
    }
    *text += n;
    return cp;
}

static void check_glyphs(const lv_font_t *font, const char *text)
{
    const char *p = text;
    while (*p) {
        uint32_t cp = decode_cp(&p);
        if (cp < 0x20 || cp == '\n' || cp == '\r') {
            continue;
        }
        const char *next_p = p;
        uint32_t next = *next_p ? decode_cp(&next_p) : 0;
        lv_font_glyph_dsc_t g;
        assert(lv_font_get_glyph_dsc(font, &g, cp, next));
        assert(!g.is_placeholder);
        assert(g.resolved_font != NULL);
        assert(g.resolved_font->line_height == font->line_height);
        assert(g.resolved_font->base_line == font->base_line);
    }
}

static uintptr_t resolved_for(const lv_font_t *font, uint32_t cp)
{
    lv_font_glyph_dsc_t g;
    assert(lv_font_get_glyph_dsc(font, &g, cp, 0));
    assert(!g.is_placeholder);
    return (uintptr_t)g.resolved_font;
}

static void check_shared_metrics(int px, int line, int base)
{
    assert(lambda_fonts_line_height(px) == line);
    assert(lambda_fonts_resolve("", px)->base_line == base);
    static const char *const SAMPLES[] = { SAMPLE_TC, SAMPLE_JP, SAMPLE_TH, SAMPLE_LATIN };
    for (size_t i = 0; i < sizeof(SAMPLES) / sizeof(SAMPLES[0]); i++) {
        const lv_font_t *f = lambda_fonts_resolve(SAMPLES[i], px);
        assert(f->line_height == line);
        assert(f->base_line == base);
        check_glyphs(f, SAMPLES[i]);
    }
}

static void test_resolver(void)
{
    lv_init();
    lambda_fonts_scripts_t tc = lambda_fonts_scan(SAMPLE_TC);
    assert(tc.han && tc.cjk && !tc.kana && !tc.thai);
    assert(lambda_fonts_classify(SAMPLE_TC) == LAMBDA_FONTS_SCRIPT_TC);
    lambda_fonts_scripts_t jp = lambda_fonts_scan(SAMPLE_JP);
    assert(jp.han && jp.kana && jp.cjk && !jp.thai);
    /* Kana is still detected in scans, but there is no JP family: kana and
     * Japanese text classify to the TC fallback. */
    assert(lambda_fonts_classify(SAMPLE_JP) == LAMBDA_FONTS_SCRIPT_TC);
    assert(lambda_fonts_classify("Muse こんにちは") == LAMBDA_FONTS_SCRIPT_TC);
    assert(lambda_fonts_classify("こんにちは สวัสดี") == LAMBDA_FONTS_SCRIPT_THAI);
    assert(lambda_fonts_script_chain(SAMPLE_JP, 16) == lambda_fonts_script_chain(SAMPLE_TC, 16));
    assert(lambda_fonts_script_chain(SAMPLE_JP, 20) == lambda_fonts_script_chain(SAMPLE_TC, 20));
    lambda_fonts_scripts_t th = lambda_fonts_scan(SAMPLE_TH);
    assert(th.thai && !th.han && !th.kana && !th.cjk);
    assert(lambda_fonts_classify(SAMPLE_TH) == LAMBDA_FONTS_SCRIPT_THAI);
    lambda_fonts_scripts_t latin = lambda_fonts_scan(SAMPLE_LATIN);
    assert(!latin.han && !latin.kana && !latin.thai && !latin.cjk);
    assert(lambda_fonts_classify(SAMPLE_LATIN) == LAMBDA_FONTS_SCRIPT_LATIN);
    assert(lambda_fonts_script_chain(SAMPLE_LATIN, 16) == NULL);
    assert(lambda_fonts_classify("Muse 今日") == LAMBDA_FONTS_SCRIPT_TC);
    assert(lambda_fonts_classify("ok สวัสดี 今日") == LAMBDA_FONTS_SCRIPT_THAI);

    lambda_fonts_size_t xs = lambda_fonts_size_for_text_setting(0);
    lambda_fonts_size_t s = lambda_fonts_size_for_text_setting(1);
    lambda_fonts_size_t m = lambda_fonts_size_for_text_setting(2);
    lambda_fonts_size_t l = lambda_fonts_size_for_text_setting(3);
    lambda_fonts_size_t xl = lambda_fonts_size_for_text_setting(4);
    assert(xs.px == 16 && xs.scale == 1);
    assert(s.px == 16 && s.scale == 1);
    assert(m.px == 20 && m.scale == 1);
    assert(l.px == 20 && l.scale == 1);
    assert(xl.px == 16 && xl.scale == 2);

    check_shared_metrics(16, 31, 9);
    check_shared_metrics(20, 38, 11);

    /* Correct script font resolves each script's own glyphs, not placeholders.
     * Kana and Japanese text resolve through the TC chain. */
    const lv_font_t *f_tc = lambda_fonts_resolve(SAMPLE_TC, 16);
    const lv_font_t *f_jp = lambda_fonts_resolve(SAMPLE_JP, 16);
    const lv_font_t *f_th = lambda_fonts_resolve(SAMPLE_TH, 16);
    const lv_font_t *f_la = lambda_fonts_resolve(SAMPLE_LATIN, 16);
    assert(f_jp == f_tc);
    assert(resolved_for(f_tc, 0x4F60) == (uintptr_t)lambda_fonts_script_chain(SAMPLE_TC, 16));
    assert(resolved_for(f_jp, 0x3053) == (uintptr_t)lambda_fonts_script_chain(SAMPLE_TC, 16));
    assert(resolved_for(f_th, 0x0E2A) == (uintptr_t)lambda_fonts_script_chain(SAMPLE_TH, 16));
    assert(resolved_for(f_la, 'H') == (uintptr_t)lambda_fonts_resolve("", 16));

    /* TC covers kana and common Japanese CJK forms through the same chain. */
    const lv_font_t *f_jp_kanji = lambda_fonts_script_chain(SAMPLE_JP, 16);
    assert(f_jp_kanji == lambda_fonts_script_chain(SAMPLE_TC, 16));
    check_glyphs(f_jp_kanji, "常用漢字、鍵と鬱、叱填塡剝頰");
    assert(resolved_for(f_jp_kanji, 0x9375) == (uintptr_t)f_jp_kanji);   /* 鍵 */
    assert(resolved_for(f_jp_kanji, 0x9B31) == (uintptr_t)f_jp_kanji);   /* 鬱 */

    /* Some Japanese shinjitai forms are outside TC (documented limitation):
     * 万 has no glyph in the six-font set and there is no JP fallback. */
    const lv_font_t *f_tc_missing = lambda_fonts_resolve("你好万", 16);
    uintptr_t tc_glyph = resolved_for(f_tc_missing, 0x4F60);
    assert(tc_glyph == (uintptr_t)lambda_fonts_script_chain(SAMPLE_TC, 16));
    lv_font_glyph_dsc_t g_wan;
    bool has_wan = lv_font_get_glyph_dsc(f_tc_missing, &g_wan, 0x4E07, 0);
    assert(!has_wan || g_wan.is_placeholder);
    const lv_font_t *f_jp_wan = lambda_fonts_resolve("こんにちは万", 16);
    assert(f_jp_wan == f_tc);
    /* Common Hong Kong/Cantonese characters are in the expanded TC subset. */
    const lv_font_t *f_cantonese = lambda_fonts_resolve(SAMPLE_CANTONESE, 20);
    check_glyphs(f_cantonese, SAMPLE_CANTONESE);
    check_glyphs(f_cantonese, "攞揸啱畀嗌搵掂嚿啩冚煲噏黐嘥");
    assert(resolved_for(f_cantonese, 0x651E) == (uintptr_t)lambda_fonts_script_chain(SAMPLE_CANTONESE, 20));
    /* Thai marks keep their glyphs and positions. */
    check_glyphs(f_th, "สวัสดีครับ");
    check_glyphs(lambda_fonts_resolve(SAMPLE_JP, 20), SAMPLE_JP);
    check_glyphs(lambda_fonts_resolve(SAMPLE_TC, 20), SAMPLE_TC);
    check_glyphs(lambda_fonts_resolve(SAMPLE_TH, 20), SAMPLE_TH);

    /* Real LVGL bitmap decoding succeeds for the wrapper fonts too. */
    lv_draw_buf_t *draw_buf = lv_draw_buf_create(32, 32, LV_COLOR_FORMAT_A8, 0);
    assert(draw_buf);
    static const uint32_t GLYPHS[] = { 'H', '1', 0x4F60, 0x3053, 0x0E2A, 0x0E31 };
    for (size_t i = 0; i < sizeof(GLYPHS) / sizeof(GLYPHS[0]); i++) {
        const lv_font_t *f = lambda_fonts_resolve(
            GLYPHS[i] == 0x3053 ? SAMPLE_JP :
            GLYPHS[i] == 0x0E2A || GLYPHS[i] == 0x0E31 ? SAMPLE_TH :
            GLYPHS[i] == 0x4F60 ? SAMPLE_TC : SAMPLE_LATIN, 16);
        lv_font_glyph_dsc_t g;
        assert(lv_font_get_glyph_dsc(f, &g, GLYPHS[i], 0));
        assert(!g.is_placeholder && g.box_w > 0 && g.box_h > 0);
        assert(lv_font_get_glyph_bitmap(&g, draw_buf) != NULL);
        lv_font_glyph_release_draw_data(&g);
    }
    lv_draw_buf_destroy(draw_buf);

    /* Thai combining marks keep the generated static positions (zero advance,
     * placed back over the base letter rather than on their own cell). */
    const lv_font_t *f_th_marks = lambda_fonts_resolve(SAMPLE_TH, 16);
    static const struct {
        uint32_t cp;
        int box_w, box_h, ofs_x, ofs_y;
    } THAI_MARKS[] = {
        { 0x0E31, 7, 4, -6, 9 },   /* mai han-akat */
        { 0x0E34, 8, 3, -9, 9 },   /* sara i */
        { 0x0E48, 3, 4, -4, 10 },  /* mai ek */
    };
    for (size_t i = 0; i < sizeof(THAI_MARKS) / sizeof(THAI_MARKS[0]); i++) {
        lv_font_glyph_dsc_t g;
        assert(lv_font_get_glyph_dsc(f_th_marks, &g, THAI_MARKS[i].cp, 0));
        assert(!g.is_placeholder);
        assert(g.adv_w == 0 && g.box_w == THAI_MARKS[i].box_w && g.box_h == THAI_MARKS[i].box_h &&
               g.ofs_x == THAI_MARKS[i].ofs_x && g.ofs_y == THAI_MARKS[i].ofs_y);
    }

    /* CONFIG_MUSE_EMOJI stays reachable after the Lambda script chains, and
     * through wrapped UI labels too. */
    static const char *const EMOJI_TEXT = "Done \xE2\x9C\x85";
    for (int px = 16; px <= 20; px += 4) {
        const lv_font_t *fe = lambda_fonts_resolve(EMOJI_TEXT, px);
        lv_font_glyph_dsc_t g;
        assert(lv_font_get_glyph_dsc(fe, &g, 0x2705, 0));
        assert(!g.is_placeholder && g.resolved_font && g.format == LV_FONT_GLYPH_FORMAT_IMAGE);
        assert(g.resolved_font->line_height == lambda_fonts_line_height(px));
        assert(g.resolved_font->base_line == lambda_fonts_resolve("", px)->base_line);
        const lv_font_t *fl = lambda_fonts_label_font("你好 \xE2\x9C\x85", &lv_font_unscii_16);
        assert(fl != &lv_font_unscii_16);
        assert(lv_font_get_glyph_dsc(fl, &g, 0x2705, 0));
        assert(!g.is_placeholder && g.resolved_font && g.format == LV_FONT_GLYPH_FORMAT_IMAGE);
    }

    /* Existing UI primaries gain only the Noto script fallback: Latin text
     * returns the primary unchanged, CJK/Thai text wraps it with the #11
     * chain while keeping the primary's metrics. */
    static const lv_font_t *const PRIMARIES[] = {
        &lv_font_montserrat_14, &lv_font_montserrat_20, &lv_font_unscii_8, &lv_font_unscii_16,
    };
    for (size_t i = 0; i < sizeof(PRIMARIES) / sizeof(PRIMARIES[0]); i++) {
        const lv_font_t *base = PRIMARIES[i];
        assert(muse_lang_label_font(SAMPLE_LATIN, base) == base);
        assert(muse_lang_label_font("café 123", base) == base);
        assert(muse_lang_label_font("", base) == base);
        static const struct {
            const char *text;
            lambda_fonts_script_t script;
            uint32_t cp;
        } CASES[] = {
            { SAMPLE_TC, LAMBDA_FONTS_SCRIPT_TC, 0x4F60 },
            { SAMPLE_JP, LAMBDA_FONTS_SCRIPT_TC, 0x3053 },
            { SAMPLE_TH, LAMBDA_FONTS_SCRIPT_THAI, 0x0E2A },
        };
        for (size_t k = 0; k < sizeof(CASES) / sizeof(CASES[0]); k++) {
            const lv_font_t *f = muse_lang_label_font(CASES[k].text, base);
            assert(f != base);
            assert(f->line_height == base->line_height);
            assert(f->base_line == base->base_line);
            const lv_font_t *want = lambda_fonts_script_chain(CASES[k].text, 16);
            assert(f->fallback == want);
            assert(resolved_for(f, CASES[k].cp) == (uintptr_t)want);
            assert(resolved_for(f, 'H') != (uintptr_t)want);
            assert(muse_lang_label_font(CASES[k].text, f) == f);
            /* Mixed Latin and script text: Latin stays on the primary, the
             * script glyph comes from the selected Noto chain. */
            char mixed[96];
            snprintf(mixed, sizeof(mixed), "Muse %s", CASES[k].text);
            const lv_font_t *m = muse_lang_label_font(mixed, base);
            assert(m == f);
        }
    }

    /* A full label-font cache still returns a working scripted fallback, not
     * the unwrapped primary font. */
    for (int i = 0; i < 64; i++) {
        dummies[i].get_glyph_dsc = dummy_get_glyph_dsc;
    }
    const lv_font_t *want_tc = lambda_fonts_script_chain(SAMPLE_TC, 16);
    bool exhausted = false;
    for (int i = 0; i < 64; i++) {
        const lv_font_t *f = lambda_fonts_label_font(SAMPLE_TC, &dummies[i]);
        if (f == want_tc) {
            assert(resolved_for(f, 0x4F60) == (uintptr_t)want_tc);
            exhausted = true;
            break;
        }
        assert(f != &dummies[i]);
        assert(resolved_for(f, 0x4F60) == (uintptr_t)want_tc);
    }
    assert(exhausted);

    lv_deinit();
    printf("resolver: TC/TH/Latin classification (kana via TC), shared metrics and glyphs OK\n");
}

static void init_ui(const muse_board_t *board)
{
    sim_time_reset();
    sim_services_reset();
    lv_init();
    muse_state_init();
    assert(muse_review_init() == ESP_OK);
    muse_board = board;
    assert(muse_ui_start() == ESP_OK);
}

static void show(const char *text, bool reply, float t)
{
    muse_state_set_caption("%s", text);
    update_status(reply ? MUSE_MODE_SPEAKING : MUSE_MODE_IDLE, t);
    lv_obj_update_layout(lv_screen_active());
}

/* Every page returned by the production pager fits the page's pixel width and
 * line count in the page's actual font, at the layout's magnification. */
static void check_paging(const char *text, const lv_font_t *font, int visual_w, int max_lines, int scale)
{
    char page[MUSE_CAPTION_MAX];
    int unbiased_w = visual_w / scale;
    size_t len = strlen(text);
    int pages = 0;
    for (size_t at = 0; at < len; at += 5) {
        if (!muse_chat_caption_at(text, at, page, sizeof(page))) {
            continue;
        }
        pages++;
        int lines = 0;
        const char *line = page;
        while (*line || lines == 0) {
            const char *eol = strchr(line, '\n');
            int n = eol ? (int)(eol - line) : (int)strlen(line);
            if (n > 0) {
                char buf[MUSE_CAPTION_MAX];
                assert(n < (int)sizeof(buf));
                memcpy(buf, line, n);
                buf[n] = '\0';
                lv_point_t sz;
                lv_text_get_size(&sz, buf, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
                assert(sz.x <= unbiased_w);
                assert(sz.y <= lv_font_get_line_height(font));
            }
            lines++;
            if (!eol) {
                break;
            }
            line = eol + 1;
        }
        assert(lines <= max_lines);
    }
    assert(pages > 0);
}

static const char *long_text(const char *sample, char *out, size_t cap)
{
    out[0] = '\0';
    while (strlen(out) + strlen(sample) + 2 < cap) {
        strcat(out, sample);
        strcat(out, " ");
    }
    return out;
}

static void test_ui(void)
{
    muse_board_t board = *sim_board_get();
    init_ui(&board);
    sim_services_set_speaker(false);

    static const char *const SAMPLES[] = { SAMPLE_TC, SAMPLE_JP, SAMPLE_TH, SAMPLE_LATIN };
    char longbuf[1024];
    float t = 1.0f;
    for (int setting = MUSE_TEXT_XSMALL; setting <= MUSE_TEXT_XLARGE; setting++) {
        muse_settings_set_text_size(setting);
        lambda_fonts_size_t sz = lambda_fonts_size_for_text_setting(setting);
        for (size_t k = 0; k < sizeof(SAMPLES) / sizeof(SAMPLES[0]); k++) {
            show(SAMPLES[k], true, t += 0.1f);
            assert(s_answer == ANSWER_READ);
            const lv_font_t *font = lv_obj_get_style_text_font(s_reply_lbl, 0);
            assert(font == lambda_fonts_resolve(SAMPLES[k], sz.px));
            assert(font->line_height == lambda_fonts_line_height(sz.px));
            assert(font->base_line == lambda_fonts_resolve("", sz.px)->base_line);
            assert(lv_obj_get_style_transform_scale_x(s_reply_lbl, 0) == sz.scale * 256);
            check_glyphs(font, SAMPLES[k]);
            const answer_layout_t *l = &s_answers[ANSWER_READ];
            assert(l->font == font || l->font->line_height == font->line_height);
            lv_point_t size;
            lv_text_get_size(&size, lv_label_get_text(s_reply_lbl), font, 0, CAPTION_LINE_SPACE,
                             l->w / l->scale, LV_TEXT_FLAG_NONE);
            assert(size.y <= l->h / l->scale);
            if (sz.scale == 2) {
                assert(lv_obj_get_style_transform_scale_y(s_reply_lbl, 0) == 512);
            }
        }
        /* Paging uses the actual Noto glyph widths of the text's script. */
        for (size_t k = 0; k < sizeof(SAMPLES) / sizeof(SAMPLES[0]); k++) {
            long_text(SAMPLES[k], longbuf, sizeof(longbuf));
            show(longbuf, true, t += 0.1f);
            assert(s_answer == ANSWER_READ);
            const answer_layout_t *l = &s_answers[ANSWER_READ];
            const lv_font_t *font = lv_obj_get_style_text_font(s_reply_lbl, 0);
            assert(font == lambda_fonts_resolve(longbuf, sz.px));
            check_paging(lv_label_get_text(s_reply_lbl), font, l->w, l->lines, l->scale);
        }
    }

    /* Status captions follow the Text size mapping across scripts, with
     * enough height for the mapped font's normalized line height. */
    for (int setting = MUSE_TEXT_XSMALL; setting <= MUSE_TEXT_XLARGE; setting++) {
        muse_settings_set_text_size(setting);
        lambda_fonts_size_t sz = lambda_fonts_size_for_text_setting(setting);
        for (size_t k = 0; k < sizeof(SAMPLES) / sizeof(SAMPLES[0]); k++) {
            show(SAMPLES[k], false, t += 0.1f);
            assert(s_answer < 0);
            const lv_font_t *font = lv_obj_get_style_text_font(s_caption_lbl, 0);
            assert(font == lambda_fonts_resolve(SAMPLES[k], sz.px));
            assert(font->line_height == lambda_fonts_line_height(sz.px));
            assert(lv_obj_get_height(s_caption_lbl) >= font->line_height);
            check_glyphs(font, SAMPLES[k]);
            if (k == 2) {
                /* Caption folding keeps Thai combining marks. */
                assert(strstr(lv_label_get_text(s_caption_lbl), "สวัสดีครับ") != NULL);
            }
        }
    }
    /* Heard replies follow the same mapping; the band's height fits three
     * lines of the mapped font (magnified for Extra large). */
    sim_services_set_speaker(true);
    for (int setting = MUSE_TEXT_XSMALL; setting <= MUSE_TEXT_XLARGE; setting++) {
        muse_settings_set_text_size(setting);
        lambda_fonts_size_t sz = lambda_fonts_size_for_text_setting(setting);
        for (size_t k = 0; k < sizeof(SAMPLES) / sizeof(SAMPLES[0]); k++) {
            show(SAMPLES[k], true, t += 0.1f);
            assert(s_answer == ANSWER_HEARD);
            const answer_layout_t *l = &s_answers[ANSWER_HEARD];
            const lv_font_t *font = lv_obj_get_style_text_font(s_reply_lbl, 0);
            assert(font == lambda_fonts_resolve(SAMPLES[k], sz.px));
            assert(l->scale == sz.scale);
            assert(lv_obj_get_style_transform_scale_x(s_reply_lbl, 0) == l->scale * 256);
            assert(lv_obj_get_style_transform_scale_y(s_reply_lbl, 0) == l->scale * 256);
            assert(font->line_height == lambda_fonts_line_height(sz.px));
            check_glyphs(font, SAMPLES[k]);
            lv_point_t size;
            lv_text_get_size(&size, lv_label_get_text(s_reply_lbl), font, 0, CAPTION_LINE_SPACE,
                             l->w / l->scale, LV_TEXT_FLAG_NONE);
            assert(size.y <= l->h / l->scale);
        }
    }

    /* State/menu labels keep Montserrat as their primary font. */
    show("", false, t += 0.1f);
    update_status(MUSE_MODE_IDLE, t += 0.1f);
    assert(lv_obj_get_style_text_font(s_state_lbl, 0) == &lv_font_montserrat_20);
    assert(muse_lang_label_font("Settings", &lv_font_montserrat_20) == &lv_font_montserrat_20);
    lv_deinit();
    printf("ui: read/heard/status captions, text sizes, paging and unchanged UI fonts OK\n");
}

static void test_ui_band(void)
{
    muse_board_t board = *sim_board_get();
    board.touch = false;
    init_ui(&board);
    assert(!s_home && s_caption_w > 0 && s_caption_h > 0);
    float t = 1.0f;
    static const char *const SAMPLES[] = { SAMPLE_TC, SAMPLE_JP, SAMPLE_TH, SAMPLE_LATIN };
    for (int setting = MUSE_TEXT_XSMALL; setting <= MUSE_TEXT_XLARGE; setting++) {
        muse_settings_set_text_size(setting);
        lambda_fonts_size_t sz = lambda_fonts_size_for_text_setting(setting);
        for (size_t k = 0; k < sizeof(SAMPLES) / sizeof(SAMPLES[0]); k++) {
            show(SAMPLES[k], false, t += 0.1f);
            assert(s_answer < 0);
            const lv_font_t *font = lv_obj_get_style_text_font(s_caption_lbl, 0);
            assert(font == lambda_fonts_resolve(SAMPLES[k], sz.px));
            assert(lv_obj_get_style_transform_scale_x(s_caption_lbl, 0) == sz.scale * 256);
            assert(lv_obj_get_style_transform_scale_y(s_caption_lbl, 0) == sz.scale * 256);
            assert(lv_obj_get_height(s_caption_lbl) * sz.scale <= s_caption_h);
            assert(lv_obj_get_height(s_caption_lbl) * sz.scale + sz.scale > s_caption_h - sz.scale);
            lv_point_t size;
            lv_text_get_size(&size, lv_label_get_text(s_caption_lbl), font, 0, CAPTION_LINE_SPACE,
                             lv_obj_get_width(s_caption_lbl), LV_TEXT_FLAG_NONE);
            assert(size.y * sz.scale <= s_caption_h);
            check_glyphs(font, SAMPLES[k]);
        }
    }
    lv_deinit();
    printf("ui_band: full-layout caption band follows text sizes OK\n");
}

static void test_compact(void)
{
    muse_board_t board = *sim_board_get();
    board.width = 320;
    board.height = 240;
    board.round = false;
    board.touch = true;
    init_ui(&board);
    assert(s_small && !s_long);

    static const char *const SAMPLES[] = { SAMPLE_TC, SAMPLE_JP, SAMPLE_TH, SAMPLE_LATIN };
    float t = 1.0f;
    for (int setting = MUSE_TEXT_XSMALL; setting <= MUSE_TEXT_XLARGE; setting++) {
        muse_settings_set_text_size(setting);
        lambda_fonts_size_t sz = lambda_fonts_size_for_text_setting(setting);
        for (size_t k = 0; k < sizeof(SAMPLES) / sizeof(SAMPLES[0]); k++) {
            show(SAMPLES[k], false, t += 0.1f);
            assert(s_answer < 0 && !s_full_reply);
            const lv_font_t *font = lv_obj_get_style_text_font(s_caption_lbl, 0);
            assert(font == lambda_fonts_resolve(SAMPLES[k], sz.px));
            assert(font->line_height == lambda_fonts_line_height(sz.px));
            assert(lv_obj_get_style_transform_scale_x(s_caption_lbl, 0) == sz.scale * 256);
            assert(lv_obj_get_style_transform_scale_y(s_caption_lbl, 0) == sz.scale * 256);
            assert(lv_obj_get_height(s_caption_lbl) >= font->line_height);
            check_glyphs(font, SAMPLES[k]);
        }
    }

    char longbuf[1024];
    for (int setting = MUSE_TEXT_XSMALL; setting <= MUSE_TEXT_XLARGE; setting++) {
        muse_settings_set_text_size(setting);
        lambda_fonts_size_t sz = lambda_fonts_size_for_text_setting(setting);
        for (size_t k = 0; k < sizeof(SAMPLES) / sizeof(SAMPLES[0]); k++) {
            show(SAMPLES[k], true, t += 0.1f);
            assert(s_full_reply);
            const lv_font_t *font = lv_obj_get_style_text_font(s_caption_lbl, 0);
            assert(font == lambda_fonts_resolve(SAMPLES[k], sz.px));
            assert(font->line_height == lambda_fonts_line_height(sz.px));
            assert(lv_obj_get_style_transform_scale_x(s_caption_lbl, 0) == sz.scale * 256);
            check_glyphs(font, SAMPLES[k]);
            lv_point_t size;
            int pad = lv_obj_get_style_pad_left(s_caption_lbl, 0) +
                      lv_obj_get_style_pad_right(s_caption_lbl, 0);
            int content_w = lv_obj_get_width(s_caption_lbl) - pad;
            assert(content_w > 0);
            lv_text_get_size(&size, lv_label_get_text(s_caption_lbl), font, 0,
                             lv_obj_get_style_text_line_space(s_caption_lbl, 0), content_w, LV_TEXT_FLAG_NONE);
            assert(size.y <= lv_obj_get_height(s_caption_lbl));
            long_text(SAMPLES[k], longbuf, sizeof(longbuf));
            show(longbuf, true, t += 0.1f);
            font = lv_obj_get_style_text_font(s_caption_lbl, 0);
            assert(font == lambda_fonts_resolve(longbuf, sz.px));
            int lines = s_full_reply_h / (lv_font_get_line_height(font) * sz.scale);
            if (lines < 1) lines = 1;
            check_paging(lv_label_get_text(s_caption_lbl), font, s_w - 6 * sz.scale,
                         s_full_reply_h / ((lv_font_get_line_height(font) + CAPTION_LINE_SPACE) * sz.scale), sz.scale);
        }
    }
    /* Turning the reply off restores the band's compact Noto font at the
     * current Extra large mapping (16 px doubled). */
    show(SAMPLES[0], false, t += 0.1f);
    assert(!s_full_reply);
    const lv_font_t *band = lv_obj_get_style_text_font(s_caption_lbl, 0);
    assert(band == lambda_fonts_resolve(SAMPLES[0], 16));
    assert(lv_obj_get_style_transform_scale_x(s_caption_lbl, 0) == 512);
    lv_deinit();
    printf("compact: band captions, full-screen sizes and paging OK\n");
}

static void test_long(void)
{
    muse_board_t board = *sim_board_get();
    board.width = 135;
    board.height = 480;
    board.round = false;
    board.touch = true;
    init_ui(&board);
    assert(s_small && s_long);

    static const char *const SAMPLES[] = { SAMPLE_TC, SAMPLE_JP, SAMPLE_TH, SAMPLE_LATIN };
    char longbuf[1024];
    float t = 1.0f;
    for (int setting = MUSE_TEXT_XSMALL; setting <= MUSE_TEXT_XLARGE; setting++) {
        muse_settings_set_text_size(setting);
        lambda_fonts_size_t sz = lambda_fonts_size_for_text_setting(setting);
        for (size_t k = 0; k < sizeof(SAMPLES) / sizeof(SAMPLES[0]); k++) {
            show(SAMPLES[k], true, t += 0.1f);
            const lv_font_t *font = lv_obj_get_style_text_font(s_caption_lbl, 0);
            assert(font == lambda_fonts_resolve(SAMPLES[k], sz.px));
            assert(font->line_height == lambda_fonts_line_height(sz.px));
            assert(lv_obj_get_style_transform_scale_x(s_caption_lbl, 0) == sz.scale * 256);
            check_glyphs(font, SAMPLES[k]);
            lv_point_t size;
            int content_w = lv_obj_get_width(s_caption_lbl);
            lv_text_get_size(&size, lv_label_get_text(s_caption_lbl), font, 0,
                             lv_obj_get_style_text_line_space(s_caption_lbl, 0), content_w, LV_TEXT_FLAG_NONE);
            assert(size.y <= lv_obj_get_height(s_caption_lbl));
        }
        long_text(SAMPLES[0], longbuf, sizeof(longbuf));
        show(longbuf, true, t += 0.1f);
        const lv_font_t *font = lv_obj_get_style_text_font(s_caption_lbl, 0);
        int box_w = lv_obj_get_width(s_caption_lbl);
        int lines = (lv_obj_get_height(s_caption_lbl) + LONG_LINE_SPACE) /
                    (lv_font_get_line_height(font) + LONG_LINE_SPACE);
        if (lines < 1) lines = 1;
        check_paging(lv_label_get_text(s_caption_lbl), font, box_w * sz.scale, lines, sz.scale);
    }
    lv_deinit();
    printf("long: compact long layout sizes, paging and fit OK\n");
}

static void test_latest(void)
{
    muse_board_t board = *sim_board_get();
    init_ui(&board);
    assert(s_home && s_tv);

    static const char *const SAMPLES[] = { SAMPLE_TC, SAMPLE_JP, SAMPLE_TH, SAMPLE_LATIN };
    float t = 1.0f;
    for (int setting = MUSE_TEXT_XSMALL; setting <= MUSE_TEXT_XLARGE; setting++) {
        muse_settings_set_text_size(setting);
        lambda_fonts_size_t sz = lambda_fonts_size_for_text_setting(setting);
        for (size_t k = 0; k < sizeof(SAMPLES) / sizeof(SAMPLES[0]); k++) {
            muse_review_forget();
            muse_review_store(muse_review_turn(), SAMPLES[k]);
            lv_tileview_set_tile(s_tv, muse_latest_reply_tile(), LV_ANIM_OFF);
            muse_latest_reply_tick();
            lv_obj_update_layout(lv_screen_active());
            const lv_font_t *font = lv_obj_get_style_text_font(s_label, 0);
            assert(font == lambda_fonts_resolve(SAMPLES[k], sz.px));
            assert(font->line_height == lambda_fonts_line_height(sz.px));
            assert(font->base_line == lambda_fonts_resolve("", sz.px)->base_line);
            assert(lv_obj_get_style_transform_scale_x(s_label, 0) == sz.scale * 256);
            assert(lv_obj_get_width(s_label) == 308 / sz.scale);
            check_glyphs(font, SAMPLES[k]);
            lv_point_t size;
            lv_text_get_size(&size, lv_label_get_text(s_label), font, 0,
                             lv_obj_get_style_text_line_space(s_label, 0),
                             lv_obj_get_width(s_label), LV_TEXT_FLAG_NONE);
            assert(size.x <= lv_obj_get_width(s_label));
            lv_tileview_set_tile(s_tv, s_face, LV_ANIM_OFF);
            update_status(MUSE_MODE_IDLE, t += 0.1f);
            lv_obj_update_layout(lv_screen_active());
        }
    }
    /* A long answer stays scrollable at Extra large's doubled 16 px. */
    muse_settings_set_text_size(MUSE_TEXT_XLARGE);
    muse_review_forget();
    char longbuf[1024];
    long_text(SAMPLE_TC, longbuf, sizeof(longbuf));
    muse_review_store(muse_review_turn(), longbuf);
    lv_tileview_set_tile(s_tv, muse_latest_reply_tile(), LV_ANIM_OFF);
    muse_latest_reply_tick();
    lv_obj_update_layout(lv_screen_active());
    int label_h = lv_obj_get_height(s_label);
    int scroll_bottom = lv_obj_get_scroll_bottom(s_scroll);
    assert(scroll_bottom >= 2 * label_h - lv_obj_get_height(s_scroll) - 8);

    /* A taller "New reply" transition at Extra large recomputes the bottom
     * scroll padding for the doubled label, so its last line stays reachable. */
    muse_settings_set_text_size(MUSE_TEXT_XLARGE);
    muse_review_forget();
    char oldbuf[128];
    snprintf(oldbuf, sizeof(oldbuf), "%s", SAMPLE_TC);
    muse_review_store(muse_review_turn(), oldbuf);
    lv_tileview_set_tile(s_tv, muse_latest_reply_tile(), LV_ANIM_OFF);
    muse_latest_reply_tick();
    lv_obj_update_layout(lv_screen_active());
    int old_label_h = lv_obj_get_height(s_label);
    char taller[1024];
    long_text(SAMPLE_TC, taller, sizeof(taller));
    muse_review_store(muse_review_turn(), taller);
    muse_latest_reply_tick();
    assert(!lv_obj_has_flag(s_new, LV_OBJ_FLAG_HIDDEN));
    lv_obj_send_event(s_new, LV_EVENT_CLICKED, NULL);
    assert(s_transition);
    lv_obj_update_layout(lv_screen_active());
    int new_label_h = lv_obj_get_height(s_label);
    assert(new_label_h > old_label_h);
    assert(s_applied_scale == 2);
    assert(lv_obj_get_style_pad_bottom(s_scroll, 0) == 4 + new_label_h);
    finish_transition(NULL);
    lv_obj_update_layout(lv_screen_active());
    assert(lv_obj_get_style_pad_bottom(s_scroll, 0) == 4 + new_label_h);
    lv_obj_scroll_to_y(s_scroll, 0, LV_ANIM_OFF);
    lv_obj_update_layout(s_scroll);
    assert(lv_obj_get_scroll_bottom(s_scroll) >=
           2 * new_label_h + 4 - lv_obj_get_height(s_scroll));
    lv_deinit();
    printf("latest: Latest Reply fonts, sizes and layout fit OK\n");
}

static lv_obj_t *find_label(lv_obj_t *obj, const char *needle, bool exact)
{
    if (lv_obj_check_type(obj, &lv_label_class)) {
        const char *text = lv_label_get_text(obj);
        if (text && (exact ? !strcmp(text, needle) : strstr(text, needle) != NULL)) {
            return obj;
        }
    }
    uint32_t n = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *found = find_label(lv_obj_get_child(obj, (int32_t)i), needle, exact);
        if (found) {
            return found;
        }
    }
    return NULL;
}

static void check_wrapped_glyphs(const lv_font_t *font, const char *text)
{
    const char *p = text;
    while (*p) {
        uint32_t cp = decode_cp(&p);
        if (cp <= 0x20) {
            continue;
        }
        lv_font_glyph_dsc_t g;
        assert(lv_font_get_glyph_dsc(font, &g, cp, 0));
        if (!(g.box_w > 0 && g.box_h > 0)) {
            fprintf(stderr, "wrapped glyph U+%04X in %s has box %dx%d\n", (unsigned)cp, text,
                    (int)g.box_w, (int)g.box_h);
            abort();
        }
        assert(!g.is_placeholder);
        assert(g.resolved_font != NULL);
    }
}

/* Menu, settings, home, status and pairing labels keep their existing primary
 * font for Latin text and wrap it with the 16 px Noto script fallback for
 * CJK or Thai text, with the primary's metrics and existing row geometry. */
static void test_labels(void)
{
    muse_board_t board = *sim_board_get();
    init_ui(&board);
    assert(s_home && s_settings);
    float t = 1.0f;

    /* The state label: CJK presence text uses the wrapped Montserrat 20; back
     * to Latin returns Montserrat 20 itself. */
    muse_state_set_presence(MUSE_PRESENCE_APPROVAL, "需要批准");
    update_status(MUSE_MODE_IDLE, t += 0.1f);
    lv_obj_update_layout(lv_screen_active());
    const lv_font_t *state_font = lv_obj_get_style_text_font(s_state_lbl, 0);
    assert(state_font != &lv_font_montserrat_20);
    assert(state_font->line_height == lv_font_get_line_height(&lv_font_montserrat_20));
    assert(state_font->base_line == (&lv_font_montserrat_20)->base_line);
    assert(resolved_for(state_font, 0x9700) ==
           (uintptr_t)lambda_fonts_script_chain("需要批准", 16));
    check_wrapped_glyphs(state_font, "需要批准");
    assert(lv_obj_get_height(s_state_lbl) >= lv_font_get_line_height(state_font));
    muse_state_set_presence(MUSE_PRESENCE_IDLE, "online");
    update_status(MUSE_MODE_IDLE, t += 0.1f);
    lv_obj_update_layout(lv_screen_active());
    assert(lv_obj_get_style_text_font(s_state_lbl, 0) == &lv_font_montserrat_20);

    /* Japanese (kana via TC) and Thai status labels pick their script chain too. */
    static const struct {
        const char *text;
        lambda_fonts_script_t script;
        uint32_t cp;
    } MORE_LABELS[] = {
        { "こんにちは", LAMBDA_FONTS_SCRIPT_TC, 0x3053 },
        { "สวัสดี", LAMBDA_FONTS_SCRIPT_THAI, 0x0E2A },
    };
    for (size_t i = 0; i < sizeof(MORE_LABELS) / sizeof(MORE_LABELS[0]); i++) {
        muse_state_set_presence(MUSE_PRESENCE_APPROVAL, MORE_LABELS[i].text);
        update_status(MUSE_MODE_IDLE, t += 0.1f);
        lv_obj_update_layout(lv_screen_active());
        const lv_font_t *f = lv_obj_get_style_text_font(s_state_lbl, 0);
        assert(f != &lv_font_montserrat_20);
        assert(f->line_height == lv_font_get_line_height(&lv_font_montserrat_20));
        assert(f->base_line == (&lv_font_montserrat_20)->base_line);
        assert(resolved_for(f, MORE_LABELS[i].cp) ==
               (uintptr_t)lambda_fonts_script_chain(MORE_LABELS[i].text, 16));
        check_wrapped_glyphs(f, MORE_LABELS[i].text);
        assert(lv_obj_get_height(s_state_lbl) >= lv_font_get_line_height(f));
    }
    muse_state_set_presence(MUSE_PRESENCE_IDLE, "online");
    update_status(MUSE_MODE_IDLE, t += 0.1f);
    lv_obj_update_layout(lv_screen_active());

    /* The home's state line in CJK wraps its type font. The reply caption
     * label also holds this text (hidden on the home) in the Noto resolver,
     * so find the wrapped type-font label. */
    muse_state_set_caption("颱風警告");
    update_status(MUSE_MODE_IDLE, t += 0.1f);
    update_chrome(t);
    lv_obj_update_layout(lv_screen_active());
    const lv_font_t *date_font = muse_type(s_w < s_h ? s_w : s_h)->date;
    lv_obj_t *home_line = NULL;
    lv_obj_t *stack[128];
    int ns = 0;
    stack[ns++] = lv_screen_active();
    while (ns > 0 && !home_line) {
        lv_obj_t *o = stack[--ns];
        if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), "颱風警告")) {
            const lv_font_t *f = lv_obj_get_style_text_font(o, 0);
            if (f != lambda_fonts_resolve("颱風警告", 16)) {
                assert(f != date_font);
                assert(f->line_height == lv_font_get_line_height(date_font));
                assert(f->base_line == date_font->base_line);
                assert(resolved_for(f, 0x98A8) ==
                       (uintptr_t)lambda_fonts_script_chain("颱風警告", 16));
                check_wrapped_glyphs(f, "颱風警告");
                assert(lv_obj_get_height(o) >= lv_font_get_line_height(f));
                home_line = o;
                break;
            }
        }
        uint32_t n = lv_obj_get_child_count(o);
        for (uint32_t i = 0; i < n && ns < 128; i++) {
            stack[ns++] = lv_obj_get_child(o, (int32_t)i);
        }
    }
    assert(home_line != NULL);

    /* Settings: a connected network with a CJK SSID wraps the status label;
     * a Latin row keeps its Montserrat 16. */
    sim_services_set_wifi(MUSE_WIFI_CONNECTED, "我的網路");
    muse_settings_ui_open("wifi");
    muse_settings_ui_tick(true);
    lv_obj_update_layout(lv_screen_active());
    lv_obj_t *wifi_label = find_label(lv_screen_active(), "我的網路", false);
    assert(wifi_label);
    const lv_font_t *wifi_font = lv_obj_get_style_text_font(wifi_label, 0);
    assert(wifi_font != &lv_font_montserrat_16);
    assert(wifi_font->line_height == lv_font_get_line_height(&lv_font_montserrat_16));
    assert(wifi_font->base_line == (&lv_font_montserrat_16)->base_line);
    assert(resolved_for(wifi_font, 0x6211) ==
           (uintptr_t)lambda_fonts_script_chain("我的網路", 16));
    check_wrapped_glyphs(wifi_font, "我的網路");
    assert(lv_obj_get_height(wifi_label) >= lv_font_get_line_height(wifi_font));
    lv_obj_t *latin_label = find_label(lv_screen_active(), "Muse remembers up to 8 networks", false);
    assert(latin_label);
    assert(lv_obj_get_style_text_font(latin_label, 0) == &lv_font_montserrat_16);

    /* Settings labels in Japanese (kana via TC) and Thai wrap the same primary. */
    for (size_t i = 0; i < sizeof(MORE_LABELS) / sizeof(MORE_LABELS[0]); i++) {
        sim_services_set_wifi(MUSE_WIFI_CONNECTED, MORE_LABELS[i].text);
        muse_settings_ui_open("wifi");
        muse_settings_ui_tick(true);
        lv_obj_update_layout(lv_screen_active());
        lv_obj_t *label = find_label(lv_screen_active(), MORE_LABELS[i].text, false);
        assert(label);
        const lv_font_t *f = lv_obj_get_style_text_font(label, 0);
        assert(f != &lv_font_montserrat_16);
        assert(f->line_height == lv_font_get_line_height(&lv_font_montserrat_16));
        assert(resolved_for(f, MORE_LABELS[i].cp) ==
               (uintptr_t)lambda_fonts_script_chain(MORE_LABELS[i].text, 16));
        check_wrapped_glyphs(f, MORE_LABELS[i].text);
    }

    /* Pairing card labels (title/hint) keep unscii/Montserrat primaries for
     * Latin and wrap Japanese/Thai text with the matching script fallback. */
    assert(s_pair_title && s_pair_hint);
    set_label_text(s_pair_title, SAMPLE_JP);
    set_label_text(s_pair_hint, SAMPLE_TH);
    lv_obj_update_layout(lv_screen_active());
    const lv_font_t *pair_title = lv_obj_get_style_text_font(s_pair_title, 0);
    const lv_font_t *pair_hint = lv_obj_get_style_text_font(s_pair_hint, 0);
    assert(pair_title->line_height == lv_font_get_line_height(&lv_font_montserrat_20));
    assert(resolved_for(pair_title, 0x3053) ==
           (uintptr_t)lambda_fonts_script_chain(SAMPLE_JP, 16));
    check_wrapped_glyphs(pair_title, SAMPLE_JP);
    assert(pair_hint->line_height == lv_font_get_line_height(&lv_font_montserrat_14));
    assert(resolved_for(pair_hint, 0x0E2A) ==
           (uintptr_t)lambda_fonts_script_chain(SAMPLE_TH, 16));
    check_wrapped_glyphs(pair_hint, SAMPLE_TH);
    set_label_text(s_pair_title, "Pairing code");
    set_label_text(s_pair_hint, "Enter it on your phone");
    lv_obj_update_layout(lv_screen_active());
    assert(muse_lang_label_font("Pairing code", lv_obj_get_style_text_font(s_pair_title, 0)) ==
           lv_obj_get_style_text_font(s_pair_title, 0));

    /* Latest Reply's own Latin title stays unscii-16. */
    lv_obj_t *latest_title = find_label(lv_screen_active(), "LATEST REPLY", true);
    assert(latest_title);
    assert(lv_obj_get_style_text_font(latest_title, 0) == &lv_font_unscii_16);

    lv_deinit();
    printf("labels: unchanged Latin primary fonts and CJK fallback wrapping/fit OK\n");
}

static void test_app(void)
{
    lv_init();
    assert(lambda_fonts_app_font(NULL, 14) == NULL);
    assert(lambda_fonts_app_font(NULL, 20) == NULL);

    const lv_font_t *chain16 = lambda_fonts_script_chain(SAMPLE_TC, 16);
    const lv_font_t *chain20 = lambda_fonts_script_chain(SAMPLE_TC, 20);
    assert(chain16 && chain20 && chain16 != chain20);

    const lv_font_t *w14 = lambda_fonts_app_font(&lv_font_montserrat_14, 14);
    assert(w14 && w14 != &lv_font_montserrat_14);
    assert(w14->line_height == lv_font_get_line_height(&lv_font_montserrat_14));
    assert(w14->base_line == lv_font_montserrat_14.base_line);
    assert(w14->fallback == chain16);
    assert(lambda_fonts_app_font(&lv_font_montserrat_14, 14) == w14);
    assert(lambda_fonts_app_font(&lv_font_montserrat_14, 19) == w14);

    const lv_font_t *w14_20 = lambda_fonts_app_font(&lv_font_montserrat_14, 20);
    assert(w14_20 && w14_20 != w14);
    assert(w14_20->line_height == lv_font_get_line_height(&lv_font_montserrat_14));
    assert(w14_20->base_line == lv_font_montserrat_14.base_line);
    assert(w14_20->fallback == chain20);
    assert(lambda_fonts_app_font(&lv_font_montserrat_14, 48) == w14_20);

    const lv_font_t *w16 = lambda_fonts_app_font(&lv_font_montserrat_16, 16);
    const lv_font_t *w20 = lambda_fonts_app_font(&lv_font_montserrat_20, 20);
    const lv_font_t *w28 = lambda_fonts_app_font(&lv_font_montserrat_28, 28);
    assert(w16 && w16->fallback == chain16);
    assert(w20 && w20->fallback == chain20);
    assert(w28 && w28->fallback == chain20);
    assert(w16->line_height == lv_font_get_line_height(&lv_font_montserrat_16));
    assert(w20->line_height == lv_font_get_line_height(&lv_font_montserrat_20));
    assert(w28->line_height == lv_font_get_line_height(&lv_font_montserrat_28));
    assert(w16->base_line == lv_font_montserrat_16.base_line);
    assert(w20->base_line == lv_font_montserrat_20.base_line);
    assert(w28->base_line == lv_font_montserrat_28.base_line);

    static const char *const MIXED = "Muse 你好，今日抽邊張牌？ สวัสดีครับ";
    const struct {
        const lv_font_t *font;
        const lv_font_t *chain;
        int px;
    } WRAPPED[] = {
        { w14, chain16, 16 },
        { w16, chain16, 16 },
        { w20, chain20, 20 },
        { w28, chain20, 20 },
    };
    for (size_t i = 0; i < sizeof(WRAPPED) / sizeof(WRAPPED[0]); i++) {
        const lv_font_t *f = WRAPPED[i].font;
        const lv_font_t *chain = WRAPPED[i].chain;
        int px = WRAPPED[i].px;
        check_wrapped_glyphs(f, MIXED);
        assert(resolved_for(f, 'H') == (uintptr_t)f);
        assert(resolved_for(f, 0x4F60) == (uintptr_t)chain);          /* 你 */
        assert(resolved_for(f, 0x908A) == (uintptr_t)chain);          /* 邊 */
        assert(resolved_for(f, 0x0E2A) == (uintptr_t)chain->fallback);   /* ส */
        lv_font_glyph_dsc_t g;
        assert(lv_font_get_glyph_dsc(f, &g, 0x4F60, 0));
        assert(g.resolved_font && g.resolved_font->line_height == lambda_fonts_line_height(px));
        assert(g.resolved_font->base_line == lambda_fonts_resolve("", px)->base_line);
    }

    /* Real LVGL bitmap decoding for a Latin, Chinese and Thai glyph through
     * the wrapper. */
    lv_draw_buf_t *draw_buf = lv_draw_buf_create(32, 32, LV_COLOR_FORMAT_A8, 0);
    assert(draw_buf);
    static const uint32_t GLYPHS[] = { 'H', 0x4F60, 0x0E2A };
    for (size_t i = 0; i < sizeof(GLYPHS) / sizeof(GLYPHS[0]); i++) {
        lv_font_glyph_dsc_t g;
        assert(lv_font_get_glyph_dsc(w16, &g, GLYPHS[i], 0));
        assert(!g.is_placeholder && g.box_w > 0 && g.box_h > 0);
        assert(lv_font_get_glyph_bitmap(&g, draw_buf) != NULL);
        lv_font_glyph_release_draw_data(&g);
    }
    lv_draw_buf_destroy(draw_buf);

    /* The cache keeps at most eight wrappers; once full, lookups return the
     * shared TC->Thai chain head, never the bare primary. */
    for (int i = 0; i < 64; i++) {
        dummies[i].get_glyph_dsc = dummy_get_glyph_dsc;
    }
    bool exhausted = false;
    for (int i = 0; i < 64; i++) {
        const lv_font_t *f = lambda_fonts_app_font(&dummies[i], 16);
        assert(f != &dummies[i]);
        if (f == chain16) {
            assert(resolved_for(f, 0x4F60) == (uintptr_t)chain16);
            exhausted = true;
            break;
        }
        assert(f->fallback == chain16);
        assert(resolved_for(f, 0x4F60) == (uintptr_t)chain16);
    }
    assert(exhausted);

    lv_deinit();
    printf("app: cached wrapper identity, size chains, metrics and glyphs OK\n");
}

static void test_subs(void)
{
    muse_board_t board = *sim_board_get();
    init_ui(&board);
    assert(muse_subs_ready());
    const mg_subs_caps_t *caps = muse_subs_caps();
    assert(caps);
    assert(!(caps->flags & 0x20));   /* CJK/Thai capable with Lambda fonts */
    assert(caps->flags & 0x08);      /* ms timing */
    assert(caps->lines == MUSE_SUBS_VIDEO_LINES);
    assert(caps->chars_per_line > 0);

    static const char *const SAMPLES[] = { SAMPLE_TC, SAMPLE_JP, SAMPLE_TH, SAMPLE_LATIN };
    static const char *const PREFIXES[] = { "\xE4\xBD\xA0\xE5\xA5\xBD", "\xE3\x81\x93\xE3\x82\x93\xE3\x81\xAB\xE3\x81\xA1\xE3\x81\xAF",
                                            "\xE0\xB8\xAA\xE0\xB8\xA7\xE0\xB8\xB1\xE0\xB8\xAA\xE0\xB8\x94\xE0\xB8\xB5", "Hello" };
    for (int setting = MUSE_TEXT_XSMALL; setting <= MUSE_TEXT_XLARGE; setting++) {
        muse_settings_set_text_size(setting);
        lambda_fonts_size_t sz = lambda_fonts_size_for_text_setting(setting);
        for (size_t k = 0; k < sizeof(SAMPLES) / sizeof(SAMPLES[0]); k++) {
            muse_subs_bench(SAMPLES[k], 0);
            muse_subs_tick();
            lv_obj_update_layout(lv_layer_sys());
            const lv_font_t *want_font = lambda_fonts_resolve(SAMPLES[k], sz.px);
            assert(want_font->line_height == lambda_fonts_line_height(sz.px));
            assert(want_font->base_line == lambda_fonts_resolve("", sz.px)->base_line);

            lv_obj_t *label = NULL;
            lv_obj_t *stack[64];
            uint32_t nstack = 0;
            for (uint32_t i = 0; i < lv_obj_get_child_count(lv_layer_sys()) && nstack < 64; i++) {
                stack[nstack++] = lv_obj_get_child(lv_layer_sys(), (int32_t)i);
            }
            while (nstack) {
                lv_obj_t *o = stack[--nstack];
                if (lv_obj_check_type(o, &lv_label_class)) {
                    const char *txt = lv_label_get_text(o);
                    if (strstr(txt, PREFIXES[k])) {
                        label = o;
                        break;
                    }
                }
                for (uint32_t i = 0; i < lv_obj_get_child_count(o) && nstack < 64; i++) {
                    stack[nstack++] = lv_obj_get_child(o, (int32_t)i);
                }
            }
            assert(label);
            const lv_font_t *font = lv_obj_get_style_text_font(label, 0);
            assert(font == want_font);
            assert(font->line_height == lambda_fonts_line_height(sz.px));
            assert(font->base_line == lambda_fonts_resolve("", sz.px)->base_line);
            assert(lv_obj_get_style_transform_scale_x(label, 0) == sz.scale * 256);
            assert(lv_obj_get_style_transform_scale_y(label, 0) == sz.scale * 256);
            lv_obj_t *band = lv_obj_get_parent(label);
            int band_w = lv_obj_get_width(band);
            int logical_w = band_w / sz.scale > 0 ? band_w / sz.scale : 1;
            assert(lv_obj_get_width(label) == logical_w);
            int content_w = (band_w - 2 * MUSE_SUBS_PAD_X) / sz.scale;
            assert(content_w > 0);
            const char *text = lv_label_get_text(label);
            int lines = 1;
            for (const char *p = text;; p++) {
                const char *eol = strchr(p, '\n');
                int n = eol ? (int)(eol - p) : (int)strlen(p);
                char line[MUSE_SUBS_LINE_MAX];
                assert(n < (int)sizeof(line));
                memcpy(line, p, (size_t)n);
                line[n] = 0;
                lv_point_t size;
                lv_text_get_size(&size, line, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
                assert(size.x <= content_w);
                assert(size.y <= font->line_height);
                if (eol) {
                    lines++;
                    p = eol;
                } else {
                    break;
                }
            }
            assert(lines * font->line_height * sz.scale + 2 * MUSE_SUBS_PAD_Y <= lv_obj_get_height(band));
            const char *p = text;
            while (*p) {
                uint32_t cp = decode_cp(&p);
                if (cp < 0x20 || cp == '\n' || cp == '\r') {
                    continue;
                }
                const char *np = p;
                uint32_t next = *np ? decode_cp(&np) : 0;
                lv_font_glyph_dsc_t g;
                assert(lv_font_get_glyph_dsc(font, &g, cp, next));
                assert(!g.is_placeholder);
                assert(g.resolved_font);
                assert(g.resolved_font->line_height == font->line_height);
                assert(g.resolved_font->base_line == font->base_line);
            }
        }
    }

    /* The manual glyph compositor over video resolves each script's real
     * glyph through the Lambda fallback chain (including kana via TC)
     * and draws it centered on the normalized line metrics, magnified for
     * Extra large's doubled 16 px. */
    static const char *const GLYPHS[] = { "\xE4\xB8\xAD", "\xE3\x81\x82", "\xE0\xB8\x81", "A", "\xE9\xAC\xB1" };
    for (int setting = MUSE_TEXT_MEDIUM; setting <= MUSE_TEXT_XLARGE; setting += 2) {
        muse_settings_set_text_size(setting);
        lambda_fonts_size_t sz = lambda_fonts_size_for_text_setting(setting);
        int scale = sz.scale;
        int line_h = lambda_fonts_line_height(sz.px);
        int base = lambda_fonts_resolve("", sz.px)->base_line;
        for (size_t k = 0; k < sizeof(GLYPHS) / sizeof(GLYPHS[0]); k++) {
            muse_subs_bench(GLYPHS[k], 0);
            muse_subs_frame_shown(1);
            muse_board_win_t r;
            uint32_t gen = 0;
            assert(muse_subs_overlay_rect(&r, &gen));
            assert(r.w > 0 && r.h == 2 * line_h * scale + 2 * MUSE_SUBS_PAD_Y);
            int stride = board.width * 2;
            uint8_t *buf = calloc(1, (size_t)stride * (size_t)board.height);
            assert(buf);
            muse_subs_overlay(buf, stride, 0, 0, board.width, board.height);

            const lv_font_t *font = lambda_fonts_resolve(GLYPHS[k], sz.px);
            const char *p = GLYPHS[k];
            uint32_t cp = decode_cp(&p);
            assert(*p == 0);
            lv_font_glyph_dsc_t g;
            assert(lv_font_get_glyph_dsc(font, &g, cp, 0) && !g.is_placeholder);
            int adv_w = g.adv_w * scale;
            int box_w = g.box_w * scale, box_h = g.box_h * scale;
            int ofs_x = g.ofs_x * scale, ofs_y = g.ofs_y * scale;
            const lv_font_fmt_txt_dsc_t *fdsc = (const lv_font_fmt_txt_dsc_t *)g.resolved_font->dsc;
            bool compressed = fdsc && fdsc->bitmap_format != LV_FONT_FMT_TXT_PLAIN;
            uint8_t scratch[LV_DRAW_BUF_SIZE(32, 48, LV_COLOR_FORMAT_A8)];
            lv_draw_buf_t db;
            const uint8_t *a8 = NULL;
            const uint8_t *bm = NULL;
            int bpp = 0, stride_bits = 0, maxv = 0;
            if (compressed) {
                assert(g.box_w <= 32 && g.box_h <= 48);
                assert(lv_draw_buf_init(&db, g.box_w, g.box_h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO,
                                        scratch, sizeof(scratch)) == LV_RESULT_OK);
                g.req_raw_bitmap = 0;
                assert(lv_font_get_glyph_bitmap(&g, &db));
                a8 = db.data;
            } else {
                g.req_raw_bitmap = 1;
                bm = g.resolved_font->get_glyph_bitmap(&g, NULL);
                assert(bm);
                bpp = g.format == LV_FONT_GLYPH_FORMAT_A1 ? 1 : g.format == LV_FONT_GLYPH_FORMAT_A2 ? 2
                      : g.format == LV_FONT_GLYPH_FORMAT_A4 ? 4 : g.format == LV_FONT_GLYPH_FORMAT_A8 ? 8 : 0;
                assert(bpp > 0 && box_w > 0 && box_h > 0);
                stride_bits = g.stride ? g.stride * 8 : g.box_w * bpp;
                maxv = (1 << bpp) - 1;
            }
            assert((a8 || bm) && box_w > 0 && box_h > 0);
            int line_y = MUSE_SUBS_PAD_Y + (MUSE_SUBS_VIDEO_LINES - 1) * line_h * scale;
            int gx = r.x + (r.w - adv_w) / 2 + ofs_x;
            int gy = r.y + line_y + (line_h - base) * scale - box_h - ofs_y;
            int seen = 0;
            for (int ly = 0; ly < r.h; ly++) {
                for (int lx = 0; lx < r.w; lx++) {
                    uint8_t alpha = 0;
                    int c = r.x + lx - gx, row = r.y + ly - gy;
                    if (c >= 0 && c < box_w && row >= 0 && row < box_h) {
                        int sc = c / scale, sr = row / scale;
                        if (a8) {
                            alpha = a8[sr * db.header.stride + sc];
                        } else {
                            int bit = sr * stride_bits + sc * bpp;
                            int v = (bm[bit >> 3] >> (8 - bpp - (bit & 7))) & maxv;
                            alpha = (uint8_t)(v * 255 / maxv);
                        }
                    }
                    uint16_t want = muse_subs_blend565(0, 0, alpha);
                    size_t at = (size_t)(r.y + ly) * (size_t)stride + (size_t)(r.x + lx) * 2;
                    assert(buf[at] == (uint8_t)(want >> 8));
                    assert(buf[at + 1] == (uint8_t)want);
                    if (alpha) {
                        seen++;
                    }
                }
            }
            assert(seen > 0);
            free(buf);
        }
    }
    lv_deinit();
    printf("subs: mapped sizes, 16 px doubled, wrapping fit, capabilities and compositor glyphs OK\n");
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    if (!strcmp(argv[1], "resolver")) {
        test_resolver();
    } else if (!strcmp(argv[1], "ui")) {
        test_ui();
    } else if (!strcmp(argv[1], "ui_band")) {
        test_ui_band();
    } else if (!strcmp(argv[1], "compact")) {
        test_compact();
    } else if (!strcmp(argv[1], "long")) {
        test_long();
    } else if (!strcmp(argv[1], "latest")) {
        test_latest();
    } else if (!strcmp(argv[1], "labels")) {
        test_labels();
    } else if (!strcmp(argv[1], "app")) {
        test_app();
    } else if (!strcmp(argv[1], "subs")) {
        test_subs();
    } else {
        fprintf(stderr, "unknown mode: %s\n", argv[1]);
        return 2;
    }
    return 0;
}
