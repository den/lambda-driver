# Cantonese (zh-HK / yue) TTS for Muse voice-note replies

Research date: 2026-12-18. All URLs below were accessed on that date unless noted. This
file is a research note, not a decision or an implementation.

**Method and caveats.** Facts and prices come from vendor documentation, pricing pages,
official APIs, and official open-source repositories/model cards. I did not rely on
third-party blogs. Two primary pages were not directly readable: `platform.openai.com`
returned a fetch error and `developers.openai.com` returned HTTP 403 to direct requests,
so OpenAI facts come from search-index snippets of the official pages (marked
"search-index only"). The Azure pricing page is JS-rendered and showed `$-` placeholders;
I used Microsoft's public Retail Prices API and Azure documentation instead. Prices change;
re-check before buying. CNY amounts are converted at an **illustrative FX assumption of
1 USD = 7.10 CNY** (not a quoted market rate); CNY is shown first.

## 1. Summary

- **Clearly documented Cantonese voices exist at** Microsoft Azure (`zh-HK-HiuMaanNeural`,
  `zh-HK-WanLungNeural`, `zh-HK-HiuGaaiNeural`, plus `yue-CN-XiaoMinNeural` /
  `YunSongNeural`), Google Cloud (`yue-HK-Standard-A..D` and 30 `yue-HK-Chirp3-HD-*` voices),
  Amazon Polly (`Hiujin`, `yue-CN`, Neural), ElevenLabs (`yue`/Cantonese on v3/v4, not listed
  for Multilingual v2), MiniMax (e.g. `Cantonese_GentleLady`,
  `Cantonese_podacast_host_1`), Alibaba Model Studio CosyVoice (e.g. `longjiaxin_v3`,
  `longjiayi_v3`, `longanyue_v3`), Tencent Cloud (e.g. `404002` Hong Kong Cantonese female,
  `404001` Guangfu male, `101019` 粤语女声), Volcengine (2.0 voices with 粤语 dialect control;
  legacy `BV026_streaming`, `BV424_streaming`, `BV704_streaming`), and Baidu (大模型音库
  `度小粤` 20100, `度晓芸` 20101). OpenAI's official docs I could reach do **not** document
  a Cantonese voice or per-language guarantee.
- **MP3 is directly available from nearly every cloud vendor** (Azure, Google, Polly,
  ElevenLabs, MiniMax, Alibaba CosyVoice, Tencent, Volcengine 2.0, Baidu, and OpenAI's
  Speech API). Plain synchronous HTTPS endpoints exist for all of them, though some are
  better described as streaming-only for modern models (Volcengine 2.0's documented
  endpoint streams chunked JSON; Alibaba supports non-streaming and SSE).
- **The cheapest fully documented Cantonese options at hobby volumes** are Google's free
  tiers (Standard/WaveNet 4M chars and Chirp 3 HD 1M chars per month), Azure F0 (0.5M neural
  chars/month), Tencent 精品 voice `101019` (0.3 CNY/万 chars PAYG), Alibaba CosyVoice
  v3-flash (1 CNY/万 chars, Chinese chars billed ×2), Baidu 大模型 (4.5 CNY per 1,000
  calls where a call is 120 GBK bytes), and Volcengine 2.0 (3 CNY/万 chars).
- **Self-hosted Cantonese is now credible but not plug-and-play on a tiny CPU box.**
  CosyVoice/CosyVoice2 (including the Cantonese-specific ASLP `Cosyvoice2-Yue` models)
  are Apache-2.0, around 0.5B parameters, and GPU-oriented; GPT-SoVITS explicitly lists
  Cantonese and has CPU/Apple-silicon support, but needs reference audio or fine-tuning.
  Piper and Kokoro officially ship Mandarin Chinese but no Cantonese in their published
  voice lists; Matcha-TTS is an architecture with English pretrained models; F5-TTS and
  IndexTTS do not document Cantonese support.
- **For this firmware**, the dominant cost is engineering plus key management, not
  per-character fees at personal volumes. A provider that returns MP3 bytes over one or
  more ordinary HTTPS requests with a simple auth header fits `muse_tts.h` most directly.
  Tencent (TC3-HMAC-SHA256), Polly (SigV4), and Google (OAuth2 service-account JWT) add
  signing work on the device; self-hosted models generally need a small bridge to wrap
  WAV/streaming inference in an authenticated MP3 HTTP endpoint.

## 2. Candidate capability reference

All access dates 2026-12-18. "Sync HTTPS" means a short-text HTTP request/response is
documented; "streaming" means server-side incremental audio is documented.

