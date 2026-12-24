# Mosaico notes

Fork-specific ESP-Mosaico (ESP32-S31, Vibe Mode firmware 0.5.1, 0.2 contract/tooling generation) gotchas. Read this before
adding long-lived tasks or heap on the board, before changing its build config,
overlays, partitions, fonts or apps, or before accepting a flash.

Mosaico builds and flashes take several minutes; run them as long-running/background
commands without a short timeout.

## Build and flash from the main checkout

`tools/muse/board.sh` builds under the checkout that runs it, while the
Mosaico workspace's `projects/muse_gadget` is a symlink to the main checkout's
`esp32`. A fresh worktree has no populated `managed_components/`, build
directory, or workspace link, and `board.sh flash mosaico` flashes the
checkout's existing build without rebuilding. Build and flash from the main
checkout on the branch under test (rebuild before flashing after a branch
switch); if a worktree build is used, update the workspace symlink
deliberately. Keep the integration worktree and build until push and device
validation no longer need them.

## Internal RAM and task stacks

- Internal RAM is a shared budget for every DMA-capable consumer: audio I2S,
  display/SPI transfers, Wi-Fi/TLS, the Muse session and other subsystems. PSRAM
  is large but is not a substitute for DMA-capable internal memory. A feature
  that is not audio-related can still break audio, networking or the session by
  consuming internal RAM; check baseline subsystems after any task/heap change.
- Do not enable the global `CONFIG_MUSE_STACKS_IN_PSRAM` option on Mosaico. It
  was observed to crash-loop this board after flashing; keep it off unless it is
  re-verified on hardware (and update the guard test that enforces this).
- New long-lived tasks that never map flash should allocate their stacks in
  PSRAM explicitly with
  `xTaskCreatePinnedToCoreWithCaps(..., MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)`.
  Do not fall back to a large internal stack: two 32 KiB fallback stacks starved
  Mosaico DMA and the Muse session. If PSRAM task creation fails, degrade the
  feature (for example, leave replies text-only) rather than risking the board.
- Tasks that map flash (see "Task stacks" in `esp32/AGENTS.md`) keep internal
  stacks.
- Host tests use fakes and do not model real internal-RAM fragmentation or DMA
  allocation. Always verify on hardware after flashing.

## Animated avatar clips (currently disabled)

Mosaico uses the built-in avatar only. The avatar sync and clip playback
options are off in the personal overlay. Base apps-enabled Personal Mosaico
builds load the tracked apps-only
`devices/sdkconfig.lambda-driver-apps-static-buffers` overlay
(`CONFIG_MUSE_STATIC_BUFFERS_IN_PSRAM=y`); the personal overlay and non-base
profiles leave it off, and `CONFIG_MUSE_STACKS_IN_PSRAM` is never enabled
(`docs/adr/0004-default-webassembly-apps-personal-mosaico.md`). The motion
worker's 48 KiB `MOTION_SRAM_MIN` blocks clips after the avatar load
(`@avatar_motion` shows `coverage: 63`, `frames: 0`, `failed: false` with no
log line). Static buffers raised free DMA to about 54 KiB at boot, and a
Mosaico-specific 40 KiB floor with a pre-task guard made playback work (301
frames, no errors), but left limited internal-memory headroom and added PSRAM,
CPU, and power costs. See
[the avatar clip memory note](../research/mosaico-avatar-animations.md) before
re-enabling clips on this board.

## WebAssembly apps and default overlays

Fork-owned standalone apps live in `apps/` (see `apps/README.md`); `apps/tarot`
keeps its source, English spec, and host harness together.

The base Personal Mosaico build enables `CONFIG_MUSE_WASM_APPS` by default
without `MUSE_APPS=1`; non-base profiles stay apps-off unless explicitly
requested, and `MUSE_APPS=1` remains accepted and idempotent. Apps stay off at
runtime until Run apps is turned on in Settings or the menu. See
`docs/adr/0004-default-webassembly-apps-personal-mosaico.md` for the overlay
order, excluded profiles, partition layout, owner wipe and the tracked
apps-only static-buffers overlay name.

On ESP32-S31, WAMR 2.4.6 is fetched from the official archive and patched for
the S31 target and FPU ABI at build time by `components/lambda_wamr`
(`CONFIG_LAMBDA_WAMR_ENABLE`, enabled by the Personal Mosaico overlay); other
targets use the upstream git dependency. See
`esp32/components/lambda_wamr/README.md` for the pin and the upstream-sync
retirement checklist.

**Clean build note:** an older Personal Mosaico build directory keeps its
generated `sdkconfig`, so `# CONFIG_MUSE_WASM_APPS is not set` and the old
static-buffers value survive the new defaults. Delete that generated
`sdkconfig` (or the build directory) once before rebuilding.

## Fonts and the 6 MB image slot

The Personal Mosaico image uses the opt-in Lambda Noto font set (Latin,
Traditional Chinese and Thai at 16 and 20 px). `ota_0` is fixed at 6,291,456
bytes and `tools/muse/board.sh build mosaico` checks the image fits. Japanese
font support was dropped to keep room in that slot for Muse WebAssembly apps,
which are enabled by default on the base Personal Mosaico build (see above);
kana and common Japanese text resolve through the TC fallback. See
`docs/adr/0003-lambda-noto-font-set.md` and
`components/lambda_fonts/README.md` for the typeface, Cantonese coverage,
compression and the TC fallback limitation.

Before changing or flashing fonts, run the Cantonese coverage guardrail and
the Lambda font tests:

```sh
cd esp32
python3 -m unittest tests.test_lambda_fonts_coverage tests.test_lambda_fonts_source tests.test_lambda_fonts_config
```

