# UI 系统概览

Nullus 的 UI 是保留模式的：文档描述元素树，运行时按树构建实例、布局并生成绘制快照。UI 既可以画在屏幕上，也可以贴在世界空间的物体上。

保留渲染器按“元素身份 + 序号”为每个批次建立稳定键。键与几何都没有变化的批次会跨帧保留其命令、页内区间以及 shader/clip 表项；只有变化的批次会追加到常驻页。当废弃区间超过存活区间时会对页做压缩整理。批次哈希与命令转换在引擎有界 JobSystem 可用时并行执行，否则退化为串行。GPU 侧动态缓冲遵循同一页布局代次：页代次与容量未变化时只上传追加的顶点/索引尾部，遇到底层重置、页压缩或缓冲重建才退回整段上传。

元素网格生成同样并行。`UIElement::BuildDrawSnapshot` 携带一次拆分预算：第一个节点数达到 32 的子树会把各子子树分别画进独立快照并提交到 JobSystem，随后按绘制顺序合并。合并时按矩形重映射 clip 索引、平移顶点/索引区间，并重定位文本 run 的批次锚点，因此 z-index 顺序和文本插入位置与串行遍历完全一致。`UIPaintSchedule::Serial` 强制留在调用线程，供测量与确定性检查使用；`Auto` 是文档、面板和宿主默认使用的模式。`UIDrawSnapshotDiagnostics::parallelPaintJobCount` 报告本帧调度了多少个子树任务。

`VisualPanel` 会缓存整帧结果。当树没有布局、绘制或样式变化，表面尺寸与 DPI 未变，字体图集身份与内容代次一致，且没有进行中的样式过渡或依赖时间的绘制（例如闪烁光标）时，直接复制上一帧快照并设置 `PanelFrameStats::snapshotReused`，不再解析样式、重跑 Yoga 或重新三角化。干净的树也会跳过整个样式通道；`stylePassCount` 表示本帧是否解析了规则，`paintPassCount` 表示是否重建了几何，`dirtyNodeCount` 统计帧开始时仍为脏的节点数。`MarkPaintDirtyForElement` 只记录后代绘制变化，不声称祖先自身几何变化，因此叶子控件仍能使整帧缓存失效。

一帧会持续布局直到树不再增长。几何回调可能在布局过程中构建内容——虚拟化网格在得知视口后添加自己的行——而这些内容还没有任何布局框。因此 `VisualPanel` 先清除本次布局即将满足的脏标记，再执行布局，并在布局本身产生新工作时重复，直到达到有上限的次数。若回调添加的内容没有经历这次补布局，它们会以零尺寸绘制，直到某个无关输入触发下一帧才显示出来。

文本测量读取字体面的度量，而不只依赖图集已光栅化的字形。`MeasureTextWidth` 在字形已存在时返回光栅化（或烘焙）字形的存储 advance，否则读取字体面的度量——这些数值与光栅化会存储的一致，且不会分配图集单元。因此宿主首帧即使尚无任何字形，也能正确居中和换行；只有在没有注册字体面且图集中也没有该字形时才返回零。

面板默认保留根节点。实现 `BuildContent(width, height)` 创建控件。首次显示、尺寸变化或结构失效时，框架调用该方法。返回空根节点会清空当前内容，下次更新时重试。操作改变控件结构时调用 `MarkContentDirty()`。面板开关、焦点、名称、停靠方式、锁定、数据模式和样式表变化会自动使内容失效。

在 `PrepareContent()` 中处理异步任务，并在框架判断是否重建前声明外部数据依赖。例如，`ObserveContent(model.Revision(), filter)` 按调用顺序跟踪上次的值。请按稳定顺序提供可比较的值，大型集合优先使用模型版本。跟踪值的数量变化也会使内容失效。嵌入子面板时，父面板可通过 `ObserveContent(child.SynchronizeContent())` 跟踪子面板变化。

在 `UpdateContent(root, width, height)` 中更新现有控件。通过控件接口修改标签或图片后，框架负责布局与绘制。在此调用 `MarkContentDirty()` 会触发本次更新中的重建。在 `BuildContent` 内提出的失效请求会保留至下一次更新。

在虚拟化列表中，可以调用 `parent.InsertChild(index, std::move(child))` 插入刚进入视口的行。索引从 0 开始，等于子节点数量时插入到末尾。父节点接管新行，已有兄弟节点保持挂载。直接修改已挂载的树后，调用 `VisualTree::RefreshRegistry()` 更新身份索引。通过 `Panel::UpdateContent` 修改行时，面板会在布局变化后更新索引和输入目标。

