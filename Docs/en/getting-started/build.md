# Environment and Build

This page walks through building Nullus from scratch: dependencies, the three platform entry points, common failures, and where build artifacts land.

## Prerequisites

| Dependency | Requirement | Notes |
| --- | --- | --- |
| Git | Any recent version | Used to fetch the repository and version information; submodules are no longer involved |
| CMake | 3.22 or newer | Minimum required by the project and Box2D 3.2.0 |
| C++ compiler | C++20 capable | MSVC (VS 2022) on Windows, GCC/Clang on Linux, Xcode toolchain on macOS |
| Python | 3.8 or newer | Used by the dependency setup scripts |
| .NET SDK | 8.0.408 | Pinned by `global.json`; when missing, CMake downloads it into the repository instead of touching the system `PATH` |
| Vulkan SDK | 1.4.341 or compatible | Needed only for the Vulkan backend or Linux/WSL validation |

## Getting the source

```bash
git clone https://github.com/NullusEngine/Nullus.git
cd Nullus
```

The repository carries no third-party sources and no git submodules. Every dependency is described by `ThirdParty/dependencies.json`; on the first configure CMake downloads each `(url, sha256)` archive into `ThirdParty/.cache/` and performs no network access afterwards. The shared downloader does not verify TLS certificates; it verifies each package against the digest pinned in the manifest before use. For an offline build with a cold cache, configure with `-DNLS_THIRD_PARTY_AUTO_DOWNLOAD=OFF` so the missing archive fails the configure instead of degrading silently.

## Preparing dependencies

Windows:

```powershell
.\SetupDependencies.bat
```

Linux / macOS:

```bash
./SetupDependencies.sh
```

The scripts prepare third-party content inside the repository working tree and do not require elevated system permissions. The .NET SDK follows the same repository-local policy.

To enable Autodesk FBX import, prepare the FBX SDK with `SetupDependencies` and configure with `-DNLS_ENABLE_AUTODESK_FBX_SDK=ON`. Add `-DNLS_REQUIRE_BUNDLED_FBX_SDK=ON` to make a missing SDK a configuration error. See [the FBX SDK setup guide](../../../ThirdParty/FBX/README.md) for the bundled layout and license requirements.

## Building

### Windows

To build the editor and launcher, open a regular PowerShell session at the repository root.

```powershell
$env:NLS_BUILD_TARGETS = "Editor Launcher"
.\build_windows.bat Debug x64
```

The script loads MSVC in its own process and uses Ninja Multi-Config by default. Install Desktop development with C++ and C++ CMake tools for Windows in VS 2022, or use a VS developer prompt for the target architecture with `cl`, `cmake` and `ninja` available. The first build configures the project. Later builds reuse the cache. Omitting both arguments selects Debug and x64. Run `Remove-Item Env:NLS_BUILD_TARGETS` to clear the selection above and build all default targets.

Debug and Release share `Build-ninja` on x64. Run `.\build_windows.bat Release` to switch configurations. ARM64 requires the matching MSVC tools and uses `Build-ninja-arm64`. The default limit is 24 concurrent tasks. Set `$env:NLS_BUILD_JOBS = "8"` to reduce memory usage. See [Build options](../reference/build-options.md) for other settings.

To use CMake directly, run the same preset in a VS 2022 x64 developer prompt.

```powershell
cmake --preset windows-ninja
cmake --build --preset windows-ninja --config Release --target Editor
```

The Windows x64 Ninja preset precompiles frequently used editor asset headers. For an existing build directory, run `cmake --preset windows-ninja` once in a VS developer prompt to apply the setting. Switching rebuilds the files that use this precompiled header. Subsequent source edits require less parsing, but edits to `AssetDatabase.h` or its dependencies trigger wider rebuilds. If you frequently edit these headers or have limited memory, run `cmake --preset windows-ninja -DNLS_ENABLE_EDITOR_ASSET_PCH=OFF` to keep only the base precompiled header.

#### Visual Studio solution

To generate `build/Nullus.sln`, select the VS 2022 x64 preset explicitly. It enables parallel reflection generation and MSVC `/MP8`, with up to three concurrent projects in the command-line build. Build with VS and Ninja one at a time because the separate build trees share generated reflection files and application outputs.

