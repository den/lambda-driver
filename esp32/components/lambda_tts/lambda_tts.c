/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/* Microsoft Azure Speech provider behind muse_tts_provider_t.
 *
 * The Muse session task only calls the four non-blocking provider
 * callbacks. A dedicated worker task copies the reply text into an SSML
 * request, streams the MP3 response into a bounded PSRAM ring buffer with
 * backpressure, and marks the request DONE or FAILED. A generation counter
 * invalidates older requests on start() and cancel(); stale bytes never enter
 * the ring and are never returned by read(). */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "lambda_tts.h"
#include "lambda_tts_transport.h"
#include "muse_tts.h"

static const char *TAG = "lambda_tts";

#ifndef LAMBDA_TTS_RING_BYTES
#define LAMBDA_TTS_RING_BYTES (32 * 1024)
#endif
#ifndef LAMBDA_TTS_HTTP_TOTAL_TIMEOUT_MS
#define LAMBDA_TTS_HTTP_TOTAL_TIMEOUT_MS 20000
#endif
#ifndef LAMBDA_TTS_HTTP_STALL_TIMEOUT_MS
#define LAMBDA_TTS_HTTP_STALL_TIMEOUT_MS 5000
#endif
#ifndef LAMBDA_TTS_HTTP_CONNECT_TIMEOUT_MS
#define LAMBDA_TTS_HTTP_CONNECT_TIMEOUT_MS 5000
#endif
#ifndef LAMBDA_TTS_HTTP_POLL_MS
#define LAMBDA_TTS_HTTP_POLL_MS 100
#endif

#define AZURE_KEY CONFIG_LAMBDA_TTS_AZURE_KEY
#define AZURE_REGION CONFIG_LAMBDA_TTS_AZURE_REGION
#define AZURE_VOICE CONFIG_LAMBDA_TTS_AZURE_VOICE

#define SSML_CONTENT_TYPE "application/ssml+xml"
#define MP3_OUTPUT_FORMAT "audio-24khz-48kbitrate-mono-mp3"

/* ---- Ring buffer and request state -------------------------------------- */

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t *s_ring;
static size_t s_ring_cap, s_ring_head, s_ring_tail, s_ring_len;
static uint32_t s_gen, s_pending_gen;
static char *s_pending_text;
static bool s_pending;
static muse_tts_state_t s_state = MUSE_TTS_IDLE;
static TaskHandle_t s_worker;
static bool s_registered;

static void lock_state(void) { portENTER_CRITICAL(&s_lock); }
static void unlock_state(void) { portEXIT_CRITICAL(&s_lock); }

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void ring_clear_locked(void)
{
    s_ring_head = s_ring_tail = s_ring_len = 0;
}

static void ring_push_locked(const uint8_t *data, size_t n)
{
    size_t first = s_ring_cap - s_ring_head;
    if (first > n) {
        first = n;
    }
    memcpy(s_ring + s_ring_head, data, first);
    if (n > first) {
        memcpy(s_ring, data + first, n - first);
    }
    s_ring_head = (s_ring_head + n) % s_ring_cap;
    s_ring_len += n;
}

/* Copies all `len` bytes into the ring, waiting while it is full. Stops as
 * soon as the request is invalidated or the total deadline passes. */
enum push_result { PUSH_OK, PUSH_STALE, PUSH_TIMEOUT };

static enum push_result ring_push_wait(uint32_t gen, const uint8_t *data, size_t len,
                                       int64_t total_deadline_ms)
{
    while (len) {
        size_t n = 0;
        lock_state();
        if (s_gen != gen) {
            unlock_state();
            return PUSH_STALE;
        }
        size_t room = s_ring_cap - s_ring_len;
        n = len < room ? len : room;
        if (n) {
            ring_push_locked(data, n);
        }
        unlock_state();
        data += n;
        len -= n;
        if (!len) {
            break;
        }
        if (now_ms() >= total_deadline_ms) {
            return PUSH_TIMEOUT;
        }
        TickType_t ticks = pdMS_TO_TICKS(5);
        vTaskDelay(ticks ? ticks : 1);
    }
    return PUSH_OK;
}

