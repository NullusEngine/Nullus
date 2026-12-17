# 反射元数据与标签

`MetaProperty` 为反射类型、字段和函数附加信息。MetaParser 从 `CLASS`、`STRUCT`、`ENUM`、`PROPERTY` 和 `FUNCTION` 声明生成注册代码；编辑器、序列化器和其他模块再读取这些信息。基础语法见[反射与序列化](reflection-serialization.md)。

纯标记使用通用的 `Tag`；需要保存名称、范围或引用布局的数据使用具体的 `MetaProperty`。这些信息只有被相应消费方读取时才产生行为。

```cpp
CLASS(InventoryAsset) : public NLS::Core::Asset
{
public:
    GENERATED_BODY()

    PROPERTY(DisplayName("Capacity"), Tag("ReadOnly", "Advanced"), Range(0.0f, 100.0f))
    float capacity = 32.0f;

    FUNCTION(Tag("AssetTypeDescriptor"))
    static NLS::Core::AssetTypeDescriptor DescribeInventory();
};
```

`FUNCTION` 本身登记可调用函数；`Tag` 指明函数用途。普通反射资产可以使用默认描述，需要固定资产类型 ID 或扩展名时再提供描述函数。普通编译时标注参数由宏剥离，`GENERATED_BODY()` 展开为生成的声明；反射注册由生成代码完成。

## Tag 的声明与读取

`Tag` 是 `NLS::meta::MetaProperty` 的派生类型，与 GameObject 的运行时 Tag/Layer 无关。一个 `Tag` 可以保存多个存在性标签或 `key=value` 项：

```cpp
PROPERTY(Tag("ReadOnly", "Advanced", "Category=game"))
int value = 0;

// 可读取同一组标签的写法；仅在字段元数据上查询。
const auto& meta = field.GetMeta();
bool readOnly = meta.HasTag("ReadOnly");
if (const auto* tags = meta.GetProperty<NLS::meta::Tag>())
{
    auto category = tags->GetTag("Category");
}
```

每个反射对象按元数据类型只保存一个属性，`GetProperty<T>()` 按具体类型查询，不搜索派生类型；同一声明的多个标签必须放进同一个 `Tag(...)`。`Tag("-ReadOnly -Category=game")` 也可表达多个标签，分隔符是空白后跟 `-`，标签内的连字符和 `key=-2` 的负号不会被拆分。键和值会去掉两侧空白；重复键以后一个值为准。名称区分大小写。`GetTag` 对不存在的键和无值标签都返回空视图，可用 `HasTag` 区分；返回视图只在 `Tag` 存在且未修改时有效。

`FUNCTION(Inherit, Tag("..."))` 可以将静态函数及其元数据带入派生类型。派生类声明同名函数时遵循名称隐藏规则；`Inherit` 不能用于非静态函数。`Getter(Name)`、`Setter(Name)`、`Scriptable` 和 `Inherit` 是 MetaParser 指令，不是可通过 `GetProperty` 查询的运行时 `MetaProperty`。

## 已有消费方的标签

| 标签 | 位置 | 当前行为 |
| --- | --- | --- |
| `AssetTypeDescriptor` | 静态函数 | 资产类型注册器读取无参数、返回 `AssetTypeDescriptor` 的函数；重复或错误签名会报错。 |
| `SerializeAsNumber` | 枚举 | 反射 JSON 以底层整数写入该枚举，适用于组合位标志；读取器也接受枚举名称。 |
| `DisallowMultipleComponent` | 组件类型 | Editor 的组件添加流程检查同类型组件是否已存在。 |
| `ReadOnly`、`HideInInspector` | 字段 | Inspector 分别将字段设为只读或隐藏。 |
| `Multiline`、`Flags`、`ColorUsage` | 字段 | Inspector 选择对应的多行、位标志或颜色编辑语义。 |
| `Advanced` | 字段 | Inspector 将字段归入高级区域。 |
| `RequiresRestart` | 设置字段 | Project Settings 的设置修改流程识别需要重启的字段。 |
| `Transient`、`ObjectReference` | 字段 | 当前资产引用收集会跳过这些字段；通用对象序列化尚未据此自动过滤字段。 |

