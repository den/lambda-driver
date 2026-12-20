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

"""WAMR 2.4.6 on the ESP32-S31: the fork-owned fetch-and-patch wrapper
(components/lambda_wamr), the upstream dependency selection and Kconfig mirror
in components/muse_apps, and the retirement guard for an upstream WAMR sync."""

from __future__ import annotations

from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from host_wamr import COMPONENT, CONFIG, pin as wrapper_pin, patched_dir, source_dir, tarball  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
APPS = ROOT / "components/muse_apps"
WAMR_COMPONENT = ROOT / "components/lambda_wamr"

# Recorded upstream pin and wrapper assumptions for the S31 workaround. When an
# upstream sync changes the muse_apps WAMR pin, this test fails with the
# review/removal checklist below so the wrapper is either retired or rebased.
EXPECTED_UPSTREAM_WAMR_TAG = "WAMR-2.4.6"
EXPECTED_UPSTREAM_WAMR_COMMIT = "0fa421193212b3fb45c7f59ec53662cc2851fcc7"
EXPECTED_WRAPPER_ARCHIVE_SHA256 = "b88e781ec4b27fc568de0f758a87dd1be13e8b275efaa32bcf9d5046493dc9e7"

UPSTREAM_REVIEW_CHECKLIST = """\
Review/removal checklist for the WAMR S31 wrapper (components/lambda_wamr):
- Check whether the new upstream WAMR lists esp32s31 in its idf_component.yml targets.
- Check whether the new upstream WAMR selects RISCV32_ILP32F via CONFIG_SOC_CPU_HAS_FPU in both
  ESP-IDF CMake ABI places (WAMR_BUILD_TARGET and BUILD_TARGET_RISCV32_ILP32F).
- If both hold: remove the wrapper component, the S31 target-selection rule and CMake branch,
  the Kconfig mirror, and this retirement guard (and update the wrapper docs/tests).
- Otherwise: update the wrapper pin (version, commit, URL, SHA-256) and refresh the S31 patch,
  then update this guard's expected pin and the wrapper docs."""


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def upstream_entry(manifest: str) -> str:
    start = manifest.index("  wasm-micro-runtime:")
    rest = manifest[start:]
    next_dep = re.search(r"\n  [A-Za-z0-9_./-]+:", rest[len("  wasm-micro-runtime:"):])
    return rest if next_dep is None else rest[:len("  wasm-micro-runtime:") + next_dep.start()]


def check_upstream_pin(manifest: str) -> str | None:
    """Return the guard failure message, with its review/removal checklist, when the pin moved."""
    entry = upstream_entry(manifest)
    commit = re.search(r"^\s*version:\s*([0-9a-f]{40})\s*(?:#\s*(WAMR-[0-9.]+))?", entry, re.M)
    tag = re.search(r"#\s*(WAMR-[0-9.]+)", entry)
    found_commit = commit.group(1) if commit else None
    found_tag = tag.group(1) if tag else None
    if found_commit == EXPECTED_UPSTREAM_WAMR_COMMIT and found_tag == EXPECTED_UPSTREAM_WAMR_TAG:
        return None
    return (
        "Upstream WAMR pin changed in components/muse_apps/idf_component.yml: "
        f"found commit {found_commit or 'none'} ({found_tag or 'no tag'}); recorded "
        f"{EXPECTED_UPSTREAM_WAMR_COMMIT} ({EXPECTED_UPSTREAM_WAMR_TAG}).\n"
        + UPSTREAM_REVIEW_CHECKLIST
    )