```powershell
cmake --preset windows-parallel
cmake --build --preset windows-parallel --config Release --target Editor
```

### Linux

```bash
./build_linux.sh debug
./build_linux.sh release ninja
```

The script creates `build/linux`, prefers `gcc`/`g++` when `CC`/`CXX` are unset, and exports `compile_commands.json`.

Repeated calls with the same configuration reuse the existing CMake cache. Switching Debug/Release or `NLS_CMAKE_OPTIONS` triggers a configure. Use a separate build directory to switch generators. Changes to CMake files are still detected automatically by the generator.

### macOS

```bash
./build_macos.sh debug
./App/MacOS_Debug_Shared/Launcher
```

The script builds `Editor`, `Launcher`, and `Game` by default. Create or open a project in Launcher, or run `./App/MacOS_Debug_Shared/Editor /path/to/MyProject.nullus` directly. For a shared build with the `release` configuration, the executables are in `App/MacOS_Release_Shared/`.

The script prefers Ninja Multi-Config and uses Xcode when Ninja is unavailable. The default build directory is `build/macos`. Set `NLS_BUILD_DIR` to a separate directory when switching generators. To select targets, use `NLS_BUILD_TARGETS`, for example `NLS_BUILD_DIR=Build-macos-ninja NLS_BUILD_TARGETS="Editor Launcher" ./build_macos.sh debug`.

macOS builds default to the Metal backend. Metal is not supported on non-Apple platforms and cannot be reached through a null-device fallback.

Before opening a project for the first time, make sure the editor can find a native macOS `dxc`. Put it on `PATH` or set `DXC_PATH` to the full executable path before launching the editor. The editor imports the built-in shaders before showing the interactive Cocoa window.

If the project has neither a startup scene nor a previously opened scene, the editor creates an unsaved default scene. In the default layout, **Hierarchy** lists the camera, lights and skybox. **Scene View** shows the sky, grid and camera icon. When you close the window, the editor asks whether to save the scene.

When building with the macOS 26 SDK or later, also install Xcode Command Line Tools that provide `MacOSX15.sdk`. MetaParser uses libclang 18, which cannot parse some libc++ builtins in newer SDKs. For reflection generation, CMake looks for `MacOSX15.sdk` alongside the active SDK and then in `/Library/Developer/CommandLineTools/SDKs/`. Native compilation continues to use the selected SDK.

Repeated calls reuse the existing CMake cache. Changing `NLS_CMAKE_OPTIONS` triggers a configure, and changes to CMake files are still detected automatically by the generator.

### WSL and Vulkan

```bash
./build_wsl_vulkan.sh --install-deps
./build_wsl_vulkan.sh --run-editor
```

This uses the `build/wsl-vulkan` directory. `--install-deps` installs the Vulkan/GLFW/Ninja prerequisites, and `--run-editor` starts a Debug editor smoke run after both configurations build.

Debug and Release use separate build directories and reuse matching caches on later runs. Changes to CMake files are still detected automatically by the generator. Set `NLS_FORCE_CMAKE_CONFIGURE=1` to force configuration.

## Build targets

| Target | Purpose |
| --- | --- |
| `Editor` | The editor |
| `Game` | The game runtime |
| `Launcher` | Project launcher |
| `NullusBuild` | Headless packaging CLI and shared build pipeline |
| `NullusRegressionTests` | Build all regular CTest executables with `NLS_BUILD_TESTS=ON`. Run `ctest --test-dir Build-tests -C Debug -j 4 -LE performance --output-on-failure --no-tests=error` in the configured build tree. |
| `NullusUnitTests` | Behavior tests (needs `NLS_BUILD_TESTS=ON`) |
| `NullusGpuTests` | Consolidated GPU tests (needs `NLS_BUILD_TESTS=ON`) |
| `NullusBuildTests` / `NullusPropertyControlsTests` | Packaging and UI dependency boundary tests |
| `NullusPerformanceTests` | Performance and stress tests (needs `NLS_BUILD_PERFORMANCE_TESTS=ON`) |
| `ReflectionTest` | Reflection smoke tool |

