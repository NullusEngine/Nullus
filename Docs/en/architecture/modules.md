# Module Structure

Nullus is organized in three layers: runtime libraries, project programs, and tools. Runtime libraries never depend on project programs, and project programs share one set of runtime libraries.

## Repository layout

| Directory | Content |
| --- | --- |
| `Runtime/` | Engine runtime modules |
| `Project/` | Executables: Launcher, Editor, Game |
| `Managed/` | C# assemblies and code generation tools |
| `Tools/` | Build, generation, debugging, and performance tools |
| `App/` | Output directory plus engine-deployed assets |
| `Tests/` | Unit and performance tests |
| `Docs/` | Source files for this handbook |
| `App/Assets/Templates/` | Project templates; the Launcher copies their `content/` when creating a project |

## Runtime modules

| Module | Responsibility |
| --- | --- |
| `Base` | Reflection, object model, events, JobSystem, TaskGraph, threading, time, logging, and profiling markers |
| `Core` | Asset identity and metadata, asset database, artifact writing and parsing, filesystem, resource management, and serialization foundations |
| `Engine` | Scene system, components, engine-side assets, render bridge, engine settings, UI runtime, and AI |
| `Math` | Vectors, quaternions, matrices, and geometric types |
| `Platform` | Windows, input, cursors, dialogs, and process invocation |
| `Rendering` | RHI, FrameGraph, shader compilation and ShaderLab, render resources, and the editor UI bridge |
| `Scripting` | Language-independent script runtime plus the C# and Lua backends |
| `UI` | Editor interface framework and Dear ImGui extensions |
| `Animation` / `AnimationCompiler` | Poses, clips, graph evaluation, animation source import, and compilation |
| `Physics` | PhysX CPU scene query worlds and static collision geometry |
| `VFX` / `VFXCompiler` | CPU/GPU particle runtime, module-stack compilation, and backend programs |
| `MaterialCompiler` | Material/ShaderGraph compilation, dependency snapshots, and cooking |
| `Cook` | Target asset building shared by the Editor and command line |
| `Build` | Build Profiles, dependencies, packaging, platform adapters, and output validation |

Dependencies point one way: `Base` does not depend on `Engine`, and `Engine` does not depend on `Editor`. `Project/*` may depend on `Runtime/*`, never the reverse.

## Namespaces

A C++ namespace has at most two segments, and the module name follows the CMake target:

```cpp
namespace NLS::Render          // correct: two segments, matching NLS_Render
namespace NLS                   // correct: one segment, for the few types every module shares
{
    namespace Render::RHI       // wrong: a third level appeared
```

| Rule | Meaning |
| --- | --- |
| At most two segments | A declaration is `NLS::<Module>` or shallower. Bare `NLS` is allowed. |
| Module name is the target | `NLS_Render` -> `Render`, `NLS_Math` -> `Math`; not the directory name or a legacy spelling. |
| Implementation details are anonymous | Types and functions used by one `.cpp` go into an anonymous namespace, not a `::Detail` segment. |
| One tests namespace | Test-only helpers live in `NLS::Tests`, disambiguated by a prefix. |
| Generated code is exempt | `NLS::meta`, `NLS::meta_generated`, `NLS::meta_traits`, and anything under `Gen/`. |
| C# is out of scope | `Nullus.*` assembly namespaces are not governed by this rule. |

The test is how much implementation detail a caller must know to spell a type. Two segments expose the module, and the directory already appears in the header path; deeper levels turn moving a file into renaming a type, and make the public surface change with directory churn.

Existing code is still being migrated. `Tools/Verify/namespaces.py --baseline` gates only *new* deep declarations in CI, and `--list` prints everything left to migrate.

## Project programs

| Program | Responsibility |
| --- | --- |
| `Launcher` | Project list, creation wizard, template management, and project settings editing |
| `Editor` | Editor shell, panels, commands and undo, asset workflows, and Play mode |
| `Game` | Standalone runtime: project resolution, asset manifest loading, render loop, and script driving |

The Editor and Game share engine code, which is why the editor viewport and the runtime image come from the same render pipeline.

## C# assemblies

| Assembly | Purpose |
| --- | --- |
| `Nullus.Managed` | Runtime C# API: `Object`, `Component`, `Behaviour`, `GameObject`, `Transform`, `Camera`, `Light`, `Time`, `Input`, `SceneManager`, `Debug`, and math types |
| `Nullus.EngineScripts` | Engine-provided script samples |
| `Nullus.GameScripts` | Project scripts that enter player builds |
| `Nullus.GameScriptsEditor` | Project editor scripts loaded only in the editor process |
| `Nullus.Editor` | Editor scripting API: `ComponentEditor`, `EditorWindow`, `EditorGUILayout`, `SerializedObject` |
| `Nullus.ScriptGenerator` | Generates C# bindings from the API manifest |
| `Nullus.ScriptAnalysis` | Analyzes project scripts and produces behavior manifests and field descriptions |

## Tools

| Tool | Purpose |
| --- | --- |
| `Tools/MetaParser` | Scans C++ declarations and generates reflection registration plus the scripting API manifest |
| `ThirdParty/.cache/dxc` | Shader compiler (fetched from `ThirdParty/dependencies.json`, no longer checked in) |
| `Tools/ReflectionTest` | Lightweight reflection pipeline smoke tool |
| `Tools/Performance` | Asset prewarm and performance helper scripts |
| `Tools/RenderDoc` | RenderDoc launch, self-check, and analysis scripts |
| `Tools/Tracy` | Profiler deployment directory |
| `Tools/Debug` | Visual Studio and VS Code extensions |
| `Tools/StackDump` | Crash stack dump tool |
| `Tools/BuildCleanEnvironment` | Cleans duplicated `Path`/`PATH` in build subprocesses |
| `Tools/Docs` | Handbook validation and wiki sync tooling |
| `Tools/NullusBuild` | Headless Player packaging, inspection, and validation |
| `Tools/Material` / `Tools/VFX` | Material/particle compilation and helper tools |
| `Tools/Icons` | Icon manifest, SVG sources, deterministic generation, and validation |

## Generated code

MetaParser produces code at build time under:

- `Runtime/<Module>/Gen/`
- `Project/<Target>/Gen/`

These directories are build output and must not be edited by hand. Change the source declarations and rebuild.

CMake writes the Runtime module settings to `Tools/MetaParser/RuntimeCatalog.json` in the build tree.
MetaParser starts with the target's own headers and loads Runtime declarations as needed for fields,
base classes and Editor extensions. It uses the owning module's defines and include paths for each
dependency. A single target can skip unrelated modules. To check all configured, non-excluded targets,
build `NullusReflectionBatch`.
For example, building the Editor after UI can reuse the UI reflection models even though the Editor
has additional include paths. A changed dependency or module setting can require a fresh parse.

## Directories and artifacts

| Path | Committed | Content |
| --- | --- | --- |
| `Runtime/`, `Project/`, `Managed/`, `Tools/`, `Docs/` | Yes | Source and documentation |
| `Runtime/*/Gen/`, `Project/*/Gen/` | No | Generated reflection and binding code |
| `build/` | No | CMake build trees |
| `App/Win64_*`, `App/Linux_*` | No | Deployed executables and runtime libraries |
| `Library/` (inside a project) | No | Import results, caches, and IDE workspace |

## Next steps

- [Reflection and Serialization](reflection-serialization.md) covers the two data paths driven by generated code.
- [Jobs and Threading](jobs-threading.md) covers the concurrency structure of the runtime modules.
