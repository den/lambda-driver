# Default WebAssembly apps on the Personal Mosaico build

The base Personal Mosaico image should run Muse WebAssembly apps without an
extra `MUSE_APPS=1` build flag. The 6,291,456-byte `ota_0` slot is fixed by the
retained Vibe Mode layout, and Mosaico internal RAM is shared by audio DMA,
Wi-Fi/TLS and the Muse session. Dropping the Japanese fonts from the Lambda
Noto set ([ADR 0003](0003-lambda-noto-font-set.md)) left enough flash for apps
in the 6 MiB app slot, and WAMR 2.4.6 with the ESP32-S31 fetch-and-patch wrapper
makes the runtime available there.

## Decision

The **Personal build module** (`tools/muse/lambda_driver.sh`, loaded only for
the `esp-mosaico` profile) enables `CONFIG_MUSE_WASM_APPS` by default for the
base Personal Mosaico build: no profile-changing extras (`MUSE_VIDEO`,
`MUSE_CAMERA`, `MUSE_WAKEWORD`, `MUSE_HID`, `MUSE_MIRROR`, `MUSE_BENCH`, or
`MUSE_POWER_TEST`; the `mosaico-video` alias is non-base too). `MUSE_CJK=1` is
allowed and remains the normal build flag. `board.sh` owns profile selection
and passes whether the build is base to the module, so the profile-changing
list lives with the build flags.

For that base build the module appends the upstream
`devices/sdkconfig.muse-apps` overlay and, after the personal overlay, the
tracked apps-only `devices/sdkconfig.lambda-driver-apps-static-buffers`
overlay. The apps-only overlay sets `CONFIG_MUSE_STATIC_BUFFERS_IN_PSRAM=y` to
move the avatar/audio zero-initialized statics to PSRAM and leave internal DMA
RAM for apps, audio and networking. It never sets
`CONFIG_MUSE_STACKS_IN_PSRAM`, which crash-looped Mosaico. The personal
overlay leaves both static-buffers and apps settings out so apps-off builds
keep their existing memory behavior. The personal overlay also enables
`CONFIG_LAMBDA_WAMR_ENABLE=y`; its Kconfig dependency selects the S31 WAMR
2.4.6 fetch-and-patch wrapper only when apps are on.

Overlay order is board overlays, upstream apps overlay, personal overlay,
apps-only static-buffers overlay, SDK token, **Personal sdkconfig fragment**,
and Azure key. Explicit `MUSE_APPS=1` remains accepted and idempotent: it does
not duplicate the apps overlay, keeps its existing upstream `-apps` build
directory suffix, and still gets the apps-only static-buffers overlay on the
base Mosaico build. Without `MUSE_APPS=1`, the base build directory stays the
existing `-lambda` directory (with `-cjk`/`-vibe2` suffixes as before). Non-base
Mosaico profiles remain apps-off and get neither the apps overlay nor the
static-buffers overlay by default; explicit `MUSE_APPS=1` on them keeps the
existing upstream behavior without the Mosaico apps-only overlay.

Apps stay off at runtime until the owner turns on Run apps in Settings or the
menu, matching upstream behavior.

## Considered Options

- **Keep apps opt-in behind `MUSE_APPS=1`.** Rejected: the base Personal
  Mosaico build is the product profile that should ship Muse apps without a
  remembered build flag, while the flag stays supported for idempotence and
  other boards.
- **Enable apps by default on every Mosaico profile.** Rejected: video,
  camera, wake-word, HID, mirror, bench and power-test profiles have their own
  memory and flash budgets and stay apps-off unless explicitly requested.
- **Enable static buffers globally in Kconfig or the personal overlay.**
  Rejected: apps-off and non-base builds must keep their existing memory
  behavior, and moving stacks to PSRAM crash-looped Mosaico. The apps-only
  tracked overlay scopes the change to the base apps-enabled build.
- **Resize the partitions, move `mg_queue`, or grow the 6 MiB app slot.**
  Rejected: Vibe Mode depends on the retained partition offsets and the
  existing app slot. Dropping the Japanese font set freed enough space to
  append `apps` and `files` without moving anything else.
- **Keep WAMR 2.4.5 or vendor a fork for the S31.** Rejected: 2.4.5 lacks
  `esp32s31` support in its manifest and the S31 FPU ABI fix, while a vendored
  copy or maintained fork is out of scope. The fork fetches 2.4.6 by official
  URL, verifies its SHA-256 and applies a small checked-in patch.

## Partitions and owner data

Both Mosaico partition tables keep every existing offset and size, including
the 6 MiB `ota_0`/`main_app` slot, and append LittleFS `apps` (2 MiB) and
`files` (remaining flash to 16 MiB) after `mg_queue`:

- `partitions_mosaico.csv`: `apps` at `0xA20000` (2 MiB), `files` at `0xC20000`
  (0x3E0000).
- `partitions_mosaico_vibe2.csv`: `apps` at `0xA10000` (2 MiB), `files` at
  `0xC10000` (0x3F0000).

The existing owner-data wipe in `main/owner_data.c` already recognizes every
`apps` and `files` label, so an owner change removes both partitions' contents
on both tables without new firmware logic.

## Clean build note

Existing Personal Mosaico build directories such as
`build-muse-esp-mosaico-…-lambda/` may contain a generated `sdkconfig` from
before these defaults existed. ESP-IDF keeps existing generated values and
ignores later defaults for symbols already present (`# CONFIG_MUSE_WASM_APPS is
not set`, static buffers unset). Delete that generated `sdkconfig` (or the
build directory) once before rebuilding so the new default overlays take
effect. This also applies when the Personal sdkconfig fragment's old symbols
are not recorded in `.lambda_driver_personal_symbols`.

## Consequences

- Base Personal Mosaico builds include Muse apps by default, with the existing
  6 MiB app slot and without moving retained Vibe Mode partitions or existing
  data partitions.
- Non-base Mosaico profiles and other boards keep their existing app and memory
  configurations unless apps are explicitly requested.
- Apps-enabled base builds spend PSRAM on the static buffers; `CONFIG_MUSE_STACKS_IN_PSRAM`
  remains forbidden by the Mosaico guard.
- Host tests cover build selection/order/idempotence/exclusions, the apps-only
  overlay contents, both partition tables and owner-data wipe labels, and the
  ADR's clean-build note.
