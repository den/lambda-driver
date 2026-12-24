# lambda_vibration

Opt-in ESP-Mosaico vibration motor and `vibration` capability. Off by default:
`CONFIG_LAMBDA_VIBRATION_ENABLE` (`Kconfig`) defaults to `n` and depends on
`MUSE_ENABLED && MUSE_BOARD_ESP_MOSAICO`. The Personal Mosaico overlay
(`devices/sdkconfig.lambda-driver`) enables it. With the option off,
`CMakeLists.txt` registers no source files and the board hooks compile out.

## Hardware

The ESP-Mosaico onboard vibration motor is controlled by GPIO8, active-high
through a low-side MOSFET. Source: Espressif's ESP-Mosaico (ESP32-S31) user
guide, "Vibration Motor Interface"
(https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s31/esp-mosaico/user_guide.html);
recorded per `esp32/devices/AGENTS.md`. The component configures GPIO8 as an
output and drives it low at initialization. It does not add a PWM or strength
profile: the motor runs at full drive or is off. The board-level buzz function
accepts the haptics strength percentage but ignores it.

## Behavior

- `lambda_vibration_init()` configures GPIO8, creates one `esp_timer`, registers
  the shutdown handler, and then registers the `vibration` capability when
  `CONFIG_CAPABILITIES_REGISTRY` is enabled.
- `lambda_vibration_buzz(ms, pct)` is nonblocking. A positive duration runs the
  motor for 1..1000 ms; durations above 1000 ms are clamped. Zero or a negative
  duration turns the motor off immediately.
- A new buzz request replaces a running one and reschedules the timer. A
  stale timer callback from an earlier buzz cannot turn off a newer buzz.
- The timer always drives GPIO8 low when the duration expires.
- The shutdown handler stops the timer and drives GPIO8 low.
- If GPIO setup, timer creation, or shutdown-handler registration fails, the
  component logs a warning and continues without exposing the device.
- If capability registration fails, the component logs a warning and built-in
  haptics can still use the motor without an app-visible device.

## Capability

With the registry enabled (`components/capabilities_registry`), the device
matches the well-known `vibration` definition exactly:

- Name: `vibration`
- Fields: none
- Events: none
- Action: `buzz` with one parameter `ms` in `ms`, range `1..1000`
- Calls are nonblocking and a new buzz replaces a running one

The action rejects wrong action numbers, parameter counts, or out-of-range
values.

## Board integration

`components/muse/boards/board_esp_mosaico.c` calls `lambda_vibration_init()`
from `init()` and assigns `lambda_vibration_buzz` to the board's `buzz` hook,
both guarded by `CONFIG_LAMBDA_VIBRATION_ENABLE`. `components/muse` lists
`lambda_vibration` as a private requirement so the guarded include resolves.

## Tests

From `esp32/`:

```sh
python3 -m unittest tests.test_lambda_vibration tests.test_apps_dev \
  tests.test_mosaico_guard
```

`tests/test_lambda_vibration.py` compiles the production component on the host
against fake GPIO, timer, shutdown, log and capability-registry dependencies.
It covers activation timing, timed off, replacement, stale-callback racing,
immediate off, range and duration bounds, shutdown safety,
setup/registration/GPIO/start failure fallback, descriptor checks, Kconfig
default-off and Personal overlay enablement. `tests/test_apps_dev.py`
validates the descriptor of every fork-owned `lambda_*` component against the
well-known API definition.
