# Copyright (c) Meta Platforms, Inc. and affiliates.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""The real lambda_tts provider through muse_tts_provider_t, against a staged
fake HTTP transport behind the component's internal transport seam. No board,
network, credential or persisted state is needed."""

from __future__ import annotations

import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))   # its helpers, also when run from esp32/ as tests.<module>
from host_link import link_flags  # noqa: E402
from host_sanitizers import sanitizer_flags  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
COMP = ROOT / "components" / "lambda_tts"
MUSE = ROOT / "components" / "muse"
KEY = "AZUREtestKEY0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
TEXT = 'Hello & <世界> "quote" \'apos\'\nline2'
EXPECTED_SSML = ('<speak version="1.0" xmlns="http://www.w3.org/2001/10/synthesis" xml:lang="zh-HK">'
                 '<voice name="zh-HK-WanLungNeural">'
                 'Hello &amp; &lt;世界&gt; &quot;quote&quot; &apos;apos&apos;\nline2'
                 '</voice></speak>')
URL = "https://eastasia.tts.speech.microsoft.com/cognitiveservices/v1"
CONTENT_TYPE = "application/ssml+xml"
OUTPUT_FORMAT = "audio-24khz-48kbitrate-mono-mp3"

HARNESS = r'''
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "lambda_tts.h"
#include "lambda_tts_transport.h"
#include "muse_tts.h"

#define TEST_TEXT @TEXT@
#define TEST_KEY @KEY@
#define TEST_VOICE @VOICE@
#define TEST_EXPECTED_SSML @EXPECTED_SSML@
#define TEST_EXPECTED_LANG @EXPECTED_LANG@
#define TEST_URL @URL@
#define TEST_CONTENT_TYPE @CONTENT_TYPE@
#define TEST_OUTPUT_FORMAT @OUTPUT_FORMAT@

/* ---- Test log ------------------------------------------------------------ */
static pthread_mutex_t g_log_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_log[16384];
void test_log(const char *tag, const char *fmt, ...)
{
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= sizeof(line)) n = (int)sizeof(line) - 1;
    pthread_mutex_lock(&g_log_mu);
    size_t have = strlen(g_log);
    if (have + (size_t)n + 2 < sizeof(g_log)) {
        snprintf(g_log + have, sizeof(g_log) - have, "%s: %s\n", tag, line);
    }
    pthread_mutex_unlock(&g_log_mu);
}
static void log_copy(char *out, size_t cap)
{
    pthread_mutex_lock(&g_log_mu);
    snprintf(out, cap, "%s", g_log);
    pthread_mutex_unlock(&g_log_mu);
}

/* ---- Minimal host FreeRTOS ----------------------------------------------- */
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_DEFAULT 4
#define MALLOC_CAP_INTERNAL 8
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t TickType_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdFAIL 0
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define tskNO_AFFINITY 0x7fffffff
struct test_task {
    pthread_t thread;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    unsigned notify;
    void (*fn)(void *);
    void *arg;
};
typedef struct test_task *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);
typedef struct { int unused; } portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED { 0 }
static pthread_mutex_t g_crit_mu = PTHREAD_MUTEX_INITIALIZER;
static __thread struct test_task *t_self;
static void *task_main(void *arg)
{
    struct test_task *t = arg;
    t_self = t;
    t->fn(t->arg);
    return NULL;
}
static BaseType_t spawn_task(TaskFunction_t fn, void *arg, TaskHandle_t *out)
{
    struct test_task *t = calloc(1, sizeof(*t));
    if (!t) return pdFALSE;
    pthread_mutex_init(&t->mu, NULL);
    pthread_cond_init(&t->cv, NULL);
    t->fn = fn;
    t->arg = arg;
    if (pthread_create(&t->thread, NULL, task_main, t) != 0) {
        free(t);
        return pdFALSE;
    }
    pthread_detach(t->thread);
    if (out) *out = t;
    return pdPASS;
}
/* Worker stacks are created through xTaskCreatePinnedToCoreWithCaps directly
 * with PSRAM caps and at least 32 KB, never fall back to internal RAM, and
 * clean up if creation fails. */
static int g_task_creates;
static int g_stack_too_small;
static int g_bad_stack_caps;
static int g_create_attempts;
static int g_fail_create_on;
static int g_deleted_tasks;
static int g_live_tasks;
BaseType_t xTaskCreatePinnedToCoreWithCaps(TaskFunction_t fn, const char *name, uint32_t stack_bytes, void *arg,
                                           UBaseType_t prio, TaskHandle_t *out, BaseType_t core, UBaseType_t caps)
{
    (void)name; (void)prio; (void)core;
    g_create_attempts++;
    if (g_fail_create_on && g_create_attempts == g_fail_create_on) return pdFAIL;
    if ((caps & (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) != (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) ||
        (caps & MALLOC_CAP_INTERNAL)) {
        g_bad_stack_caps = 1;
    }
    g_task_creates++;
    if (stack_bytes < 32 * 1024) g_stack_too_small = 1;
    if (spawn_task(fn, arg, out) != pdPASS) return pdFAIL;
    g_live_tasks++;
    return pdPASS;
}
void vTaskDeleteWithCaps(TaskHandle_t task)
{
    (void)task;
    g_deleted_tasks++;
    if (g_live_tasks > 0) g_live_tasks--;
}
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return t_self; }
void xTaskNotifyGive(TaskHandle_t h)
{
    if (!h) return;
    pthread_mutex_lock(&h->mu);
    h->notify++;
    pthread_cond_broadcast(&h->cv);
    pthread_mutex_unlock(&h->mu);
}
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait)
{
    struct test_task *h = t_self;
    if (!h) return 0;
    pthread_mutex_lock(&h->mu);
    while (!h->notify) {
        if (wait == portMAX_DELAY) pthread_cond_wait(&h->cv, &h->mu);
        else break;
    }
    uint32_t n = h->notify;
    if (n && clear) h->notify = 0;
    pthread_mutex_unlock(&h->mu);
    return n;
}
void vTaskDelay(TickType_t ticks)
{
    if (ticks) usleep((useconds_t)ticks * 1000u);
}
void test_enter_critical(portMUX_TYPE *m) { (void)m; pthread_mutex_lock(&g_crit_mu); }
void test_exit_critical(portMUX_TYPE *m) { (void)m; pthread_mutex_unlock(&g_crit_mu); }
#define portENTER_CRITICAL(m) test_enter_critical(m)
#define portEXIT_CRITICAL(m) test_exit_critical(m)

/* ---- Minimal host ESP-IDF ------------------------------------------------ */
static int g_heap_allocs, g_heap_frees;
void *heap_caps_malloc_prefer(size_t n, size_t nr, ...)
{
    (void)nr;
    void *p = malloc(n);
    if (p) g_heap_allocs++;
    return p;
}
void heap_caps_free(void *p)
{
    if (p) g_heap_frees++;
    free(p);
}
int64_t esp_timer_get_time(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}
static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

/* ---- Staged fake HTTP transport ----------------------------------------- */
enum {
    S_BASIC, S_STATUS_FAIL, S_CONNECT_FAIL, S_AFTER_AUDIO_FAIL, S_STALL, S_TOTAL,
    S_INCOMPLETE, S_CANCEL, S_RESTART, S_BACKPRESSURE, S_NO_KEY, S_LANG,
    S_BLOCKED_RESTART, S_BLOCKED_CANCEL, S_BLOCKED_SEND,
    S_PSRAM_FAIL, S_PSRAM_PARTIAL_FAIL,
};

#define TAGS 3
struct lambda_tts_transport {
    int kind;
    int tag;
    int read_calls;
    bool complete;
    size_t chunk_off;
    size_t chunk_index;
    const lambda_tts_transport_request_t *req;
    int *status;
    int64_t *content_length;
};

static int g_scenario;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static int g_prepares[TAGS], g_connects[TAGS], g_sends[TAGS], g_fetches[TAGS], g_closes[TAGS];
static bool g_headers_sent[TAGS];
static char g_sent_body[TAGS][8192];
static size_t g_sent_body_len[TAGS];
static int g_gate_connect[TAGS], g_gate_read[TAGS], g_gate_send[TAGS];
static int g_waiting_connect[TAGS], g_waiting_read[TAGS], g_waiting_send[TAGS];
static int g_release_connect[TAGS], g_release_read[TAGS], g_release_send[TAGS];
static char g_url[256], g_key[512], g_ctype[64], g_format[64];
static size_t g_body_len;

static const uint8_t *g_chunks[8];
static size_t g_chunk_lens[8];
static int g_chunk_count;
static uint8_t g_bp_data[400];

static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!cap) return;
    snprintf(dst, cap, "%s", src ? src : "");
}
static bool is_cancelled(const lambda_tts_transport_request_t *req)
{
    return req && req->is_cancelled && req->is_cancelled(req->cancel_ctx);
}
static int load_int(const int *p)
{
    pthread_mutex_lock(&g_mu);
    int v = *p;
    pthread_mutex_unlock(&g_mu);
    return v;
}
static bool load_bool(const bool *p)
{
    pthread_mutex_lock(&g_mu);
    bool v = *p;
    pthread_mutex_unlock(&g_mu);
    return v;
}
static size_t load_size(const size_t *p)
{
    pthread_mutex_lock(&g_mu);
    size_t v = *p;
    pthread_mutex_unlock(&g_mu);
    return v;
}
static void release_gate(int *gate)
{
    pthread_mutex_lock(&g_mu);
    *gate = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
}
static bool wait_flag(const int *flag, int ms)
{
    for (int i = 0; i < ms; i++) {
        if (load_int(flag)) return true;
        usleep(1000);
    }
    return load_int(flag) != 0;
}
static bool wait_closes(int tag, int ms)
{
    for (int i = 0; i < ms; i++) {
        if (load_int(&g_closes[tag]) > 0) return true;
        usleep(1000);
    }
    return load_int(&g_closes[tag]) > 0;
}
static void wait_gate(int *gate, int *waiting, int *release)
{
    if (*gate && !*release) {
        *waiting = 1;
        pthread_cond_broadcast(&g_cv);
        while (!*release) pthread_cond_wait(&g_cv, &g_mu);
    }
}

lambda_tts_transport_t *lambda_tts_transport_prepare(const lambda_tts_transport_request_t *req)
{
    if (!req || !req->url || !req->subscription_key || !req->content_type || !req->output_format ||
        !req->body || !req->status || !req->content_length) {
        return NULL;
    }
    int tag = 0;
    if (strstr(req->body, "FIRST")) tag = 1;
    else if (strstr(req->body, "SECOND")) tag = 2;
    pthread_mutex_lock(&g_mu);
    g_prepares[tag]++;
    copy_str(g_url, sizeof(g_url), req->url);
    copy_str(g_key, sizeof(g_key), req->subscription_key);
    copy_str(g_ctype, sizeof(g_ctype), req->content_type);
    copy_str(g_format, sizeof(g_format), req->output_format);
    g_body_len = req->body_len;
    int kind = g_scenario;
    pthread_mutex_unlock(&g_mu);
    struct lambda_tts_transport *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->kind = kind;
    t->tag = tag;
    t->req = req;
    t->status = req->status;
    t->content_length = req->content_length;
    *req->status = 0;
    *req->content_length = 0;
    return t;
}

lambda_tts_transport_result_t lambda_tts_transport_connect(lambda_tts_transport_t *t)
{
    if (!t) return LAMBDA_TTS_TRANSPORT_FAILED;
    pthread_mutex_lock(&g_mu);
    g_connects[t->tag]++;
    wait_gate(&g_gate_connect[t->tag], &g_waiting_connect[t->tag], &g_release_connect[t->tag]);
    int kind = t->kind;
    pthread_mutex_unlock(&g_mu);
    if (kind == S_CONNECT_FAIL) return LAMBDA_TTS_TRANSPORT_FAILED;
    return LAMBDA_TTS_TRANSPORT_OK;
}

lambda_tts_transport_result_t lambda_tts_transport_send(lambda_tts_transport_t *t)
{
    if (!t || !t->req) return LAMBDA_TTS_TRANSPORT_FAILED;
    int tag = t->tag;
    pthread_mutex_lock(&g_mu);
    g_sends[tag]++;
    pthread_mutex_unlock(&g_mu);
    if (is_cancelled(t->req)) return LAMBDA_TTS_TRANSPORT_CANCELLED;
    pthread_mutex_lock(&g_mu);
    wait_gate(&g_gate_send[tag], &g_waiting_send[tag], &g_release_send[tag]);
    bool cancelled_now = is_cancelled(t->req);
    if (!cancelled_now) {
        g_headers_sent[tag] = true;
    }
    pthread_mutex_unlock(&g_mu);
    if (cancelled_now) return LAMBDA_TTS_TRANSPORT_CANCELLED;
    const char *body = t->req->body;
    size_t len = t->req->body_len;
    for (size_t off = 0; off < len;) {
        if (is_cancelled(t->req)) return LAMBDA_TTS_TRANSPORT_CANCELLED;
        size_t n = len - off;
        if (n > 8) n = 8;
        pthread_mutex_lock(&g_mu);
        size_t have = g_sent_body_len[tag];
        if (have + n < sizeof(g_sent_body[tag])) {
            memcpy(g_sent_body[tag] + have, body + off, n);
            g_sent_body_len[tag] = have + n;
        }
        pthread_mutex_unlock(&g_mu);
        off += n;
    }
    return LAMBDA_TTS_TRANSPORT_OK;
}

lambda_tts_transport_result_t lambda_tts_transport_fetch_headers(lambda_tts_transport_t *t)
{
    if (!t) return LAMBDA_TTS_TRANSPORT_FAILED;
    if (is_cancelled(t->req)) return LAMBDA_TTS_TRANSPORT_CANCELLED;
    pthread_mutex_lock(&g_mu);
    g_fetches[t->tag]++;
    int kind = t->kind;
    pthread_mutex_unlock(&g_mu);
    if (kind == S_STATUS_FAIL) {
        *t->status = 503;
        *t->content_length = 0;
        return LAMBDA_TTS_TRANSPORT_OK;
    }
    *t->status = 200;
    *t->content_length = kind == S_INCOMPLETE ? 10 : 0;
    return LAMBDA_TTS_TRANSPORT_OK;
}

int lambda_tts_transport_read(lambda_tts_transport_t *t, uint8_t *buf, size_t len, int timeout_ms)
{
    static const uint8_t c1[] = {0xff, 0xfb, 0x90, 0x64};
    static const uint8_t c2[] = {0xaa, 0xbb, 0xcc};
    if (!t || !buf || !len) return LAMBDA_TTS_READ_ERROR;
    int call = t->read_calls++;
    switch (t->kind) {
    case S_BASIC:
        if (call == 0) {
            size_t n = sizeof(c1) < len ? sizeof(c1) : len;
            memcpy(buf, c1, n);
            return (int)n;
        }
        if (call == 1) {
            pthread_mutex_lock(&g_mu);
            wait_gate(&g_gate_read[t->tag], &g_waiting_read[t->tag], &g_release_read[t->tag]);
            pthread_mutex_unlock(&g_mu);
            size_t n = sizeof(c2) < len ? sizeof(c2) : len;
            memcpy(buf, c2, n);
            return (int)n;
        }
        if (call == 2) {
            t->complete = true;
            return 0;
        }
        return LAMBDA_TTS_READ_ERROR;
    case S_AFTER_AUDIO_FAIL:
        if (call == 0) {
            static const uint8_t part[] = {0xff, 0xfb, 1, 2};
            size_t n = sizeof(part) < len ? sizeof(part) : len;
            memcpy(buf, part, n);
            return (int)n;
        }
        return LAMBDA_TTS_READ_ERROR;
    case S_STALL:
        usleep((useconds_t)timeout_ms * 1000u);
        return LAMBDA_TTS_READ_TIMEOUT;
    case S_TOTAL:
        usleep(20 * 1000);
        buf[0] = (uint8_t)(0x40 + (call & 0x3f));
        return 1;
    case S_INCOMPLETE:
        if (call == 0) {
            static const uint8_t part[] = {0xff, 0xfb, 9, 8};
            size_t n = sizeof(part) < len ? sizeof(part) : len;
            memcpy(buf, part, n);
            return (int)n;
        }
        t->complete = false;
        return 0;
    case S_CANCEL:
        if (call == 0) {
            static const uint8_t first[] = {0xff, 0xfb, 3, 4};
            size_t n = sizeof(first) < len ? sizeof(first) : len;
            memcpy(buf, first, n);
            return (int)n;
        }
        if (call == 1) {
            pthread_mutex_lock(&g_mu);
            wait_gate(&g_gate_read[t->tag], &g_waiting_read[t->tag], &g_release_read[t->tag]);
            pthread_mutex_unlock(&g_mu);
            static const uint8_t second[] = {5, 6, 7, 8};
            size_t n = sizeof(second) < len ? sizeof(second) : len;
            memcpy(buf, second, n);
            return (int)n;
        }
        t->complete = true;
        return 0;
    case S_RESTART:
        if (t->tag == 1) {
            usleep((useconds_t)timeout_ms * 1000u);
            return LAMBDA_TTS_READ_TIMEOUT;
        }
        if (call == 0) {
            static const uint8_t second[] = {0x42, 0x42};
            size_t n = sizeof(second) < len ? sizeof(second) : len;
            memcpy(buf, second, n);
            return (int)n;
        }
        t->complete = true;
        return 0;
    case S_BACKPRESSURE:
        if (t->chunk_index >= (size_t)g_chunk_count) {
            t->complete = true;
            return 0;
        }
        {
            const uint8_t *src = g_chunks[t->chunk_index] + t->chunk_off;
            size_t left = g_chunk_lens[t->chunk_index] - t->chunk_off;
            size_t n = left < len ? left : len;
            memcpy(buf, src, n);
            t->chunk_off += n;
            if (t->chunk_off == g_chunk_lens[t->chunk_index]) {
                t->chunk_index++;
                t->chunk_off = 0;
            }
            return (int)n;
        }
    case S_LANG:
        if (call == 0) {
            buf[0] = 0x11;
            return 1;
        }
        t->complete = true;
        return 0;
    case S_BLOCKED_RESTART:
    case S_BLOCKED_CANCEL:
    case S_BLOCKED_SEND:
        if (t->tag == 2) {
            if (call == 0) {
                static const uint8_t second[] = {0x42, 0x42};
                size_t n = sizeof(second) < len ? sizeof(second) : len;
                memcpy(buf, second, n);
                return (int)n;
            }
            t->complete = true;
            return 0;
        }
        /* The old request must never reach read(); return poison if it does. */
        if (call == 0) {
            buf[0] = 0x99;
            return 1;
        }
        t->complete = true;
        return 0;
    default:
        return LAMBDA_TTS_READ_ERROR;
    }
}

bool lambda_tts_transport_complete(const lambda_tts_transport_t *t)
{
    return t && t->complete;
}

void lambda_tts_transport_close(lambda_tts_transport_t *t)
{
    if (!t) return;
    pthread_mutex_lock(&g_mu);
    g_closes[t->tag]++;
    pthread_mutex_unlock(&g_mu);
    free(t);
}

/* ---- Provider registration capture -------------------------------------- */
static const muse_tts_provider_t *g_provider;
static int g_set_calls;
void muse_tts_set_provider(const muse_tts_provider_t *provider)
{
    g_provider = provider;
    g_set_calls++;
}

static void fail(const char *what)
{
    fprintf(stderr, "FAIL: %s\n", what);
    exit(1);
}
#define CHECK(cond, what) do { if (!(cond)) fail(what); } while (0)

static bool wait_state(const muse_tts_provider_t *p, muse_tts_state_t want, int ms)
{
    for (int i = 0; i < ms; i++) {
        if (p->state() == want) return true;
        usleep(1000);
    }
    return p->state() == want;
}
static size_t drain(const muse_tts_provider_t *p, uint8_t *buf, size_t cap, size_t want, int ms)
{
    size_t n = 0;
    for (int i = 0; i < ms && n < want; i++) {
        n += p->read(buf + n, cap - n);
        usleep(1000);
    }
    return n;
}

static const muse_tts_provider_t *init_provider(void)
{
    lambda_tts_register();
    lambda_tts_register();
    CHECK(g_set_calls == 1, "provider registered once");
    CHECK(g_task_creates == 2, "two persistent workers created with explicit PSRAM stacks");
    CHECK(!g_stack_too_small, "worker stacks are at least 32 KB");
    CHECK(!g_bad_stack_caps, "worker stacks request PSRAM, never internal RAM");
    CHECK(g_provider && g_provider->start && g_provider->read && g_provider->state && g_provider->cancel,
          "provider callbacks");
    return g_provider;
}

static void check_logs_clean(const char *reply_text)
{
    char logs[sizeof(g_log)];
    log_copy(logs, sizeof(logs));
    if (reply_text) CHECK(!strstr(logs, reply_text), "reply text stays out of logs");
    if (TEST_KEY[0]) CHECK(!strstr(logs, TEST_KEY), "key stays out of logs");
}

static int scenario_basic(void)
{
    static const uint8_t c1[] = {0xff, 0xfb, 0x90, 0x64};
    static const uint8_t c2[] = {0xaa, 0xbb, 0xcc};
    g_gate_read[0] = 1;
    const muse_tts_provider_t *p = init_provider();
    CHECK(p->start(TEST_TEXT), "start accepts the reply");
    CHECK(p->state() == MUSE_TTS_RUNNING, "RUNNING right after start");

    uint8_t got[64];
    size_t n = drain(p, got, sizeof(got), sizeof(c1), 1000);
    CHECK(n == sizeof(c1) && !memcmp(got, c1, sizeof(c1)), "first chunk delivered");
    CHECK(p->state() == MUSE_TTS_RUNNING, "RUNNING while the second chunk is held");

    release_gate(&g_release_read[0]);
    CHECK(wait_state(p, MUSE_TTS_DONE, 1000), "DONE after the response ends");
    uint8_t got2[64];
    size_t m = drain(p, got2, sizeof(got2), sizeof(c2), 1000);
    CHECK(m == sizeof(c2) && !memcmp(got2, c2, sizeof(c2)), "second chunk delivered");
    CHECK(p->read(got2, sizeof(got2)) == 0, "no bytes after DONE drains");

    CHECK(!strcmp(g_url, TEST_URL), "Azure endpoint URL");
    CHECK(!strcmp(g_key, TEST_KEY), "subscription key header value");
    CHECK(!strcmp(g_ctype, TEST_CONTENT_TYPE), "SSML content type");
    CHECK(!strcmp(g_format, TEST_OUTPUT_FORMAT), "24 kHz 48 kbps mono MP3 output format");
    CHECK(g_body_len == strlen(TEST_EXPECTED_SSML), "SSML length");
    CHECK(g_sent_body_len[0] == strlen(TEST_EXPECTED_SSML), "sent SSML length");
    CHECK(!memcmp(g_sent_body[0], TEST_EXPECTED_SSML, g_sent_body_len[0]), "verbatim escaped SSML sent");
    CHECK(load_bool(&g_headers_sent[0]), "request headers sent");
    CHECK(load_int(&g_prepares[0]) == 1 && load_int(&g_connects[0]) == 1 && load_int(&g_sends[0]) == 1 &&
          load_int(&g_fetches[0]) == 1, "one request through every stage");
    check_logs_clean(TEST_TEXT);
    return 0;
}

static int scenario_status_fail(void)
{
    const muse_tts_provider_t *p = init_provider();
    CHECK(p->start("reply text"), "start accepts the reply");
    CHECK(wait_state(p, MUSE_TTS_FAILED, 1000), "non-200 response fails");
    uint8_t b[8];
    CHECK(p->read(b, sizeof(b)) == 0, "no audio bytes on non-200");
    CHECK(load_int(&g_prepares[0]) == 1, "one request attempted");
    check_logs_clean("reply text");
    return 0;
}

static int scenario_connect_fail(void)
{
    const muse_tts_provider_t *p = init_provider();
    CHECK(p->start("reply text"), "start accepts the reply");
    CHECK(wait_state(p, MUSE_TTS_FAILED, 1000), "connect failure fails");
    uint8_t b[8];
    CHECK(p->read(b, sizeof(b)) == 0, "no audio bytes on connect failure");
    CHECK(load_int(&g_sends[0]) == 0, "no headers/body after failed connect");
    check_logs_clean("reply text");
    return 0;
}

static int scenario_after_audio_fail(void)
{
    static const uint8_t part[] = {0xff, 0xfb, 1, 2};
    const muse_tts_provider_t *p = init_provider();
    CHECK(p->start("reply text"), "start accepts the reply");
    CHECK(wait_state(p, MUSE_TTS_FAILED, 1000), "failure after audio");
    uint8_t b[16];
    size_t n = drain(p, b, sizeof(b), sizeof(part), 1000);
    CHECK(n == sizeof(part) && !memcmp(b, part, sizeof(part)), "partial audio retained");
    CHECK(p->read(b, sizeof(b)) == 0, "partial audio is all there is");
    check_logs_clean("reply text");
    return 0;
}

static int scenario_stall(void)
{
    const muse_tts_provider_t *p = init_provider();
    int64_t t0 = now_ms();
    CHECK(p->start("reply text"), "start accepts the reply");
    CHECK(wait_state(p, MUSE_TTS_FAILED, 1000), "stalled response fails");
    int64_t elapsed = now_ms() - t0;
    CHECK(elapsed >= 100 && elapsed < 380, "stall timeout before total timeout");
    uint8_t b[8];
    CHECK(p->read(b, sizeof(b)) == 0, "no audio bytes on stalled response");
    char logs[sizeof(g_log)];
    log_copy(logs, sizeof(logs));
    CHECK(strstr(logs, "stalled") != NULL, "logs say the response stalled");
    check_logs_clean("reply text");
    return 0;
}

static int scenario_total(void)
{
    const muse_tts_provider_t *p = init_provider();
    int64_t t0 = now_ms();
    CHECK(p->start("reply text"), "start accepts the reply");
    CHECK(wait_state(p, MUSE_TTS_FAILED, 1500), "total timeout fails");
    int64_t elapsed = now_ms() - t0;
    CHECK(elapsed >= 380 && elapsed < 1200, "total request timeout expires");
    uint8_t b[64];
    size_t n = p->read(b, sizeof(b));
    CHECK(n > 0, "trickled audio retained as partial");
    char logs[sizeof(g_log)];
    log_copy(logs, sizeof(logs));
    CHECK(strstr(logs, "timed out") != NULL, "logs say the request timed out");
    check_logs_clean("reply text");
    return 0;
}

static int scenario_incomplete(void)
{
    static const uint8_t part[] = {0xff, 0xfb, 9, 8};
    const muse_tts_provider_t *p = init_provider();
    CHECK(p->start("reply text"), "start accepts the reply");
    CHECK(wait_state(p, MUSE_TTS_FAILED, 1000), "early-ended response fails");
    uint8_t b[16];
    size_t n = drain(p, b, sizeof(b), sizeof(part), 1000);
    CHECK(n == sizeof(part) && !memcmp(b, part, sizeof(part)), "partial audio retained before early end");
    CHECK(p->read(b, sizeof(b)) == 0, "partial audio is all there is");
    check_logs_clean("reply text");
    return 0;
}

static int scenario_cancel(void)
{
    static const uint8_t first[] = {0xff, 0xfb, 3, 4};
    g_gate_read[0] = 1;
    const muse_tts_provider_t *p = init_provider();
    CHECK(p->start("reply text"), "start accepts the reply");
    uint8_t b[16];
    size_t n = drain(p, b, sizeof(b), sizeof(first), 1000);
    CHECK(n == sizeof(first) && !memcmp(b, first, sizeof(first)), "first chunk before cancel");
    CHECK(load_int(&g_connects[0]) == 1, "request open before cancel");
    p->cancel();
    CHECK(p->state() == MUSE_TTS_IDLE, "cancel returns to IDLE");
    CHECK(p->read(b, sizeof(b)) == 0, "cancel clears buffered bytes");
    release_gate(&g_release_read[0]);   /* old worker read now returns more old-generation bytes */
    CHECK(wait_closes(0, 1000), "old request is closed");
    usleep(30 * 1000);
    CHECK(p->state() == MUSE_TTS_IDLE, "old worker does not change state after cancel");
    CHECK(p->read(b, sizeof(b)) == 0, "old-generation bytes never exposed");
    check_logs_clean("reply text");
    return 0;
}

static int scenario_restart(void)
{
    const muse_tts_provider_t *p = init_provider();
    CHECK(p->start("FIRST reply"), "first request accepted");
    for (int i = 0; i < 1000 && load_int(&g_connects[1]) < 1; i++) usleep(1000);
    CHECK(load_int(&g_connects[1]) == 1, "first request connecting");
    int64_t t0 = now_ms();
    CHECK(p->start("SECOND reply"), "new start accepted while old request winds down");
    int64_t start_ms = now_ms() - t0;
    CHECK(start_ms < 50, "start does not block on the old request");
    CHECK(wait_state(p, MUSE_TTS_DONE, 1000), "new request completes");
    uint8_t b[16];
    size_t n = drain(p, b, sizeof(b), 2, 1000);
    CHECK(n == 2 && b[0] == 0x42 && b[1] == 0x42, "only new-generation bytes");
    CHECK(p->read(b, sizeof(b)) == 0, "no old bytes after new request drains");
    CHECK(wait_closes(1, 1000), "old request eventually closes");
    check_logs_clean(NULL);
    return 0;
}

static int scenario_blocked_restart_common(bool cancel_first)
{
    const muse_tts_provider_t *p = init_provider();
    g_gate_connect[1] = 1;
    CHECK(p->start("FIRST reply"), "first request accepted");
    CHECK(wait_flag(&g_waiting_connect[1], 1000), "first request blocked in connect");
    if (cancel_first) {
        p->cancel();
        CHECK(p->state() == MUSE_TTS_IDLE, "cancel returns to IDLE while connecting");
    }
    CHECK(p->start("SECOND reply"), "second request starts while first connect is blocked");
    CHECK(wait_state(p, MUSE_TTS_DONE, 1000), "second completes while first connect is still blocked");
    uint8_t b[16];
    size_t n = drain(p, b, sizeof(b), 2, 1000);
    CHECK(n == 2 && b[0] == 0x42 && b[1] == 0x42, "second response plays");
    CHECK(load_int(&g_sends[1]) == 0 && !load_bool(&g_headers_sent[1]),
          "stale request sent no headers or body");
    release_gate(&g_release_connect[1]);
    CHECK(wait_closes(1, 1000), "stale request closes after connect returns");
    usleep(30 * 1000);
    CHECK(load_int(&g_sends[1]) == 0 && !load_bool(&g_headers_sent[1]),
          "stale body/headers never sent after invalidation");
    CHECK(load_size(&g_sent_body_len[1]) == 0, "stale body was never transmitted");
    CHECK(p->state() == MUSE_TTS_DONE, "old close does not change current state");
    CHECK(p->read(b, sizeof(b)) == 0, "old-generation bytes never returned");
    check_logs_clean(NULL);
    return 0;
}

static int scenario_blocked_restart(void)
{
    return scenario_blocked_restart_common(false);
}

static int scenario_blocked_cancel(void)
{
    return scenario_blocked_restart_common(true);
}

static int scenario_blocked_send(void)
{
    const muse_tts_provider_t *p = init_provider();
    g_gate_send[1] = 1;
    CHECK(p->start("FIRST reply"), "first request accepted");
    CHECK(wait_flag(&g_waiting_send[1], 1000), "first request blocked while sending");
    p->cancel();
    CHECK(p->state() == MUSE_TTS_IDLE, "cancel returns to IDLE while sending");
    CHECK(p->start("SECOND reply"), "second request starts while first is blocked in send");
    CHECK(wait_state(p, MUSE_TTS_DONE, 1000), "second completes");
    uint8_t b[16];
    size_t n = drain(p, b, sizeof(b), 2, 1000);
    CHECK(n == 2 && b[0] == 0x42 && b[1] == 0x42, "second response plays");
    release_gate(&g_release_send[1]);
    CHECK(wait_closes(1, 1000), "stale request closes");
    usleep(30 * 1000);
    CHECK(load_size(&g_sent_body_len[1]) == 0, "stale body not sent after invalidation");
    CHECK(p->read(b, sizeof(b)) == 0, "old-generation bytes never returned");
    check_logs_clean(NULL);
    return 0;
}

static int scenario_backpressure(void)
{
    for (size_t i = 0; i < sizeof(g_bp_data); i++) g_bp_data[i] = (uint8_t)(i * 7u + 3u);
    g_chunks[0] = g_bp_data;
    g_chunk_lens[0] = 200;
    g_chunks[1] = g_bp_data + 200;
    g_chunk_lens[1] = 200;
    g_chunk_count = 2;
    const muse_tts_provider_t *p = init_provider();
    CHECK(p->start("long reply"), "start accepts long reply");
    uint8_t got[400];
    size_t n = 0;
    for (int i = 0; i < 2000 && (n < sizeof(got) || p->state() == MUSE_TTS_RUNNING); i++) {
        if (n < sizeof(got)) n += p->read(got + n, sizeof(got) - n);
        else if (p->state() == MUSE_TTS_DONE) break;
        usleep(1000);
    }
    CHECK(p->state() == MUSE_TTS_DONE, "backpressured response completes");
    CHECK(n == sizeof(got), "all backpressured bytes delivered");
    CHECK(!memcmp(got, g_bp_data, sizeof(got)), "backpressured bytes stay in order");
    CHECK(load_int(&g_closes[0]) == 1, "request closed once");
    check_logs_clean("long reply");
    return 0;
}

static int scenario_no_key(void)
{
    const muse_tts_provider_t *p = init_provider();
    char logs[sizeof(g_log)];
    log_copy(logs, sizeof(logs));
    CHECK(strstr(logs, "key is not configured") != NULL, "missing key warns at runtime");
    CHECK(!p->start("reply text"), "provider declines without a key");
    CHECK(p->state() == MUSE_TTS_IDLE, "declined request stays IDLE");
    uint8_t b[8];
    CHECK(p->read(b, sizeof(b)) == 0, "declined request has no audio");
    CHECK(load_int(&g_prepares[0]) == 0, "no request sent without a key");
    return 0;
}

static int scenario_lang(void)
{
    const muse_tts_provider_t *p = init_provider();
    CHECK(p->start("reply text"), "start accepts the reply");
    CHECK(wait_state(p, MUSE_TTS_DONE, 1000), "short response completes");
    char logs[sizeof(g_log)];
    log_copy(logs, sizeof(logs));
    char want_lang[64];
    snprintf(want_lang, sizeof(want_lang), "xml:lang=\"%s\"", TEST_EXPECTED_LANG);
    char want_voice[160];
    snprintf(want_voice, sizeof(want_voice), "<voice name=\"%s\">", TEST_VOICE);
    char body[sizeof(g_sent_body[0])];
    pthread_mutex_lock(&g_mu);
    memcpy(body, g_sent_body[0], sizeof(body));
    pthread_mutex_unlock(&g_mu);
    CHECK(strstr(body, want_lang) != NULL, "SSML xml:lang matches the expected BCP-47 prefix");
    CHECK(strstr(body, want_voice) != NULL, "SSML voice name preserved");
    check_logs_clean("reply text");
    return 0;
}

static int scenario_psram_fail(void)
{
    g_fail_create_on = 1;
    lambda_tts_register();
    lambda_tts_register();
    CHECK(g_set_calls == 0 && !g_provider,
          "no provider registered when PSRAM worker creation fails: replies stay text-only");
    CHECK(g_create_attempts == 1, "worker creation fails without an internal-RAM retry");
    CHECK(!g_bad_stack_caps, "no internal-RAM stack requested");
    CHECK(g_task_creates == 0 && g_live_tasks == 0 && g_deleted_tasks == 0, "no worker left running");
    CHECK(g_heap_allocs == 1 && g_heap_frees == 1, "ring buffer freed after worker creation failure");
    char logs[sizeof(g_log)];
    log_copy(logs, sizeof(logs));
    CHECK(strstr(logs, "worker task creation failed") != NULL, "failure warns replies stay text-only");
    CHECK(strstr(logs, "voice-note replies stay silent captions") != NULL,
          "log says replies stay silent captions");
    return 0;
}

static int scenario_psram_partial_fail(void)
{
    g_fail_create_on = 2;
    lambda_tts_register();
    CHECK(g_create_attempts == 2, "both worker slots attempted in PSRAM");
    CHECK(!g_bad_stack_caps, "no internal-RAM stack requested");
    CHECK(g_task_creates == 1, "one worker created before the failure");
    CHECK(g_deleted_tasks == 1 && g_live_tasks == 0, "created worker deleted on cleanup");
    CHECK(g_set_calls == 0 && !g_provider,
          "provider stays unregistered so replies stay text-only");
    CHECK(g_heap_allocs == 1 && g_heap_frees == 1, "ring buffer freed after partial worker failure");
    char logs[sizeof(g_log)];
    log_copy(logs, sizeof(logs));
    CHECK(strstr(logs, "worker task creation failed") != NULL, "failure warns replies stay text-only");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    if (!strcmp(argv[1], "basic")) g_scenario = S_BASIC;
    else if (!strcmp(argv[1], "status_fail")) g_scenario = S_STATUS_FAIL;
    else if (!strcmp(argv[1], "connect_fail")) g_scenario = S_CONNECT_FAIL;
    else if (!strcmp(argv[1], "after_audio_fail")) g_scenario = S_AFTER_AUDIO_FAIL;
    else if (!strcmp(argv[1], "stall")) g_scenario = S_STALL;
    else if (!strcmp(argv[1], "total")) g_scenario = S_TOTAL;
    else if (!strcmp(argv[1], "incomplete")) g_scenario = S_INCOMPLETE;
    else if (!strcmp(argv[1], "cancel")) g_scenario = S_CANCEL;
    else if (!strcmp(argv[1], "restart")) g_scenario = S_RESTART;
    else if (!strcmp(argv[1], "backpressure")) g_scenario = S_BACKPRESSURE;
    else if (!strcmp(argv[1], "no_key")) g_scenario = S_NO_KEY;
    else if (!strcmp(argv[1], "lang")) g_scenario = S_LANG;
    else if (!strcmp(argv[1], "blocked_restart")) g_scenario = S_BLOCKED_RESTART;
    else if (!strcmp(argv[1], "blocked_cancel")) g_scenario = S_BLOCKED_CANCEL;
    else if (!strcmp(argv[1], "blocked_send")) g_scenario = S_BLOCKED_SEND;
    else if (!strcmp(argv[1], "psram_fail")) g_scenario = S_PSRAM_FAIL;
    else if (!strcmp(argv[1], "psram_partial_fail")) g_scenario = S_PSRAM_PARTIAL_FAIL;
    else return 2;
    switch (g_scenario) {
    case S_BASIC: return scenario_basic();
    case S_STATUS_FAIL: return scenario_status_fail();
    case S_CONNECT_FAIL: return scenario_connect_fail();
    case S_AFTER_AUDIO_FAIL: return scenario_after_audio_fail();
    case S_STALL: return scenario_stall();
    case S_TOTAL: return scenario_total();
    case S_INCOMPLETE: return scenario_incomplete();
    case S_CANCEL: return scenario_cancel();
    case S_RESTART: return scenario_restart();
    case S_BACKPRESSURE: return scenario_backpressure();
    case S_NO_KEY: return scenario_no_key();
    case S_LANG: return scenario_lang();
    case S_BLOCKED_RESTART: return scenario_blocked_restart();
    case S_BLOCKED_CANCEL: return scenario_blocked_cancel();
    case S_BLOCKED_SEND: return scenario_blocked_send();
    case S_PSRAM_FAIL: return scenario_psram_fail();
    case S_PSRAM_PARTIAL_FAIL: return scenario_psram_partial_fail();
    }
    return 2;
}
'''

HEADERS = {
    "esp_log.h": r'''#pragma once
void test_log(const char *tag, const char *fmt, ...);
#define ESP_LOGI(tag, fmt, ...) test_log(tag, fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) test_log(tag, fmt, ##__VA_ARGS__)
#define ESP_LOGE(tag, fmt, ...) test_log(tag, fmt, ##__VA_ARGS__)
''',
    "esp_heap_caps.h": r'''#pragma once
#include <stddef.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_DEFAULT 4
#define MALLOC_CAP_INTERNAL 8
void *heap_caps_malloc_prefer(size_t n, size_t nr, ...);
void heap_caps_free(void *p);
''',
    "esp_timer.h": '#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time(void);\n',
    "freertos/FreeRTOS.h": r'''#pragma once
#include <stdint.h>
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t TickType_t;
struct test_task;
typedef struct test_task *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);
typedef struct { int unused; } portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED { 0 }
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdFAIL 0
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define tskNO_AFFINITY 0x7fffffff
void test_enter_critical(portMUX_TYPE *m);
void test_exit_critical(portMUX_TYPE *m);
#define portENTER_CRITICAL(m) test_enter_critical(m)
#define portEXIT_CRITICAL(m) test_exit_critical(m)
''',
    "freertos/task.h": r'''#pragma once
#include "freertos/FreeRTOS.h"
TaskHandle_t xTaskGetCurrentTaskHandle(void);
void vTaskDelay(TickType_t ticks);
void xTaskNotifyGive(TaskHandle_t task);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait);
''',
    "freertos/idf_additions.h": r'''#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
BaseType_t xTaskCreatePinnedToCoreWithCaps(TaskFunction_t fn, const char *name, uint32_t stack_bytes,
                                           void *arg, UBaseType_t prio, TaskHandle_t *task,
                                           BaseType_t core, UBaseType_t caps);
void vTaskDeleteWithCaps(TaskHandle_t task);
''',
}


def c_str(value: str) -> str:
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


class LambdaTtsProvider(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cc = shlex.split(os.environ.get("CC", "cc"))
        if not cc or shutil.which(cc[0]) is None:
            raise unittest.SkipTest("C compiler not available")
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.folder = Path(cls.tmp.name)

        def build(name: str, key: str, voice: str = "zh-HK-WanLungNeural",
                  expected_lang: str = "zh-HK") -> Path:
            folder = cls.folder / name
            folder.mkdir(parents=True)
            inc = folder / "inc"
            for hname, text in HEADERS.items():
                p = inc / hname
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text(text)
            (inc / "sdkconfig.h").write_text(
                '#define CONFIG_LAMBDA_TTS_ENABLE 1\n'
                '#define CONFIG_LAMBDA_TTS_AZURE_REGION "eastasia"\n'
                f'#define CONFIG_LAMBDA_TTS_AZURE_VOICE {c_str(voice)}\n'
                f'#define CONFIG_LAMBDA_TTS_AZURE_KEY {c_str(key)}\n')
            harness = HARNESS
            replacements = (("@TEXT@", c_str(TEXT)), ("@KEY@", c_str(key)),
                            ("@VOICE@", c_str(voice)), ("@EXPECTED_SSML@", c_str(EXPECTED_SSML)),
                            ("@EXPECTED_LANG@", c_str(expected_lang)), ("@URL@", c_str(URL)),
                            ("@CONTENT_TYPE@", c_str(CONTENT_TYPE)), ("@OUTPUT_FORMAT@", c_str(OUTPUT_FORMAT)))
            for token, value in replacements:
                harness = harness.replace(token, value)
            (folder / "harness.c").write_text(harness)
            binary = folder / f"lambda_tts_{name}"
            result = subprocess.run([
                *cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", *sanitizer_flags(), "-pthread",
                "-DLAMBDA_TTS_RING_BYTES=128",
                "-DLAMBDA_TTS_HTTP_TOTAL_TIMEOUT_MS=400",
                "-DLAMBDA_TTS_HTTP_STALL_TIMEOUT_MS=120",
                "-DLAMBDA_TTS_HTTP_POLL_MS=10",
                "-I", str(inc), "-I", str(MUSE), "-I", str(COMP),
                str(COMP / "lambda_tts.c"), str(folder / "harness.c"),
                *link_flags(), "-o", str(binary),
            ], capture_output=True, text=True)
            if result.returncode:
                raise AssertionError(result.stdout + result.stderr)
            return binary

        cls.binary = build("key", KEY)
        cls.binary_nokey = build("nokey", "")
        cls.voice_binaries = {
            "zh-CN-liaoning-XiaobeiNeural": (build("voice_zhcn", KEY, "zh-CN-liaoning-XiaobeiNeural", "zh-CN"),
                                             "zh-CN"),
            "yue-CN-XiaoMinNeural": (build("voice_yuecn", KEY, "yue-CN-XiaoMinNeural", "yue-CN"), "yue-CN"),
            "zh-HK-WanLungNeural": (build("voice_zhhk", KEY, "zh-HK-WanLungNeural", "zh-HK"), "zh-HK"),
            "zh-Hant-HK-HiuMaanNeural": (build("voice_zhanthk", KEY, "zh-Hant-HK-HiuMaanNeural", "zh-Hant-HK"),
                                         "zh-Hant-HK"),
            "bad-voice": (build("voice_bad", KEY, "bad-voice", "zh-HK"), "zh-HK"),
        }

    def run_scenario(self, name: str, binary: Path | None = None) -> None:
        env = {**os.environ, "ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1",
               "UBSAN_OPTIONS": "halt_on_error=1:print_stacktrace=1"}
        ran = subprocess.run([str(binary or self.binary), name], capture_output=True, text=True,
                             timeout=10, env=env)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)

    def test_chunked_mp3_escaping_and_requests(self) -> None:
        self.run_scenario("basic")

    def test_http_status_failure_is_failed(self) -> None:
        self.run_scenario("status_fail")

    def test_connect_failure_is_failed(self) -> None:
        self.run_scenario("connect_fail")

    def test_failure_after_audio_keeps_partial_bytes(self) -> None:
        self.run_scenario("after_audio_fail")

    def test_stalled_response_times_out(self) -> None:
        self.run_scenario("stall")

    def test_total_request_timeout_expires(self) -> None:
        self.run_scenario("total")

    def test_early_ended_response_fails(self) -> None:
        self.run_scenario("incomplete")

    def test_cancel_discards_bytes_and_invalidates_request(self) -> None:
        self.run_scenario("cancel")

    def test_restart_invalidates_older_request_and_never_blocks(self) -> None:
        self.run_scenario("restart")

    def test_restart_while_connect_is_blocked_drops_stale_body_and_plays_new(self) -> None:
        self.run_scenario("blocked_restart")

    def test_cancel_while_connect_is_blocked_drops_stale_body_and_plays_new(self) -> None:
        self.run_scenario("blocked_cancel")

    def test_cancel_while_send_is_blocked_drops_stale_body_and_plays_new(self) -> None:
        self.run_scenario("blocked_send")

    def test_ring_buffer_backpressure_and_drain(self) -> None:
        self.run_scenario("backpressure")

    def test_missing_key_warns_and_declines(self) -> None:
        self.run_scenario("no_key", self.binary_nokey)

    def test_ssml_language_derived_from_voice_prefix(self) -> None:
        for voice, (binary, _lang) in self.voice_binaries.items():
            with self.subTest(voice=voice):
                self.run_scenario("lang", binary)

    def test_psram_worker_creation_failure_leaves_replies_text_only(self) -> None:
        self.run_scenario("psram_fail")

    def test_psram_partial_worker_failure_cleans_up_without_internal_fallback(self) -> None:
        self.run_scenario("psram_partial_fail")


TRANSPORT_HARNESS = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lambda_tts_transport.h"
#include "esp_crt_bundle.h"
#include "esp_err.h"
#include "esp_http_client.h"
#include "esp_transport.h"
#include "esp_transport_ssl.h"

struct esp_transport_item_t {
    void *ctx;
    connect_func connect;
    io_read_func read;
    io_func write;
    trans_func close;
    poll_func poll_read;
    poll_func poll_write;
    trans_func destroy;
    int default_port;
};

static int g_inner_connects, g_inner_writes, g_inner_reads, g_inner_closes, g_inner_destroys;
static int g_inner_write_calls;
static char g_inner_written[4096];
static size_t g_inner_written_len;
static char g_host[128];
static int g_port, g_connect_timeout;
static bool g_cancel;
static bool g_req_canceled;
static bool g_cancel_on_connect;
static int g_cancel_on_write;
static bool g_crt_attached;
static int g_cleanup_calls;
static int g_open_write_len;
static int g_http_write_calls;
static char g_headers[8][128], g_values[8][512];
static int g_header_count;
static int g_status = 200;
static int64_t g_content_length = 321;
static bool g_complete = true;
static int g_timeouts[8], g_timeout_count;
static int g_read_calls;
static bool g_cfg_ok;

static void reset_fakes(void)
{
    memset(g_inner_written, 0, sizeof(g_inner_written));
    g_inner_connects = g_inner_writes = g_inner_reads = g_inner_closes = g_inner_destroys = 0;
    g_inner_write_calls = 0;
    g_inner_written_len = 0;
    g_host[0] = 0; g_port = 0; g_connect_timeout = 0;
    g_cancel = false; g_req_canceled = false; g_cancel_on_connect = false; g_cancel_on_write = 0;
    g_crt_attached = false; g_cleanup_calls = 0; g_open_write_len = -999;
    g_http_write_calls = 0; g_header_count = 0;
    g_status = 200; g_content_length = 321; g_complete = true;
    g_timeout_count = 0; g_read_calls = 0; g_cfg_ok = false;
}

esp_err_t esp_crt_bundle_attach(void *conf)
{
    (void)conf;
    return ESP_OK;
}

static int inner_connect(esp_transport_handle_t t, const char *host, int port, int timeout_ms)
{
    (void)t;
    g_inner_connects++;
    snprintf(g_host, sizeof(g_host), "%s", host);
    g_port = port;
    g_connect_timeout = timeout_ms;
    if (g_cancel_on_connect) { g_cancel = true; g_req_canceled = true; }
    return 0;
}
static int inner_write(esp_transport_handle_t t, const char *buf, int len, int timeout_ms)
{
    (void)t; (void)timeout_ms;
    g_inner_write_calls++;
    if (g_cancel_on_write && g_inner_write_calls == g_cancel_on_write) { g_cancel = true; g_req_canceled = true; }
    if (g_inner_written_len + (size_t)len <= sizeof(g_inner_written)) {
        memcpy(g_inner_written + g_inner_written_len, buf, (size_t)len);
        g_inner_written_len += (size_t)len;
    }
    return len;
}
static int inner_read(esp_transport_handle_t t, char *buf, int len, int timeout_ms)
{
    (void)t; (void)buf; (void)len; (void)timeout_ms;
    g_inner_reads++;
    return 0;
}
static int inner_close(esp_transport_handle_t t) { (void)t; g_inner_closes++; return 0; }
static int inner_poll(esp_transport_handle_t t, int timeout_ms) { (void)t; (void)timeout_ms; return 1; }
static int inner_destroy(esp_transport_handle_t t) { (void)t; g_inner_destroys++; return 0; }

esp_transport_handle_t esp_transport_ssl_init(void)
{
    struct esp_transport_item_t *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->connect = inner_connect;
    t->read = inner_read;
    t->write = inner_write;
    t->close = inner_close;
    t->poll_read = inner_poll;
    t->poll_write = inner_poll;
    t->destroy = inner_destroy;
    return t;
}
void esp_transport_ssl_crt_bundle_attach(esp_transport_handle_t t, esp_err_t (*cb)(void *conf))
{
    (void)t;
    g_crt_attached = cb == esp_crt_bundle_attach;
}
esp_transport_handle_t esp_transport_init(void)
{
    return calloc(1, sizeof(struct esp_transport_item_t));
}
esp_err_t esp_transport_destroy(esp_transport_handle_t t)
{
    if (!t) return ESP_OK;
    if (t->destroy) t->destroy(t);
    free(t);
    return ESP_OK;
}
esp_err_t esp_transport_set_context_data(esp_transport_handle_t t, void *data)
{
    if (!t) return ESP_ERR_INVALID_ARG;
    t->ctx = data;
    return ESP_OK;
}
void *esp_transport_get_context_data(esp_transport_handle_t t)
{
    return t ? t->ctx : NULL;
}
esp_err_t esp_transport_set_func(esp_transport_handle_t t, connect_func connect, io_read_func read,
                                 io_func write, trans_func close, poll_func poll_read, poll_func poll_write,
                                 trans_func destroy)
{
    if (!t) return ESP_ERR_INVALID_ARG;
    t->connect = connect; t->read = read; t->write = write; t->close = close;
    t->poll_read = poll_read; t->poll_write = poll_write; t->destroy = destroy;
    return ESP_OK;
}
esp_err_t esp_transport_set_default_port(esp_transport_handle_t t, int port)
{
    if (!t) return ESP_ERR_INVALID_ARG;
    t->default_port = port;
    return ESP_OK;
}
int esp_transport_connect(esp_transport_handle_t t, const char *host, int port, int timeout_ms)
{
    return t && t->connect ? t->connect(t, host, port, timeout_ms) : -1;
}
int esp_transport_write(esp_transport_handle_t t, const char *buf, int len, int timeout_ms)
{
    return t && t->write ? t->write(t, buf, len, timeout_ms) : -1;
}
int esp_transport_read(esp_transport_handle_t t, char *buf, int len, int timeout_ms)
{
    return t && t->read ? t->read(t, buf, len, timeout_ms) : -1;
}
int esp_transport_close(esp_transport_handle_t t)
{
    return t && t->close ? t->close(t) : -1;
}
int esp_transport_poll_read(esp_transport_handle_t t, int timeout_ms)
{
    return t && t->poll_read ? t->poll_read(t, timeout_ms) : -1;
}
int esp_transport_poll_write(esp_transport_handle_t t, int timeout_ms)
{
    return t && t->poll_write ? t->poll_write(t, timeout_ms) : -1;
}

struct fake_http_client {
    esp_transport_handle_t transport;
    char host[128];
    int timeout_ms;
    int post_len;
};
typedef struct fake_http_client *fake_client_handle_t;

static void parse_host(const char *url, char *host, size_t cap)
{
    const char *p = url;
    if (!strncmp(p, "https://", 8)) p += 8;
    size_t n = 0;
    while (*p && *p != '/' && *p != ':' && n + 1 < cap) host[n++] = *p++;
    host[n] = 0;
}

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg)
{
    g_cfg_ok = cfg && cfg->method == HTTP_METHOD_POST && cfg->disable_auto_redirect &&
               cfg->crt_bundle_attach == esp_crt_bundle_attach && cfg->timeout_ms == 4321 &&
               cfg->buffer_size > 0 && cfg->buffer_size_tx > 0 && cfg->transport != NULL;
    if (!g_cfg_ok) return NULL;
    struct fake_http_client *c = calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->transport = cfg->transport;
    c->timeout_ms = cfg->timeout_ms;
    parse_host(cfg->url, c->host, sizeof(c->host));
    return c;
}
esp_err_t esp_http_client_set_header(esp_http_client_handle_t h, const char *k, const char *v)
{
    struct fake_http_client *c = h;
    if (!c || !k || !v || g_header_count >= 8) return ESP_FAIL;
    snprintf(g_headers[g_header_count], sizeof(g_headers[0]), "%s", k);
    snprintf(g_values[g_header_count], sizeof(g_values[0]), "%s", v);
    g_header_count++;
    return ESP_OK;
}
esp_err_t esp_http_client_open(esp_http_client_handle_t h, int write_len)
{
    struct fake_http_client *c = h;
    if (!c) return ESP_FAIL;
    g_open_write_len = write_len;
    if (esp_transport_connect(c->transport, c->host, 443, c->timeout_ms) < 0) return ESP_FAIL;
    static const char hdr[] = "POST /cognitiveservices/v1 HTTP/1.1\r\n\r\n";
    int n = esp_transport_write(c->transport, hdr, (int)sizeof(hdr) - 1, c->timeout_ms);
    if (n <= 0) return ESP_FAIL;
    return ESP_OK;
}
int esp_http_client_write(esp_http_client_handle_t h, const char *buf, int len)
{
    struct fake_http_client *c = h;
    if (!c || len <= 0) return -1;
    if (len > 2) len = 2;   /* partial HTTP writes: the sender loops */
    int n = esp_transport_write(c->transport, buf, len, c->timeout_ms);
    if (n <= 0) return -1;
    g_http_write_calls++;
    return n;
}
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t h) { (void)h; return g_content_length; }
int esp_http_client_get_status_code(esp_http_client_handle_t h) { (void)h; return g_status; }
esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t h, int ms)
{
    struct fake_http_client *c = h;
    if (!c) return ESP_ERR_INVALID_ARG;
    g_timeouts[g_timeout_count++] = ms;
    return ESP_OK;
}
int esp_http_client_read(esp_http_client_handle_t h, char *buf, int len)
{
    (void)h;
    if (len > 3) len = 3;
    int call = g_read_calls++;
    if (call < 3) {
        for (int i = 0; i < len; i++) buf[i] = (char)('a' + call);
        return len;
    }
    if (call == 3) return 0;
    if (call == 4) return -ESP_ERR_HTTP_EAGAIN;
    if (call == 5) return -ESP_ERR_HTTP_INCOMPLETE_DATA;
    return 0;
}
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t h) { (void)h; return g_complete; }
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t h)
{
    struct fake_http_client *c = h;
    g_cleanup_calls++;
    if (c) {
        esp_transport_close(c->transport);
        free(c);
    }
    return ESP_OK;
}

static bool cancelled_cb(void *ctx) { return *(bool *)ctx; }
static void check(bool ok, const char *what)
{
    if (!ok) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
}

int main(void)
{
    static const char *body = "SSML body 0123456789 abcdefghijklmnopqrstuvwxyz";
    int status = 0;
    int64_t clen = 0;

    /* Normal request: staged contract, custom transport reuse, partial writes, reads. */
    reset_fakes();
    lambda_tts_transport_request_t req = {
        .url = "https://eastasia.tts.speech.microsoft.com/cognitiveservices/v1",
        .subscription_key = "fake-key-value",
        .content_type = "application/ssml+xml",
        .output_format = "audio-24khz-48kbitrate-mono-mp3",
        .body = body, .body_len = strlen(body), .timeout_ms = 4321,
        .is_cancelled = cancelled_cb, .cancel_ctx = &g_req_canceled,
        .status = &status, .content_length = &clen,
    };
    lambda_tts_transport_t *t = lambda_tts_transport_prepare(&req);
    check(t != NULL, "prepare succeeds");
    check(g_cfg_ok, "esp_http_client config");
    check(g_crt_attached, "certificate bundle attached to TLS transport");
    check(g_inner_connects == 0 && g_inner_writes == 0, "prepare does no network I/O");
    bool saw_key = false, saw_ctype = false, saw_fmt = false;
    for (int i = 0; i < g_header_count; i++) {
        if (!strcmp(g_headers[i], "Ocp-Apim-Subscription-Key") && !strcmp(g_values[i], "fake-key-value")) saw_key = true;
        if (!strcmp(g_headers[i], "Content-Type") && !strcmp(g_values[i], "application/ssml+xml")) saw_ctype = true;
        if (!strcmp(g_headers[i], "X-Microsoft-OutputFormat") &&
            !strcmp(g_values[i], "audio-24khz-48kbitrate-mono-mp3")) saw_fmt = true;
    }
    check(saw_key && saw_ctype && saw_fmt, "Azure headers set");
    check(lambda_tts_transport_connect(t) == LAMBDA_TTS_TRANSPORT_OK, "connect succeeds");
    check(g_inner_connects == 1 && !strcmp(g_host, "eastasia.tts.speech.microsoft.com") &&
          g_port == 443 && g_connect_timeout == 4321, "TLS transport connected to parsed host/port/timeout");
    check(lambda_tts_transport_send(t) == LAMBDA_TTS_TRANSPORT_OK, "send succeeds");
    check(g_inner_connects == 1, "send reuses the connected transport");
    check(g_open_write_len == (int)strlen(body), "POST content length");
    const char *hdr = "POST /cognitiveservices/v1 HTTP/1.1\r\n\r\n";
    size_t hdr_len = strlen(hdr);
    check(g_inner_written_len == hdr_len + strlen(body) &&
          !memcmp(g_inner_written, hdr, hdr_len) &&
          !memcmp(g_inner_written + hdr_len, body, strlen(body)),
          "request headers then body written (partial writes completed)");
    check(lambda_tts_transport_fetch_headers(t) == LAMBDA_TTS_TRANSPORT_OK, "fetch headers succeeds");
    check(status == 200 && clen == 321, "status and content length returned");
    uint8_t buf[16];
    check(lambda_tts_transport_read(t, buf, sizeof(buf), 77) == 3 && buf[0] == 'a', "data read");
    check(g_timeouts[0] == 77, "read timeout applied");
    check(lambda_tts_transport_read(t, buf, sizeof(buf), 77) == 3 && buf[0] == 'b', "second read");
    check(lambda_tts_transport_read(t, buf, sizeof(buf), 77) == 3 && buf[0] == 'c', "third read");
    check(lambda_tts_transport_read(t, buf, sizeof(buf), 77) == 0, "clean end");
    check(lambda_tts_transport_read(t, buf, sizeof(buf), 77) == LAMBDA_TTS_READ_TIMEOUT, "timeout mapped");
    check(lambda_tts_transport_read(t, buf, sizeof(buf), 77) == LAMBDA_TTS_READ_ERROR, "error mapped");
    check(lambda_tts_transport_complete(t), "complete mapped");
    lambda_tts_transport_close(t);
    check(g_cleanup_calls == 1 && g_inner_closes == 1 && g_inner_destroys == 1, "client and transport cleaned up once");

    /* Non-200 status is returned for the caller to close. */
    reset_fakes();
    g_status = 503;
    t = lambda_tts_transport_prepare(&req);
    check(t != NULL && lambda_tts_transport_connect(t) == LAMBDA_TTS_TRANSPORT_OK &&
          lambda_tts_transport_send(t) == LAMBDA_TTS_TRANSPORT_OK &&
          lambda_tts_transport_fetch_headers(t) == LAMBDA_TTS_TRANSPORT_OK,
          "non-200 request completes its stages");
    check(status == 503, "non-200 status returned for caller to close");
    lambda_tts_transport_close(t);

    /* Invalidation during connect sends no headers or body. */
    reset_fakes();
    status = 0; clen = 0; g_req_canceled = false;
    g_cancel_on_connect = true;
    t = lambda_tts_transport_prepare(&req);
    check(t != NULL, "prepare for cancel-on-connect");
    check(lambda_tts_transport_connect(t) == LAMBDA_TTS_TRANSPORT_CANCELLED, "connect reports cancellation");
    check(g_inner_connects == 1 && g_inner_writes == 0, "no request bytes after cancelled connect");
    lambda_tts_transport_close(t);

    /* Invalidation after connect but before send refuses headers and body. */
    reset_fakes();
    status = 0; clen = 0; g_req_canceled = false;
    t = lambda_tts_transport_prepare(&req);
    check(t != NULL && lambda_tts_transport_connect(t) == LAMBDA_TTS_TRANSPORT_OK, "connect before cancel");
    g_req_canceled = true;
    check(lambda_tts_transport_send(t) == LAMBDA_TTS_TRANSPORT_CANCELLED, "send reports cancellation");
    check(g_inner_writes == 0, "cancelled request writes no headers or body");
    lambda_tts_transport_close(t);

    /* Invalidation during body writes stops further bytes promptly. */
    reset_fakes();
    status = 0; clen = 0; g_req_canceled = false;
    g_cancel_on_write = 2;   /* header write is 1, first body write is 2 */
    t = lambda_tts_transport_prepare(&req);
    check(t != NULL && lambda_tts_transport_connect(t) == LAMBDA_TTS_TRANSPORT_OK, "connect before body cancel");
    check(lambda_tts_transport_send(t) == LAMBDA_TTS_TRANSPORT_CANCELLED, "mid-body cancel reported");
    check(g_inner_write_calls == 2 && g_inner_written_len == hdr_len + 2 &&
          g_inner_written_len < hdr_len + strlen(body), "body writes stop after cancellation");
    lambda_tts_transport_close(t);
    return 0;
}
"""