| Candidate | Cantonese / zh-HK / yue support | MP3 output | Short-text endpoint and auth | Streaming | Request text limit |
|---|---|---|---|---|---|
| **Microsoft Azure AI Speech** | `zh-HK` standard neural: `zh-HK-HiuMaanNeural` (F), `zh-HK-WanLungNeural` (M), `zh-HK-HiuGaaiNeural` (F); `yue-CN`: `XiaoMinNeural` (F), `YunSongNeural` (M). Also lists `zh-HK-Hiumaan:DragonHDOmniV2Neural`, `Wanlung:DragonHDOmniV2Neural`, multilingual `PerlaCourante:DragonLatestNeural` (some preview/region limits) [S1]. | Yes: `audio-24khz-48kbitrate-mono-mp3`, `audio-24khz-96kbitrate-mono-mp3`, `audio-48khz-96kbitrate-mono-mp3`, etc. [S5] | `POST https://<region>.tts.speech.microsoft.com/cognitiveservices/v1`; SSML body (`Content-Type: application/ssml+xml`); `Ocp-Apim-Subscription-Key` header or `Authorization: Bearer` STS token (10-min lifetime) [S5]. | Yes: formats marked streaming, and REST returns audio as transferred; Speech SDK supports streaming [S5]. | Max 10 minutes audio per request; SSML 50 voice/audio tags; WebSocket message 64 KB [S4]. |
| **Google Cloud Text-to-Speech** | `yue-HK`: `yue-HK-Standard-A`/B/C/D (F/M/F/M) and 30 `yue-HK-Chirp3-HD-*` voices (e.g. `Achernar`, `Charon`, `Kore`, `Puck`, `Zephyr`) [S7]. | Yes: `MP3` encoding (documented as 32 kbps); also `OGG_OPUS`, `LINEAR16` (WAV header) [S11]. | `POST https://texttospeech.googleapis.com/v1/text:synthesize`; JSON; OAuth2 `Authorization: Bearer` with scope `cloud-platform` [S10][S12]. Auth docs describe ADC/service accounts, not an API-key-only REST path [S12]. | REST `synthesize` is synchronous; bidirectional `StreamingSynthesize` supports Chirp 3 HD voices (60 s stream, 10 KB text max) [S10][S14]. | 5,000 bytes per request; 1,000 RPM default (200 RPM Chirp 3) [S9]. |
| **Amazon Polly** | `yue-CN`, `Hiujin` (Female), Neural engine [S15]. | Yes: `OutputFormat=mp3`; valid sample rates include 8000–48000 Hz; also ogg_opus/ogg_vorbis/pcm/mulaw/alaw [S17]. | `POST https://polly.<region>.amazonaws.com/v1/speech`; JSON; AWS SigV4 signing (IAM access key/secret or temporary credentials) required by AWS API (not shown in the API page but standard AWS auth; *auth details not separately fetched*). | Output is an audio stream; `SynthesizeSpeech` returns streaming response body [S17]. | Max 6,000 total chars with max 3,000 billed chars per `SynthesizeSpeech`; 10 min audio [S17][S18]. |
| **OpenAI TTS** | No Cantonese-specific voice or language list found in the official snippets I could retrieve. Guide says `gpt-4o-mini-tts` has 11 built-in voices [S24] (search-index only; direct fetch blocked). Treat Cantonese quality/support as **unverified**. | Yes: Speech API `response_format` supports `mp3` (default), `opus`, `aac`, `flac`, `wav`, `pcm` [S25] search-index only. | Speech API `POST /v1/audio/speech` with JSON text/voice/model and bearer API key per official API reference snippets [S25] (direct fetch blocked). | Official guide shows streaming response usage (`with_streaming_response`) [S24] (search-index only). | `gpt-4o-mini-tts` max 2,000 input tokens [S26]. |
| **ElevenLabs** | Cantonese (`yue`) explicitly listed for v3, v3 Conversational, v4, v4 Turbo; **not** listed for Multilingual v2, Flash v2.5 or Flash v2 [S22][S23]. No named Cantonese voice list verified; any library voice can be used with `language_code` `yue` on supported models. | Yes: `mp3_22050_32`, `mp3_24000_48`, `mp3_44100_*`, etc.; plus opus/PCM/wav/ulaw/alaw [S19]. | `POST https://api.elevenlabs.io/v1/text-to-speech/{voice_id}`; JSON; `xi-api-key` header [S19]. Regional servers: US/EU/India/Singapore [S19]. | Yes: `/v1/text-to-speech/{voice_id}/stream` returns streaming audio [S20]. | 10,000 chars Multilingual v2, 5,000 v3, 40,000 Flash v2.5, 100,000 v4 per model docs [S22]. |
| **MiniMax** | Cantonese voices `Cantonese_GentleLady`, `Cantonese_podacast_host_1`; set `language_boost: "Chinese,Yue"`. Inline Jyutping pronunciation overrides documented [S28]. | Yes: `audio_setting.format` default `mp3`; also pcm/flac/wav/opus/pcmu [S28]. | `POST https://api.minimax.io/v1/t2a_v2`; JSON; Bearer API key; non-streaming returns **hex-encoded** audio in JSON (`output_format: hex` or 24h URL) [S28]. | Yes: `stream: true` returns JSON chunks with hex audio (not raw SSE audio bytes) [S28]. | Text must be < 10,000 chars [S28]. |
| **Alibaba Model Studio / DashScope (CosyVoice)** | `cosyvoice-v3-flash` system voices include `longjiaxin_v3`, `longjiayi_v3`, `longanyue_v3` (Cantonese, Beijing; some also Singapore); `cosyvoice-v2` includes `longanyue`, `longjiayi`, `longtao_v2`; `longanhuan_v3` supports 广东话 via instruction; `cosyvoice-v3.5-*` has no system voices (clones/design only) [S29][S32]. | Yes: `format` default `mp3`; pcm/wav/opus also allowed [S33]. | `POST https://{WorkspaceId}.cn-beijing.maas.aliyuncs.com/api/v1/services/audio/tts/SpeechSynthesizer`; JSON; `Authorization: Bearer <DASHSCOPE_API_KEY>`. Non-streaming returns a JSON URL to download (24 h); SSE streaming with `X-DashScope-SSE: enable` returns base64 chunks [S30][S33]. | Yes: SSE streaming [S33]. | Not stated in fetched API page; content limits not verified. |
| **Tencent Cloud TTS** | 超自然大模型2.0: `404002` 云佳妍（港）港粤 female, `404001` 云阿仁（广）广粤 male, `404000` 云佳妍（广）广粤 female; 精品: `101019` 智彤 粤语 female [S35]. | Yes: `Codec` = `wav` (default), `mp3`, `pcm`; response is base64 audio JSON [S37]. | `POST https://tts.tencentcloudapi.com` with `X-TC-Action: TextToVoice`, `X-TC-Version: 2019-08-23`; JSON; signed `Authorization: TC3-HMAC-SHA256` using SecretId/SecretKey, timestamp must be within 5 minutes [S37][S38]. | Basic `TextToVoice` is synchronous; realtime/streaming endpoints exist separately (not audited here) [S37]. | Basic API: max 150 Chinese chars (or 500 English letters) per request [S37]. |
| **Volcengine (ByteDance / Doubao Voice)** | 2.0 voices (examples: Vivi 2.0 `zh_female_vv_uranus_bigtts`, 小何 2.0, 云舟 2.0, 小天 2.0) list 粤语 among supported dialects; legacy small-model voices `港剧男神` `BV026_streaming`, `广东女仔` `BV424_streaming`, `方言灿灿` `BV704_streaming` [S40][S41]. HTTP 2.0 API uses `explicit_dialect: "yue"` [S43]. | Yes: `format` default `mp3` (24 kHz default, 64 kbps default; `pcm`, `ogg_opus`, `wav` also) [S43]. | `POST https://openspeech.bytedance.com/api/v3/tts/unidirectional`; JSON; headers `X-Api-Key`, `X-Api-Resource-Id: seed-tts-2.0`, `X-Api-Request-Id`; response is line-delimited JSON with base64 audio chunks [S43]. | Yes: HTTP chunked streaming; docs recommend pcm for streaming [S43]. | Per-call text limit not stated in fetched 2.0 API page; legacy small-model billing notes 1,024 bytes (~300 Chinese chars) per call [S39]. |
| **Baidu AI Cloud** | 大模型音库 `度小粤-粤语女声` (per 20100), `度晓芸-粤语女声` (per 20101), both listed 方言 / 中文+英文 [S45]. | Yes: `aue=3` default MP3; also PCM/WAV [S44]. | `POST https://tsn.baidu.com/text2audio` (form body) or GET; `tok` access token plus `cuid`, `ctp`, `lan=zh`; auth token fetched via separate Baidu OAuth flow [S44] (*auth details beyond `tok` not separately fetched*). | Separate 流式文本在线合成 API exists; the short-text API is synchronous [S44]. | Max 1,024 GBK bytes (~512 Chinese chars); recommended ≤120 GBK bytes (~60 Chinese chars) and each 120-byte block is a billed call [S44]. |
| **Self-hosted: Piper** | Official voice list includes `简体中文, China (zh_CN)` Mandarin; **no Cantonese/zh_HK/yue entry** found in VOICES.md [S48]. | Piper emits WAV/raw PCM; MP3 requires transcoding (e.g. ffmpeg/lame). | CLI/Python/HTTP server/API are documented [S48]; auth/rate limits are DIY. | Engine/CLI supports streaming audio generation to stdout; HTTP wrapper requires design [S48]. | N/A (local). |
| **Self-hosted: Kokoro** | v1.0 lists 8 languages/54 voices; Chinese voice set is Mandarin Chinese only; no Cantonese listed [S49]. | WAV via local inference; MP3 requires transcoding [S49]. | Python library only; server/API is DIY [S49]. | DIY. | N/A. |
| **Self-hosted: Matcha-TTS** | Architecture/recipe (MIT); official pretrained models are English (LJSpeech) [S50]. No official Cantonese pretrained model; CosyVoice2 uses Matcha-TTS as a component [S50][S51]. | WAV output in ONNX/Python examples; MP3 requires transcoding [S50]. | DIY. | ONNX CLI writes WAV files; streaming DIY [S50]. | N/A. |
| **Self-hosted: CosyVoice / Fun-CosyVoice3** | Covers 9 languages and 18+ Chinese dialects/accents including Guangdong (Cantonese); CosyVoice2/3 support instruction dialect control [S51]. | Example writes WAV via `torchaudio.save`; MP3 requires transcoding [S51]. | Python/example and Docker runtime (FastAPI/gRPC, vLLM/TensorRT-LLM options) [S51]; auth DIY. | Bi-streaming supported; low latency quoted as ~150 ms [S51]. | N/A. |
| **Self-hosted: ASLP-lab WSYue-TTS / Cosyvoice2-Yue** | Two official Cantonese models: `ASLP-lab/Cosyvoice2-Yue` (base) and `Cosyvoice2-Yue-ZoengJyutGaai` (fine-tuned, higher quality); Apache-2.0; built on CosyVoice2 and requires a reference prompt clip (`inference_instruct2` with prompt "用粤语说这句话") [S52][S53]. | Example writes WAV via `torchaudio.save` [S52][S53]. | Python/CosyVoice runtime only; HTTP/auth DIY [S52][S53]. | Inherits CosyVoice2 streaming capability (not separately verified in this model card). | N/A. |
| **Self-hosted: GPT-SoVITS** | Explicitly supports English, Japanese, Korean, **Cantonese** and Chinese; dataset language code `yue` [S54]. | Output audio written locally (WAV); MP3 requires transcoding. | WebUI, `api.py`/`api_v2.py` and Docker; API server/auth DIY [S54]. | Has streaming API test script in repo [S54]. | N/A. |
| **Self-hosted: F5-TTS** | Official README does not document Cantonese/yue support; only custom inference note. A community comparison repo reports its frontend uses Mandarin pinyin and fails Cantonese (*secondary, not primary*); treat as **not Cantonese-capable without new frontend/training**. | WAV locally. | CLI/Python; auth DIY. | DIY. | N/A. |
| **Self-hosted: IndexTTS** | Latest 2.5 supports Chinese, English, Japanese, Spanish and Arabic; no Cantonese documented [S56]. | WAV locally. | CLI/Python; auth DIY. | DIY. | N/A. |
| **Self-hosted: Fish Speech** | README says S2-Pro covers "about a hundred languages", but no explicit Cantonese mention or test found; **unverified**. License is Fish Audio Community License (not OSI-style) [S57]. | WAV locally. | CLI/API server/Docker; auth DIY. | S2-Pro docs mention production streaming [S57]. | N/A. |

