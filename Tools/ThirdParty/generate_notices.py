"""Generate the third-party notice bundle from ThirdParty/dependencies.json.

This is the engine's licence attribution surface, modelled on the way Unreal
ship a single generated notices file rather than asking every
integrator to accept individual vendor agreements:

  * every dependency is attributed, regardless of whether its sources are
    fetched, adopted or merely linked;
  * licence text comes from the resolved source tree when the upstream archive
    ships one, and from a declared fallback otherwise;
  * the bundle is a build artefact that can be regenerated at any time, so it
    can never drift from the manifest.

Usage:
    python Tools/ThirdParty/generate_notices.py            # write the bundle
    python Tools/ThirdParty/generate_notices.py --check     # verify it is current
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from dataclasses import dataclass, field

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
MANIFEST = os.path.join(REPO_ROOT, "ThirdParty", "dependencies.json")
OUTPUT = os.path.join(REPO_ROOT, "THIRD-PARTY-NOTICES.txt")

# Name spellings differ across projects: British "LICENCE" appears in
# Monocypher, some archives suffix the SPDX id ("LICENSE.MIT" in nlohmann/json),
# and others only ship COPYING/COPYRIGHT.
LICENSE_FILE_NAMES = (
    "LICENSE", "LICENSE.txt", "LICENSE.md", "LICENSE-MIT", "LICENSE-MIT.txt",
    "LICENSE.MIT", "LICENSE.APACHE", "LICENSE.BSD", "LICENSE.APACHE2",
    "LICENSE-LLVM.txt", "LICENSE-MS.txt", "LICENSE-APACHE",
    "LICENCE", "LICENCE.md", "LICENCE.txt",
    "COPYING", "COPYING.txt", "COPYRIGHT", "COPYRIGHT.txt", "NOTICE",
)

# Dependencies whose upstream archive ships no licence file at all get their
# terms inlined here. Lua is the only current case: the GitHub mirror carries
# sources without the README that states the MIT terms on lua.org.
INLINE_LICENSES: dict[str, str] = {
    "lua": (
        "Lua is distributed under the MIT license.\n"
        "Copyright (C) 1994-2024 Lua.org, PUC-Rio.\n"
        "\n"
        "Permission is hereby granted, free of charge, to any person obtaining a copy\n"
        'of this software and associated documentation files (the "Software"), to deal\n'
        "in the Software without restriction, including without limitation the rights\n"
        "to use, copy, modify, merge, publish, distribute, sublicense, and/or sell\n"
        "copies of the Software, and to permit persons to whom the Software is\n"
        "furnished to do so, subject to the following conditions:\n"
        "\n"
        "The above copyright notice and this permission notice shall be included in\n"
        "all copies or substantial portions of the Software.\n"
        "\n"
        'THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\n'
        "IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\n"
        "FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE\n"
        "AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER\n"
        "LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,\n"
        "OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN\n"
        "THE SOFTWARE.\n"
    ),
    # LuaPanda is fetched as a single Lua script, so no licence file travels
    # with it; the project states MIT terms on its homepage.
    "luapanda": (
        "MIT License\n"
        "\n"
        "Copyright (c) Tencent\n"
        "\n"
        "Permission is hereby granted, free of charge, to any person obtaining a copy\n"
        'of this software and associated documentation files (the "Software"), to deal\n'
        "in the Software without restriction, including without limitation the rights\n"
        "to use, copy, modify, merge, publish, distribute, sublicense, and/or sell\n"
        "copies of the Software, and to permit persons to whom the Software is\n"
        "furnished to do so, subject to the following conditions:\n"
        "\n"
        "The above copyright notice and this permission notice shall be included in all\n"
        "copies or substantial portions of the Software.\n"
        "\n"
        'THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\n'
        "IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\n"
        "FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE\n"
        "AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER\n"
        "LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,\n"
        "OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE\n"
        "SOFTWARE.\n"
    ),
    # RenderDoc contributes only its in-application API header, which travels
    # without the repository's LICENSE.md.
    "renderdoc": (
        "# The MIT License (MIT)\n"
        "\n"
        "Copyright (c) 2015-2024 Baldur Karlsson\n"
        "\n"
        "Copyright (c) 2014 Crytek\n"
        "\n"
        "Permission is hereby granted, free of charge, to any person obtaining a copy\n"
        'of this software and associated documentation files (the "Software"), to deal\n'
        "in the Software without restriction, including without limitation the rights\n"
        "to use, copy, modify, merge, publish, distribute, sublicense, and/or sell\n"
        "copies of the Software, and to permit persons to whom the Software is\n"
        "furnished to do so, subject to the following conditions:\n"
        "\n"
        "The above copyright notice and this permission notice shall be included in all\n"
        "copies or substantial portions of the Software.\n"
        "\n"
        'THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\n'
        "IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\n"
        "FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE\n"
        "AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER\n"
        "LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,\n"
        "OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE\n"
        "SOFTWARE.\n"
    ),
    # The Autodesk installer does not drop a licence file into the SDK root, so
    # the terms are referenced rather than reproduced. Nothing is redistributed:
    # distribute is false for this entry.
    "autodesk-fbx-sdk": (
        "Autodesk FBX SDK is governed by the Autodesk FBX SDK End User License\n"
        "Agreement. The full text ships with the Autodesk SDK installer and is\n"
        "available at:\n"
        "\n"
        "    https://aps.autodesk.com/developer/overview/fbx-sdk\n"
        "\n"
        "Nullus does not redistribute the SDK. SetupDependencies installs it from\n"
        "the Autodesk distribution into ThirdParty/FBX/sdk for local builds only,\n"
        "and the installed payload is excluded from version control.\n"
    ),
    # The SDK is Apache-2.0 with bundled components that carry their own terms.
    # Until the payload is installed its licence files cannot be read, so the
    # bundle references the project instead of reproducing text it has not seen.
    "vulkan-sdk": (
        "The Vulkan SDK is distributed by LunarG under the Apache License 2.0,\n"
        "bundling the Vulkan loader, headers and tools together with components\n"
        "that carry their own terms. The authoritative licence files ship inside\n"
        "the SDK itself after installation:\n"
        "\n"
        "    https://vulkan.lunarg.com/license/home\n"
        "\n"
        "Nullus does not redistribute the SDK. SetupDependencies installs the\n"
        "pinned version into ThirdParty/VulkanSDK for local builds only, and the\n"
        "installed payload is excluded from version control.\n"
    ),
}

# A dependency may be consumed without its full archive being cached (for
# example an adopted engine copy or a header-only drop). These names supply the
# canonical source URL used when the archive itself is unavailable.
HOMEPAGE_OVERRIDES: dict[str, str] = {
    "framegraph": "(adopted into Runtime/Rendering/FrameGraph; upstream unavailable)",
    "luapanda": "https://github.com/Tencent/LuaPanda",
    "renderdoc": "https://github.com/baldurk/renderdoc",
    # Installer payloads point at a download host, not the project page.
    "autodesk-fbx-sdk": "https://aps.autodesk.com/developer/overview/fbx-sdk",
    "vulkan-sdk": "https://vulkan.lunarg.com/sdk/home",
    "dotnet-sdk": "https://dotnet.microsoft.com/download/dotnet/8.0",
}


@dataclass
class Attribution:
    """One dependency's licence attribution."""

    dependency_id: str
    version: str
    license_id: str
    homepage: str
    text: str
    origin: str
    notes: list[str] = field(default_factory=list)