static bool gen_current(uint32_t gen)
{
    lock_state();
    bool ok = s_gen == gen;
    unlock_state();
    return ok;
}

static void set_state_if_current(uint32_t gen, muse_tts_state_t state)
{
    lock_state();
    if (s_gen == gen) {
        s_state = state;
    }
    unlock_state();
}

/* ---- Request construction ------------------------------------------------ */

static void lang_from_voice(const char *voice, char out[16])
{
    const char *first = strchr(voice, '-');
    const char *second = first ? strchr(first + 1, '-') : NULL;
    size_t first_len = first ? (size_t)(first - voice) : 0;
    if (first && second && (first_len == 2 || first_len == 3) &&
        (size_t)(second - first - 1) == 2 && (size_t)(second - voice) < 15) {
        size_t n = (size_t)(second - voice);
        memcpy(out, voice, n);
        out[n] = '\0';
        return;
    }
    strcpy(out, "zh-HK");
}

static void append_escaped(char *out, size_t *at, const char *src)
{
    for (const unsigned char *p = (const unsigned char *)src; *p; p++) {
        const char *rep = NULL;
        switch (*p) {
        case '&': rep = "&amp;"; break;
        case '<': rep = "&lt;"; break;
        case '>': rep = "&gt;"; break;
        case '"': rep = "&quot;"; break;
        case '\'': rep = "&apos;"; break;
        default: break;
        }
        if (rep) {
            size_t n = strlen(rep);
            memcpy(out + *at, rep, n);
            *at += n;
        } else {
            out[(*at)++] = (char)*p;
        }
    }
}

static void append_literal(char *out, size_t *at, const char *literal)
{
    size_t n = strlen(literal);
    memcpy(out + *at, literal, n);
    *at += n;
}

static char *build_ssml(const char *text, const char *voice, size_t *out_len)
{
    /* Worst case: every byte becomes a 6-byte entity. */
    size_t text_len = strlen(text);
    size_t voice_len = strlen(voice);
    size_t cap = text_len * 6 + voice_len * 6 + 256;
    char *out = heap_caps_malloc_prefer(cap, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_DEFAULT);
    if (!out) {
        return NULL;
    }
    char lang[16];
    lang_from_voice(voice, lang);
    size_t at = 0;
    append_literal(out, &at, "<speak version=\"1.0\" xmlns=\"http://www.w3.org/2001/10/synthesis\" xml:lang=\"");
    append_literal(out, &at, lang);
    append_literal(out, &at, "\"><voice name=\"");
    append_escaped(out, &at, voice);
    append_literal(out, &at, "\">");
    append_escaped(out, &at, text);
    append_literal(out, &at, "</voice></speak>");
    out[at] = '\0';
    *out_len = at;
    return out;
}

/* ---- Worker -------------------------------------------------------------- */