## 3. Billing, free tiers, quotas, and privacy notes

| Candidate | Billing unit and price (primary) | Free tier / minimums | Rate limits / quotas | Privacy, residency, SLA notes relevant to hobby use |
|---|---|---|---|---|
| **Azure Speech** | Text to Speech billed per character [S2][S4]. Retail Prices API (eastus, USD): standard neural `Emb Neural Text to Speech` **$15 / 1M chars**; Neural HD **$22 / 1M chars** [S3]. F0 includes **0.5M neural chars/month** [S2]. | F0 free: 0.5M neural chars/month; F0 limits: 20 transactions/60 s, max 10 min audio/request [S2][S4]. Commitment tiers exist but not relevant at personal scale [S2]. | F0 20 transactions/60 s (not adjustable); S0 default 30 TPS, adjustable up to 1,000 TPS; 10 min audio max [S4]. | Azure Speech stores/processes speech data in the resource region; keys are region-scoped [S6]. Choose nearest region (`eastasia` Hong Kong or `southeastasia` Singapore) for latency/rate 429s; native region recommended for voice capacity [S4][S6]. No SLA reviewed for F0/PAYG; assume best-effort for a hobby device. |
| **Google Cloud TTS** | Per character, including spaces/newlines and SSML tags except `<mark>` [S8]. Standard/WaveNet **$4/1M** (4M free chars/month listed); Chirp 3 HD **$30/1M** (0–1M free chars); Neural2 **$16/1M** (1M free); Studio **$160/1M** (1M free); Gemini-TTS token-priced [S8]. | Listed free usage limits above [S8]. Billing must be enabled [S8]. | 5,000 bytes request; 1,000 RPM default, 200 RPM Chirp3 per project; concurrent streaming sessions 100; quota increases possible [S9]. | Regional endpoints: EU/US multiregion confine data at rest/in-use to EU/USA; Asia-Pacific endpoints include Singapore, Tokyo, Sydney, Mumbai, Seoul (no Hong Kong TTS endpoint listed) [S13]. Auth docs center on OAuth2/ADC/service accounts [S12]. No SLA reviewed; free tier is best-effort. |
| **Amazon Polly** | Per character of speech or speech marks: Standard **$4/1M**, Neural **$16/1M**, Long-form **$100/1M**, Generative **$30/1M** [S16]. | Standard 5M chars/month free; Neural 1M chars/month for first 12 months; Long-form 500k/month first 12 months; Generative 100k/month first 12 months. New AWS customers since 2025-07-15 may instead receive up to $200 Free Tier credits (choose free/paid plan at signup) [S16]. | Neural `SynthesizeSpeech`: 8 TPS, burst 10, up to 18 concurrent; Standard 80 TPS / 80 concurrent [S18]. 3,000 billed chars (6,000 total) per request, 10 min audio [S17][S18]. | AWS region-based service; pick an Asia-Pacific region for latency. IAM can scope keys to Polly-only permissions, but long-lived IAM access keys on the device are a risk. No SLA reviewed; free-tier credits/terms apply. |
| **OpenAI TTS** | `gpt-4o-mini-tts`: **$0.60 / 1M text input tokens + $12 / 1M audio output tokens** [S26] (search-index only). No per-character price from fetched official snippets. | Minimums/free credits not verified (direct pages blocked). | `gpt-4o-mini-tts` max 2,000 input tokens; rate limits not verified. | Data retention/zero-retention terms not verified because official pages could not be fetched. No SLA reviewed. |
| **ElevenLabs** | List prices per 1,000 chars: **$0.08** (v4, v3, Multilingual v2); **$0.04** (v4 Turbo, v3 Conversational, Flash/Turbo); all plans use same list dollar rate; self-serve plans deduct credits at plan-specific rate [S21]. | Free includes 10,000 chars on v4/v3/v2 and 20,000 on Turbo-class; Voice Library voices unavailable via API on Free [S21]. Plans: Free/PAYG; Starter $6/mo (first month $1); Creator $22/mo includes 275k v4 chars; Pro $99; Scale $299; Business $990 [S21]. PAYG credits expire 12 months after purchase [S21]. | Concurrency/rate limits not captured from pricing page; check plan docs. Character limit varies by model (5k v3, 10k v2, 40k Flash, 100k v4) [S22]. | Regional residency servers: US, EU, India, Singapore [S19][S20]. `enable_logging=false` (zero-retention) is enterprise-only; default logging is true [S19]. Enterprise has custom SLA/DPA; self-serve hobby use has no reviewed SLA [S21]. |
| **MiniMax** | T2A: `speech-2.8-hd` **$100/M billable chars**, `speech-2.8-turbo` **$60/M** (legacy `speech-2.6-*`/`speech-02-*` same tiers) [S27]. **Each Chinese character counts as 2 billable characters**; other chars count 1; package points round down per request [S27]. | No free tier documented on pricing page. Audio packages: Starter $5/mo = 100,000 audio points (10 voice slots, RPM 10); Standard $30/300k RPM 50; Pro $99/1.1M RPM 200; etc. HD = 1 point/billable char, Turbo = 0.6 point/char; unused points expire monthly [S27]. | Documented error codes include `1002` rate limit exceeded and `1039` TPM limit exceeded [S28]; PAYG RPM not stated in fetched pricing page. Package RPM listed above [S27]. | Pricing page documents a US-hosted partner endpoint `api-us.minimax.io` for its LLM, and the T2A page refers to a separate US West endpoint (not audited here). Audio data residency/retention not verified; no SLA reviewed. |
| **Alibaba Model Studio (CosyVoice)** | Billed by input characters, output free. **Each Chinese character counts as 2 characters** (TTS pricing rule) [S31]. China (Beijing): `cosyvoice-v3.5-plus` 1.5 CNY/万 chars, `v3.5-flash` 0.8, `v3-plus` 2, `v3-flash` 1, `v2` 2; no resource plans, PAYG only [S31]. Singapore: `v3-plus` 1.9082 CNY/万, `v3-flash` 0.9541 CNY/万 (international scope) [S31]. | Beijing: `v3.5-plus` and `v3.5-flash` have 10,000-char free quota valid 90 days; `v3-plus`, `v3-flash`, `v2` no free quota; other regions no free quota [S31]. | Static/dynamic rate limits per account/model; typical rejections 429 and auto-recover in ~1 min [S34]. TTS-specific RPM not extracted from the long rate-limit page; check console before relying on it. | Beijing/Singapore/Germany (EU) regions for TTS models; data residency depends on chosen workspace/model region [S29]. No SLA reviewed for personal use. |
| **Tencent Cloud TTS** | Per synthesized character; Chinese/letters/digits/punctuation/spaces each count 1 [S36]. 超自然大模型2.0: PAYG **2.5 CNY/万 chars** (prepaid 1M chars 240 CNY, 1-year); 精品: PAYG **0.3 CNY/万 chars** (prepaid min listed 10,000万 = 100M chars for 2,100 CNY, so prepaid impractical for hobby) [S36]. | Claimable free resource packs (3-month validity, one per account): 超自然2.0 20,000 chars; 超自然1.0 20,000 chars; 大模型 100,000 chars; 基础/精品 8,000,000 chars; only for general TTS API, not long-text/podcast [S36]. PAYG is off by default and must be enabled [S36]. | Default concurrency: 超自然 10, 精品 20, 大模型 20 (shared between realtime and streaming; basic separate) [S36][S37]. Basic API max 150 Chinese chars [S37]. | China-region product with CNY billing; regions include Beijing, Chengdu, Chongqing, Guangzhou, Nanjing, Shanghai [S38]. Account access outside mainland China, payment/real-name requirements, and data-residency terms were not verified; treat as mainland processing unless confirmed. No SLA reviewed. |
| **Volcengine (Doubao Voice)** | 2.0: PAYG **3 CNY/万 chars** (1 Chinese char = 1 char); prepaid 100k chars 28 CNY (2.8 CNY/万). 3.0: PAYG 1.5 CNY/万 chars but **1 Chinese char = 2 chars**, so effective 3 CNY/万 Chinese chars; prepaid 200k chars 29.4 CNY [S42]. Legacy small-model billing also exists (5.5 CNY/1,000 calls first tier) [S39]. | 1,000 free calls for 3 months, concurrency 2 [S39]. Default concurrency 10 (2.0/3.0) [S42]. | Default 10 concurrency; concurrency add-on 100 CNY/concurrency/month [S42]. Per-request max text not confirmed for 2.0 API; legacy billing notes ≤1,024 UTF-8 bytes (~300 Chinese chars) per call [S39]. | **Voice licensing uncertainty:** legacy billing page lists non-free voice license 10,000 CNY/year/voice, and the legacy free-voice list (21 voices) contains no Cantonese voice [S39]. The 2.0/3.0 pricing page only lists cloned-voice slot fees (138 CNY/voice) and does not state whether 2.0 Cantonese system voices are free with API usage [S40][S42]. Verify in console before committing. China-region docs/pricing; residency/access outside mainland not verified. |
| **Baidu AI Cloud** | 短文本 online TTS billed per call block of 120 GBK bytes (≤120 bytes = 1 call; each extra 120 bytes = +1 call; ~60 Chinese chars per call) [S44]. 大模型&臻品音库: PAYG **4.5 CNY/1,000 calls** (first tier); prepaid 10k calls 42 CNY (1-year) [S46]. | Free resources page: personal-verified accounts get 50k calls each for 基础/精品 libraries, 10k calls for 臻品, 3 concurrent; it does not explicitly list the 大模型 library, so whether 度小粤 receives a personal free bucket is **unverified** [S47]. PAYG or prepaid packs require paid tier; character-pack minimum 10k calls/42 CNY for 大模型&臻品 [S44][S46]. | Default concurrency 10 for 大模型&臻品; extra concurrency 200 CNY/concurrent/month (annual 2,000 CNY) [S46]. Short-text request max 1,024 GBK bytes, recommended ≤120 bytes [S44]. | China cloud service with CNY billing and Chinese docs; data residency/access terms not verified. No SLA reviewed. |
| **Self-hosted (CosyVoice / CosyVoice2-Yue / GPT-SoVITS)** | No per-character API fee. Apache-2.0 CosyVoice/Cosyvoice2-Yue [S51][S52][S53]; GPT-SoVITS MIT per repo [S54]. Compute/electricity/hardware/ops are the costs (Section 4). | Buy/own hardware. Cloud GPU costs are illustrative only in Section 4. | Your hardware; one request at a time fits this device. | Best privacy: reply text and audio stay on your LAN. Still expose an authenticated HTTPS endpoint to the device if not on the LAN; no vendor SLA. Model licenses: Apache-2.0/MIT are suitable for personal use; Fish Speech has a custom community license, and model weights/datasets may carry their own terms [S57]. |

