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

# LVGL 9.6.0 decompresses compressed font glyphs with shared global state.
#
# lv_font_fmt_txt.c keeps the RLE decoder's cursor, bit position and previous
# pixel in LV_GLOBAL_DEFAULT()->font_fmt_rle, one set for the whole library.
# With LV_DRAW_SW_DRAW_UNIT_CNT > 1 (2 on the boards here), the software draw
# threads decompress glyphs at the same time: each rle_init()/rle_next() pair
# overwrites the other thread's state, so compressed glyph bitmaps come out
# as random fragments (LVGL issue #8684). The fork's lambda_fonts TC and Thai
# faces are LVGL-compressed, so the app UI's CJK and Thai text is hit hardest
# when many labels are drawn in one refresh.
#
# So the build compiles a copy of that file with the RLE state on decompress()'s
# own stack, passed to decompress_line(), rle_init() and rle_next() (upstream's
# fix in lvgl/lvgl#10938's discussion, Trigger239's 3cc1a02). No global state
# remains: each draw thread decompresses its own glyph.
#
# LVGL must be 9.6.0, each edit must match its file exactly once and the result
# must have its sha256 below, or the build stops. On an LVGL version bump or an
# upstream sync, check whether the release fixes it (then drop this file) or
# re-derive the edits and the hash. To tell: inspect the new LVGL's
# lv_global.h for `font_fmt_rle` and lv_font_fmt_txt.c for
# `LV_GLOBAL_DEFAULT()->font_fmt_rle` / `#define font_rle`, and whether
# decompress() keeps its RLE state on its own stack (or passes an explicit
# state to rle_init/decompress_line/rle_next). If the global state is gone,
# the fix is no longer required: drop this file, its include hooks, its test and
# vector, and the AGENTS.md note. If the global state remains and
# LV_DRAW_SW_DRAW_UNIT_CNT is still above 1, the fix is still required: update
# MUSE_LVGL_FONT_RLE_FIX_VERSION and the edits/hash (and the vector) as needed.
# The host test tests/test_lvgl_font_rle_fix.py runs the edits on 9.6.0's file
# (tests/vectors/lvgl/lv_font_fmt_txt_9.6.0.c).

set(MUSE_LVGL_FONT_RLE_FIX_VERSION "9.6.0")
# sha256 of the fixed copy: 9.6.0's lv_font_fmt_txt.c with the edits below.
set(MUSE_LVGL_FONT_RLE_FIX_SHA256 "6fecbe04a7e4596b88974989d32dd48c4c9ce4259b1ae1fc1dc4dae4782b51ea")
set(MUSE_LVGL_FONT_RLE_FIX_SOURCE src/font/fmt_txt/lv_font_fmt_txt.c)
set(MUSE_LVGL_FONT_RLE_FIX_FILE "${CMAKE_CURRENT_LIST_FILE}")

# Replaces `old` with `new` in `code` into out_var, stopping the build unless
# `old` is in `code` exactly once (`what` names the edit for the message).
function(muse_lvgl_font_rle_fix_once code old new what out_var)
    string(LENGTH "${code}" whole)
    string(REPLACE "${old}" "" without "${code}")
    string(LENGTH "${without}" rest)
    string(LENGTH "${old}" size)
    math(EXPR count "(${whole} - ${rest}) / ${size}")
    if(NOT count EQUAL 1)
        message(FATAL_ERROR
            "LVGL font RLE fix: ${what} matches ${count} times, not once (not LVGL "
            "${MUSE_LVGL_FONT_RLE_FIX_VERSION}'s text any more): re-check it and update or drop "
            "cmake/lvgl_font_rle_fix.cmake (esp32/AGENTS.md, Configuration gotchas).")
    endif()
    string(REPLACE "${old}" "${new}" code "${code}")
    set(${out_var} "${code}" PARENT_SCOPE)
endfunction()

