# Asset Browser 与导入

资产管线把磁盘上的源文件变成运行时可以直接使用、且可追踪来源的数据。Asset Browser 是这层管线的界面，资产数据库是它的实现。

## 资产分层

| 层 | 内容 | 位置 |
| --- | --- | --- |
| 源资产 | 用户提供的文件与脚本，例如模型、纹理、材质、场景、Prefab、C#/Lua 脚本 | `Assets/` |
| 导入元数据 | 每个源资产的标识、版本与导入设置 | 资产数据库 |
| 工件 | 导入生成的运行时数据，带平台与编码器信息 | 内容存储 |
| 清单 | 描述一个资产生成了哪些工件与依赖 | 随工件保存 |

源资产用 GUID 标识而不是路径。移动或重命名文件时引用仍然有效，路径只作为提示与显示。

反射 C++ 资产继承 `Core::Asset`，并在所属模块的反射注册完成后进入资产类型表。普通类型可使用默认描述；需要指定稳定类型 ID 和源扩展名时，可以标记一个无参数、返回 `AssetTypeDescriptor` 的静态函数：

```cpp
STRUCT(InventoryAsset) : Core::Asset
{
    GENERATED_BODY()
    PROPERTY() int capacity = 32;

    FUNCTION(Tag("AssetTypeDescriptor"))
    static Core::AssetTypeDescriptor DescribeInventory()
    {
        Core::AssetTypeDescriptor descriptor;
        descriptor.stableId = "game.inventory:inventory";
        descriptor.sourceExtensions = {".inventory"};
        return descriptor;
    }
};
```

函数名称可由类型自行选择。`Tag` 是通用反射元数据；同一函数需要多个标签时写在一个 `Tag` 中，例如 `Tag("AssetTypeDescriptor", "Category=game")`。默认类型 ID 基于 C++ 类型名，重命名类型时会改变；已发布类型应声明固定 ID。类型注册读取静态描述，创建资产实例发生在后续加载或编辑阶段。

编译器读取规范化资产定义时，会通过反射字段收集资产引用。Scene、Prefab
对象图、Material 引用和 UI 资源引用都通过工件发布依赖记录。打包阶段从 Cook 后的
Manifest 计算依赖闭包。Player 模板需要支持 Cook 写入的工件元数据。

调用 `AssetDatabase::CreateAsset` 时，使用已注册的扩展名和匹配的对象类型。编辑器会登记源文件并运行导入器，有效的已有元数据会保留原 GUID。例如，把纹理拖到渲染器上可创建原生 `.mat` 源文件并绑定导入后的主对象 `material:main`。编辑器和 `NullusMaterialCompile` 都能读取原生容器和受支持的文本材质定义。

`ExtractAsset` 会校验选中的子资产，将其内容导入同一目录库中尚未占用的可写路径。目标导入器必须能将该内容作为源数据读取。新主对象的发布与原子资产的移除在同一笔事务中完成。导入或提交失败时，原对象保留，操作新建且未被修改的文件会被清理。

材质的 `.mat` 源文件保存为带类型、资产身份和 Schema 版本的资产定义。`MaterialAsset`
的版本、Shader、父材质和参数中的纹理资产引用使用反射；参数变体、稀疏覆盖和采样器使用材质专用编码。
当前材质定义 Schema 为 3，旧 Schema 的字符串纹理引用在读取时迁移为类型化引用。
正式运行时通过 Manifest 解析材质的二维纹理和立方体纹理引用。立方体纹理工件的每个 Mip
包含六个面，同一资产引用的使用方共享已加载的资源。
编辑器可读取受支持的旧材质格式，保存时写成新的资产定义并保留 `.meta` 身份。模型导入生成的
材质子资产也编译为相同的结构化 Material Artifact。运行时从 Manifest 解析并解码材质定义，
再构造材质资源，不需要发布原始 `.mat` 文件。
将已有材质另存到新路径会创建新的 GUID；保存到已有 `.meta` 身份不匹配的路径会失败。