## 4. Pros, cons, and TCO comparison

### TCO assumptions and formulas

Modeled reply: **100 Chinese characters** and **45 seconds of speech** (midpoint of 30–60 s).
Monthly reply counts **N = 50, 500, 5,000**. Therefore:

- Monthly characters `C = 100 × N` → 5,000 / 50,000 / 500,000.
- Monthly audio hours `H = 45 × N / 3600` → 0.625 / 6.25 / 62.5 hours.
- Vendor cost `M = C × billable_multiplier × unit_price`, before any free allowance.
- CNY→USD uses the illustrative **1 USD = 7.10 CNY** rate.

Approximate marginal API cost per month (USD unless noted; **before** tax/FX fees; using
published list/PAYG prices and free allowances where clearly documented):

| Candidate / configuration | Formula for monthly cost | 50 replies | 500 replies | 5,000 replies | Fixed cost / minimum |
|---|---|---:|---:|---:|---|
| **Azure Speech (standard neural, S0)** | 100N chars × $15/1M | $0.08 ($0 on F0) | $0.75 ($0 on F0) | $7.50 (**$0 on F0** up to 0.5M chars) | F0 free 0.5M chars/mo, 20 tx/60 s [S1][S2][S3][S4] |
| **Google Cloud (Standard yue-HK)** | 100N × $4/1M | $0.02 ($0 free) | $0.20 ($0 free) | $2.00 ($0 free) | 4M chars/mo free listed [S8] |
| **Google Cloud (Chirp 3 HD yue-HK)** | 100N × $30/1M | $0.15 ($0 free) | $1.50 ($0 free) | $15.00 ($0 free) | 1M chars/mo free listed [S8] |
| **Amazon Polly (Hiujin, Neural)** | 100N × $16/1M | $0.08 ($0 first 12 mo) | $0.80 ($0 first 12 mo) | $8.00 ($0 first 12 mo) | 1M neural chars/mo first 12 mo [S16]; new accounts may get $200 credits instead [S16] |
| **ElevenLabs (v4/v3, list price)** | 100N × $80/1M | $0.40 | $4.00 | $40.00 | Plans from $6/mo Starter ($22 Creator includes 275k v4 chars); free 10k chars [S21] |
| **ElevenLabs (v4 Turbo / Flash list price)** | 100N × $40/1M | $0.20 | $2.00 | $20.00 | Same plan structure; free 20k Turbo chars [S21] |
| **MiniMax (speech-2.8-hd, PAYG)** | 200N billable × $100/1M | $1.00 | $10.00 | $100.00 | No free tier documented; Audio Package Starter $5/mo = 100k pts ≈ 500 HD replies/mo at 200 pts each, RPM 10 [S27] |
| **MiniMax (speech-2.8-turbo, PAYG)** | 200N × $60/1M | $0.60 | $6.00 | $60.00 | Turbo package: 120 pts/reply (200×0.6), Starter $5/mo ≈ 833 replies/mo [S27] |
| **Alibaba CosyVoice v3-flash (Beijing)** | 200N × 1 CNY/万 | CNY 1.00 (~$0.14) | CNY 10.00 (~$1.41) | CNY 100.00 (~$14.08) | No free quota for v3-flash; PAYG only [S31] |
| **Alibaba CosyVoice v3.5-flash (Beijing)** | 200N × 0.8 CNY/万 | CNY 0.80 (~$0.11) | CNY 8.00 (~$1.13) | CNY 80.00 (~$11.27) | 10k-char (5k Chinese chars) free quota for 90 days; clone/design voices only [S31][S32] |
| **Tencent 超自然2.0 港粤 (`404002`)** | 100N × 2.5 CNY/万 | CNY 1.25 (~$0.18) | CNY 12.50 (~$1.76) | CNY 125.00 (~$17.61) | Free 20k chars/3 mo; prepaid pack minimum 1M chars CNY 240 (1 yr) [S36] |
| **Tencent 精品 粤语 (`101019`)** | 100N × 0.3 CNY/万 | CNY 0.15 (~$0.02) | CNY 1.50 (~$0.21) | CNY 15.00 (~$2.11) | Free 8M chars/3 mo; prepaid minimum impractical (100M chars, CNY 2,100) [S36] |
| **Volcengine 2.0 (PAYG)** | 100N × 3 CNY/万 | CNY 1.50 (~$0.21) | CNY 15.00 (~$2.11) | CNY 150.00 (~$21.13) | Free 1,000 calls/3 mo; prepaid 100k chars CNY 28; **possible voice license check** [S39][S42] |
| **Baidu 大模型库 (`度小粤`, 2 calls/reply)** | 2N calls × CNY 4.5/1,000 | CNY 0.45 (~$0.06) | CNY 4.50 (~$0.63) | CNY 45.00 (~$6.34) | Prepaid 10k calls CNY 42 (1 yr); free bucket for 大模型 unverified [S44][S46][S47] |
| **OpenAI gpt-4o-mini-tts** | (text_tokens×$0.60 + audio_tokens×$12)/1M | Not computable reliably | Not computable reliably | Not computable reliably | Official audio-token-per-second conversion and Cantonese support not verified from fetched sources [S24][S25][S26] |
| **Self-host (existing homelab machine)** | $0 API; electricity + ops | $0–~$2 elec. (45s×50 ≈ 37.5 min audio) | $0–~$4 elec. | $0–~$16 elec. | One-time hardware $200–$800 if not owned; setup 20–60 h; maintenance 1–4 h/mo (illustrative assumptions, not vendor quotes) |
| **Self-host (cloud GPU VM 24/7)** | hourly GPU rate × 730 h | ~$220–$720/mo | ~$220–$720/mo | ~$220–$720/mo | Illustrative range for $0.30–$1.00/h GPU; cold start makes on-demand impractical for 45s replies. Not a primary quote. |

