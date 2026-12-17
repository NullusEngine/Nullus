# Profiling and Graphics Debugging

Performance work happens in two layers: first locate the stage with CPU/GPU time, then inspect resources and state with a capture tool. This page covers Nullus's marker API, capture workflows, and reading order.

## Shared profiling markers

Engine and editor code mark work through a unified facade rather than tool-specific calls at each site.

| Macro | Purpose |
| --- | --- |
| `NLS_PROFILE_SCOPE()` | Uses the calling function name as the event name |
| `NLS_PROFILE_NAMED_SCOPE("name")` | Uses a custom display name |
| `NLS_PROFILE_REGISTER_THREAD("name")` | Registers a thread name at the entry point |
| `NLS_GPU_PROFILE_SCOPE(nativeCommandBuffer)` | GPU command recording scope |
| `NLS_GPU_PROFILE_NAMED_SCOPE(nativeCommandBuffer, "name")` | Named GPU scope |

```cpp
void Editor::Core::Editor::Update(float p_deltaTime)
{
    NLS_PROFILE_SCOPE();
    // work to measure
}
```

Thread registration writes the name into shared scope events and forwards it to Tracy, so the track is already named before a capture connects. An unregistered thread gets a stable `Thread <id>` fallback.

RHI code should prefer `RHICommandBuffer::BeginGpuProfileScope()` / `EndGpuProfileScope()` and let the backend decide how to bridge them.

## Build switches

| Option | Default | Effect |
| --- | --- | --- |
| `NLS_ENABLE_PROFILING` | `ON` | Shared profiling marker behavior |
| `NLS_ENABLE_TRACY` | `OFF` | Tracy destination |
| `NLS_ENABLE_TIMELINE_PROFILER` | `OFF` | Built-in editor Timeline Profiler |
| `NLS_BUILD_TRACY_PROFILER` | Follows `NLS_ENABLE_TRACY` | Builds the Tracy GUI tool |

With all three off, instrumented code still builds and runs; there is simply no destination.

## Tracy

Tracy provides CPU and GPU timelines. When enabled on Windows, the DX12 command buffer bridge carries the native command queue: one context per profileable direct and compute queue, plus copy queues only when the device reports copy-queue timestamp support. A queue calibration failure leaves only that queue unprofiled; it never disables CPU scopes or other queues.

Editor builds deploy three tool executables to `App/<platform>_<config>_Runtime_*/Tracy/<version>` next to `Editor.exe`, so the packaged directory carries a protocol-matched profiler. The same tools are exposed through `Tools > Tracy Profiler`, which shows the resolved paths, launches the GUI, and opens the capture directory.

The editor emits one CPU frame mark per editor frame, and DX12 command-list submission batches advance the matching GPU context, so one capture shows CPU scopes and GPU pass times on the same timeline.

### Headless capture

```powershell
tracy-capture -o Build\Tracy\capture.tracy -f -s 30
App\Win64_RelWithDebInfo_Runtime_Shared\Editor.exe --backend dx12 path\to\Project.nullus
tracy-csvexport --truncated_mean=95 Build\Tracy\capture.tracy > Build\Tracy\cpu-total.csv
tracy-csvexport -e --truncated_mean=95 Build\Tracy\capture.tracy > Build\Tracy\cpu-self.csv
tracy-csvexport -g Build\Tracy\capture.tracy > Build\Tracy\gpu-events.csv
```

Start the capture before launching the editor, trigger the workload (including Play mode) while it runs, and only compare captures with matching build, project, scene, backend, and frame count.

### Reading order

1. Rank CPU total/self and GPU pass times using the CSV exports.
2. Use the Tracy GUI when call stacks or frame correlation are needed.
3. After Tracy identifies a pass or queue, switch to RenderDoc for draws, shaders, and resources.
4. When you want the in-editor DX12 GPU timeline without connecting Tracy, use Timeline Profiler.

For steady-state editor or Play measurement, attach Tracy after startup and asset restore complete. Capture from the beginning only when startup is the target.

## Timeline Profiler

### Managed Deep Profile

