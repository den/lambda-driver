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
        for name in ("sdkconfig.lambda-driver", "sdkconfig.muse-apps-static-buffers"):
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
        path = ROOT / "devices" / "sdkconfig.muse-apps-static-buffers"
        self.assertTrue(path.is_file(), path)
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

    def test_docs_record_default_apps_partitions_and_clean_build_note(self) -> None:
        adr = ROOT.parent / "docs" / "adr" / "0004-default-webassembly-apps-personal-mosaico.md"
        self.assertTrue(adr.is_file(), adr)
        full_docs = {
            "ADR 0004": adr,
            "Mosaico notes": ROOT.parent / "docs" / "agents" / "mosaico-notes.md",
            "device guide": ROOT / "devices" / "README.md",
            "apps component instructions": ROOT / "components" / "muse_apps" / "AGENTS.md",
        }
        for name, path in full_docs.items():
            with self.subTest(name):
                text = " ".join(path.read_text(encoding="utf-8").split())
                self.assertIn("MUSE_APPS=1", text)
                self.assertIn("Personal Mosaico", text)
                self.assertIn("sdkconfig", text)
                self.assertIn("CONFIG_MUSE_WASM_APPS", text)
                self.assertIn("CONFIG_MUSE_STATIC_BUFFERS_IN_PSRAM", text)
        for name in ("ADR 0004", "Mosaico notes", "device guide"):
            text = " ".join(full_docs[name].read_text(encoding="utf-8").split())
            self.assertIn("apps-only", text.lower())
            self.assertIn("clean", text.lower())
            self.assertIn("apps", text)
            self.assertIn("files", text)
        for name, path in {
            "apps SDK README": ROOT / "components" / "muse_apps" / "sdk" / "README.md",
            "ESP32 README": ROOT / "README.md",
            "ESP32 instructions": ROOT / "AGENTS.md",
        }.items():
            with self.subTest(name):
                text = " ".join(path.read_text(encoding="utf-8").split())
                self.assertIn("Personal Mosaico", text)
                self.assertIn("by default", text)
                self.assertIn("MUSE_APPS=1", text)
        adr_text = adr.read_text(encoding="utf-8")
        self.assertIn("non-base", adr_text.lower())
        self.assertIn("idempotent", adr_text.lower())
        self.assertIn("CONFIG_MUSE_STACKS_IN_PSRAM", adr_text)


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


if __name__ == "__main__":
    unittest.main()
