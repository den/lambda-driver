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

"""Fork-specific Mosaico guards: global PSRAM stacks and the post-flash smoke check."""

from __future__ import annotations

import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SMOKE = ROOT / "tools" / "muse" / "mosaico_smoke.py"

# Both Mosaico tables keep the retained prefix and existing data/app rows
# untouched; apps/files follow mg_queue up to 16 MiB.
MOSAICO_TABLES = {
    "partitions_mosaico.csv": [
        ("otadata", "ota", "0x9000", "0x2000"),
        ("phy_init", "phy", "0xb000", "0x1000"),
        ("sysmeta", "nvs", "0xc000", "0x14000"),
        ("factory", "factory", "0x20000", "0x1c0000"),
        ("coredump", "coredump", "0x1e0000", "0x20000"),
        ("nvs", "nvs", "0x200000", "0x20000"),
        ("ota_0", "ota_0", "0x220000", "0x600000"),
        ("mg_queue", "0x4D", "0x820000", "0x200000"),
        ("apps", "littlefs", "0xa20000", "0x200000"),
        ("files", "littlefs", "0xc20000", "0x3e0000"),
    ],
    "partitions_mosaico_vibe2.csv": [
        ("otadata", "ota", "0x9000", "0x2000"),
        ("phy_init", "phy", "0xb000", "0x1000"),
        ("sysmeta", "nvs", "0xc000", "0x14000"),
        ("vibe_mode", "test", "0x20000", "0x1c0000"),
        ("coredump", "coredump", "0x1e0000", "0x20000"),
        ("nvs", "nvs", "0x200000", "0x10000"),
        ("main_app", "ota_0", "0x210000", "0x600000"),
        ("mg_queue", "0x4D", "0x810000", "0x200000"),
        ("apps", "littlefs", "0xa10000", "0x200000"),
        ("files", "littlefs", "0xc10000", "0x3f0000"),
    ],
}


def parse_partition_table(path: Path):
    rows = []
    for line in path.read_text(encoding="utf-8").splitlines():
        cols = [c.strip() for c in line.split("#", 1)[0].split(",")]
        if len(cols) < 5 or not cols[0]:
            continue
        rows.append((cols[0], cols[2], cols[3].lower(), cols[4].lower()))
    return rows


class MosaicoMemoryGuard(unittest.TestCase):
    def test_mosaico_overlays_do_not_force_global_psram_stacks(self) -> None:
        paths = sorted(ROOT.glob("devices/sdkconfig*esp-mosaico*"))
        for name in ("sdkconfig.lambda-driver", "sdkconfig.lambda-driver-apps-static-buffers"):
            path = ROOT / "devices" / name
            if path.is_file():
                paths.append(path)
        self.assertTrue(paths)
        for path in paths:
            for raw in path.read_text(encoding="utf-8").splitlines():
                line = raw.strip()
                if line == "CONFIG_MUSE_STACKS_IN_PSRAM=y":
                    self.fail(
                        f"{path}: CONFIG_MUSE_STACKS_IN_PSRAM=y crash-looped this Mosaico; "
                        "keep it off unless re-verified on hardware and update this guard"
                    )

    def test_apps_only_static_buffers_overlay_sets_only_static_buffers(self) -> None:
        path = ROOT / "devices" / "sdkconfig.lambda-driver-apps-static-buffers"
        self.assertTrue(path.is_file(), path)
        self.assertFalse((ROOT / "devices" / "sdkconfig.muse-apps-static-buffers").exists())
        settings = {}
        for raw in path.read_text(encoding="utf-8").splitlines():
            line = raw.strip()
            if line and not line.startswith("#") and "=" in line:
                key, value = line.split("=", 1)
                settings[key.strip()] = value.strip()
        self.assertEqual(settings, {"CONFIG_MUSE_STATIC_BUFFERS_IN_PSRAM": "y"})

    def test_mosaico_partition_tables_append_apps_and_files_after_mg_queue(self) -> None:
        for name, expected in MOSAICO_TABLES.items():
            with self.subTest(table=name):
                rows = parse_partition_table(ROOT / name)
                self.assertEqual(rows, expected)
                offsets = [int(row[2], 16) for row in rows]
                sizes = [int(row[3], 16) for row in rows]
                self.assertEqual(offsets, sorted(offsets))
                for i in range(1, len(rows)):
                    self.assertEqual(offsets[i], offsets[i - 1] + sizes[i - 1])
                self.assertEqual(offsets[-1] + sizes[-1], 16 * 1024 * 1024)
                self.assertEqual(rows[-1][0], "files")
                self.assertEqual(rows[-2][0], "apps")
                self.assertEqual(rows[-3][0], "mg_queue")
                app = [row for row in rows if row[0] in ("ota_0", "main_app")][0]
                self.assertEqual(app[3], "0x600000")

    def test_lambda_components_gate_their_code_with_default_off_kconfig(self) -> None:
        components = sorted((ROOT / "components").glob("lambda_*"))
        self.assertTrue(components)
        for component in components:
            with self.subTest(component=component.name):
                symbol = f"LAMBDA_{component.name.removeprefix('lambda_').upper()}_ENABLE"
                lines = (component / "Kconfig").read_text(encoding="utf-8").splitlines()
                block = None
                for index, line in enumerate(lines):
                    if re.match(rf"^\s*config\s+{symbol}\s*$", line):
                        block = []
                        for following in lines[index + 1:]:
                            if re.match(r"^\s*(?:config|menu|endmenu|choice|endchoice|if|endif|comment)\b",
                                         following):
                                break
                            block.append(following)
                        break
                self.assertIsNotNone(block, f"{component.name}/Kconfig lacks config {symbol}")
                self.assertTrue(
                    any(re.match(r"^\s*default\s+n\s*$", line) for line in block),
                    f"{component.name}/Kconfig config {symbol} must default to n",
                )
                cmake = (component / "CMakeLists.txt").read_text(encoding="utf-8")
                self.assertRegex(cmake, rf"\bCONFIG_{symbol}\b")

    def test_personal_build_overlays_use_the_lambda_driver_namespace(self) -> None:
        module = (ROOT / "tools" / "muse" / "lambda_driver.sh").read_text(encoding="utf-8")
        for overlay in re.findall(r"devices/sdkconfig\.[A-Za-z0-9_.-]+", module):
            name = overlay.rsplit("/", 1)[-1]
            with self.subTest(overlay=name):
                self.assertTrue(
                    name.startswith("sdkconfig.lambda-") or name == "sdkconfig.muse-apps",
                    f"{name}: Personal-build overlays use the sdkconfig.lambda-* namespace; "
                    "sdkconfig.muse-* is for upstream overlays",
                )
        for path in sorted((ROOT / "devices").glob("sdkconfig.*static-buffers*")):
            self.assertTrue(path.name.startswith("sdkconfig.lambda-"), path)

    def test_adr_0004_records_the_default_apps_decision_and_docs_link_it(self) -> None:
        adr = ROOT.parent / "docs" / "adr" / "0004-default-webassembly-apps-personal-mosaico.md"
        self.assertTrue(adr.is_file(), adr)
        text = adr.read_text(encoding="utf-8")
        for heading in (
            "## Decision",
            "## Considered Options",
            "## Partitions and owner data",
            "## Clean build note",
            "## Consequences",
        ):
            self.assertIn(heading, text)
        # Technical configuration facts remain in the canonical ADR.
        for token in (
            "MUSE_APPS=1",
            "CONFIG_MUSE_WASM_APPS",
            "CONFIG_MUSE_STATIC_BUFFERS_IN_PSRAM",
            "CONFIG_MUSE_STACKS_IN_PSRAM",
            "sdkconfig",
            "apps",
            "files",
            "idempotent",
            "non-base",
        ):
            self.assertIn(token, text)
        linking_docs = {
            "Mosaico notes": ROOT.parent / "docs" / "agents" / "mosaico-notes.md",
            "device guide": ROOT / "devices" / "README.md",
            "ESP32 instructions": ROOT / "AGENTS.md",
            "apps component instructions": ROOT / "components" / "muse_apps" / "AGENTS.md",
        }
        for name, path in linking_docs.items():
            with self.subTest(name):
                self.assertIn("0004-default-webassembly-apps-personal-mosaico.md",
                              path.read_text(encoding="utf-8"), f"{name} must link ADR 0004")