脏帧还会复用逐元素绘制块。每个元素缓存自己直接产生的几何——背景、边框、`OnPaint` 内容、焦点环和文本 run，但不含子元素——键由绘制版本与继承的 clip、透明度、变换、布局原点、表面矩形、深度和遮罩栈组成。兄弟元素变化时，未变化的元素直接追加缓存块而不重新三角化；变化的元素只重建自己的块，遍历继续向下。依赖时间的绘制不缓存。遮罩内的内容同样会缓存：块保存继承的遮罩层，并在复用时重新 intern，遮罩形状变化会通过栈签名使块失效；上下文变化（例如祖先透明度动画）会使下方所有块失效。`UIDrawSnapshotDiagnostics::paintBlockHitCount` 与 `paintBlockRebuildCount` 报告命中与重建数量。

容器可以通过 `UIElement::SetSubtreePaintCacheEnabled` 选择整棵子树缓存。子树内没有任何变化时，直接追加缓存的子树快照，遍历完全不再向下；子树内任何布局或绘制变化都会通过子树绘制版本使块失效。`VisualPanel` 默认启用自动策略（`PanelSettings::automaticSubtreeCache`）：从根下方开始，为第一个满足“至少两个子节点且至少 8 个节点”的互不重叠容器开启缓存，跳过单子节点链，并且绝不缓存包含“可能依赖墙钟时间绘制”的控件（文本框）的子树。后加入的时间型控件会禁用其祖先的块；`UIDocumentInstance` 对加载的根应用同一策略。`subtreeBlockHitCount`、`subtreeBlockRebuildCount` 与 `subtreeBlockSkippedNodeCount` 报告子树复用情况。

## 组成

| 组件 | 作用 |
| --- | --- |
| `UIDocument` | 从规范化 XML `.nxml` 文档加载的定义，含元素树与样式 |
| `UIDocumentInstance` | 文档在运行时的实例，持有元素树、代次与信号总线 |
| `UIElement` | 元素节点，含类型、布局参数、样式、文本与交互状态 |
| `UIStyleSheet` | 状态化样式表，按状态给元素打补丁 |
| `UIInputRouter` | 命中测试、指针捕获、焦点与键盘输入分发 |
| `UIAnimationPlayer` | 基于轨道的简单动画（当前支持不透明度轨道） |
| `UIDataContext` | 路径化数据绑定与变更订阅 |
| `UISignalBus` | 命名信号与订阅 |
| `UILocalizationTable` | 本地化表与回退语言 |
| `UICanvasComponent` | 把文档实例接入场景、渲染模式与排序 |

## 文档格式

`.nxml` 源文件使用 XML，文档 schema 版本为 `1`。Editor 和 Cook 使用相同的读取、校验与规范化逻辑生成 `UIDocument` Artifact；运行时从 Runtime Manifest 与 `AssetLoadService` 加载 Artifact，不读取发布包外的原始 `.nxml` 文件。普通 UI 节点使用元素标签表示类型，属性及分组子元素表示字段：

```xml
<?ui-document version="1" document-id="11111111-1111-4111-8111-111111111111"?>
<VisualElement name="HUD" node-guid="22222222-2222-4222-8222-222222222222"
               layout-mode="Overlay" layout-size="1920,1080">
  <Label name="Score" text="Score: 0" layout-size="260,40" />
</VisualElement>
```

每个节点包含：

| 字段 | 说明 |
| --- | --- |
| `node-guid` | 节点稳定标识；建议显式保存以便节点移动或插入后继续关联状态 |
| 标签名 | 元素类型，例如 `VisualElement`、`Image`、`Label`、`TextField` |
| `name` / `class` | 名字与样式类名 |
| `layout-*` / `<layout>` | 布局字段 |
| `style-*` / `<style>` | 内联样式字段 |
| `text` / `password-mode` | 文本与密码模式 |
| `render-target` | 是否需要独立渲染目标 |
| `<texture>` / `<font>` | 通过 Asset ID、SubAsset Key 和可选路径声明的资源引用 |
| `font-pixel-size` | 字号 |
| 子元素 | 子节点 |

若未写 `node-guid`，加载时会按文档 ID 和节点路径生成确定性标识。为了让元素在树结构调整后继续保留身份，应在源文件中写入 `node-guid`。编辑器内部模型可以使用结构化数据，但 `.nxml` 的持久化格式是 XML。

