#pragma once

#include "Assets/Asset.h"
#include "Assets/AssetReference.h"
#include "Guid.h"
#include "Object/Object.h"
#include "Reflection/MetaProperty.h"
#include "Reflection/RuntimeMetaProperties.h"
#include <cstdint>
#if !defined(__REFLECTION_PARSER__)
    #include "Tests/Fixtures/StructuredAssets/StructuredAssetFixtures.generated.h"
#endif

namespace NLS::Tests
{
STRUCT(WideIntegerValues)
{
    GENERATED_BODY()
    PROPERTY() int64_t signedValue = 0;
    PROPERTY() uint64_t unsignedValue = 0;
};

ENUM(ReflectedInputMode) : uint8_t { First = 0, Second = 2 };
ENUM(ReflectedInputFlags, Tag("SerializeAsNumber")) : uint8_t { None = 0, First = 1, Second = 2 };
ENUM(ReflectedSignedInputFlags, Tag("SerializeAsNumber")) : int64_t { None = 0, Negative = -7 };
using ReflectedIdentifier = Guid;
STRUCT(ReflectedInputValues)
{
    GENERATED_BODY()
    PROPERTY() uint8_t small = 0;
    PROPERTY() uint16_t control = 0;
    PROPERTY() uint32_t word = 0;
    PROPERTY() int16_t offset = 0;
    PROPERTY() ReflectedIdentifier identity;
    PROPERTY() ReflectedInputMode mode = ReflectedInputMode::First;
    PROPERTY() ReflectedInputFlags flags = ReflectedInputFlags::None;
    PROPERTY() ReflectedSignedInputFlags signedFlags = ReflectedSignedInputFlags::None;
};

namespace Metadata
{
CLASS(EditorMetadataBase) : public meta::MetaProperty
{
public:
    GENERATED_BODY()

    MetaProperty* CloneMetaProperty() const override { return new EditorMetadataBase(*this); }
    int order = 0;
};

CLASS(EditorLabel) : public EditorMetadataBase
{
public:
    GENERATED_BODY()

    EditorLabel() = default;
    EditorLabel(const char* value, int p_order) : value(value) { order = p_order; }
    MetaProperty* CloneMetaProperty() const override { return new EditorLabel(*this); }

    std::string value;
};
}

STRUCT(ItemSettings)
{
    GENERATED_BODY()
    inline static int defaultStackLimit = 99;

    PROPERTY(FormerlySerializedAs("maxStack")) int stackLimit = defaultStackLimit;
    PROPERTY() std::vector<Core::AssetReference> textures;
    PROPERTY(::NLS::meta::AssetReference()) std::string icon;
    PROPERTY() std::string description;
    PROPERTY(Tag("Transient")) Core::AssetReference transientReference;
    PROPERTY(Tag("ObjectReference")) Core::AssetReference objectReference;
};

STRUCT(ItemConfig, Metadata::EditorLabel("Items, Config", 3))
    : Core::Asset
{
    GENERATED_BODY()
    PROPERTY(Tag("EditorMarker"), Tooltip("Item settings")) ItemSettings settings;

    FUNCTION(Tag("AssetTypeDescriptor", "Category=inventory"))
    static Core::AssetTypeDescriptor DescribeItemAsset()
    {
        Core::AssetTypeDescriptor descriptor;
        descriptor.stableId = "test.assets:item-config";
        descriptor.sourceExtensions = {".itemcfg"};
        return descriptor;
    }
};

STRUCT(ReleaseTransferFixture)
    : Core::Asset
{
    GENERATED_BODY()
    PROPERTY(Tag("EditorOnly"))
    Core::AssetReference preview;
    PROPERTY()
    ItemSettings settings;
    PROPERTY()
    std::vector<ItemSettings> variants;
};

STRUCT(DescriptorProbeAsset) : Core::Asset
{
    GENERATED_BODY()

    DescriptorProbeAsset() { ++constructionCount; }

    inline static unsigned constructionCount = 0u;
    PROPERTY() int value = 0;
};

// An ordinary Asset subclass exercises reflected Object ownership and release.
STRUCT(ReflectedOwnedObjectAsset) : Core::Asset
{
    GENERATED_BODY()

    ReflectedOwnedObjectAsset() { ++liveCount; }
    ~ReflectedOwnedObjectAsset() override { --liveCount; }

    void AwakeFromLoadThreaded() override { ++threadedAwakeCount; }
    void AwakeFromLoad(NLS::AwakeFromLoadMode) override { ++mainAwakeCount; }
    void ThreadedCleanup() override { ++threadedCleanupCount; }
    void MainThreadCleanup() override { ++mainCleanupCount; }

    FUNCTION(Tag("AssetTypeDescriptor"))
    static Core::AssetTypeDescriptor DescribeAssetType()
    {
        Core::AssetTypeDescriptor descriptor;
        descriptor.stableId = "test.assets:owned-object";
        descriptor.sourceExtensions = {".ownedasset"};
        return descriptor;
    }

    void Transfer(Core::ObjectArchive& archive) override;

    inline static int liveCount = 0;
    inline static int threadedAwakeCount = 0;
    inline static int mainAwakeCount = 0;
    inline static int threadedCleanupCount = 0;
    inline static int mainCleanupCount = 0;
    PROPERTY() int value = 7;
};

STRUCT(ShopAssetBase) : Core::Asset
{
    GENERATED_BODY()
    PROPERTY() int reorderPoint = 5;

    ~ShopAssetBase() override = 0;
};

inline ShopAssetBase::~ShopAssetBase() = default;

STRUCT(ShopConfig) : ShopAssetBase
{
    GENERATED_BODY()
    PROPERTY() ItemSettings settings;

    void Transfer(Core::ObjectArchive& archive) override;
};

STRUCT(TemplateAssetBase) : Core::Asset
{
    GENERATED_BODY()
    PROPERTY() int inheritedValue = 13;
    ~TemplateAssetBase() override = 0;
};

inline TemplateAssetBase::~TemplateAssetBase() = default;

template<class Base>
struct AssetTemplateWrapper : Base {};

STRUCT(TemplateAsset) : AssetTemplateWrapper<TemplateAssetBase>
{
    GENERATED_BODY()
    PROPERTY() int ownValue = 29;
};

struct ReflectedOffsetPrefix
{
    virtual ~ReflectedOffsetPrefix() = default;
    uint64_t padding = 0u;
};

CLASS(ReflectedObjectBase) : public NLS::Object
{
public:
    GENERATED_BODY()
    using ReflectionBase = ReflectedObjectBase;
};

CLASS(ReflectedMultiBaseObject) : public ReflectedOffsetPrefix, public ReflectedObjectBase
{
public:
    GENERATED_BODY()
    PROPERTY() int value = 42;
};

CLASS(ReflectedIndependentBase)
{
public:
    GENERATED_BODY()
    using ReflectionBase = ReflectedIndependentBase;
    virtual ~ReflectedIndependentBase() = default;
};

CLASS(ReflectedCrossObject) : public ReflectedIndependentBase, public NLS::Object
{
public:
    GENERATED_BODY()
};
}
