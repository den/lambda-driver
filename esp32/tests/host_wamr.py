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

"""WAMR's official source archive for host checks: the release and commit
components/lambda_wamr/wamr_config.cmake pins (its URLs and SHA-256), fetched
once and checked the same way.

The tests find it by themselves: MUSE_WAMR_TARBALL if set (a local copy of the
official archive), else build-host-wamr/ (where an earlier run left it), else
they download it there. The archive's SHA-256 is checked every time, before
anything in it is used. Without one, a test that needs it fails, saying how to
get it: never a skip."""

from __future__ import annotations

from dataclasses import dataclass
import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

from host_archive import ArchivePin, HostArchive, sha256

ROOT = Path(__file__).resolve().parents[1]
COMPONENT = ROOT / 'components/lambda_wamr'
CONFIG = COMPONENT / 'wamr_config.cmake'
CACHE = ROOT / 'build-host-wamr'


@dataclass(frozen=True)
class WamrPin:
    """What wamr_config.cmake pins: version, commit, URLs, SHA-256 and patch path."""

    version: str
    commit: str
    urls: tuple[str, ...]
    sha256: str
    patch: Path


def pin() -> WamrPin:
    """What wamr_config.cmake pins: version, commit, URLs, SHA-256 and patch."""
    cfg = CONFIG.read_text()
    version = re.search(r'set\(LAMBDA_WAMR_VERSION\s+"?([^"\s)]+)"?\)', cfg).group(1)
    commit = re.search(r'set\(LAMBDA_WAMR_COMMIT\s+"?([^"\s)]+)"?\)', cfg).group(1)
    urls = tuple(re.findall(r'"(https://[^"]+)"', re.search(r'set\(LAMBDA_WAMR_URLS\s+([^)]*)\)', cfg).group(1)))
    sha = re.search(r'set\(LAMBDA_WAMR_SHA256\s+([0-9a-f]{64})\)', cfg).group(1)
    patch = re.search(r'set\(LAMBDA_WAMR_PATCH\s+"?\$\{CMAKE_CURRENT_LIST_DIR\}/([^"\s)]+)"?\)', cfg).group(1)
    return WamrPin(version, commit, urls, sha, CONFIG.parent / patch)


def _archive(p: WamrPin) -> HostArchive:
    return HostArchive(label='WAMR', pin=ArchivePin(p.version, p.urls, p.sha256), cache=CACHE,
                       env='MUSE_WAMR_TARBALL', filename=f'wamr-{p.version}.tar.gz')


def tarball() -> Path:
    """The pinned official archive, checked against its SHA-256 (downloaded into CACHE if needed)."""
    return _archive(pin()).tarball()


def source_dir() -> Path:
    """The unpatched official source tree, extracted from the checked archive (once per archive)."""
    p = pin()
    return _archive(p).extract(top=f'wasm-micro-runtime-{p.commit}',
                               dest_name=f'wasm-micro-runtime-{p.version}', allow_links=True)


def patched_dir() -> Path:
    """A copy of the official source with the pinned S31 patch applied, as the component builds it."""
    p = pin()
    source = source_dir()
    patch_hash = sha256(p.patch)
    dest = CACHE / f'wasm-micro-runtime-{p.version}-patched'
    stamp = dest / '.stamp'
    stamp_text = f'{p.sha256} {patch_hash}\n'
    if stamp.is_file() and stamp.read_text() == stamp_text:
        return dest
    CACHE.mkdir(parents=True, exist_ok=True)
    tmp = Path(tempfile.mkdtemp(dir=CACHE, prefix='patched-'))
    try:
        tree = tmp / 'tree'
        shutil.copytree(source, tree, ignore=shutil.ignore_patterns('.sha256'))
        result = subprocess.run(['git', 'apply', '--whitespace=nowarn', str(p.patch)], cwd=tree,
                                capture_output=True, text=True)
        if result.returncode != 0:
            raise AssertionError(f'the pinned S31 patch does not apply to the official WAMR {p.version} archive: '
                                 f'{result.stdout}{result.stderr}')
        (tree / '.stamp').write_text(stamp_text)
        if dest.exists():
            shutil.rmtree(dest)
        os.replace(tree, dest)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return dest