static void worker_process(uint32_t gen, const char *text)
{
    int64_t started_ms = now_ms();
    int64_t total_deadline_ms = started_ms + LAMBDA_TTS_HTTP_TOTAL_TIMEOUT_MS;

    if (!AZURE_KEY[0]) {
        set_state_if_current(gen, MUSE_TTS_FAILED);
        return;
    }
    if (!AZURE_REGION[0] || !AZURE_VOICE[0]) {
        ESP_LOGW(TAG, "Azure Speech region or voice is empty; replies stay silent");
        set_state_if_current(gen, MUSE_TTS_FAILED);
        return;
    }

    char url[192];
    int n = snprintf(url, sizeof(url), "https://%s.tts.speech.microsoft.com/cognitiveservices/v1", AZURE_REGION);
    if (n <= 0 || (size_t)n >= sizeof(url)) {
        ESP_LOGW(TAG, "Azure Speech endpoint is too long; replies stay silent");
        set_state_if_current(gen, MUSE_TTS_FAILED);
        return;
    }
    size_t ssml_len = 0;
    char *ssml = build_ssml(text, AZURE_VOICE, &ssml_len);
    if (!ssml) {
        ESP_LOGW(TAG, "Azure Speech request allocation failed");
        set_state_if_current(gen, MUSE_TTS_FAILED);
        return;
    }

    int status = 0;
    int64_t content_length = 0;
    lambda_tts_transport_request_t req = {
        .url = url,
        .subscription_key = AZURE_KEY,
        .content_type = SSML_CONTENT_TYPE,
        .output_format = MP3_OUTPUT_FORMAT,
        .body = ssml,
        .body_len = ssml_len,
        .timeout_ms = LAMBDA_TTS_HTTP_CONNECT_TIMEOUT_MS,
        .status = &status,
        .content_length = &content_length,
    };
    lambda_tts_transport_t *tr = lambda_tts_transport_open(&req);
    if (!tr) {
        ESP_LOGW(TAG, "Azure Speech request failed before audio");
        heap_caps_free(ssml);
        set_state_if_current(gen, MUSE_TTS_FAILED);
        return;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "Azure Speech returned HTTP %d", status);
        lambda_tts_transport_close(tr);
        heap_caps_free(ssml);
        set_state_if_current(gen, MUSE_TTS_FAILED);
        return;
    }

    uint8_t buf[1024];
    size_t received = 0;
    int64_t last_rx_ms = now_ms();
    bool ok = false, stale = false, timed_out = false, stalled = false;
    for (;;) {
        if (!gen_current(gen)) {
            stale = true;
            break;
        }
        int64_t now = now_ms();
        if (now - started_ms >= LAMBDA_TTS_HTTP_TOTAL_TIMEOUT_MS) {
            timed_out = true;
            break;
        }
        int64_t stall_left = LAMBDA_TTS_HTTP_STALL_TIMEOUT_MS - (now - last_rx_ms);
        if (stall_left <= 0) {
            stalled = timed_out = true;
            break;
        }
        int wait_ms = stall_left < LAMBDA_TTS_HTTP_POLL_MS ? (int)stall_left : LAMBDA_TTS_HTTP_POLL_MS;
        if (wait_ms <= 0) {
            wait_ms = 1;
        }
        int r = lambda_tts_transport_read(tr, buf, sizeof(buf), wait_ms);
        if (r > 0) {
            received += (size_t)r;
            last_rx_ms = now_ms();
            enum push_result pr = ring_push_wait(gen, buf, (size_t)r, total_deadline_ms);
            if (pr == PUSH_STALE) {
                stale = true;
                break;
            }
            if (pr == PUSH_TIMEOUT) {
                timed_out = true;
                break;
            }
            continue;
        }
        if (r == LAMBDA_TTS_READ_TIMEOUT) {
            continue;
        }
        if (r == 0) {
            if (!lambda_tts_transport_complete(tr)) {
                ESP_LOGW(TAG, "Azure Speech response ended early");
                break;
            }
            if (content_length > 0 && (int64_t)received < content_length) {
                ESP_LOGW(TAG, "Azure Speech response was incomplete");
                break;
            }
            if (received == 0) {
                ESP_LOGW(TAG, "Azure Speech returned no audio");
                break;
            }
            ok = true;
            break;
        }
        ESP_LOGW(TAG, "Azure Speech read failed");
        break;
    }
    lambda_tts_transport_close(tr);
    heap_caps_free(ssml);
    if (stale) {
        return;
    }
    if (ok) {
        set_state_if_current(gen, MUSE_TTS_DONE);
    } else {
        if (timed_out) {
            ESP_LOGW(TAG, "Azure Speech response %s", stalled ? "stalled" : "timed out");
        }
        set_state_if_current(gen, MUSE_TTS_FAILED);
    }
}

static void worker_task(void *arg)
{
    (void)arg;
    for (;;) {
        char *text = NULL;
        uint32_t gen = 0;
        lock_state();
        if (s_pending) {
            text = s_pending_text;
            gen = s_pending_gen;
            s_pending_text = NULL;
            s_pending = false;
        }
        unlock_state();
        if (!text) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }
        worker_process(gen, text);
        heap_caps_free(text);
    }
}

