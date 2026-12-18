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
 * The Muse session task only calls the four non-blocking provider callbacks.
 * A small pool of persistent worker tasks copies each reply text into an SSML
 * request, streams the MP3 response into a bounded PSRAM ring buffer with
 * backpressure, and marks the request DONE or FAILED. A generation counter
 * invalidates older requests on start() and cancel(); workers check it before
 * each transport stage and stale bytes never enter the ring or are returned by
 * read(). A new request runs on another worker while an invalidated request's
 * connect or read finishes, so it is not blocked behind that timeout. */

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
#ifndef LAMBDA_TTS_WORKER_STACK
#define LAMBDA_TTS_WORKER_STACK (32 * 1024)
#endif

/* Two workers let a new utterance start while an invalidated request is still
 * winding down a blocked connect/read. Further starts wait in a single pending
 * slot and replace the newest pending request. */
#define LAMBDA_TTS_WORKERS 2

#define AZURE_KEY CONFIG_LAMBDA_TTS_AZURE_KEY
#define AZURE_REGION CONFIG_LAMBDA_TTS_AZURE_REGION
#define AZURE_VOICE CONFIG_LAMBDA_TTS_AZURE_VOICE

#define SSML_CONTENT_TYPE "application/ssml+xml"
#define MP3_OUTPUT_FORMAT "audio-24khz-48kbitrate-mono-mp3"
#define DEFAULT_SSML_LANG "zh-HK"

/* ---- Ring buffer and request state -------------------------------------- */

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t *s_ring;
static size_t s_ring_cap, s_ring_head, s_ring_tail, s_ring_len;
static uint32_t s_gen, s_pending_gen;
static char *s_pending_text;
static bool s_pending;
static muse_tts_state_t s_state = MUSE_TTS_IDLE;

typedef struct {
    TaskHandle_t task;
    char *text;
    uint32_t gen;
    bool busy;
} tts_worker_t;

static tts_worker_t s_workers[LAMBDA_TTS_WORKERS];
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

/* Invalidates the current request and resets the shared output state. The
 * caller owns (and must free outside the critical section) the returned old
 * pending text. */
static char *invalidate_locked(void)
{
    s_gen++;
    if (s_ring) {
        ring_clear_locked();
    }
    s_state = MUSE_TTS_IDLE;
    char *old_pending = s_pending_text;
    s_pending_text = NULL;
    s_pending = false;
    return old_pending;
}

/* ---- Request construction ------------------------------------------------ */

static bool all_alpha(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
            return false;
        }
    }
    return true;
}

static bool all_digit(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
    }
    return true;
}

/* Derives the SSML xml:lang from an Azure voice name such as
 * zh-HK-WanLungNeural, yue-CN-XiaoMinNeural or zh-CN-liaoning-XiaobeiNeural.
 * The BCP-47 prefix is the language subtag plus the region (or script, plus an
 * optional region): zh-HK, yue-CN, zh-CN, or zh-Hant-HK for a script voice.
 * The voice family name after that is not part of the language tag. Returns
 * false if the name does not start with a valid language/region prefix. */
