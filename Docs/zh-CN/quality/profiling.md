# 性能分析与图形调试

性能工作分两层：先用 CPU/GPU 时间定位到具体阶段，再用抓帧工具看资源与状态。本页给出 Nullus 的标记接口、抓取方式与判读顺序。

## 共享性能标记

引擎与编辑器代码通过统一 facade 打标记，而不是在各调用点写工具特有调用。

| 宏 | 用途 |
| --- | --- |
| `NLS_PROFILE_SCOPE()` | 以调用函数名作为事件名 |
| `NLS_PROFILE_NAMED_SCOPE("名字")` | 使用自定义显示名 |
| `NLS_PROFILE_REGISTER_THREAD("名字")` | 线程入口处注册线程名 |
| `NLS_GPU_PROFILE_SCOPE(nativeCommandBuffer)` | GPU 命令录制范围 |
| `NLS_GPU_PROFILE_NAMED_SCOPE(nativeCommandBuffer, "名字")` | 带自定义名的 GPU 范围 |

```cpp
void Editor::Core::Editor::Update(float p_deltaTime)
{
    NLS_PROFILE_SCOPE();
    // 需要测量的工作
}
```

线程名注册会把名字写入共享作用域事件，并转发给 Tracy，使抓取连接之前线程轨道就已命名。未注册线程会得到稳定的 `Thread <id>` 回退名。

RHI 代码应优先使用 `RHICommandBuffer::BeginGpuProfileScope()` / `EndGpuProfileScope()`，由后端决定如何桥接。

## 构建开关

| 选项 | 默认 | 作用 |
| --- | --- | --- |
| `NLS_ENABLE_PROFILING` | `ON` | 共享性能标记行为 |
| `NLS_ENABLE_TRACY` | `OFF` | Tracy 目标端 |
| `NLS_ENABLE_TIMELINE_PROFILER` | `OFF` | 编辑器内置 Timeline Profiler |
| `NLS_BUILD_TRACY_PROFILER` | 跟随 `NLS_ENABLE_TRACY` | 构建 Tracy GUI 工具 |

三个开关默认全关时，打了标记的代码仍然可以正常构建与运行，只是没有输出目标。

## Tracy

Tracy 提供 CPU 与 GPU 时间线。Windows 上启用后，DX12 命令缓冲桥会携带原生命令队列：每个可分析的直接队列与计算队列创建一个上下文，拷贝队列只在设备报告拷贝队列时间戳支持时才创建。队列校准失败只会让该队列无数据，不会禁用其它队列或 CPU 作用域。

编辑器构建会把三个工具可执行文件部署到 `App/<platform>_<config>_Runtime_*/Tracy/<version>`，与 `Editor.exe` 同目录，保证协议版本匹配。同一份工具也通过 `Tools > Tracy Profiler` 菜单暴露：可以查看解析出的路径、启动 GUI、打开抓取目录。

编辑器每个编辑器帧发送一个 CPU 帧标记；DX12 命令列表提交批次推进对应的 GPU 上下文，因此一次抓取里 CPU 作用域与 GPU pass 时间出现在同一时间线上。

### 无界面抓取

```powershell
tracy-capture -o Build\Tracy\capture.tracy -f -s 30
App\Win64_RelWithDebInfo_Runtime_Shared\Editor.exe --backend dx12 path\to\Project.nullus
tracy-csvexport --truncated_mean=95 Build\Tracy\capture.tracy > Build\Tracy\cpu-total.csv
tracy-csvexport -e --truncated_mean=95 Build\Tracy\capture.tracy > Build\Tracy\cpu-self.csv
tracy-csvexport -g Build\Tracy\capture.tracy > Build\Tracy\gpu-events.csv
```

先启动抓取再启动 Editor，期间触发目标负载（包括 Play 模式），并只比较构建、项目、场景、后端与帧数都匹配的抓取。

### 判读顺序

