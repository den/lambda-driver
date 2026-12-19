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

import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


class LambdaFontsConfigTest(unittest.TestCase):
    def test_personal_overlay_enables_lambda_fonts(self) -> None:
        overlay = (ROOT / "devices" / "sdkconfig.lambda-driver").read_text(encoding="utf-8")
        self.assertIn("CONFIG_LAMBDA_FONTS_ENABLE=y", overlay.splitlines())

    def test_component_manifest_uses_kconfig_bool_condition(self) -> None:
        # ESP-IDF's component manager evaluates this Kconfig bool as True/False;
        # the string form ("y") is rejected as an invalid boolean in "if".
        manifest = (ROOT / "components" / "lambda_fonts" / "idf_component.yml").read_text(encoding="utf-8")
        self.assertIn('if: "$CONFIG{LAMBDA_FONTS_ENABLE} == True"', manifest)


if __name__ == "__main__":
    unittest.main()