def load_manifest() -> dict:
    with open(MANIFEST, encoding="utf-8") as handle:
        return json.load(handle)


def host_platform_key() -> str:
    if sys.platform.startswith("win"):
        return "windows"
    if sys.platform == "darwin":
        return "macos"
    return "linux"


def resolved_source_dir(dependency_id: str, entry: dict) -> str | None:
    """Directory holding the dependency's payload, if it exists on disk."""
    upstream = entry.get("upstream", "available")
    if upstream == "engine-owned":
        rel = entry.get("path")
        candidate = os.path.join(REPO_ROOT, rel) if rel else None
        return candidate if candidate and os.path.isdir(candidate) else None

    if upstream == "installer":
        # Installer-based SDKs land wherever the manifest's sdkRoot points.
        # dotnet nests an arch level under each platform, FBX does not, so walk
        # every value looking for sdkRoot rather than assuming a shape.
        # Prefer the host platform: the SDK legs ship different terms files
        # (the Windows payload carries Microsoft's .NET Library terms, the
        # Linux one ships an MIT notice), so an unordered walk would attribute
        # the wrong text. sdkRoot outranks installRoot because the licence
        # sits in the installed payload, not the install directory itself.
        found: list[str] = []
        platforms = entry.get("platforms") or {}
        ordered = sorted(platforms.items(),
                         key=lambda item: item[0] != host_platform_key())
        for _, platform_data in ordered:
            if not isinstance(platform_data, dict):
                continue
            if "sdkRoot" in platform_data:
                candidates = [platform_data]
            else:
                candidates = [value for value in platform_data.values()
                              if isinstance(value, dict)]
            for package in candidates:
                sdk_root = package.get("sdkRoot")
                if sdk_root:
                    candidate = os.path.join(REPO_ROOT, sdk_root)
                    if os.path.isdir(candidate):
                        found.append(candidate)
        return found[0] if found else None

    version = entry.get("version", "")
    candidate = os.path.join(REPO_ROOT, "ThirdParty", ".cache", dependency_id, version, "src")
    return candidate if os.path.isdir(candidate) else None


