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
SCRIPT = ROOT / "tools" / "muse" / "gen_lambda_fonts.sh"
CHARSETS = (
    ROOT / "components" / "lambda_fonts" / "charset_tc.txt",
    ROOT / "components" / "lambda_fonts" / "charset_jp_joyo.txt",
)

# Each writes its -o file: curl a "font" that isn't the pinned one, npx a font.c.
TAKE_OUT = '#!/bin/sh\nwhile [ $# -gt 0 ]; do [ "$1" = -o ] && out=$2; shift; done\n'
FAKE_CURL = TAKE_OUT + 'printf "not the pinned font" > "$out"\n'
FAKE_NPX = '#!/bin/sh\nprintf "npx should not run after a bad checksum\\n" >&2\nexit 99\n'

FONT_FILES = (
    "lambda_font_latin_16.c",
    "lambda_font_latin_20.c",
    "lambda_font_tc_16.c",
    "lambda_font_tc_20.c",
    "lambda_font_jp_16.c",
    "lambda_font_jp_20.c",
    "lambda_font_thai_16.c",
    "lambda_font_thai_20.c",
)


TOOLS = ("sh", "python3", "shasum")


@unittest.skipUnless(all(shutil.which(tool) for tool in TOOLS), "needs sh, python3 and shasum")
class LambdaFontSourceTest(unittest.TestCase):
    def test_a_different_download_leaves_generated_fonts_as_they_were(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp)
            (tree / "tools" / "muse").mkdir(parents=True)
            shutil.copy(SCRIPT, tree / "tools" / "muse" / SCRIPT.name)
            comp = tree / "components" / "lambda_fonts"
            comp.mkdir(parents=True)
            for charset in CHARSETS:
                shutil.copy(charset, comp / charset.name)
            fonts = comp / "fonts"
            fonts.mkdir()
            before = {}
            for index, name in enumerate(FONT_FILES):
                data = f"/* the checked-in font {index} */\n".encode()
                (fonts / name).write_bytes(data)
                before[name] = data
            bin_dir = tree / "bin"
            bin_dir.mkdir()
            for name, body in (("curl", FAKE_CURL), ("npx", FAKE_NPX)):
                (bin_dir / name).write_text(body)
                (bin_dir / name).chmod(0o755)
            p = subprocess.run(["sh", str(tree / "tools" / "muse" / SCRIPT.name)],
                               capture_output=True, text=True,
                               env={"PATH": f"{bin_dir}:{os.environ['PATH']}", "HOME": tmp},
                               timeout=60)
            self.assertNotEqual(p.returncode, 0, p.stdout + p.stderr)
            self.assertIn("SHA-256", p.stderr)
            self.assertEqual(sorted(path.name for path in fonts.iterdir()), sorted(FONT_FILES))
            for name, data in before.items():
                self.assertEqual((fonts / name).read_bytes(), data, name)


if __name__ == "__main__":
    unittest.main()
