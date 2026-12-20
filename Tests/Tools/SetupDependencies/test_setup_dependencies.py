import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch


REPO_ROOT = Path(__file__).resolve().parents[3]
TOOLS_DIR = REPO_ROOT / "Tools" / "SetupDependencies"
sys.path.insert(0, str(TOOLS_DIR))

import setup_dependencies as setup  # noqa: E402


def write_valid_version_header(root: Path) -> None:
    header = root / "include" / "fbxsdk" / "fbxsdk_version.h"
    header.parent.mkdir(parents=True, exist_ok=True)
    header.write_text(
        "\n".join(
            [
                "#define FBXSDK_VERSION_MAJOR 2020",
                "#define FBXSDK_VERSION_MINOR 3",
                "#define FBXSDK_VERSION_POINT 9",
            ]
        ),
        encoding="utf-8",
    )


def write_valid_windows_sdk(root: Path, arch: str = "x64") -> None:
    (root / "include").mkdir(parents=True, exist_ok=True)
    (root / "include" / "fbxsdk.h").write_text("// sdk", encoding="utf-8")
    write_valid_version_header(root)
    library_dir = root / "lib" / arch / "release"
    library_dir.mkdir(parents=True, exist_ok=True)
    (library_dir / "libfbxsdk.lib").write_bytes(b"lib")
    (library_dir / "libfbxsdk.dll").write_bytes(b"dll")


def write_valid_linux_sdk(root: Path) -> None:
    (root / "include").mkdir(parents=True, exist_ok=True)
    (root / "include" / "fbxsdk.h").write_text("// sdk", encoding="utf-8")
    write_valid_version_header(root)
    library_dir = root / "lib" / "gcc" / "x64" / "release"
    library_dir.mkdir(parents=True, exist_ok=True)
    (library_dir / "libfbxsdk.so").write_bytes(b"so")


def write_valid_macos_sdk(root: Path) -> None:
    (root / "include").mkdir(parents=True, exist_ok=True)
    (root / "include" / "fbxsdk.h").write_text("// sdk", encoding="utf-8")
    write_valid_version_header(root)
    library_dir = root / "lib" / "clang" / "release"
    library_dir.mkdir(parents=True, exist_ok=True)
    (library_dir / "libfbxsdk.dylib").write_bytes(b"dylib")


