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

"""tools/muse/gen_lambda_fonts.sh generates the Lambda Noto fonts only from
the pinned source fonts: a download with other contents stops it before it
writes any generated font. Runs the script in a scratch tree with fake curl
and npx on PATH."""

from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPONENT = ROOT / "components" / "lambda_fonts"
SCRIPT = ROOT / "tools" / "muse" / "gen_lambda_fonts.sh"
CHARSETS = (
    COMPONENT / "charset_tc.txt",
)

# Each writes its -o file: curl a "font" that isn't the pinned one, npx a font.c.
TAKE_OUT = '#!/bin/sh\nwhile [ $# -gt 0 ]; do [ "$1" = -o ] && out=$2; shift; done\n'
FAKE_CURL = TAKE_OUT + 'printf "not the pinned font" > "$out"\n'
FAKE_NPX = '#!/bin/sh\nprintf "npx should not run after a bad checksum\\n" >&2\nexit 99\n'

# A successful fake toolchain: curl and shasum accept the pinned sources and
# npx writes a marker file for each requested font. Both log their arguments.
FAKE_CURL_OK = '''#!/bin/sh
out=""
url=""
while [ $# -gt 0 ]; do
    if [ "$1" = -o ]; then out=$2; shift; fi
    case "$1" in http*) url=$1 ;; esac
    shift
done
[ -n "$out" ] || exit 1
printf "%s\\n" "$url" >> "$CURL_LOG"
printf "source %s\\n" "$url" > "$out"
'''
FAKE_SHASUM_OK = '#!/bin/sh\nexit 0\n'
FAKE_NPX_OK = '''#!/bin/sh
name=""
out=""
font=""
while [ $# -gt 0 ]; do
    case "$1" in
        --lv-font-name) name=$2; shift ;;
        --font) font=$2; shift ;;
        -o) out=$2; shift ;;
    esac
    shift
done
[ -n "$out" ] || exit 1
printf "%s %s\\n" "$font" "$name" >> "$NPX_LOG"
printf "/* generated %s */\\n#include \\"lvgl/lvgl.h\\"\\n" "$name" > "$out"
'''

FONT_FILES = (
    "lambda_font_latin_16.c",
    "lambda_font_latin_20.c",
    "lambda_font_tc_16.c",
    "lambda_font_tc_20.c",
    "lambda_font_thai_16.c",
    "lambda_font_thai_20.c",
)

SOURCES = (
    "NotoSansCJKtc-Medium.otf",
    "NotoSans-Medium.ttf",
    "NotoSansThai-Medium.ttf",
)

GENERATED = (
    ("NotoSans-Medium.ttf", "lambda_font_latin_16"),
    ("NotoSans-Medium.ttf", "lambda_font_latin_20"),
    ("NotoSansCJKtc-Medium.otf", "lambda_font_tc_16"),
    ("NotoSansCJKtc-Medium.otf", "lambda_font_tc_20"),
    ("NotoSansThai-Medium.ttf", "lambda_font_thai_16"),
    ("NotoSansThai-Medium.ttf", "lambda_font_thai_20"),
)

# Identifiers and source names of the removed Japanese font family.
STALE_JP = (
    "Noto Sans JP",
    "NotoSansJP",
    "charset_jp",
    "lambda_font_jp",
    "jp_notice",
    "JP_CHARS",
    "Joyo",
    "LAMBDA_FONTS_SCRIPT_JP",
)

TOOLS = ("sh", "python3", "shasum")


