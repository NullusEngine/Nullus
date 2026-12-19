# 反射与序列化

反射同时驱动三件事：编辑器界面、场景与 Prefab 序列化、脚本 API 清单。三者共用一份元数据，因此“能序列化的字段”和“能编辑的字段”默认一致。

## 反射链路

```text
C++ 声明（CLASS / STRUCT / ENUM / PROPERTY / FUNCTION）
    |
    v
Tools/MetaParser 解析
    |
    v
Runtime/<Module>/Gen/ 与 Project/<Target>/Gen/
    |
    v
运行时注册到反射数据库
    |
    +--> Inspector 控件
    +--> 对象图序列化
    +--> 脚本 API 清单
```

不要手工编辑 `Gen/` 目录下的任何文件。

`meta::Variant` 对通过 `WrapObject` 或 `NoCopy` 引用的 `Object` 只提供借用视图，不接管对象所有权。当 `T` 是非指针的 Object 派生类型时，`GetValue<T>()` 对不兼容类型或空对象抛出 `std::bad_cast`；调用方需保证对象在视图使用期间存活。

`Core::Asset` 继承 `NamedObject`，并为所有资产持有唯一的反射字段 `name`。资产的 `GetName` 与 `SetName` 都访问这个字段，因此 Inspector 编辑、序列化数据和运行时调用不会出现分叉。具体反射资产拥有独立的 `Object` 身份，不能复制或移动；需要工作副本时应创建新对象并复制作者数据。通过反射创建时可使用 `meta::TypeCreator::Instance` 持有对象，其 `Variant` 只借用该对象。MetaParser 与运行时 `Type::GetAllFields` 都会沿公开的模板中间基类和反射基类边界查找字段，包括没有自有字段的包装资产。

## 格式无关的资产 Transfer

可持久化资产只覆盖一个格式无关的虚函数：

```cpp
virtual void Transfer(Core::ObjectArchive& archive);
```

默认实现通过动态反射类型遍历可序列化字段。普通资产不需要编写重复的读写代码；确实有专用布局的资产可覆盖 `Transfer`，通过 `TransferField`、`TransferSequence` 和 `TransferObject` 组合反射字段与专用数据。读写方向由 `archive.IsReading()` / `archive.IsWriting()` 提供，资产类型不接收 `nlohmann::json`。

`ObjectArchive` 遍历反射字段，`TransferBase` 负责具体编码。JSON 文本和二进制归档共用字段传输规则。直接读写二进制时选择 `SerializationFormat::Binary`。`AssetDefinitionSerializer` 在文件边界添加身份和版本信息。

反射资产声明稳定 ID 和源扩展名后，默认使用结构化导入器。描述符可以为单个结构化输出指定自己的编码和加载器 ID。编辑器和 Cook 选择声明的输出，开发清单按加载器 ID 选择，Player 文件按编码 ID 选择。同一工件类型的两种 ID 必须能相互唯一确定。例如，纹理默认以图像为主输出，Sprite 子资产使用单独的 Sprite 记录。

读取需要迁移的 JSON 定义时，使用 `AssetDefinitionSerializer::ReadDocument` 先校验类型、标识和版本。读取器默认只接受 `expectedSchemaVersion`。当解码器支持连续多个版本时，可以设置 `minimumSchemaVersion`。例如，最低版本为 2、期望版本为 3 时，允许读取版本 2 和 3。CBOR 和二进制归档采用相同规则。开启 `allowLegacyValue` 后，还可以读取没有定义头的源对象。

将 `AssetDefinitionWriteOptions::purpose` 设为 `TransferPurpose::GameRelease` 可以在写出 Player 数据时省略标记为 `EditorOnly` 或 `Transient` 的反射字段。这条规则同样适用于嵌套对象和数组元素。自定义传输函数可以用 `archive.IsGameRelease()` 判断是否需要写出编辑器数据。默认的 `Document` 用途保留编辑时的字段。例如，标记为临时的预览引用会保留在源文件中，发布时会被省略。

