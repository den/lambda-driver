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

/* ESP-Mosaico vibration motor: GPIO8, active-high through a low-side MOSFET.
 *
 * Hardware source (esp32/devices/AGENTS.md section 1): Espressif ESP-Mosaico
 * (ESP32-S31) user guide, "Vibration Motor Interface":
 * https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s31/esp-mosaico/user_guide.html
 *
 * Buzzes are nonblocking, bounded to 1..1000 ms, replace a running request,
 * always turn off from the timer, and are turned off safely on shutdown. */

#include "lambda_vibration.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "sdkconfig.h"
#if CONFIG_CAPABILITIES_REGISTRY
#include "capabilities_registry.h"
#endif

static const char *TAG = "lambda_vibration";

#define MOTOR_GPIO GPIO_NUM_8
#define MOTOR_MIN_MS 1
#define MOTOR_MAX_MS 1000
#define BUZZ_ACTION 0

static esp_timer_handle_t s_timer;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static int64_t s_until_us;
static bool s_timer_ready;
static bool s_initialized;

/* Low-level GPIO write; runtime callers hold s_lock so a timer callback can
 * never turn off a motor that a newer buzz turned on. */
static bool motor_write(bool on)
{
    return gpio_set_level(MOTOR_GPIO, on ? 1 : 0) == ESP_OK;
}

static void motor_log_write_failure(bool on)
{
    ESP_LOGW(TAG, "vibration motor %s write failed", on ? "on" : "off");
}

/* Clear the deadline, stop the timer, and drive the motor low. Caller holds
 * s_lock and logs the return value after releasing it. */
static bool motor_off_locked(void)
{
    s_until_us = 0;
    if (s_timer) {
        esp_timer_stop(s_timer);
    }
    return motor_write(false);
}

static void motor_off_now(void)
{
    bool ok;
    taskENTER_CRITICAL(&s_lock);
    ok = motor_off_locked();
    taskEXIT_CRITICAL(&s_lock);
    if (!ok) {
        motor_log_write_failure(false);
    }
}

static void vibration_timer(void *arg)
{
    (void)arg;
    bool off = false;
    bool ok = true;
    taskENTER_CRITICAL(&s_lock);
    /* A replacement buzz moved the deadline into the future; its own timer
     * owns the motor now, so this stale callback does nothing. */
    if (s_until_us <= esp_timer_get_time()) {
        off = true;
        ok = motor_off_locked();
    }
    taskEXIT_CRITICAL(&s_lock);
    if (off && !ok) {
        motor_log_write_failure(false);
    }
}

static bool vibration_buzz_ms(int ms)
{
    if (ms <= 0) {
        bool ready;
        bool ok = true;
        taskENTER_CRITICAL(&s_lock);
        ready = s_timer_ready;
        if (ready) {
            ok = motor_off_locked();
        }
        taskEXIT_CRITICAL(&s_lock);
        if (ready && !ok) {
            motor_log_write_failure(false);
        }
        return ready;
    }
    if (ms < MOTOR_MIN_MS) {
        ms = MOTOR_MIN_MS;
    }
    if (ms > MOTOR_MAX_MS) {
        ms = MOTOR_MAX_MS;
    }

    bool ready;
    bool write_ok = true;
    bool start_ok = true;
    bool off_ok = true;
    taskENTER_CRITICAL(&s_lock);
    ready = s_timer_ready;
    if (ready) {
        const int64_t until = esp_timer_get_time() + (int64_t)ms * 1000;
        s_until_us = until;
        write_ok = motor_write(true);
        if (!write_ok) {
            off_ok = motor_off_locked();
        } else {
            esp_timer_stop(s_timer);
            int64_t remaining = until - esp_timer_get_time();
            if (remaining <= 0) {
                remaining = 1;
            }
            if (esp_timer_start_once(s_timer, (uint64_t)remaining) != ESP_OK) {
                start_ok = false;
                off_ok = motor_off_locked();
            }
        }
    }
    taskEXIT_CRITICAL(&s_lock);

    if (!ready) {
        return false;
    }
    if (!write_ok) {
        ESP_LOGW(TAG, "vibration motor on write failed; motor turned off");
        if (!off_ok) {
            motor_log_write_failure(false);
        }
        return false;
    }
    if (!start_ok) {
        ESP_LOGW(TAG, "vibration motor timer start failed; motor turned off");
        if (!off_ok) {
            motor_log_write_failure(false);
        }
        return false;
    }
    if (!off_ok) {
        motor_log_write_failure(false);
    }
    return true;
}

void lambda_vibration_buzz(int ms, int pct)
{
    (void)pct;
    (void)vibration_buzz_ms(ms);
}

static void vibration_shutdown(void)
{
    bool ok;
    taskENTER_CRITICAL(&s_lock);
    s_timer_ready = false;
    ok = motor_off_locked();
    taskEXIT_CRITICAL(&s_lock);
    if (!ok) {
        motor_log_write_failure(false);
    }
}

#if CONFIG_CAPABILITIES_REGISTRY
/* The well-known vibration device, exactly as components/muse_apps/sdk/api/api.json has it. */
static const capability_field_t s_buzz_params[] = {
    { "ms", "ms", 1, 1000 },
};

static const capability_action_t s_vibration_actions[] = {
    { "buzz", "Buzzes; a new buzz replaces one still running.", s_buzz_params, 1, false },
};

static int vibration_call(const capability_t *dev, int action, const float *params, int n_params, const char *text)
{
    (void)dev;
    (void)text;
    if (action != BUZZ_ACTION || n_params != 1 || !params) {
        return -1;
    }
    const float ms = params[0];
    if (!(ms >= 1.0f && ms <= 1000.0f)) {
        return -1;
    }
    return vibration_buzz_ms((int)ms) ? 0 : -1;
}

static const capability_t s_vibration = {
    .name = "vibration",
    .desc = "A vibration motor.",
    .actions = s_vibration_actions,
    .n_actions = 1,
    .call = vibration_call,
};
#endif

void lambda_vibration_init(void)
{
    if (s_initialized) {
        return;
    }
    s_initialized = true;

    const gpio_config_t gpio_cfg = {
        .pin_bit_mask = 1ULL << (int)MOTOR_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (!motor_write(false) || gpio_config(&gpio_cfg) != ESP_OK) {
        ESP_LOGW(TAG, "vibration motor GPIO setup failed: no vibration");
        return;
    }

    const esp_timer_create_args_t timer_args = {
        .callback = vibration_timer,
        .arg = NULL,
        .name = "lambda_vibration",
    };
    if (esp_timer_create(&timer_args, &s_timer) != ESP_OK || !s_timer) {
        s_timer = NULL;
        ESP_LOGW(TAG, "vibration motor timer setup failed: no vibration");
        return;
    }
    if (esp_register_shutdown_handler(vibration_shutdown) != ESP_OK) {
        ESP_LOGW(TAG, "vibration motor shutdown handler failed: no vibration");
        motor_off_now();
        return;
    }
    taskENTER_CRITICAL(&s_lock);
    s_timer_ready = true;
    taskEXIT_CRITICAL(&s_lock);

#if CONFIG_CAPABILITIES_REGISTRY
    if (!capabilities_registry_register(&s_vibration)) {
        ESP_LOGW(TAG, "vibration capability registration failed; motor stays available to built-in haptics");
    }
#endif
}
