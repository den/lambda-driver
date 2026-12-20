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

"""Fetch-and-verify pinned source archives for host tests (libopus, WAMR).

Each wrapper supplies its pin from the component's CMake config. The archive
is checked against its SHA-256 before extraction; a cached archive or tree is
re-checked against the same pin, so a changed pin invalidates it."""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
import os
import shutil
import tarfile
import tempfile
import urllib.request
from pathlib import Path


@dataclass(frozen=True)
class ArchivePin:
    """An upstream source archive pin: version, URLs in preference order, SHA-256."""

    version: str
    urls: tuple[str, ...]
    sha256: str


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


class HostArchive:
    """One pinned upstream archive cached under the esp32 build-host-* directory."""

    def __init__(self, *, label: str, pin: ArchivePin, cache: Path, env: str,
                 filename: str, timeout: int = 120) -> None:
        self.label = label
        self.pin = pin
        self.cache = cache
        self.env = env
        self.filename = filename
        self.timeout = timeout

    def tarball(self) -> Path:
        """The pinned archive, checked against its SHA-256 (downloaded into cache if needed)."""
        local = os.environ.get(self.env)
        path = Path(local) if local else self.cache / self.filename
        if not path.is_file():
            if local:
                raise AssertionError(f'{self.env}={local} is not a file')
            self.cache.mkdir(parents=True, exist_ok=True)
            errors = []
            for url in self.pin.urls:
                fd, tmp = tempfile.mkstemp(dir=self.cache, suffix='.part')
                try:
                    with os.fdopen(fd, 'wb') as out, urllib.request.urlopen(url, timeout=self.timeout) as response:
                        shutil.copyfileobj(response, out)
                    if sha256(Path(tmp)) == self.pin.sha256:
                        os.replace(tmp, path)
                        break
                    errors.append(f'{url}: SHA-256 mismatch')
                except OSError as exc:
                    errors.append(f'{url}: {exc}')
                if os.path.exists(tmp):
                    os.unlink(tmp)
            else:
                raise AssertionError(
                    f"{self.label} {self.pin.version} couldn't be fetched ({'; '.join(errors)}): "
                    f'download {self.filename} from {self.pin.urls[0]} and set {self.env} to it')
        got = sha256(path)
        if got != self.pin.sha256:
            raise AssertionError(
                f'{path} is not the pinned {self.label} {self.pin.version} archive: '
                f'SHA-256 {got}, want {self.pin.sha256}')
        return path

    def extract(self, *, top: str, dest_name: str, allow_links: bool = False) -> Path:
        """The source tree under `top`, extracted from the checked archive (once per archive)."""
        archive = self.tarball()
        dest = self.cache / dest_name
        stamp = dest / '.sha256'
        if stamp.is_file() and stamp.read_text().strip() == self.pin.sha256:
            return dest
        self.cache.mkdir(parents=True, exist_ok=True)
        tmp = Path(tempfile.mkdtemp(dir=self.cache, prefix='extract-'))
        try:
            with tarfile.open(archive) as t:
                top_dir = f'{top}/'
                allowed_links = (tarfile.SYMTYPE, tarfile.LNKTYPE) if allow_links else ()
                for member in t.getmembers():
                    if not (member.name == top or member.name.startswith(top_dir)) or not (
                            member.isfile() or member.isdir() or member.type in allowed_links):
                        raise AssertionError(f'unexpected entry in {archive.name}: {member.name}')
                if hasattr(tarfile, 'data_filter'):
                    t.extractall(tmp, filter='data')
                else:
                    t.extractall(tmp)
            (tmp / top / '.sha256').write_text(self.pin.sha256 + '\n')
            if dest.exists():
                shutil.rmtree(dest)
            os.replace(tmp / top, dest)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
        return dest