Rebuild the project scripts, open **Window > Analysis > Profiler**, enable **Deep** and **Record**, then enter Play. Stop recording and search for a class or method name. For example, six recursive entries produce six distinct samples. **Managed** reports retained instrumented calls per frame. Turning Deep off stops new managed samples.

Standard builds instrument IL in EngineScripts, GameScripts and GameScriptsEditor with entry and finally callbacks and retain portable PDBs. Async and iterator samples cover individual state machine steps, excluding suspended time. Static initializers, unmanaged entry points, declarations without a method body, framework code and precompiled external libraries are excluded. Rebuild older script assemblies. Deep also captures native stacks, so use short recordings.

### Specialized counters

Modules appear as their categories report data. Audio reports playing voices and device availability for the active session. Physics and Physics 2D report existing worlds, bodies, shapes, joints and last step duration. Jobs reports task graph workers, pending tasks and running tasks. UI and UI Details come from published draw snapshots. Asset Loading measures asset import and Prefab stage deltas in milliseconds. Missing samples leave gaps.

### Recording and viewing

The editor registers a dockable `Profiler` panel, and the panel itself is the Timeline destination: scopes recorded through `NLS_PROFILE_SCOPE()` land directly in the panel's retained frame buffer instead of passing through a separate sink. Its layout follows the CPU Usage module convention:

Use the top toolbar to record, navigate, clear, load or save captures. **Clear on Play** clears the history when entering Play mode. The toolbar below the charts selects the details view.

Open **Window > Analysis > Profiler** and click **Record**. Stop recording to inspect up to 120 retained frames. Use **Current** to clear the highlighted range and follow the latest frame.

Open **Profiler Modules** at the top left of the Profiler and toggle **Highlights** or individual modules. Select **Configure** to reorder modules with the arrows. Enter a name and counter category and select **Add Counter Module** to create a custom module, or **Remove** to delete one. **Done** returns to the list. **Restore Defaults** deletes custom modules and resets the order after confirmation. Press Escape or click outside to dismiss the menu.

The pinned area, charts, details and Captures list scroll independently. A draggable scrollbar appears on the right when content exceeds the viewport. Scroll over the Timeline lanes to zoom, then drag the bottom horizontal thumb to pan. **Reset Timeline** restores the full range and hides the horizontal scrollbar.

The CPU summary and FPS estimate use the interval between the earliest CPU scope start and the latest end. GPU Usage shows the window of resolved timestamps available in each sample, which can arrive late. The GPU details can also show submission intervals. Bottlenecks shows the longest CPU scope. FileIO and counter modules identify the plotted series under the module name.

Select **Pin** beside a module to move it into the independently scrolling pinned area. Select **Unpin** to release the slot. Up to four modules can be pinned, including temporarily disabled ones. For example, pin Memory and then GPU Usage. Disable and re-enable Memory to see it return above GPU Usage. Drag the horizontal dividers to resize the chart areas. Open **Captures** to filter JSON captures by filename or drag its right edge to resize it. The editor saves the pin order and pane sizes in preferences.

The two **Highlights** tracks share one frame axis. Choose 30, 60, 72, 90 or 120 FPS. The editor remembers the target and defaults to 60 FPS. CPU scope windows above the budget appear red, resolved GPU timestamp windows above it appear yellow, and missing measurements remain dark. For example, a 21 ms GPU window is yellow at 60 FPS and falls below budget at 30 FPS. Click a block to select its frame and open Bottlenecks. These windows include gaps between recorded scopes.

The **CPU Usage** area chart stacks time by thread role. Nested and overlapping intervals on one thread count once. Time on parallel threads adds up, so the stack can exceed elapsed frame time. Click a thread name in the legend to hide or restore its layer. The white vertical line marks the selected frame. Wider timeline blocks display sample names and durations.

Click a module name to open its details. For example, click a Rendering column and Shift+click a later CPU column. Both charts highlight the same range. Select Bottlenecks to inspect the range statistics, or **Clear Range** to restore the full history. A plain column click selects one frame and clears the range. Counter modules let you change the plotted series in the details area.

The details toolbar switches views. Search matches sample names without regard to case.

