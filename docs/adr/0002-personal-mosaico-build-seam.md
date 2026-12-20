# Personal Mosaico build seam

A Mosaico build needs settings and files that belong to one machine: the
Azure Speech key from ADR 0001 and paths such as the avatar clip pack. Those
values cannot be committed, and upstream `tools/muse/board.sh` only needs one
hook to load them. The fork keeps that work in the **Personal build module**
beside `board.sh`. The module owns the tracked personal overlay, an optional
**Personal sdkconfig fragment**, the Azure key fragment, and output masking.
Keeping the module beside the caller makes its ownership clear; the hook in
upstream `tools/muse/board.sh` stays within the existing call sites and adds
no new hooks.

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
- **Anchor the module beside the personal overlay under `devices/`.** The
  module would sit beside `sdkconfig.lambda-driver`, but it is build tooling and
  its only caller is `board.sh`; `devices/` holds board data and docs. Keeping
  it beside the caller puts the build seam where its changes happen.

## Interface

The module exposes a phase entry and a streaming mask entry. The phase entry
takes the phase name and the build context that phase needs: the build
directory, project root, current defaults, and caller directory. Call order
and state live inside the module. It owns the fragment paths, validation
results, recorded symbol names, and temporary mask files instead of sharing
the caller's globals.

- `preflight` resolves the fragment paths from the caller directory, rejects a
  semicolon, treats a missing personal fragment as disabled, and validates the
  Azure key owner and mode 600. Any failure stops the build before `idf.py`
  runs.
- `overlay` checks for the tracked personal overlay. When it exists, this
  selects the `-lambda` build directory and appends the overlay to defaults.
  On the base Personal Mosaico build (no profile-changing extras; `MUSE_CJK`
  allowed), it also appends the upstream apps overlay before the personal
  overlay and the apps-only static-buffers overlay after it, without requiring
  `MUSE_APPS=1`; an existing apps overlay is not duplicated. See
  [ADR 0004](0004-default-webassembly-apps-personal-mosaico.md).
- `prepare` appends the **Personal sdkconfig fragment** and then the Azure key
  fragment to defaults and prints their source lines. It also repairs stale
  values and writes the current fragment state.
- `cleanup` removes the temporary mask files and is safe to call more than
  once.

The mask entry stays a filter over the build command's output. It masks SDK
tokens and the Azure key value, including an old key read from the temporary
file when the key fragment has disappeared.

The module keeps its filename and the `LAMBDA_DRIVER_FRAGMENT` and
`LAMBDA_TTS_KEY_FRAGMENT` override names. The old exported function names are
removed without compatibility aliases, so the caller and module have one
interface.

## Personal sdkconfig fragment lifecycle

The **Personal sdkconfig fragment** is not secret. It gets path normalization
from the caller directory, semicolon rejection, a missing-file disable, and
existence checks only. It has no owner or mode restrictions.

Only Kconfig symbol names from assignment lines in the current fragment
count. Blank lines, comments, and non-assignment text are ignored. The module
reads symbol names recorded by the previous build from a private state file
in the build directory and combines them with the current fragment's symbols.
Before configure runs, it drops those symbols and any preceding `# default:`
marker from a kept generated `sdkconfig`, while preserving unrelated settings
and comments. This reapplies current defaults for both changed values and
removed keys. The module can share the removal step with the Azure key repair,
whose behavior stays unchanged.

After the repair, the module writes the current fragment's deduplicated symbol
names to the state file. If the fragment contributes no symbols, it removes
the state file. The state records symbol names only, never values or secrets,
so it is safe inside the ignored build directory.

A build directory with no state file cannot know the symbols of a fragment
that was removed before the state file existed. Current fragment symbols still
apply on that first run. To close this first-run gap for an old build
directory, delete its generated `sdkconfig` once or start from a clean build
directory. After the first run, the recorded symbol list handles later changes
and removals. The same clean-build step applies to the default apps and
apps-only static-buffers overlays first added by
[ADR 0004](0004-default-webassembly-apps-personal-mosaico.md).

## Consequences

- Mosaico builds the built-in avatar only. Avatar sync, avatar clip playback,
  and `CONFIG_MUSE_STATIC_BUFFERS_IN_PSRAM` are off in the personal overlay.
  The base apps-enabled Personal Mosaico build gets static buffers from the
  separate apps-only overlay ([ADR 0004](0004-default-webassembly-apps-personal-mosaico.md)).
  Playback required a Mosaico-specific 40 KiB motion SRAM floor and left
  limited internal DMA headroom with extra PSRAM, CPU, and power costs. See
  [Mosaico animated avatar clips: memory findings](../research/mosaico-avatar-animations.md).
- The **Personal build module** enables WebAssembly apps by default only for
  the base Personal Mosaico build, loading the upstream apps overlay and the
  apps-only static-buffers overlay; non-base variants stay apps-off unless
  `MUSE_APPS=1` is explicit. Old build directories need their generated
  `sdkconfig` deleted once so the new defaults apply.
- The **Personal sdkconfig fragment** remains the place for machine-local
  settings outside git. `LAMBDA_DRIVER_FRAGMENT` names another file; an empty
  value disables it. The avatar clip pack path is commented out there for now;
  if clips are re-enabled, the pack stays outside the repository and is
  embedded in firmware, so a **Built-in avatar clip pack** remains after
  clearing the avatar, unpairing, or a factory reset.
- Changing or removing settings in the **Personal sdkconfig fragment** updates
  a kept build directory's generated `sdkconfig` on the next build, with the
  first-run gap described above.
