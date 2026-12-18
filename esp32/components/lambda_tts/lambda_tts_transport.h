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

/* Internal transport seam for the Azure provider's HTTPS POST. The
 * production implementation lives in lambda_tts_transport.c; host tests
 * replace these four functions with a scripted transport. */
typedef struct lambda_tts_transport lambda_tts_transport_t;

#define LAMBDA_TTS_READ_TIMEOUT (-1)   /* no data before the poll timeout */
#define LAMBDA_TTS_READ_ERROR   (-2)   /* connection/TLS/read failure */

typedef struct {
    const char *url;
    const char *subscription_key;
    const char *content_type;
    const char *output_format;
    const char *body;
    size_t body_len;
    int timeout_ms;             /* connect/request timeout */
    int *status;                /* HTTP status once open succeeds */
    int64_t *content_length;    /* known body length, or 0 when unknown/chunked */
} lambda_tts_transport_request_t;

/* Sends the request and fetches the response headers. Returns NULL on
 * connection/TLS/request failure; a non-200 status is returned in a handle
 * so the caller can close it and log only the status. */
lambda_tts_transport_t *lambda_tts_transport_open(const lambda_tts_transport_request_t *req);
/* >0 bytes read, 0 clean end of body, LAMBDA_TTS_READ_TIMEOUT or
 * LAMBDA_TTS_READ_ERROR. Blocks for at most timeout_ms. */
int lambda_tts_transport_read(lambda_tts_transport_t *t, uint8_t *buf, size_t len, int timeout_ms);
/* Whether the response body completed per HTTP framing. */
bool lambda_tts_transport_complete(const lambda_tts_transport_t *t);
void lambda_tts_transport_close(lambda_tts_transport_t *t);

#ifdef __cplusplus
}
#endif
