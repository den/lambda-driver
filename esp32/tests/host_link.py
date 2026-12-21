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

"""Common link flags for compiled host harnesses.

Linux keeps libm separate from libc, so a harness calling lroundf(), powf() or
sinf() needs -lm. macOS folds libm into libSystem, which hides a missing flag
locally. Harnesses that link libm users take their link flags from here;
test_host_link_flags keeps the libm-linked ones on it.
"""
from __future__ import annotations


def link_flags() -> list[str]:
    """The libraries C harness executables link against."""
    return ["-lm"]
