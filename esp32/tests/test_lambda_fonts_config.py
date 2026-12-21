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

"""The Personal Mosaico overlay opts into the Lambda Noto fonts."""

from __future__ import annotations

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
COMPONENT = ROOT / "components" / "lambda_fonts"
SIX_FONTS = (
    "lambda_font_latin_16.c",
    "lambda_font_latin_20.c",
    "lambda_font_tc_16.c",
    "lambda_font_tc_20.c",
    "lambda_font_thai_16.c",
    "lambda_font_thai_20.c",
)


class LambdaFontsConfigTest(unittest.TestCase):
    def test_personal_overlay_enables_lambda_fonts(self) -> None:
        overlay = (ROOT / "devices" / "sdkconfig.lambda-driver").read_text(encoding="utf-8")
        self.assertIn("CONFIG_LAMBDA_FONTS_ENABLE=y", overlay.splitlines())

    def test_component_manifest_uses_always_defined_kconfig_proxy(self) -> None:
        # The component manager resolves manifests before all managed Kconfigs,
        # and a bool whose dependency is unmet is omitted from sdkconfig.json.
        # The string proxy is always present, so a Link-only build resolves it.
        manifest = (COMPONENT / "idf_component.yml").read_text(encoding="utf-8")
        self.assertIn('if: "$CONFIG{LAMBDA_FONTS_DEPS} == \\"y\\""', manifest)
        kconfig = (COMPONENT / "Kconfig").read_text(encoding="utf-8")
        self.assertIn("config LAMBDA_FONTS_DEPS", kconfig)
        self.assertIn('default "y" if LAMBDA_FONTS_ENABLE', kconfig)
        self.assertIn('default "n"', kconfig)

    def test_component_registers_only_the_six_latin_tc_thai_fonts(self) -> None:
        cmake = (COMPONENT / "CMakeLists.txt").read_text(encoding="utf-8")
        sources = re.findall(r"fonts/(lambda_font_[a-z0-9_]+\.c)", cmake)
        self.assertEqual(sorted(sources), sorted(SIX_FONTS))

    def test_resolver_exposes_only_latin_tc_and_thai_script_families(self) -> None:
        header = (COMPONENT / "lambda_fonts.h").read_text(encoding="utf-8")
        block = re.search(r"typedef enum \{(.*?)\} lambda_fonts_script_t;", header, re.S)
        self.assertIsNotNone(block)
        names = re.findall(r"LAMBDA_FONTS_SCRIPT_[A-Z]+", block.group(1))
        self.assertEqual(names, [
            "LAMBDA_FONTS_SCRIPT_LATIN",
            "LAMBDA_FONTS_SCRIPT_TC",
            "LAMBDA_FONTS_SCRIPT_THAI",
        ])

    def test_docs_record_the_japanese_drop_and_tc_fallback_limits(self) -> None:
        # The limitation lives in the component README and the decision ADR;
        # the Mosaico notes link to the ADR instead of repeating the details.
        for path in (COMPONENT / "README.md", ROOT.parent / "docs" / "adr" / "0003-lambda-noto-font-set.md"):
            text = path.read_text(encoding="utf-8").lower()
            self.assertIn("shinjitai", text, f"{path} must document the missing Japanese shinjitai limitation")
            self.assertIn("tc", text, f"{path} must describe the TC fallback")
        notes = (ROOT.parent / "docs" / "agents" / "mosaico-notes.md").read_text(encoding="utf-8")
        self.assertIn("0003-lambda-noto-font-set.md", notes)
        self.assertIn("lambda_fonts/README.md", notes)


if __name__ == "__main__":
    unittest.main()