Input Actions 和 Input Profile 资产使用类型化配置字段。受支持的旧输入文件及早期
Schema 1 包装仍可读取；编译产物保存配置本身，而不是嵌套的 JSON 字符串。输入语义校验和
可选 Chord 仍由 Input 专用代码处理。
发布后的 Input 与 Physics 资源从运行时 Manifest 和工件包解析，Player 不需要这些源文件。
UI 字体和纹理引用需要有效的资产 GUID；路径用于显示和定位。运行时字体内容从已发布的工件加载，
UI 纹理通过 GUID 和子资产身份异步加载，准备完成后显示，并与其他加载同一工件的资源使用方共享纹理。

## Asset Browser

Asset Browser 提供：

- 文件夹、源资产与生成子资源的分层浏览（展开模型可查看其 Prefab/网格/材质等子资产：网格中以分组底板区分、列表中以缩进区分，展开状态持久化）；
- 名称搜索与类型分类；
- 工具栏类型筛选、面包屑导航，以及底部状态栏的图标大小滑块（16–96，64 及以下为列表视图，按住 `Ctrl` 滚动也可缩放）；内容区带可拖动滚动条，条目悬停高亮；文件夹右键菜单可加入/移除收藏，收藏显示在目录树顶部并持久化保存；搜索状态下工具栏书签按钮可把当前文件夹+查询+类型存为命名过滤器，出现在目录树 `Saved Searches` 区（点击应用，右键重命名或移除），同样持久化；
- 工具栏 `+` 按钮打开创建菜单，可创建文件夹、C#/Lua 脚本、UI 文档、粒子系统、Shader 与材质；右击条目（或目录树中的文件夹）弹出与其他面板相同的编辑器菜单：打开、预览、Create、Import New Asset、重命名、Labels、Copy、Duplicate、Delete、Reimport、收藏、Show in Explorer 与 Properties；右击空白处或目录树中的文件夹提供 Create、Import New Asset、Paste、Refresh 与 Show in Explorer；已保存搜索提供重命名与移除；
- 键盘导航：方向键、`Home`/`End`、`PageUp`/`PageDown` 移动选择，`Shift`+方向键扩展选择，`Enter` 打开，`F2` 或慢速二次点击已选中条目的名称重命名（快速双击仍为打开），`Esc` 关闭菜单，`Ctrl+A` 全选；工具栏 `Lock` 开关锁定后浏览器不再跟随外部选择跳转，目录树与内容区之间的分栏可拖动；
- 类型图标与异步缩略图；目录树（带文件夹图标）与网格条目为扁平样式，选中与悬停时高亮，网格名称在图标下方居中；
- 拖放：在浏览器内拖动选中条目（多选时整体拖动）到文件夹上移动，按住 `Ctrl` 改为复制（文件夹仅空目录可复制），目标文件夹会高亮（生成子资源不可拖动）；把操作系统文件拖到面板上导入当前文件夹；跨面板拖动：把条目（包括生成子资源）拖到 Scene View 或 Hierarchy 放置区松手即可创建对应对象（拖动时在 Scene View 中有预览代理）；拖到 Inspector 的对象引用字段上松手即按字段类型校验后赋值（悬停时字段高亮，组件属性、自定义编辑器字段与头部辅助字段均可），材质编辑器的 Shader 与父材质字段、纹理采样参数槽、精灵编辑器的纹理路径字段同样支持落点（VFX 编辑器当前没有引用字段）；多选时跨面板拖动同样整体携带；
- 对象引用选择器；
- 在 Asset View 面板中打开预览。

例如，将 `Assets/Prefabs/Cube 3.prefab` 拖到左侧文件夹树的 `Assets` 行，文件会移动到 `Assets/Cube 3.prefab`。悬停时检查目标目录。松开鼠标后，Prefab 和 `.meta` 一起移动，资产 ID 和预览保持不变。按 ID 保存的引用仍然有效，普通字符串中写死的路径不会跟随移动。拖回文件所在的目录时，光标显示禁止图标，按住 `Ctrl` 也不能放置。

将场景对象拖到文件夹创建 Prefab，或移动已有 Prefab 时，文件操作一旦成功，网格就会立即更新。后台导入期间，其他资产的缩略图保持可见。

在 Windows 上，移动物体时光标为带虚线框的箭头。复制时会带加号。把场景物体拖到资产浏览器创建并关联 Prefab 时，会出现链接箭头。无法放置时会显示禁止符号。

