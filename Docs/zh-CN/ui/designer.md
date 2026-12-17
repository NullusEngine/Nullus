# UI Designer 与编辑器扩展

编辑器既是 UI 系统的使用者，也是它的压力测试。本页说明 UI 文档的可视化编辑入口，以及项目脚本如何扩展编辑器界面。

## UI Document Designer

### 创建并编辑屏幕界面

前置条件：用 `NLS_ENABLE_GAME_UI=ON` 构建编辑器，打开可运行且已经保存的场景。

1. 在 Asset Browser 的项目目录右键，选择 `Create > UI Document`，命名为 `HUD`。编辑器创建 `.nxml` 文件并打开 UI Designer；也可双击文件或从 `Window > UI Designer` 找到面板。
2. 在 `Library` 的 `Search controls` 中搜索控件，搜索忽略大小写和空格。点击结果将控件添加到选中的节点下，或将它拖到画布上的父元素。绝对布局使用投放坐标，其他布局由父元素排列。 `Containers`、`Controls` 和 `Fields` 可以折叠，搜索期间自动展开匹配的组。
3. 在独立滚动的 `Hierarchy` 中选择节点，画布用边框标出选区。`Focus` 居中显示选中的元素，`Fit` 显示整个文档，`100%` 恢复原始比例。用滚轮围绕鼠标位置缩放。
4. 右侧 Inspector 可修改 `Classes`、文本、布局和可见性等属性。预览实例提供控件专有的可写标量字段。选中 `ProgressBar`，先把 `high-value` 设为 `100`，再把 `value` 设为 `42`。在默认下限为零时，保存并重新打开后，进度应为 42%。
5. 在画布工具栏点击 `NXML` 查看当前文档的序列化结果，或点击 `NSS` 查看引用路径和已加载的样式规则。再次点击当前标签关闭预览。两个视图均只读，内容经过规范化，可能与原始文件的排版不同。 在 `NSS` 视图中选择元素后，点击 `+  .name` 或 `-  .name` 添加或移除样式类。该操作修改 NXML 节点的 `class`，保留其他类和外部样式表，支持撤销。
6. 快捷键：`Del` 删除、`Ctrl+D` 复制、`Ctrl+C/V` 复制粘贴、方向键微调 1px（`Shift` 10px）、`F` 适配全部、`Shift+F` 适配选中、`Ctrl+±` 缩放、`Ctrl+0` 100%、`Ctrl+S` 保存、`Esc` 取消当前手势。
7. 保存写回 `.nxml` 文档；仅 warning 的文档允许保存，存在 error 时保存被禁用。Problems 中的行可点击定位到对应元素；关闭/切换/重载有未保存修改的文档会先弹出 Save / Discard / Cancel，磁盘文件被外部修改时面板顶部提示 Reload / Keep Local。
8. 在场景中创建空对象 `HUD`，通过 Inspector 的组件添加入口加入 `UICanvasComponent`。把 `.nxml` 文件拖到 `Document` 引用字段，设置 `Render Mode` 为 `Screen Overlay`。
9. 保存场景并进入 Play。Game View 上应出现与设计器画布一致的布局；需要脚本控制时给元素唯一名字，通过 Canvas API 查找。

画布使用运行时 `UIDocument` / `UIElement` 的同一套布局引擎生成预览：文档 revision 变化时重建实例，
字体图集就绪后使用与 Game View 相同的字形四边形；纹理与字体资源选择、九宫格边框等属于后续阶段。

设计器状态（网格/吸附/参考线/线框/隐藏元素）位于 `Editor/UI Designer` 设置分类。

编辑器提供 `UIDocumentDesigner` 面板，用于打开与编辑 UI 文档：

- 打开 NXML 文档时，设计器把源文件导入为 `VisualTreeAsset`，层级与属性编辑直接作用于资产节点。
- 画布从资产副本实例化预览。引用的模板在预览中展开，保存时仍保留模板引用和属性覆盖。
- 保存通过 NXML 写出器更新源文件；Cook 会将模板树嵌入 `VisualTreeAssetCodec` 资产，并按模板源文件哈希失效缓存，因此运行时不依赖原始 NXML 文件。

设计模型的校验逻辑与运行时共用同一套解析代码，因此文档在设计器里能解析、在运行时也能解析；解析失败会给出带路径的诊断，而不是静默丢弃节点。