| View | Contents |
| --- | --- |
| Timeline | Per-thread lanes, one row per depth, with blocks whose widths are proportional to duration; hovering shows name and duration, clicking a block selects that scope instance. Zoom In/Out scales the visible time window, Pan Left/Right shifts it, Reset Timeline restores it; the mouse wheel zooms around the window centre and dragging a lane pans directly. When zoomed out, neighbouring retained frames appear as context lanes above/below; clicking one switches to that frame. |
| Hierarchy | Tree rows aggregated by parent path with Total %, Self %, Calls, Total ms and Self ms columns (percents relative to the owning thread's frame wall time). The header sorts by column (Total/Self/Calls/Name with direction) and its splitters drag-resize columns; double-clicking a row collapses/expands its subtree; a thread filter sits above. Collapse state and column widths persist in EditorPrefs; searching keeps ancestors of matching rows. |
| Raw Hierarchy | Unaggregated per-instance rows in start order; clicking selects the concrete instance. |
| Inverted Hierarchy | Bottom-up aggregation rooted at leaf samples with callers as children, for tracing a hot sample back to its roots. |
| Flat | Name-aggregated ranking across threads: total, self, share, call count, max instance duration, thread count. |
| Bottlenecks | Frame-time average/max/quartiles over the retained range, selected-frame main-thread utilization and slowest sample, and a cross-frame top-markers ranking. The bar chart colours bars by main-thread utilization (green <50%, yellow <85%, red ≥85%); clicking a bar selects its frame, Shift+click extends the frame range that also drives the main chart highlight and this page's statistics. |
| GPU Usage | Frame summary (GPU busy time / window / event count / longest event), per-name aggregate rows, and a per-instance event list (index, name, start offset, duration, depth); selecting an event shows its details (start, total, self time, depth, same-name aggregate) and its direct child events. Intervals are GPU execution timestamps when resolved, otherwise CPU submission records. |
| FileIO | Asset-pipeline stage time submitted during this frame (ms): the editor owns a long-lived PerformanceStageStats capture, import workers propagate its token, and the editor forwards per-frame deltas as FileIO-category counters. |
| Screenshots | PNG screenshots in the capture directory (default `<project>/Logs/ProfilerCaptures`) with name/size/date; the Capture button in the details toolbar reads back the current Game view on the next frame and encodes it to PNG on disk. For headless validation, `--editor-validation-screenshot-output <path>` writes one screenshot automatically a few frames after startup (combine with `--editor-validation-trace-frames` to bound the run length). |
| Memory Snapshot | Diff between two tracked-allocation snapshots (total delta, per-category deltas, largest new allocations with tag/size/category/thread); the Snapshot button in the details toolbar captures each snapshot and the second capture diffs against the first. |

Scope events are timestamped once by the Profiler facade and carry the thread's declared role (Main/Render/Job/Scripting/Loading); threads that never declared a role are classified by name heuristics (Main Thread, Render Thread, Job*, *Import*/*Worker*, ...).

Rendering counters are submitted per frame by `RendererStats::EndFrame` (Batches Count, Instances Count, Triangles Count, Vertices Count, category Render) and shown under the frame summary. Counters are dispatched by the facade to destinations declaring the counters capability; the panel deduplicates by name+category within a frame. FrameGraph transient-pool telemetry (cached texture/buffer bytes, reuse counts and reuse ratios, category Rendering) is submitted by the editor every frame via `DriverResourceAccess::GetTransientPoolDiagnostics` and is viewable in the counter-module views.

Resolved GPU times: while recording GPU scopes, the DX12 and Vulkan command buffers write their own timestamp query rings (2048 indices, shared per queue/device); later recording passes resolve earlier batches (DX12: ResolveQueryData plus an owned fence in a two-frame pipeline; Vulkan: query-availability probing) and `Profiler::SubmitResolvedGpuSpan` emits them, and the panel's GPU Usage view prefers resolved execution intervals (falling back to CPU submission intervals). DX12 pairs GPU/CPU clocks with GetClockCalibration; Vulkan calibrates with a dedicated timestamp submitted against the CPU steady clock, so absolute placement carries roughly submission-latency error while durations are exact. PhysX bridge: `PhysicsWorld` initialization installs a `PxProfilerCallback` forwarding zones as profiler scopes and `recordData` as Physics-category counters (no events when the SDK was built without profiling zones). F9 (`profiler.toggle-recording`, bound in `EditorShortcuts.inputactions` as a global-context command) toggles panel recording editor-wide.

Flow events: `Profiler::SubmitFlowEvent(name, fromThread, toThread)` is timestamped by the facade and dispatched to CPU-scope destinations; the panel seals them per frame and draws connector lines with endpoint dots in Timeline. TaskGraph emits a flow at task start for each prerequisite that ran on a different thread, and JobQueue records the completing thread at group completion and emits flows for cross-thread dependencies at execution start (group name, completing thread -> current thread), matching cross-thread completion flow semantics.

Deep Profile and call stacks: the `Deep: On/Off` toggle in the details toolbar calls `Profiler::SetDeepProfileEnabled`; while it is on, the facade captures and symbolizes the call stack synchronously at every scope entry (through the existing `Debug::StackTrace` async resolver thread; module/symbol/file/line on Windows) and the stack travels with the scope event into the retained frames. The selected sample's details show it as `callstack-N` rows. Stack capture is expensive and meant for short diagnostic captures. Subsystems can also call `CaptureProfilerCallStack(maxFrames, skipFrames)` directly.

Tracking allocator and memory snapshots: `NLS::Base::AllocationTracker` records allocations made through `TrackingAllocator<T, Category>` or manual `TrackAllocation`/`TrackDeallocation` calls (pointer, size, category, tag, thread, timestamp); `CaptureSnapshot` produces a self-consistent snapshot and `DiffSnapshots` reports new/freed records plus per-category deltas. The editor submits tracked totals per frame as Memory-category counters; the profiler's Memory Snapshot view captures twice via its Snapshot button and shows category growth and the largest new allocations. Tracking is opt-in: allocations not routed through `TrackingAllocator` do not appear in snapshots unless the AllocHook safety net below is enabled (the registry's own containers use the default allocator, so recording never recurses); JobQueue group-internal arrays (jobs/dependencies/dependents) are wired in, so live snapshots show real Jobs-category memory. The Debug CRT AllocHook (`Runtime/Base/Profiling/CrtAllocHook.*`) is the full-coverage safety net: with `NLS_TRACK_ALLOCATIONS` set, Editor/Game install it at startup; the hook counts every post-install CRT allocation by request number and snapshots enumerate the live debug-heap blocks back to the install checkpoint (each validated with `_CrtIsMemoryBlock`), merged into the same snapshot and diff as Unknown records, with a live-block leak summary at shutdown. Block headers carry no thread id (reported as 0). Third-party allocations through the CRT are captured as Unknown; allocations bypassing the CRT heap (`VirtualAlloc`/custom heaps) remain invisible. Object-level registration (`RegisterTrackedObject`/`UnregisterTrackedObject`) additionally records object identity, type/name, category, owner-reported size, and outgoing reference edges; `CaptureTrackedObjects`/`DiffTrackedObjects` provide pointer-keyed object snapshot diffs, with a `Tracked Object Count` counter. The first adopter is the `NLS::Object` registry (registration at construction/destruction and ID assignment; the registry's internal containers now route through the tracking allocator as Engine memory), and the symbol-resolver thread queue is migrated as well. The GPU resource managers are adopted too (TextureManager/MeshManager/MaterialManager/ShaderManager registration/unregistration/move hooks, Rendering category): textures estimate size from dimensions and bit depth and reference their RHI texture, meshes sum vertex/index bytes over all LODs and reference each RHIMesh, materials reference their shader and currently resolvable textures, and shaders register their object size. TU-internal static registries are migrated likewise: reflection module/diagnostic tables, the live-material and material-instance registries, the artifact-load telemetry queues, and scene-renderer/VFX/UI/ECS-script caches. Tracked container types live in `Runtime/Base/Containers/` (`Vector/Deque/Map/Set`, derived from the standard containers with a bound category) and are written as `NLS::Vector<T, NLS::Base::AllocationCategory::X>`; `UnifiedMemory` keeps 64B-4KB size-class free lists so same-size reallocations reuse blocks instead of returning to the general heap. The resource-manager base tables (`AResourceManager`), the animator program registry, the runtime asset database indexes, and the asset type registry descriptor table are migrated too; ordered maps are provided by `Containers/OrderedMap.h`, and the DX12 descriptor/readback quarantine queues are migrated too. The module-manager record table is migrated too. ModuleScope revocation/cleanup/async queues are migrated too (with an out-of-line destructor). Extension-request caches, the runtime extension service id cache, the content-source mount table, GameObject child lists, artifact payloads, and asset type descriptor vectors are migrated too; `NLS::Vector` provides cross-allocator converting construction/assignment and equality, and byte-payload APIs take `std::span`. ECS world storage (slots/scenes/archetypes/resources/access counts), query match caches, and chunk/archetype column lists, editor thumbnail caches, and preview readback queues are migrated too; classes with container members must keep out-of-line destructors so stale translation units cannot free tracked buffers with the wrong allocator. The resource-manager base tables, runtime asset database indexes, MeshRenderer and PhysicsCollider members, RDG parity/alias results, and the ProfilerPanel's own frame/snapshot storage are migrated too (note: headers using `CLASS`/`GENERATED_BODY` require line-neutral include replacement, or the generated-code line anchors break). Registered object sizes are owner-reported and excluded from allocation totals. The profiler's Memory Snapshot view is now a full memory-inspection surface: Unknown-category share (the migration-coverage gauge), a type-grouped selectable object list, object diffs between captures, and outgoing/incoming reference inspection for the selected object (targets missing from the capture show as unresolved addresses).

Selecting a row or block fills the details area: name and thread, offset from frame start, total and self time, depth, and the name's accumulated time and instance count on its thread and in the whole frame. The slowest scope of the frame is always listed last.

Save Capture writes every retained frame as Chrome trace JSON (the same format as the streaming `--editor-validation-trace-frames` export, openable in Tracy or Chrome's `chrome://tracing`; exports include thread-name and frame-boundary markers). Load, or the Captures list on the left (project `Logs/ProfilerCaptures/*.json`, newest first), reloads a saved capture into the panel with frames, thread names, and nesting restored. With Clear on Play enabled, a Play event clears the retained frames, matching the Console's Clear on Play behavior. The status line reports the Tracy connection state separately; GPU execution timelines remain available through Tracy's DX12 GPU contexts.

View mode, Clear on Play, hierarchy sort, and the Captures pane toggle persist through EditorPrefs (restored by SetupUI at editor startup), keeping profiler view choices in editor preferences.

Timeline Profiler GPU support requires the native DX12 device and graphics queue to be initialized. CPU scopes remain valid when GPU data is unavailable.

## GPU scopes and queues

- Only destinations reporting `ProfilerCapability_GPUScopes` receive GPU events.
- The DX12 backend bridges GPU scopes to Timeline Profiler's D3D12 timestamp profiler (with `NLS_ENABLE_TIMELINE_PROFILER=ON`) or Tracy's DX12 contexts (with `NLS_ENABLE_TRACY=ON`).
- Other backends keep CPU profiling and report GPU scopes as unavailable.

## RenderDoc

RenderDoc is the first choice for rendering problems. The runtime probes these locations: `RENDERDOC_PATH`, `%ProgramFiles%\RenderDoc`, `%ProgramFiles(x86)%\RenderDoc`, and `PATH`. Without it, the application runs normally and capture actions are simply unavailable.

### In-application actions

| Action | Location |
| --- | --- |
| Queue the next frame | `Tools > RenderDoc > Capture Next Frame` (F11) |
| Open the latest capture | `Tools > RenderDoc > Open Latest Capture` (Ctrl+F11) |
| Open the capture folder | `Tools > RenderDoc > Open Capture Folder` |
| Auto-open the Replay UI | `Tools > RenderDoc > Auto Open Replay UI` |

### Command line

```powershell
Editor.exe --renderdoc MyProject.nullus
Editor.exe --capture-after-frames 60 MyProject.nullus
Game.exe --renderdoc
Game.exe --capture-after-frames 120
Editor.exe --backend dx12 --renderdoc MyProject.nullus
```

### Environment variables

| Variable | Effect |
| --- | --- |
| `NLS_RENDERDOC_ENABLE=1` | Enable RenderDoc |
| `NLS_RENDERDOC_CAPTURE=1` | Queue a startup capture |
| `NLS_RENDERDOC_CAPTURE_AFTER_FRAMES=N` | Capture after N frames |
| `NLS_RENDERDOC_CAPTURE_DIR=<path>` | Custom capture directory |
| `NLS_RENDERDOC_CAPTURE_LABEL=<name>` | Capture file label |
| `NLS_RENDERDOC_AUTO_OPEN=1` | Auto-open the Replay UI after capture |

Command-line flags take precedence over environment variables, which take precedence over defaults.

### Capture output

| Target | Directory |
| --- | --- |
| Editor | `<project>/Logs/RenderDoc/Editor/` |
| Game | `<project>/Logs/RenderDoc/Game/` |

The repository runner adds a backend directory below that, for example `TestProject/Logs/RenderDoc/Editor/dx12/`. Output directory priority is `--capture-dir`, `NLS_RENDERDOC_CAPTURE_DIR`, then the project default.

### Runner

```powershell
py -3 Tools/RenderDoc/renderdoc_runner.py --target editor --backend dx12 --capture --open-capture-ui
```

The runner defaults to `launch-mode=auto`, can use `renderdoccmd capture` on DX12, locates `Editor.exe` or `Game.exe` under `App`, defaults the Editor project to `TestProject/TestProject.nullus`, writes captures under `<project>/Logs/RenderDoc/<target>/<backend>`, and reports the exact `latest_capture` path after capture.

### Capture analysis

```powershell
py -3 Tools/RenderDoc/rdc_analyze.py TestProject/Logs/RenderDoc/Editor/dx12/editor_dx12_DX12_frame2.rdc
py -3 Tools/RenderDoc/rdc_analyze.py path\to\capture.rdc --focus-eid 66
py -3 Tools/RenderDoc/rdc_analyze.py path\to\capture.rdc --json-out Build\RenderDocAnalysis\capture.json
py -3 Tools/RenderDoc/rdc_analyze.py path\to\capture.rdc --skip-doctor
```

The analyzer runs `rdc doctor` (skippable with `--skip-doctor`), opens the capture, collects `info`, `stats`, `passes`, `draws`, and `events`, picks a focus event automatically, loads pipeline, binding, and shader metadata, and prints a Markdown analysis skeleton. If `rdc --session` fails, it falls back to RenderDoc Python replay.

## Debugging policy

- Use RenderDoc first for rendering problems.
- Fall back to screenshots only for desktop or interface problems RenderDoc cannot cover.
- Record both the requested and the actual backend whenever a fallback happens.
- Performance conclusions require repeated measurements on matching builds and workloads.

## HZB and large-scene validation

Large-scene occlusion validation must run on the active DX12 runtime path and archive the capture alongside the validation record:

```powershell
py -3 Tools/RenderDoc/renderdoc_runner.py --target editor --backend dx12 --capture --open-capture-ui
```

What to record is listed in [Visibility and Occlusion](../large-scenes/visibility-occlusion.md). Unit tests cannot replace real DX12 capture evidence.

## Troubleshooting

| Symptom | Cause |
| --- | --- |
| `TimelineProfiler: Disabled` | The build switch is off; configure with `NLS_ENABLE_TIMELINE_PROFILER=ON` |
| `TimelineProfiler: Unavailable` | The destination is enabled but cannot initialize in this environment |
| Tracy destination unavailable | `NLS_ENABLE_TRACY` is off, or the third-party source is missing |
| Tracy connects but has no GPU data | Requires Windows/DX12, a queue with timestamp calibration support, and `--backend dx12` |
| Timeline has no GPU data | Requires the native DX12 device and graphics queue; CPU data remains valid |

## Next steps

- [Debugging and Testing](debugging.md) covers behavior regressions and CI coverage.
- [Graphics Backends and Large-Scene Features](../rendering/backends.md) covers capability queries and conservative fallback.
