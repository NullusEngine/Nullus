#!/usr/bin/env python3
"""Fail when code, comments or test names use the reference product brand.

The UI alignment plan allows the reference architecture to be copied, but the repository must not
carry the reference vendor's name in identifiers, comments, logs, test names or build scripts. Design
documents are excluded because they legitimately cite the external reference source.

Word-boundary matching is intentional: ``opportunity`` contains the letter sequence but is not a
brand reference, and a substring check would fail on it.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCAN_ROOTS = ("Runtime", "Project", "Tests", "Tools/CMake", "Tools/Verify")
EXTENSIONS = {".h", ".hpp", ".cpp", ".c", ".cs", ".cmake", ".txt", ".py"}
EXCLUDED_DIRS = {"Dotnet", "Generated"}
BRAND = "Un" + "ity"
PATTERN = re.compile(r"\b(?:" + BRAND + "|" + BRAND.lower() + "|" + BRAND.upper() + r")\b")


def iter_files() -> list[Path]:
    result: list[Path] = []
    for root_name in SCAN_ROOTS:
        root = ROOT / root_name
        if not root.exists():
            continue
        for path in root.rglob("*"):
            if path.resolve() == Path(__file__).resolve():
                continue
            if not path.is_file() or path.suffix not in EXTENSIONS:
                continue
            if any(part in EXCLUDED_DIRS for part in path.parts):
                continue
            result.append(path)
    return sorted(result)


def main() -> int:
    violations: list[str] = []
    for path in iter_files():
        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError as error:
            print(f"unreadable: {path}: {error}", file=sys.stderr)
            return 2
        for line_number, line in enumerate(text.splitlines(), start=1):
            if PATTERN.search(line):
                violations.append(f"{path.relative_to(ROOT)}:{line_number}: {line.strip()}")

    if violations:
        print("Brand word rule failed:")
        for violation in violations:
            print(f"  {violation}")
        return 1

    print("OK: no brand word in code, comments, tests, scripts.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