1. 用 CSV 导出按 CPU total / self 与 GPU pass 时间排序；
2. 需要调用栈或帧关联时用 Tracy GUI；
3. Tracy 定位到具体 pass 或队列后，再用 RenderDoc 看绘制、着色器与资源细节；
4. 需要编辑器内即时观察 DX12 GPU 时间线且不想连接 Tracy 时，使用 Timeline Profiler。

对稳定态的编辑器或 Play 测量，应在启动与资产恢复完成之后再附加 Tracy；只有测量目标就是启动过程时才从头抓取。

## Timeline Profiler

### 托管 Deep Profile

重新编译项目脚本后，打开 **Window > Analysis > Profiler**，启用 **Deep** 和 **Record**，再进入 Play。停止录制后按类名或方法名搜索，例如递归调用六次的方法会记录六个独立样本。**Managed** 模块显示该帧保留下来的托管调用数。关闭 Deep 后不再创建这些样本。

标准构建会在 EngineScripts、GameScripts 和 GameScriptsEditor 的 IL 中加入入口及 finally 退出采样，保留可移植 PDB。异步方法与迭代器按每次状态机执行分段，等待期间不占用线程采样栈。静态初始化器、非托管回调入口、无方法体的声明、框架和外部预编译库不插桩。旧脚本程序集需要重新构建。Deep 还会抓取原生调用栈，适合短时间录制。

### 专项计数器

录制时，实际收到数据的分类自动出现在模块列表。Audio 显示当前会话播放声部及输出状态。Physics 与 Physics 2D 显示已创建世界的刚体、形状、关节和上次步进耗时。Jobs 显示任务图工作线程及排队和运行任务。UI、UI Details 来自发布的绘制快照。Asset Loading 统计资产导入与 Prefab 阶段的毫秒增量。没有采样时图表留空。

### 录制与查看

编辑器注册了一个可停靠的 `Profiler` 面板，面板本身就是 Timeline 目标端：`NLS_PROFILE_SCOPE()` 记录的作用域直接进入面板的保留帧缓冲，不再经由单独的 sink 中转。面板的组织方式与 CPU Usage 模块的惯例对齐：

使用顶部工具栏控制录制、浏览帧、清空、加载或保存数据。**Clear on Play** 在进入 Play 时清空历史。图表下方的工具栏用于选择详情视图。

打开 **Window > Analysis > Profiler**，点 **Record** 开始采集。停止后可浏览最近 120 帧。点 **Current** 清除高亮区间并跟随最新帧。

在 Profiler 左上角打开 **Profiler Modules** 下拉菜单，勾选或取消 **Highlights** 和各个模块。选择 **Configure** 可以用上下箭头调整顺序，输入模块名和计数器分类后点击 **Add Counter Module** 添加自定义模块，或用 **Remove** 删除自定义模块。**Done** 返回列表。**Restore Defaults** 会在确认后删除自定义模块并恢复默认排序。按 Esc 或点击菜单外部即可关闭。

固定区、普通图表、详情和 Captures 列表各自独立滚动。内容超出可视区域时，右侧会显示可拖动的滚动条。将鼠标放在 Timeline 轨道上滚动可缩放时间轴，放大后可拖动底部横向滑块查看其他时间段。点击 **Reset Timeline** 恢复完整时间范围，横向滚动条随之隐藏。

CPU 摘要和 FPS 估算使用最早作用域开始到最晚作用域结束的时间跨度。GPU Usage 只显示当前采样中已解析的 GPU 时间戳跨度，结果可能延迟到达。GPU 详情还可显示 CPU 提交区间。Bottlenecks 显示最长 CPU 作用域，FileIO 和计数器模块在模块名下标明当前序列。

点击模块名旁的 **Pin** 将模块移到独立滚动的固定区，点击 **Unpin** 解除固定。上限为四个，暂时禁用的模块仍占用固定名额。依次固定 Memory 和 GPU Usage，关闭再启用 Memory 后，它仍位于 GPU Usage 上方。拖动水平分隔条可调整固定区和普通图区的高度。打开 **Captures** 后，可以拖动右侧边界调整宽度，或按文件名搜索捕获目录中的 JSON 文件。固定顺序和分区尺寸写入编辑器偏好设置。