def license_search_roots(dependency_id: str, entry: dict) -> list[str]:
    """Directories worth searching for licence text, most specific first.

    A dependency resolved with "subdir" keeps the archive root beside the
    compiled sources, because the licence usually lives at the root rather than
    inside the subdirectory that gets compiled.
    """
    roots: list[str] = []
    source_dir = resolved_source_dir(dependency_id, entry)
    if source_dir:
        roots.append(source_dir)
        parent = os.path.dirname(source_dir)
        archive_root = os.path.join(parent, "archive-root")
        if os.path.isdir(archive_root):
            roots.append(archive_root)
    return roots


def find_license_file(roots: list[str]) -> str | None:
    """Prefer a licence at the payload root over one buried in a subdirectory.

    SDK drops routinely bundle unrelated third-party notices a few levels down
    (the .NET SDK ships its own terms at the payload root and a different set of
    notices under sdk/), so shallower matches win: a root-level licence is the
    project's own terms.
    """
    for root in roots:
        if not os.path.isdir(root):
            continue
        candidates: list[tuple[int, str]] = []
        for base, dirs, files in os.walk(root):
            relative = os.path.relpath(base, root)
            depth = 0 if relative == os.curdir else len(relative.split(os.sep))
            if depth > 1:
                dirs[:] = []
                continue
            dirs[:] = [d for d in dirs
                       if d.lower() not in (".git", "tests", "test", "docs", "media")]
            for name in sorted(files):
                if name in LICENSE_FILE_NAMES:
                    candidates.append((depth, os.path.join(base, name)))
        if candidates:
            candidates.sort(key=lambda item: item[0])
            return candidates[0][1]
    return None


def homepage_for(dependency_id: str, entry: dict) -> str:
    if dependency_id in HOMEPAGE_OVERRIDES:
        return HOMEPAGE_OVERRIDES[dependency_id]
    source = entry.get("archive") or next(iter((entry.get("platforms") or {}).values()), {})
    url = source.get("url", "")
    if url.startswith("https://codeload.github.com/"):
        # codeload URLs are /<owner>/<repo>/tar.gz/<rev>; present the project page.
        parts = url.split("/")
        if len(parts) > 5:
            return f"https://github.com/{parts[3]}/{parts[4]}"
    return url or "(no source url declared)"


def committed_entry_text(dependency_id: str) -> tuple[str, str]:
    """Licence body and origin line the committed bundle records for a dependency.

    The committed bundle is the record of what shipped, so its body is the
    authority when the upstream files cannot be read. Returns empty strings
    when the bundle has no entry, which keeps a genuinely unattributed
    dependency failing the check instead of silently passing.
    """
    if not os.path.exists(OUTPUT):
        return "", ""
    with open(OUTPUT, encoding="utf-8") as handle:
        lines = handle.read().splitlines()

    header = f"{dependency_id} "
    text: list[str] = []
    origin = ""
    inside = False
    for line in lines:
        if not inside:
            if line.startswith(header):
                inside = True
            continue
        if line.startswith("---"):
            break
        stripped = line.strip()
        if stripped.startswith("text from :"):
            origin = stripped.split(":", 1)[1].strip()
            continue
        # Entry metadata is indented by two spaces; the licence body by four.
        if stripped and not line.startswith("    "):
            continue
        text.append(line[4:] if line.startswith("    ") else "")
    return "\n".join(text).strip(), origin


