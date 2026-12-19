# Reflection and Serialization

Reflection drives three things at once: editor interfaces, scene and Prefab serialization, and the scripting API manifest. All three share one metadata source, which is why "fields that can be serialized" and "fields that can be edited" match by default.

## Reflection pipeline

```text
C++ declarations (CLASS / STRUCT / ENUM / PROPERTY / FUNCTION)
    |
    v
Tools/MetaParser parses
    |
    v
Runtime/<Module>/Gen/ and Project/<Target>/Gen/
    |
    v
runtime registration into the reflection database
    |
    +--> Inspector controls
    +--> object graph serialization
    +--> scripting API manifest
```

Never edit anything under a `Gen/` directory by hand.

`meta::Variant` provides a borrowed view of an `Object` referenced through `WrapObject` or `NoCopy`; it does not take ownership. When `T` is a non-pointer Object-derived type, `GetValue<T>()` throws `std::bad_cast` for an incompatible type or a null object. The caller must keep the object alive while using the view.

`Core::Asset` derives from `NamedObject` and owns the single reflected `name` field for every asset. `GetName` and `SetName` on an asset route to that field, so Inspector edits, serialized data, and runtime callers cannot diverge. A concrete reflected asset has its own `Object` identity and cannot be copied or moved; create a new object and copy its authoring data when a working copy is needed. For reflection-based construction, `meta::TypeCreator::Instance` owns the object and its `Variant` borrows it. MetaParser and runtime `Type::GetAllFields` follow public template intermediates and the reflected base boundary, including empty wrapper assets.

## Format-neutral asset Transfer

Persistable assets override one format-neutral virtual function:

```cpp
virtual void Transfer(Core::ObjectArchive& archive);
```

The default implementation walks serializable fields using the dynamic reflected type. Ordinary assets need no repeated read/write code. An asset with a specialized layout can override `Transfer` and combine reflected fields with custom data through `TransferField`, `TransferSequence`, and `TransferObject`. The archive exposes read or write mode; asset types do not receive `nlohmann::json`.

`ObjectArchive` visits reflected fields and `TransferBase` supplies the encoding. JSON text and binary archives use the same transfer rules. Use `SerializationFormat::Binary` for direct binary transfer. `AssetDefinitionSerializer` adds the identity and schema envelope at the file boundary.

A reflected asset with a stable ID and source extension uses the structured importer by default. A descriptor can supply a single structured route with its own codec and loader IDs. The editor and Cook select the declared output, development manifests select by loader ID, and Player files select by codec ID. Routes for the same artifact type must map these IDs unambiguously. For example, a texture defaults to the image output while its Sprite sub-assets use the Sprite route.

Use `AssetDefinitionSerializer::ReadDocument` to validate the type, ID and schema before migrating a JSON definition. The reader checks `expectedSchemaVersion` exactly by default. Set `minimumSchemaVersion` only when the decoder handles every version up to and including the expected version. For example, a minimum of 2 and an expected version of 3 accept versions 2 and 3. The same rule applies to CBOR and binary transfers. `allowLegacyValue` permits a bare source object without a definition envelope.

Set `AssetDefinitionWriteOptions::purpose` to `TransferPurpose::GameRelease` to omit reflected fields tagged `EditorOnly` or `Transient` from a player payload. This also applies to members of nested objects and array elements. Custom transfers can check `archive.IsGameRelease()` before writing editor data. The default `Document` purpose keeps the authored fields. For example, a transient preview reference remains in the source file and is absent from the released value.

The generic structured cooker uses this purpose for non-editor targets and applies it when checking cached output. The separate scene and prefab object graph writers keep their own serialization rules.

Random reads through `SerializedFileFileStream` share one `BlockCacheReader` per open file. A stream keeps its original file or mounted content source for its lifetime. Small reads reuse two 7 KiB blocks by default. Long sequential reads go directly to the destination in chunks of at most 256 KiB. `ReadRanges` checks cancellation between chunks. Use one stream per reading thread.

Object serialization and source-file syntax are separate boundaries. NXML, NSS, Shader, and external model files are parsed by their own readers or importers; their grammars should not be disguised as reflected fields. When a persisted asset value is source text, it can be stored as a string through the same Archive while parsing, validation, and compilation remain with the owning type.

## Current asset serialization paths

This matrix separates source parsing, authored definition transfer, cooked artifacts, and runtime consumption. The registered type list comes from `AssetTypeRegistry`. Some types use a dedicated document or binary codec and do not force every payload through reflected field traversal.

