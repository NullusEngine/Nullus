"""Canonical hashing for adopted (in-tree) third-party payloads.

A dependency whose upstream archive is unreachable is adopted into the tree and
pinned by a whole-tree hash. The value is only meaningful if every producer and
every checker computes it the same way, so this module is the single
implementation: `test_pristine.py` verifies with it, `setup_dependencies.py
--adopt` records with it, and `--hash-tree` prints it.

Layout: for each file, in sorted relative-path order, feed the POSIX relative
path, a NUL separator, the lower-case hex SHA-256 of the file, and a newline.
Lower-case hex keeps the value stable regardless of how a platform formats
digests, and sorting by path keeps it stable regardless of filesystem order.
"""

from __future__ import annotations

import hashlib
from pathlib import Path

# Directory names that must never influence a payload hash.
SKIP_DIR_NAMES = {".git", "__pycache__"}


def file_sha256(path: Path) -> str:
    """Lower-case hex SHA-256 of one file."""
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def iter_payload_files(directory: Path) -> list[Path]:
    """Every file under directory that contributes to the hash.

    Sorted by the full path object, matching the implementation this replaced:
    sorting by relative path yields a different order for the same set of files
    and therefore a different digest, which would silently invalidate every
    treeHash already recorded.
    """
    files = []
    for path in directory.rglob("*"):
        if not path.is_file():
            continue
        if any(part in SKIP_DIR_NAMES for part in path.parts):
            continue
        files.append(path)
    files.sort()
    return files


def tree_hash(directory: Path) -> str:
    """Stable hash of every file's relative path and content under directory."""
    directory = Path(directory)
    if not directory.is_dir():
        raise NotADirectoryError(f"not a directory: {directory}")

    digest = hashlib.sha256()
    for path in iter_payload_files(directory):
        relative = path.relative_to(directory).as_posix()
        digest.update(relative.encode("utf-8"))
        digest.update(b"\0")
        digest.update(file_sha256(path).encode("ascii"))
        digest.update(b"\n")
    return digest.hexdigest()
