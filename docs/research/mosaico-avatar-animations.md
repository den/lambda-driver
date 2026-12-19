# Mosaico animated avatar clips: memory findings

Date: 2026-12-19. This note records measurements and runtime behavior from
trying the optional home-avatar clip playback on the ESP-Mosaico (ESP32-S31).
It is a research note, not a decision record.

## Summary

- Mosaico now uses the built-in avatar only. The avatar sync and clip playback
  options are off in the personal overlay, the built-in clip pack is disabled,
  and the Mosaico 40 KiB motion threshold change was reverted.
- With the existing 48 KiB `MOTION_SRAM_MIN`, the motion worker loaded the
  pack (`coverage: 63`) but published zero frames. It exited through the
  internal-DMA admission path with `failed: false` and retried after 30 s,
  without a log line.
- `CONFIG_MUSE_STATIC_BUFFERS_IN_PSRAM=y` raised free DMA-capable internal RAM
  from about 41 KiB to 54 KiB at boot, but after the avatar loaded and the
  motion task ran there was about 44–47 KiB free, still below 48 KiB.
- A Mosaico-specific 40 KiB `MOTION_SRAM_MIN` with the S3-18-style pre-task
  guard (40 KiB floor + 6 KiB stack + 2 KiB overhead required before starting)
  made playback work. The device decoded 301 frames with no errors.
- The workable configuration left limited internal memory headroom and added
  PSRAM, CPU, and power costs, so Mosaico reverted to the built-in avatar.

## Configuration tested

The experimental build enabled:

```text
CONFIG_MUSE_AVATAR_SYNC=y
CONFIG_MUSE_AVATAR_ANIMATIONS=y
CONFIG_MUSE_AVATAR_ANIMATIONS_PACK="<personal clip pack path>"
CONFIG_MUSE_STATIC_BUFFERS_IN_PSRAM=y
```

The pack path came from the untracked **Personal sdkconfig fragment**, not
from git. The compiled pack was a 597,438-byte unbound **Built-in avatar clip
pack** with all six clips (240 × 240, 16 fps): `idle`, `waking`, `working`,
`making_something`, `waiting_for_subagents`, `milestone_level_up`.

The runtime requires Settings > Avatar > Source > My Muse before playback
starts. `muse_avatar_motion_tick()` ignores Built-in. The pack loaded for any
personal avatar because the built-in pack ignores the stored binding.

## Runtime state behavior learned

- Idle on the home screen loops the `idle` clip.
- Boot plays the non-looping `waking` clip, then returns to idle.
- A push-to-talk voice note pauses decoding while recording and while reply
  audio plays. While waiting for response, the `working` clip is selected only
  when `pose.working > 0`, which comes from a live voice call's WORKING state.
  Ordinary voice notes have `pose.working == 0`, so they stay on idle.
- `making_something`, `waiting_for_subagents`, and `milestone_level_up` are not
  selected by runtime states; only the bench preview selects them.
- `muse_avatar_motion_status()` (`@avatar_motion`) is the diagnostic to read:
  `coverage` shows parsed clips, `running` and `frames` show playback.
  `failed: false`, `errors: 0`, `frames: 0`, `coverage: 63` points to the
  admission path rather than a bad pack or decode error.
- Heartbeat fields are `int=free/largest min=low` and `dma=free/largest` in KiB.
  The admission check uses `heap_caps_get_free_size(MUSE_SIMD_CAPS)` and runs
  after the 6 KiB worker stack is allocated.

## Measurements

| State | `int=free/largest min` | `dma=free/largest` | Result |
| --- | --- | --- | --- |
| Baseline after avatar sync, before static buffers | `66K/30K min=36K` | `41K/30K` | Pack loaded, 0 frames; 48 KiB floor blocked |
| Static buffers enabled, boot | `83K/44K min=56K` | `54K/44K` | Task could start; 48 KiB floor still blocked after task |
| Static buffers enabled, motion task active | `73K/34K min=48K` | `44K/34K` | Still below 48 KiB |
| Static buffers + Mosaico 40 KiB floor + pre-task guard | `73K/34K min=48K` | `44K/34K` | Playback ran: 301 frames, `errors: 0`, `decode_us` 21–56 ms, peak 56 ms |

The host smoke check after successful playback reported `free_internal=75295`
and `min_free_internal=49419`.

## Why it was reverted

- Internal DMA headroom stays tight while the clip runs. The decoder's own hot
  allocations use a 32 KiB internal floor (`H264BSD_HOT_FLOOR`), so the 40 KiB
  guard leaves only a few KiB above the decoder's own floor.
- Mosaico does not have the S3-18 `begin_refresh` parking logic in
  `avatar_sync.c`, so a playing clip could make avatar sync back off under
  pressure instead of being parked first.
- Decoding at 16 fps costs roughly 21–39 ms per frame and up to 56 ms peak on
  core 0, with continuous CPU, power, and heat while idle on screen.
- Moving zero-initialized avatar, audio, caption, and UI statics to PSRAM adds
  about 69 KiB of `.ext_ram.bss` and makes those accesses cache-dependent and
  slower. Audio under a real voice note was not measured in this run.
- `CONFIG_MUSE_STACKS_IN_PSRAM` remained off. Enabling it on Mosaico is known to
  crash-loop the board.

## If revisited

Re-enable the three avatar options and `CONFIG_MUSE_STATIC_BUFFERS_IN_PSRAM`
together, keep the Mosaico-specific 40 KiB floor plus its pre-task guard, and
verify with a real voice note plus reply, Wi-Fi/session traffic, Settings/NVS
writes, `mosaico_smoke.py`, and heartbeat low-water values. Keep the pack path
and pack binary outside git in the Personal sdkconfig fragment and personal
asset directory. Verify Settings > Avatar > Source is My Muse after flashing.
