# 模块结构

Nullus 按“运行时库 + 项目程序 + 工具”三层组织。运行时库不依赖项目程序，项目程序共享同一份运行时库。

## 仓库布局

| 目录 | 内容 |
| --- | --- |
| `Runtime/` | 引擎运行时模块 |
| `Project/` | 可执行程序：Launcher、Editor、Game |
| `Managed/` | C# 侧程序集与代码生成工具 |
| `Tools/` | 构建、生成、调试与性能工具 |
| `App/` | 输出目录与随引擎部署的资源 |
| `Tests/` | 单元测试与性能测试 |
| `Docs/` | 本手册的源文件 |
| `App/Assets/Templates/` | 项目模板，Launcher 创建工程时复制其 `content/` |

## 运行时模块

| 模块 | 职责 |
| --- | --- |
| `Base` | 反射、对象模型、事件、JobSystem、TaskGraph、线程、时间、日志与性能标记 |
| `Core` | 资产标识与元数据、资产数据库、工件写入与解析、文件系统、资源管理与序列化基础 |
| `Engine` | 场景系统、组件、引擎侧资产、渲染桥接、引擎设置、UI 运行时与 AI |
| `Math` | 向量、四元数、矩阵与几何类型 |
| `Platform` | 窗口、输入、光标、对话框与进程调用 |
| `Rendering` | RHI、FrameGraph、着色器编译与 ShaderLab、渲染资源、编辑器 UI 桥接 |
| `Scripting` | 语言无关脚本运行时与 C#/Lua 后端 |
| `UI` | 编辑器界面框架与 Dear ImGui 扩展 |
| `Animation` / `AnimationCompiler` | 姿态、片段与图程序求值，以及动画源导入和编译 |
| `Physics` | PhysX CPU 场景查询世界与静态碰撞几何 |
| `VFX` / `VFXCompiler` | CPU/GPU 粒子运行时、模块栈编译与后端程序 |
| `MaterialCompiler` | 材质/ShaderGraph 编译、依赖快照与 Cook |
| `Cook` | Editor 与命令行共享的目标平台资产构建 |
| `Build` | Build Profile、依赖收集、打包、平台适配与成品校验 |

依赖方向是单向的：`Base` 不依赖 `Engine`，`Engine` 不依赖 `Editor`。`Project/*` 可以依赖 `Runtime/*`，反之不成立。

## 命名空间

C++ 命名空间最多两层，模块名以 CMake target 为准：

```cpp
namespace NLS::Render          // 对：两层，模块名与 NLS_Render 一致
namespace NLS                   // 对：一层，全模块共享的少数类型
{
    namespace Render::RHI       // 错：出现了第三个层级
```

| 规则 | 说明 |
| --- | --- |
| 最多两层 | 声明只能是 `NLS::<模块名>` 或更浅。`NLS` 单独一层可用。 |
| 模块名取 target | `NLS_Render` → `Render`、`NLS_Math` → `Math`，不用目录名或旧拼写。 |
| 实现细节用匿名命名空间 | 只在该 `.cpp` 使用的类型与函数放匿名命名空间，不用 `::Detail` 段。 |
| 测试命名空间唯一 | 所有测试辅助类型放 `NLS::Tests`，同名用前缀区分。 |
| 生成代码豁免 | `NLS::meta`、`NLS::meta_generated`、`NLS::meta_traits` 及 `Gen/` 下的文件不受限。 |
| C# 不在规则内 | `Nullus.*` 程序集命名空间不受此规则约束。 |

判据是“调用者需要知道多少实现细节才能写出类型名”。两层只暴露模块，目录结构已经在头文件路径里说明；更深的层级会让移动文件变成重命名类型，并使表层的公开接口随目录调整而变动。

存量代码仍在迁移中。`Tools/Verify/namespaces.py --baseline` 在 CI 中只拦截**新增**的深层声明，`--list` 可列出全部待迁移项。

## 项目程序


