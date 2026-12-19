# 编辑器工作区

编辑器界面跟随主窗口所在显示器的系统缩放。以 Windows 的 150% 缩放为例，24 点高的标签栏会占用 36 个屏幕像素。要调整菜单、文字、图标和面板的显示大小，在 Windows 的“设置 > 系统 > 屏幕”中调整“缩放”。这不会改写 Game 视图的固定分辨率设置。

编辑器与 Launcher 界面统一使用 Inter 字体（`Assets/Editor/Fonts/inter/inter-regular.ttf`，SIL Open Font License 1.1）。面板标题、组件标题与快捷键覆盖标记使用合成粗体；中文等 Inter 未覆盖的字符回退到系统 CJK 字体。

编辑器是日常工作的主界面。它和游戏运行时共用同一份引擎代码，Scene View 里的渲染结果来自同一条渲染管线，不是另一套预览实现。

![Nullus 编辑器：Sponza 场景、Hierarchy、Inspector、变换 Gizmo 与 Asset Browser](../../Screenshots/editor.png)

## 工作区构成

在 Windows 编辑模式下，最小化主窗口可以降低 CPU 占用。编辑器会等待窗口消息，超时参数为 16 毫秒，实际等待时间可能受系统调度影响。播放期间、有浮动窗口或正在拖动标签时，编辑器会继续正常轮询。

| 区域 | 作用 |
| --- | --- |
| 顶部菜单栏 | File、Edit、Assets、GameObject、Window、Tools、Help |
| 工具栏 | 图标化 View/Move/Rotate/Scale/Rect/Transform、Pivot/Center、Local/Global 与 Play/Pause/Step |
| 状态栏 | 当前项目、运行状态与提示信息 |
| Scene View | 编辑视角的视口，带 Gizmo、网格与调试绘制 |
| Game View | 运行态输出画面 |
| Hierarchy | 当前场景的对象树 |
| Inspector | 选中对象或资源的属性编辑 |
| Asset Browser | 项目资产浏览、搜索、拖放与预览 |
| Asset View | 资源预览面板，可打开材质球、模型与 Prefab 预览 |
| Console | 日志与脚本诊断 |
| Profiler | 性能分析面板 |
| Project Settings | 项目级设置 |
| UI Document Designer | 可视化编辑 UI 文档 |

面板可以停靠、浮动与拖动重排。`Window` 菜单逐个开关面板，其 `Layout` 子菜单提供 `Default`、`Tall`、`Wide`、`2 by 3`、`4 Split` 五套预设。

## 菜单

打开 `Window`，在可用命令之间移动鼠标，高亮会跟随指针切换：悬停的可用行填充菜单高亮色，标签和快捷键变为白色。禁用项保持灰色，且不会出现高亮。展开或收起 `Analysis` 时，父菜单列宽和文字大小保持不变。

每个顶级分类的下拉菜单都在自己的弹出窗口中显示，该窗口在关闭后保留，因此再次打开菜单不会重建窗口或渲染表面。

打开 `Window`，将鼠标停在 `Layout` 上或单击该行，旁边会展开布局预设。带三角图标的行都有子菜单，可以将鼠标移过菜单边缘进入下一列。右侧空间不足时，子菜单向左展开。使用键盘时，按右方向键进入子菜单，按左方向键或 `Esc` 返回上一级。

### File

- `New Scene`（Ctrl+N）、`Save Scene`（Ctrl+S）、`Save Scene As...`（Ctrl+Shift+S）
- `Build`：`Build game`、`Build game and run`、`Temporary build`、`Build Profiles...`
- `Exit`（Alt+F4）

关闭主窗口或选择 `File > Exit` 时，如果场景或 Prefab Stage 有未保存的修改，编辑器会询问是否保存。选择“取消”可继续编辑。确认退出后，编辑器会先隐藏主窗口，再关闭各个面板。

### Edit

- `Undo` / `Redo`，菜单项会带上当前操作名，例如 `Undo Move GameObject`
- `Duplicate`、`Delete`、`Select All`、`Frame Selected`
- `Preferences...` 打开 Preferences 面板，`Project Settings...` 打开项目设置，`Shortcuts...` 打开快捷键面板

### 全局 Toolbar

顶部第二行全局工具栏包含 View/Move/Rotate/Scale/Rect/Transform、Pivot/Center、Local/Global，以及 Play/Pause/Step。Scene View 自己的 overlay 不重复绘制变换工具组：`View Options` 负责 2D、Camera View、Lighting、Effects、Visibility、Gizmos 和 Options，`Draw Modes`、`Grid and Snap`、`Search`、`Transform Tools` 则是独立 overlay。

### Assets

`Import New Asset...` 打开导入对话框；`Compile shaders` 与 `Save materials` 走资产编译流程。

### GameObject

`Create Empty`、`Create Empty Child`、`3D Object`、`2D Object`、`Light`、`Camera` 在当前场景中创建对象。基础几何体归在 `3D Object` 下，`Sprite` 归在 `2D Object` 下。

### Window

`Analysis` 列出 Profiler 与 Frame Debugger，其余条目逐个开关面板，`Layout` 提供布局预设与已保存的自定义布局。

