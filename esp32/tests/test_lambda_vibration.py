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

"""The opt-in ESP-Mosaico vibration motor component (components/lambda_vibration)
and its board/build hooks: Kconfig default-off, Personal overlay enablement,
nonblocking timing, replacement, range handling, shutdown safety and failure
fallback, compiled on the host against fake GPIO, timer and registry drivers."""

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
COMP = ROOT / "components" / "lambda_vibration"
SOURCE = COMP / "lambda_vibration.c"
README = COMP / "README.md"
MUSE = ROOT / "components" / "muse"
BOARD = MUSE / "boards" / "board_esp_mosaico.c"
PERSONAL_OVERLAY = ROOT / "devices" / "sdkconfig.lambda-driver"
CAP_INCLUDE = ROOT / "components" / "capabilities_registry" / "include"

FAKE_HEADERS = {
    "sdkconfig.h": "#pragma once\n",
    "esp_err.h": (
        "#pragma once\n"
        "typedef int esp_err_t;\n"
        "#define ESP_OK 0\n"
        "#define ESP_FAIL -1\n"
        "#define ESP_ERR_INVALID_STATE 0x103\n"
        "#define ESP_ERR_INVALID_ARG 0x102\n"
    ),
    "esp_log.h": (
        "#pragma once\n"
        "void test_log(int level, const char *tag, const char *fmt, ...);\n"
        "#define ESP_LOGE(tag, ...) test_log(0, tag, __VA_ARGS__)\n"
        "#define ESP_LOGW(tag, ...) test_log(1, tag, __VA_ARGS__)\n"
        "#define ESP_LOGI(tag, ...) test_log(2, tag, __VA_ARGS__)\n"
    ),
    "driver/gpio.h": (
        "#pragma once\n"
        "#include <stdint.h>\n"
        "#include \"esp_err.h\"\n"
        "typedef int gpio_num_t;\n"
        "#define GPIO_NUM_8 ((gpio_num_t)8)\n"
        "typedef enum { GPIO_MODE_DISABLE = 0, GPIO_MODE_INPUT = 1, GPIO_MODE_OUTPUT = 2 } gpio_mode_t;\n"
        "typedef enum { GPIO_PULLUP_DISABLE = 0, GPIO_PULLUP_ENABLE = 1 } gpio_pullup_t;\n"
        "typedef enum { GPIO_PULLDOWN_DISABLE = 0, GPIO_PULLDOWN_ENABLE = 1 } gpio_pulldown_t;\n"
        "typedef enum { GPIO_INTR_DISABLE = 0 } gpio_int_type_t;\n"
        "typedef struct {\n"
        "    uint64_t pin_bit_mask;\n"
        "    gpio_mode_t mode;\n"
        "    gpio_pullup_t pull_up_en;\n"
        "    gpio_pulldown_t pull_down_en;\n"
        "    gpio_int_type_t intr_type;\n"
        "} gpio_config_t;\n"
        "esp_err_t gpio_config(const gpio_config_t *cfg);\n"
        "esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level);\n"
    ),
    "esp_timer.h": (
        "#pragma once\n"
        "#include <stdbool.h>\n"
        "#include <stdint.h>\n"
        "#include \"esp_err.h\"\n"
        "typedef struct fake_timer *esp_timer_handle_t;\n"
        "typedef struct {\n"
        "    void (*callback)(void *);\n"
        "    void *arg;\n"
        "    int dispatch_method;\n"
        "    const char *name;\n"
        "    bool skip_unhandled_events;\n"
        "} esp_timer_create_args_t;\n"
        "int64_t esp_timer_get_time(void);\n"
        "esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out);\n"
        "esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us);\n"
        "esp_err_t esp_timer_stop(esp_timer_handle_t t);\n"
    ),
    "esp_system.h": (
        "#pragma once\n"
        "#include \"esp_err.h\"\n"
        "typedef void (*shutdown_handler_t)(void);\n"
        "esp_err_t esp_register_shutdown_handler(shutdown_handler_t handler);\n"
    ),
    "freertos/FreeRTOS.h": (
        "#pragma once\n"
        "typedef int portMUX_TYPE;\n"
        "#define portMUX_INITIALIZER_UNLOCKED 0\n"
        "#define taskENTER_CRITICAL(m) ((void)(m))\n"
        "#define taskEXIT_CRITICAL(m) ((void)(m))\n"
    ),
}

