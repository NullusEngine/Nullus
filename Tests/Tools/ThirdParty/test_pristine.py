#!/usr/bin/env python3
"""Enforce the third-party rule: libraries are never modified.

Two invariants, both machine-checkable:

1. A dependency whose upstream source is downloadable must not live in the
   working tree at all. It is fetched into ThirdParty/.cache and compiled from
   there, so a checkout can never drift from upstream bytes.
2. A dependency that must stay in-tree (because no upstream archive is
   reachable, or it was adopted as engine code) must be registered with an
   explicit tree hash, so drift is visible instead of silent.

Run directly:

    python Tests/Tools/ThirdParty/test_pristine.py

Exits non-zero and prints every violation. Intended for CI and pre-commit.
"""

import json
import subprocess
import sys
import textwrap
from pathlib import Path

# The payload hash has one implementation, shared with the manifest writer so
# a recorded treeHash can never disagree with what this check computes.
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Tools" / "ThirdParty"))
from payload_hash import tree_hash  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[3]
MANIFEST = REPO_ROOT / "ThirdParty" / "dependencies.json"

# Dependencies that are engine code now, not third-party libraries. They are
# exempt from the "must not be in the tree" rule because the engine owns them.
ENGINE_OWNED = {
    "framegraph": "Adopted into Runtime/Rendering/FrameGraph; upstream unreachable.",
}

# Files a vendored directory may carry that are not upstream: build glue and
# notes live here so library directories stay byte-identical to upstream.
ALLOWED_EXTRA_DIRS = {"cmake", "notes"}