导入外部文件夹时，先在资产浏览器中打开目标目录，再从文件管理器把文件夹拖到面板上。**Import Folder** 会在后台复制整个目录，保留 `Bistro_v5_2/Textures` 等相对路径。复制完成后，文件夹会整体出现，编辑器会将支持的资产加入导入队列。同名文件夹会自动添加数字后缀，复制的资产会获得新 ID。内容未被修改时，可以一次撤销整次文件夹导入。

Windows 在扫描文件夹时弹出进度窗口。复制时显示已完成的文件数和总数，校验和发布文件夹后，窗口显示正在导入的资产。复制计数不含 `.meta`，只有受支持的源文件参与资产编译。

如果直接在文件管理器中把目录移入 `Assets`，编辑器需要在每级目录中创建 `.meta` 文件的权限。如果日志显示 `asset-meta-write-failed`，可先将受影响的文件夹移出 `Assets`，再通过资产浏览器拖入可写的目标目录。

缩略图按类型生成：纹理、材质球、模型预览、Prefab 预览与通用图标。生成失败时会记录原因并回退到类型图标，而不是留下空白项。

材质球、网格、模型、Prefab、立方体贴图球和音频波形的缩略图使用透明背景。未覆盖的区域会显示网格的底色、子资产分组底色或选中颜色。普通贴图是否显示自身的透明度取决于贴图的透明度导入设置。

材质球和 Prefab 缩略图使用引擎默认的场景渲染路径。FBX 和 glTF 的主模型按 Prefab 预览。预览相机使用独立灯光，不显示场景天空盒、粒子和调试叠加。展开模型后，网格子资产使用前向渲染和线框，材质子资产使用材质球。切换预览效果、更新相关参数或重新导入引用的 Shader 后，浏览器会优先异步刷新受影响的可见项。屏幕外的条目在回到视口时按需更新。内置 HLSL 及其包含文件由后台任务定期检查。

渲染效果可以在所属模块创建 `ScenePreviewEffectRegistration`，通过 `ScenePreviewEffect.views` 和 `renderer` 指定适用的预览与渲染路径。用 `configure` 设置独立视图，在 `shaderSources` 中返回实际使用的内置着色器路径。设置变化时调用 `Update`，将影响画面的参数写入 `configuration`，算法变化时递增 `version`。例如只为 `ScenePreviewKind::Prefab` 声明的延迟贴花不影响材质球和网格线框。

在网格中浏览已导入的 FBX 或 glTF 模型时，编辑器会分帧加载预览需要的网格和材质。无需将模型拖入场景。大型模型首次显示时可能先出现类型图标，预览完成后会自动替换。展开模型并滚动到材质子资产，可以看到带有该材质的完整球体。

预览请求由项目窗口按需发起。展开模型后，网格视图为可见子资产请求缩略图，列表优先显示已有图标。原生资产生产者调用 `AssetDatabase::CreateAsset` 或 `AssetDatabase::AddObjectToAsset` 时，可将 `AssetObjectRecord::thumbnail` 设为持有紧密排列 RGBA8 像素的 `AssetThumbnailComposedImage` 共享指针。提供的图片在资产发布后进入浏览器缓存，省略时由浏览器按需生成。

## 导入流程

正常启动时，编辑器会检查共享编译器的修订号和反射编码版本，按需重导过期工件。无需删除 `Library`。执行 `Editor.exe --editor-prewarm-assets D:\Projects\MyGame\MyGame.nullus` 会**强制重新导入全部启动资产**，完成后输出 `Asset prewarm completed` 和导入数量并退出。仅在需要重建工件时使用。

### 发布 Cook 结果

在编辑器中，导入一个资产时，主资产和本次导入的依赖会在同一个 `ArtifactDB` 中一起提交。若提交前源文件或 `.meta` 已更改，或者写入失败，数据库会保留上次提交的记录。

`NullusBuild` 用 `ImportedAssetDB::SaveUpsertsIfUnchanged` 将本批写入的源资产和目标平台记录一起提交到 `Library/ArtifactDB`。例如，重新编译带内嵌纹理的模型时，模型与新生成的纹理一起发布，其他平台的记录保持原样。

