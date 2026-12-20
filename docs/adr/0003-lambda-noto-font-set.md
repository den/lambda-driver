# Lambda Noto font set and Cantonese coverage

Voice-note replies and captions on the ESP-Mosaico needed one legible typeface
across Traditional Chinese, Thai and Latin. The original CJK path
used GNU Unifont at 16 px in 1-bit, Latin used Montserrat or unscii, and Thai
had no fallback. The display image must stay within the Mosaico's fixed
6 MB `ota_0` slot.

## Decision

Add the opt-in `lambda_fonts` component (default-off
`CONFIG_LAMBDA_FONTS_ENABLE`, enabled by the tracked Personal Mosaico overlay).
It contains Noto Sans Medium fonts for Latin, Noto Sans CJK TC Medium and
loopless Noto Sans Thai Medium at 16 and 20 px, 4 bpp: six font files in three
script families (Latin, TC and Thai).

The component resolves a font chain from the text: Thai when Thai is present,
Traditional Chinese otherwise (including kana and Japanese text), with the
other script font after the primary so mixed lines still draw. All script
fonts are wrapped to shared line-height and base-line metrics per size. The
Text size setting maps Extra small/Small to 16 px, Medium/Large to 20 px and
Extra large to 16 px doubled. Reply text, captions, live-call subtitles and the
Latest Reply body use this chain for every script, including Latin and digits.
Menus, settings and home UI keep their existing primary fonts and use the
Noto 16 px script chain only as fallback for CJK (including kana/Japanese) or
Thai text.

When Lambda fonts are enabled, the legacy Unifont and Noto Sans SC CJK sources
are not linked. `MUSE_CJK=1` remains accepted and works because the Lambda set
supplies CJK. The existing paths and tests are unchanged when the option is
off.

A generator script pins source commits and SHA-256 hashes and converts the
fonts with `lv_font_conv@1.5.3`; source OTF/TTF files stay out of the repo.
Traditional Chinese uses the full Noto Sans CJK TC Medium OTF and the
`charset_tc.txt` set of 7,185 code points: Big5 common-use hanzi plus the
常用香港外字表 (Common Hong Kong External Characters, version 1.8 by 內木一郎,
CC BY 4.0) and common Cantonese extras (`偈`, `誒`), kana and CJK
punctuation/fullwidth forms. The TC fonts are
LVGL-compressed (RLE) and `LAMBDA_FONTS_ENABLE` selects
`LV_USE_FONT_COMPRESSED`; the live-call subtitle compositor expands compressed
glyphs through an A8 draw buffer.

Japanese support was dropped from the Lambda font set to keep the fixed 6 MB
Mosaico `ota_0` slot available for Muse WebAssembly apps
([ADR 0004](0004-default-webassembly-apps-personal-mosaico.md)). There is
no Japanese font file, charset, generator input, script family or font-chain
entry. Kana and common Japanese CJK text resolve through the TC fallback,
which already includes kana and CJK forms. Some Japanese shinjitai forms are
not in the TC subset—for example 万 (U+4E07), 剥 (U+5265), 頬 (U+982C) and
𠮟 (U+20B9F)—and remain unsupported; this limitation is accepted rather than
covered by a separate Japanese subset.

## Considered Options

- **Keep Unifont and add only missing glyphs.** Unifont's 1-bit style stayed
  inconsistent with Latin and Thai, and the first Big5-common TC subset was
  not sufficient for real Cantonese replies.
- **Use only the Noto Sans CJK SubsetOTF TC file.** Its 20,745-code-point cmap
  misses 325 characters from the 常用香港外字表; the full 44,810-code-point TC
  OTF is needed for the common Hong Kong external set.
- **Keep Japanese fonts and drop another script or size.** The Japanese fonts
  were the largest removable data after Cantonese TC expansion; dropping a
  font size or lower bpp would change the agreed text-size behavior or glyph
  quality, and Cantonese coverage had to stay.
- **Drop a font size or lower bpp instead of compressing TC.** That changed the
  agreed text-size behavior or glyph quality; keeping both sizes at 4 bpp and
  compressing only TC preserved the UI contract.
- **Reuse Montserrat/Unifont for Latin.** Mixed-script replies would switch
  families and sizes; Noto Sans Latin keeps one appearance.

## Consequences

- Dropping the Japanese fonts leaves Latin, TC and Thai at 16 and 20 px with
  Cantonese coverage and TC compression unchanged, and frees flash in the
  fixed 6,291,456-byte `ota_0` slot for enabling Muse WebAssembly apps. The
  earlier four-script image was 6,114,128 bytes with 177,328 bytes (2.8%) free;
  the six-font image is 5,281,680 bytes with 1,009,776 bytes (16.0%) free, and
  must continue to pass the Mosaico fit check.
- Expanding TC from 5,809 to 7,185 code points added real Cantonese coverage
  (`攞`, `揸`, `啱`, `畀`, `嗌`, `搵`, `嚿`, `啩`, `冚`, `煲`, `噏`, `黐`, `嘥`
  and others), but the subset still does not cover every CJK/HKSCS character,
  Korean or Japanese shinjitai glyph missing from TC; those remain outside
  scope.
- Thai combining marks keep their supplied static positions; complex Thai
  shaping is not implemented.
- Compressed TC glyphs impose LVGL decompression at draw time and require
  `LV_USE_FONT_COMPRESSED`; the subtitle compositor has a dedicated
  compressed-glyph path. Lambda-disabled builds do not pay this cost.
- The simulator Lambda suite covers TC/TH/Latin classification (kana and
  Japanese resolve through TC), glyph availability (including Cantonese
  samples), shared metrics, Text size mapping, caption/subtitle/label/
  latest-reply layout, Mosaico 480x480 geometry and compressed-glyph subtitle
  drawing. The generator host test still fails safely on checksum mismatch. A
  final build and post-flash smoke check pass on the Mosaico.