### 命名模板与插槽

在文档顶层声明模板。在 `Card.nxml` 中写入 `<VisualElement><VisualElement slot-name="actions" /></VisualElement>`，把下面的文件放在同一目录。

```xml
<NXML xmlns:ui="nullus:ui">
  <ui:Template name="Card" src="Card.nxml" />
  <ui:VisualElement>
    <ui:Instance template="Card" name="left">
      <ui:Button slot="actions" text="Save" />
    </ui:Instance>
  </ui:VisualElement>
</NXML>
```

按钮会插入 `left` 内的插槽。不同实例的插槽互相独立，未指定插槽的子节点仍位于实例容器下。单个模板中的插槽名必须唯一，未知模板和缺失插槽会产生诊断。保存时，命名实例会规范化为 `<template src="Card.nxml">` 路径引用。

## 元素类型

`Panel`、`Image`、`NineSlice`、`Text`、`RichText`、`Button`、`Toggle`、`Radio`、`Slider`、`ProgressBar`、`TextField`、`Dropdown`、`ScrollView`、`Scrollbar`、`ListView`。

## 布局模式

| 模式 | 说明 |
| --- | --- |
| `Absolute` | 按绝对坐标定位 |
| `Stack` | 单向堆叠 |
| `Flex` | 弹性布局 |
| `Grid` | 网格布局 |
| `Overlay` | 叠加布局，子元素重叠 |
| `Scroll` | 可滚动容器 |

布局在 `UpdateLayout(viewportSize, dpiScale)` 中计算。文档实例会缓存最后一次布局结果，视口与 DPI 都没有变化时跳过重复布局，同时仍然产出帧作用域的快照。

### 内联样式

在 NXML 节点的 `style` 属性里写 NSS 声明。内联声明优先于外部样式表中的匹配规则，包括状态选择器，并可使用祖先节点定义的变量。此属性中不能写选择器或导入指令。

```xml
<VisualElement style="--action-alpha: 0.75; flex-direction: row;">
  <Button name="Save" style="opacity: var(--action-alpha); width: 50%;" />
</VisualElement>
```

父节点宽度为 240 时，按钮宽度为 120，透明度为 0.75。保存源码和编译为二进制控件树都会保留这些声明。

### 相对尺寸

NSS 的宽高、最小尺寸和 `flex-basis` 可使用像素、百分比和 `auto`。最大尺寸支持 `none`，用于解除限制。布局时按父容器计算百分比，显式 `0px` 表示零长度。

```css
VisualElement { flex-direction: column; }
#card { width: 50%; max-width: 140px; height: 25%; }
#card:hover { width: 0px; }
```

名为 `card` 的子节点在 200 × 160 的父容器中为 100 × 40。父容器改为 400 × 240 后，最大宽度限制使子节点变为 140 × 60。

## 样式

默认情况下，鼠标悬浮、按下和获得焦点只更新控件的交互状态。需要视觉反馈时，在 NSS 中显式设置对应的状态样式。例如，`Button.action:hover { background-color: #345678; }` 只改变带 `action` 类的按钮的悬浮背景。使用 `focus-ring: visible` 可启用焦点框。颜色过渡和文字阴影默认关闭。

新样式表使用 `.nss`。资产导入器也识别 `.style` 扩展名，文件内容同样使用 NSS 语法。旧版 JSON 样式需要先转换为 NSS。例如 `Button { opacity: 0.75; }` 会把按钮的不透明度设为 75%。

把 `@import` 放在文件的第一条样式规则之前。引号路径和 `url()` 都相对于发起导入的文件解析，嵌套导入也遵循此规则。相同优先级下，本地规则排在导入规则之后。Cook 跟踪被导入文件的哈希并把合并后的规则写入产物，发布后无需读取源文件。

```css
@import "tokens.nss";
@import url("components/buttons.nss");
Label { color: rgba(255, 128, 0, 0.5); }
```

含导入的样式表应从文件加载，纯文本解析没有可用的基准路径。文件缺失、循环引用和无效声明会使文件加载或 Cook 失败，诊断中提供文件路径或行列位置。颜色支持 `#RGB`、`#RGBA`、六位和八位十六进制、逗号分隔的 `rgb()` 和 `rgba()`，以及 `white`、`black`、`transparent` 等常用名称。

在 `:root` 上声明共享 NSS 变量。匹配的后代可以为自身和子树覆盖变量。将以下规则放入文档引用的 `.nss` 文件。

