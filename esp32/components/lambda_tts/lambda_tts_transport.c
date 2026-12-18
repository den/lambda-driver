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

/* Direct HTTPS POST for lambda_tts through ESP-IDF's esp_http_client:
 * certificate bundle verification, no automatic redirects, streaming reads.
 * The provider owns timeouts and never logs the key or request body.
 *
 * The HTTP client is given a thin cancellable transport wrapper around the
 * TLS transport. The wrapper refuses to connect, write or read once the
 * request is invalidated, so cancelling while a connect is blocked never lets
 * stale request headers or body bytes go out afterwards. */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_err.h"
#include "esp_http_client.h"
#include "esp_transport.h"
#include "esp_transport_ssl.h"

#include "lambda_tts_transport.h"

#define RX_BUFFER 2048
#define TX_BUFFER 2048
#define BODY_CHUNK 256

typedef struct {
    esp_transport_handle_t inner;
    lambda_tts_transport_cancelled_fn is_cancelled;
    void *cancel_ctx;
    bool connected;
} cancel_transport_t;

struct lambda_tts_transport {
    esp_http_client_handle_t client;
    esp_transport_handle_t transport;
    char host[128];
    int port;
    int timeout_ms;
    const char *body;
    size_t body_len;
    int *status;
    int64_t *content_length;
};

static bool is_cancelled(const cancel_transport_t *ctx)
{
    return ctx && ctx->is_cancelled && ctx->is_cancelled(ctx->cancel_ctx);
}

static int cancel_transport_connect(esp_transport_handle_t t, const char *host, int port, int timeout_ms)
{
    cancel_transport_t *ctx = esp_transport_get_context_data(t);
    if (!ctx || !ctx->inner) {
        return -1;
    }
    if (ctx->connected) {
        return 0;   /* esp_http_client_open retries connect after our connect stage */
    }
    if (is_cancelled(ctx)) {
        return -1;
    }
    if (esp_transport_connect(ctx->inner, host, port, timeout_ms) < 0) {
        return -1;
    }
    if (is_cancelled(ctx)) {
        esp_transport_close(ctx->inner);
        return -1;
    }
    ctx->connected = true;
    return 0;
}

static int cancel_transport_read(esp_transport_handle_t t, char *buf, int len, int timeout_ms)
{
    cancel_transport_t *ctx = esp_transport_get_context_data(t);
    if (!ctx || !ctx->inner || is_cancelled(ctx)) {
        return -1;
    }
    return esp_transport_read(ctx->inner, buf, len, timeout_ms);
}

static int cancel_transport_write(esp_transport_handle_t t, const char *buf, int len, int timeout_ms)
{
    cancel_transport_t *ctx = esp_transport_get_context_data(t);
    if (!ctx || !ctx->inner || is_cancelled(ctx)) {
        return -1;
    }
    return esp_transport_write(ctx->inner, buf, len, timeout_ms);
}

static int cancel_transport_poll_read(esp_transport_handle_t t, int timeout_ms)
{
    cancel_transport_t *ctx = esp_transport_get_context_data(t);
    if (!ctx || !ctx->inner || is_cancelled(ctx)) {
        return -1;
    }
    return esp_transport_poll_read(ctx->inner, timeout_ms);
}

static int cancel_transport_poll_write(esp_transport_handle_t t, int timeout_ms)
{
    cancel_transport_t *ctx = esp_transport_get_context_data(t);
    if (!ctx || !ctx->inner || is_cancelled(ctx)) {
        return -1;
    }
    return esp_transport_poll_write(ctx->inner, timeout_ms);
}

static int cancel_transport_close(esp_transport_handle_t t)
{
    cancel_transport_t *ctx = esp_transport_get_context_data(t);
    if (!ctx) {
        return -1;
    }
    ctx->connected = false;
    return ctx->inner ? esp_transport_close(ctx->inner) : 0;
}

static int cancel_transport_destroy(esp_transport_handle_t t)
{
    cancel_transport_t *ctx = esp_transport_get_context_data(t);
    if (ctx) {
        ctx->connected = false;
        if (ctx->inner) {
            esp_transport_destroy(ctx->inner);
            ctx->inner = NULL;
        }
        free(ctx);
    }
    return 0;
}

