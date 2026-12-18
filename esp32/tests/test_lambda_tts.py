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

"""The real lambda_tts provider through muse_tts_provider_t, against a fake
HTTP transport behind the component's internal transport seam. No board,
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
#define TEST_EXPECTED_SSML @EXPECTED_SSML@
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
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t TickType_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
struct test_task {
    pthread_t thread;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    unsigned notify;
    void (*fn)(void *);
    void *arg;
};
typedef struct test_task *TaskHandle_t;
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
BaseType_t xTaskCreateWithCaps(void (*fn)(void *), const char *name, uint32_t stack,
                               void *arg, UBaseType_t prio, TaskHandle_t *out, uint32_t caps)
{
    (void)name; (void)stack; (void)prio; (void)caps;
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
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_DEFAULT 4
#define MALLOC_CAP_INTERNAL 8
void *heap_caps_malloc_prefer(size_t n, size_t nr, ...)
{
    (void)nr;
    return malloc(n);
}
void heap_caps_free(void *p) { free(p); }
int64_t esp_timer_get_time(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}
static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

/* ---- Fake HTTP transport ------------------------------------------------- */
enum {
    S_BASIC, S_STATUS_FAIL, S_CONNECT_FAIL, S_AFTER_AUDIO_FAIL, S_STALL, S_TOTAL,
    S_INCOMPLETE, S_CANCEL, S_RESTART, S_BACKPRESSURE, S_NO_KEY,
};

struct lambda_tts_transport {
    int kind;
    int read_calls;
    int tag;
    bool complete;
    size_t chunk_off;
    size_t chunk_index;
};

static int g_scenario;
static int g_opens, g_closes;
static char g_url[256], g_key[512], g_ctype[64], g_format[64], g_body[8192];
static size_t g_body_len;
static char g_events[2048];
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static int g_release;

static const uint8_t *g_chunks[8];
static size_t g_chunk_lens[8];
static int g_chunk_count;
static uint8_t g_bp_data[400];

static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!cap) return;
    snprintf(dst, cap, "%s", src ? src : "");
}
static void event(const char *s)
{
    pthread_mutex_lock(&g_mu);
    size_t have = strlen(g_events);
    snprintf(g_events + have, sizeof(g_events) - have, "%s", s);
    pthread_mutex_unlock(&g_mu);
}
static int open_count(void) { pthread_mutex_lock(&g_mu); int n = g_opens; pthread_mutex_unlock(&g_mu); return n; }
static int close_count(void) { pthread_mutex_lock(&g_mu); int n = g_closes; pthread_mutex_unlock(&g_mu); return n; }
static void events_copy(char *out, size_t cap)
{
    pthread_mutex_lock(&g_mu);
    snprintf(out, cap, "%s", g_events);
    pthread_mutex_unlock(&g_mu);
}

lambda_tts_transport_t *lambda_tts_transport_open(const lambda_tts_transport_request_t *req)
{
    int tag = 0;
    if (strstr(req->body ? req->body : "", "FIRST")) tag = 1;
    else if (strstr(req->body ? req->body : "", "SECOND")) tag = 2;
    pthread_mutex_lock(&g_mu);
    g_opens++;
    int opens = g_opens;
    copy_str(g_url, sizeof(g_url), req->url);
    copy_str(g_key, sizeof(g_key), req->subscription_key);
    copy_str(g_ctype, sizeof(g_ctype), req->content_type);
    copy_str(g_format, sizeof(g_format), req->output_format);
    size_t n = req->body_len < sizeof(g_body) - 1 ? req->body_len : sizeof(g_body) - 1;
    memcpy(g_body, req->body, n);
    g_body[n] = '\0';
    g_body_len = req->body_len;
    size_t have = strlen(g_events);
    if (tag == 1) snprintf(g_events + have, sizeof(g_events) - have, "O1");
    else if (tag == 2) snprintf(g_events + have, sizeof(g_events) - have, "O2");
    else snprintf(g_events + have, sizeof(g_events) - have, "O%d", opens);
    pthread_mutex_unlock(&g_mu);

    if (g_scenario == S_CONNECT_FAIL) {
        event("X");
        return NULL;
    }
    struct lambda_tts_transport *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->kind = g_scenario;
    t->tag = tag;
    *req->status = 200;
    *req->content_length = 0;
    if (g_scenario == S_STATUS_FAIL) {
        *req->status = 503;
        t->tag = tag;
        return t;
    }
    if (g_scenario == S_INCOMPLETE) {
        *req->content_length = 10;
    }
    return t;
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
            while (!g_release) pthread_cond_wait(&g_cv, &g_mu);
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
            while (!g_release) pthread_cond_wait(&g_cv, &g_mu);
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
    if (t && t->tag == 1) event("C1");
    else if (t && t->tag == 2) event("C2");
    else event("C");
    pthread_mutex_lock(&g_mu);
    g_closes++;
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

static const muse_tts_provider_t *init_provider(void)
{
    lambda_tts_register();
    lambda_tts_register();
    CHECK(g_set_calls == 1, "provider registered once");
    CHECK(g_provider && g_provider->start && g_provider->read && g_provider->state && g_provider->cancel,
          "provider callbacks");
    return g_provider;
}

static void release_gate(void)
{
    pthread_mutex_lock(&g_mu);
    g_release = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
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
    const muse_tts_provider_t *p = init_provider();
    CHECK(p->start(TEST_TEXT), "start accepts the reply");
    CHECK(p->state() == MUSE_TTS_RUNNING, "RUNNING right after start");

    uint8_t got[64];
    size_t n = 0;
    for (int i = 0; i < 1000 && n < sizeof(c1); i++) {
        n += p->read(got + n, sizeof(got) - n);
        usleep(1000);
    }
    CHECK(n == sizeof(c1) && !memcmp(got, c1, sizeof(c1)), "first chunk delivered");
    CHECK(p->state() == MUSE_TTS_RUNNING, "RUNNING while the second chunk is held");

    release_gate();
    CHECK(wait_state(p, MUSE_TTS_DONE, 1000), "DONE after the response ends");
    uint8_t got2[64];
    size_t m = 0;
    for (int i = 0; i < 1000 && m < sizeof(c2); i++) {
        m += p->read(got2 + m, sizeof(got2) - m);
        usleep(1000);
    }
    CHECK(m == sizeof(c2) && !memcmp(got2, c2, sizeof(c2)), "second chunk delivered");
    CHECK(p->read(got2, sizeof(got2)) == 0, "no bytes after DONE drains");

    CHECK(!strcmp(g_url, TEST_URL), "Azure endpoint URL");
    CHECK(!strcmp(g_key, TEST_KEY), "subscription key header value");
    CHECK(!strcmp(g_ctype, TEST_CONTENT_TYPE), "SSML content type");
    CHECK(!strcmp(g_format, TEST_OUTPUT_FORMAT), "24 kHz 48 kbps mono MP3 output format");
    CHECK(g_body_len == strlen(TEST_EXPECTED_SSML), "SSML length");
    CHECK(!strcmp(g_body, TEST_EXPECTED_SSML), "verbatim escaped SSML");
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
    CHECK(open_count() == 1, "one request attempted");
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
    size_t n = 0;
    for (int i = 0; i < 1000 && n < sizeof(part); i++) {
        n += p->read(b + n, sizeof(b) - n);
        usleep(1000);
    }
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
    size_t n = 0;
    for (int i = 0; i < 1000 && n < sizeof(part); i++) {
        n += p->read(b + n, sizeof(b) - n);
        usleep(1000);
    }
    CHECK(n == sizeof(part) && !memcmp(b, part, sizeof(part)), "partial audio retained before early end");
    CHECK(p->read(b, sizeof(b)) == 0, "partial audio is all there is");
    check_logs_clean("reply text");
    return 0;
}

static int scenario_cancel(void)
{
    static const uint8_t first[] = {0xff, 0xfb, 3, 4};
    const muse_tts_provider_t *p = init_provider();
    CHECK(p->start("reply text"), "start accepts the reply");
    uint8_t b[16];
    size_t n = 0;
    for (int i = 0; i < 1000 && n < sizeof(first); i++) {
        n += p->read(b + n, sizeof(b) - n);
        usleep(1000);
    }
    CHECK(n == sizeof(first) && !memcmp(b, first, sizeof(first)), "first chunk before cancel");
    CHECK(open_count() == 1, "request open before cancel");
    p->cancel();
    CHECK(p->state() == MUSE_TTS_IDLE, "cancel returns to IDLE");
    CHECK(p->read(b, sizeof(b)) == 0, "cancel clears buffered bytes");
    release_gate();   /* old worker read now returns more old-generation bytes */
    for (int i = 0; i < 1000 && close_count() < 1; i++) usleep(1000);
    CHECK(close_count() >= 1, "old request is closed");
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
    for (int i = 0; i < 1000 && open_count() < 1; i++) usleep(1000);
    CHECK(open_count() == 1, "first request open");
    int64_t t0 = now_ms();
    CHECK(p->start("SECOND reply"), "new start accepted while old request winds down");
    int64_t start_ms = now_ms() - t0;
    CHECK(start_ms < 50, "start does not block on the old request");
    CHECK(wait_state(p, MUSE_TTS_DONE, 1000), "new request completes");
    uint8_t b[16];
    size_t n = 0;
    for (int i = 0; i < 1000 && n < 2; i++) {
        size_t got = p->read(b + n, sizeof(b) - n);
        n += got;
        if (got) CHECK(n <= 2 && b[0] == 0x42 && b[1] == 0x42, "only new-generation bytes");
        usleep(1000);
    }
    CHECK(n == 2 && b[0] == 0x42 && b[1] == 0x42, "new request bytes delivered");
    char ev[sizeof(g_events)];
    events_copy(ev, sizeof(ev));
    CHECK(strstr(ev, "O1") && strstr(ev, "C1") && strstr(ev, "O2"), "old closes before new opens");
    CHECK(strstr(ev, "O1") < strstr(ev, "C1") && strstr(ev, "C1") < strstr(ev, "O2"), "request order");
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
    CHECK(close_count() == 1, "request closed once");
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
    CHECK(open_count() == 0, "no request sent without a key");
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
typedef struct { int unused; } portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED { 0 }
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
void test_enter_critical(portMUX_TYPE *m);
void test_exit_critical(portMUX_TYPE *m);
#define portENTER_CRITICAL(m) test_enter_critical(m)
#define portEXIT_CRITICAL(m) test_exit_critical(m)
''',
    "freertos/task.h": r'''#pragma once
#include "freertos/FreeRTOS.h"
typedef void (*TaskFunction_t)(void *);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
BaseType_t xTaskCreateWithCaps(TaskFunction_t fn, const char *name, uint32_t stack, void *arg,
                               UBaseType_t prio, TaskHandle_t *out, uint32_t caps);
void vTaskDelay(TickType_t ticks);
void xTaskNotifyGive(TaskHandle_t task);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait);
''',
    "freertos/idf_additions.h": '#pragma once\n#include "freertos/task.h"\n',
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
        folder = Path(cls.tmp.name)

        harness = HARNESS
        for name, value in (("@TEXT@", c_str(TEXT)), ("@KEY@", c_str(KEY)),
                            ("@EXPECTED_SSML@", c_str(EXPECTED_SSML)), ("@URL@", c_str(URL)),
                            ("@CONTENT_TYPE@", c_str(CONTENT_TYPE)), ("@OUTPUT_FORMAT@", c_str(OUTPUT_FORMAT))):
            harness = harness.replace(name, value)
        (folder / "harness.c").write_text(harness)

        def build(name: str, key: str) -> Path:
            inc = folder / f"inc-{name}"
            for hname, text in HEADERS.items():
                p = inc / hname
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text(text)
            (inc / "sdkconfig.h").write_text(
                '#define CONFIG_LAMBDA_TTS_ENABLE 1\n'
                '#define CONFIG_LAMBDA_TTS_AZURE_REGION "eastasia"\n'
                '#define CONFIG_LAMBDA_TTS_AZURE_VOICE "zh-HK-WanLungNeural"\n'
                f'#define CONFIG_LAMBDA_TTS_AZURE_KEY "{key}"\n')
            binary = folder / f"lambda_tts_{name}"
            result = subprocess.run([
                *cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", *sanitizer_flags(), "-pthread",
                "-DLAMBDA_TTS_RING_BYTES=128",
                "-DLAMBDA_TTS_HTTP_TOTAL_TIMEOUT_MS=400",
                "-DLAMBDA_TTS_HTTP_STALL_TIMEOUT_MS=120",
                "-DLAMBDA_TTS_HTTP_POLL_MS=10",
                "-I", str(inc), "-I", str(MUSE), "-I", str(COMP),
                str(COMP / "lambda_tts.c"), str(folder / "harness.c"),
                "-o", str(binary),
            ], capture_output=True, text=True)
            if result.returncode:
                raise AssertionError(result.stdout + result.stderr)
            return binary

        cls.binary = build("key", KEY)
        cls.binary_nokey = build("nokey", "")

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

    def test_ring_buffer_backpressure_and_drain(self) -> None:
        self.run_scenario("backpressure")

    def test_missing_key_warns_and_declines(self) -> None:
        self.run_scenario("no_key", self.binary_nokey)

    def test_real_transport_maps_http_client_contract(self) -> None:
        cc = shlex.split(os.environ.get("CC", "cc"))
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            inc = folder / "inc"
            inc.mkdir()
            (inc / "esp_err.h").write_text(
                "#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_ERR_INVALID_ARG 2\n"
                "#define ESP_ERR_HTTP_EAGAIN 0x7007\n#define ESP_ERR_HTTP_INCOMPLETE_DATA 0x700c\n")
            (inc / "esp_crt_bundle.h").write_text(
                '#pragma once\n#include "esp_err.h"\nesp_err_t esp_crt_bundle_attach(void *conf);\n')
            (inc / "esp_http_client.h").write_text(r"""#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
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
            harness = TRANSPORT_HARNESS
            # The fake config callback returns const char *; match the header declaration.
            (folder / "harness.c").write_text(harness)
            binary = folder / "transport_harness"
            build = subprocess.run([
                *cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", *sanitizer_flags(),
                "-I", str(inc), "-I", str(COMP),
                str(COMP / "lambda_tts_transport.c"), str(folder / "harness.c"),
                "-o", str(binary),
            ], capture_output=True, text=True)
            if build.returncode:
                raise AssertionError(build.stdout + build.stderr)
            ran = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
            self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)


