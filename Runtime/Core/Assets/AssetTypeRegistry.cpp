#include <ModelData/ModelFormats.h>
#include "Assets/AssetTypeRegistry.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include "Assets/Asset.h"
#include "Reflection/Constructor.h"
#include "Reflection/Function.h"
#include "Reflection/Method.h"
#include "Reflection/Variant.h"
#include "MetaGenerated.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <map>
#include <mutex>
#include <stdexcept>
#include <unordered_set>

namespace NLS::Core
{
namespace
{
constexpr std::string_view assetTypeDescriptorTag = "AssetTypeDescriptor";

AssetCategory CategoryFor(const AssetType type)
{
    switch (type)
    {
    case AssetType::Scene:
    case AssetType::Prefab:
    case AssetType::Material:
    case AssetType::VisualTreeAsset:
    case AssetType::UIStyleSheet:
    case AssetType::LocalizationTable:
    case AssetType::VfxSystem:
    case AssetType::ShaderGraph:
    case AssetType::ShaderFunction:
    case AssetType::VfxScript:
    case AssetType::VfxEmitter:
    case AssetType::AnimationGraph:
    case AssetType::BlendSpace:
    case AssetType::BoneMask:
    case AssetType::InputActions:
    case AssetType::InputProfile:
    case AssetType::ECSScene:
    case AssetType::ECSPrefab:
    case AssetType::PhysicsMaterial:
        return AssetCategory::NativeDocument;
    case AssetType::ModelScene:
    case AssetType::Texture:
    case AssetType::Audio:
    case AssetType::Font:
    case AssetType::AnimationClip:
        return AssetCategory::ExternalSource;
    case AssetType::Shader:
        return AssetCategory::Compiled;
    case AssetType::CollisionMesh:
    case AssetType::PhysicsShape:
        return AssetCategory::Generated;
    case AssetType::Script:
        return AssetCategory::RuntimeCode;
    case AssetType::Unknown:
    case AssetType::Count:
        return AssetCategory::Compiled;
    }
    return AssetCategory::Compiled;
}

std::string LowerExtension(const std::filesystem::path& path)
{
    auto extension = path.extension().generic_string();
    std::transform(
        extension.begin(),
        extension.end(),
        extension.begin(),
        [](const unsigned char value) { return static_cast<char>(std::tolower(value)); });
    return extension;
}

bool IsAssetDefinitionType(const meta::Type& type)
{
    static const auto assetType = meta::ResolveTypeByKey(Asset::StaticMetaTypeKey(), false);
    return assetType.IsValid() && type.DerivesFrom(assetType);
}

AssetTypeDescriptor Make(
    const AssetType type,
    std::string stableId,
    std::string importerId,
    const uint32_t importerVersion,
    std::vector<std::string> extensions,
    std::vector<ArtifactType> artifactTypes,
    std::string runtimeLoaderId,
    const AssetTypeCapability capabilities,
    const uint32_t schemaVersion = 1u)
{
    AssetTypeDescriptor descriptor {
        type,
        CategoryFor(type),
        std::move(stableId),
        std::move(importerId),
        importerVersion,
        std::move(extensions),
        std::move(artifactTypes),
        std::move(runtimeLoaderId),
        schemaVersion,
        capabilities};
    for (const auto artifactType : descriptor.artifactTypes)
    {
        descriptor.artifactRoutes.push_back({artifactType,
                                             ArtifactSchemaName(artifactType),
                                             descriptor.runtimeLoaderId.empty() || artifactType != descriptor.artifactTypes.front() ? ArtifactSchemaName(artifactType) : descriptor.runtimeLoaderId});
    }
    return descriptor;
}

const std::vector<AssetTypeDescriptor>& BuiltinAssetDescriptors()
{
    const auto source = AssetTypeCapability::SourceImport;
    const auto compile = AssetTypeCapability::Compile | AssetTypeCapability::SharedCompiler;
    const auto runtime = AssetTypeCapability::RuntimeLoad;
    const auto platform = AssetTypeCapability::PlatformVariant;
    const auto document = AssetTypeCapability::Document;

    static const std::vector<AssetTypeDescriptor> descriptors{
        Make(AssetType::Unknown, "unknown", "unknown", 1u, {}, {}, {}, AssetTypeCapability::None),
        Make(AssetType::ModelScene, "model-scene", "scene-model", 28u, []
             {
                std::vector<std::string> extensions;
                for(const auto& entry:NLS::Render::ModelFormats)extensions.emplace_back(entry.extension);
                return extensions; }(),
             {ArtifactType::Model, ArtifactType::Mesh, ArtifactType::Material, ArtifactType::Texture, ArtifactType::Prefab, ArtifactType::SkeletalMesh, ArtifactType::Skeleton, ArtifactType::Skin, ArtifactType::AnimationClip, ArtifactType::MorphTarget, ArtifactType::MeshDistanceField, ArtifactType::MeshDistanceFieldSource},
             {},
             source | compile | runtime | platform | AssetTypeCapability::GeneratedSubAssets),
        Make(AssetType::Texture, "texture", "texture", 1u, {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".dds", ".hdr", ".exr"}, {ArtifactType::Texture, ArtifactType::Sprite}, "texture", source | compile | runtime | platform | AssetTypeCapability::GeneratedSubAssets),
        Make(AssetType::Shader, "shader", "shader", 6u, {".shader", ".hlsl", ".glsl"}, {ArtifactType::Shader}, "shader", source | compile | runtime | platform | AssetTypeCapability::GeneratedSubAssets),
        Make(AssetType::Material, "material", "material", 3u, {".mat"}, {ArtifactType::Material}, "material", source | compile | runtime),
        Make(AssetType::Audio, "audio", "audio", 1u, {".wav", ".mp3", ".ogg"}, {ArtifactType::Audio}, "audio", source | compile | runtime | platform),
        Make(AssetType::Scene, "scene", "scene", 1u, {".scene", ".objectgraph.json"}, {ArtifactType::Scene}, "scene", document | source | compile | runtime),
        Make(AssetType::Script, "script", "script", 1u, {".cs", ".lua", ".py"}, {}, {}, source | AssetTypeCapability::BuildOnly),
        Make(AssetType::Prefab, "prefab", "prefab", 1u, {".prefab"}, {ArtifactType::Prefab}, "prefab", document | source | compile | runtime),
        Make(AssetType::VisualTreeAsset, "visual-tree-asset", "visual-tree-asset", 1u, {".nxml"}, {ArtifactType::VisualTreeAsset}, "ui-document", source | compile | runtime),
        Make(AssetType::UIStyleSheet, "ui-style-sheet", "ui-style-sheet", 1u, {".nss", ".style"}, {ArtifactType::UIStyleSheet}, "ui-style-sheet", source | compile | runtime),
        Make(AssetType::Font, "font", "font", 1u, {".ttf", ".otf", ".woff", ".woff2"}, {ArtifactType::Font}, "font", source | compile | runtime | platform),
        Make(AssetType::LocalizationTable, "localization", "localization", 1u, {".loc"}, {ArtifactType::LocalizationTable}, "localization", source | compile | runtime),
        Make(AssetType::VfxSystem, "vfx-system", "vfx-system", 18u, {".vfx"}, {ArtifactType::VfxSystem}, "vfx-system", source | compile | runtime),
        Make(AssetType::ShaderGraph, "shader-graph", "material-graph", 2u, {".shadergraph"}, {ArtifactType::Shader}, "shader", source | compile | runtime | platform | AssetTypeCapability::GeneratedSubAssets),
        Make(AssetType::ShaderFunction, "shader-function", "material-function", 1u, {".shaderfunc"}, {}, {}, source | compile | AssetTypeCapability::BuildOnly),
        Make(AssetType::VfxScript, "vfx-script", "vfx-script", 1u, {".vfxscript"}, {ArtifactType::VfxScript}, "vfx-script", source | compile | runtime),
        Make(AssetType::VfxEmitter, "vfx-emitter", "vfx-emitter", 1u, {".vfxemitter"}, {ArtifactType::VfxEmitter}, "vfx-emitter", source | compile | runtime),
        Make(AssetType::AnimationClip, "animation-clip", "animation-clip", 1u, {".animclip"}, {ArtifactType::AnimationClip}, "animation", source | compile | runtime),
        Make(AssetType::AnimationGraph, "animation-graph", "animation-graph", 1u, {".animgraph"}, {ArtifactType::AnimationGraph}, "animation-graph", source | compile | runtime),
        Make(AssetType::BlendSpace, "blend-space", "blend-space", 1u, {".blendspace"}, {ArtifactType::BlendSpace}, "blend-space", source | compile | runtime),
        Make(AssetType::BoneMask, "bone-mask", "bone-mask", 1u, {".bonemask"}, {ArtifactType::BoneMask}, "bone-mask", source | compile | runtime),
        Make(AssetType::InputActions, "input-actions", "input-actions", 1u, {".inputactions"}, {ArtifactType::InputActions}, "input-actions", source | compile | runtime),
        Make(AssetType::InputProfile, "input-profile", "input-profile", 1u, {".inputprofile"}, {ArtifactType::InputProfile}, "input-profile", source | compile | runtime),
        Make(AssetType::ECSScene, "ecs-scene", "ecs-scene", 1u, {".ecsscene"}, {ArtifactType::ECSScene}, "ecs-scene", source | compile | runtime),
        Make(AssetType::ECSPrefab, "ecs-prefab", "ecs-prefab", 1u, {".ecsprefab"}, {ArtifactType::ECSPrefab}, "ecs-prefab", source | compile | runtime),
        Make(AssetType::PhysicsMaterial, "physics-material", "physics-material", 1u, {".physmat"}, {ArtifactType::PhysicsMaterial}, "physics-material", source | compile | runtime | platform),
        Make(AssetType::CollisionMesh, "collision-mesh", "collision-mesh", 1u, {".collisionmesh"}, {ArtifactType::CollisionMesh}, "collision-mesh", source | compile | runtime | platform),
        Make(AssetType::PhysicsShape, "physics-shape", "physics-shape", 1u, {".physshape"}, {ArtifactType::PhysicsShape}, "physics-shape", source | compile | runtime | platform)};

    return descriptors;
}

} // namespace

AssetTypeDescriptor Asset::DescribeBuiltinType(const AssetType type, const uint32_t schemaVersion)
{
    const auto& descriptors = BuiltinAssetDescriptors();
    const auto found = std::find_if(descriptors.begin(), descriptors.end(),
        [type](const auto& descriptor) { return descriptor.type == type; });
    if (found == descriptors.end() || type == AssetType::Unknown)
        throw std::invalid_argument("Unknown built-in asset type.");

    auto descriptor = *found;
    descriptor.moduleId = "nullus";
    descriptor.definition = AssetDefinitionBinding {
        meta::InvalidTypeKey, descriptor.stableId, schemaVersion, false};
    return descriptor;
}

AssetTypeRegistry::AssetTypeRegistry()
    : m_descriptors {BuiltinAssetDescriptors().front()}
{
    m_descriptors.front().moduleId = "nullus";
}

AssetTypeRegistry& AssetTypeRegistry::Mutable()
{
    static AssetTypeRegistry registry;
    return registry;
}

const AssetTypeRegistry& AssetTypeRegistry::Get()
{
    RegisterReflectedTypes();
    return Mutable();
}

void AssetTypeRegistry::RegisterReflectedTypes()
{
    static std::once_flag initialized;
    std::call_once(initialized, []
    {
        NLS_META_GENERATED_LINK_FUNCTION();
        std::vector<AssetTypeDescriptor> descriptors;
        for (const auto& type : meta::Type::GetTypes())
        {
            if (!IsAssetDefinitionType(type))
                continue;
            const auto& constructor = type.IsObject() ? type.GetDynamicConstructor() : type.GetConstructor();
            if (!constructor.IsValid())
            {
                // Abstract and non-instantiable asset bases participate in the
                // inheritance graph but do not define a creatable asset type.
                if (!type.GetDerivedTypes().empty())
                    continue;
                throw std::runtime_error("Asset type '" + type.GetName() + "' needs a reflected default constructor.");
            }

            AssetTypeDescriptor descriptor;
            for (const auto& method : type.GetMethods())
            {
                if (method.GetMeta().HasTag(assetTypeDescriptorTag))
                    throw std::runtime_error("Asset descriptor provider for '" + type.GetName() + "' must be static.");
            }
            const auto methods = type.GetStaticMethods();
            const meta::Function* provider = nullptr;
            for (const auto& method : methods)
            {
                if (!method.GetMeta().HasTag(assetTypeDescriptorTag))
                    continue;
                if (provider)
                    throw std::runtime_error("Asset type '" + type.GetName() + "' has multiple descriptor providers.");
                provider = &method;
            }
            if (provider)
            {
                if (!provider->GetSignature().empty() || provider->GetReturnType() != NLS_TYPEOF(AssetTypeDescriptor))
                    throw std::runtime_error("Asset descriptor provider for '" + type.GetName() + "' has an invalid signature.");
                auto result = provider->Invoke();
                if (!result.IsValid() || result.GetType() != NLS_TYPEOF(AssetTypeDescriptor))
                    throw std::runtime_error("Asset descriptor provider for '" + type.GetName() + "' returned an invalid descriptor.");
                descriptor = std::move(result.GetValue<AssetTypeDescriptor>());
            }
            if (descriptor.stableId.empty() || descriptor.sourceExtensions.empty())
            {
                auto name = type.GetName();
                for (auto separator = name.find("::"); separator != std::string::npos;
                    separator = name.find("::", separator + 1))
                    name.replace(separator, 2, ".");
                for (auto& ch : name)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (descriptor.stableId.empty())
                {
                    const auto key = type.GetKey();
                    descriptor.stableId = "reflected:" + std::to_string(key.high) + "-" +
                        std::to_string(key.low);
                }
                if (descriptor.sourceExtensions.empty())
                    descriptor.sourceExtensions = {".asset." + name};
            }

            const bool generic = descriptor.type == AssetType::Unknown && !descriptor.Has(AssetTypeCapability::BuildOnly) && (descriptor.artifactRoutes.empty() || (descriptor.artifactRoutes.size() == 1u && descriptor.artifactRoutes.front().artifactType == ArtifactType::Structured && descriptor.artifactRoutes.front().structuredPayload));
            if (generic)
            {
                descriptor.category = AssetCategory::NativeDocument;
                descriptor.importerId = ArtifactSchemaName(ArtifactType::Structured);
                descriptor.capabilities = AssetTypeCapability::Document | AssetTypeCapability::SourceImport |
                    AssetTypeCapability::Compile | AssetTypeCapability::RuntimeLoad | AssetTypeCapability::SharedCompiler;
                descriptor.artifactTypes = {ArtifactType::Structured};
                if (descriptor.artifactRoutes.empty())
                    descriptor.artifactRoutes = {{ArtifactType::Structured, descriptor.importerId, descriptor.importerId, true}};
                descriptor.runtimeLoaderId = descriptor.artifactRoutes.front().loaderId;
            }
            if (descriptor.moduleId.empty())
                descriptor.moduleId = descriptor.stableId.substr(0, descriptor.stableId.find(':'));

            auto binding = descriptor.definition.value_or(
                AssetDefinitionBinding {type.GetKey(), descriptor.stableId, descriptor.schemaVersion, generic});
            binding.definitionTypeKey = type.GetKey();
            if (generic)
                binding.genericSerializer = true;
            if (binding.schemaId.empty() || binding.schemaVersion == 0u)
                throw std::runtime_error("Invalid asset schema for '" + type.GetName() + "'.");
            descriptor.definition = std::move(binding);
            descriptors.push_back(std::move(descriptor));
        }

        if (descriptors.empty())
            return;
        std::sort(descriptors.begin(), descriptors.end(),
            [](const auto& lhs, const auto& rhs) { return lhs.stableId < rhs.stableId; });
        if (const auto error = Mutable().RegisterTypes(std::move(descriptors)); !error.empty())
            throw std::runtime_error(error);
    });
}

std::string AssetTypeRegistry::RegisterTypes(std::vector<AssetTypeDescriptor> descriptors)
{
    if (m_frozen)
        return "The asset type registry is frozen.";

    std::map<std::pair<ArtifactType, std::string>, std::string> codecs;
    std::map<std::pair<ArtifactType, std::string>, std::string> loaders;
    std::unordered_set<std::string> ids;
    std::unordered_set<std::string> extensions;
    for (const auto& descriptor : m_descriptors)
        extensions.insert(descriptor.sourceExtensions.begin(), descriptor.sourceExtensions.end());

    for (const auto& descriptor : descriptors)
    {
        const std::string_view stableId = descriptor.stableId;
        const auto separator = stableId.find(':');
        const bool validIdentity = descriptor.type != AssetType::Unknown
            ? descriptor.moduleId == "nullus" && separator == std::string_view::npos
            : separator == descriptor.moduleId.size() && stableId.substr(0, separator) == descriptor.moduleId &&
                stableId.size() != separator + 1 && stableId.find(':', separator + 1) == std::string_view::npos;
        if (descriptor.moduleId.empty() || !validIdentity ||
            stableId.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-_:") != std::string_view::npos ||
            FindById(stableId) != nullptr || !ids.insert(descriptor.stableId).second)
        {
            return "Invalid or duplicate asset type '" + descriptor.stableId + "' in module '" +
                descriptor.moduleId + "'.";
        }

        for (const auto& route : descriptor.artifactRoutes)
        {
            if (!descriptor.FindRoute(route.artifactType, route.loaderId, route.codecId))
                return "Ambiguous artifact route for " + descriptor.stableId;
            if (route.artifactType <= ArtifactType::Unknown || route.artifactType >= ArtifactType::Count || route.codecId.empty() || route.loaderId.empty())
                return "Incomplete artifact route for " + descriptor.stableId;
            const auto codec = codecs.try_emplace(std::make_pair(route.artifactType, route.loaderId), route.codecId).first;
            const auto loader = loaders.try_emplace(std::make_pair(route.artifactType, route.codecId), route.loaderId).first;
            if (codec->second != route.codecId || loader->second != route.loaderId)
                return "Conflicting artifact route for " + descriptor.stableId;
        }
        for (const auto& extension : descriptor.sourceExtensions)
        {
            if (extension.size() <= 1 || extension.front() != '.' ||
                extension.find_first_not_of(".-0123456789_abcdefghijklmnopqrstuvwxyz") != std::string::npos ||
                !extensions.insert(extension).second)
            {
                return "Invalid or duplicate source extension '" + extension + "' for asset type '" +
                    descriptor.stableId + "'.";
            }
        }
    }

    m_descriptors.insert(m_descriptors.end(), std::make_move_iterator(descriptors.begin()),
        std::make_move_iterator(descriptors.end()));
    return {};
}

void AssetTypeRegistry::Freeze()
{
    RegisterReflectedTypes();
    Mutable().m_frozen = true;
}

bool AssetTypeRegistry::IsFrozen()
{
    return Mutable().m_frozen;
}

const AssetArtifactRoute* AssetTypeDescriptor::FindRoute(
    ArtifactType kind, std::string_view loader, std::string_view codec) const
{
    const AssetArtifactRoute* result = nullptr;
    for (const auto& route : artifactRoutes)
    {
        if ((kind != ArtifactType::Unknown && route.artifactType != kind) || (!loader.empty() && loader != route.loaderId) || (!codec.empty() && codec != route.codecId))
            continue;
        if (result)
            return nullptr;
        result = &route;
    }
    return result;
}

const AssetArtifactRoute* AssetTypeRegistry::FindRoute(
    ArtifactType kind, std::string_view loader, std::string_view codec) const
{
    if (kind == ArtifactType::Unknown)
        return nullptr;
    const AssetArtifactRoute* result = nullptr;
    for (const auto& descriptor : m_descriptors)
    {
        for (const auto& route : descriptor.artifactRoutes)
        {
            if (kind != route.artifactType || (!loader.empty() && route.loaderId != loader) || (!codec.empty() && route.codecId != codec))
                continue;
            if (result && (route.codecId != result->codecId || route.loaderId != result->loaderId))
                return nullptr;
            result = &route;
        }
    }
    return result;
}

const AssetTypeDescriptor* AssetTypeRegistry::Find(const AssetType type) const
{
    const auto found = std::find_if(
        m_descriptors.begin(),
        m_descriptors.end(),
        [type](const AssetTypeDescriptor& descriptor) { return descriptor.type == type; });
    return found == m_descriptors.end() ? nullptr : &*found;
}

const AssetTypeDescriptor* AssetTypeRegistry::FindById(const std::string_view stableId) const
{
    const auto canonicalId = MakeAssetTypeId(stableId).value;
    const auto found = std::find_if(
        m_descriptors.begin(),
        m_descriptors.end(),
        [&canonicalId](const AssetTypeDescriptor& descriptor)
        {
            return descriptor.stableId == canonicalId;
        });
    return found == m_descriptors.end() ? nullptr : &*found;
}

const AssetTypeDescriptor* AssetTypeRegistry::FindDefinition(const meta::TypeKey typeKey) const
{
    if (typeKey == meta::InvalidTypeKey)
        return nullptr;

    const AssetTypeDescriptor* found = nullptr;
    for (const auto& descriptor : m_descriptors)
    {
        if (!descriptor.definition || descriptor.definition->definitionTypeKey != typeKey)
            continue;
        if (found)
            return nullptr;
        found = &descriptor;
    }
    return found;
}

const AssetTypeDescriptor* AssetTypeRegistry::FindByExtension(const std::filesystem::path& path) const
{
    const auto extension = LowerExtension(path);
    auto loweredPath = FilesystemQuery::ToUtf8Path(path);
    std::transform(
        loweredPath.begin(),
        loweredPath.end(),
        loweredPath.begin(),
        [](const unsigned char value) { return static_cast<char>(std::tolower(value)); });
    if (extension.empty())
        return nullptr;

    for (const auto& descriptor : m_descriptors)
    {
        if (std::any_of(
                descriptor.sourceExtensions.begin(),
                descriptor.sourceExtensions.end(),
                [&](const std::string& sourceExtension)
                {
                    return sourceExtension == extension ||
                        (loweredPath.size() >= sourceExtension.size() &&
                         loweredPath.ends_with(sourceExtension));
                }))
        {
            return &descriptor;
        }
    }
    return nullptr;
}

std::vector<const AssetTypeDescriptor*> AssetTypeRegistry::All() const
{
    std::vector<const AssetTypeDescriptor*> result;
    result.reserve(m_descriptors.size());
    for (const auto& descriptor : m_descriptors)
        result.push_back(&descriptor);
    return result;
}

const AssetTypeDescriptor* FindAssetTypeDescriptor(const AssetType type)
{
    return AssetTypeRegistry::Get().Find(type);
}

const AssetTypeDescriptor* FindAssetTypeDescriptor(const std::string_view stableId)
{
    return AssetTypeRegistry::Get().FindById(stableId);
}

const AssetTypeDescriptor* FindAssetTypeDescriptor(const std::filesystem::path& path)
{
    return AssetTypeRegistry::Get().FindByExtension(path);
}

bool HasAssetTypeCapability(const AssetType type, const AssetTypeCapability capability)
{
    const auto* descriptor = FindAssetTypeDescriptor(type);
    return descriptor != nullptr && descriptor->Has(capability);
}
}