class LambdaTtsTransport(unittest.TestCase):
    def test_real_transport_stages_and_cancellation(self) -> None:
        cc = shlex.split(os.environ.get("CC", "cc"))
        if not cc or shutil.which(cc[0]) is None:
            raise unittest.SkipTest("C compiler not available")
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            inc = folder / "inc"
            inc.mkdir()
            (inc / "esp_err.h").write_text(
                "#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_FAIL -1\n"
                "#define ESP_ERR_INVALID_ARG 2\n#define ESP_ERR_HTTP_EAGAIN 0x7007\n"
                "#define ESP_ERR_HTTP_INCOMPLETE_DATA 0x700c\n")
            (inc / "esp_crt_bundle.h").write_text(
                '#pragma once\n#include "esp_err.h"\nesp_err_t esp_crt_bundle_attach(void *conf);\n')
            (inc / "esp_transport.h").write_text(r"""#pragma once
#include <stdbool.h>
#include "esp_err.h"
typedef struct esp_transport_item_t *esp_transport_handle_t;
typedef int (*connect_func)(esp_transport_handle_t t, const char *host, int port, int timeout_ms);
typedef int (*io_func)(esp_transport_handle_t t, const char *buffer, int len, int timeout_ms);
typedef int (*io_read_func)(esp_transport_handle_t t, char *buffer, int len, int timeout_ms);
typedef int (*trans_func)(esp_transport_handle_t t);
typedef int (*poll_func)(esp_transport_handle_t t, int timeout_ms);
esp_transport_handle_t esp_transport_init(void);
esp_err_t esp_transport_destroy(esp_transport_handle_t t);
esp_err_t esp_transport_set_context_data(esp_transport_handle_t t, void *data);
void *esp_transport_get_context_data(esp_transport_handle_t t);
esp_err_t esp_transport_set_func(esp_transport_handle_t t, connect_func connect, io_read_func read,
                                 io_func write, trans_func close, poll_func poll_read, poll_func poll_write,
                                 trans_func destroy);
esp_err_t esp_transport_set_default_port(esp_transport_handle_t t, int port);
int esp_transport_connect(esp_transport_handle_t t, const char *host, int port, int timeout_ms);
int esp_transport_write(esp_transport_handle_t t, const char *buffer, int len, int timeout_ms);
int esp_transport_read(esp_transport_handle_t t, char *buffer, int len, int timeout_ms);
int esp_transport_close(esp_transport_handle_t t);
int esp_transport_poll_read(esp_transport_handle_t t, int timeout_ms);
int esp_transport_poll_write(esp_transport_handle_t t, int timeout_ms);
""")
            (inc / "esp_transport_ssl.h").write_text(r"""#pragma once
#include "esp_err.h"
#include "esp_transport.h"
esp_transport_handle_t esp_transport_ssl_init(void);
void esp_transport_ssl_crt_bundle_attach(esp_transport_handle_t t, esp_err_t (*crt_bundle_attach)(void *conf));
""")
            (inc / "esp_http_client.h").write_text(r"""#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_transport.h"
typedef void *esp_http_client_handle_t;
typedef enum { HTTP_METHOD_GET, HTTP_METHOD_POST } esp_http_client_method_t;
typedef struct {
    const char *url;
    esp_http_client_method_t method;
    int timeout_ms;
    bool disable_auto_redirect;
    esp_err_t (*crt_bundle_attach)(void *conf);
    int buffer_size;
    int buffer_size_tx;
    esp_transport_handle_t transport;
} esp_http_client_config_t;
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg);
esp_err_t esp_http_client_set_header(esp_http_client_handle_t c, const char *k, const char *v);
esp_err_t esp_http_client_open(esp_http_client_handle_t c, int write_len);
int esp_http_client_write(esp_http_client_handle_t c, const char *buf, int len);
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t c);
int esp_http_client_get_status_code(esp_http_client_handle_t c);
esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t c, int ms);
int esp_http_client_read(esp_http_client_handle_t c, char *buf, int len);
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t c);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c);
""")
            (folder / "harness.c").write_text(TRANSPORT_HARNESS)
            binary = folder / "transport_harness"
            build = subprocess.run([
                *cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", *sanitizer_flags(),
                "-I", str(inc), "-I", str(COMP),
                str(COMP / "lambda_tts_transport.c"), str(folder / "harness.c"),
                *link_flags(), "-o", str(binary),
            ], capture_output=True, text=True)
            if build.returncode:
                raise AssertionError(build.stdout + build.stderr)
            ran = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
            self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)