static bool ssml_lang_from_voice(const char *voice, char out[16])
{
    if (!voice || !voice[0]) {
        return false;
    }
    const char *sub[3];
    size_t len[3];
    int nsub = 0;
    const char *p = voice;
    while (*p && nsub < 3) {
        const char *e = strchr(p, '-');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (!n) {
            return false;
        }
        sub[nsub] = p;
        len[nsub] = n;
        nsub++;
        if (!e) {
            break;
        }
        p = e + 1;
    }
    if (nsub < 2) {
        return false;
    }
    if (!((len[0] == 2 || len[0] == 3) && all_alpha(sub[0], len[0]))) {
        return false;
    }
    bool second_region = (len[1] == 2 && all_alpha(sub[1], len[1])) ||
                         (len[1] == 3 && all_digit(sub[1], len[1]));
    bool second_script = len[1] == 4 && all_alpha(sub[1], len[1]);
    if (!second_region && !second_script) {
        return false;
    }
    int take = 2;
    if (second_script && nsub >= 3) {
        bool third_region = (len[2] == 2 && all_alpha(sub[2], len[2])) ||
                            (len[2] == 3 && all_digit(sub[2], len[2]));
        if (third_region) {
            take = 3;
        }
    }
    size_t total = (size_t)(take - 1);
    for (int i = 0; i < take; i++) {
        total += len[i];
    }
    if (total >= 16) {
        return false;
    }
    size_t at = 0;
    for (int i = 0; i < take; i++) {
        if (i) {
            out[at++] = '-';
        }
        memcpy(out + at, sub[i], len[i]);
        at += len[i];
    }
    out[at] = '\0';
    return true;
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
    if (!ssml_lang_from_voice(voice, lang)) {
        memcpy(lang, DEFAULT_SSML_LANG, sizeof(DEFAULT_SSML_LANG));
    }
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

enum worker_fault {
    FAULT_NONE = 0,
    FAULT_NO_KEY,
    FAULT_CONFIG,
    FAULT_URL,
    FAULT_ALLOC,
    FAULT_BEFORE_AUDIO,
    FAULT_HTTP_STATUS,
    FAULT_EARLY_END,
    FAULT_INCOMPLETE,
    FAULT_NO_AUDIO,
    FAULT_READ,
    FAULT_TIMEOUT,
    FAULT_STALL,
};

static bool worker_cancelled(void *ctx)
{
    uint32_t gen = *(const uint32_t *)ctx;
    return !gen_current(gen);
}

static void worker_process(uint32_t gen, const char *text)
{
    int64_t started_ms = now_ms();
    int64_t total_deadline_ms = started_ms + LAMBDA_TTS_HTTP_TOTAL_TIMEOUT_MS;

    char *ssml = NULL;
    lambda_tts_transport_t *tr = NULL;
    enum worker_fault fault = FAULT_NONE;
    bool stale = false;
    bool ok = false;
    int status = 0;
    int64_t content_length = 0;
    uint32_t cancel_gen = gen;

    if (!AZURE_KEY[0]) {
        fault = FAULT_NO_KEY;
        goto done;
    }
    if (!AZURE_REGION[0] || !AZURE_VOICE[0]) {
        fault = FAULT_CONFIG;
        goto done;
    }

    char url[192];
    int n = snprintf(url, sizeof(url), "https://%s.tts.speech.microsoft.com/cognitiveservices/v1", AZURE_REGION);
    if (n <= 0 || (size_t)n >= sizeof(url)) {
        fault = FAULT_URL;
        goto done;
    }
    size_t ssml_len = 0;
    ssml = build_ssml(text, AZURE_VOICE, &ssml_len);
    if (!ssml) {
        fault = FAULT_ALLOC;
        goto done;
    }
    if (!gen_current(gen)) {
        stale = true;
        goto done;
    }

    lambda_tts_transport_request_t req = {
        .url = url,
        .subscription_key = AZURE_KEY,
        .content_type = SSML_CONTENT_TYPE,
        .output_format = MP3_OUTPUT_FORMAT,
        .body = ssml,
        .body_len = ssml_len,
        .timeout_ms = LAMBDA_TTS_HTTP_CONNECT_TIMEOUT_MS,
        .is_cancelled = worker_cancelled,
        .cancel_ctx = &cancel_gen,
        .status = &status,
        .content_length = &content_length,
    };
    tr = lambda_tts_transport_prepare(&req);
    if (!tr) {
        fault = FAULT_BEFORE_AUDIO;
        goto done;
    }
    if (!gen_current(gen)) {
        stale = true;
        goto done;
    }
    lambda_tts_transport_result_t res = lambda_tts_transport_connect(tr);
    if (res == LAMBDA_TTS_TRANSPORT_CANCELLED || !gen_current(gen)) {
        stale = true;
        goto done;
    }
    if (res != LAMBDA_TTS_TRANSPORT_OK) {
        fault = FAULT_BEFORE_AUDIO;
        goto done;
    }
    if (!gen_current(gen)) {
        stale = true;
        goto done;
    }
    res = lambda_tts_transport_send(tr);
    if (res == LAMBDA_TTS_TRANSPORT_CANCELLED || !gen_current(gen)) {
        stale = true;
        goto done;
    }
    if (res != LAMBDA_TTS_TRANSPORT_OK) {
        fault = FAULT_BEFORE_AUDIO;
        goto done;
    }
    if (!gen_current(gen)) {
        stale = true;
        goto done;
    }
    res = lambda_tts_transport_fetch_headers(tr);
    if (res == LAMBDA_TTS_TRANSPORT_CANCELLED || !gen_current(gen)) {
        stale = true;
        goto done;
    }
    if (res != LAMBDA_TTS_TRANSPORT_OK) {
        fault = FAULT_BEFORE_AUDIO;
        goto done;
    }
    if (status != 200) {
        fault = FAULT_HTTP_STATUS;
        goto done;
    }

    uint8_t buf[1024];
    size_t received = 0;
    int64_t last_rx_ms = now_ms();
    for (;;) {
        if (!gen_current(gen)) {
            stale = true;
            break;
        }
        int64_t now = now_ms();
        if (now - started_ms >= LAMBDA_TTS_HTTP_TOTAL_TIMEOUT_MS) {
            fault = FAULT_TIMEOUT;
            break;
        }
        int64_t stall_left = LAMBDA_TTS_HTTP_STALL_TIMEOUT_MS - (now - last_rx_ms);
        if (stall_left <= 0) {
            fault = FAULT_STALL;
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
                fault = FAULT_TIMEOUT;
                break;
            }
            continue;
        }
        if (r == LAMBDA_TTS_READ_TIMEOUT) {
            continue;
        }
        if (r == 0) {
            if (!lambda_tts_transport_complete(tr)) {
                fault = FAULT_EARLY_END;
                break;
            }
            if (content_length > 0 && (int64_t)received < content_length) {
                fault = FAULT_INCOMPLETE;
                break;
            }
            if (received == 0) {
                fault = FAULT_NO_AUDIO;
                break;
            }
            ok = true;
            break;
        }
        if (!gen_current(gen)) {
            stale = true;
            break;
        }
        fault = FAULT_READ;
        break;
    }

done:
    if (tr) {
        lambda_tts_transport_close(tr);
    }
    heap_caps_free(ssml);
    if (stale) {
        return;
    }
    switch (fault) {
    case FAULT_NONE:
        break;
    case FAULT_NO_KEY:
        break;
    case FAULT_CONFIG:
        ESP_LOGW(TAG, "Azure Speech region or voice is empty; replies stay silent");
        break;
    case FAULT_URL:
        ESP_LOGW(TAG, "Azure Speech endpoint is too long; replies stay silent");
        break;
    case FAULT_ALLOC:
        ESP_LOGW(TAG, "Azure Speech request allocation failed");
        break;
    case FAULT_BEFORE_AUDIO:
        ESP_LOGW(TAG, "Azure Speech request failed before audio");
        break;
    case FAULT_HTTP_STATUS:
        ESP_LOGW(TAG, "Azure Speech returned HTTP %d", status);
        break;
    case FAULT_EARLY_END:
        ESP_LOGW(TAG, "Azure Speech response ended early");
        break;
    case FAULT_INCOMPLETE:
        ESP_LOGW(TAG, "Azure Speech response was incomplete");
        break;
    case FAULT_NO_AUDIO:
        ESP_LOGW(TAG, "Azure Speech returned no audio");
        break;
    case FAULT_READ:
        ESP_LOGW(TAG, "Azure Speech read failed");
        break;
    case FAULT_TIMEOUT:
        ESP_LOGW(TAG, "Azure Speech response timed out");
        break;
    case FAULT_STALL:
        ESP_LOGW(TAG, "Azure Speech response stalled");
        break;
    }
    set_state_if_current(gen, ok ? MUSE_TTS_DONE : MUSE_TTS_FAILED);
}

