# 测试入口

从仓库根目录运行命令。Windows x64 使用 VS 开发者终端，`Build-tests` 表示当前会话独占的构建目录。

```powershell
cmake --preset windows-ninja -B Build-tests -DNLS_BUILD_TESTS=ON
cmake --build Build-tests --config Debug --parallel 24 --target NullusRegressionTests
ctest --test-dir Build-tests -C Debug -j 4 -LE performance --output-on-failure --no-tests=error
```

`NullusRegressionTests` 构建常规 CTest 项所需的可执行文件。CTest 还运行部署脚本以及检测到 Python 时的第三方依赖检查。使用 `ctest --test-dir Build-tests -C Debug -N` 查看当前配置的条目。

## 选择目录

| 目录 | 内容和执行入口 |
| --- | --- |
| [Unit](Unit) | 按模块组织 C++ 行为测试。常规源码由 `NullusUnitTests` 自动收集。UI、物理等需要单独验证链接依赖的目录由专用目标收集。 |
| [Integration](Integration) | 构建、场景物理、Prefab、层级、UI 宿主和插件验证。插件在静态与动态宿主中分别验证 ABI 和独立进程部署。编辑器自动化和任务系统还提供独立工程。 |
| [GPU](GPU) | 需要图形设备的独立验证，包括渲染图、字体、覆盖层、ECS 和常规渲染。Vulkan 上传测试有单独的 SDK 和安装目录要求。 |
| [Managed](Managed) | 使用仓库 .NET 入口运行的 C# 工程，包括输入、ECS、控制台和深度分析。 |
| [Tools](Tools) | CMake 部署、第三方依赖、依赖安装和 RenderDoc 工具验证。 |
| [Performance](Performance) | 本地基准、分配检查和压力测试。常规回归和 CI 不运行这些用例。 |
| [Fixtures](Fixtures) | 示例工程、脚本、序列化样本和 VFX 对照数据。 |
| [Support](Support) | 共用测试主函数、辅助类型、预编译头和 Windows 分片运行器。 |

新增普通测试放到对应模块。专用目标通过 `nls_test_sources` 领取目录，其中的源码随目标独立运行。不要把同一测试文件再加入主程序。ECS 的脚本、Game 和 Editor 用例按相应功能是否启用选择。需要真实设备的独立 GPU 测试放在 `GPU/Rendering`。

## 单独运行

```powershell
ctest --test-dir Build-tests -C Debug -R '^NullusPhysicsIntegrationTests$' --output-on-failure --no-tests=error
ctest --test-dir Build-tests -C Debug -R '^NullusUIControlTests$' --output-on-failure --no-tests=error
Build-tests/bin/Debug/NullusUnitTests.exe --gtest_filter="ECS*:SceneSelectionTests.*"
```

Windows 检测到 Python 时，CTest 按逻辑处理器数量为主单元、GPU、构建和物理集成测试分配进程，上限分别为 4、5、2 和 2。各独立图形测试组共用一把 CTest 资源锁，其他条目可以同时运行。设置 `GTEST_FILTER`、GoogleTest 分片参数或单文件报告时，运行器沿用调用方的设置。`NLS_TEST_TEMP_DIR` 可以指定较短的可写临时目录，分片按目标和编号分别存放临时文件。

内置 StandardPBR 和 SpriteUnlit 着色器的测试工程保存在构建目录的 `tmp/shader-fixtures/<配置>` 下。各进程检查产物是否仍然有效，按需重新导入，并将清单与产物复制到各测试自己的工程。

## 专项工程

- [任务调度与渲染线程](Integration/TaskSystem/README.md) 可在无编辑器、无图形设备的环境中单独构建。
- [ECS 独立验证](Unit/ECS/Standalone/CMakeLists.txt) 复用 ECS 行为用例，适用于独立编译和诊断。
- [编辑器自动化](../Tools/AI/README.md) 使用 [原生探针](Integration/EditorAutomation) 和真实编辑器。
- [Vulkan 上传](GPU/VulkanUpload/README.md) 使用预先构建的渲染库。
- [输入](Performance/Input/README.md) 的独立构建只在本地显式运行分配检查。CI 只构建和执行输入行为目标。
- 本地性能和压力测试可用 `-DNLS_BUILD_PERFORMANCE_TESTS=ON` 配置独立构建目录。性能目标独立于 `NullusRegressionTests`。