编辑器自身的界面覆盖层也通过同一套 UI 运行时发布：编辑器把界面绘制到独立覆盖层，再由渲染侧合成，而不是在业务代码里直接操作渲染资源。

## 脚本扩展编辑器

项目内的编辑器脚本可以注册自定义 Inspector、工具窗口与菜单项。

### 目录约定

```text
<Project>/Assets/**/Editor/**/*.cs   ->   GameScriptsEditor.dll（只在编辑器加载）
<Project>/Assets/**/*.cs             ->   GameScripts.dll（进入玩家构建）
```

编辑器脚本可以引用 `Nullus.Editor`，并继承 `ComponentEditor` 或 `EditorWindow`。

### 自定义 Inspector

```csharp
using Nullus;
using Nullus.Editor;

namespace Nullus.GameScriptsEditor;

[CustomEditor(typeof(UICanvasComponent))]
[CanEditMultipleObjects]
public sealed class UiCanvasInspector : ComponentEditor
{
    public override void OnInspectorGUI()
    {
        EditorGUILayout.HelpBox("脚本绘制", MessageType.Info);
        EditorGUILayout.PropertyField(serializedObject.FindProperty("document"));

        if (EditorGUILayout.Button("重置像素比"))
        {
            var pixelsPerUnit = serializedObject.FindProperty("pixelsPerUnit");
            if (pixelsPerUnit is not null)
            {
                pixelsPerUnit.floatValue = 100.0f;
                ApplyModifiedProperties();
            }
        }
    }
}
```

### 自定义工具窗口

```csharp
using Nullus.Editor;

namespace Nullus.GameScriptsEditor;

public sealed class AssetAuditWindow : EditorWindow
{
    [EditorMenuItem("Window/Asset Audit")]
    public static void ShowWindow()
    {
        var window = GetWindow<AssetAuditWindow>() ?? new AssetAuditWindow();
        window.Open();
    }

    public override void OnGUI()
    {
        EditorGUILayout.Label("Hello from a project editor script");
    }
}
```

## 目标类型匹配规则

自定义编辑器可以针对两类目标：

| 目标 | 匹配方式 |
| --- | --- |
| 反射引擎组件 | 使用带 `NativeTypeName` 的生成类型，例如 `typeof(UICanvasComponent)` |
| 项目脚本组件 | 使用 `Nullus.Behaviour` 子类，按脚本自身类型名匹配 |

所有脚本组件在原生侧共享同一个 `ScriptComponent` 反射类型，因此脚本组件的编辑器按脚本自身的类型名匹配（C# 全名）。一个脚本的编辑器不会影响其他脚本组件。脚本组件之间暂不支持基类继承匹配。

## 数据访问约束

脚本不能直接写组件对象。所有读写都经过 `serializedObject` / `SerializedProperty`，提交时走 `ApplyModifiedProperties()`，从而共享同一套撤销、Prefab Override 与多对象编辑语义。

## 可用控件

`EditorGUILayout` 当前提供：

- `Label`、`Space`
- `Toggle`、`IntField`、`FloatField`、`Slider`
- `TextField`、`Button`、`HelpBox`
- `PropertyField`
- `BeginHorizontal` / `EndHorizontal`、`BeginVertical` / `EndVertical`

## 注册与优先级

- 同名目标的脚本编辑器默认优先级高于内置编辑器，因此可以覆盖内置实现；
- 重复的（目标类型、继承规则、优先级）组合会直接报错；
- 菜单项只能挂在 `Window` 与 `Tools` 两个顶层菜单下。

## 错误隔离

脚本或编辑器抛出的异常会被捕获：该 Inspector 回退为通用绘制并显示错误；连续失败超过阈值后停用该脚本编辑器，不影响其他面板。脚本重新编译后会自动重扫注册表并重建已打开的编辑器与窗口实例。

## 当前边界

- v1 不开放脚本 `CustomPropertyDrawer` 注册；
- 不提供任意 ImGui 直通，控件集合固定为上面列出的受控 API。

需要更强的扩展能力时，先扩展受控控件集合与注册模型，再更新本文档。

## 下一步

- [编辑器脚本扩展](../architecture/editor-extensions.md)：与模块结构相关的说明。
- [UI 系统概览](overview.md)：回到运行时语义。