**Electricity formula:** `kWh/mo = watts × 730 / 1000`; at $0.15/kWh, a 30 W box costs
about $3.29/mo and a 150 W GPU box about $16.43/mo. A CPU-only GPT-SoVITS run on Apple
silicon is quoted by its repo at RTF 0.526 on M4 CPU (versus 0.028 on RTX 4060 Ti), so 45 s
of speech is roughly 24 s of CPU inference; 5,000 replies would be ~33 CPU-hours/month
[S54]. CosyVoice2-Yue is a 0.5B model with GPU-oriented runtime docs, so a small CPU VM is
not a realistic low-latency target without experimental optimization [S51][S52][S53].

**Engineering and security effort (not included above):** every cloud option needs a new
Kconfig-gated `lambda_*` component doing HTTPS/TLS, JSON/SSML construction, MP3 ring
buffering in PSRAM, cancellation, and certificate checks. Added effort by auth model:
simple header/token APIs (Azure key, ElevenLabs `xi-api-key`, MiniMax/Alibaba Bearer,
Volcengine `X-Api-Key`, Baidu token) are easier; AWS SigV4, Tencent TC3-HMAC-SHA256, and
Google service-account OAuth2 JWT add signing and time-sync work and are usually better
behind a small LAN/VM proxy. Key management also has a cost: the firmware currently has
no flash encryption and a public development signing key, so any long-lived cloud key
stored on the device should be treated as extractable; a proxy that holds the real key and
issues a revocable, rate-limited device token is the safer pattern.

### Pros/cons

