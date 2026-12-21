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

"""Libm-linked host harnesses take their link flags from host_link.link_flags().

Linux fails to link a harness without -lm when a linked C source calls lroundf()
or another libm function; macOS links it anyway because libm is in libSystem.
So a missing flag is caught only by checking the commands here.
"""

from __future__ import annotations

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))   # its helpers, also when run from esp32/ as tests.<module>
from host_link import link_flags  # noqa: E402

HERE = Path(__file__).resolve().parent
LIBM_SOURCE = "muse_mic_ring.c"   # calls lroundf; see host_link.py


class HostLinkFlagsTest(unittest.TestCase):
    def test_link_flags_supply_libm(self) -> None:
        self.assertEqual(link_flags(), ["-lm"])

    def test_tests_linking_a_libm_source_use_the_shared_link_flags(self) -> None:
        linking = []
        for path in sorted(HERE.glob("test_*.py")):
            if path.name == Path(__file__).name:
                continue
            text = path.read_text(encoding="utf-8")
            if LIBM_SOURCE in text:
                linking.append((path.name, text))
        self.assertIn("test_lambda_tts.py", [name for name, _ in linking])
        for name, text in linking:
            self.assertIn("from host_link import link_flags", text,
                          f"{name} links {LIBM_SOURCE}: take the link flags from host_link.link_flags()")
            self.assertIn("link_flags()", text,
                          f"{name} links {LIBM_SOURCE}: take the link flags from host_link.link_flags()")


if __name__ == "__main__":
    unittest.main()
