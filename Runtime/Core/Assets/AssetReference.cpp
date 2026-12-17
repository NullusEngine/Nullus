#include "Assets/AssetReference.h"

#include "Assets/ArtifactManifest.h"
#include "Serialize/ObjectArchive.h"
#include "Reflection/Field.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Reflection/Variant.h"

#include <algorithm>

namespace NLS::Core
{
namespace
{
AssetReference ReadAssetReference(const meta::Variant& value, const meta::AssetReference& layout)
{
    const auto type = value.GetType();
    if (type == NLS_TYPEOF(std::string))
        return AssetReference::Parse(value.GetValue<std::string>());
    const auto read = [&](const std::string& name)
    {
        const auto& field = type.GetField(name);
        if (field.GetType() != NLS_TYPEOF(std::string))
            return std::string{};
        const auto member = field.GetValueReference(value);
        return member.IsValid() ? member.GetValue<std::string>() : std::string{};
    };
    AssetReference reference {read(layout.guidField), read(layout.subAssetField), read(layout.pathField)};
    // A sub-asset selector may be a stable string key or a legacy local ID.
    const auto& selector = type.GetField(layout.subAssetField);
    if (selector.GetType() == NLS_TYPEOF(int64_t))
    {
        const auto member = selector.GetValueReference(value);
        if (member.IsValid())
            reference.localId = member.GetValue<int64_t>();
    }
    return reference;
}

void VisitValue(const meta::Variant& value, const meta::AssetReference* referenceField,
    std::vector<AssetReference>& references)
{
    const auto type = value.GetType();
    if (!type.IsValid() || type.IsPointer())
        return;

    if (type.IsArray())
    {
        auto array = value.GetArray();
        for (size_t i = 0; i < array.Size(); ++i)
            VisitValue(array.GetValue(i), referenceField, references);
        return;
    }

    if (type == NLS_TYPEOF(AssetReference))
    {
        const auto& reference = value.GetValue<AssetReference>();
        if (!reference.Empty())
            references.push_back(reference);
        return;
    }

    if (referenceField)
    {
        auto reference = ReadAssetReference(value, *referenceField);
        if (!reference.Empty())
            references.push_back(std::move(reference));
        return;
    }
    if (type.IsPrimitive() || type.IsEnum() || type == NLS_TYPEOF(std::string))
        return;

    const auto visitField = [&](const meta::Field& field)
    {
        const auto& metadata = field.GetMeta();
        if (!IncludeInGameRelease(field) || metadata.HasTag("ObjectReference"))
            return;
        VisitValue(field.GetValueReference(value), metadata.GetProperty<meta::AssetReference>(), references);
    };

    if (type.GetReflectedBaseKey() == meta::InvalidTypeKey)
    {
        for (const auto& field : type.GetFields())
            visitField(field);
    }
    else
    {
        for (const auto& field : type.GetAllFields())
            visitField(field);
    }
}
}

AssetReference AssetReference::Parse(std::string_view value)
{
    const auto separator = value.find('#');
    const auto identity = value.substr(0u, separator);
    AssetReference reference;
    if (const auto parsed = Guid::TryParse(identity); parsed && parsed->IsValid())
        reference.guid = parsed->ToString();
    else
        reference.path = identity;
    if (separator != std::string_view::npos)
        reference.subAssetKey = value.substr(separator + 1u);
    return reference;
}

void CollectAssetReferences(const meta::Variant& value, std::vector<AssetReference>& references)
{
    VisitValue(value, nullptr, references);
}

void AddAssetReferenceDependency(std::vector<AssetDependencyRecord>& dependencies,
    AssetId asset, std::string_view subAssetKey, std::string_view buildHash, int64_t localId)
{
    if (!asset.IsValid())
        return;

    const auto add = [&](AssetDependencyKind kind, const std::string& value, std::string_view version)
    {
        if (std::none_of(dependencies.begin(), dependencies.end(), [&](const AssetDependencyRecord& dependency)
            { return dependency.kind == kind && dependency.value == value && dependency.hashOrVersion == version; }))
            dependencies.push_back({kind, value, std::string(version)});
    };
    const auto guid = asset.ToString();
    if (subAssetKey.empty() && localId != 0)
        add(AssetDependencyKind::LocalArtifactReference, guid, std::to_string(localId));
    else
        add(AssetDependencyKind::ImportedArtifact, guid, subAssetKey);
    if (!buildHash.empty())
        add(AssetDependencyKind::ArtifactBuildInput, guid + "#" + std::string(subAssetKey), buildHash);
}

void AddAssetReferenceDependency(NLS::Vector<AssetDependencyRecord, NLS::Base::AllocationCategory::Engine>& dependencies,
    AssetId asset, std::string_view subAssetKey, std::string_view buildHash, int64_t localId)
{
    std::vector<AssetDependencyRecord> tracked(dependencies.begin(), dependencies.end());
    AddAssetReferenceDependency(tracked, asset, subAssetKey, buildHash, localId);
    dependencies.assign(tracked.begin(), tracked.end());
}
}