HARNESS = r'''
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "lambda_vibration.h"
#if CONFIG_CAPABILITIES_REGISTRY
#include "capabilities_registry.h"
#endif

#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (!(c)) {                                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                 \
            exit(1);                                                                     \
        }                                                                                \
    } while (0)

/* ---- Fake GPIO ----------------------------------------------------------- */
static bool gpio_configured;
static uint64_t gpio_mask;
static gpio_mode_t gpio_mode;
static int gpio_level = -1;
static int64_t gpio_changed_us = -1;
static int gpio_high_count, gpio_low_count;
static bool gpio_config_fails, gpio_write_fails;

esp_err_t gpio_config(const gpio_config_t *cfg)
{
    CHECK(cfg);
    if (gpio_config_fails) return ESP_FAIL;
    gpio_configured = true;
    gpio_mask = cfg->pin_bit_mask;
    gpio_mode = cfg->mode;
    return ESP_OK;
}

esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level)
{
    CHECK(pin == GPIO_NUM_8);
    CHECK(level == 0 || level == 1);
    if (gpio_write_fails) return ESP_FAIL;
    gpio_level = (int)level;
    gpio_changed_us = esp_timer_get_time();
    if (level) gpio_high_count++; else gpio_low_count++;
    return ESP_OK;
}

/* ---- Fake esp_timer ------------------------------------------------------ */
struct fake_timer {
    void (*callback)(void *);
    void *arg;
    bool running;
    uint64_t deadline_us;
};
static struct fake_timer timer_storage;
static int timers_created;
static bool timer_create_fails, timer_start_fails;
static int64_t now_us = 5000000;
static int before_callback_buzz_ms;

int64_t esp_timer_get_time(void) { return now_us; }

esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out)
{
    CHECK(args && args->callback && out);
    if (timer_create_fails) return ESP_FAIL;
    memset(&timer_storage, 0, sizeof(timer_storage));
    timer_storage.callback = args->callback;
    timer_storage.arg = args->arg;
    timers_created++;
    *out = &timer_storage;
    return ESP_OK;
}

esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us)
{
    CHECK(t);
    if (timer_start_fails) return ESP_FAIL;
    if (t->running) return ESP_ERR_INVALID_STATE;
    if (us == 0) return ESP_ERR_INVALID_ARG;
    t->running = true;
    t->deadline_us = (uint64_t)now_us + us;
    return ESP_OK;
}

esp_err_t esp_timer_stop(esp_timer_handle_t t)
{
    CHECK(t);
    if (!t->running) return ESP_ERR_INVALID_STATE;
    t->running = false;
    return ESP_OK;
}

static void run_timer(void)
{
    CHECK(timer_storage.running);
    CHECK(timer_storage.deadline_us >= (uint64_t)now_us);
    now_us = (int64_t)timer_storage.deadline_us;
    timer_storage.running = false;
    if (before_callback_buzz_ms) {
        int ms = before_callback_buzz_ms;
        before_callback_buzz_ms = 0;
        lambda_vibration_buzz(ms, 100);
    }
    timer_storage.callback(timer_storage.arg);
}

static void advance_ms(int ms)
{
    int64_t target = now_us + (int64_t)ms * 1000;
    while (timer_storage.running && timer_storage.deadline_us <= (uint64_t)target) {
        run_timer();
    }
    now_us = target;
}

/* ---- Fake shutdown handler ---------------------------------------------- */
static shutdown_handler_t shutdown_handler;
static bool shutdown_fails;
static int shutdown_registers;

esp_err_t esp_register_shutdown_handler(shutdown_handler_t handler)
{
    CHECK(handler);
    if (shutdown_fails) return ESP_FAIL;
    shutdown_registers++;
    shutdown_handler = handler;
    return ESP_OK;
}

static void run_shutdown(void)
{
    CHECK(shutdown_handler);
    shutdown_handler();
}

/* ---- Fake log ------------------------------------------------------------ */
static int warn_logs, error_logs, info_logs;
static char last_warning[256];

void test_log(int level, const char *tag, const char *fmt, ...)
{
    char line[256];
    int n = snprintf(line, sizeof(line), "%s: ", tag);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line + n, sizeof(line) - (size_t)n, fmt, ap);
    va_end(ap);
    snprintf(last_warning, sizeof(last_warning), "%s", line);
    if (level == 0) error_logs++;
    else if (level == 1) warn_logs++;
    else info_logs++;
}

/* ---- Fake capability registry ------------------------------------------- */
#if CONFIG_CAPABILITIES_REGISTRY
static const capability_t *registered;
static int register_calls;
static bool register_fails;

bool capabilities_registry_register(const capability_t *dev)
{
    CHECK(dev);
    register_calls++;
    if (register_fails) return false;
    registered = dev;
    return true;
}

static void check_descriptor(void)
{
    CHECK(registered);
    CHECK(!strcmp(registered->name, "vibration"));
    CHECK(!strcmp(registered->desc, "A vibration motor."));
    CHECK(registered->fields == NULL && registered->n_fields == 0);
    CHECK(registered->rate == 0);
    CHECK(registered->events == NULL && registered->n_events == 0);
    CHECK(registered->n_actions == 1);
    const capability_action_t *a = &registered->actions[0];
    CHECK(!strcmp(a->name, "buzz"));
    CHECK(!strcmp(a->desc, "Buzzes; a new buzz replaces one still running."));
    CHECK(a->text == false);
    CHECK(a->n_params == 1);
    CHECK(a->params && !strcmp(a->params[0].name, "ms"));
    CHECK(!strcmp(a->params[0].unit, "ms"));
    CHECK(a->params[0].min == 1.0f && a->params[0].max == 1000.0f);
    CHECK(registered->call != NULL);
    CHECK(registered->read == NULL && registered->start == NULL && registered->stop == NULL);
}
#endif

static void init_ok(void)
{
    lambda_vibration_init();
    CHECK(gpio_configured);
    CHECK(gpio_mask == (1ULL << 8));
    CHECK(gpio_mode == GPIO_MODE_OUTPUT);
    CHECK(gpio_level == 0);
    CHECK(timers_created == 1);
    CHECK(shutdown_handler != NULL);
    CHECK(error_logs == 0);
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    int test = atoi(argv[1]);

    if (test == 0) {   /* activation, timed off, nonblocking call */
        init_ok();
#if CONFIG_CAPABILITIES_REGISTRY
        check_descriptor();
        CHECK(register_calls == 1);
#endif
        int64_t t0 = now_us;
        lambda_vibration_buzz(150, 80);
        CHECK(now_us == t0);   /* nonblocking */
        CHECK(gpio_level == 1);
        CHECK(gpio_high_count == 1);
        CHECK(timer_storage.running);
        CHECK(timer_storage.deadline_us == (uint64_t)t0 + 150000);
        advance_ms(149);
        CHECK(gpio_level == 1);
        CHECK(timer_storage.running);
        advance_ms(1);
        CHECK(gpio_level == 0);
        CHECK(gpio_changed_us == t0 + 150000);
        CHECK(!timer_storage.running);
    } else if (test == 1) {   /* a new buzz replaces the running one */
        init_ok();
        int64_t t0 = now_us;
        lambda_vibration_buzz(300, 100);
        CHECK(gpio_level == 1 && timer_storage.deadline_us == (uint64_t)t0 + 300000);
        advance_ms(100);
        int64_t t1 = now_us;
        lambda_vibration_buzz(120, 50);
        CHECK(gpio_level == 1);
        CHECK(timer_storage.running);
        CHECK(timer_storage.deadline_us == (uint64_t)t1 + 120000);
        CHECK(timer_storage.deadline_us < (uint64_t)t0 + 300000);
        advance_ms(119);
        CHECK(gpio_level == 1);
        advance_ms(1);
        CHECK(gpio_level == 0);
        CHECK(gpio_changed_us == t1 + 120000);
    } else if (test == 2) {   /* zero or negative turns it off immediately */
        init_ok();
        lambda_vibration_buzz(500, 100);
        CHECK(gpio_level == 1 && timer_storage.running);
        lambda_vibration_buzz(0, 100);
        CHECK(gpio_level == 0 && !timer_storage.running);
        lambda_vibration_buzz(500, 100);
        CHECK(gpio_level == 1 && timer_storage.running);
        lambda_vibration_buzz(-25, 100);
        CHECK(gpio_level == 0 && !timer_storage.running);
        advance_ms(1000);
        CHECK(gpio_level == 0);
    } else if (test == 3) {   /* board-level duration bounded to 1000 ms */
        init_ok();
        int64_t t0 = now_us;
        lambda_vibration_buzz(5000, 100);
        CHECK(gpio_level == 1);
        CHECK(timer_storage.running);
        CHECK(timer_storage.deadline_us == (uint64_t)t0 + 1000000);
        advance_ms(999);
        CHECK(gpio_level == 1);
        advance_ms(1);
        CHECK(gpio_level == 0);
        t0 = now_us;
        lambda_vibration_buzz(1, 100);
        CHECK(gpio_level == 1);
        CHECK(timer_storage.deadline_us == (uint64_t)t0 + 1000);
        advance_ms(1);
        CHECK(gpio_level == 0);
    }
#if CONFIG_CAPABILITIES_REGISTRY
    else if (test == 4) {   /* capability action range and bounds */
        init_ok();
        check_descriptor();
        const capability_t *dev = registered;
        CHECK(dev->call);
        float p = 50;
        CHECK(dev->call(dev, 1, &p, 1, NULL) < 0);
        CHECK(dev->call(dev, 0, NULL, 0, NULL) < 0);
        CHECK(dev->call(dev, 0, &p, 0, NULL) < 0);
        CHECK(dev->call(dev, 0, &p, 2, NULL) < 0);
        p = 0; CHECK(dev->call(dev, 0, &p, 1, NULL) < 0);
        p = -5; CHECK(dev->call(dev, 0, &p, 1, NULL) < 0);
        p = 0.99f; CHECK(dev->call(dev, 0, &p, 1, NULL) < 0);
        p = 1000.5f; CHECK(dev->call(dev, 0, &p, 1, NULL) < 0);
        p = 1001; CHECK(dev->call(dev, 0, &p, 1, NULL) < 0);
        p = NAN; CHECK(dev->call(dev, 0, &p, 1, NULL) < 0);
        CHECK(gpio_level == 0 && !timer_storage.running);
        CHECK(gpio_high_count == 0);
        int64_t t0 = now_us;
        p = 1; CHECK(dev->call(dev, 0, &p, 1, NULL) == 0);
        CHECK(gpio_level == 1 && timer_storage.running);
        CHECK(timer_storage.deadline_us == (uint64_t)t0 + 1000);
        advance_ms(1);
        CHECK(gpio_level == 0);
        t0 = now_us;
        p = 1000; CHECK(dev->call(dev, 0, &p, 1, NULL) == 0);
        CHECK(gpio_level == 1 && timer_storage.running);
        CHECK(timer_storage.deadline_us == (uint64_t)t0 + 1000000);
        advance_ms(1000);
        CHECK(gpio_level == 0);
    }
#endif
    else if (test == 5) {   /* shutdown safety */
        init_ok();
        lambda_vibration_buzz(500, 100);
        CHECK(gpio_level == 1 && timer_storage.running);
        run_shutdown();
        CHECK(gpio_level == 0);
        CHECK(!timer_storage.running);
        run_shutdown();   /* safe to repeat */
        CHECK(gpio_level == 0);
        lambda_vibration_buzz(100, 100);   /* stays off after shutdown */
        CHECK(gpio_level == 0 && !timer_storage.running);
        advance_ms(1000);
        CHECK(gpio_level == 0);
    } else if (test == 6) {   /* timer setup failure logs and exposes no device */
        timer_create_fails = true;
        lambda_vibration_init();
        CHECK(warn_logs > 0);
        CHECK(timers_created == 0);
        CHECK(gpio_configured && gpio_level == 0);
#if CONFIG_CAPABILITIES_REGISTRY
        CHECK(register_calls == 0 && registered == NULL);
#endif
        lambda_vibration_buzz(100, 100);
        CHECK(gpio_level == 0);
        CHECK(!timer_storage.running);
    } else if (test == 7) {   /* registry failure logs and leaves built-in haptics */
#if CONFIG_CAPABILITIES_REGISTRY
        register_fails = true;
        lambda_vibration_init();
        CHECK(register_calls == 1 && registered == NULL);
        CHECK(warn_logs > 0);
        CHECK(timers_created == 1);
        CHECK(shutdown_handler != NULL);
        CHECK(gpio_level == 0);
        int64_t t0 = now_us;
        lambda_vibration_buzz(100, 100);
        CHECK(gpio_level == 1 && timer_storage.deadline_us == (uint64_t)t0 + 100000);
        advance_ms(100);
        CHECK(gpio_level == 0);
#else
        (void)test;
#endif
    } else if (test == 8) {   /* GPIO setup failure logs and exposes no device */
        gpio_config_fails = true;
        lambda_vibration_init();
        CHECK(warn_logs > 0);
        CHECK(timers_created == 0);
        CHECK(shutdown_handler == NULL);
#if CONFIG_CAPABILITIES_REGISTRY
        CHECK(register_calls == 0 && registered == NULL);
#endif
        lambda_vibration_buzz(100, 100);
        CHECK(gpio_level == 0);
    } else if (test == 9) {   /* a failed timer start turns the motor back off */
        init_ok();
        timer_start_fails = true;
        lambda_vibration_buzz(100, 100);
        CHECK(gpio_level == 0);
        CHECK(warn_logs > 0);
        CHECK(!timer_storage.running);
    } else if (test == 10) {   /* shutdown-handler failure logs and exposes no device */
        shutdown_fails = true;
        lambda_vibration_init();
        CHECK(warn_logs > 0);
        CHECK(timers_created == 1);
        CHECK(shutdown_handler == NULL);
        CHECK(gpio_configured && gpio_level == 0);
#if CONFIG_CAPABILITIES_REGISTRY
        CHECK(register_calls == 0 && registered == NULL);
#endif
        lambda_vibration_buzz(100, 100);
        CHECK(gpio_level == 0 && !timer_storage.running);
    } else if (test == 11) {   /* GPIO write failure during init exposes no device */
        gpio_write_fails = true;
        lambda_vibration_init();
        CHECK(warn_logs > 0);
        CHECK(timers_created == 0);
        CHECK(shutdown_handler == NULL);
#if CONFIG_CAPABILITIES_REGISTRY
        CHECK(register_calls == 0 && registered == NULL);
#endif
        lambda_vibration_buzz(100, 100);
        CHECK(gpio_level == -1 && !timer_storage.running);
    } else if (test == 12) {   /* runtime GPIO write failure turns off and recovers */
        init_ok();
        gpio_write_fails = true;
        int warns = warn_logs;
#if CONFIG_CAPABILITIES_REGISTRY
        float p = 50;
        CHECK(registered->call(registered, 0, &p, 1, NULL) < 0);
#else
        lambda_vibration_buzz(100, 100);
#endif
        CHECK(gpio_level == 0);
        CHECK(!timer_storage.running);
        CHECK(warn_logs > warns);
        gpio_write_fails = false;
        int64_t t0 = now_us;
        lambda_vibration_buzz(100, 100);
        CHECK(gpio_level == 1 && timer_storage.running);
        CHECK(timer_storage.deadline_us == (uint64_t)t0 + 100000);
        advance_ms(100);
        CHECK(gpio_level == 0);
    } else if (test == 13) {   /* an old callback cannot terminate a replacement buzz */
        init_ok();
        int64_t t0 = now_us;
        lambda_vibration_buzz(100, 100);
        CHECK(timer_storage.deadline_us == (uint64_t)t0 + 100000);
        before_callback_buzz_ms = 200;
        run_timer();
        CHECK(gpio_level == 1);
        CHECK(timer_storage.running);
        CHECK(timer_storage.deadline_us == (uint64_t)t0 + 300000);
        CHECK(warn_logs == 0);
        advance_ms(199);
        CHECK(gpio_level == 1);
        advance_ms(1);
        CHECK(gpio_level == 0);
    }
    return 0;
}
'''