| Candidate | Strengths for this use case | Weaknesses / risks |
|---|---|---|
| **Azure Speech** | Multiple GA zh-HK voices and yue-CN voices; MP3 directly in response; simple key header or 10-min bearer token; F0 free 0.5M chars/mo covers all modeled volumes; region `eastasia`/`southeastasia` for low latency. | F0 only 20 requests/60 s; 10-min cap; regional voice capacity can cause 429s; HD/Dragon prices and preview status need checking. |
| **Google Cloud TTS** | 34 yue-HK voices including 30 Chirp 3 HD; MP3 32 kbps is ideal for small ESP32 bandwidth; generous free tiers; bidirectional streaming for Chirp 3. | Service-account/OAuth2 signing is heavy on a microcontroller; 32 kbps MP3 only for MP3 (fine); no HK endpoint; Chirp 3 free tier 1M chars/mo must be confirmed in billing. |
| **Amazon Polly** | One documented Cantonese neural voice (`Hiujin`); direct MP3; 1M neural free chars first 12 months; IAM can scope permissions. | Only one Cantonese voice, female; SigV4 on device; 8 TPS neural; free tier changed for new accounts in 2025. |
| **ElevenLabs** | Most expressive candidates; explicit `yue` on v3/v4; direct MP3 and streaming; regional residency endpoints; simple API key. | Most expensive per character among clouds; Multilingual v2/Flash do not list Cantonese; no named Cantonese voice (must audition); default logging on unless enterprise zero-retention; subscription/credit complexity. |
| **MiniMax** | Explicit Cantonese system voices and Jyutping overrides; MP3; streaming; packages can be cheaper than PAYG at ~500+ replies/mo. | Hex-encoded JSON audio adds decode/parse work; video/LLM-first pricing page; Chinese char billed ×2; PAYG RPM not clearly documented; no free tier. |
| **Alibaba Model Studio (CosyVoice)** | Multiple Cantonese voices; MP3; simple Bearer key; very low CNY prices at all volumes; SSE streaming or URL workflow; EU/Singapore options. | Beijing vs Singapore model/voice availability differs; `v3-flash` has no free quota; Chinese char ×2; non-streaming requires a second HTTPS fetch of returned URL; text limit/rate-limit details not in fetched page; mainland account considerations. |
| **Tencent Cloud TTS** | Dedicated Hong Kong Cantonese female (`404002`) plus 精品 `101019`; very cheap 精品 PAYG; MP3; familiar China-region service. | TC3-HMAC-SHA256 signing + 5-min clock skew; 150-Chinese-char limit per basic request; free packs expire in 3 months; mainland account/access/residency uncertainty; prepaid minimums large. |
| **Volcengine** | Strong Doubao 2.0 voices with Cantonese dialect control; MP3; 1,000 free calls/3 mo; simple `X-Api-Key` header. | Legacy non-free voice license (10,000 CNY/yr) creates uncertainty for 2.0 Cantonese voices; streaming response is line-delimited JSON base64; China-region account/access; 3.0 counts Chinese char ×2. |
| **Baidu** | Explicit Cantonese voices; simple HTTP form/GET; MP3; low cost; long-standing Chinese TTS. | 120-GBK-byte billing blocks (2 calls per 100 Chinese chars); token OAuth + `cuid` device ID; free 大模型 bucket unclear; mainland account/access. |
| **OpenAI TTS** | Simple speech API, MP3, streaming, 11 voices. | Cantonese support not documented in official sources I could fetch; token pricing conversion unclear; official pages inaccessible to direct fetch. Not a Cantonese-first choice. |
| **Self-hosted CosyVoice2-Yue / CosyVoice3** | Best privacy; strong Cantonese-specific open weights (WSYue models); streaming support; Apache-2.0. | GPU-class compute; needs reference prompt audio for zero-shot; WAV→MP3 bridge/transcode; ops, updates, TLS, auth, monitoring; no SLA. |
| **Self-hosted GPT-SoVITS** | Explicit Cantonese support, few-shot cloning, CPU/Apple-silicon feasible, MIT. | Needs reference clip or fine-tuning; WAV output; web/API wrapper is not a hardened production service; quality varies with reference audio. |
| **On-device/small models (Piper/Kokoro/Matcha/F5/IndexTTS/Fish)** | Small/fast where Cantonese exists at all. | Official pretrained Cantonese support is absent or unverified for Piper, Kokoro, Matcha, F5, IndexTTS; Fish license/coverage unverified. Not recommended without a Cantonese model/training effort. |

## 5. Implications for this repo (`muse_tts.h`)

`muse_tts.h` says the session calls `start()` with the reply text, reads **MP3 bytes**
through `read()` as they arrive, plays them through the existing decoder/speaker path,
and calls `cancel()` when a turn ends or is interrupted. Every provider callback runs on
the session task and must not block; the provider fetches on its own task and buffers
bytes in PSRAM. One request is active at a time, and bytes from an invalidated request
must never be returned.

Consequences:

1. **MP3 must be a real incremental MP3 stream** (or a complete MP3 body delivered fast
   enough that decoding starts once enough frames arrive). Several APIs return JSON or
   base64/hex instead of raw audio, or return a URL to a second request (Alibaba
   non-streaming, MiniMax non-streaming, Tencent base64 JSON, Volcengine chunked JSON,
   Baidu form response is raw MP3 body so fine). Those require a small decode step in the
   provider task, which is manageable, but add buffering and failure paths.
2. **WAV-only self-hosted models need transcoding.** CosyVoice/WSYue/GPT-SoVITS examples
   write WAV. Either run a local bridge that transcodes to MP3 (recommended) or extend the
   provider path to accept WAV, which changes the hook contract and decoder assumptions.
3. **Latency and streaming matter.** A synchronous cloud request can take a few seconds
   before the first byte; streaming endpoints (ElevenLabs `/stream`, Google bidirectional
   Chirp 3, MiniMax streaming, Alibaba SSE, Volcengine chunked, Azure streaming formats)
   let playback start earlier, but the provider must parse chunks or base64 without
   blocking the session task. A simple complete-body HTTPS fetch is the lowest-risk first
   implementation.
4. **Cancellation must abort the HTTP transfer and discard stale bytes.** On non-streaming
   providers the vendor may still bill the full synthesis even if the device disconnects;
   on self-hosted servers, canceling the client socket may not stop GPU generation unless
   the bridge implements a cancel request. Design a generation ID/generation counter so
   late bytes from an old request are dropped, as the header requires.
5. **Text length and chunking.** Tencent basic TTS caps at 150 Chinese chars, Baidu
   recommends ≤60 Chinese chars per call (1,024 GBK bytes max per request), and Google
   caps at 5,000 bytes; most replies of ~100 chars fit except Baidu's recommended block
   (it still works but is billed as 2 calls) and longer replies need client-side splitting
   with concatenated MP3 frames or sequential playback. Azure/Polly/Google/ElevenLabs/MiniMax
   handle 100-char replies comfortably within one request.
6. **Keys.** Cloud keys belong outside git and should not be printed in logs. A
   Kconfig-gated `lambda_tts` component should take the endpoint/key from an overlay or
   runtime config; prefer a local proxy or a restricted/revocable key where possible.
   ESP-IDF trusts common public root CAs, which covers these HTTPS hosts, but verify each
   host's chain and allow only that host if possible.
7. **SLA/availability.** No reviewed vendor offers a hobby-grade uptime guarantee; if the
   provider fails, `start()` returning false or failing before audio arrives falls back to
   silent captions, which is the right degraded behavior.

### Fit-and-recommendation matrix (not a single winner)

