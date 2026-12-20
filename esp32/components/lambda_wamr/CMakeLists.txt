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

# Temporary ESP32-S31 WAMR 2.4.6 fetch-and-patch wrapper. The official source
# archive is fetched at build time and checked against its SHA-256, its S31
# target/FPU patch is applied, and it is built with the Kconfig options in
# devices/sdkconfig.muse-apps. Other targets keep using the upstream component
# from components/muse_apps/idf_component.yml. See README.md for the retirement
# checklist.
include("${CMAKE_CURRENT_LIST_DIR}/wamr_config.cmake")

set(srcs)
set(include_dirs)
set(lambda_wamr_built FALSE)
if(CONFIG_IDF_TARGET_ESP32S31 AND CONFIG_MUSE_APPS_WAMR)
    # ESP-IDF's first pass over the components only collects requirements:
    # nothing to fetch then.
    if(NOT CMAKE_BUILD_EARLY_EXPANSION)
        lambda_wamr_fetch()
        if(CONFIG_IDF_TARGET_ARCH_RISCV)
            if(CONFIG_SOC_CPU_HAS_FPU)
                set(WAMR_BUILD_TARGET "RISCV32_ILP32F")
            else()
                set(WAMR_BUILD_TARGET "RISCV32_ILP32")
            endif()
        else()
            message(FATAL_ERROR "Arch ${CONFIG_IDF_TARGET_ARCH} is not supported")
        endif()
        set(WAMR_BUILD_PLATFORM "esp-idf")
        if(CONFIG_WAMR_BUILD_DEBUG)
            set(CMAKE_BUILD_TYPE Debug)
        else()
            set(CMAKE_BUILD_TYPE Release)
        endif()
        if(CONFIG_WAMR_ENABLE_INTERP)
            set(WAMR_BUILD_INTERP 1)
        endif()
        if(CONFIG_WAMR_INTERP_FAST)
            set(WAMR_BUILD_FAST_INTERP 1)
        endif()
        if(CONFIG_WAMR_ENABLE_AOT)
            set(WAMR_BUILD_AOT 1)
        endif()
        if(CONFIG_WAMR_ENABLE_LIBC_BUILTIN)
            set(WAMR_BUILD_LIBC_BUILTIN 1)
        endif()
        # CONFIG_WAMR_INTERP_LOADER_NORMAL needs no build define; only the mini
        # loader changes it.
        if(CONFIG_WAMR_INTERP_LOADER_MINI)
            set(WAMR_BUILD_MINI_LOADER 1)
        endif()
        if(CONFIG_WAMR_ENABLE_MULTI_MODULE)
            set(WAMR_BUILD_MULTI_MODULE 1)
        endif()
        if(CONFIG_WAMR_ENABLE_SHARED_MEMORY)
            set(WAMR_BUILD_SHARED_MEMORY 1)
        endif()
        if(CONFIG_WAMR_ENABLE_MEMORY_PROFILING)
            set(WAMR_BUILD_MEMORY_PROFILING 1)
        endif()
        if(CONFIG_WAMR_ENABLE_PERF_PROFILING)
            set(WAMR_BUILD_PERF_PROFILING 1)
        endif()
        if(CONFIG_WAMR_ENABLE_REF_TYPES)
            set(WAMR_BUILD_REF_TYPES 1)
        endif()
        if(CONFIG_WAMR_ENABLE_LIBC_WASI)
            set(WAMR_BUILD_LIBC_WASI 1)
        endif()
        if(CONFIG_WAMR_ENABLE_LIB_PTHREAD)
            set(WAMR_BUILD_LIB_PTHREAD 1)
        endif()

        set(WAMR_ROOT_DIR "${LAMBDA_WAMR_SOURCE_DIR}")
        include("${WAMR_ROOT_DIR}/build-scripts/runtime_lib.cmake")
        list(APPEND srcs "${WAMR_RUNTIME_LIB_SOURCE}" "${PLATFORM_SHARED_SOURCE}")
        set(include_dirs
            "${IWASM_DIR}/include"
            "${UTILS_SHARED_DIR}"
            "${PLATFORM_SHARED_DIR}"
            "${PLATFORM_SHARED_DIR}/../include"
            "${IWASM_COMMON_DIR}")
        set(lambda_wamr_built TRUE)
    endif()
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS ${include_dirs}
    REQUIRES pthread lwip esp_timer
)

if(lambda_wamr_built)
    target_compile_options(${COMPONENT_LIB} PRIVATE "-Wno-format")
    if(CONFIG_IDF_TARGET_ARCH_RISCV)
        if(CONFIG_SOC_CPU_HAS_FPU)
            target_compile_definitions(${COMPONENT_LIB} PUBLIC -DBUILD_TARGET_RISCV32_ILP32F=1)
        else()
            target_compile_definitions(${COMPONENT_LIB} PUBLIC -DBUILD_TARGET_RISCV32_ILP32=1)
        endif()
    endif()
    if(CONFIG_WAMR_ENABLE_AOT)
        target_compile_definitions(${COMPONENT_LIB} PUBLIC -DWASM_ENABLE_AOT=1)
    endif()
    if(CONFIG_WAMR_ENABLE_INTERP)
        target_compile_definitions(${COMPONENT_LIB} PUBLIC -DWASM_ENABLE_INTERP=1)
    endif()
endif()