class SetupDependenciesTests(unittest.TestCase):
    def test_dotnet_manifest_is_pinned_for_all_supported_hosts(self):
        manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
        dependency = manifest["dependencies"]["dotnet-sdk"]

        self.assertEqual(dependency["version"], "8.0.408")
        self.assertEqual(set(dependency["platforms"]), {"windows", "linux", "macos"})
        for platform in ("windows", "linux", "macos"):
            for arch in ("x64", "arm64"):
                with self.subTest(platform=platform, arch=arch):
                    package = setup.resolve_dotnet_package(manifest, platform, arch)
                    self.assertEqual(package.version, "8.0.408")
                    self.assertRegex(package.sha512, r"^[0-9a-f]{128}$")
                    self.assertTrue(package.url.startswith("https://builds.dotnet.microsoft.com/"))
                    self.assertEqual(
                        package.sdk_root,
                        Path("Tools") / "Dotnet" / platform / arch,
                    )

    def test_dotnet_manifest_rejects_untrusted_host(self):
        manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
        manifest = json.loads(json.dumps(manifest))
        manifest["dependencies"]["dotnet-sdk"]["platforms"]["windows"]["x64"]["url"] = (
            "https://example.invalid/dotnet.zip"
        )

        with self.assertRaisesRegex(setup.SetupError, "builds.dotnet.microsoft.com"):
            setup.resolve_dotnet_package(manifest, "windows", "x64")

    def test_dotnet_launchers_delegate_to_repository_environment_wrapper(self):
        manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
        windows_package = setup.resolve_dotnet_package(manifest, "windows", "x64")
        linux_package = setup.resolve_dotnet_package(manifest, "linux", "x64")

        with tempfile.TemporaryDirectory() as temp_dir:
            windows_wrapper = setup.write_dotnet_wrapper(Path(temp_dir), windows_package)
            windows_content = windows_wrapper.read_text(encoding="ascii")
            self.assertIn("RunRepositoryDotnet.cmd", windows_content)
            self.assertIn("%NLS_DOTNET_ROOT%\\dotnet.exe", windows_content)

        with tempfile.TemporaryDirectory() as temp_dir:
            linux_wrapper = setup.write_dotnet_wrapper(Path(temp_dir), linux_package)
            linux_content = linux_wrapper.read_text(encoding="ascii")
            self.assertIn("RunRepositoryDotnet.sh", linux_content)
            self.assertIn("$tools_root/Dotnet/linux/x64/dotnet", linux_content)

        windows_runner = (REPO_ROOT / "Tools" / "RunRepositoryDotnet.ps1").read_text(encoding="utf-8")
        self.assertIn("$env:DOTNET_CLI_HOME = $dotnetCliHome", windows_runner)
        self.assertIn("$env:TEMP = $scratchRoot", windows_runner)
        self.assertIn("$env:TMP = $scratchRoot", windows_runner)
        self.assertIn("$env:NLS_DOTNET_STATE_ROOT", windows_runner)

    def test_sdk_validation_executes_through_repository_runner(self):
        manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
        package = setup.resolve_dotnet_package(manifest, "windows", "x64")
        with tempfile.TemporaryDirectory() as temp_dir:
            repo_root = Path(temp_dir)
            executable = repo_root / package.sdk_root / package.validation["executable"]
            executable.parent.mkdir(parents=True)
            executable.write_bytes(b"test sdk host")
            completed = subprocess.CompletedProcess([], 0, stdout=f"{package.version}\n", stderr="")

            with patch.object(setup.subprocess, "run", return_value=completed) as run:
                self.assertEqual(setup.validate_dotnet_sdk_root(repo_root, package), executable)

            command = run.call_args.args[0]
            if os.name == "nt":
                self.assertTrue(any("RunRepositoryDotnet.ps1" in argument for argument in command))
            else:
                self.assertIn("RunRepositoryDotnet.sh", command[0])
            self.assertIn(str(executable), command)
            self.assertEqual(command[-1], "--version")
            self.assertEqual(
                run.call_args.kwargs["env"]["NLS_DOTNET_STATE_ROOT"],
                str(repo_root / "build" / "dotnet-state"),
            )

    def test_managed_build_and_plugin_entrypoints_use_the_repository_dotnet_runner(self):
        for relative in (
            "Runtime/Build/ManagedScriptBuildService.cpp",
            "Project/Editor/Scripting/ManagedScriptBuildService.cpp",
        ):
            source = (REPO_ROOT / relative).read_text(encoding="utf-8")
            self.assertIn("BuildRepositoryDotnetInvocation", source)

        plugin_cmake = (REPO_ROOT / "Tests" / "Integration" / "Plugins" / "EngineIntegration" / "CMakeLists.txt")
        plugin_source = plugin_cmake.read_text(encoding="utf-8")
        self.assertIn("Tools/RunRepositoryDotnet.cmd", plugin_source)
        self.assertIn('COMMAND "${_dotnet_runner}" "${_dotnet_sdk}" build', plugin_source)

        unit_cmake = (REPO_ROOT / "Tests" / "Unit" / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn('set(_play_dotnet_command "${CMAKE_SOURCE_DIR}/Tools/RunRepositoryDotnet.sh"', unit_cmake)

        meta_cmake = (REPO_ROOT / "Tools" / "MetaParser" / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn('COMMAND "${NLS_DOTNET_RUNNER}"', meta_cmake)
        meta_project = (REPO_ROOT / "Tools" / "MetaParser" / "src" / "MetaParser.csproj.in").read_text(encoding="utf-8")
        self.assertIn('&quot;@NLS_DOTNET_RUNNER@&quot; &quot;@NLS_DOTNET_EXECUTABLE@&quot;', meta_project)

        verifier = (REPO_ROOT / "Tools" / "Docs" / "verify_examples.py").read_text(encoding="utf-8")
        self.assertIn("RunRepositoryDotnet.ps1", verifier)
        self.assertIn("RunRepositoryDotnet.sh", verifier)

        template_verifier = (REPO_ROOT / "Tools" / "MetaParser" / "tests" / "validate_template_build.py")
        self.assertIn("RunRepositoryDotnet.ps1", template_verifier.read_text(encoding="utf-8"))
        parallel_tests = (REPO_ROOT / "Tools" / "MetaParser" / "tests" / "validate_parallel.py")
        self.assertIn("RunRepositoryDotnet.ps1", parallel_tests.read_text(encoding="utf-8"))

    def test_dotnet_dry_run_does_not_create_install_directories(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            stdout = io.StringIO()
            stderr = io.StringIO()
            code = setup.main(
                [
                    "--setup-dotnet",
                    "--repo-root",
                    temp_dir,
                    "--platform",
                    "windows",
                    "--arch",
                    "x64",
                    "--dry-run",
                    "--non-interactive",
                ],
                environ={},
                stdout=stdout,
                stderr=stderr,
            )

            self.assertEqual(code, 0, stderr.getvalue())
            self.assertIn("8.0.408", stdout.getvalue())
            self.assertIn("No files were modified", stdout.getvalue())
            self.assertFalse((Path(temp_dir) / "Tools" / "Dotnet").exists())

    def test_dotnet_zip_extraction_rejects_path_traversal(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            archive_path = Path(temp_dir) / "unsafe.zip"
            import zipfile

            with zipfile.ZipFile(archive_path, "w") as archive:
                archive.writestr("../../outside.txt", "unsafe")

            with zipfile.ZipFile(archive_path, "r") as archive:
                with self.assertRaisesRegex(setup.SetupError, "unsafe archive member"):
                    setup.safe_extract_zip(archive, Path(temp_dir) / "out")

    def test_managed_and_codegen_projects_target_net8(self):
        project_files = [
            REPO_ROOT / "Managed" / "Nullus.ScriptGenerator" / "Nullus.ScriptGenerator.csproj",
            REPO_ROOT / "Managed" / "Nullus.Managed" / "Nullus.Managed.csproj",
            REPO_ROOT / "Managed" / "Nullus.GameScripts" / "Nullus.GameScripts.csproj",
            REPO_ROOT / "Tools" / "MetaParser" / "src" / "MetaParser.csproj.in",
            REPO_ROOT / "Tools" / "MetaParser" / "ThirdParty" / "CppAst.NET" / "src" / "CppAst" / "CppAst.csproj",
        ]
        for project in project_files:
            with self.subTest(project=project):
                self.assertIn("<TargetFramework>net8.0</TargetFramework>", project.read_text(encoding="utf-8"))

    def test_cmake_uses_shared_dotnet_resolution_and_auto_install(self):
        root_cmake = (REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        helper = (REPO_ROOT / "Tools" / "CMake" / "NullusDotnet.cmake").read_text(encoding="utf-8")
        managed_build = (REPO_ROOT / "Managed" / "ManagedBuild.cmake").read_text(encoding="utf-8")
        meta_cmake = (REPO_ROOT / "Tools" / "MetaParser" / "CMakeLists.txt").read_text(encoding="utf-8")
        runtime_cmake = (REPO_ROOT / "Runtime" / "CMakeLists.txt").read_text(encoding="utf-8")
        windows_runner = (REPO_ROOT / "Tools" / "RunRepositoryDotnet.ps1").read_text(encoding="utf-8")

        self.assertIn("nls_resolve_dotnet()", root_cmake)
        self.assertIn("NLS_AUTO_INSTALL_DOTNET", helper)
        self.assertIn("--dependency dotnet-sdk", helper)
        # Managed/CMakeLists.txt only declares the IDE project surfaces now; the
        # resolution result is consumed by ManagedBuild.cmake, which is what
        # actually shells out to the compiler.
        self.assertIn("NLS_DOTNET_EXECUTABLE", managed_build)
        self.assertIn("NLS_DOTNET_EXECUTABLE", meta_cmake)
        # Windows invokes the repository SDK through this runner; other hosts
        # derive DOTNET_ROOT from the resolved executable directly.
        self.assertIn("Tools/RunRepositoryDotnet.cmd", runtime_cmake)
        self.assertIn("DOTNET_ROOT=${_meta_parser_dotnet_root}", runtime_cmake)
        self.assertIn("$dotnetRoot = Split-Path -Parent $dotnetPath", windows_runner)
        self.assertIn("$env:DOTNET_ROOT = $dotnetRoot", windows_runner)

    def test_hash_tree_matches_the_pristine_checker(self):
        """The writer and the verifier must agree on one hash algorithm.

        A treeHash recorded by --adopt is only meaningful if the pristine check
        computes the same value; drifting implementations would silently report
        every adopted payload as modified.
        """
        import importlib.util

        checker_path = REPO_ROOT / "Tests" / "Tools" / "ThirdParty" / "test_pristine.py"
        spec = importlib.util.spec_from_file_location("_pristine_check", checker_path)
        checker = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(checker)

        target = REPO_ROOT / "ThirdParty" / "cmake"
        stdout = io.StringIO()
        code = setup.main(
            ["--hash-tree", str(target), "--repo-root", str(REPO_ROOT)],
            environ={}, stdout=stdout, stderr=io.StringIO(),
        )

        self.assertEqual(code, 0)
        self.assertEqual(stdout.getvalue().strip(), checker.tree_hash(target))

    def test_manifest_contains_all_supported_platforms(self):
        manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
        package = setup.resolve_package(manifest, "autodesk-fbx-sdk", None)

        self.assertEqual(package.dependency_id, "autodesk-fbx-sdk")
        self.assertEqual(
            set(manifest["dependencies"]["autodesk-fbx-sdk"]["platforms"].keys()),
            {"windows", "linux", "macos"},
        )
        for platform in ("windows", "linux", "macos"):
            platform_data = manifest["dependencies"]["autodesk-fbx-sdk"]["platforms"][platform]
            self.assertTrue(platform_data["url"].startswith("https://damassets.autodesk.net/"))
            self.assertRegex(platform_data["sha256"], r"^[0-9A-F]{64}$")

    def test_licence_is_attributed_instead_of_gated(self):
        """The install reports where terms live; it does not ask for acceptance."""
        package = setup.PlatformPackage(
            dependency_name="Autodesk FBX SDK",
            dependency_id="autodesk-fbx-sdk",
            version="2020.3.9",
            platform_key="windows",
            arch="x64",
            url="https://example.invalid/fbx.zip",
            file_name="fbx.zip",
            sha256="0" * 64,
            sdk_root=Path("ThirdParty/FBX/sdk/windows"),
            archive_type="zip",
            installer_entry=None,
            validation={},
            eula={"url": "https://example.invalid/terms"},
        )
        stdout = io.StringIO()
        setup.announce_package_license(package, stdout)
        self.assertIn("THIRD-PARTY-NOTICES.txt", stdout.getvalue())
        self.assertIn("https://example.invalid/terms", stdout.getvalue())

    def test_non_interactive_install_reports_licence_without_gating(self):
        """Terms are attributed, not accepted interactively.

        Third-party terms are handled the same way: one generated
        notices bundle carries them, so a non-interactive install proceeds and
        simply reports where the terms are recorded.
        """
        with tempfile.TemporaryDirectory() as temp_dir:
            stdout = io.StringIO()
            stderr = io.StringIO()
            code = setup.main(
                [
                    "--repo-root",
                    temp_dir,
                    "--platform",
                    "windows",
                    "--non-interactive",
                    "--dry-run",
                ],
                environ={},
                stdout=stdout,
                stderr=stderr,
            )

            self.assertEqual(code, 0)
            self.assertIn("THIRD-PARTY-NOTICES.txt", stdout.getvalue())
            self.assertFalse((Path(temp_dir) / "ThirdParty").exists())

    def test_explicit_empty_environment_does_not_fall_back_to_process_environment(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            old_value = os.environ.get("NLS_ACCEPT_AUTODESK_FBX_EULA")
            os.environ["NLS_ACCEPT_AUTODESK_FBX_EULA"] = "1"
            try:
                stderr = io.StringIO()
                code = setup.main(
                    [
                        "--repo-root",
                        temp_dir,
                        "--platform",
                        "windows",
                        "--non-interactive",
                        "--dry-run",
                    ],
                    environ={},
                    stdout=io.StringIO(),
                    stderr=stderr,
                )
            finally:
                if old_value is None:
                    os.environ.pop("NLS_ACCEPT_AUTODESK_FBX_EULA", None)
                else:
                    os.environ["NLS_ACCEPT_AUTODESK_FBX_EULA"] = old_value

            # No interactive gate remains, so the outcome no longer depends on
            # an acceptance environment variable.
            self.assertEqual(code, 0)

    def test_non_interactive_env_acceptance_allows_dry_run_without_writes(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            stdout = io.StringIO()
            stderr = io.StringIO()
            code = setup.main(
                [
                    "--repo-root",
                    temp_dir,
                    "--platform",
                    "windows",
                    "--non-interactive",
                    "--dry-run",
                ],
                environ={"NLS_ACCEPT_AUTODESK_FBX_EULA": "1"},
                stdout=stdout,
                stderr=stderr,
            )

            self.assertEqual(code, 0, stderr.getvalue())
            self.assertIn("Dry run", stdout.getvalue())
            self.assertIn("No files were modified", stdout.getvalue())
            self.assertFalse((Path(temp_dir) / "ThirdParty").exists())

    def test_interactive_install_proceeds_without_a_prompt(self):
        """No prompt is issued; a declining input function cannot block the run."""
        with tempfile.TemporaryDirectory() as temp_dir:
            stdout = io.StringIO()
            stderr = io.StringIO()
            code = setup.main(
                [
                    "--repo-root",
                    temp_dir,
                    "--platform",
                    "windows",
                    "--dry-run",
                ],
                environ={},
                input_func=lambda _prompt: "no",
                stdout=stdout,
                stderr=stderr,
            )

            self.assertEqual(code, 0)
            self.assertFalse((Path(temp_dir) / "ThirdParty").exists())

    def test_valid_existing_sdk_root_is_idempotent(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            sdk_root = root / "ThirdParty" / "FBX" / "sdk" / "windows"
            write_valid_windows_sdk(sdk_root)

            stdout = io.StringIO()
            stderr = io.StringIO()
            code = setup.main(
                [
                    "--repo-root",
                    temp_dir,
                    "--platform",
                    "windows",
                    "--non-interactive",
                ],
                environ={"NLS_ACCEPT_AUTODESK_FBX_EULA": "1"},
                stdout=stdout,
                stderr=stderr,
            )

            self.assertEqual(code, 0, stderr.getvalue())
            self.assertIn("already valid", stdout.getvalue())
            self.assertFalse((root / "ThirdParty" / "FBX" / "packages").exists())

    def test_sdk_validation_reports_missing_header(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")

            with self.assertRaisesRegex(setup.SetupError, "include/fbxsdk.h"):
                setup.validate_sdk_root(Path(temp_dir), package)

    def test_sdk_root_rejects_symlinked_platform_directory(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            outside = root / "outside-sdk-target"
            outside.mkdir()
            sdk_parent = root / "ThirdParty" / "FBX" / "sdk"
            sdk_parent.mkdir(parents=True)
            symlink = sdk_parent / "windows"
            try:
                symlink.symlink_to(outside, target_is_directory=True)
            except (NotImplementedError, OSError) as exc:
                self.skipTest(f"Directory symlinks are unavailable on this host: {exc}")

            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")

            with self.assertRaisesRegex(setup.SetupError, "symbolic link"):
                setup.resolve_sdk_root(root, package)

    def test_sdk_root_rejects_symlinked_parent_directory(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            outside = root / "outside-sdk-parent"
            outside.mkdir()
            fbx_root = root / "ThirdParty" / "FBX"
            fbx_root.mkdir(parents=True)
            symlink = fbx_root / "sdk"
            try:
                symlink.symlink_to(outside, target_is_directory=True)
            except (NotImplementedError, OSError) as exc:
                self.skipTest(f"Directory symlinks are unavailable on this host: {exc}")

            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")

            with self.assertRaisesRegex(setup.SetupError, "symbolic link"):
                setup.resolve_sdk_root(root, package)

    def test_sdk_root_rejects_symlinked_third_party_directory(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            outside = root / "outside-third-party"
            outside.mkdir()
            symlink = root / "ThirdParty"
            try:
                symlink.symlink_to(outside, target_is_directory=True)
            except (NotImplementedError, OSError) as exc:
                self.skipTest(f"Directory symlinks are unavailable on this host: {exc}")

            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")

            with self.assertRaisesRegex(setup.SetupError, "symbolic link"):
                setup.resolve_sdk_root(root, package)

    def test_setup_stops_before_package_cache_when_third_party_is_symlinked(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            outside = root / "outside-third-party"
            outside.mkdir()
            symlink = root / "ThirdParty"
            try:
                symlink.symlink_to(outside, target_is_directory=True)
            except (NotImplementedError, OSError) as exc:
                self.skipTest(f"Directory symlinks are unavailable on this host: {exc}")

            calls = []
            original_prepare = setup.prepare_package

            def fake_prepare(_package, package_path, _stdout):
                calls.append(package_path)
                return package_path

            setup.prepare_package = fake_prepare
            try:
                stderr = io.StringIO()
                code = setup.main(
                    [
                        "--repo-root",
                        temp_dir,
                        "--platform",
                        "windows",
                        "--accept-autodesk-eula",
                    ],
                    environ={},
                    stdout=io.StringIO(),
                    stderr=stderr,
                )
            finally:
                setup.prepare_package = original_prepare

            self.assertEqual(code, 1)
            self.assertEqual(calls, [])
            self.assertIn("symbolic link", stderr.getvalue())

    def test_sdk_root_rejects_windows_reparse_point_parent(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            (root / "ThirdParty" / "FBX" / "sdk").mkdir(parents=True)
            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")
            original = setup._is_windows_reparse_point

            def fake_reparse_point(path):
                return path.name == "sdk"

            setup._is_windows_reparse_point = fake_reparse_point
            try:
                with self.assertRaisesRegex(setup.SetupError, "reparse point"):
                    setup.resolve_sdk_root(root, package)
            finally:
                setup._is_windows_reparse_point = original

    def test_sdk_root_rejects_mount_point_platform_directory(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            (root / "ThirdParty" / "FBX" / "sdk" / "windows").mkdir(parents=True)
            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")
            original = setup._is_mount_point

            def fake_mount_point(path):
                return path.name == "windows"

            setup._is_mount_point = fake_mount_point
            try:
                with self.assertRaisesRegex(setup.SetupError, "mount point"):
                    setup.resolve_sdk_root(root, package)
            finally:
                setup._is_mount_point = original

    def test_windows_sdk_validation_rejects_debug_only_layout(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            sdk_root = root / "ThirdParty" / "FBX" / "sdk" / "windows"
            (sdk_root / "include").mkdir(parents=True, exist_ok=True)
            (sdk_root / "include" / "fbxsdk.h").write_text("// sdk", encoding="utf-8")
            write_valid_version_header(sdk_root)
            (sdk_root / "lib" / "x64" / "debug").mkdir(parents=True, exist_ok=True)
            (sdk_root / "lib" / "x64" / "debug" / "libfbxsdk.lib").write_bytes(b"lib")
            (sdk_root / "lib" / "x64" / "debug" / "libfbxsdk.dll").write_bytes(b"dll")

            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")

            with self.assertRaisesRegex(setup.SetupError, "lib/x64/release/libfbxsdk.lib"):
                setup.validate_sdk_root(root, package)

    def test_windows_sdk_validation_accepts_x64_release_only_layout(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            write_valid_windows_sdk(root / "ThirdParty" / "FBX" / "sdk" / "windows")
            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows", "x64")

            validated = setup.validate_sdk_root(root, package)

            self.assertEqual(validated, root / "ThirdParty" / "FBX" / "sdk" / "windows")

    def test_windows_sdk_validation_rejects_arm64_release_layout_when_x64_requested(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            write_valid_windows_sdk(root / "ThirdParty" / "FBX" / "sdk" / "windows", "arm64")
            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows", "x64")

            with self.assertRaisesRegex(setup.SetupError, "lib/x64/release/libfbxsdk.lib"):
                setup.validate_sdk_root(root, package)

    def test_windows_sdk_validation_accepts_arm64_release_layout_when_arm64_requested(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            write_valid_windows_sdk(root / "ThirdParty" / "FBX" / "sdk" / "windows", "arm64")
            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows", "arm64")

            validated = setup.validate_sdk_root(root, package)

            self.assertEqual(validated, root / "ThirdParty" / "FBX" / "sdk" / "windows")

    def test_dry_run_reports_selected_windows_architecture(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            stdout = io.StringIO()
            stderr = io.StringIO()
            code = setup.main(
                [
                    "--repo-root",
                    temp_dir,
                    "--platform",
                    "windows",
                    "--arch",
                    "arm64",
                    "--accept-autodesk-eula",
                    "--dry-run",
                ],
                environ={},
                stdout=stdout,
                stderr=stderr,
            )

            self.assertEqual(code, 0, stderr.getvalue())
            self.assertIn("windows (arm64)", stdout.getvalue())

    def test_windows_architecture_option_accepts_common_uppercase_spelling(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            write_valid_windows_sdk(root / "ThirdParty" / "FBX" / "sdk" / "windows", "arm64")
            stdout = io.StringIO()
            stderr = io.StringIO()
            code = setup.main(
                [
                    "--repo-root",
                    temp_dir,
                    "--platform",
                    "windows",
                    "--arch",
                    "ARM64",
                    "--validate-only",
                ],
                environ={},
                stdout=stdout,
                stderr=stderr,
            )

            self.assertEqual(code, 0, stderr.getvalue())
            self.assertIn("SDK root", stdout.getvalue())
            self.assertIn(str(root / "ThirdParty" / "FBX" / "sdk" / "windows"), stdout.getvalue())

    def test_windows_architecture_option_is_rejected_for_non_windows_platforms(self):
        manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")

        with self.assertRaisesRegex(setup.SetupError, "--arch is only supported"):
            setup.resolve_package(manifest, "autodesk-fbx-sdk", "linux", "x64")

    def test_manifest_sdk_root_must_stay_under_bundled_fbx_sdk_root(self):
        manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
        manifest = json.loads(json.dumps(manifest))
        manifest["dependencies"]["autodesk-fbx-sdk"]["platforms"]["windows"]["sdkRoot"] = "../../escape"

        with self.assertRaisesRegex(setup.SetupError, "ThirdParty/FBX/sdk/windows"):
            setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")

    def test_manifest_url_must_use_official_autodesk_host(self):
        manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
        manifest = json.loads(json.dumps(manifest))
        manifest["dependencies"]["autodesk-fbx-sdk"]["platforms"]["windows"]["url"] = (
            "https://example.com/fbx202039_fbxsdk_vs2022_win.exe"
        )

        with self.assertRaisesRegex(setup.SetupError, "damassets.autodesk.net"):
            setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")

    def test_manifest_file_name_must_be_a_plain_package_name(self):
        manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
        manifest = json.loads(json.dumps(manifest))
        manifest["dependencies"]["autodesk-fbx-sdk"]["platforms"]["windows"]["fileName"] = "../fbx.exe"

        with self.assertRaisesRegex(setup.SetupError, "fileName"):
            setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")

    def test_manifest_installer_entry_must_be_relative_package_entry(self):
        manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
        manifest = json.loads(json.dumps(manifest))
        manifest["dependencies"]["autodesk-fbx-sdk"]["platforms"]["linux"]["installerEntry"] = "../../installer"

        with self.assertRaisesRegex(setup.SetupError, "installerEntry"):
            setup.resolve_package(manifest, "autodesk-fbx-sdk", "linux")

    def test_manifest_sha256_must_be_uppercase_hash(self):
        manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
        manifest = json.loads(json.dumps(manifest))
        manifest["dependencies"]["autodesk-fbx-sdk"]["platforms"]["windows"]["sha256"] = "not-a-hash"

        with self.assertRaisesRegex(setup.SetupError, "SHA256"):
            setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")

    def test_manifest_missing_required_field_reports_setup_error(self):
        manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
        manifest = json.loads(json.dumps(manifest))
        del manifest["dependencies"]["autodesk-fbx-sdk"]["platforms"]["windows"]["url"]

        with self.assertRaisesRegex(setup.SetupError, "url"):
            setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")

    def test_manifest_missing_validation_reports_setup_error(self):
        manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
        manifest = json.loads(json.dumps(manifest))
        del manifest["dependencies"]["autodesk-fbx-sdk"]["platforms"]["windows"]["validation"]

        with self.assertRaisesRegex(setup.SetupError, "validation"):
            setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")

    def test_hash_mismatch_reports_expected_and_actual(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            package = Path(temp_dir) / "package.bin"
            package.write_bytes(b"not the sdk")
            actual = hashlib.sha256(b"not the sdk").hexdigest().upper()

            with self.assertRaisesRegex(setup.SetupError, actual):
                setup.verify_package_hash(package, "0" * 64)

    def test_downloaded_package_hash_mismatch_removes_bad_cache_file(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            package_path = root / "ThirdParty" / "FBX" / "packages" / "fbx202039_fbxsdk_vs2022_win.exe"
            stdout = io.StringIO()

            def fake_download(_package, destination, _stdout):
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.write_bytes(b"bad package")

            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")

            with self.assertRaisesRegex(setup.SetupError, "Package hash mismatch"):
                setup.prepare_package(package, package_path, stdout, fake_download)

            self.assertFalse(package_path.exists())

    def test_download_package_uses_unique_temporary_files(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")
            destination = Path(temp_dir) / package.file_name
            opened_paths = []
            original_urlopen = setup.urllib.request.urlopen
            original_copyfileobj = setup.shutil.copyfileobj

            class Response:
                def __enter__(self):
                    return io.BytesIO(b"payload")

                def __exit__(self, _exc_type, _exc, _tb):
                    return False

            def fake_urlopen(_url, timeout, context=None):
                return Response()

            def fake_copyfileobj(response, output):
                opened_paths.append(Path(output.name))
                output.write(response.read())

            setup.urllib.request.urlopen = fake_urlopen
            setup.shutil.copyfileobj = fake_copyfileobj
            try:
                setup.download_package(package, destination, io.StringIO())
                destination.unlink()
                setup.download_package(package, destination, io.StringIO())
            finally:
                setup.urllib.request.urlopen = original_urlopen
                setup.shutil.copyfileobj = original_copyfileobj

            self.assertEqual(len(opened_paths), 2)
            self.assertNotEqual(opened_paths[0], opened_paths[1])
            self.assertTrue(all(path.parent == destination.parent for path in opened_paths))
            self.assertTrue(all(not path.exists() for path in opened_paths))

    def test_download_package_retries_transient_network_failure(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")
            destination = Path(temp_dir) / package.file_name
            calls = []
            original_urlopen = setup.urllib.request.urlopen

            class Response:
                def __enter__(self):
                    return io.BytesIO(b"payload")

                def __exit__(self, _exc_type, _exc, _tb):
                    return False

            def fake_urlopen(_url, timeout, context=None):
                calls.append(timeout)
                if len(calls) == 1:
                    raise TimeoutError("temporary timeout")
                return Response()

            setup.urllib.request.urlopen = fake_urlopen
            try:
                setup.download_package(package, destination, io.StringIO())
            finally:
                setup.urllib.request.urlopen = original_urlopen

            self.assertEqual(calls, [setup.DOWNLOAD_TIMEOUT_SECONDS, setup.DOWNLOAD_TIMEOUT_SECONDS])
            self.assertEqual(destination.read_bytes(), b"payload")
            self.assertEqual(list(destination.parent.glob("*.download")), [])

    def test_tar_extraction_rejects_path_traversal(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            tar_path = Path(temp_dir) / "unsafe.tar"
            with tarfile.open(tar_path, "w") as archive:
                info = tarfile.TarInfo("../../evil.txt")
                info.size = 0
                archive.addfile(info)

            with tarfile.open(tar_path, "r") as archive:
                with self.assertRaisesRegex(setup.SetupError, "unsafe archive member"):
                    setup.safe_extract_tar(archive, Path(temp_dir) / "out")

    def test_source_tar_extraction_handles_extended_windows_paths(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            package = setup.SourcePackage(
                dependency_id="fixture",
                dependency_name="Fixture",
                version="1.0",
                url="https://example.invalid/fixture.tar",
                file_name="fixture.tar",
                sha256="0" * 64,
                strip_prefix="fixture",
                subdir=None,
                cache_dir=Path("ThirdParty") / ".cache" / "fixture" / "1.0",
            )
            archive_path = root / package.file_name
            nested_directory = "/".join(
                f"part-{index:02d}-{'x' * 40}" for index in range(6)
            )
            member_name = f"fixture/{nested_directory}/manifest.txt"
            payload = b"long path extraction"
            with tarfile.open(archive_path, "w") as archive:
                info = tarfile.TarInfo(member_name)
                info.size = len(payload)
                archive.addfile(info, io.BytesIO(payload))

            setup._extract_source(package, root, archive_path, io.StringIO())

            extracted = root / package.cache_dir / "src" / nested_directory.replace("/", os.sep) / "manifest.txt"
            self.assertEqual(extracted.read_bytes(), payload)

    def test_tar_extraction_rejects_links(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            tar_path = Path(temp_dir) / "link.tar"
            with tarfile.open(tar_path, "w") as archive:
                info = tarfile.TarInfo("link")
                info.type = tarfile.SYMTYPE
                info.linkname = "/tmp/outside"
                archive.addfile(info)

            with tarfile.open(tar_path, "r") as archive:
                with self.assertRaisesRegex(setup.SetupError, "unsafe archive member type"):
                    setup.safe_extract_tar(archive, Path(temp_dir) / "out")

    def test_macos_package_does_not_fallback_to_unchecked_payload_tar(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            temp = Path(temp_dir)
            package_path = temp / "fbx202039_fbxsdk_clang_mac.pkg.tgz"
            pkg_name = "fbx202039_fbxsdk_clang_macos.pkg"
            with tarfile.open(package_path, "w:gz") as archive:
                info = tarfile.TarInfo(pkg_name)
                info.size = 0
                archive.addfile(info)

            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "macos")
            calls = []
            original_run = setup.subprocess.run

            def fake_run(command, *args, **kwargs):
                calls.append(command)
                raise subprocess.CalledProcessError(1, command)

            setup.subprocess.run = fake_run
            try:
                with self.assertRaisesRegex(setup.SetupError, "pkgutil --expand-full"):
                    setup.install_package(package, package_path, temp, io.StringIO())
            finally:
                setup.subprocess.run = original_run

            self.assertEqual(len(calls), 1)

    def test_windows_install_reports_elevation_requirement(self):
        """A self-elevating installer must fail with actionable guidance.

        Autodesk's and LunarG's installers refuse to start from an unelevated
        process, and Windows surfaces that as OSError/winerror 740 rather than an
        exit code. Without this branch the user only sees "failed to run the
        installer" and has no idea an elevated shell is what is missing.
        """
        with tempfile.TemporaryDirectory() as temp_dir:
            temp = Path(temp_dir)
            package_path = temp / "fbx202039_fbxsdk_vs2022_win.exe"
            package_path.write_bytes(b"stub")

            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "windows")

            original_run = setup.subprocess.run

            def fake_run(command, *args, **kwargs):
                error = OSError("requires elevation")
                error.winerror = setup.ERROR_ELEVATION_REQUIRED
                raise error

            setup.subprocess.run = fake_run
            try:
                with self.assertRaises(setup.SetupError) as raised:
                    setup._install_windows(
                        package, package_path, temp / "sdk" / "windows", io.StringIO())
            finally:
                setup.subprocess.run = original_run

            message = str(raised.exception)
            self.assertIn("administrator", message)
            self.assertIn("/S", message)
            self.assertIn(str(package_path), message)

    def test_linux_install_dispatch_invokes_installer_with_timeout(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            temp = Path(temp_dir)
            package_path = temp / "fbx202039_fbxsdk_gcc_linux.tar.gz"
            installer_name = "fbx202039_fbxsdk_linux"
            with tarfile.open(package_path, "w:gz") as archive:
                data = b"#!/bin/sh\n"
                info = tarfile.TarInfo(installer_name)
                info.size = len(data)
                archive.addfile(info, io.BytesIO(data))

            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "linux")
            calls = []
            original_run = setup.subprocess.run

            def fake_run(command, *args, **kwargs):
                calls.append((command, kwargs))
                write_valid_linux_sdk(temp / "ThirdParty" / "FBX" / "sdk" / "linux")
                return subprocess.CompletedProcess(command, 0)

            setup.subprocess.run = fake_run
            try:
                setup.install_package(package, package_path, temp, io.StringIO())
            finally:
                setup.subprocess.run = original_run

            self.assertEqual(len(calls), 1)
            self.assertEqual(calls[0][1]["timeout"], setup.INSTALLER_TIMEOUT_SECONDS)

    def test_macos_install_copies_expanded_sdk_and_uses_timeout(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            temp = Path(temp_dir)
            package_path = temp / "fbx202039_fbxsdk_clang_mac.pkg.tgz"
            pkg_name = "fbx202039_fbxsdk_clang_macos.pkg"
            with tarfile.open(package_path, "w:gz") as archive:
                info = tarfile.TarInfo(pkg_name)
                info.size = 0
                archive.addfile(info)

            manifest = setup.load_manifest(REPO_ROOT / "ThirdParty" / "dependencies.json")
            package = setup.resolve_package(manifest, "autodesk-fbx-sdk", "macos")
            calls = []
            original_run = setup.subprocess.run

            def fake_run(command, *args, **kwargs):
                calls.append((command, kwargs))
                expanded = Path(command[-1])
                write_valid_macos_sdk(expanded / "sdk-root")
                return subprocess.CompletedProcess(command, 0)

            setup.subprocess.run = fake_run
            try:
                setup.install_package(package, package_path, temp, io.StringIO())
            finally:
                setup.subprocess.run = original_run

            self.assertEqual(len(calls), 1)
            self.assertEqual(calls[0][1]["timeout"], setup.INSTALLER_TIMEOUT_SECONDS)
            setup.validate_sdk_root(temp, package)

    def test_docs_and_manifest_mention_supported_platforms(self):
        readme = (REPO_ROOT / "ThirdParty" / "FBX" / "README.md").read_text(encoding="utf-8")
        manifest = json.loads((REPO_ROOT / "ThirdParty" / "dependencies.json").read_text(encoding="utf-8"))

        for platform in ("windows", "linux", "macos"):
            with self.subTest(platform=platform):
                self.assertIn(platform, readme.lower())
                self.assertIn(platform, manifest["dependencies"]["autodesk-fbx-sdk"]["platforms"])

    def test_fbx_readme_package_table_matches_manifest_urls_and_hashes(self):
        readme = (REPO_ROOT / "ThirdParty" / "FBX" / "README.md").read_text(encoding="utf-8")
        manifest = json.loads((REPO_ROOT / "ThirdParty" / "dependencies.json").read_text(encoding="utf-8"))
        platforms = manifest["dependencies"]["autodesk-fbx-sdk"]["platforms"]

        for data in platforms.values():
            with self.subTest(package=data["fileName"]):
                self.assertIn(data["url"], readme)
                self.assertIn(f"`packages/{data['fileName']}`", readme)
                self.assertIn(data["sha256"], readme)

    def test_cmake_missing_sdk_guidance_mentions_setup_dependencies(self):
        cmake = (REPO_ROOT / "ThirdParty" / "CMakeLists.txt").read_text(encoding="utf-8")

        self.assertIn("SetupDependencies", cmake)
        self.assertIn("ThirdParty/FBX/sdk/<platform>", cmake)

    def test_cmake_strict_require_failure_mentions_setup_dependencies(self):
        cmake = (REPO_ROOT / "ThirdParty" / "CMakeLists.txt").read_text(encoding="utf-8")
        strict_start = cmake.index("if(NLS_REQUIRE_BUNDLED_FBX_SDK)")
        strict_end = cmake.index("endif()", strict_start)
        strict_block = cmake[strict_start:strict_end]

        self.assertIn("Run SetupDependencies", cmake)
        self.assertIn("FATAL_ERROR", strict_block)
        self.assertIn("_fbx_setup_guidance", strict_block)

    def test_cmake_debug_runtime_falls_back_to_release_runtime(self):
        # The fallback moved with the rest of the FBX path resolution into the
        # build glue script, so assert it where it now lives.
        cmake = (REPO_ROOT / "ThirdParty" / "cmake" / "fbx.cmake").read_text(encoding="utf-8")

        self.assertIn('if(NOT EXISTS "${_nls_fbx_debug_runtime_library}")', cmake)
        self.assertIn('set(_nls_fbx_debug_runtime_library "${_nls_fbx_runtime_library}")', cmake)

    def test_posix_wrapper_uses_portable_dirname_invocation(self):
        wrapper = (REPO_ROOT / "SetupDependencies.sh").read_text(encoding="utf-8")

        self.assertNotIn("dirname --", wrapper)
        self.assertNotIn("cd --", wrapper)
        self.assertIn('dirname "$0"', wrapper)

    def test_windows_wrapper_quotes_script_dir_assignment(self):
        wrapper = (REPO_ROOT / "SetupDependencies.bat").read_text(encoding="utf-8")

        self.assertIn('set "SCRIPT_DIR=%~dp0"', wrapper)
        self.assertNotIn("set SCRIPT_DIR=%~dp0", wrapper)


if __name__ == "__main__":
    unittest.main()