class LambdaWamrWrapperTest(unittest.TestCase):
    def test_wrapper_uses_the_official_pinned_wamr_2_4_6_archive(self):
        self.assertTrue(CONFIG.is_file(), CONFIG)
        version, commit, urls, sha, patch = wrapper_pin()
        self.assertEqual(version, "2.4.6")
        self.assertEqual(commit, EXPECTED_UPSTREAM_WAMR_COMMIT)
        self.assertEqual(sha, EXPECTED_WRAPPER_ARCHIVE_SHA256)
        self.assertTrue(urls)
        for url in urls:
            self.assertTrue(url.startswith("https://"), url)
            self.assertIn("github.com/bytecodealliance/wasm-micro-runtime/", url)
            self.assertTrue(commit in url or f"WAMR-{version}" in url, url)
        self.assertTrue(patch.is_file(), patch)
        # The archive the tests fetch is the one the component pins.
        self.assertEqual(tarball().stat().st_size > 0, True)
        source = source_dir()
        self.assertTrue((source / "idf_component.yml").is_file())
        self.assertTrue((source / "build-scripts/esp-idf/wamr/CMakeLists.txt").is_file())
        # No WAMR source is vendored in the fork: a wrapper fetches and patches it at build time.
        self.assertFalse((WAMR_COMPONENT / "core").exists())
        self.assertEqual(list(WAMR_COMPONENT.rglob("*.c")), [])
        self.assertEqual(list(WAMR_COMPONENT.rglob("*.h")), [])

    def test_patch_applies_official_source_with_s31_target_and_fpu_abi(self):
        patched = patched_dir()
        manifest = read(patched / "idf_component.yml")
        targets = manifest.split("targets:\n", 1)[1].split("examples:", 1)[0]
        self.assertIn("  - esp32s31\n", targets)
        cmake = read(patched / "build-scripts/esp-idf/wamr/CMakeLists.txt")
        self.assertNotIn("CONFIG_IDF_TARGET_ESP32P4", cmake)
        self.assertEqual(cmake.count("if (CONFIG_SOC_CPU_HAS_FPU)"), 2)
        target_block = cmake[cmake.index("if (CONFIG_IDF_TARGET_ARCH_RISCV)") : cmake.index("elseif (CONFIG_IDF_TARGET_ARCH_XTENSA)")]
        self.assertRegex(target_block, r'if \(CONFIG_SOC_CPU_HAS_FPU\)\s+set \(WAMR_BUILD_TARGET "RISCV32_ILP32F"\)')
        abi_block = cmake[cmake.index("target_compile_options(${COMPONENT_LIB}") :]
        self.assertRegex(abi_block, r'if \(CONFIG_SOC_CPU_HAS_FPU\)\s+target_compile_definitions\(\$\{COMPONENT_LIB\} PUBLIC -DBUILD_TARGET_RISCV32_ILP32F=1\)')

    def test_muse_apps_selects_wrapper_on_s31_and_upstream_git_elsewhere(self):
        manifest = read(APPS / "idf_component.yml")
        entry = upstream_entry(manifest)
        self.assertIn("git: https://github.com/bytecodealliance/wasm-micro-runtime.git", entry)
        self.assertIn(f"version: {EXPECTED_UPSTREAM_WAMR_COMMIT}", entry)
        self.assertIn(f"# {EXPECTED_UPSTREAM_WAMR_TAG}", entry)
        self.assertNotIn("espressif/wasm-micro-runtime", manifest)
        rules = entry[entry.index("rules:"):]
        self.assertIn('$CONFIG{MUSE_APPS_WAMR} == \\"y\\"', rules)
        self.assertRegex(rules, r'IDF_TARGET\s*!=\s*\\?"esp32s31\\?"')

        cmake = read(APPS / "CMakeLists.txt")
        self.assertRegex(cmake, r"PRIV_REQUIRES[^)]*\blambda_wamr\b")
        apps = cmake[cmake.index("if(CONFIG_MUSE_WASM_APPS)") :]
        self.assertIn("if(CONFIG_IDF_TARGET_ESP32S31)", apps)
        s31_branch = apps[apps.index("if(CONFIG_IDF_TARGET_ESP32S31)") : apps.index("else()", apps.index("if(CONFIG_IDF_TARGET_ESP32S31)"))]
        self.assertIn("idf_component_get_property(wamr_lib lambda_wamr COMPONENT_LIB)", s31_branch)
        self.assertIn("wamr_config.cmake", s31_branch)
        self.assertIn("lambda_wamr_fetch()", s31_branch)
        other_branch = apps[apps.index("else()", apps.index("if(CONFIG_IDF_TARGET_ESP32S31)")) :]
        self.assertIn("idf_component_get_property(wamr_lib wasm-micro-runtime COMPONENT_LIB)", other_branch)
        self.assertIn("idf_component_get_property(wamr_dir wasm-micro-runtime COMPONENT_DIR)", other_branch)
        # -include sys/stat.h reaches C/C++ only, never invokeNative_riscv.S.
        self.assertRegex(cmake, r'\$<\$<NOT:\$<COMPILE_LANGUAGE:ASM>>:-include>')
        self.assertRegex(cmake, r'\$<\$<NOT:\$<COMPILE_LANGUAGE:ASM>>:sys/stat\.h>')
        self.assertNotRegex(cmake, r"PRIVATE\s+-include\s+sys/stat\.h\)")

    def test_wrapper_kconfig_supplies_all_apps_wamr_symbols_only_on_s31(self):
        kconfig = read(WAMR_COMPONENT / "Kconfig")
        self.assertIn("if IDF_TARGET_ESP32S31", kconfig)
        configs = re.findall(r"^\s*(?:menu)?config\s+(WAMR_\w+)\b", kconfig, re.M)
        self.assertTrue(configs)
        apps = read(ROOT / "devices/sdkconfig.muse-apps")
        required = re.findall(r"^CONFIG_(WAMR_\w+)=", apps, re.M)
        self.assertTrue(required)
        for symbol in required:
            self.assertIn(symbol, configs, symbol)
        # Every WAMR symbol is inside the S31 guard so non-S31 upstream WAMR
        # Kconfig symbols are not duplicated.
        guard = kconfig.index("if IDF_TARGET_ESP32S31")
        end = kconfig.rindex("endif")
        for match in re.finditer(r"^\s*(?:menu)?config\s+(WAMR_\w+)\b", kconfig, re.M):
            self.assertGreater(match.start(), guard)
            self.assertLess(match.start(), end)

        cmake = read(WAMR_COMPONENT / "CMakeLists.txt") + read(CONFIG)
        self.assertIn("CONFIG_IDF_TARGET_ESP32S31", cmake)
        self.assertIn("CONFIG_MUSE_APPS_WAMR", cmake)
        self.assertIn("CONFIG_SOC_CPU_HAS_FPU", cmake)
        self.assertIn("RISCV32_ILP32F", cmake)
        self.assertIn("RISCV32_ILP32", cmake)
        self.assertIn("BUILD_TARGET_RISCV32_ILP32F=1", cmake)
        for symbol in required:
            if symbol in ("WAMR_BUILD_RELEASE",):
                continue
            self.assertIn(f"CONFIG_{symbol}", cmake, symbol)

    def test_upstream_wamr_pin_retirement_guard(self):
        manifest = read(APPS / "idf_component.yml")
        self.assertIsNone(check_upstream_pin(manifest))
        version, commit, _, _, _ = wrapper_pin()
        self.assertEqual(version, "2.4.6")
        self.assertEqual(commit, EXPECTED_UPSTREAM_WAMR_COMMIT)

        moved = manifest.replace(EXPECTED_UPSTREAM_WAMR_COMMIT, "1" * 40).replace(
            EXPECTED_UPSTREAM_WAMR_TAG, "WAMR-2.4.7"
        )
        message = check_upstream_pin(moved)
        self.assertIsNotNone(message)
        for phrase in (
            "Review/removal checklist",
            "WAMR S31 wrapper",
            "esp32s31",
            "CONFIG_SOC_CPU_HAS_FPU",
            "both",
            "remove the wrapper component",
            "target-selection rule",
            "Kconfig mirror",
            "retirement guard",
            "update the wrapper pin",
            "refresh the S31 patch",
        ):
            self.assertIn(phrase, message)


if __name__ == "__main__":
    unittest.main()