| Asset and source format | Source parsing and authored data | Serialization and compiled artifact | Runtime consumption and migration status |
| --- | --- | --- | --- |
| Scene / Prefab (`.scene`, `.prefab`) | Editable JSON object graphs containing reflected fields and references | Cook writes binary records and a file-local object index for scenes, prefabs and generated model prefabs | `ReadObjectGraphArtifact` accepts current binary records and previous JSON payloads. `ObjectGraphInstantiator` rebuilds the graph. |
| ECS Scene / ECS Prefab (`.ecsscene`, `.ecsprefab`) | `WorldArchive` and `ComponentCodec` handle entities, components, and asset dependencies | `WorldArchive::Encode` emits a `ComponentJson` document consumed by the dedicated ECS build path | `WorldArchive::Parse` / `Instantiate` rebuilds the ECS World; this remains a separate JSON document path |
| Material (`.mat`) | A JSON AssetDefinition envelope loads `MaterialAsset` | `MaterialAsset::Transfer` handles authored fields; the Material compiler writes its specialized artifact | Consumed by `AssetLoadService` and the Material loader; the editable source definition remains JSON |
| Input Actions / Input Profile (`.inputactions`, `.inputprofile`) | A JSON AssetDefinition envelope loads the reflected definition | `Transfer` writes authored fields to the binary Structured artifact | The Structured loader in `AssetLoadService` decodes artifacts created by Editor Import and Cook with `GenericStructuredArtifactCodec` |
| Animation (`.animclip`, `.animgraph`, `.blendspace`, `.bonemask`) | Animation readers and reflected definitions parse authored data | Clip, Graph, and BoneMask have specialized `Transfer`; compilers emit typed Animation artifacts | Consumed by Animation loaders; source files may still use JSON while artifacts use the typed codec route |
| Physics (`.physmat`, `.collisionmesh`, `.physshape`) | JSON AssetDefinition envelopes plus geometry and reference validation | Specialized `Transfer` and the Physics cooker produce platform-specific artifacts | Decoded by Physics loaders; reflected fields and geometry-specific encoding share the Transfer entry point |
| UI (`.nxml`, `.nss`) | NXML / NSS readers parse their source syntax; UI assets transfer normalized text or typed visual-tree data | NXML produces a `VisualTreeAsset` artifact; NSS uses a stylesheet-specific codec | UI asset loaders consume typed results; source syntax remains owned by its readers |
| VFX (`.vfx`, `.vfxscript`, `.vfxemitter`) | Versioned System, Script and Emitter documents | `ObjectArchive::TransferDocument` transfers nested fields and arrays in JSON, CBOR and binary archives. `GameRelease` omits editor data. | The VFX compiler emits the runtime program. Player serialization remaps its active renderer references. |
| Model / Texture / Audio / Font / Shader (FBX, PNG, WAV, TTF, shader sources, etc.) | Type-specific importers, preprocessors, or source readers | Specialized compilers and artifact codecs emit target-specific artifacts | Typed loaders construct runtime resources; large source payloads are not serialized field by field through reflection |
| Script / Shader Function | Source code or a module-specific reader / compiler | Produces a code artifact according to BuildOnly or module build capabilities | Does not require a regular runtime asset loader |

New structured artifacts use the `nullus.binary-transfer.v1` encoding. The `SerializedFile` type table records the root layout. The payload stores little-endian scalars, length-prefixed strings, sequences and named fields with presence bits. `GenericStructuredArtifactCodec::Decode` also reads earlier CBOR payloads. Editable definitions such as `.mat` retain their JSON source format.

During binary reads, an absent field retains its default and a removed field is skipped. The diagnostics list identifies these changes with `binary-field-missing` and `binary-field-removed`. A field marked `FormerlySerializedAs("maxStack")` can read its previous name. A conflicting type, truncated value or mismatched asset identity fails the read.

## How to declare reflected types

### Inline types

```cpp
CLASS(MyType) : public NLS::Object
{
public:
    GENERATED_BODY()

    PROPERTY()
    float speed = 1.0f;
};
```

### Enums

```cpp
ENUM(MyMode) : uint8_t
{
    A,
    B
};
```

### Accessor properties

Use `PROPERTY(Getter(...), Setter(...))` on a field to bind public accessors. The reflected property keeps the field name; `FUNCTION()` registers a callable function.

```cpp
PROPERTY(Getter(GetSpeed), Setter(SetSpeed))
float speed = 1.0f;

float GetSpeed() const { return speed; }
void SetSpeed(float value) { speed = value; }
```

### Function metadata

`FUNCTION(...)` accepts reflected `MetaProperty` markers. MetaParser registers the markers with the function, and static functions are available through `meta::Type::GetStaticMethod`.

Use `Tag` for general labels, for example `FUNCTION(Tag("AssetTypeDescriptor", "Category=game"))`. Retrieve it with `GetProperty<meta::Tag>()` and query it with `HasTag` or `GetTag`. Put multiple labels in one `Tag`: a reflected object retains one property per metadata type. The view returned by `GetTag` remains valid while the `Tag` is alive and unchanged.