TRANSPORT_HARNESS = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lambda_tts_transport.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"

static char g_url[256], g_headers[8][128], g_values[8][512];
static int g_header_count, g_status, g_timeouts[8], g_timeout_count;
static int64_t g_content_length;
static int g_open_write_len, g_cleaned, g_read_calls, g_complete, g_body_written;
static char g_body[1024];

esp_err_t esp_crt_bundle_attach(void *conf) { (void)conf; return ESP_OK; }

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg)
{
    snprintf(g_url, sizeof(g_url), "%s", cfg->url);
    g_open_write_len = -999;   /* record config until open sets it */
    g_cleaned = 0; g_header_count = 0; g_timeout_count = 0; g_read_calls = 0; g_body_written = 0;
    if (cfg->method != HTTP_METHOD_POST) return NULL;
    if (!cfg->disable_auto_redirect) return NULL;
    if (cfg->crt_bundle_attach != esp_crt_bundle_attach) return NULL;
    if (cfg->timeout_ms != 4321) return NULL;
    if (cfg->buffer_size <= 0 || cfg->buffer_size_tx <= 0) return NULL;
    return (esp_http_client_handle_t)1;
}
esp_err_t esp_http_client_set_header(esp_http_client_handle_t c, const char *k, const char *v)
{
    if (!c || !k || !v || g_header_count >= 8) return 1;
    snprintf(g_headers[g_header_count], sizeof(g_headers[0]), "%s", k);
    snprintf(g_values[g_header_count], sizeof(g_values[0]), "%s", v);
    g_header_count++;
    return ESP_OK;
}
esp_err_t esp_http_client_open(esp_http_client_handle_t c, int write_len)
{
    (void)c;
    g_open_write_len = write_len;
    return ESP_OK;
}
int esp_http_client_write(esp_http_client_handle_t c, const char *buf, int len)
{
    (void)c;
    if (len > 2) len = 2;   /* partial writes are completed by the loop */
    memcpy(g_body + g_body_written, buf, (size_t)len);
    g_body_written += len;
    return len;
}
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t c) { (void)c; return g_content_length; }
int esp_http_client_get_status_code(esp_http_client_handle_t c) { (void)c; return g_status; }
esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t c, int ms)
{
    if (!c) return ESP_ERR_INVALID_ARG;
    g_timeouts[g_timeout_count++] = ms;
    return ESP_OK;
}
int esp_http_client_read(esp_http_client_handle_t c, char *buf, int len)
{
    (void)c;
    int call = g_read_calls++;
    if (call == 3) return 0;
    if (call == 4) return -ESP_ERR_HTTP_EAGAIN;
    if (call == 5) return -ESP_ERR_HTTP_INCOMPLETE_DATA;
    if (call >= 6) return 0;
    if (len > 3) len = 3;
    for (int i = 0; i < len; i++) buf[i] = (char)('a' + call);
    return len;
}
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t c) { (void)c; return g_complete; }
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c) { (void)c; g_cleaned++; return ESP_OK; }