提交前会复查数据库版本和输入文件。若报告 `cook-database-conflict`，请等其他写入任务结束后重试。若报告 `cook-stale-result`，请确认源文件、`.meta` 和依赖已保存，再重新运行 Cook。这两种情况都会保留上次提交的清单。

使用 `NullusBuild assets --project MyGame.nullus --filter Main.scene` 可以查看场景在各平台的发布记录。平台和状态计数覆盖整个数据库，`--filter` 只筛选后面的源路径明细。

### 读取序列化工件

打包时请保留 Player 模板的 `Assets/Engine/Shaders`。渲染器通过 `:Shaders/` 别名加载随引擎安装的内置 HLSL，例如 `:Shaders/SwapchainOutput.hlsl`。项目着色器仍须作为工件发布。`--package-self-test` 校验内容包和启动引用。检查实际显示时还应启动 Player 并确认已输出画面。

运行时清单 v1 使用源 GUID 和子资产键，v2 使用包内相对文件名和非零局部 ID。例如，`ObjectIdentifier::Packaged("levels/first", 1)` 与 `ObjectIdentifier::Packaged("levels/second", 1)` 表示不同对象。`Assets/`、`Packages/`、`Library/` 下的工程路径不能用作包内文件名。已有 GUID 引用的路径仍然只是提示。

`RuntimeAssetDatabase` 为 v2 选择 `PathNamePersistentManager`。清单记录每个对象的存储哈希和依赖。每个根的 `preloadData` 列表以根对象自身结尾，AssetPack 按引用选择同一批对象。依赖缺失、身份重复、存储哈希不匹配或预载列表不完整都会使清单校验失败。

读取整个工件使用 `ReadSerializedFile`。只查询元数据时，使用 `SerializedFileFileStream::ReadPrefix`。第二版保留 64 字节文件头，在载荷前增加类型表、对象索引和外部文件表。每个对象的索引项记录类型以及相对载荷起点的字节范围，可用 `metadata.FindObject(localId)` 查找。外部文件编号从 1 开始，编号 0 指向本文件。

例如，`stream.ReadObject(ArtifactType::Mesh, 1u, localId, maxBytes)` 会检查文件类型、模式版本、索引和选中对象的校验值。对象不存在或超过 `maxBytes` 时返回空值。整文件读取还会核对完整载荷哈希。第一版文件仍可按无索引载荷读取，重新写入后升级到第二版。

场景与 Prefab 的新工件只在 `SerializedFile` 中保存对象索引。先用 `stream.ReadObject(ArtifactType::Prefab, 1u, localId)` 读取文件内编号对应的字节，再用 `ObjectGraphBinaryCache::ReadRecord` 解码。整图加载仍能读取带内部索引的旧版 v3 对象图。重新烘焙工件或重建缓存时，会写出不带内部索引的 v2 对象图。已有工件可以继续使用。

构建收集器通过 `BuildDependencyCollector::SerializeForPlayer` 转换已选中的 Cook 工件。转换时读取存储字节并校验每份内容的哈希。场景和 Prefab 根对象的文件内 ID 为 1，其他对象依次编号，本地引用同步重映射。每个被引用文件都会写入序列化文件的外部引用表。结构化字段保留二进制布局，资产引用使用包内路径。物理原生数据、压缩纹理块和编码音频保留原始负载。不同资源包选中的相同文件共用一份内容寻址存储。

新构建的 Player 使用 v2 版 `Data/User/RuntimeAssetManifest.json`。构建器在 Cook 时解析配置的启动场景，将 `start_scene_file` 和 `start_scene_local_id` 写入 `Game.ini`。普通场景和 ECS 场景都必须对应清单中已发布的根对象。启动场景工件缺失或过期时打包失败。旧版 v1 包继续使用 `start_scene_asset` 和 `start_scene_subasset`。

使用 `--package-self-test` 运行打包后的可执行文件，可以在不打开游戏窗口的情况下检查挂载包、启动引用和序列化数据。Windows 的 ZIP 检查使用系统 `tar.exe` 解压到临时目录并运行相同的检查。Player 模板排除 `Assets/Engine/Library` 及其生成的着色器缓存。

