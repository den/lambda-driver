# lambda_fonts

Opt-in Noto Sans Medium font set for the fork's Latin, Traditional Chinese,
Japanese and Thai replies and captions. The component is named consistently
with `lambda_tts` and is off by default: `CONFIG_LAMBDA_FONTS_ENABLE` (`Kconfig`)
depends on `MUSE_ENABLED` and defaults to `n`. With the option off the
`CMakeLists.txt` registers no source files, so none of the generated font data
is linked into the image. Only the Personal build turns it on
(`devices/sdkconfig.lambda-driver`).

When enabled, the legacy Unifont (`components/muse/fonts/muse_font_cjk_16.c`)
and Noto Sans SC (`muse_font_cjk_noto_16.c`) CJK fallback fonts are not
compiled or linked, even if an overlay such as `devices/sdkconfig.muse-cjk`
still sets `CONFIG_MUSE_CJK_FONT=y` for `MUSE_CJK=1` builds. Their legacy
`#if CONFIG_MUSE_CJK_FONT` branches are disabled under Lambda fonts. With the
option off, the existing Unifont/Noto Sans SC paths and tests are unchanged.

## Generated fonts

All eight files are LVGL 9 bitmap fonts, 4 bpp, generated without compression by
`tools/muse/gen_lambda_fonts.sh` with `lv_font_conv@1.5.3`. Each file exposes one
`lv_font_t`:

| Symbol | File | Source | Size |
|---|---|---|---|
| `lambda_font_latin_16` | `fonts/lambda_font_latin_16.c` | Noto Sans Medium 2.015 | 16 px |
| `lambda_font_latin_20` | `fonts/lambda_font_latin_20.c` | Noto Sans Medium 2.015 | 20 px |
| `lambda_font_tc_16` | `fonts/lambda_font_tc_16.c` | Noto Sans TC Medium 2.004 | 16 px |
| `lambda_font_tc_20` | `fonts/lambda_font_tc_20.c` | Noto Sans TC Medium 2.004 | 20 px |
| `lambda_font_jp_16` | `fonts/lambda_font_jp_16.c` | Noto Sans JP Medium 2.004 | 16 px |
| `lambda_font_jp_20` | `fonts/lambda_font_jp_20.c` | Noto Sans JP Medium 2.004 | 20 px |
| `lambda_font_thai_16` | `fonts/lambda_font_thai_16.c` | Noto Sans Thai Medium 2.002 (loopless) | 16 px |
| `lambda_font_thai_20` | `fonts/lambda_font_thai_20.c` | Noto Sans Thai Medium 2.002 (loopless) | 20 px |

Measured from the generated files:

| Font | Glyphs | Bitmap bytes | Raw line height / base line |
|---|---:|---:|---:|
| `lambda_font_latin_16` | 394 | 23,942 | 22 / 4 |
| `lambda_font_latin_20` | 394 | 35,358 | 27 / 5 |
| `lambda_font_tc_16` | 5,800 | 697,770 | 31 / 9 |
| `lambda_font_tc_20` | 5,800 | 1,081,375 | 38 / 11 |
| `lambda_font_jp_16` | 2,617 | 295,477 | 31 / 9 |
| `lambda_font_jp_20` | 2,617 | 458,327 | 38 / 11 |
| `lambda_font_thai_16` | 87 | 3,274 | 19 / 5 |
| `lambda_font_thai_20` | 87 | 4,765 | 23 / 6 |

The bitmap totals are about 0.97 MiB at 16 px and 1.51 MiB at 20 px (2.48 MiB
for both sizes); the C files also carry glyph descriptors and cmaps, about
17.5 MiB of source text in total. The raw Noto metrics differ by script, so
`lambda_fonts.c` wraps every script font with shared normalized metrics per
size: 16 px reports line height 31 and base line 9, and 20 px reports 38 and
11, matching the largest raw metrics in the set. `LAMBDA_FONTS_ENABLE` selects
LVGL's `LV_FONT_FMT_TXT_LARGE` because the CJK subsets carry more than 64 KB of
glyph data.

## Resolver

`lambda_fonts.h` exposes the script classification and font selection used by
replies and captions:

- `lambda_fonts_classify(text)` returns JP when kana is present, TH when Thai
  is present, TC for other CJK, and Latin otherwise. `lambda_fonts_scan(text)`
  reports the individual Han, kana, Thai and CJK flags, and
  `lambda_fonts_is_{han,kana,thai}` test single code points.
- `lambda_fonts_resolve(text, px)` returns the normalized Noto Sans Latin
  primary with the script fallback chain for `text`: JP for kana, TH for Thai,
  TC otherwise, with JP as the fallback for Han glyphs missing from TC. The
  chain includes the other script fonts after that so mixed lines still draw.
- `lambda_fonts_script_chain(text, px)` returns only that script fallback
  chain (NULL for Latin-only text),
  `lambda_fonts_resolve_scripts()` / `lambda_fonts_resolve_words()` apply the
  same rules to pre-scanned script flags or spans (the live-call subtitle
  band scans its revealed words through the latter).
- `lambda_fonts_size_for_text_setting(setting)` maps the Text size setting
  order (`MUSE_TEXT_XSMALL`..`MUSE_TEXT_XLARGE`): Extra small and Small are
  16 px, Medium and Large are 20 px, and Extra large is 16 px doubled.
  `lambda_fonts_line_height(px)` reports the shared line height (each font
  wrapper also reports the normalized base line).
  `lambda_fonts_style_scaled_label()` applies a mapped font
  and logical box with the matching `transform_scale` and pivot, used by
  reply, band, long and Latest Reply labels; `lambda_fonts_pager_*()` holds
  the caption pager's size and font callback.
- With `CONFIG_MUSE_EMOJI`, every resolved chain ends in a normalized copy of
  `muse_font_emoji_16`, so enabling Lambda fonts keeps emoji captions and
  replies rendering instead of dropping their emoji fallback.

Label-style surfaces (menu, settings, home, status and pairing labels) keep
their existing Montserrat, unscii or panel primary font for Latin text. When
a label contains Han, kana or Thai, `lambda_fonts_label_font()` (called from
the small `muse_lang_label_font` hook) wraps that primary with the 16 px
`lambda_fonts_script_chain` selected by the text, keeping the primary's line
height and baseline so rows and layouts still fit. Its bounded cache is
shared by all labels; if the font or chain-copy cache fills, it returns the
shared Noto script chain (and logs a warning) rather than silently unwrapping
the primary and drawing boxes.

