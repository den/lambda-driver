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