修改类名或交互状态后，在绘制前用当前视口调用 `UIDocumentInstance::UpdateLayout()`。实例会复用合并后的样式表，在布局前重新计算受影响的样式。重载文档时会替换旧样式表。

```css
:root { --accent: #2288cc; }
.warning { --accent: #cc4422; }
Button { background-color: var(--accent, #808080); }
```

带有 `warning` 类的容器内按钮为红色，容器外的按钮为蓝色。同一元素的多条声明先比较选择器优先级，再比较样式表引用顺序和表内声明顺序。变量缺失或引用成环时使用可选的回退值，回退值可嵌套 `var()`。没有可用回退值时跳过该声明。规范化写出 NSS 时保留变量声明和引用。

在 NSS 或 NXML 的 `style` 属性中使用 `box-shadow`。下面的卡片向下投影 3 个逻辑单位，阴影最远延伸到卡片下沿之外 5 个单位。按下时阴影消失。

```css
:root { --card-shadow: rgba(0, 0, 0, 0.4); }
.card {
    background-color: #535353;
    corner-radius: 8;
    box-shadow: 0 3px 2px 0 var(--card-shadow);
}
.card:active { box-shadow: none; }
```

依次填写水平偏移、垂直偏移、模糊半径、扩散量和颜色。长度可写数字或加 `px`。正偏移向右、向下。模糊半径和扩散量都可以省略，默认为 0。指定扩散量时需先写模糊半径。模糊半径必须非负，负扩散量会收缩阴影。颜色支持主题变量。每个控件支持一层外阴影，用 `none` 清除。

也可以写 `style-box-shadow="0 3px 2px #00000066"` 或在 C++ 中设置 `UIStyle::boxShadow`。普通控件沿背景圆角投影，有几何数据的 `Shape` 沿自身轮廓投影。阴影绘制在内容后方，不增加布局尺寸和点击范围，超出祖先裁剪区的部分不可见。

`UIStyleSheet` 支持按状态生效的样式补丁。可用的状态位：

`Hovered`、`Pressed`、`Focused`、`Disabled`、`Checked`、`Selected`、`Invalid`。

补丁可以覆盖背景色、前景色、不透明度等属性。状态由输入路由在交互过程中维护，元素自身也保存 `hovered`、`checked`、`selected`、`invalid` 等状态位。

选择器支持复合条件：一条规则可以组合元素类型、名称（`#id`）、任意多个 class 与伪状态，并可用后代（空格）或子元素（`>`）组合符串联多个复合段。支持 `*`、`:enabled`、`:inactive`、`:root`，`:disabled` 也会匹配被禁用元素的后代。优先级遵循 CSS 结构：id 高于 class 与状态，class 与状态高于元素类型。文档声明多个样式表时，优先级在整个样式表栈上统一比较，只有优先级相同时才由后加载的样式表胜出。

每个元素保留两层状态：构建器或属性 setter 设置的 **authored** 样式与布局，以及样式表解析得到的 **resolved** 样式与布局。规则每帧都从 authored 层重新解析，只写入 resolved 输出，因此规则不再匹配时会回退到 authored 值，而不会停留在上一帧的结果；祖先变化也会重新传播到后代。绘制与布局读取的是 resolved 层。

可继承属性只会在子元素没有 authored 值时从父元素的 resolved 层复制：颜色、字体资产与大小、字体样式、`text-align`、`white-space`、`text-overflow` 及其位置、`line-height`、`letter-spacing`、`word-spacing`、`paragraph-spacing`、`text-indent`、`text-transform`。

控件已有自定义焦点提示时，可用 `focus-ring: none` 关闭框架绘制的外框，用 `focus-ring: visible` 恢复。

`z-index` 决定同级元素的绘制顺序：子元素按升序绘制，命中测试按相反顺序遍历，因此画在上层的元素会先收到指针事件。

## 输入与焦点

在可聚焦的控件上设置 `tabindex` 可以指定 Tab 和 Shift+Tab 的顺序。正数优先并按升序排列，同值按树顺序排列，零排在正数之后。负数跳过顺序导航，仍可直接聚焦。隐藏或禁用的子树不参与导航。例如 `<ui:Button name="Apply" tabindex="1" />` 会排在默认索引为零的按钮之前。用 `focusable="false"` 排除键盘聚焦。

`UIInputRouter` 负责：