**Highlights** 的两条轨道使用同一帧序号。目标可选 30、60、72、90 或 120 FPS，默认 60 FPS，选择会保存在编辑器偏好设置中。超过目标帧时长的 CPU 作用域跨度显示红色，已解析的 GPU 时间戳跨度显示黄色。深色空格表示缺测。例如，21 ms 的 GPU 跨度在 60 FPS 时标黄，改成 30 FPS 后不再标黄。点击色块会选中该帧并打开 Bottlenecks。这里显示的是 Nullus 已采集的时间跨度，包含作用域之间的间隙。

**CPU Usage** 面积图按线程角色堆叠。同一线程的嵌套或交叠区间只计算一次，不同线程的时长相加，所以堆叠总高可能超过帧的墙钟时长。点击图例中的线程名可以隐藏或恢复该层。白色竖线标出当前帧。时间线中足够宽的块会显示采样名和时长。

点击模块名打开详情。例如，点击 Rendering 的一列，再按住 Shift 点击 CPU 图中较晚的一列，两张图会高亮同一区间。点 Bottlenecks 可查看区间统计，点 **Clear Range** 恢复全部历史。普通单击选中一帧并清除区间。计数器模块可以在详情区切换绘制的序列。

详情工具栏用于切换视图，搜索按采样名称匹配且忽略大小写。

| 视图 | 内容 |
| --- | --- |
| Timeline | 按线程分泳道、按深度分行的时间线块；块宽正比于持续时间，悬停显示名称与时长，点击块选中该作用域实例。Zoom In/Out 缩放可见时间窗，Pan Left/Right 平移，Reset Timeline 复位；鼠标滚轮以当前窗口为中心缩放，拖拽泳道直接平移；缩放较小时同时显示相邻保留帧的上下文泳道，点击可切换到该帧。 |
| Hierarchy | 按父路径聚合的树形行，列为 Total %、Self %、Calls、Total ms、Self ms（百分比相对该线程的帧墙钟时长）；表头可点击排序（Total/Self/Calls/Name 与升降序）、拖拽列间分割线调整列宽，双击行折叠/展开子树，另有线程过滤；搜索时保留匹配行的祖先。折叠状态与列宽写入 EditorPrefs。 |
| Raw Hierarchy | 不聚合的逐实例行（按起始时间排列），点击选中具体实例。 |
| Inverted Hierarchy | 自底向上聚合：根为叶子样本，子节点为其调用者，适合从某个热点反查完整调用链。 |
| Flat | 按名称跨线程聚合的排行：Total、Self、占比、调用次数、最大实例时长、涉及线程数。 |
| Bottlenecks | 保留范围内帧时间的均值/最大值/四分位分布、选中帧主线程忙碌率与最慢样本、跨帧 Top 标记排行；柱图按主线程利用率着色（绿<50%、黄<85%、红≥85%），点击柱选帧，Shift+点击扩展帧范围（范围同时作用于下方主图表的高亮与本页统计）。 |
| GPU Usage | 帧汇总（GPU 忙时/窗口/事件数/最长事件）、按名称聚合行，以及逐实例事件列表（序号/名称/相对起时/时长/深度）；点击事件显示详情（起时/总时长/自时间/深度、同名聚合、直接子事件钻取）。已解析时区段为 GPU 执行时间戳，未解析时为 CPU 提交时刻。 |
| FileIO | 本帧资产管线阶段耗时（毫秒）：编辑器持有一份长驻 PerformanceStageStats 捕获，导入工作线程经 token 传播记录阶段，Editor 每帧把增量以 FileIO 类别计数器提交给面板。 |
| Screenshots | 捕获目录（默认项目 `Logs/ProfilerCaptures`）下的 PNG 截图列表（名称/大小/时间）；详情工具栏 Capture 按钮在下一帧回读当前 Game 视图后缓冲并编码为 PNG 落盘。无界面验证可用 `--editor-validation-screenshot-output <path>` 在启动后数帧时自动写出一张截图（与 `--editor-validation-trace-frames` 组合可同时限定运行帧数）。 |
| Memory Snapshot | 两次跟踪分配快照之间的差分（总量增量、分类增量、最大的新增分配标签/大小/类别/线程）；详情工具栏 Snapshot 按钮捕获快照，第二次捕获后对比上一次。 |

