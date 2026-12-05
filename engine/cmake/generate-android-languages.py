# SPDX-License-Identifier: MPL-2.0
"""Generate the Android picker's table from the native game's wire language order."""
from pathlib import Path
import re
import sys


header, output = map(Path, sys.argv[1:])
table = header.read_text(encoding="utf-8").split("game_languages{{", 1)[1].split("}};", 1)[0]
quoted = r'"(?:[^"\\]|\\.)*"'
entries = re.findall(r"\{\s*(" + quoted + r")\s*,\s*(" + quoted + r")\s*,\s*" + quoted + r"\s*\}", table)
if len(entries) != 20 or len(set(code for code, _ in entries)) != len(entries):
    raise ValueError("Expected the 20 unique engine language codes")
output.parent.mkdir(parents=True, exist_ok=True)
output.write_text(
    "// Generated from include/odh/game_languages.hpp by engine/cmake/generate-android-languages.py.\n"
    "package org.opendollhouse;\n\n"
    "final class GameLanguages {\n"
    "    static final String[] CODES = {" + ", ".join(code for code, _ in entries) + "};\n"
    "    static final String[] NAMES = {" + ", ".join(name for _, name in entries) + "};\n"
    "    private GameLanguages() {}\n"
    "}\n",
    encoding="utf-8",
)