- `HitTest`：按位置命中测试；
- `DispatchPointer` / `DispatchScroll`：指针与滚轮事件；
- `DispatchKey` / `DispatchTextInput`：键盘与文本输入；
- `Navigate`：按方向做焦点导航；
- `CapturePointer` / `ReleasePointer`：指针捕获；
- `Focus` / `ClearFocus`：焦点管理。

事件沿父链构建路径后分发，元素可以用 `UIEventListenerHandle` 管理订阅。

`TextField` 的左右方向键按 UTF-8 字符移动；存在选区且未按 Shift 时，折叠到对应一侧。Shift 用于扩展选区。宿主在指针按下事件中传递 `clickCount`：双击选词，三击选择当前逻辑行；宽字符按单个字选择，不会把整段无空格中文当作一个词。窗口宿主统一使用系统的双击时间和距离设置识别点击序列。

单击进入文本框会选中当前值，再次单击可放置光标。切换到另一个输入框时，上一个输入框结束编辑并清除选区。光标移动和选区变化在下一次保留帧中重绘。

在 Inspector 中，单击 X、Y 或 Z 旁的数字可以输入数值。按住轴字母水平拖动只会调整对应分量。指针到达窗口边缘时会移到另一侧，可以继续拖动。按住 Shift 可以微调，松开鼠标结束拖动。

在 Windows 上，点击 Launcher 的项目搜索框或 Editor 的图标浏览器搜索框，切换到中文拼音输入法，输入 `zhong`。输入框会预览拼音，搜索结果保持不变。选择候选字“中”后，搜索条件只更新一次。取消组合输入会保留原来的搜索词。

Launcher、Editor 和 Game 的窗口控件通过 `UIWindowInput` 接收指针、键盘和文本事件。Tab 和 Shift+Tab 分别向后和向前移动焦点。一次按下、抬起和由此产生的点击共享点击次数。Windows 上使用系统的双击时间和距离设置。滚轮事件保留滚动时按住的修饰键。

文本框获得焦点后，按 Ctrl+A 全选，Ctrl+C、Ctrl+X 和 Ctrl+V 分别复制、剪切和粘贴，Ctrl+Z 撤销上一次编辑。Ctrl+Backspace 和 Ctrl+Delete 按词删除。键入、粘贴和输入法提交的文字遵守相同的字符过滤和 UTF-8 字节上限。每次有效替换记为一步撤销，提交或取消编辑会清空本次撤销历史。掩码字段禁止复制和剪切。在 Windows 上，Launcher、Editor 和 Game 通过 `UIClipboardSystem::BindWindow` 连接窗口剪贴板。

列表、树和表格滚动时保留上下边缘露出一部分的行。嵌套视图优先滚动内层，到达边界后外层可继续滚动。虚拟化面板可通过 `BindVerticalScroll` 绑定面板持有的滚动位置，并通过 `UIVisibleRows::Calculate` 获取可见行范围和包含预加载行的构建范围。两个范围都不包含结束索引。

使用 `UIInputRouter` 向控件树分发输入。按采样处理手势时，`PointerRouter` 返回实际按下和松开的目标。把 `PointerRouter::GetFocusManager()` 传给 `KeyboardRouter`，即可将按键和提交的文字发送到同一焦点控件。目标监听器可调用 `PreventDefault()`，在修改编辑缓冲区前拒绝本次输入。

用 `FocusManager::SetFocus` 设置焦点，用 `FocusNext` 和 `FocusPrevious` 按 Tab 顺序移动。重建控件树后调用 `PointerRouter::SetRoot`，独立管理键盘焦点时调用 `FocusManager::Validate`。同类型控件按稳定标识匹配，没有标识时按非空名称匹配。只有唯一匹配的控件能继承焦点。

`UITextInput` 按焦点窗口分发预编辑、取消和上屏事件，顺序与按键和指针事件一致。搜索等业务逻辑监听 `ValueChanged`，只在文本值实际改变时响应。平台的 `GetCommittedText()` 不包含拼音预览。

Launcher、Editor 和 Game 在面板绘制后复用 `UIImeBridge` 的统一定位路径。它读取焦点文本框的插入光标，应用当前 surface 映射和 DPI 缩放，再通过 `SetTextInputRect` 登记光标左上角的屏幕像素坐标和行高。在 Windows 上，候选窗随光标定位，停靠面板、浮动窗口和 Play surface 使用各自的客户区。光标闪烁时定位保持稳定，焦点离开输入框后清除定位。

## 动画

`UIAnimationPlayer` 使用轨道模型：`AddOpacityTrack` 为一个元素添加不透明度轨道，返回轨道句柄；`Play`、`Stop`、`Tick` 驱动时间；`RemoveTrack` 与 `Clear` 释放轨道。默认使用不受时间缩放影响的时间。