作用域事件由 Profiler 门面统一打时间戳并携带线程角色（Main/Render/Job/Scripting/Loading）；未声明角色的线程按名称启发式归类（Main Thread、Render Thread、Job*、*Import*/*Worker* 等）。

渲染计数器由 `RendererStats::EndFrame` 按帧提交（Batches Count、Instances Count、Triangles Count、Vertices Count，类别 Render），显示在帧摘要行下方；计数器经门面分发给声明了计数器能力的目标端，面板按「名称+类别」同帧去重。FrameGraph 瞬态池遥测（缓存纹理/缓冲字节、复用次数与复用率，类别 Rendering）由编辑器每帧经 `DriverResourceAccess::GetTransientPoolDiagnostics` 提交，其中计数器模块视图可直接查看。

已解析 GPU 时间：DX12 与 Vulkan 命令缓冲在录制 GPU 作用域时写入自有的按设备/队列共享的时间戳查询环（2048 索引），后续录制时经回读解析（DX12 为 `ResolveQueryData` + 自有围栏两帧流水线；Vulkan 为查询可用性探针），完成后通过 `Profiler::SubmitResolvedGpuSpan` 发射，面板 GPU Usage 视图优先展示已解析执行区间（无解析数据时回退到 CPU 提交时刻区间）。DX12 用 `GetClockCalibration` 做 GPU/CPU 时钟配对；Vulkan 以提交前后的 CPU 时钟与专用时间戳配对校准，绝对时刻存在提交延迟量级的近似误差，持续时间本身不受影响。PhysX 桥接：`PhysicsWorld` 初始化时安装 `PxProfilerCallback`，区段转发为 Profiler 作用域、`recordData` 转为 Physics 类别计数器（SDK 未启用 profiling zones 的构建中无事件）。F9 快捷键（`profiler.toggle-recording`，绑定见 `EditorShortcuts.inputactions`）全局切换面板录制。

Flow 事件：`Profiler::SubmitFlowEvent(name, fromThread, toThread)` 由门面打戳并分发给声明 CPU 作用域能力的目标端，面板按帧密封并在 Timeline 中以连接线+端点绘制。TaskGraph 在任务开始执行时对每个前置依赖发射 Flow（前置任务的执行线程 → 当前线程），JobQueue 在组完成时记录完成线程、执行起点对跨线程前置依赖发射 Flow（组名 → 完成线程 → 当前线程），跨线程依赖边采用跨线程完成事件的语义。

Deep Profile 与调用栈：详情工具栏 `Deep: On/Off` 开关经 `Profiler::SetDeepProfileEnabled` 打开后，门面在每个作用域入口同步捕获并符号化调用栈（经既有 `Debug::StackTrace` 异步解析线程，Windows 下含模块/符号/文件/行号），栈随作用域事件进入保留帧；选中样本的详情区以 `callstack-N` 行展示。栈捕获开销显著，仅适合短时诊断捕获。`CaptureProfilerCallStack(maxFrames, skipFrames)` 也可供子系统直接使用。

跟踪分配器与内存快照：`NLS::Base::AllocationTracker` 注册表记录经 `TrackingAllocator<T, Category>` 或手动 `TrackAllocation/TrackDeallocation` 的分配（指针/大小/类别/标签/线程/时刻），`CaptureSnapshot` 产出自洽快照，`DiffSnapshots` 给出新增/释放记录与分类增量。编辑器每帧提交跟踪总量计数器（Memory 类别）；Profiler 的「Memory Snapshot」视图用 Snapshot 按钮连续捕获两次后展示分类增量与最大的新增分配。跟踪为显式接入：未启用 AllocHook 时未接入的分配不出现在快照中（注册表内部容器使用默认分配器，不自我递归）。在此之上，`UnifiedMemory`（`Runtime/Base/Profiling/UnifiedMemory.*`）是引擎统一分配入口：带分类与标签的 `Allocate/Deallocate/Reallocate`（含对齐分配与每类别统计）、推式 `FrameArena`（整块登记进注册表），`TrackingAllocator` 已改走该系统；JobQueue 组内数组与瞬态资源池条目数组已接入，实时快照可看到 Jobs/Rendering 类别内存。Debug CRT AllocHook（`Runtime/Base/Profiling/CrtAllocHook.*`）是全量兜底网：设置环境变量 `NLS_TRACK_ALLOCATIONS` 后 Editor/Game 启动时安装，钩子按请求号计数安装后的全部 CRT 分配，快照时沿调试堆块表枚举存活块（逐块经 `_CrtIsMemoryBlock` 校验指针/大小/请求号）并以 Unknown 类别合流到同一快照与差分，退出时输出存活块泄漏摘要；块头不含线程号（记 0）。走 CRT 的第三方分配同样被捕获并归为 Unknown；不经 CRT 堆的分配（`VirtualAlloc`/自定义堆）仍不可见。对象级注册（`RegisterTrackedObject`/`UnregisterTrackedObject`）进一步记录对象身份、类型/名称、类别、登记大小与引用边，`CaptureTrackedObjects`/`DiffTrackedObjects` 给出按指针差分的对象快照，并有 `Tracked Object Count` 计数器；首个采用者是 `NLS::Object` 注册表（构造/析构与 ID 分配点登记，注册表内部容器已改走跟踪分配器，Engine 类别），符号解析线程队列同样已接入。GPU 资源管理器已接入（TextureManager/MeshManager/MaterialManager/ShaderManager 的注册/注销/移动钩子，类别 Rendering）：纹理按宽高与位深估算大小并引用其 RHI 纹理，网格统计全部 LOD 的顶点/索引字节并引用各 RHIMesh，材质引用其 Shader 与当前可解析的纹理，着色器按对象大小登记。反射模块与诊断表、材质活注册表与实例表、资产加载遥测队列等 TU 内部静态容器同样已迁移。跟踪容器类型集中在 `Runtime/Base/Containers/`（`Vector/Deque/Map/Set`，派生自标准容器并绑定类别），使用点写作 `NLS::Vector<T, NLS::Base::AllocationCategory::X>`；`UnifiedMemory` 内置 64B~4KB 的 size-class 空闲块池，释放后同尺寸分配优先复用，减少通用堆碎片与系统分配次数。资源管理器基类（`AResourceManager`）的记录与索引四表、动画程序注册表、运行时资产数据库索引与资产类型注册表描述符表同样已迁移；有序映射由 `Containers/OrderedMap.h` 提供，DX12 描述符与回读隔离队列同样已迁移。编辑器缩略图缓存与预览回读队列同样已迁移。模块管理器记录表同样已迁移。模块作用域的撤销/清理/异步回调队列同样已迁移（析构已外置定义）。扩展请求缓存与诊断队列、运行时扩展服务标识缓存、内容源挂载表、GameObject 子节点列表、产物写入载荷与资产类型描述符内部向量同样已迁移；`NLS::Vector` 提供跨分配器转换构造/赋值与相等比较，字节载荷接口以 `std::span` 收口。ECS 世界存储（槽位/场景/原型/资源/访问计数）、查询匹配缓存与 Chunk 列、Archetype 签名/类型/块列表同样已迁移；含成员容器的类须保证析构外置定义，避免旧 TU 的隐式析构以错误分配器释放跟踪缓冲。资源管理器基类内部表、运行时资产数据库索引、MeshRenderer 与 PhysicsCollider 成员、RDG 校验/别名规划结果以及 ProfilerPanel 自身帧/快照存储同样已迁移（注：带 `CLASS`/`GENERATED_BODY` 的头文件须保持行数中立的包含替换，否则生成代码行号锚点失效）。对象登记大小为所有者上报值，不计入分配总量。Profiler 的 Memory Snapshot 视图已升级为完整的内存检查面：Unknown 类别占比（迁移覆盖率仪表）、按类型分组并可单选的对象列表、两次捕获之间的对象差分，以及选中对象的出边/入边引用检视（无法在捕获中解析的目标显示为未解析地址）。

点击任意行或块后，详情区显示选中样本：名称与线程、相对帧起始的偏移、总时长与自时间、深度，以及该名称在所属线程/整帧的累计时间与实例数；详情区末尾始终给出本帧最慢作用域。

Save Capture 把全部保留帧写为 Chrome trace JSON（与 `--editor-validation-trace-frames` 的流式导出同一格式，可直接在 Tracy 或 Chrome `chrome://tracing` 中打开；导出包含线程名与帧边界标记）。Load 或左侧 Captures 列表（项目 `Logs/ProfilerCaptures/*.json`，按修改时间倒序）可把保存的抓取重新载入面板，帧、线程名与嵌套深度均可恢复。Clear on Play 打开时，Play 事件会清空保留帧，与 Console 的 Clear on Play 行为一致。面板状态行会单独报告 Tracy 是否已连接；GPU 执行时间线仍通过 Tracy 的 DX12 GPU 上下文查看。

视图模式、Clear on Play、层级排序与 Captures 面板开关会经 EditorPrefs 持久化（编辑器启动时由 SetupUI 恢复），把视图选择与排序写入编辑器偏好。

Timeline Profiler 的 GPU 支持需要原生 DX12 设备与图形队列已初始化。CPU 作用域在 GPU 不可用时仍然有效。

## GPU 范围与队列

- 只有声明支持 `ProfilerCapability_GPUScopes` 的目标端会收到 GPU 事件；
- DX12 后端把 GPU 作用域桥接到 Timeline Profiler 的 D3D12 时间戳分析器（需要 `NLS_ENABLE_TIMELINE_PROFILER=ON`）或 Tracy 的 DX12 上下文（需要 `NLS_ENABLE_TRACY=ON`）；
- 其它后端保留 CPU 性能分析，并报告 GPU 作用域不可用。

## RenderDoc

渲染问题的首选工具是 RenderDoc。运行时会探测以下位置：`RENDERDOC_PATH`、`%ProgramFiles%\RenderDoc`、`%ProgramFiles(x86)%\RenderDoc`、`PATH`。未安装时应用正常运行，抓取动作不可用。

### 应用内操作

| 操作 | 位置 |
| --- | --- |
| Queue 下一帧抓取 | `Tools > RenderDoc > Capture Next Frame`（F11） |
| 打开最近抓取 | `Tools > RenderDoc > Open Latest Capture`（Ctrl+F11） |
| 打开抓取目录 | `Tools > RenderDoc > Open Capture Folder` |
| 自动打开 Replay UI | `Tools > RenderDoc > Auto Open Replay UI` |

### 命令行

```powershell
Editor.exe --renderdoc MyProject.nullus
Editor.exe --capture-after-frames 60 MyProject.nullus
Game.exe --renderdoc
Game.exe --capture-after-frames 120
Editor.exe --backend dx12 --renderdoc MyProject.nullus
```

### 环境变量

| 变量 | 作用 |
| --- | --- |
| `NLS_RENDERDOC_ENABLE=1` | 启用 RenderDoc |
| `NLS_RENDERDOC_CAPTURE=1` | 启动时排队一次抓取 |
| `NLS_RENDERDOC_CAPTURE_AFTER_FRAMES=N` | 第 N 帧后抓取 |
| `NLS_RENDERDOC_CAPTURE_DIR=<path>` | 自定义抓取目录 |
| `NLS_RENDERDOC_CAPTURE_LABEL=<name>` | 抓取文件标签 |
| `NLS_RENDERDOC_AUTO_OPEN=1` | 抓取后自动打开 Replay UI |

命令行参数优先于环境变量，环境变量优先于默认值。

### 抓取输出位置

| 目标 | 目录 |
| --- | --- |
| Editor | `<project>/Logs/RenderDoc/Editor/` |
| Game | `<project>/Logs/RenderDoc/Game/` |

仓库的运行器会在其下再加一层后端名，例如 `TestProject/Logs/RenderDoc/Editor/dx12/`。输出目录优先级是 `--capture-dir`、`NLS_RENDERDOC_CAPTURE_DIR`、项目默认值。

### 运行器

```powershell
py -3 Tools/RenderDoc/renderdoc_runner.py --target editor --backend dx12 --capture --open-capture-ui
```

运行器默认使用 `auto` 启动模式，在 DX12 下可调用 `renderdoccmd capture`；它会在 `App` 下定位可执行文件、默认把 Editor 项目设为 `TestProject/TestProject.nullus`、把抓取写入 `<project>/Logs/RenderDoc/<target>/<backend>`，并在抓取后报告确切的 `latest_capture` 路径。

### 抓取分析

```powershell
py -3 Tools/RenderDoc/rdc_analyze.py TestProject/Logs/RenderDoc/Editor/dx12/editor_dx12_DX12_frame2.rdc
py -3 Tools/RenderDoc/rdc_analyze.py path\to\capture.rdc --focus-eid 66
py -3 Tools/RenderDoc/rdc_analyze.py path\to\capture.rdc --json-out Build\RenderDocAnalysis\capture.json
py -3 Tools/RenderDoc/rdc_analyze.py path\to\capture.rdc --skip-doctor
```

分析器会运行 `rdc doctor`（可用 `--skip-doctor` 跳过）、打开抓取、收集 `info`、`stats`、`passes`、`draws` 与 `events`，自动选取采样焦点事件并加载管线、绑定与着色器元数据，最后打印 Markdown 分析骨架。若 `rdc --session` 失败，会回退到 RenderDoc Python replay。

## 调试策略

- 渲染问题优先使用 RenderDoc；
- 只有 RenderDoc 无法覆盖的桌面或界面问题才退回截图；
- 发生回退时记录请求的后端与实际的后端；
- 性能结论必须来自匹配构建与匹配负载的重复测量。

## HZB 与大场景验证

大场景遮挡验证必须在当前 DX12 运行时路径上进行，并把抓取产物与验证记录一起归档：

```powershell
py -3 Tools/RenderDoc/renderdoc_runner.py --target editor --backend dx12 --capture --open-capture-ui
```

需要记录的内容见[可见性与遮挡剔除](../large-scenes/visibility-occlusion.md)。单元测试不能替代真实 DX12 抓帧证据。

## 常见问题

| 现象 | 原因 |
| --- | --- |
| `TimelineProfiler: Disabled` | 构建开关关闭，需要 `NLS_ENABLE_TIMELINE_PROFILER=ON` |
| `TimelineProfiler: Unavailable` | 目标端已启用但当前环境无法初始化 |
| Tracy 目标端不可用 | 未启用 `NLS_ENABLE_TRACY`，或第三方源码缺失 |
| Tracy 连上但没有 GPU 数据 | 需要 Windows/DX12、队列支持时间戳校准，并以 `--backend dx12` 启动 |
| Timeline GPU 无数据 | 需要原生 DX12 设备与图形队列已初始化；CPU 数据仍然有效 |

## 下一步

- [调试与测试](debugging.md)：行为回归与 CI 覆盖。
- [图形后端与大场景特性](../rendering/backends.md)：能力查询与保守回退。
