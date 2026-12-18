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
 * The provider owns timeouts and never logs the key or request body. */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_err.h"
#include "esp_http_client.h"

#include "lambda_tts_transport.h"

#define RX_BUFFER 2048
#define TX_BUFFER 2048

struct lambda_tts_transport {
    esp_http_client_handle_t client;
    bool complete;
};

lambda_tts_transport_t *lambda_tts_transport_open(const lambda_tts_transport_request_t *req)
{
    if (!req || !req->url || !req->subscription_key || !req->content_type || !req->output_format ||
        !req->body || !req->status || !req->content_length) {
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
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        return NULL;
    }
    if (esp_http_client_set_header(c, "Ocp-Apim-Subscription-Key", req->subscription_key) != ESP_OK ||
        esp_http_client_set_header(c, "Content-Type", req->content_type) != ESP_OK ||
        esp_http_client_set_header(c, "X-Microsoft-OutputFormat", req->output_format) != ESP_OK) {
        esp_http_client_cleanup(c);
        return NULL;
    }
    if (esp_http_client_open(c, (int)req->body_len) != ESP_OK) {
        esp_http_client_cleanup(c);
        return NULL;
    }
    int sent = 0;
    while (sent < (int)req->body_len) {
        int n = esp_http_client_write(c, req->body + sent, (int)req->body_len - sent);
        if (n <= 0) {
            esp_http_client_cleanup(c);
            return NULL;
        }
        sent += n;
    }
    int64_t len = esp_http_client_fetch_headers(c);
    if (len < 0) {
        esp_http_client_cleanup(c);
        return NULL;
    }
    lambda_tts_transport_t *t = calloc(1, sizeof(*t));
    if (!t) {
        esp_http_client_cleanup(c);
        return NULL;
    }
    t->client = c;
    t->complete = false;
    *req->status = esp_http_client_get_status_code(c);
    *req->content_length = len > 0 ? len : 0;
    return t;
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
    }
    free(t);
}