v2 Player 根据序列化文件的类型表读取资源。宿主安装运行时数据库和资源生命周期注册表后，可通过 `database.PlayerFiles()->Load<T>(reference, ownerToken, error)` 获取资源句柄。将 UI 文档引用传给纹理加载接口时会返回类型错误。场景、ECS、UI 和 Sprite 从已挂载的内容包解析引用，运行时无需原工程。使用包内纹理路径的 Sprite 负载采用版本 5，旧版开发工件仍可读取。

打包时，构建器会同时转换场景和 Prefab 的对象引用、反射字段和覆盖值。粒子系统只保留当前渲染器使用的材质、纹理和网格引用，包内的粒子程序版本为 8，使用文件路径和本地 ID。源文件和版本 7 开发工件仍使用 GUID。ECS 通过子资产键区分同一源文件内的网格和材质，资源表记录转换后文件的内容哈希。

在关闭编辑器后，可在项目根目录的 `<项目名>.nullus` 中设置 `play_mode_preload_references=true`，再打开工程进入 Play。编辑器会在创建沙盒前，使用同一份已发布的清单读取场景引用的工件及其依赖，校验身份和内容哈希，再同步绑定引用。缺失、过期或无法唯一解析的引用会阻止进入 Play，编辑场景保持原样。修复引用或重新导入后可重试。默认值为 `false`，编辑器按需解析引用。独立 Player 不读取此开关。

ShaderLab 导入器只编译 `.shader` 文件。`.hlsl` 和 `.glsl` 文件可以作为着色器的源依赖，编辑器不会把它们单独当作 ShaderLab 资产预导入。模型预览可先打开已校验的 Prefab 对象图。将模型放入场景时还会检查网格、材质和纹理工件。若依赖丢失，可重新导入该模型。启动检查发现生成材质损坏时会重新导入模型，仍然有效的外部纹理可继续复用。

### 指定编辑器导入所用的工程

在 Windows 上，模型导入器等声明需要隔离的原生编译器使用独立的 Editor 子进程。Worker 读取已提交的数据库，并接收当前批次待发布的清单。主进程复核源文件和元数据版本后统一发布。通信中断后会换一个 Worker 重试一次。连续两次断连时，编辑器报告 `assetdatabase-import-worker-crashed` 并保留上次成功的工件。首次导入且没有可用工件时，编辑器会保留带源 GUID 的默认资产，其下没有可加载的产物。重新导入源文件即可重试。取消操作会释放 Worker，不创建默认资产。

`NLS_IMPORT_WORKER_COUNT` 可将进程数设为 1 至 4。`NLS_IMPORT_WORKER_EXE` 用绝对路径指定匹配的 Editor 可执行文件。设置 `NLS_MODEL_IMPORT_WORKER=0` 可使用进程内导入。其他平台使用进程内导入。`NLS_ASSET_IMPORT_WORKERS` 单独控制每批的并行任务数。

移动源文件时应尽量同时移动 `.meta`。如果只移动了源文件，完整刷新时会在同一个可写挂载中查找内容一致、扩展名相同的新文件。只有候选唯一且旧 `.meta` 中的 GUID 与原目录记录一致，才会恢复原 GUID 和导入设置。存在多个同内容候选时，各文件使用独立身份。定向刷新不会搜索孤立的元数据。

编辑器批量导入时先对整个请求分类，再按每批最多 8 个源文件分组。已注册的运行时代码先于需要后处理的资产执行。每个阶段中，导入器可以用 `getImportOrder` 回调覆盖执行顺序，不改变导入器的选择优先级。注册时声明的加载器和编解码器 ID 必须匹配资产类型中的同一条路由。

编辑器会在分类前和每个阶段结束时检查源库代数。代数变化后会刷新并重新分类。连续变化会以 `assetdatabase-import-snapshot-changed` 结束本轮导入，待源文件稳定后可重试。

编辑器、导入设置和 `NullusMaterialCompile` 共用 `Library/SourceAssetDB` 中的持久目录。打开失败时，请检查诊断中的目录及写入权限。打开失败不会改写源文件的元数据。