def tracked_files(pathspec: str) -> list[str]:
    result = subprocess.run(
        ["git", "ls-files", pathspec],
        cwd=REPO_ROOT,
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        return []
    return [line for line in result.stdout.splitlines() if line]


def load_manifest() -> dict:
    if not MANIFEST.exists():
        return {"schemaVersion": 0, "dependencies": {}}
    return json.loads(MANIFEST.read_text(encoding="utf-8"))


def check_no_vendored_tree(manifest: dict, failures: list[str]) -> None:
    """A fetchable or installed dependency must not be present in the tree."""
    for dependency_id, entry in manifest.get("dependencies", {}).items():
        upstream = entry.get("upstream")
        if upstream == "installer":
            # Installer-based SDKs land inside the repository, but never in
            # version control: the installed payload is a local build artefact.
            for candidate in installer_install_paths(entry):
                if tracked_files(candidate):
                    failures.append(
                        f"{dependency_id}: installed SDK payload is tracked at "
                        f"{candidate}. The installer output must stay untracked."
                    )
            continue
        if upstream != "available":
            continue
        path = REPO_ROOT / "ThirdParty" / dependency_id
        if path.exists() and tracked_files(f"ThirdParty/{dependency_id}"):
            failures.append(
                f"{dependency_id}: upstream is available but the library is "
                f"tracked in the tree at ThirdParty/{dependency_id}. "
                "Move it to the download cache and compile from there."
            )


def installer_install_paths(entry: dict) -> list[str]:
    """Repository-relative paths an installer entry writes its payload into.

    sdkRoot is used rather than installRoot: the install root can also hold
    tracked documentation (ThirdParty/FBX/README.md), so checking it would
    report the readme as a leaked payload.
    """
    paths: list[str] = []
    for platform_data in (entry.get("platforms") or {}).values():
        if not isinstance(platform_data, dict):
            continue
        packages = ([platform_data] if "sdkRoot" in platform_data
                    else [value for value in platform_data.values()
                          if isinstance(value, dict)])
        for package in packages:
            sdk_root = package.get("sdkRoot")
            if sdk_root:
                paths.append(str(sdk_root).replace("\\", "/"))
    return paths


def check_registered_tree_hashes(manifest: dict, failures: list[str]) -> None:
    """In-tree dependencies must match their registered tree hash."""
    for dependency_id, entry in manifest.get("dependencies", {}).items():
        if entry.get("upstream") not in ("unavailable", "engine-owned"):
            continue
        path = REPO_ROOT / "ThirdParty" / dependency_id
        if entry.get("upstream") == "engine-owned":
            engine_path = REPO_ROOT / entry.get("path", "")
            if not entry.get("path") or not engine_path.exists():
                failures.append(
                    f"{dependency_id}: declared engine-owned but its path is "
                    "missing; record where the adopted sources live."
                )
            continue
        expected = entry.get("treeHash")
        if not path.exists():
            failures.append(
                f"{dependency_id}: no upstream archive and no in-tree copy; "
                "the dependency is unavailable."
            )
            continue
        if not expected:
            failures.append(
                f"{dependency_id}: kept in-tree without a treeHash. Record one "
                "so drift from the adopted revision is detectable."
            )
            continue
        actual = tree_hash(path)
        if actual != expected:
            failures.append(
                f"{dependency_id}: tree hash drifted from the recorded revision.\n"
                f"  recorded: {expected}\n"
                f"  actual:   {actual}"
            )


def check_foreign_files(manifest: dict, failures: list[str]) -> None:
    """In-tree library directories must not carry non-upstream build files."""
    for dependency_id, entry in manifest.get("dependencies", {}).items():
        if entry.get("upstream") != "unavailable":
            continue
        path = REPO_ROOT / "ThirdParty" / dependency_id
        if not path.exists():
            continue
        for build_file in ("CMakeLists.txt", "README.nullus.md", "sources.json", "UPSTREAM.md"):
            candidate = path / build_file
            if candidate.exists():
                failures.append(
                    f"{dependency_id}: {build_file} sits inside the library "
                    "directory. Build glue belongs in ThirdParty/cmake, notes "
                    "in ThirdParty/notes."
                )


def check_notices_current(failures: list[str]) -> None:
    """The generated attribution bundle must match the manifest.

    Shipping a stale notices file is a licence-compliance defect, so it is
    checked here rather than left to release engineering.
    """
    generator = REPO_ROOT / "Tools" / "ThirdParty" / "generate_notices.py"
    if not generator.exists():
        failures.append(
            "Tools/ThirdParty/generate_notices.py is missing; third-party "
            "attribution cannot be regenerated.")
        return
    result = subprocess.run(
        [sys.executable, str(generator), "--check"],
        cwd=str(REPO_ROOT), capture_output=True, text=True,
    )
    if result.returncode != 0:
        detail = (result.stderr or result.stdout).strip().splitlines()
        failures.append(
            "THIRD-PARTY-NOTICES.txt is out of date; run "
            "python Tools/ThirdParty/generate_notices.py\n    "
            + "\n    ".join(detail[:4]))


def check_fetchable_payloads(manifest: dict, failures: list[str]) -> None:
    """Every fetchable dependency must resolve to a usable source layout.

    The static rules above only inspect the tree; they cannot catch a
    regression in the fetcher itself. A single-file dependency was once
    dispatched to the archive unpacker and failed only at configure time, so
    each upstream="available" entry is asked to resolve its payload through the
    same code the build uses.
    """
    resolver = REPO_ROOT / "Tools" / "SetupDependencies" / "setup_dependencies.py"
    if not resolver.is_file():
        failures.append(
            "Tools/SetupDependencies/setup_dependencies.py is missing; "
            "no dependency can be prepared.")
        return

    probe = textwrap.dedent(
        """
        import json, sys
        sys.path.insert(0, sys.argv[1])
        import setup_dependencies as s

        manifest = s.load_manifest()
        root = s.find_repo_root()
        platform_key = s.detect_platform()
        problems = []
        for key, entry in manifest['dependencies'].items():
            if entry.get('upstream') != 'available':
                continue
            try:
                package = s.resolve_source_package(manifest, key, platform_key)
            except s.SetupError as exc:
                # A host-specific toolchain legitimately has no package here.
                continue
            src = root / package.cache_dir / 'src'
            # A clean checkout has not downloaded anything yet; only a payload
            # that is present can be stale, and only then is it a defect.
            if not src.is_dir():
                continue
            if not s.source_is_current(package, root):
                problems.append(f"{key}: payload is stale or unstamped at {src}")
        for item in problems:
            print(item)
        """
    )
    result = subprocess.run(
        [sys.executable, "-c", probe, str(REPO_ROOT / "Tools" / "SetupDependencies")],
        cwd=str(REPO_ROOT), capture_output=True, text=True,
    )
    if result.returncode != 0:
        failures.append(
            "third-party fetch probe failed to run:\n    "
            + (result.stderr or result.stdout).strip().splitlines()[0])
        return
    for line in result.stdout.strip().splitlines():
        if line.strip():
            failures.append(line.strip())


def check_manifest_shape(manifest: dict, failures: list[str]) -> None:
    """The order list and the dependency map must describe the same ids.

    They drifted twice during the migration (once with order-only ids, once with
    deps that were never listed), so the invariant is enforced rather than
    trusted.
    """
    dependencies = set(manifest.get("dependencies", {}))
    order = list(manifest.get("order", []))

    only_in_order = sorted(set(order) - dependencies)
    never_listed = sorted(dependencies - set(order))
    duplicated = sorted({key for key in order if order.count(key) > 1})

    if only_in_order:
        failures.append(
            "manifest order lists ids that have no dependency entry: "
            + ", ".join(only_in_order)
            + ". Remove them, or declare the entry.")
    if never_listed:
        failures.append(
            "manifest dependencies are missing from order: "
            + ", ".join(never_listed)
            + ". Append them so every dependency has a position.")
    if duplicated:
        failures.append(
            "manifest order repeats ids: " + ", ".join(duplicated) + ".")


def main() -> int:
    manifest = load_manifest()
    failures: list[str] = []

    check_no_vendored_tree(manifest, failures)
    check_registered_tree_hashes(manifest, failures)
    check_foreign_files(manifest, failures)
    check_notices_current(failures)
    check_manifest_shape(manifest, failures)
    check_fetchable_payloads(manifest, failures)

    if failures:
        print("third-party pristine check FAILED\n", file=sys.stderr)
        for item in failures:
            print(f"  - {item}", file=sys.stderr)
        return 1

    declared = len(manifest.get("dependencies", {}))
    print(f"third-party pristine check passed ({declared} declared dependencies)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
