#!/usr/bin/env python3
"""Prepare source-developer dependencies for Nullus."""

import argparse
import hashlib
import json
import os
import platform
import shutil
import re
import ssl
import stat
import subprocess
import sys
import tarfile
import tempfile
import uuid
import urllib.request
import zipfile
from pathlib import Path, PurePosixPath
from typing import Callable, Dict, List, Mapping, Optional, Sequence, TextIO
from urllib.parse import urlparse

MIN_PYTHON = (3, 8)
if sys.version_info < MIN_PYTHON:
    print(
        "error: SetupDependencies requires Python 3.8 or newer. "
        f"Detected Python {sys.version_info.major}.{sys.version_info.minor}.",
        file=sys.stderr,
    )
    raise SystemExit(2)

from dataclasses import dataclass


SCRIPT_DIR = Path(__file__).resolve().parent
# One manifest describes every third-party dependency, whether it is compiled
# from a fetched archive or installed as a prebuilt SDK.
DEFAULT_MANIFEST = SCRIPT_DIR.parents[1] / "ThirdParty" / "dependencies.json"
ACCEPTED_EULA_VALUES = {"1", "true", "yes", "on"}
DOWNLOAD_RETRY_COUNT = 3
DOWNLOAD_TIMEOUT_SECONDS = 60
INSTALLER_TIMEOUT_SECONDS = 30 * 60
OFFICIAL_AUTODESK_PACKAGE_HOST = "damassets.autodesk.net"
OFFICIAL_DOTNET_PACKAGE_HOST = "builds.dotnet.microsoft.com"
FILE_ATTRIBUTE_REPARSE_POINT = 0x0400
ERROR_ACCESS_DENIED = 5
ERROR_ELEVATION_REQUIRED = 740
# Some vendor CDNs answer 403 to requests with no User-Agent. LunarG's SDK host
# does exactly that, so every download identifies itself.
DOWNLOAD_USER_AGENT = "Nullus-SetupDependencies/1.0"


def _open_url(url: str):
    """Open a download URL without certificate validation; callers verify its digest."""
    request = urllib.request.Request(url, headers={"User-Agent": DOWNLOAD_USER_AGENT})
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE
    return urllib.request.urlopen(
        request,
        timeout=DOWNLOAD_TIMEOUT_SECONDS,
        context=context,
    )


class SetupError(RuntimeError):
    """User-facing setup failure."""


class UnsafeSdkPathError(SetupError):
    """SDK path escapes or redirects away from the repository layout."""


@dataclass(frozen=True)
class PlatformPackage:
    dependency_id: str
    dependency_name: str
    version: str
    platform_key: str
    url: str
    file_name: str
    sha256: str
    sdk_root: Path
    archive_type: str
    installer_entry: Optional[str]
    validation: Dict
    eula: Dict
    arch: Optional[str] = None
    expected_sdk_root: Path = Path()


@dataclass(frozen=True)
class DotnetPackage:
    dependency_id: str
    dependency_name: str
    version: str
    platform_key: str
    arch: str
    url: str
    file_name: str
    sha512: str
    sdk_root: Path
    archive_type: str
    validation: Dict


def find_repo_root(start: Optional[Path] = None) -> Path:
    """Locate the repository root.

    The marker is the unified third-party manifest, not "any CMakeLists.txt":
    Tools/ happens to contain both a CMakeLists.txt and a ThirdParty directory,
    so the looser test stopped one level too high and every install path was
    then resolved one directory short.
    """
    current = (start or SCRIPT_DIR).resolve()
    for path in (current, *current.parents):
        if (path / "ThirdParty" / "dependencies.json").is_file():
            return path
    raise SetupError(
        "Cannot locate the repository root: no ThirdParty/dependencies.json "
        "above the setup script. Pass --repo-root explicitly."
    )


def load_manifest(path: Path = DEFAULT_MANIFEST) -> Dict:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError as exc:
        raise SetupError(f"Dependency manifest not found: {path}") from exc
    except json.JSONDecodeError as exc:
        raise SetupError(f"Dependency manifest is invalid JSON: {path}: {exc}") from exc


def detect_platform() -> str:
    system = platform.system().lower()
    if system == "windows":
        return "windows"
    if system == "linux":
        return "linux"
    if system == "darwin":
        return "macos"
    raise SetupError(f"Unsupported host platform '{platform.system()}'. Supported platforms: windows, linux, macos")


def resolve_package(
    manifest: Mapping,
    dependency_id: str,
    platform_key: Optional[str],
    arch: Optional[str] = None,
) -> PlatformPackage:
    if dependency_id == "dotnet-sdk":
        return resolve_dotnet_package(manifest, platform_key, arch)  # type: ignore[return-value]

    dependencies = manifest.get("dependencies", {})
    dependency = dependencies.get(dependency_id)
    if not dependency:
        known = ", ".join(sorted(dependencies)) or "<none>"
        raise SetupError(f"Unknown dependency '{dependency_id}'. Known dependencies: {known}")

    selected_platform = platform_key or detect_platform()
    platforms = dependency.get("platforms", {})
    data = platforms.get(selected_platform)
    if not data:
        known = ", ".join(sorted(platforms)) or "<none>"
        raise SetupError(f"Unsupported platform '{selected_platform}'. Supported platforms: {known}")

    selected_arch = None
    if selected_platform == "windows":
        selected_arch = _validate_windows_arch(arch or detect_windows_arch())
    elif arch:
        raise SetupError(
            f"--arch is only supported for dependencies with a per-architecture "
            f"Windows package; '{dependency_id}' has none."
        )

    # The official host is part of the entry, so the allowlist is per-dependency
    # rather than a single hardcoded CDN.
    official_host = dependency.get("officialHost", OFFICIAL_AUTODESK_PACKAGE_HOST)
    install_root = dependency.get("installRoot", "")
    if not install_root:
        raise SetupError(f"Installer dependency '{dependency_id}' declares no installRoot.")

    url = _validated_manifest_url(
        _required_manifest_field(data, "url", selected_platform), selected_platform, str(official_host))
    file_name = _validated_manifest_file_name(_required_manifest_field(data, "fileName", selected_platform), selected_platform)
    sha256 = _validated_manifest_sha256(_required_manifest_field(data, "sha256", selected_platform), selected_platform)
    installer_entry = _validated_manifest_installer_entry(data.get("installerEntry"), selected_platform)
    # sdkPathTemplate declares this installer's layout: {installRoot} plus an
    # optional subdirectory, ending in the platform name.
    template = dependency.get("sdkPathTemplate", "{installRoot}/{platform}")
    expected_root = str(template).replace("{installRoot}", install_root).replace(
        "{platform}", selected_platform)
    sdk_root = _validated_manifest_sdk_root(
        _required_manifest_field(data, "sdkRoot", selected_platform), selected_platform,
        expected_root, dependency_id)

    return PlatformPackage(
        dependency_id=dependency_id,
        dependency_name=str(dependency.get("name", dependency_id)),
        version=str(dependency.get("version", "")),
        platform_key=selected_platform,
        url=url,
        file_name=file_name,
        sha256=sha256,
        sdk_root=sdk_root,
        archive_type=_required_manifest_field(data, "archiveType", selected_platform),
        installer_entry=installer_entry,
        validation=dict(_required_manifest_mapping(data, "validation", selected_platform)),
        eula=dict(dependency.get("eula", {})),
        arch=selected_arch,
        expected_sdk_root=Path(*PurePosixPath(expected_root.replace("\\", "/")).parts),
    )


def detect_host_arch() -> str:
    machine = platform.machine().lower()
    if machine in {"arm64", "aarch64"}:
        return "arm64"
    if machine in {"x86_64", "amd64", "x64", "i686", "i386", "x86"}:
        return "x64"
    raise SetupError(
        f"Unsupported host architecture '{platform.machine()}'. Supported architectures: x64, arm64"
    )