| Scenario | Best-fit candidates | Why / bridge needed? |
|---|---|---|
| **Lowest implementation effort, direct HTTPS MP3** | **Azure Speech** (key header, MP3 response, F0 free), **ElevenLabs** (MP3 response, API key, explicit `yue` on v3/v4), **MiniMax** (explicit Cantonese voices, but JSON hex decode) | Azure needs SSML request and region host; ElevenLabs needs voice ID and model choice; MiniMax needs JSON/hex decode and language_boost. All need an HTTPS client and PSRAM ring buffer, no bridge for raw body providers. |
| **Lowest marginal TCO at tiny volume (≤500 replies/mo)** | **Google Cloud Standard/Chirp 3** (free tiers), **Azure F0** (0.5M chars/mo free), **Tencent 精品 `101019`** (very low CNY, free 8M chars/3 mo), **Baidu/Volcengine/Alibaba** (low CNY PAYG) | Google needs OAuth/proxy; Azure F0 is easiest free direct path if 20 tx/60 s is enough; Tencent needs TC3 signing; China vendors need account/access verification. |
| **Best Cantonese voice-quality candidates to audition** | **ElevenLabs v4/v3 `yue`**, **Azure zh-HK DragonHD/Omni preview + HiuMaan/WanLung/HiuGaai**, **Google yue-HK-Chirp3-HD**, **Alibaba CosyVoice `longjiaxin_v3`/`longjiayi_v3`/`longanyue_v3`**, **MiniMax Cantonese voices**, **Volcengine 2.0 Cantonese**, **Tencent 港粤 404002**, **self-hosted ASLP Cosyvoice2-Yue-ZoengJyutGaai** | Quality cannot be judged from docs; run the same Cantonese test script (numbers, code-switching, 哋/嘅/咗/喺/冇/嚟, names) through each and score naturalness/pronunciation. Preview/HD voices may need region enablement. |
| **Best self-hosted privacy option** | **ASLP-lab Cosyvoice2-Yue / Cosyvoice2-Yue-ZoengJyutGaai** (Apache-2.0, Cantonese-specific) or **GPT-SoVITS** (MIT, CPU-friendly, reference-clip cloning) behind a local HTTPS bridge | Cosyvoice2-Yue needs GPU for good latency and reference audio; GPT-SoVITS is easier on CPU/Apple silicon. The bridge terminates TLS/auth, runs inference, transcodes WAV→MP3, and enforces cancellation. |
| **Lowest key-exposure risk on device** | Any provider behind a **home/LAN HTTPS proxy**; if no proxy, **Azure STS short-lived bearer tokens** or **Baidu short-lived access token** are better than embedding long-lived SecretKeys | A proxy keeps the vendor key off the gadget and allows revocation/rate limits; direct device tokens remain extractable without flash encryption. |

### Concrete audition steps

1. Create a fixed Cantonese test set: 5–10 replies of ~100 Chinese characters covering
   colloquial particles (哋, 嘅, 咗, 喺, 冇, 嚟), Hong Kong place/person names, mixed
   English/Chinese, numbers/dates, and a 30–60 s monologue; include one code-switch and
   one proper-noun sentence.
2. For each candidate, synthesize the same set with its **zh-HK/yue** locale/voice:
   Azure `zh-HK-HiuMaanNeural`, `WanLungNeural`, `HiuGaaiNeural` (and preview HD if
   available in-region); Google `yue-HK-Chirp3-HD-Kore`/`Charon` and `yue-HK-Standard-A/B/C/D`;
   Polly `Hiujin` (neural); ElevenLabs v4/v3 with `language_code="yue"` using 2–3 voices;
   MiniMax `Cantonese_GentleLady`, `Cantonese_podacast_host_1` with
   `language_boost="Chinese,Yue"`; Alibaba `longjiaxin_v3`, `longjiayi_v3`, `longanyue_v3`;
   Tencent `404002` (港粤) and `101019`; Volcengine 2.0 Vivi/小何/云舟/小天 with
   `explicit_dialect="yue"`; Baidu `度小粤` (20100), `度晓芸` (20101); self-hosted
   ASLP `Cosyvoice2-Yue-ZoengJyutGaai` and GPT-SoVITS with a Cantonese reference clip.
3. Measure and record: first-byte latency and total generation time; MP3 bitrate/sample
   rate; total response bytes (per 100-char reply); pronunciation errors on the fixed
   script; code-switch handling; whether output has clicks/truncation; and API response
   shape (raw MP3 vs JSON/hex/URL).
4. Test failure/cancel behavior: cancel mid-generation, verify stale bytes are discarded,
   confirm cache/connection reuse doesn't break auth, and check fallback to silent captions.
5. For the top 2–3, verify actual billing in a sandbox (especially Chinese-character ×2
   rules, Tencent/Volcengine voice licensing, Google/Polly free tiers, and FX/card fees)
   and confirm the account can be used from the device's network region.
6. Only then implement a Kconfig-gated `lambda_tts` provider with a small `lambda_tts_transport`
   abstraction (HTTPS + JSON/MP3 decode), a PSRAM ring buffer, and a proxy option for keys.

## 6. Open uncertainties / things I could not verify

- **OpenAI** pages returned fetch errors/403; voice names beyond "11 built-in voices",
  Cantonese support, rate limits, retention terms, and audio-token-per-second billing
  conversion are not verified from a directly fetched primary page.
- **Azure** JS pricing page showed placeholders; I verified standard neural $15/1M and HD
  $22/1M for `eastus` via the public Retail Prices API, but did not verify all region
  prices, MAI/DragonHD pricing, or F0 availability in Hong Kong/East Asia. Preview status
  of `zh-HK` DragonHD/Omni voices needs in-region confirmation.
- **Google** free-tier wording "0 to 1 million characters" / "0 to 4 million characters"
  was taken as listed; confirm in billing console. Whether API-key-only auth works for
  Cloud TTS REST was not documented on the auth page (it documents OAuth2/ADC).
- **Volcengine** whether 2.0 Cantonese system voices require a separate annual voice
  license is unresolved; legacy docs list 10,000 CNY/year/voice for non-free voices and
  legacy free voices exclude Cantonese, while the 2.0/3.0 pricing page lists only cloned
  voice slot fees.
- **China-region availability** (Tencent, Alibaba Beijing, Volcengine, Baidu) from an
  international account/hobby use, payment methods, real-name verification, latency from
  Hong Kong, and data-residency/retention terms were not verified. Treat as requiring
  account/region testing.
- **Self-hosted GPU VM prices** and hardware/electricity ranges are illustrative
  assumptions, not primary vendor quotes; GPU cloud pricing changes by provider/region and
  spot availability.
- **No vendor SLA pages/terms** were reviewed in depth for hobby/personal use; assume
  best-effort service and no refund/credit expectations beyond published terms.

## Sources