The common Cantonese fixture is `esp32/tests/vectors/cantonese_common.txt`;
Big5 common-use alone misses everyday Cantonese characters. The TC fonts are
LVGL-compressed, so changing them requires `LV_USE_FONT_COMPRESSED` and the
compressed-glyph path in the live-call subtitle compositor.

## Vibration motor

The opt-in Mosaico vibration motor driver lives in
`components/lambda_vibration`, gated by the default-off
`CONFIG_LAMBDA_VIBRATION_ENABLE` and enabled by the Personal Mosaico overlay
(`devices/sdkconfig.lambda-driver`). It drives GPIO8 active-high without
blocking, exposes the standard `vibration` capability when the device registry
is enabled, and connects the board buzz hook for built-in haptics. See
`components/lambda_vibration/README.md` for behavior, failure fallback and the
focused test command. Keep `CONFIG_MUSE_STACKS_IN_PSRAM` off as above.

Hardware validation (2026-12-24, ticket #32): the Personal Mosaico build
`1.0.0+g66a793dd` (5,905,296 bytes, 6% free in `ota_0`; update bundle
4,032,975 bytes) flashed through retained Vibe Mode firmware 0.5.1 with the
0.2 contract/tooling generation. The post-flash smoke
check passed on boot ID `13883575174492613281` with about 77 KiB free / 50 KiB
low-water internal RAM and no panic, watchdog or DMA warnings. A probe app
found `vibration` beside `battery` at runtime, with the standard `buzz` action
(`ms` 1..1000): a 120 ms buzz returned 0 and 1001 ms was rejected. The
redesigned Tarot wasm (30,724 bytes, SHA-256
`9bec806a478b910ea248ac8c46bb8a0ba4f07b54dd4e81011dec5d9607cdef75`) installed
and ran in 237 KB of its 2 MB budget with no trap or error. Follow-up app-only
fixes (shuffle/cut feedback, reversible-card rotation, chat_open retry and
reply-gating) shipped in the 33,584-byte build SHA-256
`ea332c87ed77bd4dab08b66425d9c7e2b11c7360cde94e764b91c4f626907291`; the
source and 31-test host harness now live in `apps/tarot`. The boot log ring
lost about 12.8 KB of early output during the update, so the registration log
line was not retained; runtime discovery confirmed the device. Because the
Mosaico console is on its UART header behind ESP-Iris, `tools/muse/app.py` does
not find it as a USB serial port; app upload used ESP-Iris bench RPC (`service
0x4D42`, method 1) with base64 `app+=` pieces of at most 140 characters.
`mosaico.py iris screenshot` returned `screen mirror has an empty frame
description` on this application build; visual and physical-haptic UX checks
remain manual.

## Post-flash smoke check

From the repo root or `esp32/`:

```sh
python3 esp32/tools/muse/mosaico_smoke.py
```

The script reads `mosaico.py iris device-status --json` and fails if the device
is not in normal mode, reports a panic/watchdog reset reason or crash loop, or
its internal RAM is below the baseline thresholds (defaults: 32 KiB free and
8 KiB low-water; a healthy boot here showed about 66 KiB free / 30 KiB low,
while a bad boot showed about 11 KiB / 1.3 KiB — override with
`--min-free-internal` / `--min-low-internal` if a baseline changes).

Then inspect the latest boot segment in the logs:

```sh
cd ~/mosaico/esp-mosaico-vibe
python3 mosaico.py iris logs --snapshot --timeout 5
```

A healthy Mosaico baseline has `muse_audio: audio ready`, `muse: ready: free
heap ... internal`, `link.register acked` and `muse_chat_session: connected to
VM`. Treat `i2s_common: allocate DMA buffer failed`, `muse_audio: codec init
failed` and `DMA-capable RAM is short` as general internal-RAM starvation
symptoms, not just TTS/audio bugs.

## Bench console over ESP-Iris

The Mosaico console is on its UART header, not USB-C. To send one bench console
word without UART access, use the workspace CLI:

```sh
cd ~/mosaico/esp-mosaico-vibe
python3 mosaico.py iris rpc 19778 1 --payload '>mp3test'
```

`esp32/tools/muse/iris_bench.py line '>word'` uses the same RPC path. The
`line` command reports only whether the console took the word; read the `@...`
answer from the log snapshot:

```sh
cd ~/mosaico/esp-mosaico-vibe
python3 mosaico.py iris logs --snapshot --timeout 5
```

Useful answers: `>avatar` reports source, status, and image size;
`>avatar.motion` reports coverage, clip, running state, and frames. The
`link.heartbeat` memory fields are KiB: `int=free/largest min=low` and
`dma=free/largest`. A `muse_audio: audio unavailable` line or
`DMA-capable RAM is short` means internal DMA memory is exhausted.

## Bad flash / recovery

If a flash reports `outcome_unknown` or the USB endpoints disappear, do not start
another write. Inspect `python3 mosaico.py iris status --all --json` and
`python3 mosaico.py iris list --details --json`; if the app is crash-looping,
ask the user to hold the AI button while powering on to enter Vibe Mode, confirm
the endpoint product is `ESP-Iris Mosaico Vibe Mode`, then flash the corrected
image.

## Local test runs

Full host-suite runs on this Mac include pre-existing environment failures
(missing `PIL`, missing pinned FreeInk checkout after `managed_components`
cleanup, clang `-Werror` harness issues, ASan `detect_leaks`). Run the relevant
modules first, for example:

```sh
cd esp32 && python3 -m unittest \
  tests.test_lambda_tts tests.test_board_sh_logs \
  tests.test_sdk_token_file tests.test_muse_chat_session \
  tests.test_muse_stack tests.test_mosaico_guard -q
```

Only treat full-suite failures in paths you touched as regressions.
