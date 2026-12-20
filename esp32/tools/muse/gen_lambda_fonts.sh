#!/bin/sh
# Copyright (c) Meta Platforms, Inc. and affiliates.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

# Regenerates components/lambda_fonts/fonts/lambda_font_{latin,tc,jp,thai}_{16,20}.c:
# Noto Sans Medium, Noto Sans CJK TC Medium, Noto Sans JP Medium and loopless
# Noto Sans Thai Medium at 16 and 20 px, 4 bpp. TC is LVGL-compressed to fit
# the expanded Cantonese charset in the Mosaico slot; the other fonts are
# uncompressed. Every source is downloaded from a pinned commit and checked
# before any font is written.
# Needs curl, shasum, python3 and npx.
set -eu

HERE="$(cd "$(dirname "$0")/../.." && pwd)"
COMP="$HERE/components/lambda_fonts"
OUT="$COMP/fonts"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/out"

# Noto Sans CJK at a fixed commit for TC and JP, Noto Sans and Noto Sans Thai
# at another fixed commit. Anything else that comes back stops the script
# before it writes a font.
NOTO_CJK_COMMIT=f8d157532fbfaeda587e826d4cd5b21a49186f7c
NOTO_COMMIT=1b7533d520de10deaac4179bd5c4735410868e2f

fetch() { # file sha256 url
    curl -fsSL -o "$TMP/$1" "$3"
    echo "$2  $TMP/$1" | shasum -a 256 -c - >/dev/null || {
        echo "$1: SHA-256 is not $2; not writing fonts" >&2
        exit 1
    }
}

fetch NotoSansCJKtc-Medium.otf \
    2905dd3de65d7b7de764596e2294978407986f4cc0a66c9584c5b95c5aa9572e \
    "https://github.com/notofonts/noto-cjk/raw/$NOTO_CJK_COMMIT/Sans/OTF/TraditionalChinese/NotoSansCJKtc-Medium.otf"
fetch NotoSansJP-Medium.otf \
    f396a3b57256e4515be9cb41f7aac54766d654890082a9f1b5c2451b5c093d8a \
    "https://github.com/notofonts/noto-cjk/raw/$NOTO_CJK_COMMIT/Sans/SubsetOTF/JP/NotoSansJP-Medium.otf"
fetch NotoSans-Medium.ttf \
    220e74546aee1b9a17cd50025dd917a064d0224e653f562287446c2328e4160b \
    "https://github.com/notofonts/notofonts.github.io/raw/$NOTO_COMMIT/fonts/NotoSans/unhinted/ttf/NotoSans-Medium.ttf"
fetch NotoSansThai-Medium.ttf \
    043a0473caaca159557b0965709cbef586125167771e7714cc7163960175d2f9 \
    "https://github.com/notofonts/notofonts.github.io/raw/$NOTO_COMMIT/fonts/NotoSansThai/unhinted/ttf/NotoSansThai-Medium.ttf"

latin_notice() {
    cat <<'EOF'
/*
 * Noto Sans Medium 2.015 from Noto Sans
 * (https://github.com/notofonts/notofonts.github.io), an unaltered subset
 * converted for LVGL by tools/muse/gen_lambda_fonts.sh.
 * Copyright 2022 The Noto Project Authors (https://github.com/notofonts/latin-greek-cyrillic).
 * Licensed under the SIL Open Font License 1.1; see OFL.txt.
 */

EOF
}

tc_notice() {
    cat <<'EOF'
/*
 * Noto Sans CJK TC Medium 2.004 from Noto Sans CJK
 * (https://github.com/notofonts/noto-cjk), an unaltered subset converted for
 * LVGL by tools/muse/gen_lambda_fonts.sh.
 * © 2014-2021 Adobe (http://www.adobe.com/).
 * Licensed under the SIL Open Font License 1.1; see OFL.txt.
 */

EOF
}