当前只提供不透明度轨道。更完整的动画属性与曲线属于规划内容，见[发展路线](../roadmap/index.md)。

## 数据绑定与信号

- `UIDataContext` 保存路径到值的映射，值类型为 `bool`、`int64`、`double`、`string`、颜色或二维向量。`Set` 触发变更通知，`Subscribe` 按路径订阅。
- `UISignalBus` 提供命名信号：`Connect` 订阅，`Emit` 广播并返回通知数量。

两者把 UI 与游戏逻辑解耦：UI 不直接持有脚本对象，脚本也不需要遍历元素树。

## 本地化

`UILocalizationTable` 当前 schema 版本为 `1`，包含语言标识与回退语言。查找顺序是当前语言优先、回退语言兜底。

## 原生 DockArea 表面

Windows 编辑器的每个工作区 `DockArea` 都绑定一个 `WS_CHILD` 原生子窗口和独立 swapchain。`DockArea` 的标签条与当前选中面板渲染到自己的子窗口，主窗口只负责固定 chrome、分隔线和工作区背景。子窗口在父窗口客户区中按停靠矩形定位，随分割条拖动、面板停靠和 DPI 变化调整尺寸；输入通过平台输入后端的每窗口注册路由，坐标转换为宿主逻辑坐标后再进入 dock 树。

主窗口自己绘制的菜单和弹出层无法覆盖子 HWND。主菜单因此渲染到 owned 的无边框顶层弹出窗口，并拥有独立 swapchain：它按面板的宿主矩形定位，打开时捕获指针，在外部点击或按 Escape 时关闭，工作区子窗口保持可见。弹出窗口在关闭后只隐藏并保留窗口和 swapchain，下次打开直接复用，不再重建 HWND 和渲染表面。固定顶部/底部面板（菜单栏、工具栏、状态栏）仍留在父窗口；主菜单是这一层上的第一个下拉，其他下拉、上下文菜单和 tooltip 可以在不改接口的前提下迁移过来。每个原生子表面在定位时都会按所属 DockArea 父矩形裁剪，因此过期或过大的停靠矩形不会覆盖固定 chrome。面板最大化时仍会为该帧隐藏工作区子窗口。非 Windows 平台继续使用单窗口合成路径。

## 渲染模式

`UICanvasComponent` 提供三种渲染模式：

| 模式 | 说明 |
| --- | --- |
| `ScreenOverlay` | 屏幕覆盖，不参与场景深度 |
| `ScreenCamera` | 与指定相机绑定，可参与深度测试 |
| `World` | 世界空间渲染 |

世界空间模式下的渲染路径有三种取值：`Auto`（按需自动选择）、`Direct`（直接绘制到目标）、`RenderTarget`（先渲染到纹理再使用）。需要被其他材质引用时走 `RenderTarget`。

其他影响渲染的属性：

| 属性 | 说明 |
| --- | --- |
| `sortOrder` / `sortLayer` | 排序序号与排序层 |
| `cameraId` | 关联相机 |
| `referenceResolution` | 参考分辨率 |
| `dpiScaleMode` | `ConstantPixelSize` / `ScaleWithScreenSize` / `ConstantPhysicalSize` |
| `dpiMatch` | 缩放模式的插值系数 |
| `pixelsPerUnit` | 世界空间像素密度 |
| `depthTest` / `depthWrite` | 深度测试与写入 |
| `alwaysOnTop` | 置顶显示 |
| `worldSize` | 世界空间尺寸 |
| `updatePolicy` | `EveryFrame` / `OnDemand` / `Manual` |

`updatePolicy` 决定文档实例多久更新一次：每帧、按需或手动触发。静态界面使用 `OnDemand` 可以省掉每帧布局与几何重建。

## 矢量图形

`UIVectorPath` 记录 move、line、quadratic、cubic 与 close 命令；`Painter2D::Render` 负责曲线展平并把路径三角化进绘制快照。`VectorImage` 是保留模式元素，按 view box 编写路径并映射到自身的布局矩形。填充对每个闭合轮廓使用 ear clipping；描边是圆角连接、圆头端点的带状几何。尚未实现孔洞、SVG 文件导入以及跨轮廓的 even-odd/non-zero 桥接。