通用结构化资产的 Cook 在非编辑器目标上使用发布用途，校验缓存时使用相同规则。场景和 Prefab 的对象图写入仍走各自的序列化路径。

通过 `SerializedFileFileStream` 随机读取时，每个打开的文件共用一个 `BlockCacheReader`。流在整个生命周期内使用打开时的文件或挂载源。默认用两个 7 KiB 缓存块处理小范围读取，大段顺序数据按不超过 256 KiB 的分块直接写入目标缓冲区。`ReadRanges` 在分块之间检查取消请求。每个读取线程应使用独立的流。

对象序列化格式与源文件语法是不同边界。比如 NXML、NSS、Shader 或外部模型文件由各自的 reader/importer 解析原文；无需把这些语法伪装成反射字段。若一个资产的持久化值是原文字符串，它可以作为一个字段通过同一 Archive 保存；解析、校验与编译仍由所属类型处理。

## 当前资产类型路径矩阵

下表区分源文件解析、资产定义 Transfer、Cook Artifact 和运行时消费。类型清单来自 `AssetTypeRegistry`；有些行使用专用文档或二进制 Codec，不会强制经过反射字段遍历。

| 资产类型与源格式 | 源解析与作者数据 | 序列化/编译产物 | 运行时消费与迁移状态 |
| --- | --- | --- | --- |
| Scene / Prefab（`.scene`、`.prefab`） | 含反射字段和引用的可编辑 JSON 对象图 | Cook 将场景、Prefab 及模型生成的 Prefab 写为带本地对象索引的二进制记录 | `ReadObjectGraphArtifact` 支持当前二进制记录和旧 JSON 载荷，`ObjectGraphInstantiator` 负责重建对象图 |
| ECS Scene / ECS Prefab（`.ecsscene`、`.ecsprefab`） | `WorldArchive` 与 `ComponentCodec` 处理 Entity、Component 和资源依赖 | `WorldArchive::Encode` 输出 `ComponentJson` 文档，再由专用 ECS 编译路径生成 Artifact | `WorldArchive::Parse` / `Instantiate` 重建 ECS World；仍是独立 JSON 文档路径 |
| Material（`.mat`） | JSON AssetDefinition envelope 加载 `MaterialAsset` | `MaterialAsset::Transfer` 统一字段访问；Material Compiler 写入专用 Material Artifact | `AssetLoadService` 与 Material Loader 消费；源 Definition 仍是 JSON |
| Input Actions / Input Profile（`.inputactions`、`.inputprofile`） | JSON AssetDefinition envelope 加载反射定义 | `Transfer` 将作者字段写入二进制结构化工件 | Editor Import 和 Cook 通过 `GenericStructuredArtifactCodec` 写入工件，由 `AssetLoadService` 的结构化加载器解码 |
| Animation（`.animclip`、`.animgraph`、`.blendspace`、`.bonemask`） | Animation 文档读取器与反射定义 | Clip、Graph、BoneMask 有专用 `Transfer`；编译器生成类型化 Animation Artifact | Animation Loader 消费；文件源仍可为 JSON，Artifact 路径复用类型 Codec |
| Physics（`.physmat`、`.collisionmesh`、`.physshape`） | JSON AssetDefinition envelope 与几何/引用校验 | 专用 `Transfer` 与 Physics Cooker 生成平台相关 Artifact | Physics Loader 解码；反射字段和几何专用编码共用同一 Transfer 入口 |
| UI（`.nxml`、`.nss`） | NXML / NSS Reader 解析原文；UI 资产 Transfer 保存规范化文本或类型化视觉树数据 | NXML 生成 `VisualTreeAsset` Artifact；NSS 使用样式表专用 Codec | UI Asset Loader 消费类型化结果；源语法仍由 Reader 负责 |
| VFX（`.vfx`、`.vfxscript`、`.vfxemitter`） | 带版本号的系统、脚本和发射器文档 | `ObjectArchive::TransferDocument` 在 JSON、CBOR 和二进制归档中传递嵌套字段与数组。`GameRelease` 省略编辑器数据。 | VFX 编译器生成运行时程序。Player 打包时重映射生效的渲染器引用。 |
| Model / Texture / Audio / Font / Shader（FBX、PNG、WAV、TTF、Shader 源文件等） | 各自的 Importer、预处理器或源格式 Reader | 专用 Compiler / Artifact Codec，按目标平台产生产物 | 类型化 Loader 构造运行时资源；原始大块数据不逐字段反射序列化 |
| Script / Shader Function | 源代码或模块专用 Reader / 编译器 | 按 BuildOnly 或模块构建能力生成代码产物 | 不要求普通 Runtime Asset Loader |