调用 `AssetDatabase::RefreshSources(roots, paths)` 可以只刷新 `paths` 指定的物理文件。结果包含库中未变更的记录，请先检查 `ok`，再调用 `FindById` 或 `FindByPath`。路径列表为空时扫描全部挂载。移动源文件时连同 `.meta` 一起移动可以保留 GUID。

在编辑器 C++ 代码中包含 `Assets/AssetDatabase.h`，在主线程调用这些函数。`AssetDatabase::Initialize(roots)` 刷新成功后才切换默认工程。要查看另一个工程，请在每次调用时显式传入该工程的挂载列表。显式传入空列表会失败，省略挂载列表则使用默认工程。

```cpp
using namespace NLS::Editor;
const auto roots = MakeProjectEditorAssetRoots(projectRoot);
if (AssetDatabase::Refresh(roots))
{
    const auto manifest = AssetDatabase::GetArtifactManifestForAssetPath("Assets/Textures/Icon.png", roots);
}
```

如果指定工程已发布该纹理，查询会返回这个工程的清单，默认工程保持不变。数据库按挂载顺序、源目录、Library 路径、挂载路径、只读标记、身份命名空间和访问模式区分。运行时模式拒绝编辑器导入。

调用 `PrepareAssetImport`、`CommitPreparedAssetImport` 和 `AbortPreparedAssetImport` 时使用相同的挂载列表。嵌套导入按准备顺序从后向前结束，最外层提交时才发布。写入失败后需要重新准备。`Shutdown()` 会释放所有工程并使待提交的句柄失效。

每次 `StartAssetEditing(roots)` 都要配对调用 `StopAssetEditing(roots)`。嵌套编辑时，同一源只排队一次，强制重导请求会保留。最外层编辑结束后才会发布，预览在成功提交后注册。编辑期间如果其他写入者替换了数据库，请刷新并重试受影响的导入。

后台任务可用 `AssetDatabase::GetPublishedState(roots)` 保留只读视图。确认返回的 `view` 有效后，调用 `AssetDatabase::GUIDToAssetPath(*view, guid)` 或 `AssetDatabase::LoadAllAssetsAtPath(*view, path)` 查询。工程刷新后，已保留的视图仍能查到发布时的路径。视图只保留目录和清单数据，使用工件前仍需检查文件是否存在。

工程不再使用时调用 `AssetDatabase::Close(roots)`。如果编辑或发布批次尚未结束，调用会返回 `false`。请先结束批次再关闭工程。关闭后重新定向刷新时，初始视图只包含指定的源文件。

### 按需导入对象

编辑器宿主可在安排工程刷新前调用 `NLS::Editor::AssetDatabase::SetImportMode(NLS::Editor::AssetDatabase::ImportMode::OnDemand, roots)`。此设置仅作用于指定挂载，默认值是 `ImportMode::Eager`。按需模式只预导仍有存活对象或资源的源资产。仅预留实例 ID 不会触发预导入。显式强制预热仍会处理选中的候选资产。

使用 `using namespace NLS::Editor::AssetDatabase;` 后，调用 `LoadMainAssetAtPath("Assets/Icon.png", roots)` 会导入缺失或过期的图标。子资产、Prefab 和工件路径查询也会解析源资产。目录查询和不可变快照读取不触发导入。编辑或发布批次打开期间只能看到上次提交的对象，批次结束后可以再次查询缺失对象。

### 选择导入器

原生编译器在实现旁声明 `NLS::Core::RegisteredImporter`。包含 `Assets/ImporterRegistry.h`，在模块初始化期间调用 `ImporterRegistry::DeclareBuiltin`。反射类型就绪后，`ImporterRegistry::Instance()` 会检查类型描述符和主工件路线。类型包含多条路线时，需要指定主工件。需要即时注册和错误信息时使用 `RegisterImporter(entry, &error)`。

调用 `SelectImporter(descriptor, source)` 时传入源文件名。系统先尝试 `selectionPriority` 较小的候选项，同优先级按注册顺序处理。扩展名、文件名前缀和后缀筛选忽略大小写。`canImport` 拒绝后继续尝试下一个候选项。只有启用通用序列化器的描述符可使用通用结构化编译器。脚本导入器优先级为 `-1`，选择条件冲突时拒绝注册。脚本和插件导入器均须在进程内执行。

