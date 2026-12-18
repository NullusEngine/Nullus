#!/usr/bin/env python3
"""Rejects standard-library facilities that the macOS libc++ does not implement.

The engine builds on three toolchains: MSVC on Windows, libstdc++ on Linux and libc++ on
macOS. libc++ trails the C++20 standard, so a handful of facilities compile on two of the
three and fail on macOS. Each has an engine-layer replacement under Runtime/Base, and the
engine uses only those replacements.

Run with --list to print the replacement table.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

# (pattern, description, engine replacement)
FORBIDDEN = [
    (
        r"std::atomic\s*<\s*std::(?:shared_ptr|weak_ptr)\b",
        "libc++ has no std::atomic<std::shared_ptr<T>> specialisation",
        "NLS::Base::AtomicSharedPtr<T>  (Runtime/Base/Threading/AtomicSharedPtr.h)",
    ),
    (
        r"\bstd::chrono::clock_cast\b",
        "libc++ has no std::chrono::clock_cast",
        "NLS::Base::FileTimeToDateTime / FormatFileTime  (Runtime/Base/Time/FileTime.h)",
    ),
    (
        r"\bstd::jthread\b",
        "libc++ only ships std::jthread from LLVM 19",
        "NLS::Base::JoinableThread  (Runtime/Base/Jobs/JoinableThread.h)",
    ),
    (
        r"\bstd::stop_token\b",
        "libc++ only ships std::stop_token from LLVM 19",
        "NLS::Base::JoinableThread  (Runtime/Base/Jobs/JoinableThread.h)",
    ),
    (
        r"\bstd::is_layout_compatible_v?\b",
        "libc++ has no std::is_layout_compatible",
        "static_assert on sizeof/offsetof, or a plain static_assert",
    ),
    (
        r"\bstd::expected\b",
        "std::expected is C++23 and absent from libc++",
        "std::optional plus an error out-parameter",
    ),
    (
        r"\bstd::mdspan\b",
        "std::mdspan is C++23 and absent from libc++",
        "a flat container with explicit strides",
    ),
    (
        r"\bstd::generator\b",
        "std::generator is C++23 and absent from libc++",
        "a callback or an explicit state machine",
    ),
    (
        r"\bstd::print\s*\(",
        "std::print is C++23 and absent from libc++",
        "NLS_LOG_*  (Runtime/Base/Debug/Logger.h)",
    ),
    (
        r"\bstd::stacktrace\b",
        "std::stacktrace is C++23 and absent from libc++",
        "NLS::Base stack capture  (Runtime/Base/Debug/StackTrace.h)",
    ),
    (
        r"#\s*include\s*<(print|stacktrace|expected|mdspan|generator)>",
        "the header only exists in C++23",
        "the engine replacement for that facility",
    ),
    (
        r"\bstd::ranges::to\b",
        "std::ranges::to is C++23 and absent from libc++",
        "an explicit loop or std::transform into the target container",
    ),
    (
        r"\bstd::ranges::(?:starts_with|ends_with|contains)\b",
        "these range predicates are C++23 and absent from libc++",
        "std::equal / std::search / std::find on the subrange",
    ),
    (
        r"\bstd::byteswap\b",
        "std::byteswap is C++23 and absent from libc++",
        "a manual shift-and-or swap in the owning module",
    ),
    (
        r"\bstd::to_underlying\b",
        "std::to_underlying is C++23 and absent from libc++",
        "static_cast<std::underlying_type_t<T>>",
    ),
    (
        r"\bstd::unreachable\b",
        "std::unreachable is C++23 and absent from libc++",
        "NLS_ASSERT(false) followed by a return, or a default case that logs",
    ),
    (
        r"\bstd::move_only_function\b",
        "std::move_only_function is C++23 and absent from libc++",
        "a std::function with a shared_ptr payload, or a virtual interface",
    ),
    (
        r"\bstd::flat_(?:map|set)\b",
        "the flat containers are C++23 and absent from libc++",
        "std::vector of pairs kept sorted, or std::map",
    ),
    (
        r"\bstd::spanstream\b",
        "std::spanstream is C++23 and absent from libc++",
        "a std::string_view parser over the buffer",
    ),
    (
        r"\bstd::osyncstream\b",
        "libc++ does not implement std::osyncstream",
        "NLS_LOG_*  (Runtime/Base/Debug/Logger.h), which serialises internally",
    ),
    (
        r"std::format\s*\(\s*\"\{:[^\"}]*%",
        "libc++ has no chrono support in std::format",
        "NLS::Base::FormatFileTime, or format the components yourself",
    ),
]

SCAN_ROOTS = ("Runtime", "Project", "Tests")
SKIP_PARTS = ("Gen", "Generated", "ThirdParty", "Vendor", ".cache")
SOURCE_SUFFIXES = {".cpp", ".h", ".inl", ".hpp", ".mm", ".m"}

# A from_chars/to_chars call spanning at most this many lines is treated as one statement.
MAX_STATEMENT_LINES = 6


def strip_comments(text: str) -> str:
    text = re.sub(r"//[^\n]*", "", text)
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return text


def call_arguments(lines: list[str], start: int, callee: str) -> list[str] | None:
    """Returns the comma-split arguments of the call that starts at lines[start]."""
    text = " ".join(line.strip() for line in lines[start:start + MAX_STATEMENT_LINES])
    m = re.search(re.escape(callee) + r"\s*\(", text)
    if not m:
        return None
    depth = 1
    i = m.end()
    while i < len(text) and depth > 0:
        if text[i] == "(":
            depth += 1
        elif text[i] == ")":
            depth -= 1
        i += 1
    if depth != 0:
        return None
    args = text[m.end():i - 1]
    parts, depth, start_idx = [], 0, 0
    for k, ch in enumerate(args):
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        elif ch == "," and depth == 0:
            parts.append(args[start_idx:k].strip())
            start_idx = k + 1
    parts.append(args[start_idx:].strip())
    return parts


def nearest_declared_type(lines: list[str], call_line: int, identifier: str) -> str | None:
    """Walks back from the call to the nearest declaration of identifier."""
    pattern = re.compile(r"\b(float|double|int8_t|uint8_t|int16_t|uint16_t|int32_t|uint32_t|"
                         r"int64_t|uint64_t|int|uint|size_t|long|short|auto)\s*[&*]*\s*"
                         + re.escape(identifier) + r"\b")
    for k in range(call_line, max(-1, call_line - 300), -1):
        m = pattern.search(lines[k])
        if m:
            return m.group(1)
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--list", action="store_true", help="print the replacement table")
    args = parser.parse_args()

    if args.list:
        for _, description, replacement in FORBIDDEN:
            print(f"{description}\n    use {replacement}\n")
        return 0

    problems: list[tuple[str, int, str, str]] = []

    for root_name in SCAN_ROOTS:
        root = ROOT / root_name
        if not root.is_dir():
            continue
        for path in root.rglob("*"):
            if not path.is_file() or path.suffix not in SOURCE_SUFFIXES:
                continue
            if any(part in path.parts for part in SKIP_PARTS):
                continue
            try:
                raw = path.read_text(encoding="utf-8", errors="strict")
            except (OSError, UnicodeDecodeError):
                continue
            body = strip_comments(raw)
            lines = body.splitlines()

            for pattern, description, replacement in FORBIDDEN:
                for m in re.finditer(pattern, body):
                    line = body[: m.start()].count("\n") + 1
                    problems.append((path.relative_to(ROOT).as_posix(), line, description, replacement))

            # Floating-point from_chars/to_chars: resolve the destination by its nearest
            # declaration, so an int32_t named `value` in the same file is not reported.
            for index, line in enumerate(lines):
                for callee, first_arg in (("std::from_chars", False), ("std::to_chars", True)):
                    if callee not in line:
                        continue
                    call = call_arguments(lines, index, callee)
                    if not call:
                        continue
                    target = call[0] if first_arg else call[-1]
                    ident = re.match(r"[A-Za-z_]\w*", target)
                    if not ident:
                        continue
                    kind = nearest_declared_type(lines, index, ident.group(0))
                    if kind not in ("float", "double"):
                        continue
                    problems.append((
                        path.relative_to(ROOT).as_posix(), index + 1,
                        f"{callee} with a floating-point destination has no libc++ overload",
                        "NLS::Base::ParseFloatingPoint / FormatFloatingPoint "
                        "(Runtime/Base/Common/ParseFloatingPoint.h)",
                    ))

    if not problems:
        print("no libc++ gaps: every scanned file uses the engine replacements")
        return 0

    print(f"{len(problems)} libc++ gap(s) found:\n")
    for rel, line, description, replacement in problems:
        print(f"{rel}:{line}")
        print(f"    {description}")
        print(f"    use {replacement}\n")
    return 1


if __name__ == "__main__":
    sys.exit(main())