新结构化工件使用 `nullus.binary-transfer.v1` 编码。`SerializedFile` 类型表记录根字段布局。载荷存储小端标量、带长度的字符串、序列和带存在位的具名字段。`GenericStructuredArtifactCodec::Decode` 也可以读取旧 CBOR 载荷。`.mat` 等可编辑定义的源文件继续使用 JSON。

二进制读取会保留缺失字段的默认值，并跳过已删除的字段。诊断列表分别用 `binary-field-missing` 和 `binary-field-removed` 标记这两种情况。标记 `FormerlySerializedAs("maxStack")` 的字段可以按旧名读取。类型不匹配、数据截断或资产身份错误时，读取失败。

## 写入反射的写法

### 内联类型

```cpp
CLASS(MyType) : public NLS::Object
{
public:
    GENERATED_BODY()

    PROPERTY()
    float speed = 1.0f;
};
```

### 枚举

```cpp
ENUM(MyMode) : uint8_t
{
    A,
    B
};
```

### 访问器属性

使用 `PROPERTY(Getter(...), Setter(...))` 在字段上绑定公开访问器。反射属性使用字段名；`FUNCTION()` 用于登记可调用函数。

```cpp
PROPERTY(Getter(GetSpeed), Setter(SetSpeed))
float speed = 1.0f;

float GetSpeed() const { return speed; }
void SetSpeed(float value) { speed = value; }
```

### 函数元数据

`FUNCTION(...)` 可以携带已反射的 `MetaProperty`，生成器会把标记注册到函数的反射信息。静态函数通过 `meta::Type::GetStaticMethod` 查询。

无结构化参数的通用标记可使用 `Tag`，例如 `FUNCTION(Tag("AssetTypeDescriptor", "Category=game"))`。通过 `GetProperty<meta::Tag>()` 获取后使用 `HasTag` 和 `GetTag` 查询。多个标签放在同一个 `Tag` 中，因为每个反射对象对同一元数据类型只保留一个属性；`GetTag` 返回的视图在该 `Tag` 存在且未修改时有效。

全部内置元数据、标签及其当前消费方见[反射元数据与标签](reflection-metadata.md)。

```cpp
FUNCTION(Inherit, Tooltip("Creates a descriptor"))
static int Describe() { return 1; }
```

`Inherit` 让静态函数及其元数据进入派生类型的反射信息。派生类型声明同名函数时，遵循 C++ 名称隐藏规则。`Inherit` 只能用于静态函数。

### 类外声明

数学库基础类型可以使用外部反射注册。其他类型在自身声明中使用 `CLASS`、`STRUCT` 或 `ENUM`，由 MetaParser 生成注册代码。

## 解析路径

- 反射类型主体和顶层 `ENUM()` 通过 `Tools/MetaParser` 的 CppAst 解析路径处理，生成到 `Runtime/<Module>/Gen/` 与 `Project/<Target>/Gen/`；
- 解析器只在少数位置使用正则辅助（提取外部声明类型名、断言宏存在等），
  不存在独立的"文本解析器"实现。

## 准入规则

坚持消费者驱动：只有存在真实消费者时才反射。

