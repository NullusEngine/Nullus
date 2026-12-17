# 编辑器与项目设置

设置分为三层：项目文件（启动期选项）、项目设置（随项目版本控制）、用户设置（本机偏好）。

## 三层设置

| 层 | 位置 | 典型内容 | 是否入库 |
| --- | --- | --- | --- |
| 项目文件 | `<Project>/<Name>.nullus` | 分辨率、图形后端、线程模式、调试开关 | 是 |
| 项目设置 | `<Project>/ProjectSettings/` | 标签与层、项目级编辑器设置 | 是 |
| 用户设置 | 本机状态目录下的 `editor-settings.json`（Windows 默认 `%APPDATA%/Nullus/`，可用 `NULLUS_EDITOR_STATE_DIR` 覆盖） | 编辑器偏好（Preferences）：主题、视口、Console、渲染等 | 否（位于项目之外） |

`Edit > Preferences...` 打开 Preferences 面板（双栏布局、分类树、可拖 Splitter、工具栏搜索、即时生效即时落盘，页面头部可 Reset to Defaults 显示被修改页）。窗口位置、当前页与搜索文本按 `SettingsWindow_*` 键存入本机 EditorPrefs。设置页面通过结构体上的 `SettingsProvider` 类型 Tag 自动发现（`id|categoryPath|displayName|scope`）；注册时扫描反射库，设置结构体自身通过反射静态函数 `SingletonVariant` 提供共享单例，无需中心工厂表。组 ID 例如 `editor.general`、`editor.large-scene`、`editor.rendering`、`editor.runtime`、`editor.view`、`editor.debug-draw`、`editor.scene-tools`。Draw Mode、Display 与 Size Mode 是真正的反射枚举下拉（旧整数值自动兼容）。字段值与默认值不同时，字段行右侧出现 Reset 按钮（逐字段恢复默认）；搜索命中时匹配字段的标签高亮。

Scene View 用户设置包含相机缓动与加速、0.01–2.0 的速度范围、0.1–2.0 秒的缓动时长、加速速度、Shift 速度修饰器、动态裁剪以及相机 near/far 平面。编辑器加载时会迁移版本 2 的旧设置；自定义相机会保留在新速度范围中的相对位置。

## 项目文件

`<Name>.nullus` 使用简单的 `key=value` 文本格式，由 Launcher 写入、由编辑器与游戏读取。启动期选项不能在运行中修改。

```ini
gravity=-9.810000
executable_name=Game
x_resolution=1280
y_resolution=720
fullscreen=false
start_scene=
vsync=false
multi_sampling=true
samples=4
graphics_backend=DX12
dev_build=true
last_opened_scene=New Scene.scene
csharp_debugging=true
lua_panda_debugging=true
lua_panda_port=8818
stop_on_entry=false
enable_threaded_rendering=true
renderdoc_startup_capture_frames=0
```

| 键 | 含义 |
| --- | --- |
| `gravity` | 全局重力加速度 |
| `executable_name` | 游戏可执行文件名 |
| `x_resolution` / `y_resolution` | 启动分辨率 |
| `fullscreen` | 是否全屏 |
| `start_scene` | 启动场景；为空时使用 `last_opened_scene` |
| `vsync` | 垂直同步，游戏运行时读取同一键 |
| `multi_sampling` / `samples` | 多重采样开关与采样数 |
| `graphics_backend` | 首选图形后端名 |
| `dev_build` | 是否作为开发构建运行 |
| `last_opened_scene` | 编辑器上次打开的场景 |
| `csharp_debugging` | 是否启用 C# 调试支持 |
| `lua_panda_debugging` / `lua_panda_port` | LuaPanda 调试开关与端口 |
| `stop_on_entry` | 是否在入口处暂停 |
| `enable_threaded_rendering` | 是否启用线程化渲染 |
| `renderdoc_startup_capture_frames` | 启动后自动抓帧的帧号，`0` 表示关闭 |

缺失的键保留默认值。代码通过 `has*` 标志区分“显式写入的值”和“尚未迁移的旧项目”，因此新增键不会破坏已有工程。

## 项目设置

