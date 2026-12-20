# lambda_wamr

Temporary, fork-owned fetch-and-patch wrapper for WAMR 2.4.6 on the Espressif
ESP-Mosaico (ESP32-S31).

## Why it exists

Upstream WAMR 2.4.6's `idf_component.yml` does not list `esp32s31` as a
supported target, and its `build-scripts/esp-idf/wamr/CMakeLists.txt` selects
the hard-float RISC-V ABI only for the ESP32-P4, so the S31's single-precision
FPU builds with the wrong ABI. Creating or maintaining an external fork is out
of scope, and the fork does not vendor WAMR source.

`CONFIG_LAMBDA_WAMR_ENABLE` (default off; depends on `IDF_TARGET_ESP32S31` and
`MUSE_APPS_WAMR = "y"`) selects this component. The Personal Mosaico overlay
enables it for apps builds. It fetches the official WAMR source archive at
build time, verifies its SHA-256, applies `wamr-2.4.6-s31.patch` to the fetched
tree, compiles WAMR with the Kconfig options from `devices/sdkconfig.muse-apps`
(interpreter-only fast interpreter with normal loader), and exposes the
patched source directory to `components/muse_apps` as the `lambda_wamr`
component property `LAMBDA_WAMR_SOURCE_DIR`. Other targets continue to use the
upstream git dependency at the pinned commit from
`components/muse_apps/idf_component.yml`. This component is inert on other
targets and when apps are off.

The fetched archive and patched tree live only under the build directory
(`_deps`), never in the repository. For an offline build, pass
`-DMUSE_WAMR_TARBALL=/path/to/wamr-2.4.6.tar.gz`; FetchContent checks it
against the same SHA-256.

## Pin and patches

`wamr_config.cmake` is the single source of truth for the upstream WAMR
version, commit, official archive URL(s), SHA-256 and patch path. The wrapper
CMake reads it, and `tests/host_wamr.py` fetches and checks the same archive
for host tests. No WAMR source is vendored into the repository.

`wamr-2.4.6-s31.patch` makes two minimal S31 changes to the fetched tree:

1. Adds `esp32s31` to the targets in WAMR's root `idf_component.yml`.
2. In `build-scripts/esp-idf/wamr/CMakeLists.txt`, replaces the P4-only
   `CONFIG_IDF_TARGET_ESP32P4` FPU checks with `CONFIG_SOC_CPU_HAS_FPU` in both
   ESP-IDF CMake ABI places: the `WAMR_BUILD_TARGET` selection
   (`RISCV32_ILP32F` when the CPU has an FPU, otherwise `RISCV32_ILP32`) and
   the `BUILD_TARGET_RISCV32_ILP32F`/`ILP32` compile definition.

The wrapper's `Kconfig` mirrors WAMR 2.4.6's build options inside
`if LAMBDA_WAMR_ENABLE`, so `devices/sdkconfig.muse-apps` has the symbols it
sets on S31 without defining duplicate symbols on targets that still use the
upstream component's Kconfig.

`tests/test_lambda_wamr.py` verifies the archive pin, patch application and
contents, upstream/wrapper dependency selection, the ASM-safe compile options
hook, Kconfig coverage and the retirement guard below.

## Upstream sync and retirement checklist

An upstream sync that changes the WAMR pin in
`components/muse_apps/idf_component.yml` fails the retirement guard in
`tests/test_lambda_wamr.py` and points here:

1. Check whether the new upstream WAMR lists `esp32s31` in its
   `idf_component.yml` targets.
2. Check whether the new upstream WAMR selects `RISCV32_ILP32F` via
   `CONFIG_SOC_CPU_HAS_FPU` in both ESP-IDF CMake ABI places
   (`WAMR_BUILD_TARGET` and `BUILD_TARGET_RISCV32_ILP32F`).
3. If both hold, remove the temporary wrapper: delete
   `components/lambda_wamr/`, remove the S31 target-selection rule from
   `components/muse_apps/idf_component.yml`, the S31 branch selecting this
   component from `components/muse_apps/CMakeLists.txt` (and its
   `lambda_wamr` requirement), the `CONFIG_LAMBDA_WAMR_ENABLE` gate and overlay
   entry, the wrapper Kconfig mirror, `tests/host_wamr.py` and
   `tests/test_lambda_wamr.py`'s wrapper/guard coverage, and this
   documentation. Keep the non-ASM-only `-include sys/stat.h` fix.
4. Otherwise, update the wrapper pin in `wamr_config.cmake` (version, commit,
   URL, SHA-256) and refresh `wamr-2.4.6-s31.patch` for the new tree (both
   S31 target and FPU ABI changes), then rebuild Mosaico.