| 问题 | 结论 |
| --- | --- |
| 编辑器需要查看或编辑它？ | 反射 |
| 序列化需要遍历它的字段？ | 反射 |
| 运行时要通过 `meta::Type` 创建、查询或比较它？ | 反射 |
| 它是别的已反射属性依赖的值类型或枚举？ | 反射 |
| 它只是缓存、辅助实现、临时状态或消费者无法处理的句柄？ | 不反射 |

不要因为类型是 `public` 就默认反射它。

## 运行时注册

每个运行时模块生成自己的 link 函数，例如 `LinkReflectionTypes_NLS_Base`、`LinkReflectionTypes_NLS_Core`、`LinkReflectionTypes_NLS_Engine`。数据库初始化时调用这些函数完成注册。

## 对象图序列化

场景与 Prefab 使用同一套对象图格式：

| 元素 | 表达方式 |
| --- | --- |
| 对象 | GUID 支撑的 `ObjectRecord` |
| 普通状态 | 反射字段 |
| 生命周期归属 | `$owned` 关系 |
| 场景内引用 | 非零 `fileID`、空 `guid`、`type = NonAssetType` |
| 资产引用 | 非零 `fileID`、有效资产 `guid`、资产类型；`filePath` 只是提示 |
| Prefab 差异 | 补丁操作，而非按对象类型的专用载荷 |

旧的 `$ref` 与 `$asset` 形式不再被读取器接受。使用 `$owned` 表达归属，使用 `fileID`/`guid`/`type` 表达引用。

## 对象引用类型

C++ 侧的对象引用是 `NLS::Engine::Serialize::ObjectRef<T>`：

```cpp
PROPERTY()
Engine::Serialize::ObjectRef<Engine::Assets::SpriteAsset> sprite;
```

它只保存 `InstanceID`；持久身份由 `PersistentManager` 映射成 `ObjectIdentifier`（`fileID`/`guid`/`type`）后写进文档。

> 迁移说明：该类型原名 `PPtr`。改名后 `PPtr<T>` 仍作为
> 弃用别名保留一个周期，`PPtr.h` / `PPtrResourceTypes.h` / `ObjectGraphPPtr.h`
> 也保留为转发头。旧场景与 Prefab 文件不受影响，因为文档里只存整数
> `fileID`/`guid`/`type`，不存类型名字符串。反序列化同时接受
> `NLS::Engine::Serialize::PPtr<...>` 与 `...::ObjectRef<...>` 两种类型名前缀。

## 读写流程

`ObjectGraphSerializer` 写出反射字段，并在字段之外单独记录图关系。`ObjectGraphInstantiator` 分阶段实例化：

1. 创建已知对象；
2. 应用反射字段；
3. 解析关系；
4. 重建场景缓存。

## 加载策略

- **编辑器策略**：保留未知记录与未解析的资产引用，并记录诊断，让文档可以在不丢失可恢复数据的前提下往返；
- **运行时策略**：遇到未知或非法数据直接失败，不静默丢弃。

这条差异是刻意的：编辑器需要容错，运行时需要确定性。

## 已废弃的旧模型

`GameobjectSerialize` 适配器与 `SerializedSceneData` / `SerializedActorData` / `SerializedComponentData` 载荷模型不属于维护中的运行时场景加载路径。

## 序列化扩展点

状态无法用反射字段表达的组件可以重写：

```cpp
virtual bool SerializeObjectGraphProperties(
    std::vector<NLS::Engine::Serialize::PropertyRecord>& properties) const;

virtual bool DeserializeObjectGraphProperties(
    const std::vector<NLS::Engine::Serialize::PropertyRecord>& properties);
```

引擎拥有图格式，组件拥有自己的载荷，依赖保持单向。脚本组件正是通过这条路径保存脚本资产元数据与字段覆盖。

## 下一步

- [Prefab 工作流](../prefab/workflow.md)：补丁操作如何表达 Override。
- [脚本 API 参考](../scripting/api.md)：清单如何变成两种语言的绑定。