# Rewrites lv_font_fmt_txt.c's text (code) into out_var: decompress() keeps its
# RLE state on its own stack and the helpers take it as an argument.
function(muse_lvgl_font_rle_fix_text code out_var)
    muse_lvgl_font_rle_fix_once("${code}" [=[
#if LV_USE_FONT_COMPRESSED
    #define font_rle LV_GLOBAL_DEFAULT()->font_fmt_rle
#endif /*LV_USE_FONT_COMPRESSED*/

]=] [==[
]==] "edit 1 of lv_font_fmt_txt.c" code)
    muse_lvgl_font_rle_fix_once("${code}" [=[
    static void decompress(const uint8_t * in, uint8_t * out, int32_t w, int32_t h, uint8_t bpp, bool prefilter);
    static inline void decompress_line(uint8_t * out, int32_t w);
    static inline uint8_t get_bits(const uint8_t * in, uint32_t bit_pos, uint8_t len);
    static inline void rle_init(const uint8_t * in,  uint8_t bpp);
    static inline uint8_t rle_next(void);
]=] [=[
    static void decompress(const uint8_t * in, uint8_t * out, int32_t w, int32_t h, uint8_t bpp, bool prefilter);
    static inline void decompress_line(lv_font_fmt_rle_t * rle, uint8_t * out, int32_t w);
    static inline uint8_t get_bits(const uint8_t * in, uint32_t bit_pos, uint8_t len);
    static inline void rle_init(lv_font_fmt_rle_t * rle, const uint8_t * in,  uint8_t bpp);
    static inline uint8_t rle_next(lv_font_fmt_rle_t * rle);
]=] "edit 2 of lv_font_fmt_txt.c" code)
    muse_lvgl_font_rle_fix_once("${code}" [=[
    rle_init(in, bpp);

    uint8_t * line_buf1 = lv_malloc(w);
]=] [=[
    lv_font_fmt_rle_t rle;
    rle_init(&rle, in, bpp);

    uint8_t * line_buf1 = lv_malloc(w);
]=] "edit 3 of lv_font_fmt_txt.c" code)
    muse_lvgl_font_rle_fix_once("${code}" [=[
    decompress_line(line_buf1, w);

    int32_t y;
]=] [=[
    decompress_line(&rle, line_buf1, w);

    int32_t y;
]=] "edit 4 of lv_font_fmt_txt.c" code)
    muse_lvgl_font_rle_fix_once("${code}" [=[
        if(prefilter) {
            decompress_line(line_buf2, w);
]=] [=[
        if(prefilter) {
            decompress_line(&rle, line_buf2, w);
]=] "edit 5 of lv_font_fmt_txt.c" code)
    muse_lvgl_font_rle_fix_once("${code}" [=[
        else {
            decompress_line(line_buf1, w);
]=] [=[
        else {
            decompress_line(&rle, line_buf1, w);
]=] "edit 6 of lv_font_fmt_txt.c" code)
    muse_lvgl_font_rle_fix_once("${code}" [=[
static inline void decompress_line(uint8_t * out, int32_t w)
{
    LV_ASSERT(out != NULL);
    int32_t i;
    for(i = 0; i < w; i++) {
        out[i] = rle_next();
    }
}
]=] [=[
static inline void decompress_line(lv_font_fmt_rle_t * rle, uint8_t * out, int32_t w)
{
    LV_ASSERT(out != NULL);
    int32_t i;
    for(i = 0; i < w; i++) {
        out[i] = rle_next(rle);
    }
}
]=] "edit 7 of lv_font_fmt_txt.c" code)
    muse_lvgl_font_rle_fix_once("${code}" [=[
static inline void rle_init(const uint8_t * in,  uint8_t bpp)
{
    LV_ASSERT(in != NULL);
    lv_font_fmt_rle_t * rle = &font_rle;
    rle->in = in;
]=] [=[
static inline void rle_init(lv_font_fmt_rle_t * rle, const uint8_t * in,  uint8_t bpp)
{
    LV_ASSERT(in != NULL);
    rle->in = in;
]=] "edit 8 of lv_font_fmt_txt.c" code)
    muse_lvgl_font_rle_fix_once("${code}" [=[
static inline uint8_t rle_next(void)
{
    uint8_t v = 0;
    uint8_t ret = 0;
    lv_font_fmt_rle_t * rle = &font_rle;
]=] [=[
static inline uint8_t rle_next(lv_font_fmt_rle_t * rle)
{
    uint8_t v = 0;
    uint8_t ret = 0;
]=] "edit 9 of lv_font_fmt_txt.c" code)
    set(${out_var} "${code}" PARENT_SCOPE)
endfunction()

# LVGL's version from the root of its tree (`lvgl_dir`), "" when unknown.
function(muse_lvgl_font_rle_version lvgl_dir out_var)
    set(ver "")
    foreach(f "${lvgl_dir}/include/lvgl/lv_version.h" "${lvgl_dir}/lv_version.h")
        if(ver STREQUAL "" AND EXISTS "${f}")
            file(STRINGS "${f}" lines REGEX "define LVGL_VERSION_(MAJOR|MINOR|PATCH) ")
            if(lines MATCHES "MAJOR +([0-9]+).*MINOR +([0-9]+).*PATCH +([0-9]+)")
                set(ver "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}")
            endif()
        endif()
    endforeach()
    set(${out_var} "${ver}" PARENT_SCOPE)
endfunction()

# Writes `code` to `out` unless it already holds it (so the copy isn't rebuilt).
function(muse_lvgl_font_rle_fix_write out code)
    get_filename_component(parent "${out}" DIRECTORY)
    file(MAKE_DIRECTORY "${parent}")
    set(previous "")
    if(EXISTS "${out}")
        file(READ "${out}" previous)
    endif()
    if(NOT previous STREQUAL code)
        file(WRITE "${out}" "${code}")
    endif()
endfunction()

# Writes the fixed copy of lv_font_fmt_txt.c (LVGL's tree at `lvgl_dir`) under
# `dir` and hands back its path. Shared by the firmware build below and the
# simulator (simulator/CMakeLists.txt).
function(muse_lvgl_font_rle_fix_file lvgl_dir dir out_var)
    muse_lvgl_font_rle_version("${lvgl_dir}" ver)
    if(NOT ver STREQUAL MUSE_LVGL_FONT_RLE_FIX_VERSION)
        message(FATAL_ERROR
            "LVGL is '${ver}', the font RLE fix was made for ${MUSE_LVGL_FONT_RLE_FIX_VERSION}: re-check "
            "lv_font_fmt_txt.c and update or drop cmake/lvgl_font_rle_fix.cmake (drop it if the new LVGL's "
            "lv_global.h has no font_fmt_rle and decompress() no longer uses a global RLE state; "
            "esp32/AGENTS.md, Configuration gotchas).")
    endif()
    set(src "${lvgl_dir}/${MUSE_LVGL_FONT_RLE_FIX_SOURCE}")
    if(NOT EXISTS "${src}")
        message(FATAL_ERROR "LVGL font RLE fix: LVGL ${ver} has no ${src}: update cmake/lvgl_font_rle_fix.cmake.")
    endif()
    file(READ "${src}" code)
    muse_lvgl_font_rle_fix_text("${code}" code)
    string(SHA256 fixed_sha "${code}")
    if(NOT fixed_sha STREQUAL MUSE_LVGL_FONT_RLE_FIX_SHA256)
        message(FATAL_ERROR
            "LVGL font RLE fix: the fixed copy of ${src} isn't the one this fix was made for: sha256 "
            "${fixed_sha}. Re-check lv_font_fmt_txt.c and cmake/lvgl_font_rle_fix.cmake (esp32/AGENTS.md, "
            "Configuration gotchas).")
    endif()
    set(out "${dir}/${MUSE_LVGL_FONT_RLE_FIX_SOURCE}")
    # At the original's path under `dir`, so the copy's relative includes,
    # tried first beside it, stay in `dir` and fall back to LVGL's tree.
    muse_lvgl_font_rle_fix_write("${out}" "${code}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MUSE_LVGL_FONT_RLE_FIX_FILE}")
    set(${out_var} "${out}" PARENT_SCOPE)
endfunction()

# Swaps the fixed copy (`fixed`, from muse_lvgl_font_rle_fix_file()) into a
# target's sources, in place of LVGL's own (`src`, whose directory the copy
# still includes from).
function(muse_lvgl_font_rle_fix_target target fixed lvgl_dir)
    set(src "${lvgl_dir}/${MUSE_LVGL_FONT_RLE_FIX_SOURCE}")
    get_target_property(srcs ${target} SOURCES)
    get_filename_component(src_name "${src}" NAME)
    get_filename_component(src_parent "${src}" DIRECTORY)
    get_filename_component(src_parent "${src_parent}" NAME)
    string(REPLACE "." "\\." src_tail "${src_parent}/${src_name}")
    set(new_srcs "")
    set(swapped 0)
    foreach(s IN LISTS srcs)
        if(s MATCHES "(^|/)${src_tail}$")
            list(APPEND new_srcs "${fixed}")
            math(EXPR swapped "${swapped} + 1")
        else()
            list(APPEND new_srcs "${s}")
        endif()
    endforeach()
    if(NOT swapped EQUAL 1)
        message(FATAL_ERROR "LVGL font RLE fix: ${src_name} isn't in ${target}'s sources once "
                            "(${swapped}): update cmake/lvgl_font_rle_fix.cmake.")
    endif()
    set_property(TARGET ${target} PROPERTY SOURCES ${new_srcs})
    # The copy is compiled outside LVGL's tree, so its own includes
    # ("../lv_font_private.h", "lv_font_fmt_txt_private.h") need the
    # original's directory, in the directory scope that compiles the target.
    get_filename_component(src_dir "${src}" DIRECTORY)
    set_source_files_properties("${fixed}" TARGET_DIRECTORY ${target} PROPERTIES INCLUDE_DIRECTORIES "${src_dir}")
endfunction()

# In an ESP-IDF project build (after project()): compile the fixed copy in
# LVGL's library, when the build has LVGL at all (cmake/lvgl_component.cmake
# has stopped a build whose LVGL is another component). The host test includes
# this file with `cmake -P`, and the simulator calls the functions above
# itself, so neither reaches here.
if(NOT CMAKE_SCRIPT_MODE_FILE AND COMMAND idf_build_get_property)
    idf_build_get_property(_muse_lvgl_fr_components BUILD_COMPONENTS)
    if(lvgl__lvgl IN_LIST _muse_lvgl_fr_components)
        idf_component_get_property(_muse_lvgl_fr_lib lvgl__lvgl COMPONENT_LIB)
        idf_component_get_property(_muse_lvgl_fr_dir lvgl__lvgl COMPONENT_DIR)
        muse_lvgl_font_rle_fix_file("${_muse_lvgl_fr_dir}" "${CMAKE_BINARY_DIR}/lvgl_font_rle_fix"
                                    _muse_lvgl_fr_fixed)
        muse_lvgl_font_rle_fix_target(${_muse_lvgl_fr_lib} "${_muse_lvgl_fr_fixed}" "${_muse_lvgl_fr_dir}")
        message(STATUS "LVGL ${MUSE_LVGL_FONT_RLE_FIX_VERSION}: per-thread compressed font RLE state "
                       "(cmake/lvgl_font_rle_fix.cmake)")
    endif()
endif()
