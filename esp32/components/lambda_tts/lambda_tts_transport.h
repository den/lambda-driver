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

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Internal staged transport seam for the Azure provider's HTTPS POST. The
 * production implementation lives in lambda_tts_transport.c; host tests
 * replace these functions with a scripted transport.
 *
 * The stages let the provider check a request's generation before each part
 * of the exchange and let the transport observe cancellation before it sends
 * request headers or further body chunks:
 *   prepare       validate/allocate and stage headers; no network I/O
 *   connect       establish the TLS connection (blocks up to timeout_ms)
 *   send          send HTTP request headers and body
 *   fetch_headers read the response headers and fill status/content_length
 */
typedef struct lambda_tts_transport lambda_tts_transport_t;

#define LAMBDA_TTS_READ_TIMEOUT (-1)   /* no data before the poll timeout */
#define LAMBDA_TTS_READ_ERROR   (-2)   /* connection/TLS/read failure */

typedef bool (*lambda_tts_transport_cancelled_fn)(void *ctx);

typedef enum {
    LAMBDA_TTS_TRANSPORT_OK = 0,
    LAMBDA_TTS_TRANSPORT_FAILED,     /* connection/TLS/request error */
    LAMBDA_TTS_TRANSPORT_CANCELLED,  /* invalidated before/while transmitting */
} lambda_tts_transport_result_t;

typedef struct {
    const char *url;
    const char *subscription_key;
    const char *content_type;
    const char *output_format;
    const char *body;
    size_t body_len;
    int timeout_ms;             /* connect/request timeout */
    lambda_tts_transport_cancelled_fn is_cancelled;  /* may be NULL */
    void *cancel_ctx;
    int *status;                /* HTTP status once fetch_headers succeeds */
    int64_t *content_length;    /* known body length, or 0 when unknown/chunked */
} lambda_tts_transport_request_t;

/* Stage 1: validate the request and allocate a handle; no network I/O. */
lambda_tts_transport_t *lambda_tts_transport_prepare(const lambda_tts_transport_request_t *req);
/* Stage 2: connect to the server. Never sends request headers or body; returns
 * CANCELLED if is_cancelled becomes true before or during the connection. */
lambda_tts_transport_result_t lambda_tts_transport_connect(lambda_tts_transport_t *t);
/* Stage 3: send request headers and body. Checks is_cancelled before headers
 * and during body writes, so a stale request stops transmitting promptly. */
lambda_tts_transport_result_t lambda_tts_transport_send(lambda_tts_transport_t *t);
/* Stage 4: read response headers, filling *status and *content_length. */
lambda_tts_transport_result_t lambda_tts_transport_fetch_headers(lambda_tts_transport_t *t);
/* >0 bytes read, 0 clean end of body, LAMBDA_TTS_READ_TIMEOUT or
 * LAMBDA_TTS_READ_ERROR. Blocks for at most timeout_ms. */
int lambda_tts_transport_read(lambda_tts_transport_t *t, uint8_t *buf, size_t len, int timeout_ms);
/* Whether the response body completed per HTTP framing. */
bool lambda_tts_transport_complete(const lambda_tts_transport_t *t);
void lambda_tts_transport_close(lambda_tts_transport_t *t);

#ifdef __cplusplus
}
#endif
