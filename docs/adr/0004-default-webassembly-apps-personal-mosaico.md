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
allowed and remains the normal build flag.

For that base build the module appends the upstream
`devices/sdkconfig.muse-apps` overlay and, after the personal overlay, the
tracked apps-only `devices/sdkconfig.muse-apps-static-buffers` overlay. The
apps-only overlay sets `CONFIG_MUSE_STATIC_BUFFERS_IN_PSRAM=y` to move the
avatar/audio zero-initialized statics to PSRAM and leave internal DMA RAM for
apps, audio and networking. It never sets `CONFIG_MUSE_STACKS_IN_PSRAM`, which
crash-looped Mosaico. The personal overlay leaves both static-buffers and apps
settings out so apps-off builds keep their existing memory behavior.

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
  documentation clean-build note.
