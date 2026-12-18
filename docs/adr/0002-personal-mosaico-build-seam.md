# Personal Mosaico build seam

A Mosaico build needs settings and files that belong to one machine: the
Azure Speech key from ADR 0001 and paths such as the avatar clip pack. Those
values cannot be committed, and upstream `tools/muse/board.sh` only needs one
hook to load them. The fork keeps that work in a personal build module beside
`board.sh`. The module loads the tracked personal overlay, an optional
personal sdkconfig fragment, and the Azure key fragment, then masks secrets in
build output. Keeping the module beside the caller makes its ownership clear;
in upstream `tools/muse/board.sh` the hook code changes only the helper path
literal, and comments are updated.

## Considered Options

- **Keep the helper in `components/lambda_tts`.** That directory is fork-owned,
  but its name makes the helper look like TTS code even though every personal
  Mosaico build uses it. Moving it beside `board.sh` fixes that ownership
  without adding a new hook.
- **Add another hook or move the logic into `board.sh`.** This widens the
  fork's diff against upstream. One existing hook is enough.
- **Split the Azure key loader into its own module.** The shared ordering,
  stale-key repair, and masking are simpler in one module. ADR 0001's key path,
  owner and mode checks, and masking stay unchanged.

## Consequences

- The avatar clip pack path lives in
  `~/.config/lambda-driver/sdkconfig.personal`. `LAMBDA_DRIVER_FRAGMENT` names
  another file; an empty value disables it. The pack stays outside the
  repository and is embedded in firmware, so images built with it contain the
  personal avatar. Clearing the avatar, unpairing, or a factory reset does not
  remove it.
- The personal sdkconfig fragment is loaded after the tracked overlays during
  build preparation. It is not secret, so it has no owner or mode check. A
  changed or removed fragment does not repair a value already kept in a build
  directory's generated `sdkconfig`; delete that file after changing it.
- The built-in avatar clip pack is unbound from any stored avatar identity. It
  keeps playing its clips after a daily avatar update until the pack and
  firmware are rebuilt. Mosaico has no runtime pack installation path.
- The helper filename, function names, and `LAMBDA_DRIVER_FRAGMENT` keep their
  current names. Renaming them would touch more upstream lines and break
  existing local configuration.

## Follow-up

- Deepen the helper interface behind one explicit personal-build entry point
  instead of the current sourced functions and shared globals.
- Give the personal sdkconfig fragment the same validation and stale-value
  repair as the Azure key fragment, so changing or removing it updates a kept
  build directory's generated `sdkconfig`.
