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
if(CONFIG_LAMBDA_FONTS_ENABLE)
    list(APPEND srcs
        "lambda_fonts.c"
        "fonts/lambda_font_latin_16.c"
        "fonts/lambda_font_latin_20.c"
        "fonts/lambda_font_tc_16.c"
        "fonts/lambda_font_tc_20.c"
        "fonts/lambda_font_jp_16.c"
        "fonts/lambda_font_jp_20.c"
        "fonts/lambda_font_thai_16.c"
        "fonts/lambda_font_thai_20.c")
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "."
    PRIV_REQUIRES log
)