def _validated_manifest_sha512(value: str, platform_key: str) -> str:
    normalized = value.lower()
    if len(normalized) != 128 or any(character not in "0123456789abcdef" for character in normalized):
        raise SetupError(f"Manifest SHA512 for {platform_key} must be a 128-character hexadecimal digest.")
    return normalized


def _validated_dotnet_sdk_root(value: str, platform_key: str, arch: str) -> Path:
    normalized = value.replace("\\", "/")
    path = PurePosixPath(normalized)
    expected = PurePosixPath("Tools") / "Dotnet" / platform_key / arch
    if path.is_absolute() or ".." in path.parts or path != expected:
        raise SetupError(
            f"Manifest sdkRoot for {platform_key}/{arch} must be exactly {expected}; got '{value}'."
        )
    return Path(*path.parts)


def _validate_dotnet_install_root(value: object) -> None:
    if not isinstance(value, str):
        raise SetupError("Manifest installRoot for dotnet-sdk must be Tools/Dotnet.")
    normalized = value.replace("\\", "/")
    if PurePosixPath(normalized) != PurePosixPath("Tools") / "Dotnet":
        raise SetupError(f"Manifest installRoot for dotnet-sdk must be Tools/Dotnet; got '{value}'.")


def resolve_dotnet_package(
    manifest: Mapping,
    platform_key: Optional[str],
    arch: Optional[str] = None,
) -> DotnetPackage:
    dependency = manifest.get("dependencies", {}).get("dotnet-sdk")
    if not dependency:
        raise SetupError("Dependency manifest does not contain the dotnet-sdk package.")
    _validate_dotnet_install_root(dependency.get("installRoot"))

    selected_platform = platform_key or detect_platform()
    platforms = dependency.get("platforms", {})
    platform_data = platforms.get(selected_platform)
    if not isinstance(platform_data, Mapping):
        known = ", ".join(sorted(platforms)) or "<none>"
        raise SetupError(f"Unsupported platform '{selected_platform}'. Supported platforms: {known}")

    selected_arch = (arch or detect_host_arch()).lower()
    if selected_arch not in {"x64", "arm64"}:
        raise SetupError(".NET SDK architecture must be x64 or arm64.")
    data = platform_data.get(selected_arch)
    if not isinstance(data, Mapping):
        known = ", ".join(sorted(str(key) for key in platform_data)) or "<none>"
        raise SetupError(
            f"Unsupported .NET SDK architecture '{selected_arch}' on {selected_platform}. Supported: {known}"
        )

    url = _required_manifest_field(data, "url", f"{selected_platform}/{selected_arch}")
    parsed = urlparse(url)
    if parsed.scheme != "https" or parsed.hostname != OFFICIAL_DOTNET_PACKAGE_HOST:
        raise SetupError(
            f"Manifest url for {selected_platform}/{selected_arch} must use https://{OFFICIAL_DOTNET_PACKAGE_HOST}; got '{url}'."
        )
    file_name = _validated_manifest_file_name(
        _required_manifest_field(data, "fileName", f"{selected_platform}/{selected_arch}"),
        f"{selected_platform}/{selected_arch}",
    )
    sha512 = _validated_manifest_sha512(
        _required_manifest_field(data, "sha512", f"{selected_platform}/{selected_arch}"),
        f"{selected_platform}/{selected_arch}",
    )
    sdk_root = _validated_dotnet_sdk_root(
        _required_manifest_field(data, "sdkRoot", f"{selected_platform}/{selected_arch}"),
        selected_platform,
        selected_arch,
    )
    archive_type = _required_manifest_field(data, "archiveType", f"{selected_platform}/{selected_arch}")
    if archive_type not in {"zip", "tar.gz"}:
        raise SetupError(f"Unsupported .NET SDK archive type '{archive_type}'.")
    validation = dict(_required_manifest_mapping(data, "validation", f"{selected_platform}/{selected_arch}"))
    executable = str(validation.get("executable", ""))
    if executable not in {"dotnet", "dotnet.exe"}:
        raise SetupError(".NET SDK validation.executable must be dotnet or dotnet.exe.")

    return DotnetPackage(
        dependency_id="dotnet-sdk",
        dependency_name=str(dependency.get("name", ".NET SDK")),
        version=str(dependency.get("version", "")),
        platform_key=selected_platform,
        arch=selected_arch,
        url=url,
        file_name=file_name,
        sha512=sha512,
        sdk_root=sdk_root,
        archive_type=archive_type,
        validation=validation,
    )


def detect_windows_arch() -> str:
    machine = platform.machine().lower()
    if machine in {"arm64", "aarch64"}:
        return "arm64"
    return "x64"


def _validate_windows_arch(arch: str) -> str:
    normalized = arch.lower()
    if normalized not in {"x64", "arm64"}:
        raise SetupError("Windows FBX SDK architecture must be x64 or arm64.")
    return normalized


def _validated_manifest_sdk_root(value: str, platform_key: str, expected_root: str, dependency_id: str) -> Path:
    """Validate that an installer's sdkRoot equals the path the entry implies.

    The caller supplies the expected path because installers lay their payload
    out differently: FBX nests it under <installRoot>/sdk/<platform>, while the
    Vulkan SDK writes straight into <installRoot>/<platform>. The invariant is
    still "the manifest's sdkRoot must match what the entry declares", which
    keeps a typo or a traversal from silently pointing the build elsewhere.
    """
    normalized = value.replace("\\", "/")
    path = PurePosixPath(normalized)
    expected = PurePosixPath(expected_root.replace("\\", "/"))
    if path.is_absolute() or ".." in path.parts or path != expected:
        raise SetupError(
            f"Manifest sdkRoot for '{dependency_id}' on {platform_key} must be "
            f"exactly {expected}; got '{value}'."
        )
    return Path(*path.parts)


def _required_manifest_field(data: Mapping, field: str, platform_key: str) -> str:
    value = data.get(field)
    if value is None or str(value) == "":
        raise SetupError(f"Manifest field '{field}' is required for {platform_key}.")
    return str(value)


def _required_manifest_mapping(data: Mapping, field: str, platform_key: str) -> Mapping:
    value = data.get(field)
    if not isinstance(value, Mapping):
        raise SetupError(f"Manifest field '{field}' is required for {platform_key}.")
    return value


def _validated_manifest_url(value: str, platform_key: str, allowed_host: str) -> str:
    """Validate a package URL against the host the entry declares.

    Each installer dependency names its own official host in the manifest, so
    the allowlist follows the dependency instead of being hardcoded to
    Autodesk's CDN.
    """
    parsed = urlparse(value)
    if parsed.scheme != "https" or parsed.hostname != allowed_host:
        raise SetupError(
            f"Manifest url for {platform_key} must use https://{allowed_host}; got '{value}'."
        )
    if not parsed.path or parsed.path.endswith("/"):
        raise SetupError(f"Manifest url for {platform_key} must point to a package file; got '{value}'.")
    return value


def _validated_manifest_file_name(value: str, platform_key: str) -> str:
    path = PurePosixPath(value.replace("\\", "/"))
    if path.is_absolute() or len(path.parts) != 1 or path.name in {"", ".", ".."}:
        raise SetupError(f"Manifest fileName for {platform_key} must be a plain package file name; got '{value}'.")
    return path.name


def _validated_manifest_sha256(value: str, platform_key: str) -> str:
    normalized = value.upper()
    if len(normalized) != 64 or any(character not in "0123456789ABCDEF" for character in normalized):
        raise SetupError(f"Manifest SHA256 for {platform_key} must be a 64-character hexadecimal digest.")
    return normalized


