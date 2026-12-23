#!/usr/bin/env python3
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
"""LVGL 9.6.0 decompresses compressed font glyphs with one RLE state shared by
every software draw thread (LV_GLOBAL_DEFAULT()->font_fmt_rle). With two draw
units, two glyphs decompressed at once corrupt each other's bitmaps, which
shows as fuzzy or ghosted CJK/Thai text (LVGL issue #8684; the fork's
lambda_fonts TC and Thai faces are LVGL-compressed). The build compiles a copy
of lv_font_fmt_txt.c with the state on decompress()'s stack
(cmake/lvgl_font_rle_fix.cmake).

This runs the build's own entry point (`cmake -P`) on LVGL 9.6.0's file
(tests/vectors/lvgl/lv_font_fmt_txt_9.6.0.c, verbatim after LVGL's notice) in an
LVGL tree: 9.6.0 builds with the pinned copy, and another LVGL version, or text
the edits weren't made for, stops the build, as does an LVGL without the file
where the fix looks for it.
"""
import hashlib
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIX = ROOT / "cmake/lvgl_font_rle_fix.cmake"
VECTOR = ROOT / "tests/vectors/lvgl/lv_font_fmt_txt_9.6.0.c"
REL = "src/font/fmt_txt/lv_font_fmt_txt.c"
# sha256 of LVGL v9.6.0's own lv_font_fmt_txt.c (GitHub's tag and the ESP
# Component Registry's lvgl/lvgl 9.6.0 have the same file).
ORIGINAL_SHA = "c2b4ea830a6de5e0e04e52c0c5d46b3e3a12c695861d94f1bfef3b8da74b4207"

BUILD = r"""
include("${FIX}")
muse_lvgl_font_rle_fix_file("${LVGL}" "${OUT}" fixed)
"""

VERSION_H = """#ifndef LV_VERSION_H
#define LV_VERSION_H

#define LVGL_VERSION_MAJOR {}
#define LVGL_VERSION_MINOR {}
#define LVGL_VERSION_PATCH {}
#define LVGL_VERSION_INFO ""

#endif /* LV_VERSION_H */
"""


def lvgl_960() -> str:
    """LVGL 9.6.0's lv_font_fmt_txt.c, from its fixture."""
    text = VECTOR.read_text()
    return text[text.index("/**\n * @file lv_font_fmt_txt.c"):]


