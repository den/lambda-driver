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

"""Component-manifest Kconfig rules name always-defined string proxies.

The ESP-IDF component manager resolves idf_component.yml $CONFIG{} rules before
all managed Kconfigs. A bool whose dependency is unmet is omitted from
sdkconfig.json (for example on Link-only builds), so a rule naming one makes
the configure retry fail. Component Kconfigs therefore expose an unconditional
string proxy for every manifest rule, as MUSE_APPS_WAMR and LAMBDA_FONTS_DEPS do.
"""

from __future__ import annotations

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
CONFIG_LINE = re.compile(r"^\s*config\s+(\w+)\s*$")
NEXT_ENTRY = re.compile(r"^\s*(?:config|menuconfig|menu|endmenu|choice|endchoice|if|endif|comment|source)\b")


def kconfig_definitions() -> dict[str, tuple[bool, bool, Path]]:
    """SYMBOL -> (is string, has depends on, defining file) for component Kconfigs."""
    found: dict[str, tuple[bool, bool, Path]] = {}
    for path in sorted((ROOT / "components").glob("*/Kconfig*")):
        name = None
        indent = 0
        in_help = False
        body: list[str] = []

        def finish() -> None:
            if name is not None:
                found[name] = (any(entry.startswith("string") for entry in body),
                               any(entry.startswith("depends on") for entry in body), path)

        for line in path.read_text(encoding="utf-8").splitlines():
            stripped = line.strip()
            line_indent = len(line) - len(line.lstrip())
            config = CONFIG_LINE.match(line)
            if name is not None and (config or (stripped and line_indent <= indent and NEXT_ENTRY.match(stripped))):
                finish()
                name = None
            if config:
                name, indent, in_help, body = config.group(1), line_indent, False, []
            elif name is not None:
                if not in_help and stripped.startswith(("help", "---help---")):
                    in_help = True
                elif not in_help and stripped:
                    body.append(stripped)
        finish()
    return found


class ComponentManifestRulesTest(unittest.TestCase):
    def test_component_manifest_config_rules_use_always_defined_string_proxies(self) -> None:
        definitions = kconfig_definitions()
        referenced: dict[str, set[str]] = {}
        for manifest in sorted((ROOT / "components").glob("*/idf_component.yml")):
            for symbol in re.findall(r"\$CONFIG\{(\w+)\}", manifest.read_text(encoding="utf-8")):
                referenced.setdefault(symbol, set()).add(str(manifest.relative_to(ROOT)))
        self.assertIn("LAMBDA_FONTS_DEPS", referenced)
        self.assertIn("MUSE_APPS_WAMR", referenced)
        for symbol, manifests in sorted(referenced.items()):
            self.assertIn(symbol, definitions, f"{symbol} is used in {sorted(manifests)} but has no Kconfig definition")
            is_string, has_depends, path = definitions[symbol]
            self.assertTrue(is_string, f"{symbol} in {path.relative_to(ROOT)} must be a string proxy")
            self.assertFalse(has_depends, f"{symbol} in {path.relative_to(ROOT)} must have no depends on clause")


if __name__ == "__main__":
    unittest.main()
