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

set(srcs)
if(CONFIG_LAMBDA_TTS_ENABLE)
    list(APPEND srcs "lambda_tts.c" "lambda_tts_transport.c")
    if("${CONFIG_LAMBDA_TTS_AZURE_KEY}" STREQUAL "")
        message(WARNING "lambda_tts: CONFIG_LAMBDA_TTS_AZURE_KEY is empty; "
                        "voice-note replies will stay silent captions")
    endif()
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "."
    REQUIRES muse
    PRIV_REQUIRES esp_http_client esp-tls mbedtls esp_timer esp_psram muse_restart tcp_transport
)