| 程序 | 职责 |
| --- | --- |
| `Launcher` | 项目列表、创建向导、模板管理、项目设置编辑 |
| `Editor` | 编辑器外壳、面板、命令与撤销、资产工作流、Play 模式 |
| `Game` | 独立运行时：项目解析、资产清单加载、渲染循环与脚本驱动 |

Editor 与 Game 共享引擎代码，因此编辑器视口与运行时画面来自同一条渲染管线。

## C# 程序集

| 程序集 | 作用 |
| --- | --- |
| `Nullus.Managed` | 运行时 C# API：`Object`、`Component`、`Behaviour`、`GameObject`、`Transform`、`Camera`、`Light`、`Time`、`Input`、`SceneManager`、`Debug` 与数学类型 |
| `Nullus.EngineScripts` | 引擎自带脚本示例 |
| `Nullus.GameScripts` | 项目脚本，进入玩家构建 |
| `Nullus.GameScriptsEditor` | 项目编辑器脚本，只在编辑器进程加载 |
| `Nullus.Editor` | 编辑器脚本 API：`ComponentEditor`、`EditorWindow`、`EditorGUILayout`、`SerializedObject` |
| `Nullus.ScriptGenerator` | 由 API 清单生成 C# 绑定 |
| `Nullus.ScriptAnalysis` | 分析项目脚本，产出行为清单与字段描述 |

## 工具

| 工具 | 作用 |
| --- | --- |
| `Tools/MetaParser` | 扫描 C++ 声明，生成反射注册代码与脚本 API 清单 |
| `ThirdParty/.cache/dxc` | 着色器编译器（由 `ThirdParty/dependencies.json` 获取，不再入库） |
| `Tools/ReflectionTest` | 反射链路的轻量冒烟工具 |
| `Tools/Performance` | 资产预热与性能辅助脚本 |
| `Tools/RenderDoc` | RenderDoc 启动、自检与分析脚本 |
| `Tools/Tracy` | 性能分析器部署目录 |
| `Tools/Debug` | Visual Studio 与 VS Code 扩展 |
| `Tools/StackDump` | 崩溃栈转储工具 |
| `Tools/BuildCleanEnvironment` | 清理构建子进程的重复 `Path`/`PATH` |
| `Tools/Docs` | 本手册的校验与 Wiki 同步工具 |
| `Tools/NullusBuild` | 无界面 Player 打包、检查与校验 |
| `Tools/Material` / `Tools/VFX` | 材质与粒子编译及辅助工具 |
| `Tools/Icons` | 图标清单、SVG 源、确定性生成与校验 |

## 生成代码

MetaParser 在构建期产出代码到：

- `Runtime/<Module>/Gen/`
- `Project/<Target>/Gen/`

这些目录下的文件是构建产物，不应手工编辑。修改源声明后重新构建即可。

CMake 在构建目录的 `Tools/MetaParser/RuntimeCatalog.json` 中记录 Runtime 各模块的解析参数。
MetaParser 先解析本目标的头文件，再按字段、基类和 Editor 扩展需要加载 Runtime 声明。
每个依赖使用所属模块的宏和包含路径。单独构建一个目标可能跳过无关模块。
要检查所有已配置且未排除的目标，可构建 `NullusReflectionBatch`。例如，先构建 UI 再构建 Editor 时，
即使 Editor 有额外的包含目录，也能复用 UI 的反射模型。依赖内容或模块参数变化后可能需要重新解析。

## 目录与产物的对应关系

| 路径 | 是否入库 | 内容 |
| --- | --- | --- |
| `Runtime/`、`Project/`、`Managed/`、`Tools/`、`Docs/` | 是 | 源码与文档 |
| `Runtime/*/Gen/`、`Project/*/Gen/` | 否 | 生成的反射与绑定代码 |
| `build/` | 否 | CMake 构建树 |
| `App/Win64_*`、`App/Linux_*` | 否 | 部署的可执行文件与运行库 |
| `Library/`（项目内） | 否 | 导入结果、缓存与 IDE 工作区 |

## 下一步

- [反射与序列化](reflection-serialization.md)：生成代码驱动的两条数据通路。
- [任务系统与线程模型](jobs-threading.md)：运行时模块的并发结构。
