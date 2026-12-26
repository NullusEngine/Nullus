# 环境准备与构建

本页给出从零构建 Nullus 的完整步骤，包括依赖准备、三平台构建入口、常见失败处理，以及构建产物的位置。

## 前置条件

| 依赖 | 要求 | 说明 |
| --- | --- | --- |
| Git | 任意近期版本 | 用于获取仓库与版本信息；不再需要拉取子模块 |
| CMake | 3.22 及以上 | 工程及 Box2D 3.2.0 声明的最低版本 |
| C++ 编译器 | 支持 C++20 | Windows 用 MSVC（VS 2022），Linux 用 GCC/Clang，macOS 用 Xcode 工具链 |
| Python | 3.8 及以上 | 供 `SetupDependencies` 脚本使用 |
| .NET SDK | 8.0.408 | 由 `global.json` 固定；缺失时 CMake 会下载到仓库内，不修改系统 `PATH` |
| Vulkan SDK | 1.4.341 或兼容版本 | 仅在构建 Vulkan 后端或跑 Linux/WSL 验证时需要 |

## 获取代码

```bash
git clone https://github.com/NullusEngine/Nullus.git
cd Nullus
```

仓库不再携带任何第三方库源码，也没有 git 子模块。全部依赖由 `ThirdParty/dependencies.json` 描述，CMake 在首次配置时按 `(url, sha256)` 下载到 `ThirdParty/.cache/`，之后不再联网。统一下载器不验证 TLS 证书，但会在使用前按清单中的固定摘要校验每个依赖包。缓存缺失且需要离线构建时，用 `-DNLS_THIRD_PARTY_AUTO_DOWNLOAD=OFF` 让配置明确失败，而不是静默降级。

## 准备依赖

Windows：

```powershell
.\SetupDependencies.bat
```

Linux / macOS：

```bash
./SetupDependencies.sh
```

依赖脚本会把第三方内容准备到仓库内的工作目录，不需要提升系统权限。`.NET SDK` 采用同样的仓库内策略。

如需启用 Autodesk FBX 导入，先通过 `SetupDependencies` 准备 FBX SDK，再使用 `-DNLS_ENABLE_AUTODESK_FBX_SDK=ON` 配置工程。加上 `-DNLS_REQUIRE_BUNDLED_FBX_SDK=ON` 可在 SDK 缺失时让配置明确失败。仓库内目录和许可要求见 [FBX SDK 准备说明](../../../ThirdParty/FBX/README.md)。

## 构建

### Windows

在仓库根目录的普通 PowerShell 中运行以下命令即可构建编辑器和启动器。

```powershell
$env:NLS_BUILD_TARGETS = "Editor Launcher"
.\build_windows.bat Debug x64
```

脚本在子进程中加载 MSVC 环境，默认使用 Ninja Multi-Config。安装 VS 2022 的“使用 C++ 的桌面开发”和“用于 Windows 的 C++ CMake 工具”，或在已配置 `cl`、`cmake` 和 `ninja` 的对应架构 VS 开发者终端中运行。首次构建自动配置，后续构建复用缓存。省略参数时使用 Debug 和 x64。用 `Remove-Item Env:NLS_BUILD_TARGETS` 清除上例的目标限制，恢复构建全部默认目标。

x64 的 Debug 和 Release 共用 `Build-ninja`，切换配置时只需执行 `.\build_windows.bat Release`。ARM64 需要对应的 MSVC 工具，使用独立目录 `Build-ninja-arm64`。默认最多同时执行 24 个任务，设置 `$env:NLS_BUILD_JOBS = "8"` 可减少内存占用。其他参数见[构建选项](../reference/build-options.md)。

如需直接调用 CMake，可在 VS 2022 x64 开发者终端中使用同一个预设。

```powershell
cmake --preset windows-ninja
cmake --build --preset windows-ninja --config Release --target Editor
```

Windows x64 的 Ninja 预设会预编译编辑器常用的资产头文件。已有构建目录可在 VS 开发者终端中运行一次 `cmake --preset windows-ninja` 应用此设置。首次切换会重编使用该预编译头的文件。之后修改普通源文件时可减少重复解析，但修改 `AssetDatabase.h` 或其依赖会扩大重编范围。频繁修改这些头文件或内存紧张时，可用 `cmake --preset windows-ninja -DNLS_ENABLE_EDITOR_ASSET_PCH=OFF` 关闭此项，保留基础预编译头。

#### Visual Studio 解决方案

需要 `build/Nullus.sln` 时，显式选择 VS 2022 x64 预设。此预设启用并行反射生成和 MSVC `/MP8`，命令行同时调度最多 3 个项目。VS 和 Ninja 的构建目录各自独立，但会共享反射文件和应用输出，请依次构建。

