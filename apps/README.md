# Fork-owned Muse apps

Standalone WebAssembly apps maintained in this fork live here. This folder is
not part of upstream; it is tracked on `den/mosaico`.

Each app keeps its source, English `SPEC.md`, and host harness together:

- `tarot/` — Tarot app for ESP-Mosaico (480x480, 32 px safe area, vibration
  feedback, chat retry/timeout handling).

Build an app into a `.wasm` with the SDK build tool:

```sh
python3 esp32/components/muse_apps/sdk/build.py apps/tarot -o /tmp/tarot.wasm
```

Run its host harness:

```sh
apps/tarot/tests/run_tests.sh
```

Device install, Vibe Mode, and ESP-Iris bench notes live in
`docs/agents/mosaico-notes.md`.
