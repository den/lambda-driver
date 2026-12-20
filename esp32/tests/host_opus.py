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

"""libopus's source for a host build: the release the firmware builds, which
components/libopus/opus_config.cmake pins (its URLs and SHA-256), fetched once
and checked the same way.

The tests find it by themselves: MUSE_OPUS_TARBALL if set (a local copy of the
release archive), else build-host-opus/ (where an earlier run left it), else
they download it there. The archive's SHA-256 is checked every time, before
anything in it is used. Without one, a test that needs it fails, saying how to
get it: never a skip."""

from __future__ import annotations

import re
from pathlib import Path

from host_archive import ArchivePin, HostArchive, sha256

ROOT = Path(__file__).resolve().parents[1]
CONFIG = ROOT / 'components/libopus/opus_config.cmake'
CACHE = ROOT / 'build-host-opus'


def pin() -> ArchivePin:
    """The release opus_config.cmake pins: its version, its URLs and its SHA-256."""
    cfg = CONFIG.read_text()
    version = re.search(r'set\(MG_OPUS_VERSION\s+(\S+)\)', cfg).group(1)
    urls = tuple(re.findall(r'"(https://[^"]+)"', re.search(r'set\(MG_OPUS_URLS\s+([^)]*)\)', cfg).group(1)))
    sha = re.search(r'set\(MG_OPUS_SHA256\s+([0-9a-f]{64})\)', cfg).group(1)
    return ArchivePin(version, urls, sha)


def _archive(p: ArchivePin) -> HostArchive:
    return HostArchive(label='libopus', pin=p, cache=CACHE, env='MUSE_OPUS_TARBALL',
                       filename=f'opus-{p.version}.tar.gz', timeout=60)


def tarball() -> Path:
    """The release archive, checked against the pinned SHA-256 (downloaded into CACHE if needed)."""
    return _archive(pin()).tarball()


def opus_dir() -> Path:
    """The release's source tree, extracted from the checked archive (once per archive)."""
    p = pin()
    return _archive(p).extract(top=f'opus-{p.version}', dest_name=f'opus-{p.version}')
