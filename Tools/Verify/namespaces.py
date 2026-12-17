#!/usr/bin/env python3
"""Enforces the namespace policy: at most two segments, ``NLS::<Module>``.

Why a rule at all
-----------------
Depth had grown to five segments (``NLS::Render::RHI::DX12::Detail``), so naming a
type required knowing the directory it happened to live in, and moving a file
silently renamed its types. Two segments tie a namespace to a module -- the unit
that ships, links, and gets a DLlexport -- while everything finer than that is a
directory detail the header path already encodes.

The rule
--------
1. A C++ namespace declaration is at most ``NLS::<Module>``. Bare ``NLS`` is
   allowed: one segment, already compliant.
2. ``<Module>`` is the CMake target that owns the code (``NLS_Render`` ->
   ``Render``, ``NLS_Math`` -> ``Math``), not the spelling a file happened to
   reuse. A tree-wide rename cannot decide this from text alone -- see the
   migration notes in ``Docs/``.
3. Types deeper than two segments are violations, except:
   * generated reflection code (``NLS::meta``, ``NLS::meta_generated``,
     ``NLS::meta_traits``) and the MetaParser templates that emit it;
   * anything under a ``Gen/`` generated-code directory.
4. C# namespaces (``Nullus.*``) are out of scope; this reads C++ only.

Baseline mode
-------------
The tree does not satisfy the rule yet: 1795 declarations are deeper than two
segments. Rather than block every change until a multi-week migration finishes,
``--baseline`` compares against a recorded file so only *new* violations fail::

    python Tools/Verify/namespaces.py --write-baseline   # once, when adopting
    python Tools/Verify/namespaces.py --baseline         # in CI

A baseline entry is ``<relative path>|<namespace>``. Entries disappear as files
are migrated, so the file shrinks over time and never needs hand-editing.

Why not simply flatten everything
---------------------------------
Flattening is not a rename. Before attempting a tree-wide rewrite, four things
must hold, and in this tree they do not all hold yet:

* Reflected type names are persisted. ``NLS::meta::Type::GetFromName`` resolves a
  component from the string written into ``.scene``/``.prefab`` files, and the
  name comes from ``#type``. Renaming a namespace changes saved assets' type
  identity, so a migration needs a legacy-name alias table. 398 fully qualified
  names are hard-coded, and saved documents in ``TestProject``/``Templates``
  embed them.
* Headers declare exported symbols in ``::Detail``/``::Internal``. 13 such
  namespaces carry ``*_API`` exports and are part of the ABI, so they cannot
  dissolve into an anonymous namespace, and flattening them collides with the
  module-level name (``NLS::Base::GetBackgroundJobWorkerCount`` defined twice).
* Different sub-namespaces legitimately declare same-named types. Flattening
  merges them into a redefinition: ``ShaderStage`` (RHI: ``Fragment`` vs
  Compiler: ``Pixel``), ``RenderPassCommandKind``, ``WindowEventType``,
  ``DocumentState``, ``Value``/``Node``/``Graph`` in VFX.
* Some refs qualify a *helper namespace* rather than a type
  (``BindingPointMap::kPassBindingSpace``), which flattening deletes.

Those are design decisions per module, not a mechanical rewrite, which is why
this tool reports rather than rewrites.
"""

from __future__ import annotations

import argparse
import os
import re
import sys
from pathlib import Path

TOOL_DIR = Path(__file__).resolve().parent
ROOT = TOOL_DIR.parents[1]
BASELINE_PATH = TOOL_DIR / "namespace_baseline.txt"

SKIP_DIRS = {
    "build", "build-lead", "build-asan", "build-retained", "build-linux-check",
    "build-default-check", "build-legacy-check", "build-linux24",
    "build-retained-spikes", "ThirdParty", "Gen", ".git", ".github", ".worktrees",
    "tmp", "node_modules", ".cache", "obj", ".vs", "Install", "App", "Library",
    "Docs", ".codegraph",
    # Historical before/after snapshots kept as evidence by the task-system records;
    # they are frozen copies of old sources and were never part of the live tree.
    "records", "snapshots",
}
SOURCE_EXT = {".h", ".hpp", ".hxx", ".in", ".cpp", ".cc", ".cxx"}
MAX_DEPTH = 2

DECL_RE = re.compile(
    r"(?<![/])((?:inline\s+)?namespace\s+)(NLS(?:::\w+)*)(?=\s*\{)",
    re.M,
)


def strip_comments(text: str) -> str:
    """Blank comments and literals, preserving offsets and newlines.

    A namespace spelled inside a comment must not count, and a string that
    merely contains one must not be mistaken for a declaration.
    """
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("".join(ch if ch == "\n" else " " for ch in text[i:j]))
            i = j
            continue
        if c in "\"'":
            q = c
            j = i + 1
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == q:
                    j += 1
                    break
                j += 1
            out.append("".join(ch if ch == "\n" else " " for ch in text[i:j]))
            i = j
            continue
        out.append(c)
        i += 1
    return "".join(out)


