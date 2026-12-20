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

"""tools/muse/board.sh writes its build and flash logs in the board's build directory, readable by you
alone, never under a fixed name in a shared directory (where a link someone planted would redirect the
write). Runs board.sh in a scratch tree with fake idf.py, python and python3 on PATH."""

import os
import shutil
import stat
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

FAKE_IDF = """#!/bin/sh
echo "fake idf.py $*"
echo "main/app.c:1:1: error: fake failure"
exit 1
"""

# esptool (python -m esptool ...) and the port finder (python .../ports.py BOARD).
FAKE_PYTHON = """#!/bin/sh
case "$*" in
  *ports.py*) echo /dev/null ;;
  *write-flash*) i=0; while [ $i -lt 4 ]; do echo "Hash of data verified."; i=$((i + 1)); done ;;
esac
exit 0
"""

# The boot check reads the port: it succeeds at once.
FAKE_PYTHON3 = '#!/bin/sh\ncat > /dev/null; echo "booted: fake"; exit 0\n'


class BoardShLogs(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp)
        self.root = Path(self.tmp, "esp32")
        (self.root / "tools" / "muse").mkdir(parents=True)
        shutil.copyfile(ROOT / "tools" / "muse" / "board.sh", self.root / "tools" / "muse" / "board.sh")
        helper = ROOT / "tools" / "muse" / "lambda_driver.sh"
        shutil.copyfile(helper, self.root / "tools" / "muse" / "lambda_driver.sh")
        self.mosaico_utils = Path(self.tmp, "mosaico-utils")
        (self.mosaico_utils / "ESP-Iris" / "components" / "esp_iris").mkdir(parents=True)
        bin_dir = Path(self.tmp, "bin")
        bin_dir.mkdir()
        for name, text in (("idf.py", FAKE_IDF), ("python", FAKE_PYTHON), ("python3", FAKE_PYTHON3)):
            (bin_dir / name).write_text(text)
            (bin_dir / name).chmod(0o755)
        self.bin_dir = bin_dir
        self.env = {"PATH": f"{bin_dir}:{os.environ['PATH']}", "HOME": self.tmp,
                    "MOSAICO_UTILS": str(self.mosaico_utils), "IDF_EXPORT_S31": "/dev/null"}
        self.build = self.root / "build-muse-waveshare-s3-175c"
        self.mosaico_build = self.root / "build-muse-esp-mosaico"
        self.mosaico_overlay_build = self.root / "build-muse-esp-mosaico-lambda"

    def board_sh(self, *args, env=None):
        return subprocess.run(["bash", str(self.root / "tools" / "muse" / "board.sh"), *args], cwd=self.tmp,
                              env=self.env if env is None else env, capture_output=True, text=True)

    def assertPrivateLog(self, path, text):
        self.assertTrue(path.is_file(), path)
        self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o600)
        self.assertIn(text, path.read_text())

    def defaults_from_log(self, log):
        text = log.read_text()
        line = [ln for ln in text.splitlines() if "-DSDKCONFIG_DEFAULTS=" in ln][0]
        return line.split("-DSDKCONFIG_DEFAULTS=", 1)[1].split()[0].split(";")

    def test_a_build_logs_in_its_build_directory(self):
        p = self.board_sh("build", "s3")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        log = self.build / "muse_build.log"
        self.assertPrivateLog(log, "fake idf.py")
        self.assertIn("main/app.c:1:1: error: fake failure", p.stdout)   # the errors, from the log
        self.assertIn(f"build log: {log}", p.stdout)                      # and where the rest is

    def write_idf(self, text):
        p = self.bin_dir / "idf.py"
        p.write_text(text)
        p.chmod(0o755)

    def write_defaults_capture_idf(self):
        self.write_idf("""#!/bin/sh
for a in "$@"; do
  case $a in
    -DSDKCONFIG_DEFAULTS=*) printf '%s\\n' "${a#-DSDKCONFIG_DEFAULTS=}" > "$IDF_DEFAULTS" ;;
  esac
done
echo "fake idf.py $*"
exit 1
""")
        defaults_out = Path(self.tmp, "defaults.txt")
        self.env["IDF_DEFAULTS"] = str(defaults_out)
        return defaults_out

    def write_lambda_overlay(self):
        devices = self.root / "devices"
        devices.mkdir(exist_ok=True)
        (devices / "sdkconfig.lambda-driver").write_text("CONFIG_LAMBDA_TTS_ENABLE=y\n")

    def write_device_overlay(self, name):
        devices = self.root / "devices"
        devices.mkdir(exist_ok=True)
        path = devices / name
        path.write_text("# test overlay\n")
        return path

    def write_personal_fragment(self, text, path=None):
        path = path or Path(self.tmp) / ".config" / "lambda-driver" / "sdkconfig.personal"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        return path

    def write_sdkconfig_snapshot_idf(self):
        self.write_idf("""#!/bin/sh
for a in "$@"; do
  case $a in
    -DSDKCONFIG_DEFAULTS=*) printf '%s\\n' "${a#-DSDKCONFIG_DEFAULTS=}" > "$IDF_DEFAULTS" ;;
    -DSDKCONFIG=*) cfg=${a#-DSDKCONFIG=} ;;
  esac
done
if [ -n "$cfg" ] && [ -f "$cfg" ]; then cp "$cfg" "$IDF_SEEN"; else : > "$IDF_SEEN"; fi
echo "fake idf.py $*"
exit 1
""")
        defaults_out = Path(self.tmp, "defaults.txt")
        seen_out = Path(self.tmp, "sdkconfig.seen")
        self.env.update({"IDF_DEFAULTS": str(defaults_out), "IDF_SEEN": str(seen_out)})
        return defaults_out, seen_out

    def personal_state(self):
        return self.mosaico_build / ".lambda_driver_personal_symbols"

    def stage_mosaico_build(self, sdkconfig=None):
        self.mosaico_build.mkdir(exist_ok=True)
        cfg = self.mosaico_build / "sdkconfig"
        if sdkconfig is not None:
            cfg.write_text(sdkconfig)
        return cfg

    def run_mosaico_build(self, env=None):
        p = self.board_sh("build", "mosaico", env=env)
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        return p

    def test_personal_overlay_loads_last_only_for_mosaico(self):
        (self.root / "devices").mkdir()
        (self.root / "devices" / "sdkconfig.lambda-driver").write_text("CONFIG_LAMBDA_TTS_ENABLE=y\n")

        p = self.board_sh("build", "mosaico")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        log = self.mosaico_overlay_build / "muse_build.log"
        self.assertTrue(log.is_file(), log)
        defaults = self.defaults_from_log(log)
        self.assertEqual(defaults[-3:], [
            "devices/sdkconfig.muse-apps",
            "devices/sdkconfig.lambda-driver",
            "devices/sdkconfig.muse-apps-static-buffers",
        ])
        self.assertEqual(defaults.count("devices/sdkconfig.muse-apps"), 1)
        self.assertIn("devices/sdkconfig.lambda-driver", log.read_text())
        d = self.board_sh("dir", "mosaico")
        self.assertEqual(d.returncode, 0, d.stderr)
        self.assertEqual(d.stdout.strip(), str(self.mosaico_overlay_build))
        d = self.board_sh("dir", "mosaico-video")
        self.assertEqual(d.returncode, 0, d.stderr)
        self.assertEqual(d.stdout.strip(), str(self.root / "build-muse-esp-mosaico-ble-lambda"))

        # A non-Mosaico board ignores the personal overlay (and its own build directory).
        p = self.board_sh("build", "s3")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        log = self.build / "muse_build.log"
        self.assertTrue(log.is_file(), log)
        defaults = self.defaults_from_log(log)
        self.assertNotIn("devices/sdkconfig.lambda-driver", defaults)
        self.assertNotIn("devices/sdkconfig.muse-apps", defaults)
        self.assertNotIn("devices/sdkconfig.muse-apps-static-buffers", defaults)
        self.assertNotIn("devices/sdkconfig.lambda-driver", log.read_text())
        d = self.board_sh("dir", "s3")
        self.assertEqual(d.returncode, 0, d.stderr)
        self.assertEqual(d.stdout.strip(), str(self.build))

    def test_base_personal_mosaico_enables_apps_default_without_apps_dir(self):
        self.write_lambda_overlay()
        defaults_out = self.write_defaults_capture_idf()
        p = self.board_sh("build", "mosaico")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        defaults = defaults_out.read_text().strip().split(";")
        self.assertEqual(defaults[-3:], [
            "devices/sdkconfig.muse-apps",
            "devices/sdkconfig.lambda-driver",
            "devices/sdkconfig.muse-apps-static-buffers",
        ])
        self.assertEqual(defaults.count("devices/sdkconfig.muse-apps"), 1)
        d = self.board_sh("dir", "mosaico")
        self.assertEqual(d.returncode, 0, d.stderr)
        self.assertEqual(d.stdout.strip(), str(self.mosaico_overlay_build))
        self.assertNotIn("-apps", d.stdout)

    def test_base_personal_mosaico_keeps_apps_default_with_muse_cjk(self):
        self.write_lambda_overlay()
        defaults_out = self.write_defaults_capture_idf()
        env = {**self.env, "MUSE_CJK": "1"}
        p = self.board_sh("build", "mosaico", env=env)
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        defaults = defaults_out.read_text().strip().split(";")
        self.assertIn("devices/sdkconfig.muse-cjk", defaults)
        self.assertEqual(defaults[-3:], [
            "devices/sdkconfig.muse-apps",
            "devices/sdkconfig.lambda-driver",
            "devices/sdkconfig.muse-apps-static-buffers",
        ])
        d = self.board_sh("dir", "mosaico", env=env)
        self.assertEqual(d.returncode, 0, d.stderr)
        self.assertEqual(d.stdout.strip(), str(self.root / "build-muse-esp-mosaico-cjk-lambda"))

    def test_base_personal_mosaico_vibe2_keeps_apps_default_without_apps_dir(self):
        self.write_lambda_overlay()
        (self.mosaico_utils / "esp-mosaico-vibe-mode").mkdir(parents=True)
        defaults_out = self.write_defaults_capture_idf()
        p = self.board_sh("build", "mosaico")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        defaults = defaults_out.read_text().strip().split(";")
        self.assertIn("devices/sdkconfig.muse-esp-mosaico-vibe2", defaults)
        self.assertEqual(defaults[-3:], [
            "devices/sdkconfig.muse-apps",
            "devices/sdkconfig.lambda-driver",
            "devices/sdkconfig.muse-apps-static-buffers",
        ])
        d = self.board_sh("dir", "mosaico")
        self.assertEqual(d.returncode, 0, d.stderr)
        self.assertEqual(d.stdout.strip(), str(self.root / "build-muse-esp-mosaico-vibe2-lambda"))
        self.assertNotIn("-apps", d.stdout)

    def test_explicit_muse_apps_on_base_mosaico_is_idempotent(self):
        self.write_lambda_overlay()
        defaults_out = self.write_defaults_capture_idf()
        env = {**self.env, "MUSE_APPS": "1"}
        p = self.board_sh("build", "mosaico", env=env)
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        defaults = defaults_out.read_text().strip().split(";")
        self.assertEqual(defaults.count("devices/sdkconfig.muse-apps"), 1)
        self.assertEqual(defaults.count("devices/sdkconfig.muse-apps-static-buffers"), 1)
        self.assertLess(defaults.index("devices/sdkconfig.muse-apps"),
                        defaults.index("devices/sdkconfig.lambda-driver"))
        self.assertLess(defaults.index("devices/sdkconfig.lambda-driver"),
                        defaults.index("devices/sdkconfig.muse-apps-static-buffers"))
        d = self.board_sh("dir", "mosaico", env=env)
        self.assertEqual(d.returncode, 0, d.stderr)
        self.assertEqual(d.stdout.strip(), str(self.root / "build-muse-esp-mosaico-apps-lambda"))

    def test_non_base_mosaico_variants_stay_apps_off_by_default(self):
        self.write_lambda_overlay()
        self.write_device_overlay("sdkconfig.muse-esp-mosaico-camera")
        self.write_device_overlay("sdkconfig.muse-esp-mosaico-power-test")
        defaults_out = self.write_defaults_capture_idf()
        cases = (
            ("video", {"MUSE_VIDEO": "1"}, "build-muse-esp-mosaico-video-lambda"),
            ("camera", {"MUSE_CAMERA": "1"}, "build-muse-esp-mosaico-camera-lambda"),
            ("wakeword", {"MUSE_WAKEWORD": "1"}, "build-muse-esp-mosaico-wakeword-lambda"),
            ("hid", {"MUSE_HID": "1"}, "build-muse-esp-mosaico-hid-lambda"),
            ("mirror", {"MUSE_MIRROR": "1"}, "build-muse-esp-mosaico-mirror-lambda"),
            ("bench", {"MUSE_BENCH": "1"}, "build-muse-esp-mosaico-bench-lambda"),
            ("power-test", {"MUSE_POWER_TEST": "1"}, "build-muse-esp-mosaico-power-test-lambda"),
        )
        for name, extra_env, expected_dir in cases:
            with self.subTest(name):
                p = self.board_sh("build", "mosaico", env={**self.env, **extra_env})
                self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
                defaults = defaults_out.read_text().strip().split(";")
                self.assertNotIn("devices/sdkconfig.muse-apps", defaults)
                self.assertNotIn("devices/sdkconfig.muse-apps-static-buffers", defaults)
                self.assertIn("devices/sdkconfig.lambda-driver", defaults)
                d = self.board_sh("dir", "mosaico", env={**self.env, **extra_env})
                self.assertEqual(d.returncode, 0, d.stderr)
                self.assertEqual(d.stdout.strip(), str(self.root / expected_dir))
        # The BLE video alias is a non-base profile too (devices/sdkconfig.muse-video-ble).
        p = self.board_sh("build", "mosaico-video")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        defaults = defaults_out.read_text().strip().split(";")
        self.assertIn("devices/sdkconfig.muse-video-ble", defaults)
        self.assertNotIn("devices/sdkconfig.muse-apps", defaults)
        self.assertNotIn("devices/sdkconfig.muse-apps-static-buffers", defaults)

    def test_explicit_muse_apps_on_non_base_mosaico_keeps_upstream_behavior(self):
        self.write_lambda_overlay()
        self.write_device_overlay("sdkconfig.muse-esp-mosaico-camera")
        defaults_out = self.write_defaults_capture_idf()
        env = {**self.env, "MUSE_CAMERA": "1", "MUSE_APPS": "1"}
        p = self.board_sh("build", "mosaico", env=env)
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        defaults = defaults_out.read_text().strip().split(";")
        self.assertEqual(defaults.count("devices/sdkconfig.muse-apps"), 1)
        self.assertNotIn("devices/sdkconfig.muse-apps-static-buffers", defaults)
        d = self.board_sh("dir", "mosaico", env=env)
        self.assertEqual(d.returncode, 0, d.stderr)
        self.assertEqual(d.stdout.strip(), str(self.root / "build-muse-esp-mosaico-camera-apps-lambda"))

    def test_personal_sdkconfig_fragment_loads_after_overlay_and_before_key(self):
        self.write_lambda_overlay()
        frag = self.write_personal_fragment(
            'CONFIG_MUSE_AVATAR_ANIMATIONS_PACK="/packs/avatar.mav"\n')
        token = Path(self.tmp) / ".config" / "muse-gadgets" / "sdkconfig.sdk_token"
        token.parent.mkdir(parents=True)
        token.write_text('CONFIG_GADGET_SDK_TOKEN="test-sdk-token"\n')
        key = Path(self.tmp) / ".config" / "lambda-driver" / "sdkconfig.azure_tts"
        key.write_text('CONFIG_LAMBDA_TTS_AZURE_KEY="AZUREtestKEY' + "E" * 60 + '"\n')
        key.chmod(0o600)
        defaults_out = self.write_defaults_capture_idf()

        p = self.board_sh("build", "mosaico")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        defaults = defaults_out.read_text().strip().split(";")
        self.assertEqual(defaults[-6:], [
            "devices/sdkconfig.muse-apps",
            "devices/sdkconfig.lambda-driver",
            "devices/sdkconfig.muse-apps-static-buffers",
            str(token),
            str(frag),
            str(key),
        ])
        self.assertIn(f">> personal sdkconfig fragment from {frag}", p.stdout)
        self.assertIn(f">> Azure TTS key from {key}", p.stdout)

    def test_personal_sdkconfig_fragment_semicolon_rejected_before_idf_runs(self):
        self.write_lambda_overlay()
        marker = Path(self.tmp, "idf-ran")
        self.write_idf(f"""#!/bin/sh
: > "{marker}"
echo "should not run"
exit 0
""")
        personal = Path(self.tmp, "personal;fragment")
        personal.write_text('CONFIG_MUSE_AVATAR_ANIMATIONS_PACK="/packs/avatar.mav"\n')
        key = Path(self.tmp, "key;fragment")
        key.write_text('CONFIG_LAMBDA_TTS_AZURE_KEY="AZUREtestKEY' + "F" * 60 + '"\n')
        key.chmod(0o600)
        for name, path in (("LAMBDA_DRIVER_FRAGMENT", personal), ("LAMBDA_TTS_KEY_FRAGMENT", key)):
            with self.subTest(name=name):
                if marker.exists():
                    marker.unlink()
                p = self.board_sh("build", "mosaico", env={**self.env, name: str(path)})
                self.assertNotEqual(p.returncode, 0, p.stdout + p.stderr)
                out = p.stdout + p.stderr
                self.assertIn(f"a ';' in {path} would split SDKCONFIG_DEFAULTS", out)
                self.assertFalse(marker.exists(), "idf.py must not run with a semicolon in a fragment path")

    def test_personal_sdkconfig_fragment_override_disable_and_non_mosaico(self):
        self.write_lambda_overlay()
        default_frag = self.write_personal_fragment(
            'CONFIG_MUSE_AVATAR_ANIMATIONS_PACK="/default/avatar.mav"\n')
        defaults_out = self.write_defaults_capture_idf()

        # LAMBDA_DRIVER_FRAGMENT overrides the default; a relative path is read
        # from the caller's working directory.
        custom = self.write_personal_fragment(
            'CONFIG_MUSE_AVATAR_ANIMATIONS_PACK="/custom/avatar.mav"\n',
            Path(self.tmp) / "custom-personal")
        env = {**self.env, "LAMBDA_DRIVER_FRAGMENT": "custom-personal"}
        p = self.board_sh("build", "mosaico", env=env)
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        defaults = defaults_out.read_text().strip().split(";")
        self.assertEqual(defaults[-4:-1], [
            "devices/sdkconfig.muse-apps",
            "devices/sdkconfig.lambda-driver",
            "devices/sdkconfig.muse-apps-static-buffers",
        ])
        self.assertEqual(os.path.realpath(defaults[-1]), os.path.realpath(custom))
        self.assertNotIn(str(default_frag), defaults)
        source = [ln for ln in p.stdout.splitlines()
                  if ln.startswith(">> personal sdkconfig fragment from ")][0]
        self.assertEqual(os.path.realpath(source.split(" from ", 1)[1]), os.path.realpath(custom))

        # An empty override disables the personal sdkconfig fragment.
        defaults_out.unlink()
        p = self.board_sh("build", "mosaico", env={**self.env, "LAMBDA_DRIVER_FRAGMENT": ""})
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        defaults = defaults_out.read_text().strip().split(";")
        self.assertEqual(defaults[-3:], [
            "devices/sdkconfig.muse-apps",
            "devices/sdkconfig.lambda-driver",
            "devices/sdkconfig.muse-apps-static-buffers",
        ])
        self.assertNotIn("personal sdkconfig fragment", p.stdout)

        # Non-Mosaico builds ignore the personal sdkconfig fragment.
        defaults_out.unlink()
        p = self.board_sh("build", "s3")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        defaults = defaults_out.read_text().strip().split(";")
        self.assertNotIn(str(default_frag), defaults)
        self.assertNotIn("devices/sdkconfig.muse-apps", defaults)
        self.assertNotIn("devices/sdkconfig.muse-apps-static-buffers", defaults)
        self.assertNotIn("personal sdkconfig fragment", p.stdout)
        self.assertNotIn("personal sdkconfig fragment", (self.build / "muse_build.log").read_text())

    def test_personal_fragment_changed_value_replaces_kept_sdkconfig_value(self):
        frag = self.write_personal_fragment(
            'CONFIG_MUSE_AVATAR_ANIMATIONS_PACK="/new/avatar.mav"\n')
        defaults_out, seen_out = self.write_sdkconfig_snapshot_idf()
        cfg = self.stage_mosaico_build(
            '# default:\nCONFIG_MUSE_AVATAR_ANIMATIONS_PACK="/old/avatar.mav"\n'
            '# unrelated comment\nCONFIG_MUSE_BENCH=y\n'
            '# default:\nCONFIG_LAMBDA_TTS_AZURE_REGION="eastasia"\n')

        p = self.run_mosaico_build()
        expected = ('# unrelated comment\nCONFIG_MUSE_BENCH=y\n'
                    '# default:\nCONFIG_LAMBDA_TTS_AZURE_REGION="eastasia"\n')
        self.assertEqual(seen_out.read_text(), expected)
        self.assertEqual(cfg.read_text(), expected)
        self.assertEqual(defaults_out.read_text().strip().split(";")[-1], str(frag))
        state = self.personal_state()
        self.assertEqual(state.read_text(), "CONFIG_MUSE_AVATAR_ANIMATIONS_PACK\n")
        self.assertEqual(stat.S_IMODE(state.stat().st_mode), 0o600)

    def test_personal_fragment_removed_key_and_previous_symbols_drop_from_sdkconfig(self):
        frag = self.write_personal_fragment(
            'CONFIG_MUSE_AVATAR_ANIMATIONS_PACK="/a.mav"\n'
            'CONFIG_MUSE_AVATAR_SYNC=n\n')
        _, seen_out = self.write_sdkconfig_snapshot_idf()
        cfg = self.stage_mosaico_build()

        p = self.run_mosaico_build()
        self.assertEqual(self.personal_state().read_text(),
                         "CONFIG_MUSE_AVATAR_ANIMATIONS_PACK\nCONFIG_MUSE_AVATAR_SYNC\n")
        cfg.write_text('# default:\nCONFIG_MUSE_AVATAR_ANIMATIONS_PACK="/a.mav"\n'
                       '# default:\nCONFIG_MUSE_AVATAR_SYNC=y\n'
                       '# keep me\nCONFIG_MUSE_BENCH=y\n')

        # Removing a key from the fragment drops it and the current key from a
        # kept generated sdkconfig; unrelated settings stay.
        frag.write_text('CONFIG_MUSE_AVATAR_ANIMATIONS_PACK="/b.mav"\n')
        p = self.run_mosaico_build()
        expected = '# keep me\nCONFIG_MUSE_BENCH=y\n'
        self.assertEqual(seen_out.read_text(), expected)
        self.assertEqual(cfg.read_text(), expected)
        self.assertEqual(self.personal_state().read_text(),
                         "CONFIG_MUSE_AVATAR_ANIMATIONS_PACK\n")

    def test_personal_fragment_removed_clears_contributed_keys_and_state(self):
        frag = self.write_personal_fragment(
            'CONFIG_MUSE_AVATAR_ANIMATIONS_PACK="/a.mav"\n'
            'CONFIG_MUSE_AVATAR_SYNC=n\n')
        defaults_out, seen_out = self.write_sdkconfig_snapshot_idf()
        cfg = self.stage_mosaico_build()

        p = self.run_mosaico_build()
        cfg.write_text('# default:\nCONFIG_MUSE_AVATAR_ANIMATIONS_PACK="/a.mav"\n'
                       '# default:\nCONFIG_MUSE_AVATAR_SYNC=y\n'
                       '# unrelated comment\nCONFIG_MUSE_BENCH=y\n')

        frag.unlink()
        p = self.run_mosaico_build()
        expected = '# unrelated comment\nCONFIG_MUSE_BENCH=y\n'
        self.assertEqual(seen_out.read_text(), expected)
        self.assertEqual(cfg.read_text(), expected)
        self.assertNotIn(str(frag), defaults_out.read_text())
        self.assertFalse(self.personal_state().exists())
        self.assertNotIn(">> personal sdkconfig fragment", p.stdout)

    def test_personal_fragment_state_records_only_deduplicated_symbol_names(self):
        frag = self.write_personal_fragment(
            '# comment CONFIG_NOT_TRACKED=y\n'
            '\n'
            'not an assignment CONFIG_ALSO_NOT=y\n'
            'CONFIG_MUSE_AVATAR_ANIMATIONS_PACK="/secret/path/avatar.mav"\n'
            'CONFIG_MUSE_AVATAR_ANIMATIONS_PACK="/other.mav"\n'
            'CONFIG_MUSE_AVATAR_SYNC=y\n')
        defaults_out, _ = self.write_sdkconfig_snapshot_idf()

        p = self.run_mosaico_build()
        self.assertEqual(self.personal_state().read_text().splitlines(),
                         ["CONFIG_MUSE_AVATAR_ANIMATIONS_PACK", "CONFIG_MUSE_AVATAR_SYNC"])
        self.assertEqual(defaults_out.read_text().strip().split(";")[-1], str(frag))

    def test_key_fragment_permissions_checked_before_loading(self):
        key = "AZUREtestKEY" + "C" * 60
        (self.root / "devices").mkdir()
        (self.root / "devices" / "sdkconfig.lambda-driver").write_text("CONFIG_LAMBDA_TTS_ENABLE=y\n")
        frag = Path(self.tmp) / ".config" / "lambda-driver" / "sdkconfig.azure_tts"
        frag.parent.mkdir(parents=True)
        frag.write_text(f'CONFIG_LAMBDA_TTS_AZURE_KEY="{key}"\n')

        # A 600 fragment owned by the current user loads normally.
        frag.chmod(0o600)
        p = self.board_sh("build", "mosaico")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        log = self.mosaico_overlay_build / "muse_build.log"
        self.assertEqual(self.defaults_from_log(log)[-1], str(frag))
        self.assertNotIn(key, p.stdout + p.stderr + log.read_text())

        # Loose permissions fail clearly before idf.py runs, without printing the key.
        for mode in (0o644, 0o600 | 0o040):
            with self.subTest(mode=oct(mode)):
                frag.chmod(mode)
                marker = Path(self.tmp, "idf-ran")
                self.write_idf(f"""#!/bin/sh
: > "{marker}"
echo "should not run"
exit 0
""")
                p = self.board_sh("build", "mosaico")
                self.assertNotEqual(p.returncode, 0, p.stdout + p.stderr)
                out = p.stdout + p.stderr
                self.assertIn(str(frag), out)
                self.assertIn("mode 600", out)
                self.assertNotIn(key, out)
                self.assertFalse(marker.exists(), "idf.py must not run with an unsafe key file")

        # Another owner is rejected too (a stand-in id reports a different uid).
        fake_id = self.bin_dir / "id"
        fake_id.write_text("#!/bin/sh\necho 999999\n")
        fake_id.chmod(0o755)
        self.addCleanup(fake_id.unlink)
        frag.chmod(0o600)
        p = self.board_sh("build", "mosaico")
        self.assertNotEqual(p.returncode, 0, p.stdout + p.stderr)
        out = p.stdout + p.stderr
        self.assertIn("owned by the current user", out)
        self.assertNotIn(key, out)

    def test_non_mosaico_ignores_key_fragment_and_is_unaffected(self):
        key = "AZUREtestKEY" + "D" * 60
        (self.root / "devices").mkdir()
        (self.root / "devices" / "sdkconfig.lambda-driver").write_text("CONFIG_LAMBDA_TTS_ENABLE=y\n")
        frag = Path(self.tmp) / ".config" / "lambda-driver" / "sdkconfig.azure_tts"
        frag.parent.mkdir(parents=True)
        frag.write_text(f'CONFIG_LAMBDA_TTS_AZURE_KEY="{key}"\n')
        frag.chmod(0o644)   # even a loose fragment is irrelevant to non-Mosaico builds
        self.write_idf("""#!/bin/sh
for a in "$@"; do
  case $a in
    -DSDKCONFIG_DEFAULTS=*) printf '%s\\n' "${a#-DSDKCONFIG_DEFAULTS=}" > "$IDF_DEFAULTS" ;;
  esac
done
echo "fake idf.py $*"
exit 1
""")
        defaults_out = Path(self.tmp, "defaults.txt")
        self.env.update({"IDF_DEFAULTS": str(defaults_out)})
        self.build.mkdir()
        cfg = self.build / "sdkconfig"
        kept = f'CONFIG_LAMBDA_TTS_AZURE_KEY="{key}"\nCONFIG_MUSE_BENCH=y\n'
        cfg.write_text(kept)
        p = self.board_sh("build", "s3")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        defaults = defaults_out.read_text().strip().split(";")
        self.assertNotIn("devices/sdkconfig.lambda-driver", defaults)
        self.assertNotIn(str(frag), defaults)
        self.assertEqual(cfg.read_text(), kept)
        self.assertNotIn(key, p.stdout + p.stderr)
        self.assertFalse((self.root / "build-muse-esp-mosaico-lambda").exists())

    def test_key_fragment_masks_in_output_and_log_and_drops_stale_config(self):
        key1 = "AZUREtestKEY" + "A" * 60
        key2 = "AZUREtestKEY" + "B" * 60
        frag = Path(self.tmp) / ".config" / "lambda-driver" / "sdkconfig.azure_tts"
        frag.parent.mkdir(parents=True)
        frag.write_text(f'CONFIG_LAMBDA_TTS_AZURE_KEY="{key1}"\n')
        frag.chmod(0o600)
        self.write_idf("""#!/bin/sh
for a in "$@"; do
  case $a in
    -DSDKCONFIG_DEFAULTS=*) printf '%s\\n' "${a#-DSDKCONFIG_DEFAULTS=}" > "$IDF_DEFAULTS" ;;
    -DSDKCONFIG=*) cfg=${a#-DSDKCONFIG=} ;;
  esac
done
echo "fake idf.py saw $IDF_KEY"
printf 'error: CONFIG_LAMBDA_TTS_AZURE_KEY="%s"\\n' "$IDF_KEY" >&2
if [ -n "$cfg" ] && [ -f "$cfg" ]; then
  grep '^CONFIG_LAMBDA_TTS_AZURE_KEY=' "$cfg" > "$IDF_SEEN" || true
else
  : > "$IDF_SEEN"
fi
exit 1
""")
        defaults_out = Path(self.tmp, "defaults.txt")
        seen_out = Path(self.tmp, "seen.txt")
        self.env.update({"IDF_DEFAULTS": str(defaults_out), "IDF_SEEN": str(seen_out), "IDF_KEY": key1})
        self.mosaico_build.mkdir()
        cfg = self.mosaico_build / "sdkconfig"
        cfg.write_text('# default:\nCONFIG_LAMBDA_TTS_AZURE_KEY="' + "OLD" * 20 + '"\n'
                       '# default:\nCONFIG_LAMBDA_TTS_AZURE_KEY_WARN=y\nCONFIG_MUSE_BENCH=y\n')
        p = self.board_sh("build", "mosaico")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        log = self.mosaico_build / "muse_build.log"
        shown = p.stdout + p.stderr + log.read_text()
        self.assertNotIn(key1, shown)
        self.assertIn("<masked>", shown)
        self.assertEqual(defaults_out.read_text().strip().split(";")[-1], str(frag))
        self.assertEqual(seen_out.read_text(), "")
        self.assertEqual(cfg.read_text(), "# default:\nCONFIG_LAMBDA_TTS_AZURE_KEY_WARN=y\nCONFIG_MUSE_BENCH=y\n")

        # A rotated fragment drops the previous key from the generated config.
        frag.write_text(f'CONFIG_LAMBDA_TTS_AZURE_KEY="{key2}"\n')
        cfg.write_text(f'# default:\nCONFIG_LAMBDA_TTS_AZURE_KEY="{key1}"\nCONFIG_MUSE_BENCH=y\n')
        self.env["IDF_KEY"] = key2
        p = self.board_sh("build", "mosaico")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        shown = p.stdout + p.stderr + log.read_text()
        self.assertNotIn(key2, shown)
        self.assertNotIn(key1, shown)
        self.assertEqual(defaults_out.read_text().strip().split(";")[-1], str(frag))
        self.assertEqual(seen_out.read_text(), "")
        self.assertEqual(cfg.read_text(), "CONFIG_MUSE_BENCH=y\n")

        # Removing the fragment drops the stale key and stops adding it.
        frag.unlink()
        cfg.write_text(f'CONFIG_LAMBDA_TTS_AZURE_KEY="{key2}"\nCONFIG_MUSE_BENCH=y\n')
        self.env["IDF_KEY"] = key2
        p = self.board_sh("build", "mosaico")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        self.assertNotIn(str(frag), defaults_out.read_text())
        self.assertEqual(seen_out.read_text(), "")
        self.assertEqual(cfg.read_text(), "CONFIG_MUSE_BENCH=y\n")
        self.assertNotIn(key2, p.stdout + p.stderr + log.read_text())
        self.assertFalse((self.mosaico_build / ".mask_key").exists())

        # LAMBDA_TTS_KEY_FRAGMENT overrides the path; empty disables it.
        custom = Path(self.tmp, "custom-key")
        custom.write_text(f'CONFIG_LAMBDA_TTS_AZURE_KEY="{key1}"\n')
        custom.chmod(0o600)
        frag.write_text(f'CONFIG_LAMBDA_TTS_AZURE_KEY="{key2}"\n')
        self.env["LAMBDA_TTS_KEY_FRAGMENT"] = str(custom)
        self.env["IDF_KEY"] = key1
        p = self.board_sh("build", "mosaico")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        self.assertEqual(defaults_out.read_text().strip().split(";")[-1], str(custom))
        self.assertNotIn(key1, p.stdout + p.stderr + log.read_text())
        self.env["LAMBDA_TTS_KEY_FRAGMENT"] = ""
        cfg.write_text(f'CONFIG_LAMBDA_TTS_AZURE_KEY="{key1}"\nCONFIG_MUSE_BENCH=y\n')
        p = self.board_sh("build", "mosaico")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        self.assertNotIn("custom-key", defaults_out.read_text())
        self.assertNotIn(str(frag), defaults_out.read_text())
        self.assertEqual(seen_out.read_text(), "")
        self.assertEqual(cfg.read_text(), "CONFIG_MUSE_BENCH=y\n")

    def test_a_flash_logs_in_its_build_directory(self):
        self.build.mkdir()
        (self.build / "flash_args").write_text("--flash-mode dio\n0x0 bootloader/bootloader.bin\n"
                                               "0x10000 partition_table/partition-table.bin\n"
                                               "0x1d000 ota_data_initial.bin\n0x20000 muse-gadget.bin\n")
        p = self.board_sh("flash", "s3")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertPrivateLog(self.build / "muse_flash.log", "Hash of data verified.")


if __name__ == "__main__":
    unittest.main()
