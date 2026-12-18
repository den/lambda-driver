# lambda-driver

Custom Muse gadget firmware for the Espressif ESP-Mosaico (ESP32-S31), built
on the Muse gadget SDK with a Cantonese voice interaction layer.

## Language

**Voice-note reply**:
A Muse reply to a push-to-talk voice note on the Muse voice session.
_Avoid_: voice reply, chat reply

**Spoken reply**:
A **voice-note reply** whose text is synthesized to speech and played through
the speaker while its captions follow the audio.
_Avoid_: TTS reply, audio reply

**Silent fallback**:
The existing behavior where a **voice-note reply** is shown only as paced
captions with no speech when the TTS provider declines, is unavailable, or
fails before any audio arrives.
_Avoid_: text-only fallback, muted reply

**TTS provider**:
The component that supplies speech audio to the firmware for a
**voice-note reply**.
_Avoid_: speech backend, voice engine

**Voice audition**:
Comparing candidate Cantonese voices by synthesizing the same fixed Cantonese
test set and judging the results before choosing a default voice.
_Avoid_: voice test, sample run

**Avatar clip pack**:
A bounded set of validated H.264 clips (`idle`, `waking`, `working`, and
other named motions) played on the home avatar, stored as a `.mav` pack.
_Avoid_: animation file, avatar video

**Built-in avatar clip pack**:
An **avatar clip pack** embedded in firmware instead of installed on the
device filesystem. It is not bound to a stored avatar identity and plays for
the current personal avatar until firmware is rebuilt with a new pack.
_Avoid_: preview pack

**Personal build module**:
The script sourced beside `tools/muse/board.sh` that owns the personal
Mosaico build seam: the tracked personal overlay, **Personal sdkconfig
fragment**, the Azure key fragment, and output masking, behind one phase entry
and one streaming mask entry.
_Avoid_: personal build helper, local build script

**Personal sdkconfig fragment**:
A file of Kconfig assignments kept outside git and loaded after the tracked
overlays for one machine's settings, such as the avatar clip pack path.
_Avoid_: personal build fragment, local overlay