```powershell
cmake --preset windows-parallel
cmake --build --preset windows-parallel --config Release --target Editor
```

### Linux

```bash
./build_linux.sh debug
./build_linux.sh release ninja
```

脚本会创建 `build/linux`，在未显式设置 `CC`/`CXX` 时优先使用 `gcc`/`g++`，并导出 `compile_commands.json`。

重复运行相同配置时会复用现有 CMake 缓存；切换 Debug/Release 或 `NLS_CMAKE_OPTIONS` 后会重新配置。更换生成器需要使用单独的构建目录。CMake 文件变更仍由生成器自动检测。

### macOS

```bash
./build_macos.sh debug
./App/MacOS_Debug_Shared/Launcher
```

脚本默认构建 `Editor`、`Launcher` 和 `Game`。在启动器中创建或打开项目，也可以直接运行 `./App/MacOS_Debug_Shared/Editor /path/to/MyProject.nullus`。使用 `release` 配置时，共享库构建的程序位于 `App/MacOS_Release_Shared/`。

脚本优先使用 Ninja Multi-Config，未找到 Ninja 时使用 Xcode。默认构建目录是 `build/macos`。切换生成器时，请用 `NLS_BUILD_DIR` 指定独立目录。可以用 `NLS_BUILD_TARGETS` 选择目标，例如 `NLS_BUILD_DIR=Build-macos-ninja NLS_BUILD_TARGETS="Editor Launcher" ./build_macos.sh debug`。

macOS 构建默认选择 Metal 后端。Metal 在非 Apple 平台上不受支持，不能通过空设备回退路径启用。

首次打开项目前，请确保编辑器能找到 macOS 版 `dxc`。可以将它放在 `PATH` 中，或在启动编辑器前把 `DXC_PATH` 设为可执行文件的完整路径。编辑器会先导入内置着色器，再显示可交互的 Cocoa 窗口。

未设置启动场景且没有上次打开的场景时，编辑器会创建一个未保存的默认场景。在默认布局中，**Hierarchy** 列出相机、光源和天空盒，**Scene View** 显示天空、网格和相机图标。关闭窗口时可选择是否保存场景。

使用 macOS 26 或更新的 SDK 时，请同时安装提供 `MacOSX15.sdk` 的 Xcode Command Line Tools。反射工具 MetaParser 使用 libclang 18，无法解析新版 SDK 中的部分 libc++ 内建函数。CMake 会依次在当前 SDK 的同级目录和 `/Library/Developer/CommandLineTools/SDKs/` 中查找 `MacOSX15.sdk`，仅供反射生成使用。原生编译继续使用所选的 SDK。

重复运行时会复用现有 CMake 缓存；更改 `NLS_CMAKE_OPTIONS` 后会重新配置。CMake 文件变更仍由生成器自动检测。

### WSL + Vulkan

```bash
./build_wsl_vulkan.sh --install-deps
./build_wsl_vulkan.sh --run-editor
```

脚本使用 `build/wsl-vulkan` 目录，`--install-deps` 安装 Vulkan/GLFW/Ninja 依赖，`--run-editor` 在两种配置构建完成后启动 Debug 编辑器冒烟。

Debug 和 Release 使用各自的构建目录，后续运行会复用匹配的缓存；CMake 文件变更仍由生成器自动检测。需要强制重新配置时设置 `NLS_FORCE_CMAKE_CONFIGURE=1`。

## 构建目标

| 目标 | 作用 |
| --- | --- |
| `Editor` | 编辑器 |
| `Game` | 游戏运行时 |
| `Launcher` | 项目启动器 |
| `NullusBuild` | 无界面打包命令行与共享构建流水线 |
| `NullusRegressionTests` | 启用 `NLS_BUILD_TESTS=ON` 后构建全部常规 CTest 程序。以 `Build-tests` 为构建目录时运行 `ctest --test-dir Build-tests -C Debug -j 4 -LE performance --output-on-failure --no-tests=error`。 |
| `NullusUnitTests` | 行为测试（需要 `NLS_BUILD_TESTS=ON`） |
| `NullusGpuTests` | 集中的 GPU 测试（需要 `NLS_BUILD_TESTS=ON`） |
| `NullusBuildTests` / `NullusPropertyControlsTests` | 打包与 UI 依赖边界测试 |
| `NullusPerformanceTests` | 性能与压力测试（需要 `NLS_BUILD_PERFORMANCE_TESTS=ON`） |
| `ReflectionTest` | 反射冒烟工具 |