static bool parse_https_url(const char *url, char *host, size_t host_cap, int *port)
{
    if (!url || strncmp(url, "https://", 8) != 0) {
        return false;
    }
    const char *h = url + 8;
    const char *e = h;
    while (*e && *e != '/' && *e != ':' && *e != '?' && *e != '#') {
        e++;
    }
    size_t n = (size_t)(e - h);
    if (n == 0 || n >= host_cap) {
        return false;
    }
    memcpy(host, h, n);
    host[n] = '\0';
    int p = 443;
    if (*e == ':') {
        const char *q = e + 1;
        if (*q < '0' || *q > '9') {
            return false;
        }
        long v = 0;
        while (*q >= '0' && *q <= '9') {
            v = v * 10 + (*q - '0');
            if (v > 65535) {
                return false;
            }
            q++;
        }
        if (v <= 0 || (*q != '\0' && *q != '/' && *q != '?' && *q != '#')) {
            return false;
        }
        p = (int)v;
    } else if (*e != '\0' && *e != '/' && *e != '?' && *e != '#') {
        return false;
    }
    *port = p;
    return true;
}

static void destroy_transport_handle(esp_transport_handle_t transport)
{
    if (transport) {
        esp_transport_destroy(transport);
    }
}

lambda_tts_transport_t *lambda_tts_transport_prepare(const lambda_tts_transport_request_t *req)
{
    if (!req || !req->url || !req->subscription_key || !req->content_type || !req->output_format ||
        !req->body || !req->status || !req->content_length) {
        return NULL;
    }
    char host[sizeof(((lambda_tts_transport_t *)0)->host)];
    int port = 0;
    if (!parse_https_url(req->url, host, sizeof(host), &port)) {
        return NULL;
    }
    esp_transport_handle_t inner = esp_transport_ssl_init();
    if (!inner) {
        return NULL;
    }
    esp_transport_ssl_crt_bundle_attach(inner, esp_crt_bundle_attach);

    cancel_transport_t *ctx = calloc(1, sizeof(*ctx));
    esp_transport_handle_t wrapper = ctx ? esp_transport_init() : NULL;
    if (!ctx || !wrapper) {
        if (wrapper) {
            destroy_transport_handle(wrapper);
        } else {
            destroy_transport_handle(inner);
        }
        free(ctx);
        return NULL;
    }
    ctx->inner = inner;
    ctx->is_cancelled = req->is_cancelled;
    ctx->cancel_ctx = req->cancel_ctx;
    if (esp_transport_set_context_data(wrapper, ctx) != ESP_OK) {
        destroy_transport_handle(wrapper);
        destroy_transport_handle(inner);
        free(ctx);
        return NULL;
    }
    if (esp_transport_set_func(wrapper, cancel_transport_connect, cancel_transport_read, cancel_transport_write,
                               cancel_transport_close, cancel_transport_poll_read, cancel_transport_poll_write,
                               cancel_transport_destroy) != ESP_OK) {
        destroy_transport_handle(wrapper);
        destroy_transport_handle(inner);
        free(ctx);
        return NULL;
    }
    if (esp_transport_set_default_port(wrapper, 443) != ESP_OK) {
        destroy_transport_handle(wrapper);   /* its destroy callback frees ctx and inner */
        return NULL;
    }

    esp_http_client_config_t cfg = {
        .url = req->url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = req->timeout_ms,
        .disable_auto_redirect = true,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = RX_BUFFER,
        .buffer_size_tx = TX_BUFFER,
        .transport = wrapper,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        destroy_transport_handle(wrapper);
        return NULL;
    }
    if (esp_http_client_set_header(c, "Ocp-Apim-Subscription-Key", req->subscription_key) != ESP_OK ||
        esp_http_client_set_header(c, "Content-Type", req->content_type) != ESP_OK ||
        esp_http_client_set_header(c, "X-Microsoft-OutputFormat", req->output_format) != ESP_OK) {
        esp_http_client_cleanup(c);
        destroy_transport_handle(wrapper);
        return NULL;
    }
    lambda_tts_transport_t *t = calloc(1, sizeof(*t));
    if (!t) {
        esp_http_client_cleanup(c);
        destroy_transport_handle(wrapper);
        return NULL;
    }
    memcpy(t->host, host, sizeof(t->host));
    t->port = port;
    t->timeout_ms = req->timeout_ms;
    t->body = req->body;
    t->body_len = req->body_len;
    t->status = req->status;
    t->content_length = req->content_length;
    t->client = c;
    t->transport = wrapper;
    return t;
}

