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

# How the fork builds WAMR for the ESP32-S31: the official WAMR 2.4.6 source
# archive at the pinned upstream commit, fetched at build time from the
# official GitHub repository (not vendored, no external fork), checked against
# its SHA-256, and patched in the fetched tree with wamr-2.4.6-s31.patch. The
# patch adds esp32s31 to WAMR's component targets and replaces its P4-only
# hard-float ABI special case with CONFIG_SOC_CPU_HAS_FPU in both ESP-IDF
# CMake places. The host tests fetch the same archive and apply the same patch
# (tests/host_wamr.py reads this pin).
set(LAMBDA_WAMR_VERSION 2.4.6)
set(LAMBDA_WAMR_COMMIT 0fa421193212b3fb45c7f59ec53662cc2851fcc7)
set(LAMBDA_WAMR_URLS
    "https://github.com/bytecodealliance/wasm-micro-runtime/archive/0fa421193212b3fb45c7f59ec53662cc2851fcc7.tar.gz")
set(LAMBDA_WAMR_SHA256 b88e781ec4b27fc568de0f758a87dd1be13e8b275efaa32bcf9d5046493dc9e7)
set(LAMBDA_WAMR_PATCH "${CMAKE_CURRENT_LIST_DIR}/wamr-2.4.6-s31.patch")

# Fetches the pinned archive once per build (FetchContent checks the archive's
# SHA-256 before extracting anything), applies the S31 patch and sets
# LAMBDA_WAMR_SOURCE_DIR to the patched source tree. Offline, pass
# -DMUSE_WAMR_TARBALL=<a local WAMR 2.4.6 archive>: checked the same way.
function(lambda_wamr_fetch)
    include(FetchContent)
    if(MUSE_WAMR_TARBALL)
        set(urls "${MUSE_WAMR_TARBALL}")
    else()
        set(urls ${LAMBDA_WAMR_URLS})
    endif()
    FetchContent_Declare(lambda_wamr
        URL ${urls}
        URL_HASH "SHA256=${LAMBDA_WAMR_SHA256}"
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        PATCH_COMMAND git apply --whitespace=nowarn "${LAMBDA_WAMR_PATCH}"
        SOURCE_SUBDIR lambda_wamr-no-subproject)   # never upstream's own CMake project
    FetchContent_GetProperties(lambda_wamr)
    if(NOT lambda_wamr_POPULATED)
        FetchContent_MakeAvailable(lambda_wamr)
    endif()
    FetchContent_GetProperties(lambda_wamr)
    set(LAMBDA_WAMR_SOURCE_DIR "${lambda_wamr_SOURCE_DIR}" PARENT_SCOPE)
endfunction()
