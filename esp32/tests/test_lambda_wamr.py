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
(components/lambda_wamr), its default-off Kconfig gate, the upstream dependency
selection and Kconfig mirror in components/muse_apps, and the retirement guard
for an upstream WAMR sync. The pin itself lives only in wamr_config.cmake."""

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
README = WAMR_COMPONENT / "README.md"
PERSONAL_OVERLAY = ROOT / "devices" / "sdkconfig.lambda-driver"


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def upstream_entry(manifest: str) -> str:
    start = manifest.index("  wasm-micro-runtime:")
    rest = manifest[start:]
    next_dep = re.search(r"\n  [A-Za-z0-9_./-]+:", rest[len("  wasm-micro-runtime:"):])
    return rest if next_dep is None else rest[:len("  wasm-micro-runtime:") + next_dep.start()]


def check_upstream_pin(manifest: str) -> str | None:
    """Return the guard failure message, with its checklist pointer, when the pin moved."""
    p = wrapper_pin()
    expected_commit = p.commit
    expected_tag = f"WAMR-{p.version}"
    entry = upstream_entry(manifest)
    commit = re.search(r"^\s*version:\s*([0-9a-f]{40})\s*(?:#\s*(WAMR-[0-9.]+))?", entry, re.M)
    tag = re.search(r"#\s*(WAMR-[0-9.]+)", entry)
    found_commit = commit.group(1) if commit else None
    found_tag = tag.group(1) if tag else None
    if found_commit == expected_commit and found_tag == expected_tag:
        return None
    return (
        "Upstream WAMR pin changed in components/muse_apps/idf_component.yml: "
        f"found commit {found_commit or 'none'} ({found_tag or 'no tag'}); recorded "
        f"{expected_commit} ({expected_tag}).\n"
        "Follow the upstream sync and retirement checklist in components/lambda_wamr/README.md."
    )


class LambdaWamrWrapperTest(unittest.TestCase):
    def test_wrapper_uses_the_official_pinned_wamr_2_4_6_archive(self):
        self.assertTrue(CONFIG.is_file(), CONFIG)
        p = wrapper_pin()
        self.assertEqual(p.version, "2.4.6")
        self.assertRegex(p.commit, r"^[0-9a-f]{40}$")
        self.assertRegex(p.sha256, r"^[0-9a-f]{64}$")
        self.assertTrue(p.urls)
        for url in p.urls:
            self.assertTrue(url.startswith("https://"), url)
            self.assertIn("github.com/bytecodealliance/wasm-micro-runtime/", url)
            self.assertTrue(p.commit in url or f"WAMR-{p.version}" in url, url)
        self.assertTrue(p.patch.is_file(), p.patch)
        self.assertTrue(read(p.patch).lstrip().startswith("# Copyright (c) Meta Platforms"))
        # The archive the tests fetch is the one the component pins, verified by its SHA-256.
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
        p = wrapper_pin()
        manifest = read(APPS / "idf_component.yml")
        entry = upstream_entry(manifest)
        self.assertIn("git: https://github.com/bytecodealliance/wasm-micro-runtime.git", entry)
        self.assertIn(f"version: {p.commit}", entry)
        self.assertIn(f"# WAMR-{p.version}", entry)
        self.assertNotIn("espressif/wasm-micro-runtime", manifest)
        rules = entry[entry.index("rules:"):]
        self.assertIn('$CONFIG{MUSE_APPS_WAMR} == \\"y\\"', rules)
        self.assertRegex(rules, r'IDF_TARGET\s*!=\s*\\?"esp32s31\\?"')

        cmake = read(APPS / "CMakeLists.txt")
        self.assertRegex(cmake, r"PRIV_REQUIRES[^)]*\blambda_wamr\b")
        apps = cmake[cmake.index("if(CONFIG_MUSE_WASM_APPS") :]
        self.assertIn("if(CONFIG_IDF_TARGET_ESP32S31)", apps)
        s31_branch = apps[apps.index("if(CONFIG_IDF_TARGET_ESP32S31)") : apps.index("else()", apps.index("if(CONFIG_IDF_TARGET_ESP32S31)"))]
        self.assertIn("idf_component_get_property(wamr_lib lambda_wamr COMPONENT_LIB)", s31_branch)
        self.assertIn("idf_component_get_property(wamr_dir lambda_wamr LAMBDA_WAMR_SOURCE_DIR)", s31_branch)
        # The wrapper owns fetching and its private config; muse_apps only reads the property.
        self.assertNotIn("wamr_config.cmake", apps)
        self.assertNotIn("lambda_wamr_fetch", apps)
        other_branch = apps[apps.index("else()", apps.index("if(CONFIG_IDF_TARGET_ESP32S31)")) :]
        self.assertIn("idf_component_get_property(wamr_lib wasm-micro-runtime COMPONENT_LIB)", other_branch)
        self.assertIn("idf_component_get_property(wamr_dir wasm-micro-runtime COMPONENT_DIR)", other_branch)
        # -include sys/stat.h reaches C/C++ only, never invokeNative_riscv.S.
        self.assertRegex(cmake, r'\$<\$<NOT:\$<COMPILE_LANGUAGE:ASM>>:-include>')
        self.assertRegex(cmake, r'\$<\$<NOT:\$<COMPILE_LANGUAGE:ASM>>:sys/stat\.h>')
        self.assertNotRegex(cmake, r"PRIVATE\s+-include\s+sys/stat\.h\)")

    def test_wrapper_kconfig_supplies_all_apps_wamr_symbols_only_on_s31(self):
        kconfig = read(WAMR_COMPONENT / "Kconfig")
        self.assertRegex(kconfig, r"config LAMBDA_WAMR_ENABLE\s+bool [^\n]+\n\s+"
                                  r"depends on IDF_TARGET_ESP32S31 && \(MUSE_APPS_WAMR = \"y\"\)\n\s+default n")
        self.assertIn("if LAMBDA_WAMR_ENABLE", kconfig)
        self.assertIn("CONFIG_LAMBDA_WAMR_ENABLE=y", read(PERSONAL_OVERLAY).splitlines())
        configs = re.findall(r"^\s*(?:menu)?config\s+(WAMR_\w+)\b", kconfig, re.M)
        self.assertTrue(configs)
        apps = read(ROOT / "devices/sdkconfig.muse-apps")
        required = re.findall(r"^CONFIG_(WAMR_\w+)=", apps, re.M)
        self.assertTrue(required)
        for symbol in required:
            self.assertIn(symbol, configs, symbol)
        # Every WAMR symbol is inside the wrapper gate so non-S31 upstream WAMR
        # Kconfig symbols are not duplicated.
        guard = kconfig.index("if LAMBDA_WAMR_ENABLE")
        end = kconfig.rindex("endif")
        for match in re.finditer(r"^\s*(?:menu)?config\s+(WAMR_\w+)\b", kconfig, re.M):
            self.assertGreater(match.start(), guard)
            self.assertLess(match.start(), end)

        cmake = read(WAMR_COMPONENT / "CMakeLists.txt") + read(CONFIG)
        self.assertIn("CONFIG_LAMBDA_WAMR_ENABLE", cmake)
        self.assertIn("CONFIG_IDF_TARGET_ESP32S31", cmake)
        self.assertIn("CONFIG_MUSE_APPS_WAMR", cmake)
        self.assertIn("CONFIG_SOC_CPU_HAS_FPU", cmake)
        self.assertIn("RISCV32_ILP32F", cmake)
        self.assertIn("RISCV32_ILP32", cmake)
        self.assertIn("BUILD_TARGET_${lambda_wamr_abi}=1", cmake)
        self.assertIn("idf_component_set_property(lambda_wamr LAMBDA_WAMR_SOURCE_DIR", cmake)
        # A build's debug choice must not change the global CMAKE_BUILD_TYPE.
        self.assertNotIn("CMAKE_BUILD_TYPE", cmake)
        for symbol in required:
            if symbol in ("WAMR_BUILD_RELEASE", "WAMR_INTERP_LOADER_NORMAL"):
                continue
            self.assertIn(f"CONFIG_{symbol}", cmake, symbol)

    def test_upstream_wamr_pin_retirement_guard(self):
        p = wrapper_pin()
        manifest = read(APPS / "idf_component.yml")
        self.assertIsNone(check_upstream_pin(manifest))
        moved = manifest.replace(p.commit, "1" * 40).replace(f"WAMR-{p.version}", "WAMR-2.4.7")
        message = check_upstream_pin(moved)
        self.assertIsNotNone(message)
        for phrase in (
            "Upstream WAMR pin changed",
            "components/lambda_wamr/README.md",
            "checklist",
            p.commit,
            "WAMR-2.4.7",
        ):
            self.assertIn(phrase, message)
        readme = read(README)
        self.assertIn("## Upstream sync and retirement checklist", readme)
        for phrase in (
            "wamr_config.cmake",
            "esp32s31",
            "CONFIG_SOC_CPU_HAS_FPU",
            "both",
            "remove the temporary wrapper",
            "update the wrapper pin",
        ):
            self.assertIn(phrase, readme)


if __name__ == "__main__":
    unittest.main()
