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

# Temporary ESP32-S31 WAMR 2.4.6 fetch-and-patch wrapper, gated by the
# default-off CONFIG_LAMBDA_WAMR_ENABLE option. The official source archive is
# fetched at build time and checked against its SHA-256, its S31 target/FPU
# patch is applied, and it is built with the Kconfig options in
# devices/sdkconfig.muse-apps. Other targets keep using the upstream component
# from components/muse_apps/idf_component.yml. See README.md for the
# retirement checklist.
set(srcs)
set(include_dirs)
set(lambda_wamr_built FALSE)
# ESP-IDF's first pass over the components only collects requirements:
# nothing to fetch then.
if(CONFIG_LAMBDA_WAMR_ENABLE AND CONFIG_IDF_TARGET_ESP32S31 AND CONFIG_MUSE_APPS_WAMR
   AND NOT CMAKE_BUILD_EARLY_EXPANSION)
    include("${CMAKE_CURRENT_LIST_DIR}/wamr_config.cmake")
    lambda_wamr_fetch()
    if(CONFIG_IDF_TARGET_ARCH_RISCV)
        if(CONFIG_SOC_CPU_HAS_FPU)
            set(lambda_wamr_abi RISCV32_ILP32F)
        else()
            set(lambda_wamr_abi RISCV32_ILP32)
        endif()
    else()
        message(FATAL_ERROR "Arch ${CONFIG_IDF_TARGET_ARCH} is not supported")
    endif()
    set(WAMR_BUILD_TARGET "${lambda_wamr_abi}")
    set(WAMR_BUILD_PLATFORM "esp-idf")
    set(lambda_wamr_definitions "BUILD_TARGET_${lambda_wamr_abi}=1")
    # Each Kconfig option maps to one WAMR CMake variable and an optional
    # WASM_ENABLE_* compile definition; keep the mapping in this one table.
    foreach(option
        "CONFIG_WAMR_ENABLE_INTERP|WAMR_BUILD_INTERP|WASM_ENABLE_INTERP"
        "CONFIG_WAMR_INTERP_FAST|WAMR_BUILD_FAST_INTERP|-"
        "CONFIG_WAMR_ENABLE_AOT|WAMR_BUILD_AOT|WASM_ENABLE_AOT"
        "CONFIG_WAMR_ENABLE_LIBC_BUILTIN|WAMR_BUILD_LIBC_BUILTIN|-"
        "CONFIG_WAMR_INTERP_LOADER_MINI|WAMR_BUILD_MINI_LOADER|-"
        "CONFIG_WAMR_ENABLE_MULTI_MODULE|WAMR_BUILD_MULTI_MODULE|-"
        "CONFIG_WAMR_ENABLE_SHARED_MEMORY|WAMR_BUILD_SHARED_MEMORY|-"
        "CONFIG_WAMR_ENABLE_MEMORY_PROFILING|WAMR_BUILD_MEMORY_PROFILING|-"
        "CONFIG_WAMR_ENABLE_PERF_PROFILING|WAMR_BUILD_PERF_PROFILING|-"
        "CONFIG_WAMR_ENABLE_REF_TYPES|WAMR_BUILD_REF_TYPES|-"
        "CONFIG_WAMR_ENABLE_LIBC_WASI|WAMR_BUILD_LIBC_WASI|-"
        "CONFIG_WAMR_ENABLE_LIB_PTHREAD|WAMR_BUILD_LIB_PTHREAD|-"
    )
        string(REPLACE "|" ";" fields "${option}")
        list(GET fields 0 config_flag)
        list(GET fields 1 build_var)
        list(GET fields 2 define)
        if(${config_flag})
            set(${build_var} 1)
            if(NOT define STREQUAL "-")
                list(APPEND lambda_wamr_definitions "${define}=1")
            endif()
        endif()
    endforeach()
    if(CONFIG_WAMR_BUILD_DEBUG)
        list(APPEND lambda_wamr_definitions BH_DEBUG=1)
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

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS ${include_dirs}
    REQUIRES pthread lwip esp_timer
)

if(lambda_wamr_built)
    idf_component_set_property(lambda_wamr LAMBDA_WAMR_SOURCE_DIR "${LAMBDA_WAMR_SOURCE_DIR}")
    target_compile_options(${COMPONENT_LIB} PRIVATE "-Wno-format")
    target_compile_definitions(${COMPONENT_LIB} PUBLIC ${lambda_wamr_definitions})
endif()