`VectorImage`、`Mask` 与 `RectMask2D` 已注册为 NXML 类型，文档可以直接使用 `<ui:VectorImage>`、`<ui:Mask>` 和 `<ui:RectMask2D>`。`VectorImage` 用 SVG path 字符串保存几何：支持 `M`/`L`/`H`/`V`/`Q`/`T`/`C`/`S`/`A`/`Z`、绝对与相对命令，以及隐式重复坐标（`M` 之后的坐标对按 `L` 继续）。圆弧在解析时转换为三次贝塞尔；写出器输出规范化的绝对 `M`/`L`/`Q`/`C`/`Z` 形式。`fill-color`/`stroke-color` 接受 `#RRGGBB[AA]` 或 `r,g,b[,a]`，另外支持 `stroke-width`、`fill-rule`、`view-box-width`、`view-box-height` 与 `tolerance`。`scale-mode` 决定 view box 如何映射到矩形：`Contain`（默认，保持宽高比）、`Stretch`（逐轴拉伸）或 `Cover`（填充并裁剪到矩形）。C++ setter 会同步文本形式与解析结果；无效路径或颜色会保留原几何并输出警告。`Mask` 暴露 `show-mask-graphic`、`inverted`、`mask-type`（`Sdf` 或 `ImageAlpha`）与 `mask-image`（模板纹理 id）；`RectMask2D` 暴露 `padding-left/top/right/bottom`、`corner-radius-top-left/top-right/bottom-right/bottom-left` 与 `softness`。

## 曲线与渐变字段

`CurveField` 在弹出式曲线编辑器背景上显示单通道曲线预览，并通过 `OnOpenEditor` 报告激活，由宿主打开绑定到该属性的 Curve Editor 窗口（`CurveEditorWindow`，可停靠的编辑器面板）。`CurveEditor` 是两者共用的交互图形：拖动键移动其位置（受邻键约束），拖动选中键的切线手柄设置斜率（除非宿主关闭链接），双击在曲线上加键，Alt+点击删除键，滚轮缩放，拖动空白处平移，并可用可选的吸附步长对齐键位置。窗口工具栏提供预设曲线（Linear、Ease In/Out/In-Out、Constant、Sine）、前后 Wrap 模式选择、吸附开关，选中键的数值字段（时间、值、切线、权重、加权模式）显示在窗口下方；所有编辑都通过变更回调报告，由宿主经属性系统提交。`GradientField` 将求值后的渐变绘制为稠密采样的色带（属性为线性空间时做线性到 gamma 的转换），并通过 `OnOpenEditor` 附带点击锚点报告激活，宿主据此打开渐变编辑器弹出层。三者都是工厂注册的元素类型，与 `EnumField`、`ColorField` 一样由宿主用 C++ options 构造。

## 数值、向量与 Tag/Layer 字段

`FloatField`、`IntegerField`、`DoubleField`、`LongField`、`UnsignedIntegerField` 与 `UnsignedLongField` 是精确数值类型的文本字段：表达式经共享解析器求值，结果钳制到选项范围，编辑通过 `OnValueChanged` 以强类型值报告，焦点离开时缓冲区重排为规范写法。`Vector2Field`、`Vector3Field`、`Vector4Field`、`Vector2IntField`、`Vector3IntField`、`RectField` 与 `RectIntField` 每分量一个数值编辑器，轴字母画在各自输入框内的左侧单元格（`PropertyField::SetAxis`），并报告整值与被编辑分量索引，宿主可用与手工拼装行相同的分量掩码提交。`TagField` 与 `LayerField` 是项目标签与层名称的下拉框（当前值不在列表中时仍会显示），`LayerMaskField` 是带 Nothing/Everything 快捷项与每层勾选行的掩码下拉框，报告新掩码与单个被改位。`ListViewElement` 将虚拟化列表控制器包装为保留模式元素：仅滚动窗口内的行被构建，点击选中、Ctrl+点击切换、Shift+点击扩展范围，启用键盘导航时方向键移动活动行。

## 工具栏扩展与编辑器字段