def build_attribution(dependency_id: str, entry: dict) -> Attribution:
    license_path = find_license_file(license_search_roots(dependency_id, entry))

    if license_path:
        with open(license_path, encoding="utf-8", errors="replace") as handle:
            text = handle.read().strip()
        origin = f"upstream file {os.path.basename(license_path)}"
        notes: list[str] = []
    elif dependency_id in INLINE_LICENSES:
        text = INLINE_LICENSES[dependency_id].strip()
        origin = "inlined (upstream archive ships no licence file)"
        notes = ["verify against the project homepage before release"]
    else:
        # A clean checkout has no downloaded payload, so the licence cannot be
        # read here even though a developer machine that built the dependency
        # can. Reuse the entry the committed bundle already carries so the
        # generated file does not depend on which payloads happen to be cached.
        text, origin = committed_entry_text(dependency_id)
        if not text:
            origin = "MISSING"
            notes = ["no licence text could be located; fix before release"]
        else:
            notes = []

    return Attribution(
        dependency_id=dependency_id,
        version=str(entry.get("version", "?")),
        license_id=str(entry.get("license", "?")),
        homepage=homepage_for(dependency_id, entry),
        text=text,
        origin=origin,
        notes=notes,
    )


def render(manifest: dict) -> str:
    dependencies = manifest["dependencies"]
    order = [key for key in manifest.get("order", []) if key in dependencies]
    order += [key for key in sorted(dependencies) if key not in order]

    attributions = [build_attribution(key, dependencies[key]) for key in order]
    redundant = [key for key in manifest.get("order", []) if key not in dependencies]

    lines: list[str] = []
    lines.append("THIRD-PARTY NOTICES")
    lines.append("===================")
    lines.append("")
    lines.append("This file is generated from ThirdParty/dependencies.json by")
    lines.append("Tools/ThirdParty/generate_notices.py. Do not edit it by hand.")
    lines.append("")
    lines.append("Every third-party component that Nullus compiles, links, ships or merely")
    lines.append("uses at build time is attributed below. Entries that are used only by the")
    lines.append("build or that are not redistributed are marked accordingly.")
    lines.append("")
    lines.append("-" * 78)
    lines.append("")

    for attribution in attributions:
        entry = dependencies[attribution.dependency_id]
        distributed = entry.get("distribute", True)
        lines.append(f"{attribution.dependency_id} {attribution.version}")
        lines.append(f"  licence   : {attribution.license_id}")
        lines.append(f"  source    : {attribution.homepage}")
        lines.append(f"  redistributed: {'yes' if distributed else 'no (build or developer tool only)'}")
        lines.append(f"  text from : {attribution.origin}")
        for note in attribution.notes:
            lines.append(f"  NOTE      : {note}")
        lines.append("")
        if attribution.text:
            for line in attribution.text.splitlines():
                lines.append(f"    {line}" if line.strip() else "")
        else:
            lines.append("    (licence text unavailable)")
        lines.append("")
        lines.append("-" * 78)
        lines.append("")

    return "\n".join(lines).rstrip() + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="fail instead of writing when the bundle is stale")
    arguments = parser.parse_args()

    manifest = load_manifest()
    content = render(manifest)

    missing = [key for key, entry in manifest["dependencies"].items()
               if not build_attribution(key, entry).text]
    if missing:
        print("error: some dependencies have no licence text", file=sys.stderr)
        for key in missing:
            entry = manifest["dependencies"][key]
            roots = license_search_roots(key, entry)
            if not roots:
                print(f"  - {key}: no payload directory found (nothing cached or installed)",
                      file=sys.stderr)
            else:
                print(f"  - {key}: payload present but no licence file under "
                      f"{', '.join(roots)}", file=sys.stderr)
        return 1

    if arguments.check:
        if not os.path.exists(OUTPUT):
            print(f"error: {OUTPUT} is missing; run generate_notices.py", file=sys.stderr)
            return 1
        with open(OUTPUT, encoding="utf-8") as handle:
            existing = handle.read()
        if existing != content:
            print(f"error: {OUTPUT} is stale; run generate_notices.py", file=sys.stderr)
            return 1
        print(f"third-party notices are current ({len(manifest['dependencies'])} entries)")
        return 0

    with open(OUTPUT, "w", encoding="utf-8", newline="\n") as handle:
        handle.write(content)
    print(f"wrote {OUTPUT} ({len(manifest['dependencies'])} entries)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
