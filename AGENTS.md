# lambda-driver

Fork of `facebookincubator/muse-gadget-sdk`:
- `origin` = `den/lambda-driver`
- `upstream` = `facebookincubator/muse-gadget-sdk`
- `main` mirrors upstream; custom work goes on `den/mosaico`.

## Environment

Pinned and already set up; do not reinstall, upgrade, or switch versions.

- Board: Espressif ESP-Mosaico (ESP32-S31), retained Vibe Mode firmware
  0.5.1 (contract/tooling generation 0.2).
- ESP-IDF master `7b9cc1ac79f865983f59bb8ff3ff43eb74ff1dbe` at
  `~/.espressif/esp-idf-s31`. Use only this checkout — not upstream's
  v6.0.3 prerequisite, EIM, or brew IDF.
- Espressif tools at `~/mosaico/esp-mosaico-vibe`, tag `v26.0.3`, utils
  submodule initialized. Do not upgrade to v26.0.4/v26.0.5; Muse `board.sh`
  cannot detect the board generation with them. `projects/muse_gadget`
  symlinks to `esp32/`.
- SDK token lives outside the repo at
  `~/.config/muse-gadgets/sdkconfig.sdk_token`, as one quoted line
  `CONFIG_GADGET_SDK_TOKEN="mgst_..."`. Never print, commit, or copy its
  value into the repo. Verify only mode 600, the key name, value length 48,
  and the `mgst_` prefix.

## Build, flash, and git

Always build and flash with `MUSE_CJK=1`.

Build (allowed without asking):
```sh
cd esp32 && MUSE_CJK=1 tools/muse/board.sh build mosaico
```

Flash (ask first; `flash` does not rebuild, so build first with the same
flags):
```sh
cd esp32 && MUSE_CJK=1 tools/muse/board.sh flash mosaico
```

- Install only through retained Vibe Mode with `tools/muse/board.sh flash
  mosaico`. Never run `idf.py flash` or `esptool`; they overwrite Vibe
  Mode. Recovery: hold AI while powering on.
- Ask before flashing the device, committing, or pushing, except that
  invoking `/implement-spec` (or approving its plan) authorizes commits and
  merges on its integration branch. Pushing and flashing still need explicit
  confirmation unless the user asked for them. Keep commits small and atomic
  on `den/mosaico`.

## Editing rules

- Fork-owned standalone Muse apps live in `apps/` (not upstream); see
  `apps/README.md` for their layout, host harness, and SDK build commands.
- Before editing under `esp32/`, read `esp32/AGENTS.md`. For board
  overlays and new-board work, also read `esp32/devices/AGENTS.md`.
- Put new code in its own component `esp32/components/lambda_*/`, gated by
  its own Kconfig option defaulting to off.
- Keep hooks into upstream files minimal; in `esp32/components/muse/`,
  limit changes to a small call site.
- Coding and review standards for fork changes are in `CODING_STANDARDS.md`.
- Put personal config in `esp32/devices/sdkconfig.lambda-driver`, not in
  upstream sdkconfig files. Name Personal-build-only overlays `sdkconfig.lambda-*`.
- Keep secrets outside git. Use no identifiers starting with `mga_`, `mgr_`,
  or `mgst_`.

## Workflow

- After `/grilling` or another design interview, treat answers to round
  questions as input, not approval. Ask one explicit confirmation of the
  shared understanding before editing or building.
- For a fork feature or build-policy change, run `/to-spec` first to open the
  spec issue in `den/lambda-driver`, then implement with `/implement-spec`. See
  `docs/agents/issue-tracker.md` for tracker commands.

## Device and build-log skills

- Before adding long-lived tasks or heap on the ESP-Mosaico, changing its
  build config, overlays, partitions, fonts or apps, after flashing it, or when
  a flash/boot/tooling check misbehaves, read
  `docs/agents/mosaico-notes.md` and run the post-flash smoke check.
- Before operating the board (inspect, flash, update, recover), follow
  `~/mosaico/esp-mosaico-vibe/.agents/skills/mosaico-device-operations/SKILL.md`
  and that repo's `AGENTS.md`.
- For build failures and warning triage, use the `idf-low-noise-build`
  skill in the same skills folder.
- From that folder, use only those two skills; `env-setup`, `ui`, `game`,
  and `gsp-sim` are out of scope.

## Agent skills

### Issue tracker

Issues and specs live in GitHub Issues on `den/lambda-driver` (not upstream). See `docs/agents/issue-tracker.md`.

### Triage labels

Canonical triage labels with default names (`needs-triage`, `needs-info`, `ready-for-agent`, `ready-for-human`, `wontfix`). See `docs/agents/triage-labels.md`.

### Domain docs

Single-context layout: root `GLOSSARY.md` and `docs/adr/`. See `docs/agents/domain.md`.