class LvglFontRleFix(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.cmake = shutil.which("cmake")
        if not cls.cmake:
            raise AssertionError("cmake is needed (the firmware build needs it too)")
        cls.tmp = Path(tempfile.mkdtemp(prefix="lvgl_font_rle_fix_"))
        (cls.tmp / "build.cmake").write_text(BUILD)
        fix = FIX.read_text()
        cls.pinned = re.search(r'set\(MUSE_LVGL_FONT_RLE_FIX_SHA256 "([0-9a-f]{64})"\)', fix).group(1)

    @classmethod
    def tearDownClass(cls) -> None:
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def build(self, name: str, version, code=None):
        """The build's entry point on an LVGL tree of `version` (None: no version header) holding LVGL
        9.6.0's lv_font_fmt_txt.c, or `code`; None omits the file. Returns the exit code, the log and
        the fixed copy written (by file name)."""
        lvgl = self.tmp / name / "lvgl"
        if code is not None:
            (lvgl / REL).parent.mkdir(parents=True, exist_ok=True)
            (lvgl / REL).write_text(code)
        if version:
            (lvgl / "include/lvgl").mkdir(parents=True)
            (lvgl / "include/lvgl/lv_version.h").write_text(VERSION_H.format(*version))
        out = self.tmp / name / "out"
        r = subprocess.run([self.cmake, f"-DFIX={FIX}", f"-DLVGL={lvgl}", f"-DOUT={out}", "-P",
                            str(self.tmp / "build.cmake")], capture_output=True, text=True)
        fixed = {f.name: f.read_text() for f in out.rglob("*.c")} if out.exists() else {}
        self.out = out
        # CMake wraps long messages: compare them with their whitespace folded.
        return r.returncode, " ".join((r.stdout + r.stderr).split()), fixed

    def test_the_vector_is_lvgl_960s_file(self) -> None:
        self.assertEqual(hashlib.sha256(lvgl_960().encode()).hexdigest(), ORIGINAL_SHA)

    def test_lvgl_960_builds_the_pinned_copy(self) -> None:
        rc, log, fixed = self.build("v960", (9, 6, 0), lvgl_960())
        self.assertEqual(rc, 0, log)
        self.assertEqual(sorted(fixed), ["lv_font_fmt_txt.c"])
        text = fixed["lv_font_fmt_txt.c"]
        self.assertEqual(hashlib.sha256(text.encode()).hexdigest(), self.pinned)
        # The RLE state is local to decompress() and passed to its helpers;
        # nothing reads the global any more.
        self.assertNotIn("->font_fmt_rle", text)
        self.assertNotIn("&font_rle", text)
        self.assertIn("    lv_font_fmt_rle_t rle;\n    rle_init(&rle, in, bpp);", text)
        self.assertIn("static inline void rle_init(lv_font_fmt_rle_t * rle,", text)
        self.assertIn("static inline uint8_t rle_next(lv_font_fmt_rle_t * rle)", text)
        self.assertIn("decompress_line(&rle, line_buf1, w);", text)
        self.assertIn("decompress_line(&rle, line_buf2, w);", text)
        # At the original's path, so its relative includes stay in the tree.
        self.assertTrue((self.out / REL).is_file())

    def test_another_lvgl_version_stops_the_build(self) -> None:
        for version in [(9, 6, 1), (9, 7, 0), (10, 0, 0), (9, 5, 0)]:
            with self.subTest(version=version):
                rc, log, fixed = self.build("v%d%d%d" % version, version, lvgl_960())
                self.assertNotEqual(rc, 0)
                self.assertIn("LVGL is '%d.%d.%d', the font RLE fix was made for 9.6.0: re-check "
                              "lv_font_fmt_txt.c" % version, log)
                self.assertEqual(fixed, {})
        rc, log, fixed = self.build("unversioned", None, lvgl_960())
        self.assertNotEqual(rc, 0)
        self.assertIn("LVGL is '', the font RLE fix was made for 9.6.0", log)
        self.assertEqual(fixed, {})

    def test_text_it_was_not_made_for_stops_the_build(self) -> None:
        """Already fixed, an edit's text changed upstream, or any other byte changed: the build stops."""
        rc, _, fixed = self.build("v960-once", (9, 6, 0), lvgl_960())
        self.assertEqual(rc, 0)
        rc, log, _ = self.build("twice", (9, 6, 0), fixed["lv_font_fmt_txt.c"])
        self.assertNotEqual(rc, 0)
        self.assertIn("edit 1 of lv_font_fmt_txt.c matches 0 times, not once", log)
        changed = lvgl_960().replace("        out[i] = rle_next();",
                                     "        out[i] = rle_next(NULL);")
        rc, log, _ = self.build("edit-changed", (9, 6, 0), changed)
        self.assertNotEqual(rc, 0)
        self.assertIn("edit 7 of lv_font_fmt_txt.c matches 0 times, not once", log)
        rc, log, _ = self.build("byte-changed", (9, 6, 0), lvgl_960() + "\n")
        self.assertNotEqual(rc, 0)
        self.assertIn("isn't the one this fix was made for", log)
        self.assertIn(REL, log)

    def test_an_lvgl_without_the_file_stops_the_build(self) -> None:
        """An LVGL 9.6.0 with the file somewhere else: the build stops, naming it."""
        rc, log, _ = self.build("moved", (9, 6, 0), None)
        self.assertNotEqual(rc, 0)
        self.assertIn("LVGL font RLE fix: LVGL 9.6.0 has no", log)
        self.assertIn(REL, log)


if __name__ == "__main__":
    unittest.main()