### Tools

`RenderDoc` 提供 `Enabled`、`Auto Open Replay UI`、`Open Capture Folder`、`Capture Next Frame`（F11）与 `Open Latest Capture`（Ctrl+F11）。`Tracy Profiler` 提供 `Open Tracy Profiler` 与 `Open Capture Folder`。工具不可用时，对应条目直接说明，不会展开子菜单。

### Help

`GitHub`、`Bug Report`、`Feature Request` 直接跳转到对应页面。

## 面板细节

### Scene View

拖动彩色旋转环可绕对应轴旋转物体，拖动最外圈可绕观察方向旋转。圆环侧对相机、看起来接近一条直线时，沿这条线拖动即可旋转。按住鼠标右键转动视角时，选中物体的坐标架保持可见，松开右键后可继续拖动手柄。

单击场景中的物体，确认 Inspector 显示该物体。移动编辑器窗口或展开侧栏后，仍可直接点选图像中的物体。用 `Transform Tools` 切换到 `Rotate`，选中物体上会出现旋转环。切换到 `Scale` 后，轴端会显示缩放方块。点击右上角的方向轴只会改变观察方向，当前选择保持不变。

- 按住中键拖动可平移。中键单击对象表面会把视图焦点移到鼠标指向的位置，保留当前选择。选择 `View` 工具（`Q`）后，左键拖动也可平移。`Alt` 加左键拖动会绕视图焦点旋转，`Alt` 加右键拖动可缩放。滚轮也可缩放，`F` 将选中对象框入视野。2D 模式下滚轮默认朝鼠标位置缩放，按 `Alt` 改为朝中心缩放。2D 和 3D 切换时会保留平移和缩放，回到 3D 时会恢复之前的朝向和投影。
- 在 3D 透视视图中，按住右键可转动相机，此时用 `W`、`A`、`S`、`D`、`Q`、`E` 飞行，按住 `Shift` 加速。正交视图中，右键拖动会绕焦点旋转。开启旋转锁后，相机朝向固定，右键拖动改为平移。
- 拖动箭头或平面可移动，拖动圆环可旋转，拖动方块可缩放。中心方块同时缩放三个轴。`Transform` 工具提供组合手柄。用 `Pivot` / `Center` 切换操作中心，用 `Local` / `Global` 切换坐标轴。开启 `Snap` 或按住 `Ctrl` 可按步长调整。移动时按住 `V`，可拾取选中对象上的顶点或轴心，并拖到目标顶点。`Shift+V` 可切换顶点吸附模式。松开鼠标一次提交，`Esc` 取消本次拖拽。
- 点击右上角朝向控件的轴可切到对应方向。按 `Shift` 点击或用中键点击轴会同时切到正交。点中心立方体或视角标签会在透视和正交之间过渡，并保持视图焦点和该处的显示比例。按 `Shift` 点击或用中键点击立方体可切到斜向透视，双击可聚焦选中对象。右键菜单可直接选取命名视角。
- Scene View 的工具栏和 overlay 由 overlay canvas 统一管理。从工具栏顶部条拖动可停靠到其他边缘或保持浮动。空的停靠区域会显示 ghost 落区，插入指示线会匹配被拖 overlay 的尺寸。把 overlay 拖到另一个 overlay 上会在同一容器 section 中插入到它旁边。动态面板是每侧一个全高容器，拖动其内侧边缘可调整共享宽度。它的操作条包含两个模式开关：工具栏开关把面板显示为竖向工具栏，在最小化状态下也显示为选中；最小化开关把面板收窄到最小宽度；两个开关取消选中都会展开回面板。面板模式下每个成员的底边是高度拖拽条：向上/向下拖动时从下方 chunk 借用或归还高度，最小停在下限 44px；chunk 高度随布局一起保存。chunk 列是操作条下方的一条滚动列表：面板模式下由滚轮滚动，工具栏模式显示原生竖向滚动条。超出视口的工具栏 section 会在尾部边缘显示原生滚动条，滚轮、滑块拖动和保存的偏移保持同步。停靠条是 Flex 容器，Before/After section 由 spacer 分隔，工具栏 section 是真正的 ScrollView。overlay 帧是其 section 的子元素，容器会裁剪内容。无法停靠时会显示浮动 ghost 预览。右键 overlay 可使用 `Hide`、`Collapse`、`Fold` 或 `Reset Size`。停靠在左边缘的 overlay 工具栏为每个 overlay 提供一个开关，末尾的 `...` 打开分组列表。列表顶部有 `Enable Overlays` 总开关、`Displace Window` 开关（让动态面板挤压渲染区域而不是覆盖它），以及一个 preset 下拉：显示当前应用的预设，未保存修改以 `*` 标记。每个分组标题带一个三态勾选框，可一次显示或隐藏整组；点击分组名称或折叠箭头可折叠分组，分组折叠状态独立于 overlay 布局保存。每个 overlay 行是真正的 Toggle，带可见性勾选框和 overlay 图标，可聚焦并用空格切换。悬停某一行会高亮对应的 overlay，悬停分组标题会高亮该组所有 overlay。Transient overlay 排在分组之后，点击后在鼠标位置以弹窗打开而不是停靠。输入名称后按 `Save` 可把当前布局保存为预设，`Delete` 删除当前预设。按 `` ` ``（反引号）可在鼠标位置打开该列表。`Search` 默认隐藏：从列表中启用后输入文字即可按对象名过滤视口，`Show All` 会清除过滤。停靠位置、可见性、折叠状态、尺寸、总开关/挤压开关和预设都会随 Scene View 布局保存。

### Hierarchy

在停靠的 Hierarchy 右侧空白处单击右键，将鼠标移到 `Create...` 上。子菜单可以跨过分隔线显示在 Scene View 上方，单击其中的 `Create Empty` 即可创建空对象。靠近编辑器窗口边缘时，菜单会上移或向左展开。单击菜单外部即可关闭。

Hierarchy 显示所有已加载的编辑场景，Prefab Stage 中显示 Stage 场景。每个场景标题显示名称、未保存标记和场景图标，可折叠该场景；标题菜单可激活、保存、另存或移除场景，也可追加加载 `.scene`。对象行使用组件反射图标，灰显非活动对象，并显示 Prefab 来源/Override 标记；眼睛按钮按场景切换对象可见性。

搜索会平铺列出折叠对象分支中的匹配项，并按场景分组。搜索框左侧可切换 `All`、`Name` 和 `Type`：`All` 支持 `t:Camera` 组件类型筛选及引号短语；`Name` 将输入按名称文字匹配；`Type` 将词项作为对象/组件类型筛选。多个词项必须同时匹配，结果按名称数字自然排序。选中结果后，底部显示其层级路径。

单击对象可同步 Inspector，`Ctrl` 切换单项选择，`Shift` 选择可见行范围。可用方向键、`Home`、`End` 和翻页键导航。双击对象可在 Scene View 中定位。按 `F2` 或选择右键菜单中的 `Rename` 进入行内重命名，`Enter` 提交，`Esc` 取消。

可拖动一项或多项。放到对象行中部会成为该对象的子项，放到行上缘或下缘会插入相邻位置。放到场景标题或对象树空白处会移到场景根层级末尾。整组移动可一次撤销和重做。拖动时在折叠行上悬停 0.7 秒会自动展开，拖到视口上下边缘会自动滚动，取消拖动会还原拖动前的展开状态。

工具栏的“+”按钮打开完整的 Create 菜单（与对象右键菜单的 `Create...` 共用同一棵菜单树），新建对象在 `HierarchyWindow.RenameNewObjects` 偏好开启时会定位并进入行内重命名。右击对象提供 Cut/Copy/Paste 与 Paste Special（粘贴为子项并保留本地或世界变换）、选择命令（Select All、Deselect All、Invert Selection、Select Children）、场景内查找引用、Scene Visibility 子菜单、设为/清除默认父对象（工具栏新建、背景菜单新建和粘贴会落到该父对象下），以及 Prefab 子菜单（在上下文中打开、在 Project 中选中、选中实例根、Unpack 与完全 Unpack）。在空白处右击打开背景菜单（Paste、Create、全选、全部展开/折叠）。`Ctrl+X/C/V` 剪切、复制、粘贴；`F` 定位选中对象；`Alt`+方向键和在折叠三角上 `Alt`+点击可递归展开/折叠。被剪切的对象以灰显标记，粘贴或按 `Esc` 清除标记后恢复。

每行在可见性眼睛旁还有 Picking（手）切换按钮（两者在子级状态不一致时都显示混合状态，`Alt`+点击仅作用于本对象），场景头也有同样的双切换按钮并作用于整场景，滚动时场景头会粘性置顶。右侧有镜像滚动偏移的滚动条。窗口可通过页签锁按钮锁定，锁定后不再跟随全局选择。搜索支持排除词项（`-名称`、`-t:类型`），显示结果计数，状态行显示 `Path: ...` 或多选数量，并把名称词项同步给 Scene View 的搜索过滤。工具栏的 `Filter` 按钮打开 Query Builder 条：每个过滤词是一个可编辑块（类型下拉 + 值字段，可增删），修改后会重写搜索文本。拖动列头单元格可重排列（拖动其右边界改为调整列宽），`Window/Hierarchy (New Window)` 可打开多个 Hierarchy 窗口，新建帧选重命名会路由到最后交互的窗口。默认（新版）列布局下，列头提供 Visibility、Picking、Active、Tag、Layer 列（Tag/Layer 单元格可点击行内编辑并可撤销，右击列头可开关列、拉伸 Name 列或重置布局）；开启 `HierarchyWindow.UseLegacyHierarchy` 可切换到旧版单列布局。Prefab Stage 打开时工具栏下方会出现带返回按钮与 Stage 名称的 Stage 头，且每个 Stage 独立保存展开、滚动、搜索与列状态。展开、滚动与列状态会保存在用户偏好中（搜索词与排序模式不恢复），重开窗口时恢复。

### Inspector

已赋值的二维主纹理在 Inspector 引用框中显示与项目列表相同的文件图标，包括法线贴图。混合值不显示单个对象的图标。点击纹理引用字段，打开资产选择列表。打开列表和搜索只筛选目录中的条目。选中条目时才加载赋值需要的资源。如果导入期间目录发生变化，请从刷新的列表中重新选择。当前可见的主纹理会在后台读取完成后显示文件图标。没有可用文件图标的条目显示类型图标。搜索或切换分页后，列表回到顶部。

Inspector 适配 GameObject、组件和资产目标。GameObject 头部显示并编辑 Active、Name、Static、Tag、Layer 与可用的 Prefab Apply/Revert；组件区块支持折叠、启停、Reset、Copy/Paste、Move 和 Remove。反射属性支持多选混合值、嵌套结构与数组、枚举/flags、Character、数值/向量/Rect/Bounds/Matrix、带颜色预览和 RGBA 通道编辑的 Color、LayerMask/RenderingLayerMask、Hash128/GUID/EntityId、AnimationCurve/Gradient，以及对象与场景资产 ID 的选择和清除；对象引用支持选择、清除与 Ping。Color 弹窗提供 HSV/RGBA 滑块、Hex 输入、Windows 屏幕吸管和可保存的色板预设。Gradient 在 Inspector 中显示单行预览，点击后可编辑 Blend、Fixed、Perceptual Blend 模式、颜色键、透明度键和 HDR 颜色；颜色空间沿用字段的 Gamma/Linear 元数据并保存在 Gradient 值中。Rendering Layer 名称可在 Project Settings 的 Rendering 分类中编辑，并保存在项目的 `UserSettings/editor-settings.json`。`SerializeReference` 属性可逐项编辑有效 JSON 中的嵌套对象字段和基础值，数组元素可增删；无效 JSON 会回退到带校验的多行编辑器。运行时类型名可编辑并可清空，但具体类型选择器尚未实现。自定义 `ComponentEditor` / `PropertyDrawer` 可以替换默认绘制。

字段会遵循 `Header`、`Space`、`Tooltip`、`ReadOnly`、`HideInInspector` 等反射元数据；Prefab 覆盖字段会显示标记，并提供逐字段 Revert。只读字段使用禁用底色和灰化文字，属性名也会变暗，因此不会与可编辑字段混淆；其值仍可选中和复制。

在 Hierarchy 选中 GameObject 后，Inspector 会显示对象图标、激活开关、名称、Static、Tag 和 Layer。对象头随组件列表一起滚动。多选时，名称旁显示对象数量。点击 Inspector 标签栏的锁定按钮可固定当前选择。标签菜单中的 `Data Mode` 提供 Normal、Debug 和 Debug Internal 三种模式。选择 `Search Properties` 可搜索属性，点击 `×` 关闭搜索并清除筛选。

![相机对象的 Inspector，显示对象头、Transform 三轴输入框、Camera 属性和添加组件按钮](../../Screenshots/inspector.png)

点击对象名称左侧的图标，输入关键词筛选已注册的图标并点击选中。例如，输入 `prefab` 并选择对应图标，Inspector 和 Hierarchy 都会显示新图标。保存场景或 Prefab 后，重新打开仍保留所选图标。多选时，选择图标会同时应用到所有选中对象。撤销可恢复各自原来的图标。选择 `None` 可恢复按组件自动选择图标。

勾选或取消名称右侧的 `Static` 可全选或清空当前支持的三项标记。横线表示仅开启部分标记，或所选对象的设置不一致。点击箭头可选 `Nothing`、`Everything` 或单独设置 `Contribute GI`、`Batching Static`、`Reflection Probe Static`。例如，选中两个对象并开启 `Batching Static`，两个对象都会获得该标记，各自的光照设置保持不变。编辑这三项标记会保留场景或 Prefab 中已有的旧标记位。

选中的对象有子对象时，`Change Children` 会同时更改所有后代，`Selected Only` 仅更改所选对象，`Cancel` 放弃本次更改。一次撤销即可恢复各对象原有的标记。按 Esc 或点击菜单外部可关闭菜单。

场景和 Prefab 用 `staticEditorFlags` 保存各项 Static 标记。加载旧的 `isStatic` 时，true 对应三项全选，false 对应全不选。两个字段都没有时默认全不选。C++ 中可用 `GameObject::GetStaticEditorFlags()` 读取存储的位掩码，用 `SetStaticEditorFlags()` 替换它。`GetIsStatic()` 判断当前支持的三项中是否有任意一项启用，`SetIsStatic(bool)` 同时设置这三项。标记用于记录编辑设置，勾选本身不会触发烘焙或合批。

Transform 显示相对父对象的 Position、Rotation（度）和 Scale。X、Y、Z 字母位于各自数值框内左侧，直接输入数值，或按住轴字母拖动来调整该分量，按住 Shift 微调。Scale 行标签右侧的链条按钮切换等比缩放：开启后修改任一轴会按相同比例缩放另外两轴，该开关随对象保存并支持撤销。例如，选中位置分别为 (1, 2, 3) 和 (1, 8, 3) 的两个对象，只有 Y 显示混合值。将 X 改为 5 时，两个对象原来的 Y 值都会保留。右键点击属性名或值可复制属性、粘贴相同类型的值或复制属性路径。有默认值的字段支持重置。

点击组件的箭头、图标或名称可以展开或折叠组件。拖动标题可以调整组件顺序。右键点击标题或点击三点按钮可打开组件菜单，其中包含适用的 Prefab 操作。启用开关在菜单按钮右侧。停用组件后仍可编辑其属性。

组件标题行高 24，属性行高 18，行距 2。嵌套标签每级缩进 18，空间允许时各级输入框左对齐。X、Y、Z 字母位于数值框内的左侧单元格，分别用红、绿、蓝标识。把鼠标移到 Position 的 X 上，无需点击即可看到水平双箭头。停留或拖动时指针保持该形状，移入数值框后切换为文本光标。固定属性名和轴字母保持原有颜色和背景，点击后不显示焦点框。

在 Camera 的 Clear Color 中，点击色块打开取色器，也可以直接编辑 R、G、B 三个通道。打开 Visible Layers 可查看各层的勾选状态，选择单层可切换该层，选择 Nothing 或 Everything 可清空或选中所有层。渐变编辑器的内容超出窗口时，可滚动查看后面的颜色键和透明度键。

点击枚举值或右侧箭头可打开选项列表。下方空间不足且上方更宽敞时，列表向上展开。可在长列表上滚动查看更多选项，按 Esc 关闭并保留原值。例如，在 Camera 的 Clear Mode 中选择 `Solid Color`，会写入 `SOLID_COLOR`，支持撤销。

Prefab 实例上新增的组件使用蓝色标题栏和蓝色强调名称；被删除的源组件显示为 `Component (Removed)` 行并提供 `Revert`；被覆盖的属性显示蓝色标签与左侧覆盖边线；GameObject 头部的 `Prefab` 行显示源 Prefab 名称，并提供 `Overrides` 菜单按覆盖项列出 Apply/Revert、在底部提供 Apply/Revert All，以及 `Select` 在 Asset Browser 中定位源资产、`Open` 进入 Prefab Mode。资产 Inspector 的标题带有资产类型图标。滚动到组件列表末尾，点击居中的 `Add Component` 按钮打开浮动选择器。选择器默认按分类分组，输入查询后显示扁平结果。数组元素可通过拖动其折叠行重新排序，拖动时显示插入线；单击、Ctrl 单击和 Shift 单击可多选元素，多选后可整体拖动排序，右键菜单提供 Insert Above/Insert Below、Duplicate、Move Up/Move Down 和 Delete，多选时批量复制或删除。Debug 模式显示内部字段名，并提供退出按钮。对象引用字段点击后打开可搜索的选择窗口：窗口按可用来源显示 `Assets` / `Scene` 分页，条目带类型图标，列出当前值、`None (Type)`、匹配资产与场景对象；字段右侧保留 Ping。从 Asset Browser 拖动资产或从 Hierarchy 拖动场景对象到对象字段时都会显示落点高亮并直接赋值；拖到其他对象的字段时先锁定 Inspector。

### 窗口布局

#### 面板的默认停靠位置

右键单击面板标签，或打开标签栏右侧的三点菜单，选择 `Default Dock`。设置按面板标识保存在当前用户的编辑器偏好中，跨项目使用。当前面板会留在原位。关闭面板后从 `Window` 菜单重新打开即可查看效果。

- `Panel Default` 清除自定义偏好，使用面板声明的位置。
- `Center` 使用中央文档组。`Left`、`Right`、`Top` 和 `Bottom` 优先加入相应分栏，没有对应分栏时在工作区边缘创建。
- `Floating` 使用独立浮窗。首次打开且没有可恢复的窗口矩形时，浮窗在编辑器内居中。
- `Tab With` 指定同组面板。例如选择 `Tab With > Asset Browser` 后，重新打开的 Console 会与 Asset Browser 共用标签栏。如果目标未在工作区打开，按面板声明的位置停靠。

恢复已保存的布局时，已有标签组和浮窗位置优先。使用 `Add Tab` 时，面板直接加入发起操作的标签组。固定工具栏、状态栏和不参与布局保存的临时窗口没有此菜单。

面板开发者可在 `UI::PanelSpec` 中设置 `dock`、`dockWith` 和 `floatingSize`。`dockWith` 使用目标的稳定标识。例如 Console 的 `dockWith` 为 `"asset-browser"`，`dock` 为 `UI::EPanelDock::Bottom`。`floatingSize` 以逻辑点表示，未指定的轴默认占工作区对应尺寸的 40%，并受面板大小限制。

单击标签可直接切换面板。要移动面板，按住标签并拖动，看到预览后移到目标位置再松开。要调整两个面板的宽度或高度，按住它们之间的分隔条拖动，在任一面板上松开即可结束调整。右键单击标签会打开标签菜单，右键单击面板内容则由相应控件处理。

在 Windows 上使用 DX12 时，拖动主窗口内的分隔条，面板和点击区域会跟随分隔条移动。拖动过程中，编辑器会短暂沿用上一次的渲染分辨率，文字可能略显模糊。停止拖动后，面板会按新尺寸渲染。

连续小幅调整 Scene View 的大小时，场景图像会铺满当前视口，渲染分辨率会分段更新。图像可能短暂拉伸。尺寸稳定约 120 毫秒后，下一帧会按目标分辨率渲染。单次调整或大幅改变尺寸时，编辑器会直接使用新分辨率。

双击工作区标签可最大化该面板。再次双击标签或在标签菜单中选择 `Restore`，即可回到原分栏。最大化期间，其他窗口的标签无法停靠到被遮住的分栏。主工作区只剩一个面板时，无法拖走或关闭它。固定的顶栏和底栏不计入面板数量。

在目标分栏的标签菜单中选择 `Add Tab > Inspector` 或 `Add Tab > Hierarchy`。如果主面板已打开，新标签会带有独立编号，例如 `Inspector (2)`。也可以从 `Window` 菜单选择 `Inspector (New Window)` 或 `Hierarchy (New Window)`。要对照两个对象，先选择第一个对象并锁定一个 Inspector，再选择第二个对象。未锁定的 Inspector 会切换到第二个对象。组件快捷键作用于当前获得焦点的 Inspector。保存并重载布局后，编号标签仍在原分栏中。

把资产或层级对象拖到引用字段时，只有指针下最上层窗口的当前标签接收投放。例如，从 `Hierarchy (2)` 拖动一个对象，在 `Inspector (2)` 标签上悬停直到标签切换，再将对象放到类型匹配的字段上。原来的层级插入标记会消失，目标字段会显示该对象。

把标签拖到浮窗边缘时，指针稍微越过窗口边界仍可触发整窗分栏。沿现有分栏方向投放时，先缩小离落点最近的一栏，达到最小尺寸后再缩小下一栏。例如，将两个面板拖入同一个浮窗，把其中一个标签拖到内容区右侧，松开后调整分隔条。选择 `Window > Layout > Save Custom Layout`，再从 `Window > Layout > Custom Layouts` 加载该布局。浮窗会恢复左右分栏、分栏比例、每组的标签顺序及选中的标签。

Nullus 使用可序列化的 SplitView 树和 TabStack：拖动标签到另一个叶节点的标签条会插入为标签页，拖到叶节点左、右、上、下边缘会创建分栏，拖到根窗口边缘会切分整个工作区，拖到叶节点中心或工作区外会浮动为独立窗口。拖动分隔条可调整相邻面板的像素尺寸，并受面板最小/最大尺寸约束，布局位置会对齐到设备像素网格。标签条支持未保存标记、标题截断、悬停/焦点状态、溢出滚动按钮、右侧窗口菜单按钮和中键关闭；选中标签会滚动到可见区域，关闭当前标签会回到上一次选中的标签；标签栏高 24 点，双击可切换面板最大化。拖动标签时，面板顶部 39 点都接受标签投放。拖到已有标签上按该标签的原位置插入，拖到下方的 15 点区域则追加到末尾。分栏投放区从第 39 点开始。拖动时按 `Esc` 可取消并清除预览。关闭当前标签后，焦点返回同组内重新选中的面板。关闭额外创建的 Hierarchy 或 Inspector 标签会释放该实例，加载布局时会按保存的编号重建需要的实例。标签菜单使用共享 `GenericMenu` 控件，支持启用/禁用、勾选、分隔行、子菜单、键盘导航和滚动。支持锁定的面板在标签栏显示开锁或闭锁图标，点击可切换锁定状态。点击叠层图标可切换数据模式。Inspector 的 Normal/Debug/Debug Internal 已接入该状态模型。宿主可在标签条右侧提供额外按钮，标签也支持图标通道。拖动过程中会先查询所有 Dock 窗口的落点，跨窗口拖动使用同一套预览；面板提供 `OnTabDragging` / `OnAddedAsTab` / `OnBeforeRemovedAsTab` / `OnTabDetached` / `OnTabNewWindow` 回调，面板可通过 `CanClose` 否决用户关闭、通过 `CanMaximize` 拒绝最大化，`OnDisplayWindowMenu` 与 `windowActions` 可扩展窗口菜单和标签条按钮（每个 action 带宽度、优先级、可选 `menuPath` 与 `validate` 校验），模态弹窗会抑制标签交互，系统文件拖入标签会选中该标签（浮动窗口会把文件转交编辑器导入管线），外部拖拽悬停标签 0.25 秒后会自动切换标签。资产浏览器拖出的资源由编辑器级拖拽服务统一承载，可投放到 Scene View、Hierarchy（在层级中创建对应对象）以及 Inspector 的对象引用字段（通过字段的暂存提交路径赋值），并参与 Dock 标签的悬停切换。浮动窗口内的 Dock 标签、Hierarchy、Inspector 和 Scene View 同样参与投放，坐标按浮动窗口客户区换算。多个浮动面板可以共享同一个浮动窗口的标签条，窗口分组和矩形随面板状态保存；原生浮动窗口为无边框窗口，以这棵 Dock 树的标签条作为标题栏，标签、滚动箭头、额外按钮、窗口菜单以及自绘的最小化/最大化/关闭按钮保持可点击，空白条及其双击用于移动或最大化窗口，标题栏同步未保存标记。`Window > Layout` 菜单提供 Default、Tall、Wide、2 by 3、4 Split 五个默认布局，并将用户当前 Dock 树保存到 `UserSettings/editor.docktree`。`Save Custom Layout` 会保存一个可重载的 Custom 布局，已保存的布局可以从菜单加载或删除。布局不再使用 ImGui `.ini` 文件。

要把浮窗停靠到主窗口左侧，按住浮窗的**标签**拖到主工作区左缘，出现贯穿工作区高度的分栏预览后松手。拖动浮窗标题栏的空白处可以移动窗口。Windows 下，恢复浮窗时会按最近显示器的可用区域调整大小和位置。保存的某个标签不可用时，只要原先选中的面板仍可用，就会保持选中。


项目窗口按文件夹组织源资产和子资产，支持搜索、分类、图标、拖放、对象引用选择与预览。导入完成后即可使用资产。浏览器在每帧预算内为可见条目请求缩略图，预览失败不影响资产使用。材质编辑器中未保存的修改只更新内存中的预览，保存后写入缓存。主资产与子资产的缩略图共用主工件旁的 `.info` 文件。没有工件的请求使用 `Library/AssetThumbnails/packs`。

从项目窗口开始拖动 FBX、glTF 或 GLB 模型后，编辑器会在指针移动期间准备首个模型的网格、材质和纹理。场景预览会复用已就绪的资源，并继续未完成的加载。进入 Scene View 后，青色线框标出放置点。大型模型的网格会分批显示，纹理加载完成前，部分表面可能暂时呈灰色。可以在加载过程中松开鼠标，已放置的实例会继续加载。松手前按 Esc 或移出 Scene View 可取消预览。再次拖入同一个模型时，新实例会复用仍在内存中的资源，每个实例都能独立移动和撤销。

在项目窗口打开存放 FBX、glTF 模型或 Prefab 的文件夹，无需先把资产拖入场景。对于能完整解析的资产，即使绘制项超过 64 个，编辑器也会分批加载网格、材质和纹理，再由 GPU 绘制完整的透明背景缩略图。等待期间仍可浏览其他资产。若对象图超出预览资源上限或依赖不完整，窗口会保留旧预览或类型图标，待场景提供完整资源后再尝试。

展开模型查看独立网格时，编辑器异步加载所选网格，由 GPU 离屏渲染缩略图。等待资源或渲染器就绪时，项目窗口保留已有预览或图标。缩略图保存到磁盘后，项目窗口继续使用仍驻留在显存中的对应预览。显存缓存淘汰该图或重启编辑器后，可从磁盘缓存重新加载。独立网格采用水平视角，以网格包围盒中心为目标。网格使用白色预览材质，按顶点法线显示光照与高光，并在可见表面叠加半透明黑色线框。显示缩放为 150% 时，128 × 128 的独立网格预览先在 192 × 192 的高动态范围目标中绘制，再由 GPU 缩放到 128 × 128。切换显示缩放后会为新尺寸重新生成预览。默认三维 Prefab 预览则以可渲染对象的合并包围盒为目标，从上方 20° 观察。独立网格和三维 Prefab 各使用两盏方向光，方向和强度随预览类型变化。材质球默认使用一盏方向光和较亮的环境光。同一材质在这些视图中的明暗可能不同。

在标签栏的 ⋮ 菜单中选择 `Two Column Layout` 或 `One Column Layout`。编辑器会记住布局。顶部工具栏左侧的 `+` 打开创建菜单，右侧可以搜索、按类型或标签筛选。输入查询后可用搜索框内的清空按钮移除查询。

双栏模式下，左栏显示目录树、收藏夹和已保存的搜索，右栏在当前目录的内容上方显示路径。拖动两栏之间的分隔条可以调整目录树宽度，顶部搜索框的位置保持不变。例如，打开 `Assets/Models` 后，点击路径中的 `Assets` 即可返回上一级。路径过长时，点击 `...` 可访问折叠的中间目录。单栏模式下，窗口将文件夹和资产合并为一棵以 `Assets` 为根的树。单击选中一行，双击文件夹或点击箭头可展开或折叠它。

搜索时，范围栏替代路径栏。可选范围包括 `All`、`In Packages`、`In Assets` 和 `Selected Folder`。最后一项会搜索选中目录及其子目录。宽度不足时用下拉菜单选择范围。仅切换范围不会启动搜索。搜索框支持自由文本与结构化条件：`t:`/`type:` 类型、`l:`/`label:` 标签、`a:` 范围（`assets`/`packages`/`selected`/`all`）、`i:` 导入问题（`warnings`、`errors`、`all`）、`b:` 资源包名、`glob:` 路径模式（如 `glob:"**/*.mat"`，`**` 跨目录、`*`/`?` 在路径段内）、`ref:` 引用检索（`ref:"Assets/Textures/Hero.png"` 或 GUID，列出直接引用该资产的源资产），`key:value` 与 `key=value` 等价，引号内文本保留为空格分隔的短语；同一维度多条件取并集，不同维度取交集，未识别词条保留为名称文本。清空搜索后，窗口回到搜索前浏览的目录；若搜索期间选过结果，则定位该结果的父目录并保持选中。锁定（Lock）后外部选择变化不会改变窗口位置。

项目窗口按纹理导入设置 `Alpha Is Transparency` 生成二维主纹理的静态缩略图。开启时，缩略图保留 Alpha 通道。缩放源图前，编辑器将可见像素的颜色延伸到附近的全透明区域，减少透明边缘的杂色。扩色范围最多为 31 个源像素，超出范围的像素保留原色。关闭时，缩略图仅显示 RGB，透明区域的原始颜色也会显示。例如，透明背景中存有红色的图标在关闭该设置后会显示红色背景。

默认类型的颜色纹理同时启用 `sRGB Texture` 和 `Mipmaps Enabled` 时，如果两条边都能按同一比例逐次减半到目标尺寸，项目窗口会在线性空间平均颜色，再转换回 sRGB。例如，256×256 的源图生成 128×128 的预览时，每个预览像素取自相邻的四个源像素。

底部滑杆与 Ctrl+滚轮调整图标显示尺寸：16 为列表行高，32–96 为网格图标尺寸（20–31 的滑杆值归一为 32），滚轮跨越 16/32 边界时一步跳变。静态预览图统一按 128×128 目标框生成，与显示缩放无关：普通纹理按较小轴比等比缩放或保留源尺寸（每轴下限 2），Sprite 子资产只取自身矩形，小图整数倍放大，材质球体保留真实粗糙度等表面参数，音频显示按声道分带的橙色波形。标签写入资产元数据的规范键并与旧拼写兼容读取，保存的搜索带有稳定标识且可从旧格式迁移。在标签栏的 ⋮ 菜单中，使用 `Hide Package` 隐藏或恢复单个包，使用 `Show Hidden Packages` 查看已隐藏的包。按 `Ctrl+K` 或从 Window 菜单打开 Quick Search，输入关键词筛选资产。列表最多显示 64 条结果。输入 `t:Audio Hit` 可查找名称或路径中包含 Hit 的音频，波形预览就绪后显示在名称旁。同一文件中名称相同的不同子资源分别列出。主纹理先显示导入时生成的文件图标。普通搜索中，源文件不超过 16 MiB 的二维主纹理优先使用纹理对象，尚未加载时会在后台请求。更大的源文件和音频使用静态预览。结果在视区内停留约 0.2 秒后，搜索窗口会优先请求选中项的完整预览。预览可用时会自动替换图标。滚出视区的条目停止补取，关闭窗口会释放搜索订阅。按上下方向键选择时，列表自动滚动到选中项。按 Enter 打开，按 Esc 关闭。项目为 Git 仓库时，卡片右上角显示 VCS 状态徽标（M/A/D/R/?）。

用方向键移动选择，按住 Shift 扩展或缩小选区。单栏浏览时，左右键可以折叠或展开文件夹和主资产。Page Up 和 Page Down 翻页时尽量保持当前列。调整面板宽度或缩略图大小后，原来位于视口顶部的条目会尽量保持可见。通过 Inspector 定位子资产时，面板会展开对应源文件并滚动到目标。

搜索框支持组合条件，例如 `l:"Day time" b:"UI icons"` 同时按标签和资源包筛选。清空搜索框会移除当前筛选。保存的搜索保留搜索范围，选择 All 会同时搜索项目资产和可见的包。

在网格中，点击主资产右侧的圆形箭头可展开或折叠子资产。每行子资产的预览共用一条带阴影的圆角背景，名称显示在背景下方。右侧的凹口和下一行左侧的尖角表示同一组仍在继续。展开模型时，自动生成的 HLOD 代理排在普通子资产之后。非纹理预览就绪后，名称旁会显示类型图标。选中条目时，预览和名称分别高亮。列表视图用缩进表示层级。

底部条显示所选资产的文件路径（不含子资产键），祖先段使用文件夹图标、末段使用资产自身图标；只有搜索时才按路径段拆成多行。

### Console

收集编译诊断、资产导入错误、脚本日志与运行时错误。日志接口在 [脚本 API 参考](../scripting/api.md) 中说明。

### Profiler

需要相应构建开关才能显示实时数据。启用方式与读数解释见[性能分析与图形调试](../quality/profiling.md)。

### Icon Browser

`Window > Icon Browser` 是开发调试窗口：按 ID/tag/alias 搜索，预览尺寸档位、交互状态与 Dark/Light 图标主题，过滤 Missing/Unused，查看纹理 generation 与加载诊断，并支持 `Reload editor icons` 热重载。运行时不读取 `Tools/Icons` manifest。

## 面板与脚本扩展

项目内的编辑器脚本可以注册自定义 Inspector、工具窗口与菜单项，注册结果会出现在 `Window` 和 `Tools` 菜单下。写法见[编辑器脚本扩展](../architecture/editor-extensions.md)。

## 下一步

- [视口操作与快捷键](interaction.md)：把常用操作变成肌肉记忆。
- [编辑器与项目设置](settings.md)：配置渲染、缓存与用户偏好。
