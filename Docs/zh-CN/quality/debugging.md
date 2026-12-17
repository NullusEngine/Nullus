# 调试与测试

本页覆盖引擎侧的调试入口与测试体系：怎么跑测试、测试放在哪里、CI 覆盖了什么、以及 Windows 上哪些回归需要本地执行。

## 测试目标

| 目标 | CTest 标签 | 定位 |
| --- | --- | --- |
| `NullusUnitTests` | `unit;behavior` | 普通行为、编辑器、ECS 与脚本插件回归 |
| `NullusGpuTests` | `gpu` | 运行 `Tests/GPU/Rendering` 中的测试，独立管理设备生命周期 |
| `NullusBuildTests` | `build;packaging` | 打包 CI 使用的独立入口 |
| `NullusPropertyControlsTests` | `ui;properties;boundary` | 验证属性控件只依赖 UI |
| `NullusPluginTestsStatic` / `NullusPluginTestsShared` | `plugins;abi` | 静态/动态链接与真实插件 DLL 验证 |
| `NullusPerformanceTests` | `performance` | 按需构建的性能与压力测试 |
| `ReflectionTest` | 无 | 反射链路的轻量冒烟工具 |

`NullusPerformanceTests` 默认既不构建也不注册到 CTest。可重复、确定性的行为回归应放进单元测试；性能测量、压力场景与依赖真实资产的验证放进性能测试，避免默认行为测试受机器状态影响。

常规测试按模块放在 `Tests/Unit`。运行 `NullusRegressionTests` 构建目标可以准备所有常规 CTest 程序。主程序 `NullusUnitTests` 收集普通用例，链接边界、集成测试及 GPU 检查使用独立程序。用 `ctest -N` 列出条目，用 `ctest -R` 选择目标，用 `--gtest_filter` 选择对应程序内的用例。目录和目标的对应关系见 `Tests/README.md`。

## 单元测试覆盖范围

- 资产导入、数据库、工件、Prefab、缩略图与资源生命周期；
- 编辑器工作流、设置、快捷键、输入、面板与工具行为；
- 渲染、RHI、FrameGraph、着色器与材质、场景与可见性管线；
- JobSystem、性能标记、序列化，以及 `Base`、`Core`、`Engine` 的其它确定性行为。

反射与 MetaParser 是其中的专项重点，包括关键类型的运行时注册验证、生成内容验证，以及构建期才会暴露的集成回归。

## 运行行为测试

```powershell
cmake --preset windows-ninja -B Build-tests -DNLS_BUILD_TESTS=ON
cmake --build Build-tests --config Debug --parallel 24 --target NullusRegressionTests ReflectionTest
ctest --test-dir Build-tests -C Debug -j 4 -LE performance --output-on-failure --no-tests=error
```

`ReflectionTest` 会随命令一起构建，但它是独立工具，不带 `behavior` 标签。

## 运行性能测试

```powershell
cmake -S . -B Build -G "Visual Studio 17 2022" -A x64 -DNLS_BUILD_PERFORMANCE_TESTS=ON
cmake --build Build --config RelWithDebInfo --target NullusPerformanceTests
ctest --test-dir Build -C RelWithDebInfo -L performance --output-on-failure
```

性能结论应来自与目标配置匹配的重建二进制，并记录重复测量而不是单次结果。

## 职责边界

| 目标 | 适合承载 |
| --- | --- |
| `NullusUnitTests` | 与机器性能无关的行为断言、子系统契约、细粒度回归 |
| `NullusPerformanceTests` | 性能测量、压力场景、真实资产负载 |
| `ReflectionTest` | 模式级哨兵验证与最小成本的注册链路检查 |

不要让 `ReflectionTest` 维护与单元测试等长的覆盖清单，两边会持续重复。

## 构建并行度与诊断开关

| 参数 | 作用 |
| --- | --- |
| `NLS_BUILD_JOBS` | 覆盖 `build_windows.bat` 的 Ninja 并发任务数 |
| `NLS_MSVC_MP_JOBS` | VS 生成器的 CMake 选项，限制每个项目的 `/MP` 进程数 |
| `NLS_ENABLE_MSVC_MULTIPROCESSOR_COMPILATION=OFF` | 关闭 VS 项目内的并行编译。Ninja 串行构建请使用 `NLS_BUILD_JOBS=1` |
| `NLS_ENABLE_PCH=OFF` | 关闭预编译头，用于排查 include 顺序与宏泄漏 |

预编译头只应包含稳定的基础头文件。把 Assimp、ImGui、Windows、DX12 或 JSON 库塞进 PCH 会掩盖公共头文件的耦合问题。

## CI 覆盖

| 工作流 | 覆盖 |
| --- | --- |
| Build | Windows Release 和 Linux Debug 运行主单元测试、独立常规 CTest 条目及 ReflectionTest，按各平台的 CI 过滤配置选择用例。macOS Release 运行打包、属性控件和 ReflectionTest。 |
| Checks | 命名空间策略、图标清单与生成物校验、输入行为测试（三平台）；不含性能与分配基准 |
| Documentation | 文档严格检查、同步工具回归与 Wiki 导出；`main` 上的文档变更通过检查后自动同步 Wiki |

Windows CI 只跑 Release，因此 Windows 上的 Debug 回归需要本地执行。跨平台结论必须来自各自平台的实际运行，不能从 Windows 结果推断。

性能测试与长时压测不进入 CI，由开发者在本地按需执行。

Documentation 也提供手动触发入口。关闭 `publish` 输入可只执行检查；开启时从 `Docs/` 单向同步到 Wiki。同步失败时查看 Publish wiki 任务中的 Git 诊断。

## 调试渲染问题

渲染问题的第一手段是 RenderDoc 抓帧，而不是桌面截图。工作流见[性能分析与图形调试](profiling.md)。

## 调试脚本问题

脚本断点、附加进程与热重载的故障排查见[脚本调试与热重载](../scripting/debugging.md)。

## 崩溃与栈

`Tools/StackDump` 提供崩溃栈转储工具。它需要先构建出对应可执行文件：

```powershell
Tools/StackDump/StackDump.exe
```

在调试构建中，断言失败会直接中断并给出调用栈，比事后分析日志更有效。

## 继续阅读

- [性能分析与图形调试](profiling.md)：CPU/GPU 时间与抓帧分析。
- [构建选项](../reference/build-options.md)：开关的完整清单。