lambda_tts_transport_result_t lambda_tts_transport_connect(lambda_tts_transport_t *t)
{
    if (!t || !t->transport) {
        return LAMBDA_TTS_TRANSPORT_FAILED;
    }
    cancel_transport_t *ctx = esp_transport_get_context_data(t->transport);
    if (is_cancelled(ctx)) {
        return LAMBDA_TTS_TRANSPORT_CANCELLED;
    }
    if (esp_transport_connect(t->transport, t->host, t->port, t->timeout_ms) < 0) {
        return is_cancelled(ctx) ? LAMBDA_TTS_TRANSPORT_CANCELLED : LAMBDA_TTS_TRANSPORT_FAILED;
    }
    return is_cancelled(ctx) ? LAMBDA_TTS_TRANSPORT_CANCELLED : LAMBDA_TTS_TRANSPORT_OK;
}

lambda_tts_transport_result_t lambda_tts_transport_send(lambda_tts_transport_t *t)
{
    if (!t || !t->client || !t->transport) {
        return LAMBDA_TTS_TRANSPORT_FAILED;
    }
    cancel_transport_t *ctx = esp_transport_get_context_data(t->transport);
    if (is_cancelled(ctx)) {
        return LAMBDA_TTS_TRANSPORT_CANCELLED;
    }
    if (esp_http_client_open(t->client, (int)t->body_len) != ESP_OK) {
        return is_cancelled(ctx) ? LAMBDA_TTS_TRANSPORT_CANCELLED : LAMBDA_TTS_TRANSPORT_FAILED;
    }
    size_t sent = 0;
    while (sent < t->body_len) {
        if (is_cancelled(ctx)) {
            return LAMBDA_TTS_TRANSPORT_CANCELLED;
        }
        size_t chunk = t->body_len - sent;
        if (chunk > BODY_CHUNK) {
            chunk = BODY_CHUNK;
        }
        int n = esp_http_client_write(t->client, t->body + sent, (int)chunk);
        if (n <= 0) {
            return is_cancelled(ctx) ? LAMBDA_TTS_TRANSPORT_CANCELLED : LAMBDA_TTS_TRANSPORT_FAILED;
        }
        sent += (size_t)n;
        if (is_cancelled(ctx)) {
            return LAMBDA_TTS_TRANSPORT_CANCELLED;
        }
    }
    return LAMBDA_TTS_TRANSPORT_OK;
}

lambda_tts_transport_result_t lambda_tts_transport_fetch_headers(lambda_tts_transport_t *t)
{
    if (!t || !t->client || !t->transport) {
        return LAMBDA_TTS_TRANSPORT_FAILED;
    }
    cancel_transport_t *ctx = esp_transport_get_context_data(t->transport);
    if (is_cancelled(ctx)) {
        return LAMBDA_TTS_TRANSPORT_CANCELLED;
    }
    int64_t len = esp_http_client_fetch_headers(t->client);
    if (len < 0) {
        return is_cancelled(ctx) ? LAMBDA_TTS_TRANSPORT_CANCELLED : LAMBDA_TTS_TRANSPORT_FAILED;
    }
    if (is_cancelled(ctx)) {
        return LAMBDA_TTS_TRANSPORT_CANCELLED;
    }
    *t->status = esp_http_client_get_status_code(t->client);
    *t->content_length = len > 0 ? len : 0;
    return LAMBDA_TTS_TRANSPORT_OK;
}

int lambda_tts_transport_read(lambda_tts_transport_t *t, uint8_t *buf, size_t len, int timeout_ms)
{
    if (!t || !t->client || !buf || !len) {
        return LAMBDA_TTS_READ_ERROR;
    }
    if (esp_http_client_set_timeout_ms(t->client, timeout_ms) != ESP_OK) {
        return LAMBDA_TTS_READ_ERROR;
    }
    int n = esp_http_client_read(t->client, (char *)buf, (int)len);
    if (n > 0) {
        return n;
    }
    if (n == 0) {
        return 0;
    }
    if (n == -ESP_ERR_HTTP_EAGAIN) {
        return LAMBDA_TTS_READ_TIMEOUT;
    }
    return LAMBDA_TTS_READ_ERROR;
}

bool lambda_tts_transport_complete(const lambda_tts_transport_t *t)
{
    if (!t || !t->client) {
        return false;
    }
    return esp_http_client_is_complete_data_received(t->client);
}

void lambda_tts_transport_close(lambda_tts_transport_t *t)
{
    if (!t) {
        return;
    }
    if (t->client) {
        esp_http_client_cleanup(t->client);
        t->client = NULL;
    }
    if (t->transport) {
        destroy_transport_handle(t->transport);
        t->transport = NULL;
    }
    free(t);
}