`SerializeField`、`OwnedReference`、`EditorOnly` 和 `RuntimeOnly` 目前没有对应的通用 `Tag` 消费方。添加这些字符串不会自动改变序列化、对象所有权或发布内容。项目和插件也可以定义自己的标签；标签名是字符串契约，拼写错误不会自动映射成其他标签。

旧的纯标记类型不再提供。迁移时将 `PROPERTY(ReadOnly, Advanced)` 改为 `PROPERTY(Tag("ReadOnly", "Advanced"))`，将 `ENUM(Flags, SerializeAsNumber())` 改为 `ENUM(Flags, Tag("SerializeAsNumber"))`。带参数的结构化元数据继续使用各自的类型。

## 内置结构化 MetaProperty

下表列出 [RuntimeMetaProperties.h](../../../Runtime/Base/Reflection/RuntimeMetaProperties.h) 中保留的带数据元数据。查询使用 `GetProperty<NLS::meta::Type>()`；同一类型的多个实例不会自动合并。

| 类型 | 参数与当前用途 |
| --- | --- |
| `SerializationIntent` | 接收 `SerializationFieldIntent`；保存意图值，通用序列化流程目前不自动消费它。 |
| `AssetReference` | 可选 `guidField`、`pathField`、`subAssetField`；资产依赖遍历据此读取字符串或结构化引用。字段本身是 `Core::AssetReference` 时可直接识别。 |
| `FormerlySerializedAs` | 旧字段名；受支持的反射读取路径可用旧名查找字段。 |
| `StableTypeName`、`FormerlyTypeName` | 保存类型名称和旧名称；当前没有通用类型身份迁移消费方。 |
| `ComponentMenu` | 组件添加菜单路径。 |
| `Icon` | 组件或类型的语义图标 ID，由 Editor 图标解析器读取。 |
| `RequireComponent` | 分号分隔的组件类型名称，由 Editor 组件添加流程读取。 |
| `Range` | 两个有限数值，最小值不得大于最大值；供 Inspector 使用。 |
| `DisplayName`、`Tooltip`、`Header` | Inspector 显示名称、提示和标题。 |
| `Space` | Inspector 字段前的非负间距。 |
| `Min`、`Max` | Inspector 使用的有限数值上下界。 |
| `MetaKey`、`MetaKeys` | Importer 设置在 `.meta` 中使用的单键或分号分隔的组合键。 |
| `Category` | Inspector 中的分组名称。 |
| `Order` | 保存非负排序值；当前没有通用 Inspector 排序消费方。 |
| `CustomDrawer` | 显式 PropertyDrawer 标识。 |
| `ReferenceTypeConstraint` | Inspector 对象引用选择器使用的类型约束名称。 |

例如，引用结构中的字段名与默认名称不同时可以声明：

```cpp
PROPERTY(::NLS::meta::AssetReference("assetId", "resourcePath", "subAssetKey"))
UITextureReference texture;
```

`Range`、`Min`、`Max`、`Space` 和 `Order` 在解析时要求有限数字字面量；`Range` 要求最小值不大于最大值，`Space` 与 `Order` 不得为负。它们描述编辑行为，不替代资产编译或运行时的业务校验。

## 自定义 MetaProperty

在所属模块中用 `CLASS`、`GENERATED_BODY()` 声明 `MetaProperty` 子类，并实现 `CloneMetaProperty` 以保留派生类型和数据。构建会通过 MetaParser 注册它；除数学库基础类型外，不使用外部反射注册。生成目录不能手工编辑。

```cpp
CLASS(MyMetadata) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    explicit MyMetadata(const char* text) : value(text ? text : "") {}
    MetaProperty* CloneMetaProperty() const override { return new MyMetadata(*this); }
    std::string value;
};
```

只有定义类型并不会产生编辑或序列化行为；所属模块还需要从反射对象读取元数据并实现相应处理。