static void worker_task(void *arg)
{
    tts_worker_t *w = arg;
    for (;;) {
        char *text = NULL;
        uint32_t gen = 0;
        lock_state();
        if (w->text) {
            text = w->text;
            gen = w->gen;
            w->text = NULL;   /* busy stays true while this worker processes it */
        }
        unlock_state();
        if (!text) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }
        worker_process(gen, text);
        heap_caps_free(text);

        char *drop = NULL;
        bool have_next = false;
        lock_state();
        w->busy = false;
        w->gen = 0;
        if (s_pending) {
            if (s_pending_text && s_pending_gen == s_gen) {
                w->text = s_pending_text;
                w->gen = s_pending_gen;
                w->busy = true;
                have_next = true;
            } else {
                drop = s_pending_text;
            }
            s_pending_text = NULL;
            s_pending = false;
        }
        unlock_state();
        if (drop) {
            heap_caps_free(drop);
        }
        if (have_next) {
            continue;
        }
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
    tts_worker_t *wake = NULL;
    lock_state();
    old_pending = invalidate_locked();
    uint32_t gen = s_gen;
    if (usable) {
        int pick = -1;
        for (int i = 0; i < LAMBDA_TTS_WORKERS; i++) {
            if (s_workers[i].task && !s_workers[i].busy) {
                pick = i;
                break;
            }
        }
        if (pick >= 0) {
            s_workers[pick].busy = true;
            s_workers[pick].gen = gen;
            s_workers[pick].text = copy;
            copy = NULL;
            wake = &s_workers[pick];
        } else {
            s_pending = true;
            s_pending_text = copy;
            s_pending_gen = gen;
            copy = NULL;
        }
        s_state = MUSE_TTS_RUNNING;
    }
    unlock_state();

    if (old_pending) {
        heap_caps_free(old_pending);
    }
    if (copy) {
        heap_caps_free(copy);
    }
    if (!usable) {
        return false;
    }
    if (wake) {
        xTaskNotifyGive(wake->task);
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
    old_pending = invalidate_locked();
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
    int created = 0;
    for (int i = 0; i < LAMBDA_TTS_WORKERS; i++) {
        TaskHandle_t task = NULL;
        /* Allocate the worker stacks directly in PSRAM instead of using
         * muse_task_create(). muse_task_create() keeps stacks in internal RAM
         * unless the global CONFIG_MUSE_STACKS_IN_PSRAM option is enabled, and
         * enabling that option moves unrelated Mosaico boot/session tasks to
         * PSRAM and crash-loops the board. Two 32 KB internal stacks starve
         * I2S DMA and the Muse session, so there is no internal-RAM fallback:
         * if PSRAM task creation fails, clean up and leave replies text-only.
         * These workers do TLS/HTTP/crypto and never map flash, which is safe
         * for a PSRAM stack; this also works when a board enables
         * CONFIG_MUSE_STACKS_IN_PSRAM globally. */
        if (xTaskCreatePinnedToCoreWithCaps(worker_task, "lambda_tts", LAMBDA_TTS_WORKER_STACK, &s_workers[i], 5,
                                            &task, tskNO_AFFINITY,
                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
            break;
        }
        lock_state();
        s_workers[i].task = task;
        unlock_state();
        created++;
    }
    if (created < LAMBDA_TTS_WORKERS) {
        ESP_LOGE(TAG, "worker task creation failed: voice-note replies stay silent captions");
        for (int i = 0; i < LAMBDA_TTS_WORKERS; i++) {
            TaskHandle_t task = NULL;
            lock_state();
            task = s_workers[i].task;
            s_workers[i].task = NULL;
            unlock_state();
            if (task) {
                vTaskDeleteWithCaps(task);
            }
        }
        heap_caps_free(s_ring);
        s_ring = NULL;
        s_ring_cap = 0;
        return;
    }
    muse_tts_set_provider(&s_provider);
}