class LambdaTtsConsoleWord(unittest.TestCase):
    """Compile the real muse_input.c console dispatch for both TTS builds and
    check the ESP-Iris bench line reaches the mp3test word only when enabled."""

    FAKE_HEADERS = [
        "esp_attr.h", "esp_err.h", "esp_heap_caps.h", "esp_log.h", "esp_system.h", "esp_timer.h",
        "esp_codec_dev.h", "lvgl.h", "driver/gpio.h", "nvs.h", "nvs_flash.h",
        "freertos/FreeRTOS.h", "freertos/task.h", "freertos/queue.h",
        "freertos/idf_additions.h", "freertos/semphr.h", "muse_restart.h", "muse_bootguard.h",
        "muse_wdt.h", "muse_stack.h", "muse_local_press.h",
    ]

    def test_mp3test_console_word_is_gated_by_lambda_tts(self) -> None:
        cc = shlex.split(os.environ.get("CC", "cc"))
        if not cc or shutil.which(cc[0]) is None:
            raise unittest.SkipTest("C compiler not available")
        mg = ROOT / "components" / "muse_gadget_ble"
        darwin = sys.platform == "darwin"
        link_gc = ["-Wl,-dead_strip"] if darwin else ["-Wl,--gc-sections"]
        no_pie = [] if darwin else ["-no-pie"]
        with tempfile.TemporaryDirectory() as tmp:
            stage = Path(tmp) / "stage"
            stage.mkdir()
            for source in MUSE.glob("*.h"):
                shutil.copyfile(source, stage / source.name)
            for name in ("muse_input.c",):
                shutil.copyfile(MUSE / name, stage / name)
            shutil.copyfile(ROOT / "tests" / "muse_ptt_ui_fakes.h", stage / "muse_ptt_ui_fakes.h")
            for name in self.FAKE_HEADERS:
                path = stage / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text('#include "muse_ptt_ui_fakes.h"\n')
            (stage / "sdkconfig.h").write_text(
                "#pragma once\n"
                "#define CONFIG_MUSE_BOARD_M5STACK_STOPWATCH 0\n"
                "#define CONFIG_MUSE_BOARD_M5STACK_STOPWATCH_FAMILY 0\n"
                "#define CONFIG_MUSE_BOARD_AI_PASSPORT 0\n"
                "#define CONFIG_MUSE_REALTIME_VOICE 0\n"
                "#define CONFIG_MUSE_REALTIME_VOICE_CALL_HOOKS 0\n"
                "#define CONFIG_MUSE_VOICE_NOTE_TOGGLE 0\n"
                "#define CONFIG_MUSE_VOICE_SESSION 0\n"
                "#define CONFIG_SPIRAM 0\n"
                "#define CONFIG_MUSE_RESEND_NOTES 0\n"
                "#define CONFIG_MUSE_RESEND_NOTES_MAX 3\n"
                "#define CONFIG_MUSE_RESEND_NOTES_KB 1024\n"
                "#define CONFIG_MUSE_DEFAULT_VOLUME 20\n"
                "#define CONFIG_MUSE_BRIGHTNESS_FLOOR 0\n"
                "#define CONFIG_MUSE_GADGET_BLE_AUDIO 0\n")
            for enabled in (0, 1):
                binary = stage / f"input_{enabled}"
                command = [
                    *cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", "-Wno-unused-variable", "-Wno-unused-function",
                    "-ffunction-sections", "-fdata-sections", *link_gc,
                    "-g", "-O1", *sanitizer_flags(), *no_pie,
                    "-include", str(ROOT / "tests" / "host_compat.h"),
                    f"-DCONFIG_LAMBDA_TTS_ENABLE={enabled}",
                    "-I", str(stage), "-I", str(mg / "include"),
                    str(ROOT / "tests" / "muse_ptt_input_harness.c"),
                    str(MUSE / "muse_mic_ring.c"), str(MUSE / "muse_charged.c"),
                    *link_flags(), "-o", str(binary),
                ]
                built = subprocess.run(command, capture_output=True, text=True)
                if built.returncode:
                    raise AssertionError(built.stdout + built.stderr)
                env = {**os.environ, "ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1",
                       "UBSAN_OPTIONS": "halt_on_error=1:print_stacktrace=1"}
                ran = subprocess.run([str(binary), "40"], capture_output=True, text=True,
                                     timeout=10, env=env)
                self.assertEqual(ran.returncode, 0,
                                 f"CONFIG_LAMBDA_TTS_ENABLE={enabled}: {ran.stdout}{ran.stderr}")