static void check(bool ok, const char *what) { if (!ok) { fprintf(stderr, "FAIL: %s\n", what); exit(1); } }
int main(void)
{
    const char *body = "SSML body";
    int status = 0;
    int64_t clen = 0;
    g_status = 200;
    g_content_length = 321;
    g_complete = 1;
    lambda_tts_transport_request_t req = {
        .url = "https://eastasia.tts.speech.microsoft.com/cognitiveservices/v1",
        .subscription_key = "fake-key-value",
        .content_type = "application/ssml+xml",
        .output_format = "audio-24khz-48kbitrate-mono-mp3",
        .body = body, .body_len = strlen(body), .timeout_ms = 4321,
        .status = &status, .content_length = &clen,
    };
    lambda_tts_transport_t *t = lambda_tts_transport_open(&req);
    check(t != NULL, "open succeeds");
    check(!strcmp(g_url, req.url), "URL passed to esp_http_client");
    check(g_open_write_len == (int)strlen(body), "POST content length");
    check(g_body_written == (int)strlen(body) && !memcmp(g_body, body, strlen(body)), "body written with partial writes");
    check(status == 200 && clen == 321, "status and content length returned");
    bool saw_key = false, saw_ctype = false, saw_fmt = false;
    for (int i = 0; i < g_header_count; i++) {
        if (!strcmp(g_headers[i], "Ocp-Apim-Subscription-Key") && !strcmp(g_values[i], "fake-key-value")) saw_key = true;
        if (!strcmp(g_headers[i], "Content-Type") && !strcmp(g_values[i], "application/ssml+xml")) saw_ctype = true;
        if (!strcmp(g_headers[i], "X-Microsoft-OutputFormat") &&
            !strcmp(g_values[i], "audio-24khz-48kbitrate-mono-mp3")) saw_fmt = true;
    }
    check(saw_key && saw_ctype && saw_fmt, "Azure headers set");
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
    check(g_cleaned == 1, "client cleaned up once");
    /* connection/header failure returns NULL */
    g_read_calls = 0;
    g_status = 503;
    t = lambda_tts_transport_open(&req);
    check(t != NULL && status == 503, "non-200 status returned for caller to close");
    lambda_tts_transport_close(t);
    return 0;
}
"""


class LambdaTtsWiring(unittest.TestCase):
    def test_kconfig_defaults_off_and_overlay_has_no_key(self) -> None:
        kconfig = (COMP / "Kconfig").read_text()
        self.assertIn("config LAMBDA_TTS_ENABLE", kconfig)
        self.assertRegex(kconfig, r"config LAMBDA_TTS_ENABLE\n\s+bool[^\n]*\n\s+depends on MUSE_ENABLED && MUSE_VOICE_SESSION\n\s+default n")
        self.assertRegex(kconfig, r'config LAMBDA_TTS_AZURE_REGION\n\s+string[^\n]*\n\s+default "eastasia"')
        self.assertRegex(kconfig, r'config LAMBDA_TTS_AZURE_VOICE\n\s+string[^\n]*\n\s+default "zh-HK-WanLungNeural"')
        self.assertIn("config LAMBDA_TTS_AZURE_KEY", kconfig)
        overlay = (ROOT / "devices" / "sdkconfig.lambda-driver").read_text()
        self.assertIn("CONFIG_LAMBDA_TTS_ENABLE=y", overlay)
        self.assertIn('CONFIG_LAMBDA_TTS_AZURE_REGION="eastasia"', overlay)
        self.assertIn('CONFIG_LAMBDA_TTS_AZURE_VOICE="zh-HK-WanLungNeural"', overlay)
        self.assertNotIn("CONFIG_LAMBDA_TTS_AZURE_KEY", overlay)

    def test_provider_registers_before_muse_start_and_mp3test_word_exists(self) -> None:
        main = (ROOT / "main" / "main.c").read_text()
        self.assertIn("#if CONFIG_LAMBDA_TTS_ENABLE\n    lambda_tts_register();", main)
        self.assertLess(main.index("lambda_tts_register();"), main.index("muse_glue_start();"))
        cmake = (ROOT / "main" / "CMakeLists.txt").read_text()
        self.assertIn("    lambda_tts\n", cmake)
        inp = (ROOT / "components" / "muse" / "muse_input.c").read_text()
        self.assertIn('if (whole && !strcmp(line, "mp3test")) {\n        muse_voice_request_mp3test();\n        return true;\n    }', inp)
        self.assertIn("return console_command(line, true);", inp)


if __name__ == "__main__":
    unittest.main()
