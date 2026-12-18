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


class MosaicoMemoryGuard(unittest.TestCase):
    def test_mosaico_overlays_do_not_force_global_psram_stacks(self) -> None:
        paths = sorted(ROOT.glob("devices/sdkconfig*esp-mosaico*"))
        lambda_overlay = ROOT / "devices" / "sdkconfig.lambda-driver"
        if lambda_overlay.is_file():
            paths.append(lambda_overlay)
        self.assertTrue(paths)
        for path in paths:
            for raw in path.read_text(encoding="utf-8").splitlines():
                line = raw.strip()
                if line == "CONFIG_MUSE_STACKS_IN_PSRAM=y":
                    self.fail(
                        f"{path}: CONFIG_MUSE_STACKS_IN_PSRAM=y crash-looped this Mosaico; "
                        "keep it off unless re-verified on hardware and update this guard"
                    )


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