Executables are deployed under `App/`, for example `App/Win64_Debug_Runtime_Shared/Editor.exe` and `App/Win64_Release_Runtime_Shared/Editor.exe` on Windows. Debugger launch profiles rely on that layout; see [Script Debugging and Hot Reload](../scripting/debugging.md).

## Packaging a player

Build the headless packaging tool, then run a profile from the project:

```powershell
cmake --build build --config RelWithDebInfo --target Game NullusBuild
build/bin/RelWithDebInfo/NullusBuild.exe build `
  --project TestProject/TestProject.nullus `
  --profile windows-shipping `
  --player App/Win64_RelWithDebInfo_Runtime_Shared `
  --output Dist `
  --validate-launch
```

The pipeline reads the project's `BuildProfiles.json`, bakes target-platform content with `NLS_Cook` (textures, ShaderLab passes, materials, models and UI), stages the player, writes `base.npak`, validates it and runs the packaged self-test. C# projects are compiled from `Assets/**/*.cs` into a project-specific `GameScripts.dll`; the prebuilt template assembly is never reused. `--player` points at a directory containing `Game.exe` and its runtime DLLs (the `Game` target's `App/Win64_<Config>_Runtime_Shared` output). See [Player Packaging and Distribution](../platform-build/packaging.md) for profiles, `maxTextureSize`, package layout and known limitations.

### Linux and macOS packages

Add a profile whose target uses `platform: "linux"`, `architecture: "x64"` and `graphicsBackend: "vulkan"` (or `platform: "macos"`, `architecture: "arm64"`, `graphicsBackend: "metal"`). The player template must contain `Game`, its shared libraries, `Assets/` and optional `Scripts/`/`Runtime/dotnet/` payloads:

```bash
NullusBuild build --project MyGame.nullus --profile linux-shipping \
  --player App/Linux_Release_Shared --output Dist --validate-launch
```

Linux packages can be assembled from Windows; the packaged self-test is skipped on a non-Linux host with an explicit `build-launch-cross-host` warning. Linux ELF `RPATH`/`RUNPATH` is rewritten to `$ORIGIN`, and ZIP entries carry Unix executable modes. macOS packaging requires a macOS host, a `.app` (or raw `Game`) template, and currently reports unsigned output; Developer ID signing and notarization are not implemented yet. The Unix adapter currently emits ZIP or directory output only. See [Player Packaging and Distribution](../platform-build/packaging.md) for the current Linux template limitation and mobile status.

## Build options

Common switches (full list in [Build Options](../reference/build-options.md)):

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DNLS_BUILD_TESTS=ON `
  -DNLS_ENABLE_TRACY=ON
```

Enabled by default: `NLS_ENABLE_PROFILING`, `NLS_ENABLE_CSHARP_SCRIPTING`, `NLS_ENABLE_LUA_SCRIPTING`, `NLS_ENABLE_GAME_UI`, `NLS_ENABLE_PCH`, and `NLS_USE_SHARED_LIBRARY`. Disabled by default: `NLS_BUILD_TESTS`, `NLS_BUILD_PERFORMANCE_TESTS`, `NLS_ENABLE_TRACY`, `NLS_ENABLE_TIMELINE_PROFILER`, and `NLS_ENABLE_CXX_MODULES`.

## Troubleshooting

### `MSB6001`: duplicated `Path` / `PATH`

When both `Path` and `PATH` exist in the host environment, MSBuild refuses to start. Use the wrapper that cleans only the build subprocess:

```powershell
.\Tools\BuildCleanEnvironment.cmd cmake --build build --config Debug --target Editor
```

It does not modify user environment variables.

### Out of memory or PDB contention

Lower the parallelism:

```bat
set NLS_BUILD_JOBS=8
build_windows.bat Debug x64
```

### Diagnosing header coupling or macro leakage

Reconfigure with precompiled headers disabled:

```powershell
cmake -S . -B build-no-pch -G "Visual Studio 17 2022" -A x64 -DNLS_ENABLE_PCH=OFF
```

### Only verifying the reflection pipeline

Build and run the lightweight tool:

```powershell
cmake --build build --config Debug --target ReflectionTest
```

## Next steps

- [Your First Project](first-project.md) uses the editor you just built.
- [Build Options](../reference/build-options.md) lists every CMake switch.
- [Debugging and Testing](../quality/debugging.md) covers behavior and performance test runs.