- [S1] Microsoft Learn, "Language and Voice Support for Azure Speech" (updated 2026-12-17): https://learn.microsoft.com/en-us/azure/ai-services/speech-service/language-support?tabs=tts
- [S2] Microsoft Azure, "Azure Speech in Foundry Tools pricing": https://azure.microsoft.com/en-us/pricing/details/speech/
- [S3] Microsoft Retail Prices API, query filtered to productName `Speech`, eastus, meterName containing `Text to Speech`: https://prices.azure.com/api/retail/prices (queried 2026-12-18)
- [S4] Microsoft Learn, "Quotas and Limits for Azure Speech" (updated 2026-12-15): https://learn.microsoft.com/en-us/azure/ai-services/speech-service/speech-services-quotas-and-limits
- [S5] Microsoft Learn, "Text to speech API reference (REST)" (updated 2026-12-16): https://learn.microsoft.com/en-us/azure/ai-services/speech-service/rest-text-to-speech
- [S6] Microsoft Learn, "Supported regions for Azure Speech" (updated 2026-12-17): https://learn.microsoft.com/en-us/azure/ai-services/speech-service/regions
- [S7] Google Cloud, "All voices and types": https://cloud.google.com/text-to-speech/docs/list-voices-and-types
- [S8] Google Cloud, "Text-to-Speech pricing": https://cloud.google.com/text-to-speech/pricing
- [S9] Google Cloud, "Cloud Text-to-Speech quotas": https://cloud.google.com/text-to-speech/quotas
- [S10] Google Cloud, "Method: text.synthesize": https://cloud.google.com/text-to-speech/docs/reference/rest/v1/text/synthesize
- [S11] Google Cloud, "AudioEncoding": https://cloud.google.com/text-to-speech/docs/reference/rest/Shared.Types/AudioEncoding
- [S12] Google Cloud, "Authenticate to Cloud Text-to-Speech": https://cloud.google.com/text-to-speech/docs/authentication
- [S13] Google Cloud, "Specify a regional endpoint": https://cloud.google.com/text-to-speech/docs/endpoints
- [S14] Google Cloud, "Synthesize speech with bidirectional streaming": https://cloud.google.com/text-to-speech/docs/create-audio-text-streaming
- [S15] AWS, "Available voices" (Amazon Polly): https://docs.aws.amazon.com/polly/latest/dg/voicelist.html
- [S16] AWS, "Amazon Polly Pricing": https://aws.amazon.com/polly/pricing/
- [S17] AWS, "SynthesizeSpeech" API reference: https://docs.aws.amazon.com/polly/latest/dg/API_SynthesizeSpeech.html
- [S18] AWS, "Quotas in Amazon Polly": https://docs.aws.amazon.com/polly/latest/dg/limits.html
- [S19] ElevenLabs Docs, "Create speech": https://elevenlabs.io/docs/api-reference/text-to-speech/convert
- [S20] ElevenLabs Docs, "Stream speech": https://elevenlabs.io/docs/api-reference/text-to-speech/stream
- [S21] ElevenLabs, "ElevenAPI Pricing": https://elevenlabs.io/pricing/api
- [S22] ElevenLabs Docs, "Models": https://elevenlabs.io/docs/models.md
- [S23] ElevenLabs Docs, "What languages do you support?": https://elevenlabs.io/docs/help-center/other/what-languages-do-you-support
- [S24] OpenAI Developers, "Text to speech" guide (direct fetch blocked; snippets via search index): https://developers.openai.com/api/docs/guides/text-to-speech
- [S25] OpenAI Developers, "Speech" API reference (direct fetch blocked; snippets via search index): https://developers.openai.com/api/reference/resources/audio/subresources/speech
- [S26] OpenAI Developers, "GPT-4o mini TTS" model page and pricing (direct fetch blocked; snippets via search index): https://developers.openai.com/api/docs/models/gpt-4o-mini-tts
- [S27] MiniMax, "Pricing Overview": https://platform.minimax.io/docs/pricing/overview
- [S28] MiniMax, "Synchronous Text to Speech" API reference: https://platform.minimax.io/docs/api-reference/speech-t2a-http
- [S29] Alibaba Cloud Model Studio, "Speech synthesis overview": https://help.aliyun.com/en/model-studio/tts-model
- [S30] Alibaba Cloud Model Studio, "Non-real-time speech synthesis": https://help.aliyun.com/en/model-studio/non-realtime-tts-user-guide
- [S31] Alibaba Cloud Model Studio, "Model inference pricing": https://help.aliyun.com/en/model-studio/model-pricing
- [S32] Alibaba Cloud Model Studio, "CosyVoice voice list": https://help.aliyun.com/en/model-studio/cosyvoice-voice-list
- [S33] Alibaba Cloud Model Studio, "CosyVoice HTTP API": https://help.aliyun.com/en/model-studio/cosyvoice-tts-http-api
- [S34] Alibaba Cloud Model Studio, "Rate limiting": https://help.aliyun.com/en/model-studio/rate-limit
- [S35] Tencent Cloud, "语音合成 音色列表": https://cloud.tencent.com/document/product/1073/92668
- [S36] Tencent Cloud, "计费概述（在线版）": https://cloud.tencent.com/document/product/1073/34112
- [S37] Tencent Cloud, "基础语音合成" API: https://cloud.tencent.com/document/product/1073/37995
- [S38] Tencent Cloud, "公共参数": https://cloud.tencent.com/document/product/1073/37989
- [S39] Volcengine, "产品计费" (legacy audio/TTS billing): https://docs.volcengine.com/docs/audio-technology/product-billing
- [S40] Volcengine, "在线音色列表" (Doubao TTS 2.0 etc.): https://www.volcengine.com/docs/6561/1257544
- [S41] Volcengine, "小模型音色列表" (dialect/legacy voices): https://www.volcengine.com/docs/6561/97465
- [S42] Volcengine, "模型价格" (Doubao Seed-TTS 2.0/3.0 pricing): https://www.volcengine.com/docs/6561/1359370
- [S43] Volcengine, "单向流式语音合成(HTTP)" API: https://docs.volcengine.com/docs/doubao-voice/unidirectional-streaming-text-to-speech-http
- [S44] Baidu AI Cloud, "短文本在线合成API": https://cloud.baidu.com/doc/SPEECH/s/mlbxh7xie
- [S45] Baidu AI Cloud, "音色列表": https://cloud.baidu.com/doc/SPEECH/s/Rluv3uq3d
- [S46] Baidu AI Cloud, "语音合成" pricing: https://cloud.baidu.com/doc/SPEECH/s/Ql9misjot
- [S47] Baidu AI Cloud, "免费测试资源": https://cloud.baidu.com/doc/SPEECH/s/Wl9mh4doe
- [S48] OHF-Voice/piper1-gpl, official repo and VOICES.md: https://github.com/OHF-Voice/piper1-gpl and https://github.com/OHF-Voice/piper1-gpl/blob/main/docs/VOICES.md
- [S49] hexgrad/Kokoro-82M, official model card and VOICES.md: https://huggingface.co/hexgrad/Kokoro-82M and https://huggingface.co/hexgrad/Kokoro-82M/blob/main/VOICES.md
- [S50] shivammehta25/Matcha-TTS, official repo: https://github.com/shivammehta25/Matcha-TTS
- [S51] QwenAudio/FunAudioLLM CosyVoice (redirected from FunAudioLLM/CosyVoice), official repo: https://github.com/QwenAudio/CosyVoice (also https://github.com/FunAudioLLM/CosyVoice)
- [S52] ASLP-lab/WSYue-TTS, official model card: https://huggingface.co/ASLP-lab/WSYue-TTS
- [S53] ASLP-lab/Cosyvoice2-Yue, official model card: https://huggingface.co/ASLP-lab/Cosyvoice2-Yue
- [S54] RVC-Boss/GPT-SoVITS, official repo: https://github.com/RVC-Boss/GPT-SoVITS
- [S55] SWivid/F5-TTS, official repo: https://github.com/SWivid/F5-TTS
- [S56] index-tts/index-tts, official repo: https://github.com/index-tts/index-tts
- [S57] fishaudio/fish-speech, official repo: https://github.com/fishaudio/fish-speech