def parse_overlay(path: Path) -> dict[str, str]:
    settings: dict[str, str] = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        settings[key.strip()] = value.strip()
    return settings


class LambdaVibrationConfig(unittest.TestCase):
    def test_kconfig_defaults_off_and_is_a_fork_component(self) -> None:
        kconfig = (COMP / "Kconfig").read_text(encoding="utf-8")
        self.assertIn("config LAMBDA_VIBRATION_ENABLE", kconfig)
        self.assertRegex(kconfig, r"config LAMBDA_VIBRATION_ENABLE\s+bool[^\n]*\n(?:.*\n)*?\s+default n\b")
        self.assertIn("GPIO8", kconfig)
        cmake = (COMP / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertRegex(cmake, r"if\(CONFIG_LAMBDA_VIBRATION_ENABLE\)")
        self.assertIn('lambda_vibration.c', cmake)
        self.assertRegex(cmake, r"PRIV_REQUIRES[^)]*\besp_driver_gpio\b")
        self.assertRegex(cmake, r"PRIV_REQUIRES[^)]*\besp_timer\b")
        self.assertRegex(cmake, r"PRIV_REQUIRES[^)]*\bcapabilities_registry\b")

    def test_personal_mosaico_overlay_enables_the_motor(self) -> None:
        overlay = parse_overlay(PERSONAL_OVERLAY)
        self.assertEqual(overlay.get("CONFIG_LAMBDA_VIBRATION_ENABLE"), "y")
        self.assertNotEqual(overlay.get("CONFIG_MUSE_STACKS_IN_PSRAM"), "y")

    def test_cmake_registers_sources_only_when_enabled(self) -> None:
        cmake = shutil.which("cmake")
        if not cmake:
            self.skipTest("cmake not available")
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            out = folder / "srcs.txt"
            script = folder / "check.cmake"
            script.write_text(
                "function(idf_component_register)\n"
                f'  file(WRITE "{out}" "${{ARGN}}")\n'
                "endfunction()\n"
                f'include("{COMP / "CMakeLists.txt"}")\n'
            )
            def run(enabled: str) -> tuple[str, str]:
                result = subprocess.run(
                    [cmake, f"-DCONFIG_LAMBDA_VIBRATION_ENABLE={enabled}", "-P", str(script)],
                    capture_output=True, text=True, timeout=30,
                )
                self.assertEqual(result.returncode, 0, result.stderr)
                return (out.read_text() if out.exists() else ""), result.stderr

            off_srcs, _ = run("")
            self.assertNotIn("lambda_vibration.c", off_srcs)
            on_srcs, _ = run("1")
            self.assertIn("lambda_vibration.c", on_srcs)

    def test_component_readme_documents_behavior_in_english(self) -> None:
        self.assertTrue(README.is_file(), README)
        text = README.read_text(encoding="utf-8")
        for token in (
            "CONFIG_LAMBDA_VIBRATION_ENABLE",
            "GPIO8",
            "active-high",
            "Vibration Motor Interface",
            "esp-mosaico",
            "vibration",
            "buzz",
            "1..1000 ms",
            "nonblocking",
            "shutdown",
            "capabilities_registry",
            "test_lambda_vibration",
        ):
            self.assertIn(token, text)


class LambdaVibrationBoardHooks(unittest.TestCase):
    def test_muse_cmake_requires_the_fork_component_once(self) -> None:
        cmake = (MUSE / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertEqual(len([line for line in cmake.splitlines()
                              if "lambda_vibration" in line and not line.lstrip().startswith("#")]), 1)

    def test_mosaico_board_guards_the_init_call_and_buzz_assignment(self) -> None:
        text = BOARD.read_text(encoding="utf-8")
        self.assertIn('#if CONFIG_LAMBDA_VIBRATION_ENABLE\n#include "lambda_vibration.h"\n#endif', text)
        self.assertRegex(text, r"#if CONFIG_LAMBDA_VIBRATION_ENABLE\n\s+lambda_vibration_init\(\);\n#endif")
        self.assertRegex(text, r"#if CONFIG_LAMBDA_VIBRATION_ENABLE\n\s+\.buzz = lambda_vibration_buzz,\n#endif")


class LambdaVibrationHarness(unittest.TestCase):
    def build(self, tmp: Path, registry: int) -> Path:
        fake = tmp / "fake"
        for name, text in FAKE_HEADERS.items():
            path = fake / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")
        harness = tmp / f"harness_{registry}.c"
        harness.write_text(HARNESS, encoding="utf-8")
        exe = tmp / f"vibration_{registry}"
        cc = shlex.split(os.environ.get("CC", "cc"))
        command = cc + [
            "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
            "-O1", "-g",
            f"-DCONFIG_LAMBDA_VIBRATION_ENABLE=1",
            f"-DCONFIG_CAPABILITIES_REGISTRY={registry}",
            "-I", str(fake), "-I", str(COMP), "-I", str(CAP_INCLUDE),
            *sanitizer_flags(),
            str(SOURCE), str(harness), "-o", str(exe),
        ]
        result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return exe

    def run_case(self, exe: Path, case: int) -> None:
        result = subprocess.run([str(exe), str(case)], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_motor_behavior_with_registry(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            exe = self.build(Path(tmp), 1)
            for case in range(14):
                with self.subTest(case=case):
                    self.run_case(exe, case)

    def test_motor_behavior_without_registry(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            exe = self.build(Path(tmp), 0)
            for case in (0, 1, 2, 3, 5, 6, 8, 9, 10, 11, 12, 13):
                with self.subTest(case=case):
                    self.run_case(exe, case)


if __name__ == "__main__":
    unittest.main()