@unittest.skipUnless(all(shutil.which(tool) for tool in TOOLS), "needs sh, python3 and shasum")
class LambdaFontSourceTest(unittest.TestCase):
    def scratch_tree(self, tmp: str) -> tuple[Path, Path]:
        tree = Path(tmp)
        (tree / "tools" / "muse").mkdir(parents=True)
        shutil.copy(SCRIPT, tree / "tools" / "muse" / SCRIPT.name)
        comp = tree / "components" / "lambda_fonts"
        comp.mkdir(parents=True)
        for charset in CHARSETS:
            shutil.copy(charset, comp / charset.name)
        fonts = comp / "fonts"
        fonts.mkdir()
        for index, name in enumerate(FONT_FILES):
            (fonts / name).write_bytes(f"/* the checked-in font {index} */\n".encode())
        return tree, fonts

    def run_generator(self, tree: Path, tools: dict[str, str], **extra_env: str) -> subprocess.CompletedProcess[str]:
        bin_dir = tree / "bin"
        bin_dir.mkdir()
        for name, body in tools.items():
            (bin_dir / name).write_text(body)
            (bin_dir / name).chmod(0o755)
        env = {"PATH": f"{bin_dir}:{os.environ['PATH']}", "HOME": str(tree), **extra_env}
        return subprocess.run(["sh", str(tree / "tools" / "muse" / SCRIPT.name)],
                              capture_output=True, text=True, env=env, timeout=60)

    def test_a_different_download_leaves_generated_fonts_as_they_were(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tree, fonts = self.scratch_tree(tmp)
            before = {path.name: path.read_bytes() for path in fonts.iterdir()}
            p = self.run_generator(tree, {"curl": FAKE_CURL, "npx": FAKE_NPX})
            self.assertNotEqual(p.returncode, 0, p.stdout + p.stderr)
            self.assertIn("SHA-256", p.stderr)
            self.assertEqual(sorted(path.name for path in fonts.iterdir()), sorted(FONT_FILES))
            for name, data in before.items():
                self.assertEqual((fonts / name).read_bytes(), data, name)

    def test_regenerates_only_the_six_three_script_fonts_from_three_sources(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tree, fonts = self.scratch_tree(tmp)
            curl_log = tree / "curl.log"
            npx_log = tree / "npx.log"
            p = self.run_generator(
                tree,
                {"curl": FAKE_CURL_OK, "shasum": FAKE_SHASUM_OK, "npx": FAKE_NPX_OK},
                CURL_LOG=str(curl_log), NPX_LOG=str(npx_log),
            )
            self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
            self.assertEqual(sorted(path.name for path in fonts.iterdir()), sorted(FONT_FILES))
            for path in fonts.iterdir():
                text = path.read_text(encoding="utf-8")
                self.assertIn(f"/* generated {path.stem} */", text)
                self.assertIn('#include "lvgl.h"', text)
                self.assertNotIn('#include "lvgl/lvgl.h"', text)
                self.assertNotIn("checked-in font", text)

            urls = curl_log.read_text(encoding="utf-8").splitlines()
            self.assertEqual(len(urls), len(SOURCES))
            for source, url in zip(SOURCES, urls):
                self.assertIn(f"/{source}", url)
            self.assertFalse(any("JP" in url or "/jp" in url.lower() for url in urls), urls)

            requested = [tuple(line.split()) for line in npx_log.read_text(encoding="utf-8").splitlines()]
            self.assertEqual(requested, list(GENERATED))

    def test_only_latin_tc_and_thai_font_sources_remain(self) -> None:
        fonts = COMPONENT / "fonts"
        self.assertEqual(sorted(path.name for path in fonts.iterdir()), sorted(FONT_FILES))
        self.assertFalse((COMPONENT / "charset_jp_joyo.txt").exists())
        checked = [
            SCRIPT,
            COMPONENT / "CMakeLists.txt",
            COMPONENT / "Kconfig",
            COMPONENT / "README.md",
            COMPONENT / "OFL.txt",
            COMPONENT / "lambda_fonts.h",
            COMPONENT / "lambda_fonts.c",
            ROOT / "simulator" / "CMakeLists.txt",
        ]
        for path in checked:
            text = path.read_text(encoding="utf-8")
            for stale in STALE_JP:
                self.assertNotIn(stale, text, f"{path.relative_to(ROOT)} still mentions {stale}")
        for path in (SCRIPT, COMPONENT / "CMakeLists.txt", COMPONENT / "Kconfig"):
            self.assertNotIn("Japanese", path.read_text(encoding="utf-8"),
                             f"{path.relative_to(ROOT)} still mentions Japanese fonts")


if __name__ == "__main__":
    unittest.main()
