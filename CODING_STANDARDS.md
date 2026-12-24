# Coding standards

Review standards for fork-specific work. Working rules live in `AGENTS.md`,
architectural decisions in `docs/adr/`, and fork notes in `docs/agents/`.

## Minimal upstream hooks

Fork features live in their own `esp32/components/lambda_*` component, gated
by a default-off Kconfig option.

Changes under `esp32/components/muse/` are limited to small, guarded call
sites. Keep font resolution, caches, layout and paging logic, glyph selection
and feature state inside the fork component. The Standards review reports the
diff footprint under `esp32/components/muse/`; substantial feature logic there
is a documented-standard violation even when the behaviour is correct.

During `/to-spec`, name the upstream files the feature expects to touch and
confirm each change is a call-site hook. If the feature would need broad UI
integration, propose one upstream hook seam before writing the spec.

## Fork-owned Muse apps

Standalone apps under `apps/` are fork-owned (not upstream). Their source,
English `SPEC.md`, host harness, and generated wasm are reviewed together.

Mosaico-first apps may use the 480x480 reference geometry and a uniform 32 px
corner-safe rectangle when their `SPEC.md` records that fixed-geometry
exception. They still read screen dimensions from `sys_info` where practical
and never rely on `INFO_SAFE_INSET`. Keep transformed/rotated object bounds
inside the safe rectangle.

Compiled host harnesses in `apps/` and `esp32/tests/test_lambda_*.py` take
their sanitizer flags from `esp32/tests/host_sanitizers.py` rather than
spelling flags themselves.