`ToolbarSpacer` 是固定宽度的空白，`ToolbarBreadcrumbs` 是可 push/pop 的面包屑分段路径（分段报告其索引），`ToolbarPopupSearchField` 在搜索文本旁增加了筛选菜单按钮。`Box`、`RadioButton`、`PopupField` 分别是容器、单个单选与报告索引的选择器形态。`CursorField`、`FontField` 与 Loadable id 字段是报告索引或 id 的下拉框；`FontDefinitionField` 将字体下拉与字号字段配对，`RatioField` 用锁定开关保持宽高比，`AnimationIterationCountField` 将次数与无限开关配对，`BackgroundField` 在模式下拉后显示无/颜色/纹理背景预览。样式字段覆盖 USS 风格的值：`AngleField`（存角度、带单位下拉）、`LengthField`（px 或 %）、`TimeValueField`（秒或毫秒）、`EnumToggleField`（枚举按钮条），以及基于向量与长度编辑器的 `ScaleField`/`RotateField`/`TranslateField` 复合字段。`NodeCanvasElement` 将节点画布控制器包装为保留模式元素，`MultiColumnTreeView` 在树控制器之上增加可点击的列头与逐行列单元格。

## 即时模式表面

`NLS::IMGUI::GUI` 以显式矩形、样式与当前 `Event` 直接绘制到 `UIDrawSnapshot`（快照显式是因为宿主掌握绘制流）：Box、Label、Button、RepeatButton、Toggle、TextField、PasswordField（圆点掩码，编辑器仍保存真实文本）、TextArea（多行且光标按行移动）、水平/垂直滑块与滚动条（返回值的滑块，thumb 可拖、轨道可点）、SelectionGrid 与 Toolbar（返回索引的切换网格）、ProgressBar、可拖动 `Window`（带 `DragWindow` 手柄），以及报告本轮悬停控件提示文本的 `Tooltip`。`GUILayout` 在布局缓存之上镜像同一子集（组、Space/FlexibleSpace、控件，以及带滚轮滚动与裁剪的 `BeginScrollView`/`EndScrollView`）。

## 遮罩

`Mask` 为子元素开启 stencil 遮罩作用域，`showMaskGraphic` 决定它自身的背景是否在遮罩内绘制。当 `mask-type` 为 `ImageAlpha` 时，模板改由 `mask-image` 纹理的 alpha 写入：写入时低于一半 alpha 的纹理像素被丢弃，只有图片不透明区域会遮罩子元素。`RectMask2D` 将子元素裁剪到带内边距的矩形，并记录圆角半径与柔化参数，供 SDF 形式使用。两者共享同一份快照契约：`UIDrawSnapshot::maskLayers` 保存遮罩形状，`maskStacks` 保存去重后的活跃组合，每个批次与文本 run 都带有 `maskStackIndex`。字形批次会继承所属文本 run 的遮罩栈，因此延迟生成的文本仍留在遮罩内；并行子树快照合并时会同时重映射遮罩层与栈，而不改变任何批次的遮罩作用域。

Overlay 通道会消费这两种形式。最内层 `Rect` 层在片元着色器中变成圆角矩形有符号距离场。`Stencil` 层由三种管线变体驱动：顶层遮罩内的清零、在遮罩形状内递增父引用的写入，以及“模板值不小于遮罩深度”的内容测试（反转遮罩则测试小于，保留遮罩矩形内、圆角形状外的区域）。深度/模板附件在 UI 通道开始时清空一次，离屏特效层与合成通道以 Load 方式继承，因此遮罩能跨过特效拆分。宿主若在没有深度/模板附件的情况下渲染 overlay，stencil 层会退化为矩形裁剪。

## 文档重载

`UIDocumentInstance::Reload` 重建元素树，并按 `nodeGuid` 保留兼容的节点状态。重载会递增代次，脚本持有的元素句柄随之失效，这与原生对象的热重载语义一致；不要跨重载缓存元素句柄。

## 脚本访问

脚本通过 `UICanvasComponent` 的成员访问 UI：`GetElementHandle(name)` 由名字取句柄，然后读写文本、数值、勾选状态与焦点。Lua 侧不直接持有 64 位句柄，全部通过名字接口在内部解析。

## 编辑器内预览

编辑器提供 `UIDocumentDesigner` 面板与文档设计模型，可以在编辑器内打开并编辑 UI 文档，见[UI Designer 与编辑器扩展](designer.md)。

## 当前边界

- 动画只覆盖不透明度轨道；
- 文本支持按词/按字符换行（`TextLayoutEngine`）；富文本仍只支持彩色分段，复杂文字整形尚未实现；
- 主题与样式没有跨项目复用机制；
- UI 与 Prefab、场景共用资产身份、依赖与 Artifact 管线；UI 文档使用自己的 XML 源格式和专用运行时节点 Codec。

## 下一步

- [UI Designer 与编辑器扩展](designer.md)：在编辑器里编辑与扩展 UI。
- [脚本 API 参考](../scripting/api.md)：`UICanvasComponent` 的成员清单。