构建产物按配置部署到 `App/` 下，例如 Windows 的 `App/Win64_Debug_Runtime_Shared/Editor.exe`、`App/Win64_Release_Runtime_Shared/Editor.exe`。选择调试器启动配置时要以这个目录结构为准，见[脚本调试与热重载](../scripting/debugging.md)。

## 打包 Player

先构建无界面打包工具，再通过项目 profile 出包：

```powershell
cmake --build build --config RelWithDebInfo --target Game NullusBuild
build/bin/RelWithDebInfo/NullusBuild.exe build `
  --project TestProject/TestProject.nullus `
  --profile windows-shipping `
  --player App/Win64_RelWithDebInfo_Runtime_Shared `
  --output Dist `
  --validate-launch
```

流水线读取项目的 `BuildProfiles.json`，用 `NLS_Cook` 烘焙目标平台内容（纹理、ShaderLab pass、材质、模型和 UI），组装 Player、写出 `base.npak`，校验后再运行成品自检。C# 项目会从 `Assets/**/*.cs` 编译项目专用 `GameScripts.dll`，不会复用 Player 模板中的样本程序集。`--player` 指向包含 `Game.exe` 与运行时 DLL 的目录（即 `Game` 目标的 `App/Win64_<Config>_Runtime_Shared` 输出）。profile、`maxTextureSize`、包布局与已知限制见[Player 打包与分发](../platform-build/packaging.md)。

### Linux 与 macOS 成品

为 Linux 添加 `platform: "linux"`、`architecture: "x64"`、`graphicsBackend: "vulkan"` 的 profile；macOS 使用 `platform: "macos"`、`architecture: "arm64"`、`graphicsBackend: "metal"`。Player 模板目录需要包含 `Game`、共享库、`Assets/`，以及可选的 `Scripts/` 和 `Runtime/dotnet/`：

```bash
NullusBuild build --project MyGame.nullus --profile linux-shipping \
  --player App/Linux_Release_Shared --output Dist --validate-launch
```

Linux 成品可以在 Windows 主机上交叉组装；非 Linux 宿主会跳过成品自检，并记录 `build-launch-cross-host` 警告。适配器会把 ELF 的 `RPATH`/`RUNPATH` 重写为 `$ORIGIN`，并在 ZIP 中保留 Unix 可执行模式。macOS 打包要求 macOS 主机与 `.app`（或根目录 `Game`）模板；当前输出明确标记为未签名，Developer ID 与公证尚未接入。Unix 适配器目前只支持 ZIP 或目录输出。Linux 模板现状与移动平台缺口见[Player 打包与分发](../platform-build/packaging.md)。

## 构建选项

常用开关（完整清单见[构建选项](../reference/build-options.md)）：

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DNLS_BUILD_TESTS=ON `
  -DNLS_ENABLE_TRACY=ON
```

默认开启的选项包括 `NLS_ENABLE_PROFILING`、`NLS_ENABLE_CSHARP_SCRIPTING`、`NLS_ENABLE_LUA_SCRIPTING`、`NLS_ENABLE_GAME_UI`、`NLS_ENABLE_PCH` 与 `NLS_USE_SHARED_LIBRARY`。`NLS_BUILD_TESTS`、`NLS_BUILD_PERFORMANCE_TESTS`、`NLS_ENABLE_TRACY`、`NLS_ENABLE_TIMELINE_PROFILER`、`NLS_ENABLE_CXX_MODULES` 默认关闭。

## 常见问题

### `MSB6001`：`Path` / `PATH` 重复

宿主环境里 `Path` 与 `PATH` 同时存在时，MSBuild 会拒绝启动。使用只影响构建子进程的清理入口：

```powershell
.\Tools\BuildCleanEnvironment.cmd cmake --build build --config Debug --target Editor
```

该脚本不修改用户环境变量。

### 内存不足或 PDB 竞争

降低并行度：

```bat
set NLS_BUILD_JOBS=8
build_windows.bat Debug x64
```

### 需要排查头文件耦合或宏泄漏

关闭预编译头重新配置：

```powershell
cmake -S . -B build-no-pch -G "Visual Studio 17 2022" -A x64 -DNLS_ENABLE_PCH=OFF
```

### 只想验证反射链路

构建并运行轻量工具：

```powershell
cmake --build build --config Debug --target ReflectionTest
```

## 下一步

- [第一个项目](first-project.md)：用构建好的编辑器创建工程。
- [构建选项](../reference/build-options.md)：查看全部 CMake 开关。
- [调试与测试](../quality/debugging.md)：运行行为测试与性能测试。