/* ---- muse_tts_provider_t callbacks -------------------------------------- */

static bool provider_start(const char *text)
{
    bool usable = s_ring && AZURE_KEY[0] && text && text[0];
    char *copy = NULL;
    if (usable) {
        size_t n = strlen(text) + 1;
        copy = heap_caps_malloc_prefer(n, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_DEFAULT);
        if (copy) {
            memcpy(copy, text, n);
        } else {
            usable = false;
        }
    }

    char *old_pending = NULL;
    lock_state();
    s_gen++;
    uint32_t gen = s_gen;
    if (s_ring) {
        ring_clear_locked();
    }
    s_state = MUSE_TTS_IDLE;
    old_pending = s_pending_text;
    s_pending_text = NULL;
    s_pending = false;
    if (usable) {
        s_pending_text = copy;
        s_pending_gen = gen;
        s_pending = true;
        s_state = MUSE_TTS_RUNNING;
    }
    unlock_state();

    if (old_pending) {
        heap_caps_free(old_pending);
    }
    if (!usable) {
        if (copy) {
            heap_caps_free(copy);
        }
        return false;
    }
    if (s_worker) {
        xTaskNotifyGive(s_worker);
    }
    return true;
}

static size_t provider_read(uint8_t *buf, size_t len)
{
    if (!buf || !len || !s_ring) {
        return 0;
    }
    lock_state();
    size_t n = len < s_ring_len ? len : s_ring_len;
    if (n) {
        size_t first = s_ring_cap - s_ring_tail;
        if (first > n) {
            first = n;
        }
        memcpy(buf, s_ring + s_ring_tail, first);
        if (n > first) {
            memcpy(buf + first, s_ring, n - first);
        }
        s_ring_tail = (s_ring_tail + n) % s_ring_cap;
        s_ring_len -= n;
    }
    unlock_state();
    return n;
}

static muse_tts_state_t provider_state(void)
{
    lock_state();
    muse_tts_state_t st = s_state;
    unlock_state();
    return st;
}

static void provider_cancel(void)
{
    char *old_pending = NULL;
    lock_state();
    s_gen++;
    if (s_ring) {
        ring_clear_locked();
    }
    s_state = MUSE_TTS_IDLE;
    old_pending = s_pending_text;
    s_pending_text = NULL;
    s_pending = false;
    unlock_state();
    if (old_pending) {
        heap_caps_free(old_pending);
    }
}

static const muse_tts_provider_t s_provider = {
    .start = provider_start,
    .read = provider_read,
    .state = provider_state,
    .cancel = provider_cancel,
};

void lambda_tts_register(void)
{
    lock_state();
    bool already = s_registered;
    s_registered = true;
    unlock_state();
    if (already) {
        return;
    }
    if (!AZURE_KEY[0]) {
        ESP_LOGW(TAG, "Azure Speech key is not configured: voice-note replies stay silent captions");
    }
    s_ring = heap_caps_malloc_prefer(LAMBDA_TTS_RING_BYTES, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                     MALLOC_CAP_DEFAULT);
    if (!s_ring) {
        ESP_LOGE(TAG, "ring buffer allocation failed: voice-note replies stay silent captions");
        return;
    }
    s_ring_cap = LAMBDA_TTS_RING_BYTES;
    BaseType_t made = xTaskCreateWithCaps(worker_task, "lambda_tts", 32 * 1024, NULL, 5, &s_worker,
                                          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (made != pdPASS) {
        ESP_LOGW(TAG, "PSRAM worker stack failed; using internal RAM");
        made = xTaskCreateWithCaps(worker_task, "lambda_tts", 32 * 1024, NULL, 5, &s_worker,
                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (made != pdPASS) {
        ESP_LOGE(TAG, "worker task creation failed: voice-note replies stay silent captions");
        heap_caps_free(s_ring);
        s_ring = NULL;
        s_ring_cap = 0;
        return;
    }
    muse_tts_set_provider(&s_provider);
}