def is_exempt(ns: str, rel: str) -> bool:
    """Generated reflection code keeps whatever namespace the emitter wrote."""
    parts = ns.split("::")
    if len(parts) > 1 and parts[1] in ("meta", "meta_generated", "meta_traits"):
        return True
    norm = rel.replace("\\", "/")
    return "/Gen/" in norm or norm.startswith("Gen/")


def iter_sources(root: Path):
    for base, dirs, files in os.walk(root):
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
        for f in files:
            if Path(f).suffix in SOURCE_EXT:
                p = Path(base) / f
                yield p, os.path.relpath(p, root)


def collect(root: Path):
    violations = []
    declared = set()
    files = 0
    for path, rel in iter_sources(root):
        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        if "namespace" not in text:
            continue
        files += 1
        clean = strip_comments(text)
        for m in DECL_RE.finditer(clean):
            ns = m.group(2)
            declared.add(ns)
            if ns.count("::") + 1 <= MAX_DEPTH or is_exempt(ns, rel):
                continue
            line = clean.count("\n", 0, m.start()) + 1
            violations.append((rel.replace("\\", "/"), line, ns))
    return violations, declared, files


def baseline_key(rel: str, ns: str) -> str:
    return f"{rel}|{ns}"


def load_baseline(path: Path) -> set[str]:
    if not path.exists():
        return set()
    entries = set()
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line and not line.startswith("#"):
            entries.add(line)
    return entries


def main() -> int:
    ap = argparse.ArgumentParser(description="Namespace depth policy check.")
    ap.add_argument("--root", default=str(ROOT))
    ap.add_argument("--list", action="store_true", help="print every violation")
    ap.add_argument("--list-canonical", action="store_true",
                    help="print every declared namespace")
    ap.add_argument("--baseline", action="store_true",
                    help="fail only on violations absent from the baseline file")
    ap.add_argument("--write-baseline", action="store_true",
                    help="record current violations as the accepted baseline")
    args = ap.parse_args()

    root = Path(args.root)
    violations, declared, files = collect(root)

    print(f"Rule: at most {MAX_DEPTH} namespace segments (NLS::<Module>).")
    print(f"Sources scanned: {files}; distinct NLS namespaces: {len(declared)}")

    if args.list_canonical:
        print("\nNamespaces in use:")
        for ns in sorted(declared):
            print("  ", ns)

    if args.write_baseline:
        # One entry per (file, namespace): a file may declare the same deep
        # namespace several times (open/close pairs, inline members), and
        # repeating them would make the file grow without new information.
        lines = sorted({baseline_key(rel, ns) for rel, _, ns in violations})
        BASELINE_PATH.write_text(
            "# Namespace-depth violations accepted at adoption time.\n"
            "# Remove an entry by fixing the declaration; the file shrinks over time.\n"
            + "\n".join(lines) + "\n", encoding="utf-8")
        print(f"\nBaseline written: {BASELINE_PATH} ({len(lines)} entries)")
        return 0

    if args.baseline:
        accepted = load_baseline(BASELINE_PATH)
        new = [v for v in violations if baseline_key(v[0], v[2]) not in accepted]
        stale = {e for e in accepted} - {baseline_key(v[0], v[2]) for v in violations}
        print(f"Baseline entries: {len(accepted)}; violations now: {len(violations)}")
        if stale:
            print(f"{len(stale)} baseline entr(ies) no longer reproduce -- the file "
                  "can be regenerated to keep it honest:")
            for e in sorted(stale)[:5]:
                print("   ", e)
        if not new:
            print("\nOK: no namespace-depth violation outside the baseline.")
            return 0
        print(f"\n{len(new)} NEW violation(s) -- these are not in the baseline:")
        by_file = {}
        for rel, line, ns in new:
            by_file.setdefault(rel, []).append((line, ns))
        if args.list:
            for rel, items in sorted(by_file.items()):
                for line, ns in items:
                    print(f"  {rel}:{line}: {ns}")
        else:
            for rel, items in sorted(by_file.items()):
                print(f"  {rel}: {len(items)} declaration(s)")
        print("\nNew code must declare NLS::<Module>. Implementation-only symbols "
              "belong in an anonymous namespace in the .cpp.")
        return 1

    # plain check: report everything
    if not violations:
        print("\nOK: no namespace is deeper than two segments.")
        return 0
    print(f"\n{len(violations)} violation(s):")
    by_file = {}
    for rel, line, ns in violations:
        by_file.setdefault(rel, []).append((line, ns))
    if args.list:
        for rel, items in sorted(by_file.items()):
            for line, ns in items:
                print(f"  {rel}:{line}: {ns}")
    else:
        for rel, items in sorted(by_file.items()):
            print(f"  {rel}: {len(items)} declaration(s), deepest "
                  f"{max(ns.count('::') + 1 for _, ns in items)}")
    print("\nRule: flatten to NLS::<Module>. See the module docstring for the "
          "concrete obstacles a bulk rename has to clear first.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