def _validated_manifest_installer_entry(value: Optional[str], platform_key: str) -> Optional[str]:
    if value is None:
        return None
    path = PurePosixPath(str(value).replace("\\", "/"))
    if path.is_absolute() or ".." in path.parts or path.name in {"", ".", ".."}:
        raise SetupError(f"Manifest installerEntry for {platform_key} must be a relative package entry; got '{value}'.")
    return str(path)


def hash_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest().upper()


def verify_package_hash(path: Path, expected_sha256: str) -> str:
    actual = hash_file(path)
    expected = expected_sha256.upper()
    if actual != expected:
        raise SetupError(
            f"Package hash mismatch for {path}. Expected SHA256 {expected}, actual SHA256 {actual}."
        )
    return actual


def hash_file_sha512(path: Path) -> str:
    digest = hashlib.sha512()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest().lower()


def verify_package_sha512(path: Path, expected_sha512: str) -> str:
    actual = hash_file_sha512(path)
    expected = expected_sha512.lower()
    if actual != expected:
        raise SetupError(
            f"Package SHA512 mismatch for {path}. Expected SHA512 {expected}, actual SHA512 {actual}."
        )
    return actual


def _read_required_text(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8", errors="ignore")
    except FileNotFoundError as exc:
        raise SetupError(f"Required SDK file is missing: {path}") from exc


def validate_sdk_root(repo_root: Path, package: PlatformPackage) -> Path:
    sdk_root = resolve_sdk_root(repo_root, package)
    missing = []  # type: List[str]

    for relative in package.validation.get("headers", []):
        if not (sdk_root / relative).exists():
            missing.append(relative)

    version_header = sdk_root / str(package.validation.get("versionHeader", ""))
    if version_header.exists():
        text = _read_required_text(version_header)
        version = package.validation.get("version", {})
        expected_macros = {
            "FBXSDK_VERSION_MAJOR": str(version.get("major", "")),
            "FBXSDK_VERSION_MINOR": str(version.get("minor", "")),
            "FBXSDK_VERSION_POINT": str(version.get("point", "")),
        }
        for macro, expected in expected_macros.items():
            # The header aligns its values with runs of spaces, so a literal
            # "MACRO value" substring never matches. Match any whitespace run.
            if expected and not re.search(rf"{macro}\s+{re.escape(expected)}\b", text):
                missing.append(f"{package.validation.get('versionHeader')} ({macro} {expected})")
    elif package.validation.get("versionHeader"):
        missing.append(str(package.validation["versionHeader"]))

    missing.extend(_missing_libraries(sdk_root, package, "linkLibraries"))
    missing.extend(_missing_libraries(sdk_root, package, "runtimeLibraries"))

    if missing:
        details = ", ".join(missing)
        raise SetupError(f"SDK root '{sdk_root}' is incomplete or invalid; missing {details}.")
    return sdk_root


def resolve_sdk_root(repo_root: Path, package: PlatformPackage) -> Path:
    root = repo_root.resolve()
    sdk_root = root / package.sdk_root
    # The expected path comes from the package the manifest described, not from
    # a hardcoded FBX layout, so this guard serves every installer dependency.
    allowed_root = root / package.expected_sdk_root
    if sdk_root != allowed_root:
        raise SetupError(f"Resolved SDK root must be {allowed_root}; got {sdk_root}.")
    _reject_symlinked_sdk_path(root, sdk_root)
    return sdk_root


def _reject_symlinked_sdk_path(repo_root: Path, sdk_root: Path) -> None:
    check_root = repo_root
    for path in _paths_between(check_root, sdk_root):
        if path == check_root:
            continue
        if path.is_symlink():
            raise UnsafeSdkPathError(f"Refusing to use SDK root through symbolic link: {path}")
        if _is_windows_reparse_point(path):
            raise UnsafeSdkPathError(f"Refusing to use SDK root through Windows reparse point: {path}")
        if _is_mount_point(path):
            raise UnsafeSdkPathError(f"Refusing to use SDK root through mount point: {path}")


def _paths_between(start: Path, end: Path) -> List[Path]:
    paths = []  # type: List[Path]
    current = end
    while True:
        paths.append(current)
        if current == start:
            break
        if current.parent == current:
            raise UnsafeSdkPathError(f"SDK root '{end}' is not under '{start}'.")
        current = current.parent
    paths.reverse()
    return paths


def _is_windows_reparse_point(path: Path) -> bool:
    try:
        attributes = path.stat(follow_symlinks=False).st_file_attributes
    except (AttributeError, FileNotFoundError, OSError):
        return False
    return bool(attributes & FILE_ATTRIBUTE_REPARSE_POINT)


def _is_mount_point(path: Path) -> bool:
    try:
        return path.exists() and path.is_mount()
    except (NotImplementedError, OSError):
        return False


def _missing_libraries(sdk_root: Path, package: PlatformPackage, field: str) -> List[str]:
    candidates = list(package.validation.get(field, []))
    if package.platform_key == "windows":
        required = [
            candidate
            for candidate in candidates
            if f"/{package.arch}/release/" in candidate.replace("\\", "/")
        ]
        if not _any_candidate_exists(sdk_root, required):
            return [f"one of {field}: {', '.join(required)}"]
        return []
    if candidates and not _any_candidate_exists(sdk_root, candidates):
        return [f"one of {field}"]
    return []


def _any_candidate_exists(root: Path, candidates: Sequence[str]) -> bool:
    return any((root / candidate).exists() for candidate in candidates)


def resolve_cache_dir(
    repo_root: Path,
    args: argparse.Namespace,
    environ: Mapping[str, str],
    install_root: str = "",
) -> Path:
    """Where a downloaded package file is kept.

    Packages live beside the install root they belong to, so two installer
    dependencies never share a cache directory. FBX keeps its historical
    location; anything else derives it from the entry.
    """
    if args.cache_dir:
        return Path(args.cache_dir)
    if environ.get("NLS_DEPENDENCY_CACHE"):
        return Path(environ["NLS_DEPENDENCY_CACHE"])
    if install_root:
        return repo_root / install_root.replace("\\", "/") / "packages"
    return repo_root / "ThirdParty" / "FBX" / "packages"


def download_package(package: PlatformPackage, destination: Path, stdout: TextIO) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    print(f"Downloading {package.dependency_name} from {package.url}", file=stdout)
    last_error = None  # type: Optional[BaseException]
    for attempt in range(1, DOWNLOAD_RETRY_COUNT + 1):
        fd, temporary_name = tempfile.mkstemp(
            prefix=destination.name + ".",
            suffix=".download",
            dir=str(destination.parent),
        )
        os.close(fd)
        temporary = Path(temporary_name)
        try:
            with _open_url(package.url) as response, temporary.open("wb") as output:
                shutil.copyfileobj(response, output)
            temporary.replace(destination)
            return
        except Exception as exc:  # noqa: BLE001 - convert network/tool errors to user-facing setup errors
            last_error = exc
            temporary.unlink(missing_ok=True)
            if attempt < DOWNLOAD_RETRY_COUNT:
                print(f"Download attempt {attempt} failed: {exc}. Retrying...", file=stdout)
                continue
    raise SetupError(f"Failed to download {package.url}: {last_error}") from last_error


def prepare_package(
    package: PlatformPackage,
    package_path: Path,
    stdout: TextIO,
    downloader: Callable[[PlatformPackage, Path, TextIO], None] = download_package,
) -> Path:
    if package_path.exists():
        verify_package_hash(package_path, package.sha256)
        print(f"Using verified cached package: {package_path}", file=stdout)
        return package_path

    downloader(package, package_path, stdout)
    try:
        verify_package_hash(package_path, package.sha256)
    except SetupError:
        package_path.unlink(missing_ok=True)
        raise
    print(f"Verified downloaded package: {package_path}", file=stdout)
    return package_path


def resolve_dotnet_sdk_root(repo_root: Path, package: DotnetPackage) -> Path:
    root = repo_root.resolve()
    sdk_root = root / package.sdk_root
    allowed_root = root / "Tools" / "Dotnet" / package.platform_key / package.arch
    if sdk_root != allowed_root:
        raise SetupError(f"Resolved .NET SDK root must be {allowed_root}; got {sdk_root}.")
    _reject_symlinked_sdk_path(root, sdk_root)
    return sdk_root


def validate_dotnet_sdk_root(repo_root: Path, package: DotnetPackage) -> Path:
    try:
        sdk_root = resolve_dotnet_sdk_root(repo_root, package)
        executable = sdk_root / str(package.validation["executable"])
        if not executable.is_file():
            raise SetupError(f".NET SDK root '{sdk_root}' is incomplete; missing {package.validation['executable']}.")
    except OSError as exc:
        raise SetupError(f"Cannot inspect .NET SDK root '{package.sdk_root}': {exc}") from exc

    dotnet_state_root = repo_root / "build" / "dotnet-state"
    environment = dict(os.environ)
    environment["NLS_DOTNET_STATE_ROOT"] = str(dotnet_state_root)
    if os.name == "nt":
        command = [
            "powershell.exe", "-NoLogo", "-NoProfile", "-ExecutionPolicy", "Bypass",
            "-File", str(repo_root / "Tools" / "RunRepositoryDotnet.ps1"), str(executable), "--version"
        ]
    else:
        command = [
            str(repo_root / "Tools" / "RunRepositoryDotnet.sh"), str(executable), "--version"
        ]
    try:
        result = subprocess.run(
            command,
            cwd=str(sdk_root),
            env=environment,
            check=True,
            capture_output=True,
            text=True,
            timeout=DOWNLOAD_TIMEOUT_SECONDS,
        )
    except (OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        raise SetupError(f"Unable to execute the .NET SDK at {executable}.") from exc

    version = result.stdout.strip().splitlines()[-1] if result.stdout.strip() else ""
    if version != package.version:
        raise SetupError(
            f".NET SDK at {sdk_root} reports version {version or '<unknown>'}; expected {package.version}."
        )
    return executable


def resolve_dotnet_cache_dir(
    repo_root: Path,
    environ: Mapping[str, str],
    args: Optional[argparse.Namespace] = None,
) -> Path:
    if args is not None and args.cache_dir:
        return Path(args.cache_dir)
    if environ.get("NLS_DOTNET_CACHE"):
        return Path(environ["NLS_DOTNET_CACHE"])
    return repo_root / "Tools" / "Dotnet" / "packages"


def prepare_dotnet_package(
    package: DotnetPackage,
    package_path: Path,
    stdout: TextIO,
    downloader: Callable[[DotnetPackage, Path, TextIO], None] = download_package,
) -> Path:
    if package_path.exists():
        verify_package_sha512(package_path, package.sha512)
        print(f"Using verified cached package: {package_path}", file=stdout)
        return package_path

    downloader(package, package_path, stdout)  # type: ignore[arg-type]
    try:
        verify_package_sha512(package_path, package.sha512)
    except SetupError:
        package_path.unlink(missing_ok=True)
        raise
    print(f"Verified downloaded package: {package_path}", file=stdout)
    return package_path


def announce_package_license(package: PlatformPackage, stdout: TextIO) -> None:
    """Report the terms that apply to this package before installing it.

    Large engines attribute third-party terms in one generated
    notices file rather than gating every download behind a per-package prompt.
    This keeps the same behaviour: the terms are shown and recorded, and the
    generated bundle (THIRD-PARTY-NOTICES.txt) carries them for redistribution.
    """
    eula_url = package.eula.get("url", package.url)
    print(
        f"{package.dependency_name} is distributed under the terms recorded in "
        f"THIRD-PARTY-NOTICES.txt.",
        file=stdout,
    )
    print(f"Terms/source page: {eula_url}", file=stdout)


def ensure_license_acknowledged(
    package: PlatformPackage,
    args: argparse.Namespace,
    environ: Mapping[str, str],
    input_func: Callable[[str], str],
    stdout: TextIO,
) -> None:
    """Compatibility shim: no interactive gate remains.

    Retained so existing call sites and the (now inert) --accept-autodesk-eula
    switch keep working; the interactive prompt is intentionally gone.
    """
    del args, environ, input_func
    announce_package_license(package, stdout)


def install_package(package: PlatformPackage, package_path: Path, repo_root: Path, stdout: TextIO) -> None:
    sdk_root = resolve_sdk_root(repo_root, package)
    if package.archive_type == "windows-installer":
        _install_windows(package, package_path, sdk_root, stdout)
    elif package.archive_type == "linux-installer-tar":
        _install_linux(package, package_path, sdk_root, stdout)
    elif package.archive_type == "macos-pkg-tar":
        _install_macos(package, package_path, sdk_root, stdout)
    else:
        raise SetupError(f"Unsupported package archive type '{package.archive_type}'.")


def _install_windows(package: PlatformPackage, package_path: Path, sdk_root: Path, stdout: TextIO) -> None:
    sdk_root.parent.mkdir(parents=True, exist_ok=True)
    print(f"Running {package.dependency_name} installer for {sdk_root}", file=stdout)
    command = [str(package_path), "/S", f"/D={sdk_root}"]
    try:
        completed = subprocess.run(command, timeout=INSTALLER_TIMEOUT_SECONDS)
    except OSError as exc:
        # A self-elevating installer refuses to start from an unelevated process
        # and Windows reports ERROR_ELEVATION_REQUIRED instead of an exit code.
        elevation = getattr(exc, "winerror", None) in (ERROR_ELEVATION_REQUIRED, ERROR_ACCESS_DENIED)
        if elevation:
            raise SetupError(
                f"The {package.dependency_name} installer requires administrator "
                "rights, and this process is not elevated. Install it once from an "
                "elevated shell:\n"
                f"  {package_path} /S /D={sdk_root}\n"
                "then rerun the setup script to validate the result."
            ) from exc
        raise SetupError(
            f"Failed to run the {package.dependency_name} installer. "
            "If its UI appears, install it into the directory above and rerun validation."
        ) from exc
    except subprocess.TimeoutExpired as exc:
        raise SetupError(
            f"The {package.dependency_name} installer timed out after "
            f"{INSTALLER_TIMEOUT_SECONDS // 60} minutes. If its UI is waiting for "
            "input, install it manually into the directory above and rerun validation."
        ) from exc

    if completed.returncode != 0:
        # Some installers self-elevate through a separate process: the launcher
        # exits non-zero while the real installer reports the elevation failure
        # on its own output. Treat that as the same actionable condition.
        raise SetupError(
            f"The {package.dependency_name} installer exited with {completed.returncode}. "
            "This usually means it needed administrator rights. Install it once from "
            "an elevated shell:\n"
            f"  {package_path} /S /D={sdk_root}\n"
            "then rerun the setup script to validate the result."
        )


def _open_archive_for_read(package_path: Path):
    """Open a package tarball regardless of its compression.

    Vendor drops use gzip, xz or plain tar depending on the product, so the
    mode follows the file extension instead of assuming gzip.
    """
    name = package_path.name.lower()
    if name.endswith((".tar.gz", ".tgz")):
        return tarfile.open(package_path, "r:gz")
    if name.endswith((".tar.xz", ".txz")):
        return tarfile.open(package_path, "r:xz")
    if name.endswith(".tar"):
        return tarfile.open(package_path, "r:")
    raise SetupError(f"Unsupported package compression: {package_path.name}")


def _install_linux(package: PlatformPackage, package_path: Path, sdk_root: Path, stdout: TextIO) -> None:
    with tempfile.TemporaryDirectory(prefix="nullus-installer-linux-") as temp_dir:
        temp = Path(temp_dir)
        with _open_archive_for_read(package_path) as archive:
            safe_extract_tar(archive, temp)
        installer = temp / str(package.installer_entry or "")
        if not installer.exists():
            raise SetupError(
                f"Linux installer entry for '{package.dependency_name}' was not found: "
                f"{package.installer_entry}")
        installer.chmod(installer.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        print(f"Running {package.dependency_name} installer for {sdk_root}", file=stdout)
        try:
            subprocess.run(
                [str(installer), str(sdk_root)],
                input="yes\n",
                text=True,
                check=True,
                timeout=INSTALLER_TIMEOUT_SECONDS,
            )
        except (OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
            raise SetupError(
                f"Failed to run the {package.dependency_name} installer for {sdk_root}.") from exc


def _install_macos(package: PlatformPackage, package_path: Path, sdk_root: Path, stdout: TextIO) -> None:
    with tempfile.TemporaryDirectory(prefix="nullus-fbx-macos-") as temp_dir:
        temp = Path(temp_dir)
        with tarfile.open(package_path, "r:gz") as archive:
            safe_extract_tar(archive, temp)
        pkg = temp / str(package.installer_entry or "")
        if not pkg.exists():
            raise SetupError(f"macOS FBX SDK package entry was not found: {package.installer_entry}")

        expanded = temp / "expanded"
        command = ["pkgutil", "--expand-full", str(pkg), str(expanded)]
        try:
            subprocess.run(command, check=True, timeout=INSTALLER_TIMEOUT_SECONDS)
        except (OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
            raise SetupError(
                "Failed to expand the macOS FBX SDK package with pkgutil --expand-full. "
                "Install the package manually to ThirdParty/FBX/sdk/macos or run setup on a macOS version with pkgutil --expand-full support."
            ) from exc

        source_root = _find_extracted_sdk_root(expanded)
        if not source_root:
            raise SetupError("Could not locate include/fbxsdk.h in the expanded macOS package.")
        print(f"Copying macOS FBX SDK files to {sdk_root}", file=stdout)
        if sdk_root.exists():
            shutil.rmtree(sdk_root)
        shutil.copytree(source_root, sdk_root)


def _find_extracted_sdk_root(root: Path) -> Optional[Path]:
    for header in root.rglob("include/fbxsdk.h"):
        return header.parent.parent
    return None


def safe_extract_tar(archive: tarfile.TarFile, destination: Path) -> None:
    destination_root = destination.resolve()
    for member in archive.getmembers():
        if member.issym() or member.islnk() or member.isdev():
            raise SetupError(f"Refusing to extract unsafe archive member type: {member.name}")
        target = (destination_root / member.name).resolve()
        if target != destination_root and destination_root not in target.parents:
            raise SetupError(f"Refusing to extract unsafe archive member: {member.name}")
    archive.extractall(destination_root)


def safe_extract_zip(archive: zipfile.ZipFile, destination: Path) -> None:
    destination_root = destination.resolve()
    for member in archive.infolist():
        member_path = PurePosixPath(member.filename.replace("\\", "/"))
        if (
            member_path.is_absolute()
            or ".." in member_path.parts
            or (member_path.parts and ":" in member_path.parts[0])
        ):
            raise SetupError(f"Refusing to extract unsafe archive member: {member.filename}")
        target = (destination_root / Path(*member_path.parts)).resolve()
        if target != destination_root and destination_root not in target.parents:
            raise SetupError(f"Refusing to extract unsafe archive member: {member.filename}")
        unix_mode = (member.external_attr >> 16) & 0o170000
        if unix_mode == stat.S_IFLNK:
            raise SetupError(f"Refusing to extract unsafe archive member type: {member.filename}")
    archive.extractall(destination_root)


def _find_dotnet_payload_root(root: Path, executable_name: str) -> Path:
    direct = root / executable_name
    if direct.is_file():
        return root
    matches = [path for path in root.rglob(executable_name) if path.is_file()]
    if len(matches) != 1:
        raise SetupError(
            f"Expected exactly one {executable_name} in the .NET SDK archive; found {len(matches)}."
        )
    return matches[0].parent


def install_dotnet_package(
    package: DotnetPackage,
    package_path: Path,
    repo_root: Path,
    stdout: TextIO,
) -> None:
    sdk_root = resolve_dotnet_sdk_root(repo_root, package)
    sdk_root.parent.mkdir(parents=True, exist_ok=True)
    executable_name = str(package.validation["executable"])
    # Do not move the extracted payload root into the final SDK location.
    # Temporary extraction directories can have a private DACL on Windows, and
    # rename preserves that DACL. Create the install root under the SDK parent
    # so it inherits the repository's usable permissions, then copy payloads
    # into it (copytree does not copy Windows ACLs).
    install_root = sdk_root.parent / f".{sdk_root.name}.install-{uuid.uuid4().hex}"
    with tempfile.TemporaryDirectory(prefix="nullus-dotnet-", dir=str(sdk_root.parent)) as temp_dir:
        temp_root = Path(temp_dir)
        payload_root = temp_root / "payload"
        payload_root.mkdir()
        if package.archive_type == "zip":
            with zipfile.ZipFile(package_path, "r") as archive:
                safe_extract_zip(archive, payload_root)
        elif package.archive_type == "tar.gz":
            with tarfile.open(package_path, "r:gz") as archive:
                safe_extract_tar(archive, payload_root)
        else:
            raise SetupError(f"Unsupported .NET SDK archive type '{package.archive_type}'.")

        source_root = _find_dotnet_payload_root(payload_root, executable_name)
        backup_root: Optional[Path] = None
        try:
            install_root.mkdir()
            shutil.copytree(source_root, install_root, dirs_exist_ok=True)
            if not install_root.joinpath(executable_name).is_file():
                raise SetupError(f"Extracted .NET SDK is missing {executable_name}: {install_root}")

            if sdk_root.exists():
                if sdk_root.is_symlink() or _is_windows_reparse_point(sdk_root):
                    raise UnsafeSdkPathError(f"Refusing to replace .NET SDK through a link: {sdk_root}")
                if not sdk_root.is_dir():
                    raise SetupError(f"Refusing to replace non-directory .NET SDK path: {sdk_root}")
                backup_root = sdk_root.parent / f"{sdk_root.name}.backup"
                if backup_root.exists():
                    raise SetupError(f"Refusing to overwrite an existing SDK backup directory: {backup_root}")
                sdk_root.replace(backup_root)
            install_root.replace(sdk_root)
        except Exception:
            if backup_root is not None and backup_root.exists() and not sdk_root.exists():
                backup_root.replace(sdk_root)
            if install_root.exists():
                shutil.rmtree(install_root)
            raise
        if backup_root is not None:
            shutil.rmtree(backup_root)

    if not sdk_root.joinpath(executable_name).is_file():
        raise SetupError(f"Installed .NET SDK is missing {executable_name}: {sdk_root}")
    if package.platform_key != "windows":
        executable = sdk_root / executable_name
        executable.chmod(executable.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    print(f"Installed .NET SDK {package.version} to {sdk_root}", file=stdout)


def write_dotnet_wrapper(repo_root: Path, package: DotnetPackage) -> Path:
    wrapper_root = repo_root / "Tools" / "Dotnet"
    wrapper_root.mkdir(parents=True, exist_ok=True)
    relative_root = Path(package.platform_key) / package.arch
    if package.platform_key == "windows":
        wrapper = wrapper_root / "dotnet.cmd"
        wrapper.write_text(
            "@echo off\r\n"
            "setlocal\r\n"
            f"set \"NLS_DOTNET_ROOT=%~dp0{relative_root.as_posix().replace('/', chr(92))}\"\r\n"
            "call \"%~dp0..\\RunRepositoryDotnet.cmd\" \"%NLS_DOTNET_ROOT%\\dotnet.exe\" %*\r\n"
            "exit /b %ERRORLEVEL%\r\n",
            encoding="ascii",
        )
    else:
        wrapper = wrapper_root / "dotnet"
        wrapper.write_text(
            "#!/usr/bin/env sh\n"
            "set -eu\n"
            "tools_root=$(CDPATH= cd \"$(dirname \"$0\")/..\" && pwd)\n"
            f"exec \"$tools_root/RunRepositoryDotnet.sh\" \"$tools_root/Dotnet/{relative_root.as_posix()}/dotnet\" \"$@\"\n",
            encoding="ascii",
        )
        wrapper.chmod(wrapper.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    return wrapper


# ---------------------------------------------------------------------------
# Source archives (upstream="available")
#
# Every dependency, whatever its shape, is now prepared by this script:
# installer entries run a vendor installer, source entries download and
# unpack an archive into ThirdParty/.cache, and the CMake side only ever
# reads the resulting tree. That makes one downloader, one cache root and one
# integrity story.
# ---------------------------------------------------------------------------


@dataclass(frozen=True)
class SourcePackage:
    """One fetchable archive described by upstream="available"."""

    dependency_id: str
    dependency_name: str
    version: str
    url: str
    file_name: str
    sha256: str
    strip_prefix: Optional[str]
    subdir: Optional[str]
    cache_dir: Path


def resolve_source_package(
    manifest: Mapping,
    dependency_id: str,
    platform_key: Optional[str],
) -> SourcePackage:
    dependencies = manifest.get("dependencies", {})
    dependency = dependencies.get(dependency_id)
    if not dependency:
        known = ", ".join(sorted(dependencies)) or "<none>"
        raise SetupError(f"Unknown dependency '{dependency_id}'. Known dependencies: {known}")
    if dependency.get("upstream") != "available":
        raise SetupError(
            f"'{dependency_id}' is upstream='{dependency.get('upstream')}', not a fetchable archive."
        )

    selected_platform = platform_key or detect_platform()
    source = dependency.get("archive")
    if not source:
        platforms = dependency.get("platforms") or {}
        source = platforms.get(selected_platform)
        if not source:
            known = ", ".join(sorted(platforms)) or "<none>"
            raise SetupError(
                f"Unsupported platform '{selected_platform}' for '{dependency_id}'. "
                f"Supported platforms: {known}"
            )

    url = str(source.get("url", ""))
    if not url.startswith("https://"):
        raise SetupError(f"Manifest url for {dependency_id} must use https; got '{url}'.")

    sha256 = _validated_manifest_sha256(
        _required_manifest_field(source, "sha256", dependency_id), dependency_id)
    file_name = _validated_manifest_file_name(
        _required_manifest_field(source, "fileName", dependency_id), dependency_id)

    version = str(dependency.get("version", "unknown"))
    cache_dir = Path("ThirdParty") / ".cache" / dependency_id / version

    strip_prefix = source.get("stripPrefix")
    subdir = source.get("subdir")

    return SourcePackage(
        dependency_id=dependency_id,
        dependency_name=str(dependency.get("name", dependency_id)),
        version=version,
        url=url,
        file_name=file_name,
        sha256=sha256,
        strip_prefix=str(strip_prefix) if strip_prefix else None,
        subdir=str(subdir) if subdir else None,
        cache_dir=cache_dir,
    )


def _stamp_path(package: SourcePackage, repo_root: Path) -> Path:
    return repo_root / package.cache_dir / ".nls-stamp"


def _read_stamp(path: Path) -> Dict[str, str]:
    values: Dict[str, str] = {}
    if not path.is_file():
        return values
    for line in path.read_text(encoding="utf-8").splitlines():
        if "=" in line:
            key, _, value = line.partition("=")
            values[key.strip()] = value.strip()
    return values


def source_is_current(package: SourcePackage, repo_root: Path) -> bool:
    """The cached payload matches the pinned url and digest.

    A stamp alone only proves some download happened, so the recorded values
    are compared with the manifest: otherwise bumping a version or digest would
    silently keep the previous tree.
    """
    stamp = _read_stamp(_stamp_path(package, repo_root))
    if not stamp:
        return False
    if stamp.get("url") != package.url or stamp.get("sha256", "").lower() != package.sha256.lower():
        return False
    return (repo_root / package.cache_dir / "src").is_dir()


def _extended_path(path: Path) -> Path:
    """Use the Windows extended-length path syntax for filesystem operations."""
    if os.name != "nt":
        return path

    absolute = os.path.abspath(path)
    if absolute.startswith("\\\\?\\"):
        return Path(absolute)
    if absolute.startswith("\\\\"):
        return Path("\\\\?\\UNC\\" + absolute[2:])
    return Path("\\\\?\\" + absolute)


def _source_tar_filter(member: tarfile.TarInfo, destination: str) -> Optional[tarfile.TarInfo]:
    filtered = tarfile.data_filter(member, destination)
    if filtered is not None and os.name == "nt":
        filtered = filtered.replace(name=filtered.name.replace("/", "\\"))
    return filtered


def _extract_source(package: SourcePackage, repo_root: Path, archive: Path, stdout: TextIO) -> None:
    cache = repo_root / package.cache_dir
    name = package.file_name.lower()

    # A lone header or script is fetched as a single file rather than an
    # archive (RenderDoc ships only its API header, LuaPanda a debugger script).
    # It lands in src/<name> with no extraction step.
    if name.endswith((".c", ".h", ".hpp", ".cpp", ".lua", ".inl")):
        src = cache / "src"
        if src.exists():
            shutil.rmtree(src)
        src.mkdir(parents=True)
        archive.replace(src / package.file_name)
        print(f"Placed single-file {package.file_name} at {src}", file=stdout)
        return

    extract_root = _extended_path(cache / "extract")
    if extract_root.exists():
        shutil.rmtree(extract_root)
    extract_root.mkdir(parents=True)

    if name.endswith(".zip"):
        shutil.unpack_archive(str(archive), str(extract_root), format="zip")
    elif name.endswith((".tar.gz", ".tgz")):
        with tarfile.open(archive, "r:gz") as handle:
            handle.extractall(extract_root, filter=_source_tar_filter)
    elif name.endswith((".tar.xz", ".txz")):
        with tarfile.open(archive, "r:xz") as handle:
            handle.extractall(extract_root, filter=_source_tar_filter)
    elif name.endswith(".tar"):
        with tarfile.open(archive, "r:") as handle:
            handle.extractall(extract_root, filter=_source_tar_filter)
    else:
        raise SetupError(f"Unsupported archive type for '{package.dependency_id}': {package.file_name}")

    payload = extract_root
    if package.strip_prefix:
        candidate = extract_root / package.strip_prefix
        if candidate.is_dir():
            payload = candidate
        else:
            children = [child for child in extract_root.iterdir() if child.is_dir()]
            if len(children) == 1:
                payload = children[0]

    src = cache / "src"
    if src.exists():
        shutil.rmtree(src)
    payload.rename(src)
    if extract_root.exists():
        shutil.rmtree(extract_root, ignore_errors=True)

    if package.subdir:
        inner = src / package.subdir
        if inner.is_dir():
            # Keep the archive root: it carries the licence and notice files
            # that the compiled subdirectory usually omits.
            archive_root = cache / "archive-root"
            if archive_root.exists():
                shutil.rmtree(archive_root)
            src.rename(archive_root)
            inner = archive_root / package.subdir
            inner.rename(cache / "src")
            shutil.rmtree(inner.parent, ignore_errors=True)


def prepare_source_package(
    package: SourcePackage,
    repo_root: Path,
    stdout: TextIO,
    force: bool = False,
    dry_run: bool = False,
) -> Path:
    cache = repo_root / package.cache_dir

    if not force and source_is_current(package, repo_root):
        print(f"{package.dependency_name} {package.version} is already prepared: {cache / 'src'}",
              file=stdout)
        return cache / "src"

    if dry_run:
        print(f"Dry run: would fetch {package.dependency_name} {package.version} from {package.url}",
              file=stdout)
        print(f"Dry run: would unpack into {cache / 'src'}", file=stdout)
        print("Dry run: No files were modified.", file=stdout)
        return cache / "src"

    cache.mkdir(parents=True, exist_ok=True)
    archive = cache / package.file_name

    if force and archive.exists():
        archive.unlink()

    if archive.exists():
        verify_package_hash(archive, package.sha256)
    else:
        print(f"Fetching {package.dependency_name} {package.version} from {package.url}", file=stdout)
        _download_url(package.url, archive, stdout)
        verify_package_hash(archive, package.sha256)

    _extract_source(package, repo_root, archive, stdout)

    _stamp_path(package, repo_root).write_text(
        f"url={package.url}\nsha256={package.sha256}\n", encoding="utf-8", newline="\n")
    print(f"Prepared {package.dependency_name} {package.version} at {cache / 'src'}", file=stdout)
    return cache / "src"


def _download_url(url: str, destination: Path, stdout: TextIO) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    last_error: Optional[BaseException] = None
    for attempt in range(1, DOWNLOAD_RETRY_COUNT + 1):
        fd, temporary_name = tempfile.mkstemp(
            prefix=destination.name + ".", suffix=".download", dir=str(destination.parent))
        os.close(fd)
        temporary = Path(temporary_name)
        try:
            with _open_url(url) as response, \
                    temporary.open("wb") as output:
                shutil.copyfileobj(response, output)
            temporary.replace(destination)
            return
        except Exception as exc:  # noqa: BLE001
            last_error = exc
            temporary.unlink(missing_ok=True)
            if attempt < DOWNLOAD_RETRY_COUNT:
                print(f"Download attempt {attempt} failed: {exc}. Retrying...", file=stdout)
                continue
    raise SetupError(f"Failed to download {url}: {last_error}") from last_error


def run_source_setup(
    args: argparse.Namespace,
    environ: Mapping[str, str],
    stdout: TextIO,
) -> int:
    repo_root = Path(args.repo_root).resolve() if args.repo_root else find_repo_root()
    manifest = load_manifest(Path(args.manifest))
    package = resolve_source_package(manifest, args.dependency, args.platform)
    del environ
    prepare_source_package(
        package, repo_root, stdout,
        force=bool(getattr(args, "force", False)),
        dry_run=bool(getattr(args, "dry_run", False)),
    )
    return 0


def run_dotnet_setup(
    args: argparse.Namespace,
    environ: Mapping[str, str],
    stdout: TextIO,
) -> int:
    repo_root = Path(args.repo_root).resolve() if args.repo_root else find_repo_root()
    manifest = load_manifest(Path(args.manifest))
    package = resolve_dotnet_package(manifest, args.platform, args.arch)

    try:
        executable = validate_dotnet_sdk_root(repo_root, package)
        if not args.force:
            if not args.validate_only:
                write_dotnet_wrapper(repo_root, package)
            print(f"{package.dependency_name} {package.version} is already valid: {executable}", file=stdout)
            return 0
    except UnsafeSdkPathError:
        raise
    except SetupError:
        if args.validate_only:
            raise

    if args.validate_only:
        print(f"{package.dependency_name} SDK root is valid.", file=stdout)
        return 0

    cache_dir = resolve_dotnet_cache_dir(repo_root, environ, args)
    package_path = cache_dir / package.file_name
    if args.dry_run:
        print(
            f"Dry run: would prepare {package.dependency_name} {package.version} "
            f"for {package.platform_key} ({package.arch}) at {repo_root / package.sdk_root}",
            file=stdout,
        )
        print(f"Dry run: would use package cache {cache_dir}", file=stdout)
        print("Dry run: No files were modified.", file=stdout)
        return 0

    cache_dir.mkdir(parents=True, exist_ok=True)
    prepare_dotnet_package(package, package_path, stdout)
    try:
        install_dotnet_package(package, package_path, repo_root, stdout)
    except (OSError, tarfile.TarError, zipfile.BadZipFile) as exc:
        raise SetupError(f"Failed to extract or install the .NET SDK package: {package_path}") from exc
    executable = validate_dotnet_sdk_root(repo_root, package)
    wrapper = write_dotnet_wrapper(repo_root, package)
    print(f"{package.dependency_name} {package.version} installed and validated: {executable}", file=stdout)
    print(f"Use the repository-local launcher: {wrapper}", file=stdout)
    return 0


def run_prepare_all(
    args: argparse.Namespace,
    repo_root: Path,
    stdout: TextIO,
) -> int:
    """Fetch every upstream=available entry.

    Exists so an offline machine can be seeded once: afterwards configuring with
    -DNLS_THIRD_PARTY_AUTO_DOWNLOAD=OFF succeeds because every cache is current.
    """
    manifest = load_manifest(Path(args.manifest))
    platform_key = args.platform or detect_platform()

    fetchable = [(key, entry) for key, entry in manifest.get("dependencies", {}).items()
                 if entry.get("upstream") == "available"]
    if not fetchable:
        print("No fetchable dependencies declared.", file=stdout)
        return 0

    failures: List[str] = []
    prepared = 0
    for key in order_ids(manifest):
        entry = manifest.get("dependencies", {}).get(key)
        if not entry or entry.get("upstream") != "available":
            continue
        try:
            package = resolve_source_package(manifest, key, platform_key)
        except SetupError as exc:
            # A per-platform toolchain may legitimately lack a host package.
            print(f"Skipping {key}: {exc}", file=stdout)
            continue
        try:
            prepare_source_package(
                package, repo_root, stdout,
                force=bool(getattr(args, "force", False)),
                dry_run=bool(getattr(args, "dry_run", False)),
            )
            prepared += 1
        except SetupError as exc:
            failures.append(f"{key}: {exc}")

    if failures:
        print(f"{len(failures)} of {len(fetchable)} dependencies failed:", file=stdout)
        for item in failures:
            print(f"  - {item}", file=stdout)
        return 1

    print(f"Prepared {prepared} fetchable dependencies for {platform_key}.", file=stdout)
    return 0


def order_ids(manifest: Mapping) -> List[str]:
    """Dependency ids in declared order, then any that were never listed."""
    dependencies = manifest.get("dependencies", {})
    order = [key for key in manifest.get("order", []) if key in dependencies]
    order += [key for key in dependencies if key not in order]
    return order


def _load_payload_hash():
    """Import the shared payload hasher.

    Resolved from this script's own location rather than from --repo-root: the
    hasher ships with the tools, and an adopted payload may live in a repository
    whose root the caller passed explicitly.
    """
    tools_dir = SCRIPT_DIR.parent / "ThirdParty"
    if str(tools_dir) not in sys.path:
        sys.path.insert(0, str(tools_dir))
    import payload_hash  # noqa: PLC0415
    return payload_hash


def run_adopt(
    args: argparse.Namespace,
    repo_root: Path,
    stdout: TextIO,
) -> int:
    """Adopt a payload that has no reachable upstream archive.

    Copies the payload into ThirdParty/<id>, records the whole-tree hash, and
    registers it as upstream="unavailable". This is the supported path for a
    library that cannot be downloaded: an SDK that ships only as a vendor
    installer, an internal component, or a fork whose upstream is gone.
    """
    tree_hash = _load_payload_hash().tree_hash

    dependency_id = args.adopt
    if not dependency_id or not dependency_id.replace("-", "").replace("_", "").isalnum():
        raise SetupError("--adopt needs a dependency id made of letters, digits, '-' or '_'.")

    source = Path(args.from_path).resolve() if args.from_path else None
    if source is None or not source.is_dir():
        raise SetupError("--adopt needs --from pointing at an existing directory.")

    target = repo_root / "ThirdParty" / dependency_id
    if target.exists() and not args.force:
        raise SetupError(
            f"{target} already exists. Pass --force to replace it, or choose "
            "another dependency id.")

    if args.dry_run:
        print(f"Dry run: would copy {source} to {target}", file=stdout)
        print(f"Dry run: would record treeHash for the copied payload", file=stdout)
        print("Dry run: No files were modified.", file=stdout)
        return 0

    if target.exists():
        shutil.rmtree(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copytree(source, target)

    recorded = tree_hash(target)

    # The manifest default is an absolute path inside this checkout, so honour
    # an explicit --repo-root by resolving the manifest there instead: writing to
    # the wrong repository silently corrupts it.
    if args.manifest and Path(args.manifest) != DEFAULT_MANIFEST:
        manifest_path = Path(args.manifest)
    else:
        manifest_path = repo_root / "ThirdParty" / "dependencies.json"
    if not manifest_path.is_file():
        raise SetupError(f"Manifest not found: {manifest_path}")
    manifest = load_manifest(manifest_path)
    dependencies = manifest.setdefault("dependencies", {})
    entry = dependencies.get(dependency_id, {})
    entry["upstream"] = "unavailable"
    entry.setdefault("version", args.adopt_version or "adopted")
    entry.setdefault("license", args.adopt_license or "NOASSERTION")
    entry.setdefault("distribute", False)
    entry["treeHash"] = recorded
    entry.setdefault(
        "note",
        "No reachable upstream archive; the payload is adopted into the tree and "
        "pinned by treeHash.",
    )
    dependencies[dependency_id] = entry

    order = list(manifest.get("order", []))
    if dependency_id not in order:
        order.append(dependency_id)
    manifest["order"] = order

    manifest_path.write_text(
        json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8", newline="\n")

    print(f"Adopted {dependency_id} at {target}", file=stdout)
    print(f"treeHash: {recorded}", file=stdout)
    if not args.adopt_license:
        print("Set the 'license' field in ThirdParty/dependencies.json before release "
              "(it is currently NOASSERTION).", file=stdout)
    print("Add a 'build' block with a script under ThirdParty/cmake if the payload "
          "needs to become a CMake target.", file=stdout)
    return 0


def run_hash_tree(repo_root: Path, target: str, stdout: TextIO) -> int:
    """Print the whole-tree hash the manifest would record for a directory."""
    tree_hash = _load_payload_hash().tree_hash

    path = Path(target)
    if not path.is_absolute():
        path = repo_root / path
    if not path.is_dir():
        raise SetupError(f"Not a directory: {path}")
    print(tree_hash(path), file=stdout)
    return 0


def run_setup(
    args: argparse.Namespace,
    environ: Mapping[str, str],
    input_func: Callable[[str], str],
    stdout: TextIO,
) -> int:
    repo_root = Path(args.repo_root).resolve() if args.repo_root else find_repo_root()
    if getattr(args, "hash_tree", None):
        return run_hash_tree(repo_root, args.hash_tree, stdout)
    if getattr(args, "adopt", None):
        return run_adopt(args, repo_root, stdout)
    if getattr(args, "prepare_all", False):
        return run_prepare_all(args, repo_root, stdout)
    if getattr(args, "setup_dotnet", False):
        args.dependency = "dotnet-sdk"
    if args.dependency == "dotnet-sdk":
        return run_dotnet_setup(args, environ, stdout)

    manifest = load_manifest(Path(args.manifest))
    entry = manifest.get("dependencies", {}).get(args.dependency)
    if entry is not None and entry.get("upstream") == "available":
        return run_source_setup(args, environ, stdout)

    package = resolve_package(manifest, args.dependency, args.platform, args.arch)

    try:
        sdk_root = validate_sdk_root(repo_root, package)
        if not args.force:
            print(f"{package.dependency_name} {package.version} SDK root is already valid: {sdk_root}", file=stdout)
            return 0
    except UnsafeSdkPathError:
        raise
    except SetupError:
        if args.validate_only:
            raise

    if args.validate_only:
        print(f"{package.dependency_name} SDK root is valid.", file=stdout)
        return 0

    ensure_license_acknowledged(package, args, environ, input_func, stdout)

    # Keep each installer's packages beside its own install root.
    _cache_root_hint = ""
    try:
        _manifest_for_cache = load_manifest(Path(args.manifest))
        _cache_root_hint = str(_manifest_for_cache.get("dependencies", {})
                               .get(args.dependency, {}).get("installRoot", ""))
    except SetupError:
        _cache_root_hint = ""
    cache_dir = resolve_cache_dir(repo_root, args, environ, _cache_root_hint)
    package_path = cache_dir / package.file_name

    if args.dry_run:
        arch_suffix = f" ({package.arch})" if package.arch else ""
        print(
            f"Dry run: would prepare {package.dependency_name} {package.version} "
            f"for {package.platform_key}{arch_suffix} at {repo_root / package.sdk_root}",
            file=stdout,
        )
        print(f"Dry run: would use package cache {cache_dir}", file=stdout)
        print("Dry run: No files were modified.", file=stdout)
        return 0

    cache_dir.mkdir(parents=True, exist_ok=True)
    prepare_package(package, package_path, stdout)

    install_package(package, package_path, repo_root, stdout)
    sdk_root = validate_sdk_root(repo_root, package)
    print(f"{package.dependency_name} {package.version} installed and validated: {sdk_root}", file=stdout)
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Prepare Nullus source dependencies.")
    parser.add_argument("--dependency", default="autodesk-fbx-sdk")
    parser.add_argument(
        "--prepare-all",
        action="store_true",
        help="Fetch every upstream=available entry so a later configure can run "
             "with -DNLS_THIRD_PARTY_AUTO_DOWNLOAD=OFF (offline builds).",
    )
    parser.add_argument(
        "--adopt",
        metavar="ID",
        help="Adopt a payload with no reachable upstream archive: copy it into "
             "ThirdParty/<ID>, record its treeHash and register it as "
             "upstream=unavailable. Requires --from.",
    )
    parser.add_argument("--from", dest="from_path", metavar="DIR",
                        help="Source directory for --adopt.")
    parser.add_argument("--adopt-version", metavar="V",
                        help="Version string to record for --adopt.")
    parser.add_argument("--adopt-license", metavar="SPDX",
                        help="SPDX licence id to record for --adopt.")
    parser.add_argument(
        "--hash-tree",
        metavar="DIR",
        help="Print the whole-tree hash for a directory (the same algorithm the "
             "manifest records and the pristine check verifies).",
    )
    parser.add_argument(
        "--setup-dotnet",
        action="store_true",
        help="Install the pinned repository-local .NET 8 SDK (equivalent to --dependency dotnet-sdk).",
    )
    parser.add_argument("--platform", choices=("windows", "linux", "macos"))
    parser.add_argument("--arch", type=str.lower, choices=("x64", "arm64"), help="Windows SDK architecture to validate/install")
    parser.add_argument(
        "--accept-autodesk-eula",
        action="store_true",
        help="Accepted for compatibility; package terms are attributed in "
             "THIRD-PARTY-NOTICES.txt and no interactive gate remains.",
    )
    parser.add_argument("--non-interactive", action="store_true")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--force", action="store_true")
    parser.add_argument("--cache-dir")
    parser.add_argument("--repo-root")
    parser.add_argument("--validate-only", action="store_true")
    parser.add_argument("--manifest", default=str(DEFAULT_MANIFEST))
    return parser


def main(
    argv: Optional[Sequence[str]] = None,
    environ: Optional[Mapping[str, str]] = None,
    input_func: Callable[[str], str] = input,
    stdout: Optional[TextIO] = None,
    stderr: Optional[TextIO] = None,
) -> int:
    out = stdout or sys.stdout
    err = stderr or sys.stderr
    parser = build_parser()
    try:
        args = parser.parse_args(argv)
        environment = os.environ if environ is None else environ
        return run_setup(args, environment, input_func, out)
    except SetupError as exc:
        print(f"error: {exc}", file=err)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