def fake_status_device(**overrides):
    device = {
        "app_version": "1.0.0+test",
        "boot_id_text": "123",
        "firmware_mode": "normal",
        "free_internal": 66000,
        "min_free_internal": 30000,
        "reset_reason": 3,
        "crash_loop_triggered": False,
        "crash_count": 0,
    }
    device.update(overrides)
    return {"ok": True, "device": device}


class MosaicoSmokeTest(unittest.TestCase):
    def run_smoke(self, status, *args: str):
        with tempfile.TemporaryDirectory() as tmp:
            workspace = Path(tmp)
            (workspace / "status.json").write_text(json.dumps(status), encoding="utf-8")
            (workspace / "mosaico.py").write_text(
                "import pathlib\n"
                "print(pathlib.Path(__file__).with_name('status.json').read_text())\n",
                encoding="utf-8",
            )
            env = {**os.environ, "PYTHONPATH": ""}
            return subprocess.run(
                [sys.executable, str(SMOKE), "--workspace", str(workspace), *args],
                capture_output=True,
                text=True,
                timeout=10,
                env=env,
            )

    def test_healthy_device_passes(self) -> None:
        result = self.run_smoke(fake_status_device())
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("mosaico_smoke: OK", result.stdout)

    def test_low_internal_ram_fails(self) -> None:
        result = self.run_smoke(fake_status_device(free_internal=11363, min_free_internal=1383))
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("free_internal", result.stderr)
        self.assertIn("min_free_internal", result.stderr)

    def test_panic_reset_or_crash_loop_fails(self) -> None:
        result = self.run_smoke(fake_status_device(reset_reason=4, crash_loop_triggered=True))
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("panic", result.stderr)
        self.assertIn("crash loop", result.stderr)

    def test_recovery_mode_fails(self) -> None:
        result = self.run_smoke(fake_status_device(firmware_mode="recovery"))
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("recovery", result.stderr)

    def test_threshold_overrides(self) -> None:
        result = self.run_smoke(
            fake_status_device(free_internal=20000, min_free_internal=4000),
            "--min-free-internal", "16384",
            "--min-low-internal", "2048",
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_device_id_is_forwarded_to_device_status(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            workspace = Path(tmp)
            args_file = workspace / "args.txt"
            (workspace / "status.json").write_text(json.dumps(fake_status_device()), encoding="utf-8")
            (workspace / "mosaico.py").write_text(
                "import pathlib, sys\n"
                "pathlib.Path(__file__).with_name('args.txt').write_text(' '.join(sys.argv[1:]))\n"
                "print(pathlib.Path(__file__).with_name('status.json').read_text())\n",
                encoding="utf-8",
            )
            result = subprocess.run(
                [sys.executable, str(SMOKE), "--workspace", str(workspace), "--device-id", "mosaico-123"],
                capture_output=True, text=True, timeout=10, env={**os.environ, "PYTHONPATH": ""},
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("iris device-status --json --device-id mosaico-123", args_file.read_text())


if __name__ == "__main__":
    unittest.main()
