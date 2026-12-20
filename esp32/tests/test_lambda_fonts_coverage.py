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

"""Common Cantonese coverage for the Lambda Traditional Chinese subset.

The checked-in fixture must be present in charset_tc.txt and in both generated
TC fonts, so regenerating a smaller Big5-only subset fails before device work.
"""

from __future__ import annotations

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
FONTS = ROOT / "components" / "lambda_fonts"
FIXTURE = ROOT / "tests" / "vectors" / "cantonese_common.txt"
CHARSET = FONTS / "charset_tc.txt"


class CantoneseCoverageTest(unittest.TestCase):
    def test_common_cantonese_is_in_charset_and_both_tc_fonts(self) -> None:
        text = FIXTURE.read_text(encoding="utf-8")
        wanted = {ch for line in text.splitlines() if not line.startswith("#") for ch in line if not ch.isspace()}
        self.assertGreater(len(wanted), 0)

        charset = CHARSET.read_text(encoding="utf-8")
        missing_charset = sorted(ch for ch in wanted if ch not in charset)
        self.assertEqual(missing_charset, [], "Cantonese fixture characters missing from charset_tc.txt")

        for name in ("lambda_font_tc_16.c", "lambda_font_tc_20.c"):
            font = (FONTS / "fonts" / name).read_text(encoding="utf-8")
            glyphs = {int(cp, 16) for cp in re.findall(r"/\* U\+([0-9A-F]+) ", font)}
            missing = sorted(ch for ch in wanted if ord(ch) not in glyphs)
            self.assertEqual(missing, [], f"Cantonese fixture characters missing from {name}")


if __name__ == "__main__":
    unittest.main()
