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

import hashlib
import os
import re
import shutil
import subprocess
import tarfile
import tempfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPONENT = ROOT / 'components/lambda_wamr'
CONFIG = COMPONENT / 'wamr_config.cmake'
CACHE = ROOT / 'build-host-wamr'


def pin() -> tuple[str, str, list[str], str, Path]:
    """What wamr_config.cmake pins: version, commit, URLs, SHA-256 and patch."""
    cfg = CONFIG.read_text()
    version = re.search(r'set\(LAMBDA_WAMR_VERSION\s+"?([^"\s)]+)"?\)', cfg).group(1)
    commit = re.search(r'set\(LAMBDA_WAMR_COMMIT\s+"?([^"\s)]+)"?\)', cfg).group(1)
    urls = re.findall(r'"(https://[^"]+)"', re.search(r'set\(LAMBDA_WAMR_URLS\s+([^)]*)\)', cfg).group(1))
    sha = re.search(r'set\(LAMBDA_WAMR_SHA256\s+([0-9a-f]{64})\)', cfg).group(1)
    patch = re.search(r'set\(LAMBDA_WAMR_PATCH\s+"?\$\{CMAKE_CURRENT_LIST_DIR\}/([^"\s)]+)"?\)', cfg).group(1)
    return version, commit, urls, sha, CONFIG.parent / patch


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def tarball() -> Path:
    """The pinned official archive, checked against its SHA-256 (downloaded into CACHE if needed)."""
    version, _, urls, want, _ = pin()
    local = os.environ.get('MUSE_WAMR_TARBALL')
    path = Path(local) if local else CACHE / f'wamr-{version}.tar.gz'
    if not path.is_file():
        if local:
            raise AssertionError(f'MUSE_WAMR_TARBALL={local} is not a file')
        CACHE.mkdir(parents=True, exist_ok=True)
        errors = []
        for url in urls:
            fd, tmp = tempfile.mkstemp(dir=CACHE, suffix='.part')
            try:
                with os.fdopen(fd, 'wb') as out, urllib.request.urlopen(url, timeout=120) as r:
                    shutil.copyfileobj(r, out)
                if sha256(Path(tmp)) == want:
                    os.replace(tmp, path)
                    break
                errors.append(f'{url}: SHA-256 mismatch')
            except OSError as e:
                errors.append(f'{url}: {e}')
            if os.path.exists(tmp):
                os.unlink(tmp)
        else:
            raise AssertionError(
                f"WAMR {version} couldn't be fetched ({'; '.join(errors)}): download the archive "
                f'from {urls[0]} and set MUSE_WAMR_TARBALL to it')
    got = sha256(path)
    if got != want:
        raise AssertionError(f'{path} is not the pinned WAMR {version} archive: SHA-256 {got}, want {want}')
    return path


def source_dir() -> Path:
    """The unpatched official source tree, extracted from the checked archive (once per archive)."""
    version, commit, _, want, _ = pin()
    archive = tarball()
    dest = CACHE / f'wasm-micro-runtime-{version}'
    stamp = dest / '.sha256'
    if stamp.is_file() and stamp.read_text().strip() == want:
        return dest
    CACHE.mkdir(parents=True, exist_ok=True)
    tmp = Path(tempfile.mkdtemp(dir=CACHE, prefix='extract-'))
    try:
        with tarfile.open(archive) as t:
            top = f'wasm-micro-runtime-{commit}/'
            for m in t.getmembers():
                if not (m.name == top[:-1] or m.name.startswith(top)) or not (
                        m.isfile() or m.isdir() or m.issym() or m.islnk()):
                    raise AssertionError(f'unexpected entry in {archive.name}: {m.name}')
            if hasattr(tarfile, 'data_filter'):
                t.extractall(tmp, filter='data')
            else:
                t.extractall(tmp)
        (tmp / top / '.sha256').write_text(want + '\n')
        if dest.exists():
            shutil.rmtree(dest)
        os.replace(tmp / top, dest)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return dest


def patched_dir() -> Path:
    """A copy of the official source with the pinned S31 patch applied, as the component builds it."""
    version, _, _, want, patch = pin()
    source = source_dir()
    patch_hash = sha256(patch)
    dest = CACHE / f'wasm-micro-runtime-{version}-patched'
    stamp = dest / '.stamp'
    stamp_text = f'{want} {patch_hash}\n'
    if stamp.is_file() and stamp.read_text() == stamp_text:
        return dest
    CACHE.mkdir(parents=True, exist_ok=True)
    tmp = Path(tempfile.mkdtemp(dir=CACHE, prefix='patched-'))
    try:
        tree = tmp / 'tree'
        shutil.copytree(source, tree, ignore=shutil.ignore_patterns('.sha256'))
        result = subprocess.run(['git', 'apply', '--whitespace=nowarn', str(patch)], cwd=tree,
                                capture_output=True, text=True)
        if result.returncode != 0:
            raise AssertionError(f'the pinned S31 patch does not apply to the official WAMR {version} archive: '
                                 f'{result.stdout}{result.stderr}')
        (tree / '.stamp').write_text(stamp_text)
        if dest.exists():
            shutil.rmtree(dest)
        os.replace(tree, dest)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return dest