通过 `getImportOrder` 调整任务执行顺序，选择优先级保持不变。将 `cacheable` 设为 `false` 可强制执行编译。依赖平台的导入器会把目标平台计入新鲜度判断。清单仍保留输出平台。例如使用 `win64` 键时，从 DX12 切换到 Vulkan 会使先前的 DX12 纹理编码缓存失效。

通过 `getHashOfImportedAssetDependencyHints` 返回可选的工件依赖。依赖可能尚无工件时，请提供相对工程的源文件路径。有工件时记录工件内容哈希，没有工件时记录源文件哈希。编译器会与 `CanonicalAssetResult::dependencies` 中的直接声明合并去重，无法解析依赖时报告错误。

### 导入一个模型或纹理

前置条件：项目已打开，源文件是[模型、网格与纹理](models-textures.md)列出的受支持格式。

1. 在 Asset Browser 中选择目标目录，用 `Show in explorer` 打开其磁盘位置，或直接打开项目 `Assets/`。
2. 把模型及其依赖纹理复制到该目录，保留模型引用的相对目录结构。复制来源在项目外时，只复制源文件，不复制其他项目的 `Library/`。
3. 回到编辑器，等待资产监听器完成刷新与导入。在 Console 查看失败诊断；大型模型的缩略图可能晚于资产条目出现。
4. 展开模型查看生成的 Prefab/网格/材质子资源，把 Prefab 拖到 Hierarchy。纹理可拖到兼容的材质引用字段。
5. 修改外部源文件并保存可触发增量导入；需要强制重建时右键源资产选择 `Reimport`。生成子资产不能当成独立源文件覆盖。

预期结果：Asset Browser 出现源资产与适用的子资源，模型实例可在场景中选中，Console 没有导入错误。

当前 `Import Here...` 与在 Asset Browser 中创建场景仍不可用。导入使用复制到 `Assets/` 的流程；文件夹、脚本、UI 文档、粒子系统、Shader 与材质通过工具栏 `+` 菜单创建，场景从 `File` 菜单新建与保存。改名或移动已有资产时使用编辑器操作并保留其 `.meta` 身份数据，单独移动源文件可能改变引用身份。

```text
源文件变化
  -> 资产监听器标记脏
  -> 选择导入器并按导入设置执行
  -> 生成工件并写入清单
  -> 资产数据库发布新版本
  -> 编辑器刷新引用与预览
```

导入设置按资产保存，改变设置会重新生成工件而不是原地修改。
文件监听器会将具有共享编译能力的资产纳入预导入，包括 Input 和 Physics 资产；
输入与依赖未变化时可复用有效的已发布工件。
若提交前发现源文件、导入设置或构建依赖已变化，编辑器保留上一版已发布工件；
监听器触发的预导入会重新规划并最多自动重试一次。持续发生冲突时，请查看 Console 中的诊断后重试。
只读挂载中的资产没有 `.meta` 时，编辑器使用挂载提供的稳定身份和默认元数据参与构建，
不会向只读目录写入 `.meta`。距离场的独立构建也会在发布前重新检查设置；
旧模型的距离场源数据迁移还会检查模型源文件。

Scene 和 Prefab 源文件仍可在编辑器中修改。Cook 将对象图写入对应工件，发布后的
Player 从运行时 Manifest 加载工件，再实例化或激活场景。ECS Scene/Prefab 使用自己的
WorldArchive 编码，同时沿用工件和 Manifest 协议。

编辑器提供无界面的预热入口，用于在计时或发布前把导入一次性做完：

```powershell
Tools/Performance/Warm-NullusProjectAssets.ps1 -ProjectPath .\TestProject\TestProject.nullus
```

脚本会完整导入启动源资产并校验可用磁盘空间，一次性迁移耗时不计入启动验收。

## 启动导入、Worker 与缓存维护

启动时会先扫描项目资产源并显示已检查数与总数；随后默认同步导入变更资产，并显示导入进度，编辑器与场景在导入完成后才可用，因此场景不会以未导入物体的状态打开。设置 `NLS_STARTUP_IMPORT_BACKGROUND=1` 可改用降级后台模式：编辑器窗口先打开，导入持续进行，资产随完成依次可用，进入 Play 时仍等待导入结束，关闭编辑器会取消未完成的导入。进入 Play 还会等待未完成的 C# 脚本编译结束，不会用旧程序集直接运行。