def parse_overlay(path: Path) -> dict[str, str]:
    settings: dict[str, str] = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        settings[key.strip()] = value.strip()
    return settings


class LambdaTtsBuildConfig(unittest.TestCase):
    def test_kconfig_defaults_off_and_overlay_has_no_key(self) -> None:
        kconfig = (COMP / "Kconfig").read_text()
        self.assertIn("config LAMBDA_TTS_ENABLE", kconfig)
        self.assertIn("depends on MUSE_ENABLED && MUSE_VOICE_SESSION", kconfig)
        self.assertNotRegex(kconfig, r"(?m)^\s*depends on MUSE_STACKS_IN_PSRAM\s*$")
        self.assertIn("default n", kconfig)
        self.assertIn('default "eastasia"', kconfig)
        self.assertIn('default "zh-HK-WanLungNeural"', kconfig)
        self.assertIn("config LAMBDA_TTS_AZURE_KEY", kconfig)
        overlay = (ROOT / "devices" / "sdkconfig.lambda-driver").read_text()
        self.assertIn("CONFIG_LAMBDA_TTS_ENABLE=y", overlay)
        self.assertIn('CONFIG_LAMBDA_TTS_AZURE_REGION="eastasia"', overlay)
        self.assertIn('CONFIG_LAMBDA_TTS_AZURE_VOICE="zh-HK-WanLungNeural"', overlay)
        self.assertNotIn("CONFIG_LAMBDA_TTS_AZURE_KEY", overlay)
        self.assertNotIn(".mav", overlay)

    def test_overlay_enables_tts_without_forcing_global_psram_stacks(self) -> None:
        overlay = parse_overlay(ROOT / "devices" / "sdkconfig.lambda-driver")
        self.assertEqual(overlay.get("CONFIG_LAMBDA_TTS_ENABLE"), "y")
        self.assertNotEqual(
            overlay.get("CONFIG_MUSE_STACKS_IN_PSRAM"), "y",
            "the global MUSE_STACKS_IN_PSRAM option moves unrelated Mosaico boot and "
            "session tasks to PSRAM and crash-loops this board; lambda_tts allocates "
            "its own worker stacks in PSRAM")

    def test_overlay_keeps_builtin_avatar_only(self) -> None:
        overlay = parse_overlay(ROOT / "devices" / "sdkconfig.lambda-driver")
        self.assertNotEqual(overlay.get("CONFIG_MUSE_AVATAR_SYNC"), "y")
        self.assertNotEqual(overlay.get("CONFIG_MUSE_AVATAR_ANIMATIONS"), "y")
        self.assertNotEqual(overlay.get("CONFIG_MUSE_STATIC_BUFFERS_IN_PSRAM"), "y")
        self.assertNotIn("CONFIG_MUSE_AVATAR_ANIMATIONS_PACK", overlay)
        self.assertNotIn("CONFIG_LAMBDA_TTS_AZURE_KEY", overlay)

    def test_cmake_gates_sources_and_warns_on_empty_key(self) -> None:
        cmake = shutil.which("cmake")
        if not cmake:
            self.skipTest("cmake not available")
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            out = folder / "srcs.txt"
            script = folder / "check.cmake"
            script.write_text(
                'function(idf_component_register)\n'
                f'  file(WRITE "{out}" "${{ARGN}}")\n'
                'endfunction()\n'
                'include("' + str(COMP / "CMakeLists.txt") + '")\n')
            def run(enabled: str, key: str):
                result = subprocess.run(
                    [cmake, f"-DCONFIG_LAMBDA_TTS_ENABLE={enabled}",
                     f"-DCONFIG_LAMBDA_TTS_AZURE_KEY={key}", "-P", str(script)],
                    capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stderr)
                return out.read_text() if out.exists() else "", result.stderr

            srcs_off, err_off = run("", "")
            self.assertNotIn("lambda_tts.c", srcs_off)
            self.assertNotIn("CONFIG_LAMBDA_TTS_AZURE_KEY is empty", err_off)
            srcs_empty, err_empty = run("1", "")
            self.assertIn("lambda_tts.c", srcs_empty)
            self.assertIn("lambda_tts_transport.c", srcs_empty)
            self.assertIn("CONFIG_LAMBDA_TTS_AZURE_KEY is empty", err_empty)
            srcs_key, err_key = run("1", "fake-key")
            self.assertIn("lambda_tts.c", srcs_key)
            self.assertNotIn("CONFIG_LAMBDA_TTS_AZURE_KEY is empty", err_key)

    def test_main_registers_provider_before_muse_session(self) -> None:
        main = (ROOT / "main" / "main.c").read_text()
        app = main[main.index("void app_main"):]
        guarded = app[app.index("#if CONFIG_LAMBDA_TTS_ENABLE"):]
        self.assertIn("lambda_tts_register();", guarded)
        self.assertLess(guarded.index("lambda_tts_register();"), guarded.index("muse_glue_start();"))
        cmake = (ROOT / "main" / "CMakeLists.txt").read_text()
        body = cmake[cmake.index("set(GADGET_REQUIRES"):]
        self.assertIn("lambda_tts", body.split("\n)", 1)[0])


if __name__ == "__main__":
    unittest.main()