`Edit > Project Settings...` 打开 Project Settings 窗口，左侧分类页（Player / Graphics / Debugging / Tags / Layers）+ 右侧整页 Inspector。Player、Graphics、Debugging 各是一个独立的序列化设置对象（字段即原项目键：重力、分辨率、全屏、VSync、图形后端、线程化渲染、调试开关等），与用户偏好共用同一套发现与渲染管线。项目设置只以 `ProjectSettings/editor-settings.json` 为单一真值源：旧项目文件中同名键在首次打开时一次性迁入 JSON 并从项目文件删除；Launcher 与独立 Game 直接读该 JSON（缺失时回退读旧 INI 键）。修改的启动期键标注 `(restart)`，需重启编辑器后生效。同窗口的 Tags & Layers 页可编辑标签与用户层（8–31）名称，保存到 `ProjectSettings/tag-layer-settings.json`；`Untagged` 与内置层 0–7 固定，重复标签名会被拒绝。

项目设置保存在 `ProjectSettings/` 下，随项目一起提交。当前包含：

- **标签与层**：GameObject 的 `tag` 与 `layer` 取值来源；
- **项目级编辑器设置**：需要在团队间一致的编辑行为。

设置面板的写入通过序列化后端完成，字段结构由反射描述，设置对象本身也是可序列化对象。

## 用户设置

本机状态目录中的 `editor-settings.json` 保存本机偏好，按设置对象分组：

```json
{
  "objects": {
    "editor.large-scene": {
      "fields": {
        "enableHZBOcclusion": true
      }
    }
  }
}
```

切换某个开关后立即写回该文件（apply-on-change，崩溃不丢改动）。这一层位于项目之外，不会进入版本控制。少数键值（如窗口 Splitter 位置、当前页）存放在同目录的 `editor-prefs.json`（`EditorPrefs`），与设置对象文件独立。

## 渲染相关设置

- `editor.large-scene` 下的 HZB 遮挡开关用于大场景 A/B 验证，见[可见性与遮挡剔除](../large-scenes/visibility-occlusion.md)。
- Scene View 静态缓存默认关闭，避免在基准测量中因为画面未变化而跳过提交、虚高帧率。
- 候选渲染路径与可见性策略在项目设置中暴露为选项，默认值保持保守。

## 快捷键设置

`Edit > Shortcuts...` 打开 Shortcut Manager（顶部 Profile 下拉与 Import/Export、双模式搜索——按命令名或按绑定文本前缀、完整键盘+鼠标可视化、四态图例（未分配/上下文绑定/全局/混合）、左分类树（含 Binding Conflicts 与 Main Menu）、四列表格 Command/Context/Type/Shortcut）。绑定冲突在录制完成后弹出处理条：**Reassign**（清除冲突命令的同键槽位后绑定）/ **Create Conflict**（强制并存）/ **Cancel**。

快捷键配置按用户维度保存为命名 profile（本机状态目录 `shortcuts/<name>.inputprofile`，活动 profile 由 EditorPrefs 记住）。`Default` 为只读空 profile，在其上首次改绑会自动创建 `Default copy` 并切换。Profile 支持父级继承（新建/重命名时可选择 Parent）：每个 profile 是单文件 `<name>.shortcut`，存于模式目录 `shortcuts/<mode>/`（mode 由 EditorPrefs 的 `ShortcutManagement_ModeId` 给出，默认 `default`），文件内含 `id`、`parentId` 与自身覆盖；切换时按祖先链合并覆盖，后代只持久化自身增量；有子依赖的 profile 不能删除，成环的父级选择会被拒绝；把任意命令的绑定行拖放到键盘或鼠标可视化图的某个键/按钮上即可把该键绑给这个命令（拖放冲突同样走 Reassign/Create Conflict/Cancel）。运行时若一次按键同时命中多个命令，编辑器会弹出 Binding Conflict 窗口，由用户 Perform（执行一次）或 Rebind（清空其他候选的同键绑定后执行）；连续（Clutch）动作在首次触发时同样弹出，但只能 Rebind。冲突落败项保留在 unresolved 中并在面板顶部提示。

## 下一步

- [项目设置参考](../reference/layout-cli.md#项目文件)：命令行与目录约定的完整清单。
- [构建选项](../reference/build-options.md)：编译期开关。