单个资产的导入失败永不阻断启动。失败源在文件与导入器都未变化时记为负缓存条目，不再重试，直到源或导入器变化；在此期间每次启动都会在 Console 中报告。

编辑器会根据已注册的导入器检查启动资产，包括 `.scene` 场景文件。关闭编辑器后修改场景，下次启动时会重新导入该场景。模型导入器会把模型和它生成的纹理一同写入资产数据库。纹理工件的内容哈希发生变化时，编辑器会在恢复场景前重新导入引用旧哈希的模型，无需删除 `Library` 或重新放置 Prefab 实例。

启动缓存会核对源文件、`.meta` 导入设置、导入器版本、构建目标和依赖内容。编辑器首次读取旧版 `Library/Editor/StartupAssetPreimport.stamp` 时会将索引重建为版本 13。其他进程修改 ArtifactDB 后，编辑器会重新核对清单，继续使用仍然有效的工件。

浏览、悬停和滚动资源列表时，Project 窗口按需显示缩略图。把模型或 Prefab 拖入 Scene 视图后，编辑器才为当前拖动的资源准备场景预览。移动鼠标可调整预览位置，离开视图或取消拖动会移除预览。放下时，已有的预览会成为场景对象，整个创建过程只产生一条撤销记录。预览尚未加载时也可以直接放下，编辑器会通过资源创建流程完成放置。

编辑期拖放同样异步：把尚未导入的模型或 Prefab 拖入 Hierarchy 或 Scene 视图时，导入在后台任务中执行而非阻塞 UI，导入提交后对象随即出现（仍是单个可撤销的创建操作）。工件已最新的拖放立即创建；完成后的 Undo/Redo 不会重新导入。

设置 `NLS_ARTIFACT_CACHE_DIR` 指向共享目录后，内容寻址工件可在工程与机器之间复用：提交后的工件会复制入缓存，后续生成相同内容的导入直接从缓存复制而非重写。Radiance HDR 纹理（`.hdr`）导入为 `RGBA16F` 工件。

如需回收不再被任何 Manifest 引用的工件（例如多次以不同设置重导入的遗留），可先干跑再正式执行：

```powershell
Editor.exe .\TestProject --editor-collect-artifacts-gc-dry-run
Editor.exe .\TestProject --editor-collect-artifacts-gc
```

回收只删除超过 24 小时的文件（可用 `NLS_ARTIFACT_GC_MIN_AGE_HOURS` 覆盖），因此不会清除正在运行的编辑器产生的工件。每次导入的耗时与结果记录在 `Library/Editor/import-activity.jsonl`。

旧的 `.ui` 扩展名已退役：UI 文档使用 `.nxml`，`.ui` 源文件不再被纳入导入计划。

## 导入设置存储

纹理与静态网格的导入设置以快照结构保存，字段是显式的、可序列化的：

- 纹理：类型、颜色空间、Alpha、Mip、最大尺寸、缩放策略、压缩意图与逐平台覆盖；
- 静态网格：LOD 组、最小 LOD、是否自动计算 LOD 屏幕尺寸，以及每个 LOD 源模型的类型、屏幕尺寸与网格数据。

具体默认值与影响见[模型、网格与纹理](models-textures.md)。

## 脚本与场景资产

C# 与 Lua 脚本同样作为资产参与管线：

- 保存 C# 脚本触发增量构建，成功后热重载；
- 脚本清单把可序列化字段暴露给编辑器与序列化；
- 场景与 Prefab 是资产，可以由其他资产引用。

详见[脚本系统概览](../scripting/overview.md)。

## 编辑器脚本扩展

项目内的 `Assets/**/Editor/**/*.cs` 会编译成独立的编辑器程序集，只在编辑器进程中加载，可以注册自定义 Inspector 与工具窗口。见[编辑器脚本扩展](../architecture/editor-extensions.md)。

## 下一步

- [模型、网格与纹理](models-textures.md)：具体导入设置与构建行为。
- [引用、工件与缓存](references.md)：依赖关系与运行时数据存放规则。
