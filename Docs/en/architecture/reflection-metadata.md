# Reflection Metadata and Tags

`MetaProperty` attaches information to reflected types, fields, and functions. MetaParser generates registration code from `CLASS`, `STRUCT`, `ENUM`, `PROPERTY`, and `FUNCTION` declarations; the editor, serializers, and other modules consume that information. See [Reflection and Serialization](reflection-serialization.md) for the basic declarations.

Use the general `Tag` property for labels. Use a specific `MetaProperty` when metadata carries a name, range, or reference layout. Metadata changes behavior only when a consumer reads it.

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

`FUNCTION` registers a callable function; `Tag` identifies its role. An ordinary reflected asset can use the default descriptor. Supply a descriptor function when the asset needs a fixed type ID or extension. Ordinary C++ compilation strips the annotation arguments and expands `GENERATED_BODY()` into generated declarations; generated code registers the reflection information.

## Declaring and querying tags

`Tag` derives from `NLS::meta::MetaProperty`; it is separate from a GameObject's runtime Tag and Layer. It stores multiple labels or `key=value` entries:

```cpp
PROPERTY(Tag("ReadOnly", "Advanced", "Category=game"))
int value = 0;

const auto& meta = field.GetMeta();
bool readOnly = meta.HasTag("ReadOnly");
if (const auto* tags = meta.GetProperty<NLS::meta::Tag>())
{
    auto category = tags->GetTag("Category");
}
```

A reflected object retains one property per metadata type. `GetProperty<T>()` looks up the concrete type and does not search derived types. Put multiple labels in one `Tag(...)`. `Tag("-ReadOnly -Category=game")` also accepts a list: whitespace followed by `-` separates labels, so hyphens inside a label and negative values such as `key=-2` stay intact. Leading and trailing whitespace is removed from keys and values; the last duplicate key wins. Names are case sensitive. `GetTag` returns an empty view for both a missing key and a valueless label; use `HasTag` to distinguish them. The view remains valid while the `Tag` is alive and unchanged.

`FUNCTION(Inherit, Tag("..."))` exposes a static function and its metadata on reflected derived types. A same-named declaration follows C++ name hiding rules. `Inherit` is invalid on non-static functions. `Getter(Name)`, `Setter(Name)`, `Scriptable`, and `Inherit` are MetaParser directives, not runtime `MetaProperty` values retrievable with `GetProperty`.

## Tags with existing consumers

| Tag | Location | Current behavior |
| --- | --- | --- |
| `AssetTypeDescriptor` | Static function | The asset type registry calls a zero-argument function returning `AssetTypeDescriptor`; duplicate providers and invalid signatures produce errors. |
| `SerializeAsNumber` | Enum | Reflection JSON writes its underlying integer, including combined bit flags; the reader also accepts enum names. |
| `DisallowMultipleComponent` | Component type | The Editor add-component flow checks whether the type already exists. |
| `ReadOnly`, `HideInInspector` | Field | Inspector makes the field read-only or hides it. |
| `Multiline`, `Flags`, `ColorUsage` | Field | Inspector selects the corresponding multiline, flags, or color editing behavior. |
| `Advanced` | Field | Inspector places the field in the advanced section. |
| `RequiresRestart` | Settings field | The Project Settings edit flow recognizes a restart requirement. |
| `Transient`, `ObjectReference` | Field | Asset dependency discovery skips these fields. The general object serializer does not yet filter them automatically. |

`SerializeField`, `OwnedReference`, `EditorOnly`, and `RuntimeOnly` currently have no general `Tag` consumer. Adding those strings does not automatically change serialization, object ownership, or published content. Projects and plugins can define their own labels; tag names are string contracts and a typo is not automatically corrected.

The old marker-only types are no longer provided. Migrate `PROPERTY(ReadOnly, Advanced)` to `PROPERTY(Tag("ReadOnly", "Advanced"))`, and `ENUM(Flags, SerializeAsNumber())` to `ENUM(Flags, Tag("SerializeAsNumber"))`. Data-bearing metadata keeps its own type.

## Built-in structured MetaProperty types

The table covers the data-bearing metadata retained in [RuntimeMetaProperties.h](../../../Runtime/Base/Reflection/RuntimeMetaProperties.h). Retrieve a value with `GetProperty<NLS::meta::Type>()`; multiple instances of the same type are not merged automatically.

| Type | Arguments and current use |
| --- | --- |
| `SerializationIntent` | Stores a `SerializationFieldIntent`; the general serializer does not currently consume it automatically. |
| `AssetReference` | Optional `guidField`, `pathField`, and `subAssetField`; dependency traversal uses the layout for string or structured references. Fields of type `Core::AssetReference` are recognized directly. |
| `FormerlySerializedAs` | Previous field name used for lookup by supported reflection readers. |
| `StableTypeName`, `FormerlyTypeName` | Store a type name and former name; no general type identity migration consumer currently uses them. |
| `ComponentMenu` | Path in the add-component menu. |
| `Icon` | Semantic icon ID read by the Editor icon resolver. |
| `RequireComponent` | Semicolon-separated component type names read by the Editor add-component flow. |
| `Range` | Two finite numbers with minimum no greater than maximum, used by Inspector. |
| `DisplayName`, `Tooltip`, `Header` | Inspector label, help text, and heading. |
| `Space` | Nonnegative spacing before an Inspector field. |
| `Min`, `Max` | Finite numeric limits used by Inspector. |
| `MetaKey`, `MetaKeys` | Single or semicolon-separated composite `.meta` keys for importer settings. |
| `Category` | Inspector grouping name. |
| `Order` | Stores a nonnegative sort value; there is currently no general Inspector ordering consumer. |
| `CustomDrawer` | Explicit PropertyDrawer identifier. |
| `ReferenceTypeConstraint` | Type constraint name for the Inspector object reference picker. |

For example, declare a reference layout when its fields differ from the defaults:

```cpp
PROPERTY(::NLS::meta::AssetReference("assetId", "resourcePath", "subAssetKey"))
UITextureReference texture;
```

MetaParser requires finite numeric literals for `Range`, `Min`, `Max`, `Space`, and `Order`. The `Range` minimum must not exceed its maximum, and `Space` and `Order` must be nonnegative. These properties describe editing behavior; they do not replace asset compiler or runtime validation.

## Custom MetaProperty types

Declare a `MetaProperty` subclass in its owning module using `CLASS` and `GENERATED_BODY()`. Implement `CloneMetaProperty` to preserve the derived type and its data. MetaParser generates its registration during the build. External reflection registration is reserved for basic math library types; do not edit generated directories by hand.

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

Declaring a type alone does not implement an editor or serialization behavior. The owning module must also read the metadata and act on it.