See [Reflection Metadata and Tags](reflection-metadata.md) for the complete built-in metadata and current consumers.

```cpp
FUNCTION(Inherit, Tooltip("Creates a descriptor"))
static int Describe() { return 1; }
```

`Inherit` propagates a static function and its metadata to reflected derived types. A same-name declaration in the derived type follows C++ name hiding. `Inherit` applies to static functions.

### External declarations

Basic math library types may use external reflection registration. Declare other types with `CLASS`, `STRUCT`, or `ENUM` and let MetaParser generate their registration.

## Parsing paths

- Reflected type bodies and top-level `ENUM()` declarations are handled by the CppAst path in `Tools/MetaParser`, which
  writes into `Runtime/<Module>/Gen/` and `Project/<Target>/Gen/`.
- The parser only uses regex helpers in a few places (extracting external
  declaration type names, asserting macros exist). There is no separate
  "text parser" implementation.

## Admission rules

Stay consumer driven: reflect a type only when a real consumer exists.

| Question | Conclusion |
| --- | --- |
| Does the editor need to view or edit it? | Reflect |
| Does serialization need to walk its fields? | Reflect |
| Does runtime code create, query, or compare it through `meta::Type`? | Reflect |
| Is it a value type or enum another reflected property depends on? | Reflect |
| Is it just a cache, helper implementation, transient state, or a handle no consumer can handle? | Do not reflect |

Being `public` is not a reason to reflect a type.

## Runtime registration

Each runtime module generates its own link function, for example `LinkReflectionTypes_NLS_Base`, `LinkReflectionTypes_NLS_Core`, and `LinkReflectionTypes_NLS_Engine`. Database initialization calls them to complete registration.

## Object graph serialization

Scenes and Prefabs share one object graph format:

| Element | Representation |
| --- | --- |
| Object | GUID-backed `ObjectRecord` |
| Ordinary state | Reflected fields |
| Lifecycle ownership | `$owned` relationship |
| In-scene reference | Non-zero `fileID`, empty `guid`, `type = NonAssetType` |
| Asset reference | Non-zero `fileID`, valid asset `guid`, asset type; `filePath` is only a hint |
| Prefab difference | Patch operations instead of per-object-type payloads |

The legacy `$ref` and `$asset` forms are no longer accepted by the reader. Use `$owned` for ownership and the `fileID`/`guid`/`type` shape for references.

## Object reference type

Object references in C++ are `NLS::Engine::Serialize::ObjectRef<T>`:

```cpp
PROPERTY()
Engine::Serialize::ObjectRef<Engine::Assets::SpriteAsset> sprite;
```

It stores only an `InstanceID`; `PersistentManager` maps that to a persistent
`ObjectIdentifier` (`fileID`/`guid`/`type`) before it is written to a document.

> Migration note: this type was previously named `PPtr`. `PPtr<T>` remains as a
> deprecated alias for one release cycle, and `PPtr.h` / `PPtrResourceTypes.h` /
> `ObjectGraphPPtr.h` remain as forwarding headers. Existing scenes and Prefabs
> are unaffected because documents store integer `fileID`/`guid`/`type`, never
> the type-name string. Deserialization accepts both
> `NLS::Engine::Serialize::PPtr<...>` and `...::ObjectRef<...>` prefixes.

## Read and write flow

`ObjectGraphSerializer` writes reflected fields and records graph relationships separately. `ObjectGraphInstantiator` instantiates in stages:

1. Create known objects.
2. Apply reflected fields.
3. Resolve relationships.
4. Rebuild scene caches.

## Load policies

- **Editor policy**: preserve unknown records and unresolved asset references with diagnostics so a document round-trips without losing recoverable data.
- **Runtime policy**: fail on unknown or invalid data instead of silently dropping it.

The difference is deliberate: the editor needs tolerance, the runtime needs determinism.

## Deprecated formats

The `GameobjectSerialize` adapter and the `SerializedSceneData` / `SerializedActorData` / `SerializedComponentData` payload model are not part of the maintained runtime scene load path.

## Serialization extension points

Components whose state cannot be expressed with reflected fields can override:

```cpp
virtual bool SerializeObjectGraphProperties(
    std::vector<NLS::Engine::Serialize::PropertyRecord>& properties) const;

virtual bool DeserializeObjectGraphProperties(
    const std::vector<NLS::Engine::Serialize::PropertyRecord>& properties);
```

The engine owns the graph format and the component owns its payload, keeping the dependency one-way. Script components use exactly this path to store script asset metadata and field overrides.

## Next steps

- [Prefab Workflow](../prefab/workflow.md) shows how patch operations express overrides.
- [Scripting API Reference](../scripting/api.md) shows how the manifest becomes bindings in two languages.
