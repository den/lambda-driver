# Direct HTTPS Azure TTS from the device

We speak **voice-note replies** on the ESP-Mosaico by having the ESP32 call
Microsoft Azure Speech's REST endpoint directly over HTTPS, using a build-time
key fragment kept outside the repository, rather than routing speech through a
home bridge or self-hosted model. This keeps the first implementation
firmware-only and fits the repository's `muse_tts.h` MP3 hook and Azure's free
F0 tier for personal volume, at the cost of a long-lived subscription key
being baked into the device image and extractable from the device.

## Considered Options

- **Home/LAN bridge** holding the key: safer key handling and easier provider
  swaps, but adds an always-on host and another failure point.
- **Self-hosted Cantonese model** (CosyVoice2-Yue or GPT-SoVITS): best privacy
  and no marginal API fee, but GPU/CPU setup, a WAV-to-MP3 bridge, and
  significant operations effort.
- **Other cloud providers**: Google Cloud has generous free tiers but needs
  on-device OAuth service-account signing; Chinese cloud TTS is cheaper but
  needs JSON/hex or signed requests and account/residency checks. Azure has
  the simplest raw-MP3 request with a header key and covers personal volume on
  F0.

## Consequences

- The Azure subscription key lives in `~/.config/lambda-driver/sdkconfig.azure_tts`
  (mode 600), is loaded into builds by `tools/muse/board.sh`, and is masked in
  logs. It is never committed or printed.
- Rotating the provider later means replacing the implementation behind
  `esp32/components/lambda_tts` while keeping the `muse_tts_provider_t`
  contract.
- Because `muse_tts.h` consumes MP3, the provider buffers raw MP3 bytes from
  the HTTP response and falls back to **silent fallback** when the request
  fails before audio arrives.
