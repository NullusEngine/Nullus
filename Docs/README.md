# Nullus Documentation

This is the source of the Nullus handbook. The published GitHub Wiki is generated from this directory; edit here and let the sync workflow republish.

中文读者请从 [入门与手册索引](#中文) 开始。English readers can start at [Getting started](#english).

## 中文

| 章节 | 内容 |
| --- | --- |
| [认识 Nullus](zh-CN/start/overview.md) | 引擎定位、能力边界与平台支持 |
| [安装与快速入门](zh-CN/getting-started/build.md) | 环境准备、构建、创建第一个项目与 2D Core 制作入口 |
| [使用编辑器](zh-CN/editor/workspace.md) | 工作区、面板、视口操作、设置与 Sprite Editor |
| [场景与对象](zh-CN/scene/objects.md) | GameObject、组件与生命周期 |
| [Prefab 工作流](zh-CN/prefab/workflow.md) | 创建、实例化、Stage、Override 与 Variant/Unpack 边界 |
| [资产与内容管线](zh-CN/assets/pipeline.md) | Asset Browser、导入、模型、纹理与工件 |
| [渲染、材质与光照](zh-CN/rendering/overview.md) | 渲染路径、相机、光源、材质与后端 |
| [大场景与资源管理](zh-CN/large-scenes/visibility-occlusion.md) | 可见性、遮挡剔除、LOD/HLOD 与驻留 |
| [游戏逻辑与脚本](zh-CN/scripting/overview.md) | C#、Lua、API 参考与调试 |
| [用户界面](zh-CN/ui/overview.md) | UI 运行时、文档格式与 UI Designer |
| [动画与角色](zh-CN/animation/workflow.md) | 导入、Workbench、Animator 与 GPU 蒙皮 |
| [物理与交互](zh-CN/physics/overview.md) | 2D/3D 刚体、关节与角色、单向平台、碰撞事件与查询、Composite/分块碰撞、Shape 资源与烘焙 |
| [音频、特效与媒体](zh-CN/audio-vfx/particles.md) | 粒子制作与 CPU/GPU 播放 |
| [平台、构建与发布](zh-CN/platform-build/packaging.md) | 平台矩阵、Build Profile、Cook 与 Player 打包 |
| [扩展与引擎架构](zh-CN/architecture/modules.md) | 模块、反射、序列化、任务系统、编辑器扩展与插件 |
| [调试、性能与质量](zh-CN/quality/debugging.md) | 调试、测试、性能分析与抓帧 |
| [参考手册](zh-CN/reference/layout-cli.md) | 目录结构、命令行与构建选项 |
| [示例与功能状态](zh-CN/roadmap/minimal-example.md) | 最小完整示例与功能状态矩阵 |

## English

| Chapter | Content |
| --- | --- |
| [Getting to Know Nullus](en/start/overview.md) | Positioning, capability boundaries, platform support |
| [Install and Quick Start](en/getting-started/build.md) | Environment, build, your first project, and the 2D Core entry point |
| [Using the Editor](en/editor/workspace.md) | Workspace, panels, viewport controls, settings, and the Sprite Editor |
| [Scenes and Objects](en/scene/objects.md) | GameObjects, components, and lifecycle |
| [Prefab Workflow](en/prefab/workflow.md) | Creation, instantiation, Stage, overrides, and Variant/Unpack boundaries |
| [Assets and Content Pipeline](en/assets/pipeline.md) | Asset Browser, import, models, textures, and artifacts |
| [Rendering, Materials, and Lighting](en/rendering/overview.md) | Render paths, cameras, lights, materials, backends |
| [Large Scenes and Resource Management](en/large-scenes/visibility-occlusion.md) | Visibility, occlusion, LOD/HLOD, residency |
| [Gameplay and Scripting](en/scripting/overview.md) | C#, Lua, API reference, and debugging |
| [User Interface](en/ui/overview.md) | UI runtime, document format, and UI Designer |
| [Animation and Characters](en/animation/workflow.md) | Import, Workbench, Animator, and GPU skinning |
| [Physics and Interaction](en/physics/overview.md) | 2D/3D bodies, joints and characters, one-way surfaces, collision events/queries, Composite/chunk collision, Shape assets and cooking |
| [Audio, Visual Effects, and Media](en/audio-vfx/particles.md) | Particle authoring and CPU/GPU playback |
| [Platforms, Builds, and Releases](en/platform-build/packaging.md) | Platform matrix, Build Profiles, cooking, and Player packaging |
| [Extending the Engine](en/architecture/modules.md) | Modules, reflection, serialization, jobs, editor extensions, and plugins |
| [Debugging, Performance, and Quality](en/quality/debugging.md) | Debugging, testing, profiling, and captures |
| [Reference](en/reference/layout-cli.md) | Layout, command line, and build options |
| [Examples and Feature Status](en/roadmap/minimal-example.md) | Minimal complete example and feature status matrix |

## Structure

| Path | Content |
| --- | --- |
| `nav.json` | Single navigation manifest: chapters, pages, titles, and language mapping |
| `zh-CN/` | Chinese source pages |
| `en/` | English source pages |
| `Screenshots/` | Images shared by both languages |

Every page under `zh-CN/` and `en/` must be declared in `nav.json`, and a page's first heading must match the manifest title. The checker enforces both.

The public handbook consists of this index, `nav.json`, the declared bilingual pages, and shared screenshots. `Plans/`, `Reports/`, and `Design/` are local working material (plans, acceptance records, benchmarks, and design sheets). They are ignored by git, stay on the author's machine, and must not be included in public documentation commits or linked from published pages.

## Tooling

```powershell
python Tools/Docs/nullus_docs.py check --strict # validate manifest, pages, links, anchors
python -m unittest discover -s Tools/Docs -p "test_*.py" -v
python Tools/Docs/verify_examples.py --dotnet Tools/Dotnet/windows/x64/dotnet.exe
python Tools/Docs/nullus_docs.py export --out out --prune
python Tools/Docs/nullus_docs.py diff           # show what a wiki sync would change
python Tools/Docs/nullus_docs.py publish        # export into a wiki clone and push
```

`--dotnet` identifies the SDK executable. The verifier launches it through
`Tools/RunRepositoryDotnet.cmd` or `Tools/RunRepositoryDotnet.sh` so the SDK
uses the repository's isolated CLI and temporary state.

`Docs/` is the single source of truth. The wiki is generated, never edited by hand, and the exporter only deletes files it generated previously, tracked through `nullus-docs-manifest.json` in the wiki repository.

Validation evidence and remaining acceptance gates are recorded in [the acceptance report](../Tools/Docs/ACCEPTANCE.md). Compilation checks are separate from running the full desktop workflow.

## Writing conventions

- Mark each capability as implemented, partial, planned, or long-term, and keep platform and validation scope separate.
- Operational pages include prerequisites, steps, expected results, limits, and related references.
- API pages use real signatures from the current source.
- Planned features describe goal, current foundation, missing capability, and dependency. Never invent menus, settings, or APIs.
- Use relative links inside `Docs/`; the exporter rewrites them into wiki links and raw URLs.