jp_notice() {
    cat <<'EOF'
/*
 * Noto Sans JP Medium 2.004 from Noto Sans CJK
 * (https://github.com/notofonts/noto-cjk), an unaltered subset converted for
 * LVGL by tools/muse/gen_lambda_fonts.sh.
 * © 2014-2021 Adobe (http://www.adobe.com/).
 * Licensed under the SIL Open Font License 1.1; see OFL.txt.
 */

EOF
}

thai_notice() {
    cat <<'EOF'
/*
 * Noto Sans Thai Medium 2.002 (loopless) from Noto Sans Thai
 * (https://github.com/notofonts/notofonts.github.io), an unaltered subset
 * converted for LVGL by tools/muse/gen_lambda_fonts.sh.
 * Copyright 2022 The Noto Project Authors (https://github.com/notofonts/thai).
 * Licensed under the SIL Open Font License 1.1; see OFL.txt.
 */

EOF
}

# TC: Big5 common-use hanzi + common Hong Kong/Cantonese characters
# (常用香港外字表) + kana + CJK punctuation/fullwidth.
TC_CHARS="$(cat "$COMP/charset_tc.txt")"

# JP: the 2,136 Joyo kanji plus the four JIS X 0208 forms they replaced
# (charset_jp_joyo.txt), with kana, CJK punctuation and fullwidth forms added
# as ranges. Full JIS X 0208 overflowed the Mosaico app slot; see README.md.
JP_CHARS=$(python3 -c '
import sys
chars = set(open(sys.argv[1], encoding="utf-8").read()) - set("\r\n")
for lo, hi in ((0x3000, 0x303F), (0x3040, 0x30FF), (0xFF00, 0xFFEF)):
    chars.update(chr(c) for c in range(lo, hi + 1))
sys.stdout.write("".join(sorted(chars)))
' "$COMP/charset_jp_joyo.txt")

lv() { # name px notice args...
    name=$1
    px=$2
    notice=$3
    shift 3
    if [ "${COMPRESS:-0}" = 1 ]; then
        (cd "$TMP" && npx -y lv_font_conv@1.5.3 --font "$FONT" --size "$px" --bpp 4 \
            --format lvgl --lv-font-name "$name" "$@" -o "$name.c")
    else
        (cd "$TMP" && npx -y lv_font_conv@1.5.3 --font "$FONT" --size "$px" --bpp 4 \
            --format lvgl --lv-font-name "$name" --no-compress "$@" -o "$name.c")
    fi
    { "$notice"; sed -e 's|#include "lvgl/lvgl.h"|#include "lvgl.h"|' "$TMP/$name.c"; } > "$TMP/out/$name.c"
}

FONT=NotoSans-Medium.ttf
for PX in 16 20; do
    lv "lambda_font_latin_$PX" "$PX" latin_notice \
        -r 0x20-0x7E -r 0xC0-0x17F -r 0x1A0-0x1B0 -r 0x1EA0-0x1EF9
done

FONT=NotoSansCJKtc-Medium.otf
COMPRESS=1
for PX in 16 20; do
    lv "lambda_font_tc_$PX" "$PX" tc_notice --symbols="$TC_CHARS"
done
COMPRESS=0

FONT=NotoSansJP-Medium.otf
for PX in 16 20; do
    lv "lambda_font_jp_$PX" "$PX" jp_notice --symbols="$JP_CHARS"
done

FONT=NotoSansThai-Medium.ttf
for PX in 16 20; do
    lv "lambda_font_thai_$PX" "$PX" thai_notice -r 0x0E00-0x0E7F
done

# Only now replace the checked-in fonts.
mkdir -p "$OUT"
for NAME in \
    lambda_font_latin_16 lambda_font_latin_20 \
    lambda_font_tc_16 lambda_font_tc_20 \
    lambda_font_jp_16 lambda_font_jp_20 \
    lambda_font_thai_16 lambda_font_thai_20; do
    cp "$TMP/out/$NAME.c" "$OUT/$NAME.c"
    echo "wrote $OUT/$NAME.c"
done