Latest Reply's body uses the Noto resolver at the mapped Text size, just like
replies and captions. Its chrome labels (the "LATEST REPLY" title and "New
reply" button) keep their unscii-16 primary with the label fallback.

The resolver is compiled only when `CONFIG_LAMBDA_FONTS_ENABLE` is on. With
the option off, the component registers no sources and the existing Unifont
and Montserrat reply/caption paths run unchanged. The simulator test target
`muse_lambda_fonts_test` (`muse_lambda_fonts_{resolver,ui,compact,long,latest,labels,subs}`,
plus Mosaico 480x480 geometry variants in CTest) checks classification, glyph
availability, shared metrics, size mapping, paging/layout fit, label fallback,
Latest Reply (including its Extra large new-reply padding), emoji fallback and
the live-call subtitle band with real LVGL. The subtitle band follows the Text
size mapping (16 px, 20 px, or 16 px doubled), scales its band and tall label,
and its manual glyph compositor resolves glyphs through the fallback chain and
draws the Extra large doubled bitmaps.

## Coverage

- **Latin.** U+0020-007E, Latin-1 and Latin Extended-A U+00C0-017F, U+01A0-01B0
  and Vietnamese U+1EA0-1EF9: all 394 code points are present.
- **Traditional Chinese.** `charset_tc.txt` holds the existing 5,809-code-point
  set: Big5 common-use hanzi, Cantonese extras, kana and CJK
  punctuation/fullwidth forms. The pinned Noto Sans TC Medium source supplies
  5,800 glyphs; the nine code points absent from the source are U+2017, U+201B,
  U+201F, U+2023, U+2024, U+3040, U+3097, U+3098 and U+FF00.
- **Japanese.** `charset_jp_joyo.txt` holds the 2,136 Joyo kanji (the 2010
  Cabinet list) plus the four JIS X 0208 forms they replaced (U+53F1, U+586B,
  U+5265 and U+982C); kana U+3040-30FF, CJK punctuation U+3000-303F and
  fullwidth forms U+FF00-FFEF are added as ranges: 2,617 glyphs. The earlier
  full JIS X 0208 kanji subset (6,832 glyphs) overflowed the Mosaico slot; see
  below.
- **Thai.** U+0E00-0E7F, 87 glyphs present in the loopless font. The font's
  static glyph positions keep combining marks; there is no complex shaping.

Korean and CJK outside these subsets are not covered.

## Footprint and Mosaico build

`cd esp32 && MUSE_CJK=1 tools/muse/board.sh build mosaico` builds the Personal
Mosaico image with `CONFIG_LAMBDA_FONTS_ENABLE=y` and `CONFIG_MUSE_CJK_FONT=y`;
the legacy Unifont CJK font is not compiled or linked. With the full JIS X 0208
Japanese subset the linked app was 7,522,336 bytes (`0x72c820`), overflowing
the 6,291,456-byte (`0x600000`) `ota_0` slot by 1,230,880 bytes (`0x12c820`).
Reducing Japanese to the Joyo set above and rebuilding cleanly gives
6,043,104 bytes, with 248,352 bytes (3.9%) free in `ota_0`. All four scripts and
both 16 and 20 px sizes remain in the image.

## Sources and pinned hashes

`tools/muse/gen_lambda_fonts.sh` downloads these files at pinned commits and
checks each SHA-256 before generating anything:

- `notofonts/noto-cjk` commit
  `f8d157532fbfaeda587e826d4cd5b21a49186f7c`
  - `Sans/SubsetOTF/TC/NotoSansTC-Medium.otf`:
    `bf206dca0975779bac71cb49a037a364156ca98a0c431b1b7d6b29fb8952ac7e`
  - `Sans/SubsetOTF/JP/NotoSansJP-Medium.otf`:
    `f396a3b57256e4515be9cb41f7aac54766d654890082a9f1b5c2451b5c093d8a`
- `notofonts/notofonts.github.io` commit
  `1b7533d520de10deaac4179bd5c4735410868e2f`
  - `fonts/NotoSans/unhinted/ttf/NotoSans-Medium.ttf`:
    `220e74546aee1b9a17cd50025dd917a064d0224e653f562287446c2328e4160b`
  - `fonts/NotoSansThai/unhinted/ttf/NotoSansThai-Medium.ttf`:
    `043a0473caaca159557b0965709cbef586125167771e7714cc7163960175d2f9`

The loopless Noto Sans Thai file is used for closer family consistency; the
looped file is only a reference and is not downloaded or generated. The source
OTF/TTF files are not committed to the repository.

## Regenerate

From `esp32/`:

```sh
tools/muse/gen_lambda_fonts.sh
```

Needs `curl`, `shasum`, `python3` and `npx` (which fetches
`lv_font_conv@1.5.3`). The script reads `charset_tc.txt` and
`charset_jp_joyo.txt` (the latter plus Python's Unicode ranges for kana, CJK
punctuation and fullwidth forms), generates all eight files into a temporary
directory and copies them over `fonts/` only after every source hash and every
conversion succeeds. A failed download or checksum leaves the checked-in fonts
untouched. `charset_jp_joyo.txt` was derived from the 2010 Joyo kanji table
published at <https://x0213.org/joyo-kanji-code/joyo-kanji-code-u.csv> (not
authorized by an official organization; distribution unlimited), plus the
four JIS X 0208 forms above.

## License and notices

The fonts are conversions of unaltered subsets of Noto Sans TC/JP Medium (Noto
Sans CJK, © 2014-2021 Adobe) and Noto Sans/Noto Sans Thai Medium (© 2022 The
Noto Project Authors), licensed under the SIL Open Font License, Version 1.1.
`OFL.txt` carries the copyright notices and the full license. Each generated
C file repeats its source notice above `lv_font_conv`'s header and includes
`lvgl.h` instead of `lvgl/lvgl.h`.
