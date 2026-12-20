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
"""Post-flash smoke check for the ESP-Mosaico.

Reads the device status through the workspace's `mosaico.py` and fails on a
recovery-mode device, a panic/watchdog reset or crash loop, or dangerously low
internal RAM. This is a baseline check, not feature-specific: audio, display,
Wi-Fi and the Muse session all depend on internal DMA-capable RAM.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

DEFAULT_WORKSPACE = Path(
    os.environ.get("MOSAICO_WORKSPACE", Path.home() / "mosaico" / "esp-mosaico-vibe")
)
FAULT_RESET_REASONS = {
    4: "panic",
    5: "interrupt watchdog",
    6: "task watchdog",
    7: "watchdog",
    14: "power glitch",
    15: "CPU lockup",
}


def read_status(workspace: Path, timeout: float, device_id: str | None = None) -> dict:
    command = [sys.executable, "mosaico.py", "iris", "device-status", "--json"]
    if device_id:
        command.extend(["--device-id", device_id])
    try:
        result = subprocess.run(
            command, cwd=workspace, capture_output=True, text=True, timeout=timeout
        )
    except subprocess.TimeoutExpired as error:
        raise RuntimeError(f"mosaico.py timed out after {timeout:g}s") from error
    if result.returncode != 0:
        detail = (result.stderr or result.stdout).strip()
        raise RuntimeError(detail or f"mosaico.py exited {result.returncode}")
    lines = [line for line in result.stdout.splitlines() if line.strip()]
    if not lines:
        raise RuntimeError("mosaico.py returned no JSON")
    try:
        return json.loads(lines[-1])
    except json.JSONDecodeError as error:
        raise RuntimeError(f"mosaico.py returned invalid JSON: {error}") from error


def check_status(status: dict, min_free_internal: int, min_low_internal: int) -> list[str]:
    errors: list[str] = []
    if not status.get("ok"):
        errors.append(f"device-status was not ok: {status.get('error') or status.get('message') or status}")
    device = status.get("device")
    if not isinstance(device, dict):
        errors.append("device-status JSON has no device object")
        return errors
    mode = device.get("firmware_mode")
    if mode != "normal":
        errors.append(f"firmware_mode is {mode!r}, not 'normal'")
    free_internal = device.get("free_internal")
    if not isinstance(free_internal, int) or free_internal < min_free_internal:
        errors.append(
            f"free_internal is {free_internal}, below the {min_free_internal} byte floor"
        )
    low_internal = device.get("min_free_internal")
    if not isinstance(low_internal, int) or low_internal < min_low_internal:
        errors.append(
            f"min_free_internal is {low_internal}, below the {min_low_internal} byte floor"
        )
    reason = device.get("reset_reason")
    if reason in FAULT_RESET_REASONS:
        errors.append(f"last reset reason is {reason} ({FAULT_RESET_REASONS[reason]})")
    if device.get("crash_loop_triggered"):
        errors.append("device reports a crash loop")
    if device.get("crash_count"):
        errors.append(f"device reports {device['crash_count']} crash(es)")
    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--workspace", type=Path, default=DEFAULT_WORKSPACE)
    parser.add_argument("--min-free-internal", type=int, default=32 * 1024)
    parser.add_argument("--min-low-internal", type=int, default=8 * 1024)
    parser.add_argument("--timeout", type=float, default=30.0)
    parser.add_argument("--device-id", help="Device ID; omit for automatic project device selection")
    parser.add_argument("--json", action="store_true", help="print raw device-status JSON on failure")
    args = parser.parse_args(argv)
    try:
        status = read_status(args.workspace, args.timeout, args.device_id)
    except RuntimeError as error:
        print(f"mosaico_smoke: FAIL: {error}", file=sys.stderr)
        return 1
    errors = check_status(status, args.min_free_internal, args.min_low_internal)
    if errors:
        print("mosaico_smoke: FAIL", file=sys.stderr)
        for error in errors:
            print(f"  - {error}", file=sys.stderr)
        if args.json:
            print(json.dumps(status, indent=2), file=sys.stderr)
        return 1
    device = status["device"]
    print(
        "mosaico_smoke: OK "
        f"(app {device.get('app_version')}, free_internal={device.get('free_internal')}, "
        f"min_free_internal={device.get('min_free_internal')}, "
        f"boot_id={device.get('boot_id_text')})"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
