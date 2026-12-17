#include "Inspector/ObjectReferenceSupport.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include <Core/ResourceManagement/MaterialManager.h>
#include <Core/ResourceManagement/MeshManager.h>
#include <Core/ResourceManagement/ShaderManager.h>
#include <Core/ResourceManagement/TextureManager.h>
#include <Core/ServiceLocator.h>
#include <Engine/Assets/RuntimeAssetDatabase.h>
#include <UI/Documents/UIResourceReference.h>
#include <UI/Documents/UIDocumentReference.h>
#include <Object/Object.h>

#include "Assets/AssetBrowserPresentation.h"
#include "Assets/EditorAssetDragPayload.h"
#include "Components/Component.h"
#include "GameObject.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Mesh.h"
#include "Rendering/Resources/Shader.h"
#include "Rendering/Resources/Texture2D.h"
#include "SceneSystem/Scene.h"
#include "Serialize/ObjectRef.h"
#include "Serialize/ObjectRefResourceTypes.h"

namespace NLS::Editor
{
namespace
{
// Registered third-party reference types, keyed by meta::Type. A built-in type
// is handled by the exact checks below, so this table only ever holds the
// extensions; lookups check it before those exact checks would reject the type.
std::vector<InspectorObjectReferenceTypeRegistration> g_registeredReferenceTypes;

bool IsSinglePointerType(const meta::Type& type)
{
    const auto typeName = type.GetName();
    return type.IsPointer() &&
        !typeName.empty() &&
        typeName.back() == '*' &&
        (typeName.size() < 2u || typeName[typeName.size() - 2u] != '*');
}

bool IsGameObjectPointerType(const meta::Type& type)
{
    return IsSinglePointerType(type) && type.GetDecayedType() == NLS_TYPEOF(Engine::GameObject);
}

bool IsGenericObjectPointerType(const meta::Type& type)
{
    return IsSinglePointerType(type) && type.GetDecayedType() == NLS_TYPEOF(Object);
}

bool IsComponentPointerType(const meta::Type& type)
{
    if (!IsSinglePointerType(type))
        return false;

    const auto objectType = type.GetDecayedType();
    const auto componentType = NLS_TYPEOF(Engine::Component);
    return objectType.IsValid() && objectType.IsA(componentType);
}

bool IsSupportedObjectRefType(const meta::Type& type)
{
    if (!type.IsValid())
        return false;
#define NLS_INSPECTOR_MATCH_OBJECT_REF_RESOURCE_TYPE(targetType, label, artifactType, subAssetPrefix) \
    if (type == NLS_TYPEOF(Engine::ObjectRef<targetType>)) return true;
    NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS(NLS_INSPECTOR_MATCH_OBJECT_REF_RESOURCE_TYPE)
#undef NLS_INSPECTOR_MATCH_OBJECT_REF_RESOURCE_TYPE
    return type == NLS_TYPEOF(Engine::ObjectRef<Engine::GameObject>) ||
        type == NLS_TYPEOF(Engine::ObjectRef<Engine::Component>);
}

bool IsObjectRefSceneObjectType(const meta::Type& type)
{
    return type == NLS_TYPEOF(Engine::ObjectRef<Engine::GameObject>) ||
        type == NLS_TYPEOF(Engine::ObjectRef<Engine::Component>);
}

bool IsResourcePointerType(const meta::Type& type)
{
    return type == NLS_TYPEOF(Render::Texture2D*) ||
        type == NLS_TYPEOF(Render::Mesh*) ||
        type == NLS_TYPEOF(Render::Shader*) ||
        type == NLS_TYPEOF(Render::Material*);
}

bool IsUIDocumentReferenceType(const meta::Type& type)
{
    return type == NLS_TYPEOF(NLS::UI::UIDocumentReference);
}

bool IsUITextureReferenceType(const meta::Type& type)
{
    return type == NLS_TYPEOF(NLS::UI::UITextureReference);
}

bool IsUIFontReferenceType(const meta::Type& type)
{
    return type == NLS_TYPEOF(NLS::UI::UIFontReference);
}

bool IsUIResourceReferenceType(const meta::Type& type)
{
    return IsUITextureReferenceType(type) || IsUIFontReferenceType(type);
}

template <typename Reference>
std::string DescribeUIResourceReference(
    const meta::Variant& value,
    const char* label)
{
    const auto& reference = value.GetValue<Reference>();
    if (reference.IsNull())
        return std::string("None (") + label + ")";

    const auto& path = reference.GetResourcePath();
    const auto fileName = std::filesystem::path(path).filename().generic_string();
    const auto source = fileName.empty()
        ? (path.empty() ? reference.GetAssetIdString() : path)
        : fileName;
    return (source.empty() ? std::string("Assigned") : source) +
        " (" + label + ")";
}

template <typename Reference>
bool AssignUIResourceReference(
    meta::Variant& value,
    const EditorAssetDragPayload& payload)
{
    const auto assetId = GetEditorAssetDragPayloadAssetId(payload);
    const auto path = GetEditorAssetDragPayloadPath(payload);
    if (!assetId.IsValid() && path.empty())
        return false;
    value = Reference(
        assetId,
        GetEditorAssetDragPayloadSubAssetKey(payload),
        path);
    return true;
}

std::string ShortTypeName(const meta::Type& type)
{
    std::string name = type.IsValid() ? type.GetName() : std::string {};
    const auto separator = name.rfind("::");
    if (separator != std::string::npos)
        name.erase(0u, separator + 2u);
    return name;
}

std::string NormalizeSearchText(const std::string_view text)
{
    std::string normalized;
    normalized.reserve(text.size());
    for (const auto raw : text)
    {
        const auto character = static_cast<unsigned char>(raw);
        if (std::isspace(character) == 0)
            normalized.push_back(static_cast<char>(std::tolower(character)));
    }
    return normalized;
}

std::string BuildGameObjectHierarchyPath(const Engine::GameObject& gameObject, const Engine::Scene* scene)
{
    std::vector<std::string> names;
    std::unordered_set<const Engine::GameObject*> visited;
    const auto* current = &gameObject;
    while (current != nullptr && current->GetScene() == scene && visited.insert(current).second)
    {
        names.push_back(current->GetName().empty() ? "<Unnamed>" : current->GetName());
        current = current->GetParent();
    }

    std::reverse(names.begin(), names.end());
    std::string result;
    for (const auto& name : names)
    {
        if (!result.empty())
            result += '/';
        result += name;
    }
    return result;
}

bool IsAssignableSceneComponent(const meta::Type& type, const Engine::Component* component)
{
    if (component == nullptr || !IsComponentPointerType(type))
        return false;

    const auto requiredType = type.GetDecayedType();
    const auto actualType = component->GetType();
    const auto componentType = NLS_TYPEOF(Engine::Component);
    return requiredType == componentType || actualType.IsA(requiredType);
}

std::optional<Engine::InstanceID> GetObjectRefInstanceId(const meta::Variant& value, const meta::Type& type)
{
#define NLS_INSPECTOR_GET_OBJECT_REF_INSTANCE_ID(targetType, label, artifactType, subAssetPrefix) \
    if (type == NLS_TYPEOF(Engine::ObjectRef<targetType>)) \
        return value.GetValue<Engine::ObjectRef<targetType>>().GetInstanceID();
    NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS(NLS_INSPECTOR_GET_OBJECT_REF_INSTANCE_ID)
#undef NLS_INSPECTOR_GET_OBJECT_REF_INSTANCE_ID
    if (type == NLS_TYPEOF(Engine::ObjectRef<Engine::GameObject>))
        return value.GetValue<Engine::ObjectRef<Engine::GameObject>>().GetInstanceID();
    if (type == NLS_TYPEOF(Engine::ObjectRef<Engine::Component>))
        return value.GetValue<Engine::ObjectRef<Engine::Component>>().GetInstanceID();
    return std::nullopt;
}

std::string GetObjectRefTypeLabel(const meta::Type& type)
{
#define NLS_INSPECTOR_OBJECT_REF_TYPE_LABEL(targetType, label, artifactType, subAssetPrefix) \
    if (type == NLS_TYPEOF(Engine::ObjectRef<targetType>)) return label;
    NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS(NLS_INSPECTOR_OBJECT_REF_TYPE_LABEL)
#undef NLS_INSPECTOR_OBJECT_REF_TYPE_LABEL
    if (type == NLS_TYPEOF(Engine::ObjectRef<Engine::GameObject>))
        return "GameObject";
    if (type == NLS_TYPEOF(Engine::ObjectRef<Engine::Component>))
        return "Component";
    return ShortTypeName(type);
}

bool SetObjectRefInstanceId(meta::Variant& value, const meta::Type& type, const Engine::InstanceID instanceId)
{
#define NLS_INSPECTOR_SET_OBJECT_REF_INSTANCE_ID(targetType, label, artifactType, subAssetPrefix) \
    if (type == NLS_TYPEOF(Engine::ObjectRef<targetType>)) \
    { \
        value = Engine::ObjectRef<targetType>(instanceId); \
        return true; \
    }
    NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS(NLS_INSPECTOR_SET_OBJECT_REF_INSTANCE_ID)
#undef NLS_INSPECTOR_SET_OBJECT_REF_INSTANCE_ID
    if (type == NLS_TYPEOF(Engine::ObjectRef<Engine::GameObject>))
    {
        value = Engine::ObjectRef<Engine::GameObject>(instanceId);
        return true;
    }
    if (type == NLS_TYPEOF(Engine::ObjectRef<Engine::Component>))
    {
        value = Engine::ObjectRef<Engine::Component>(instanceId);
        return true;
    }
    return false;
}

bool IsNullObjectRef(const meta::Variant& value, const meta::Type& type)
{
    return GetObjectRefInstanceId(value, type).value_or(NLS::InstanceID_None) ==
        NLS::InstanceID_None;
}

bool IsCompatibleObjectRefArtifact(const meta::Type& type, const NLS::Core::ArtifactType artifactType)
{
    if(type==NLS_TYPEOF(Engine::ObjectRef<Engine::AnimationAsset>))
        return artifactType==NLS::Core::ArtifactType::Skeleton||artifactType==NLS::Core::ArtifactType::Skin||
            artifactType==NLS::Core::ArtifactType::AnimationClip||artifactType==NLS::Core::ArtifactType::AnimationGraph||artifactType==NLS::Core::ArtifactType::SkeletalMesh;
#define NLS_INSPECTOR_MATCH_OBJECT_REF_ARTIFACT(targetType, label, expectedArtifactType, subAssetPrefix) \
    if (type == NLS_TYPEOF(Engine::ObjectRef<targetType>)) return artifactType == expectedArtifactType;
    NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS(NLS_INSPECTOR_MATCH_OBJECT_REF_ARTIFACT)
#undef NLS_INSPECTOR_MATCH_OBJECT_REF_ARTIFACT
    return false;
}

std::string DefaultObjectRefSubAssetKey(const meta::Type& type, const std::string& assetPath)
{
    std::string stem = std::filesystem::path(assetPath).stem().generic_string();
    if (stem.empty())
        stem = "Main";

#define NLS_INSPECTOR_OBJECT_REF_SUBASSET_KEY(targetType, label, artifactType, subAssetPrefix) \
    if (type == NLS_TYPEOF(Engine::ObjectRef<targetType>)) return std::string(subAssetPrefix) + ":" + stem;
    NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS(NLS_INSPECTOR_OBJECT_REF_SUBASSET_KEY)
#undef NLS_INSPECTOR_OBJECT_REF_SUBASSET_KEY
    return {};
}

std::optional<Engine::ObjectIdentifier> MakeAssetIdentifier(
    const meta::Type& type,
    const EditorAssetDragPayload& payload)
{
    const auto assetPath = GetEditorAssetDragPayloadPath(payload);
    const auto assetId = GetEditorAssetDragPayloadAssetId(payload);
    if (assetPath.empty() || !assetId.IsValid() || !IsCompatibleObjectRefArtifact(type, GetEditorAssetDragPayloadArtifactType(payload)))
        return std::nullopt;

    auto subAssetKey = GetEditorAssetDragPayloadSubAssetKey(payload);
    if (subAssetKey.empty())
        subAssetKey = DefaultObjectRefSubAssetKey(type, assetPath);
    if (subAssetKey.empty())
        return std::nullopt;

    const auto guid = assetId.GetGuid();
    return Engine::ObjectIdentifier::Asset(
        Engine::AssetId(guid),
        Engine::MakeLocalIdentifierInFile(guid, subAssetKey),
        assetPath);
}

std::string ResolveAssetLoadPath(const EditorAssetDragPayload& payload)
{
    const auto assetId = GetEditorAssetDragPayloadAssetId(payload);
    const auto subAssetKey = GetEditorAssetDragPayloadSubAssetKey(payload);
    const auto artifactType = GetEditorAssetDragPayloadArtifactType(payload);
    if (assetId.IsValid() && !subAssetKey.empty() &&
        Core::ServiceLocator::Contains<Engine::RuntimeAssetDatabase>())
    {
        const auto& database = Core::ServiceLocator::Get<Engine::RuntimeAssetDatabase>();
        const auto* entry = database.Resolve(assetId, subAssetKey);
        if (entry != nullptr && entry->artifactType == artifactType && !entry->artifactPath.empty())
            return entry->artifactPath;
    }
    return GetEditorAssetDragPayloadPath(payload);
}

std::string DescribeObjectPointer(Object* object, const meta::Type& type)
{
    const auto label = ShortTypeName(type.GetDecayedType());
    if (object == nullptr)
        return "None (" + label + ")";
    if (const auto* gameObject = dynamic_cast<const Engine::GameObject*>(object))
        return (gameObject->GetName().empty() ? std::string("<Unnamed>") : gameObject->GetName()) + " (GameObject)";
    if (const auto* component = dynamic_cast<const Engine::Component*>(object))
    {
        const auto* owner = component->gameobject();
        const auto ownerName = owner == nullptr || owner->GetName().empty() ? std::string("<Unnamed>") : owner->GetName();
        return ownerName + " (" + ShortTypeName(component->GetType()) + ")";
    }
    return "Assigned (" + label + ")";
}

template <typename T>
std::string DescribeResourcePointer(T* resource, const char* label, const std::string& path = {})
{
    if (resource == nullptr)
        return std::string("None (") + label + ")";
    const auto fileName = std::filesystem::path(path).filename().generic_string();
    return (fileName.empty() ? (path.empty() ? std::string("Assigned") : path) : fileName) + " (" + label + ")";
}

Object* GetSceneObjectPointer(const meta::Variant& value)
{
    return value.GetValue<Object*>();
}

std::optional<InspectorTargetHandle> GetScenePingTarget(Object* object)
{
    if (auto* gameObject = dynamic_cast<Engine::GameObject*>(object))
        return InspectorTargetHandle::FromObject(*gameObject, InspectorTargetKind::GameObject);
    if (auto* component = dynamic_cast<Engine::Component*>(object))
    {
        if (auto* owner = component->gameobject())
            return InspectorTargetHandle::FromObject(*owner, InspectorTargetKind::GameObject);
    }
    return std::nullopt;
}
} // namespace

bool IsInspectorSceneObjectReferenceType(const meta::Type& type)
{
    return IsGameObjectPointerType(type) || IsComponentPointerType(type) ||
        IsGenericObjectPointerType(type) || IsObjectRefSceneObjectType(type);
}

bool IsInspectorAssetObjectReferenceType(const meta::Type& type)
{
    return IsSupportedObjectRefType(type) || IsResourcePointerType(type) ||
        IsUIDocumentReferenceType(type) || IsUIResourceReferenceType(type);
}

void RegisterObjectReferenceType(InspectorObjectReferenceTypeRegistration registration)
{
    if (!registration.type.IsValid())
        throw std::logic_error("A registered object reference type must be a reflected type.");
    // Registration is for types the built-in helpers do not know. Letting an
    // extension re-register one of those would silently take over its artifact
    // compatibility, which is worse than refusing.
    if (IsInspectorSceneObjectReferenceType(registration.type) ||
        IsInspectorAssetObjectReferenceType(registration.type))
        throw std::logic_error("Object reference type is already supported: " + registration.type.GetName());
    if (FindObjectReferenceType(registration.type) != nullptr)
        throw std::logic_error("Duplicate object reference type registration: " + registration.type.GetName());
    g_registeredReferenceTypes.push_back(std::move(registration));
}

const InspectorObjectReferenceTypeRegistration* FindObjectReferenceType(const meta::Type& type)
{
    if (!type.IsValid())
        return nullptr;
    for (const auto& registration : g_registeredReferenceTypes)
        if (registration.type == type)
            return &registration;
    return nullptr;
}

bool UnregisterObjectReferenceType(const meta::Type& type)
{
    const auto found = std::find_if(g_registeredReferenceTypes.begin(), g_registeredReferenceTypes.end(),
        [&type](const InspectorObjectReferenceTypeRegistration& registration)
        { return registration.type == type; });
    if (found == g_registeredReferenceTypes.end())
        return false;
    g_registeredReferenceTypes.erase(found);
    return true;
}

bool IsSupportedInspectorObjectReferenceType(const meta::Type& type)
{
    if (FindObjectReferenceType(type) != nullptr)
        return true;
    return IsInspectorSceneObjectReferenceType(type) || IsInspectorAssetObjectReferenceType(type);
}

bool IsCompatibleInspectorReferenceArtifact(const meta::Type& type, const NLS::Core::ArtifactType artifactType)
{
    if (const auto* registered = FindObjectReferenceType(type); registered != nullptr)
        return registered->artifactKind == artifactType;
    if (IsCompatibleObjectRefArtifact(type, artifactType))
        return true;
    if (type == NLS_TYPEOF(Render::Texture2D*))
        return artifactType == NLS::Core::ArtifactType::Texture;
    if (type == NLS_TYPEOF(Render::Mesh*))
        return artifactType == NLS::Core::ArtifactType::Mesh;
    if (type == NLS_TYPEOF(Render::Shader*))
        return artifactType == NLS::Core::ArtifactType::Shader;
    if (type == NLS_TYPEOF(Render::Material*))
        return artifactType == NLS::Core::ArtifactType::Material;
    if (IsUIDocumentReferenceType(type))
        return artifactType == NLS::Core::ArtifactType::VisualTreeAsset;
    if (IsUITextureReferenceType(type))
        return artifactType == NLS::Core::ArtifactType::Texture;
    if (IsUIFontReferenceType(type))
        return artifactType == NLS::Core::ArtifactType::Font;
    return false;
}

namespace
{
// One dispatch for what a reference value looks like and what Ping would
// select. Display and ping used to walk the same per-type branches
// independently, so adding a reference type meant editing two switches in
// lockstep and they could disagree about the same value.
struct ObjectReferencePresentation
{
    std::string display;
    std::optional<InspectorTargetHandle> ping;
};

ObjectReferencePresentation ResolveObjectReference(const meta::Variant& value, const meta::Type& type)
{
    ObjectReferencePresentation presentation;
    if (!value.IsValid())
    {
        presentation.display = "Unavailable";
        return presentation;
    }

    // A registered type decides its own text and carries a value layout this
    // module cannot interpret, so it cannot offer a ping target either.
    if (const auto* registered = FindObjectReferenceType(type); registered != nullptr)
    {
        presentation.display = registered->display
            ? registered->display(value)
            : (registered->displayName.empty( ) ? type.GetName( ) : registered->displayName);
        return presentation;
    }

    if (IsSupportedObjectRefType(type))
    {
        const auto instanceId = GetObjectRefInstanceId(value, type).value_or(NLS::InstanceID_None);
        Engine::ObjectIdentifier identifier;
        const bool identified = instanceId != NLS::InstanceID_None &&
            Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(instanceId, identifier) &&
            identifier.IsValid();

        presentation.display = identified
            ? (!identifier.filePath.empty( ) ? identifier.filePath : identifier.guid.ToString( )) +
                " (" + GetObjectRefTypeLabel(type) + ")"
            : "None (" + GetObjectRefTypeLabel(type) + ")";

        // A live object wins: ping selects the scene object. Otherwise an
        // identified asset is pinged through the importer/material target.
        if (auto* object = Object::IDToPointer(instanceId))
        {
            presentation.ping = GetScenePingTarget(object);
        }
        else if (identified && identifier.guid.IsValid( ))
        {
            const auto kind = type == NLS_TYPEOF(Engine::ObjectRef<Render::Material>)
                ? InspectorTargetKind::Material
                : InspectorTargetKind::AssetImporter;
            presentation.ping = InspectorTargetHandle::FromAsset(
                kind, identifier.filePath, identifier.guid.ToString( ), GetObjectRefTypeLabel(type));
        }
        return presentation;
    }

    if (IsUIDocumentReferenceType(type))
    {
        const auto& reference = value.GetValue<NLS::UI::UIDocumentReference>( );
        if (reference.IsNull( ))
        {
            presentation.display = "None (UI Document)";
            return presentation;
        }
        const auto& path = reference.GetResourcePath( );
        const auto fileName = std::filesystem::path(path).filename( ).generic_string( );
        const auto source = fileName.empty( )
            ? (path.empty( ) ? reference.GetAssetIdString( ) : path)
            : fileName;
        presentation.display = (source.empty( ) ? std::string("Assigned") : source) + " (UI Document)";
        presentation.ping = InspectorTargetHandle::FromAsset(
            InspectorTargetKind::AssetImporter,
            reference.GetResourcePath( ),
            reference.GetAssetIdString( ),
            "UI Document");
        return presentation;
    }

    if (IsUITextureReferenceType(type))
    {
        presentation.display = DescribeUIResourceReference<NLS::UI::UITextureReference>(value, "Texture");
        if (const auto& reference = value.GetValue<NLS::UI::UITextureReference>( ); !reference.IsNull( ))
            presentation.ping = InspectorTargetHandle::FromAsset(
                InspectorTargetKind::AssetImporter, reference.GetResourcePath( ), reference.GetAssetIdString( ), "Texture");
        return presentation;
    }

    if (IsUIFontReferenceType(type))
    {
        presentation.display = DescribeUIResourceReference<NLS::UI::UIFontReference>(value, "Font");
        if (const auto& reference = value.GetValue<NLS::UI::UIFontReference>( ); !reference.IsNull( ))
            presentation.ping = InspectorTargetHandle::FromAsset(
                InspectorTargetKind::AssetImporter, reference.GetResourcePath( ), reference.GetAssetIdString( ), "Font");
        return presentation;
    }

    if (IsInspectorSceneObjectReferenceType(type))
    {
        auto* object = GetSceneObjectPointer(value);
        presentation.display = DescribeObjectPointer(object, type);
        presentation.ping = GetScenePingTarget(object);
        return presentation;
    }

    // Raw resource pointers are shown but not pingable: their path is already
    // in the row text, and only the material pointer carries an asset handle.
    if (type == NLS_TYPEOF(Render::Texture2D*))
    {
        const auto* resource = value.GetValue<Render::Texture2D*>( );
        presentation.display = DescribeResourcePointer(resource, "Texture2D", resource != nullptr ? resource->path : std::string {});
        return presentation;
    }
    if (type == NLS_TYPEOF(Render::Mesh*))
    {
        const auto* resource = value.GetValue<Render::Mesh*>( );
        presentation.display = DescribeResourcePointer(resource, "Mesh", resource != nullptr ? resource->GetName( ) : std::string {});
        return presentation;
    }
    if (type == NLS_TYPEOF(Render::Shader*))
    {
        const auto* resource = value.GetValue<Render::Shader*>( );
        presentation.display = DescribeResourcePointer(resource, "Shader", resource != nullptr ? resource->path : std::string {});
        return presentation;
    }
    if (type == NLS_TYPEOF(Render::Material*))
    {
        const auto* material = value.GetValue<Render::Material*>( );
        presentation.display = DescribeResourcePointer(material, "Material", material != nullptr ? material->path : std::string {});
        if (material != nullptr)
            presentation.ping = InspectorTargetHandle::FromAsset(
                InspectorTargetKind::Material, material->path, {}, "Material");
        return presentation;
    }

    presentation.display = "None (" + ShortTypeName(type) + ")";
    return presentation;
}
} // namespace

Core::AssetReference GetInspectorTextureReference(const meta::Variant& value, const meta::Type& type)
{
    Core::AssetReference result;
    if (!value.IsValid() || value.GetType() != type || !IsCompatibleInspectorReferenceArtifact(type, Core::ArtifactType::Texture))
        return result;
    if (IsUITextureReferenceType(type))
    {
        const auto& reference = value.GetValue<UI::UITextureReference>();
        result.guid = reference.GetAssetIdString();
        result.path = reference.GetResourcePath();
        result.subAssetKey = reference.GetSubAssetKey();
        return result;
    }
    if (type == NLS_TYPEOF(Render::Texture2D*))
    {
        const auto* texture = value.GetValue<Render::Texture2D*>();
        if (!texture || texture->path.empty())
            return result;
        result = Core::AssetReference::Parse(texture->path);
        if (Core::ServiceLocator::Contains<Engine::RuntimeAssetDatabase>())
        {
            auto& database = Core::ServiceLocator::Get<Engine::RuntimeAssetDatabase>();
            if (const auto* entry = database.ResolveArtifactPath(texture->path))
            {
                result.guid = entry->assetId.ToString();
                result.path = entry->sourcePath;
                result.subAssetKey = entry->subAssetKey;
                result.localId = entry->localIdentifierInFile;
            }
        }
        return result;
    }
    const auto id = GetObjectRefInstanceId(value, type).value_or(NLS::InstanceID_None);
    Engine::ObjectIdentifier identifier;
    if (id != NLS::InstanceID_None && Engine::PersistentManager::Instance().InstanceIDToObjectIdentifier(id, identifier) && identifier.IsAsset() && identifier.guid.IsValid())
    {
        result.guid = identifier.guid.ToString();
        result.path = identifier.filePath;
        result.localId = identifier.localIdentifierInFile;
    }
    return result;
}

std::string GetInspectorObjectReferenceDisplay(const meta::Variant& value, const meta::Type& type)
{
    return ResolveObjectReference(value, type).display;
}

bool ClearInspectorObjectReference(meta::Variant& value, const meta::Type& type)
{
    if (IsUIDocumentReferenceType(type))
    {
        auto reference = value.GetValue<NLS::UI::UIDocumentReference>();
        if (reference.IsNull())
            return false;
        reference.Reset();
        value = std::move(reference);
        return true;
    }

    if (IsUITextureReferenceType(type))
    {
        auto reference = value.GetValue<NLS::UI::UITextureReference>();
        if (reference.IsNull())
            return false;
        reference.Reset();
        value = std::move(reference);
        return true;
    }
    if (IsUIFontReferenceType(type))
    {
        auto reference = value.GetValue<NLS::UI::UIFontReference>();
        if (reference.IsNull())
            return false;
        reference.Reset();
        value = std::move(reference);
        return true;
    }

    if (IsSupportedObjectRefType(type))
    {
        if (IsNullObjectRef(value, type))
            return false;
        return SetObjectRefInstanceId(value, type, NLS::InstanceID_None);
    }
    if (IsInspectorSceneObjectReferenceType(type))
    {
        if (GetSceneObjectPointer(value) == nullptr)
            return false;
        Object* empty = nullptr;
        value = ObjectVariant(empty);
        return true;
    }
    if (type == NLS_TYPEOF(Render::Texture2D*))
    {
        if (value.GetValue<Render::Texture2D*>() == nullptr) return false;
        value = static_cast<Render::Texture2D*>(nullptr);
        return true;
    }
    if (type == NLS_TYPEOF(Render::Mesh*))
    {
        if (value.GetValue<Render::Mesh*>() == nullptr) return false;
        value = static_cast<Render::Mesh*>(nullptr);
        return true;
    }
    if (type == NLS_TYPEOF(Render::Shader*))
    {
        if (value.GetValue<Render::Shader*>() == nullptr) return false;
        value = static_cast<Render::Shader*>(nullptr);
        return true;
    }
    if (type == NLS_TYPEOF(Render::Material*))
    {
        if (value.GetValue<Render::Material*>() == nullptr) return false;
        value = static_cast<Render::Material*>(nullptr);
        return true;
    }
    return false;
}

std::vector<size_t> GetInspectorAssetPickerIndices(const meta::Type& type)
{
    using Core::ArtifactType;
    std::vector<size_t> indices;
    const auto& entries = GetObjectReferencePickerEntries();
    const bool acceptsSprites = IsCompatibleInspectorReferenceArtifact(type, ArtifactType::Sprite);
    std::unordered_map<Core::AssetId, size_t> spriteCounts;
    if (acceptsSprites && Core::ServiceLocator::Contains<Engine::RuntimeAssetDatabase>())
    {
        for (const auto& entry : Core::ServiceLocator::Get<Engine::RuntimeAssetDatabase>().GetManifest().entries)
            if (entry.artifactType == ArtifactType::Sprite)
                ++spriteCounts[entry.assetId];
    }
    std::unordered_map<ArtifactType, bool> compatible;
    for (size_t i = 0; i < entries.size(); ++i)
    {
        const auto& payload = entries[i].payload;
        const auto kind = GetEditorAssetDragPayloadArtifactType(payload);
        auto [it, inserted] = compatible.try_emplace(kind);
        if (inserted)
            it->second = IsCompatibleInspectorReferenceArtifact(type, kind);
        if (!it->second)
        {
            if (!acceptsSprites || kind != ArtifactType::Texture)
                continue;
            const auto sprites = spriteCounts.find(GetEditorAssetDragPayloadAssetId(payload));
            if (sprites == spriteCounts.end() || sprites->second != 1u)
                continue;
        }
        indices.push_back(i);
    }
    return indices;
}

bool AssignInspectorAssetPickerEntry(meta::Variant& value, const meta::Type& type, const size_t index, const uint64_t revision)
{
    const auto& entries = GetObjectReferencePickerEntries();
    if (revision != GetObjectReferencePickerEntriesRevision() || index >= entries.size())
        return false;
    return AssignInspectorAssetReference(value, type, entries[index].payload);
}

bool AssignInspectorAssetReference(
    meta::Variant& value,
    const meta::Type& type,
    const EditorAssetDragPayload& payload)
{
    const auto artifactType = GetEditorAssetDragPayloadArtifactType(payload);
    if (artifactType == NLS::Core::ArtifactType::Texture &&
        IsCompatibleInspectorReferenceArtifact(type, NLS::Core::ArtifactType::Sprite))
    {
        const auto sprite = ResolveSpriteDragPayload(payload);
        return sprite && AssignInspectorAssetReference(value, type, *sprite);
    }
    if (!IsCompatibleInspectorReferenceArtifact(type, artifactType))
        return false;

    if (IsSupportedObjectRefType(type))
    {
        const auto identifier = MakeAssetIdentifier(type, payload);
        if (!identifier.has_value())
            return false;
        const auto instanceId = Engine::PersistentManager::Instance().ObjectIdentifierToInstanceID(*identifier);
        return instanceId != NLS::InstanceID_None && SetObjectRefInstanceId(value, type, instanceId);
    }

    if (IsUIDocumentReferenceType(type))
    {
        const auto assetId = GetEditorAssetDragPayloadAssetId(payload);
        const auto path = GetEditorAssetDragPayloadPath(payload);
        if (!assetId.IsValid() && path.empty())
            return false;
        value = NLS::UI::UIDocumentReference(assetId, path);
        return true;
    }

    if (IsUITextureReferenceType(type))
        return AssignUIResourceReference<NLS::UI::UITextureReference>(value, payload);
    if (IsUIFontReferenceType(type))
        return AssignUIResourceReference<NLS::UI::UIFontReference>(value, payload);

    const auto path = ResolveAssetLoadPath(payload);
    if (path.empty())
        return false;
    if (type == NLS_TYPEOF(Render::Texture2D*))
    {
        if (!NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>()) return false;
        auto* resource = NLS::Core::ServiceLocator::Get<NLS::Core::TextureManager>().GetArtifactResource(path, true);
        if (resource == nullptr) return false;
        value = resource;
        return true;
    }
    if (type == NLS_TYPEOF(Render::Mesh*))
    {
        if (!Core::ServiceLocator::Contains<Core::MeshManager>()) return false;
        auto* resource = Core::ServiceLocator::Get<Core::MeshManager>().GetResource(path, true);
        if (resource == nullptr) return false;
        value = resource;
        return true;
    }
    if (type == NLS_TYPEOF(Render::Shader*))
    {
        if (!Core::ServiceLocator::Contains<Core::ShaderManager>()) return false;
        auto* resource = Core::ServiceLocator::Get<Core::ShaderManager>().GetResource(path, true);
        if (resource == nullptr) return false;
        value = resource;
        return true;
    }
    if (type == NLS_TYPEOF(Render::Material*))
    {
        if (!Core::ServiceLocator::Contains<Core::MaterialManager>()) return false;
        auto* resource = Core::ServiceLocator::Get<Core::MaterialManager>().GetResource(path, true);
        if (resource == nullptr) return false;
        value = resource;
        return true;
    }
    return false;
}

bool AssignInspectorSceneReference(
    meta::Variant& value,
    const meta::Type& type,
    Engine::GameObject* gameObject,
    Engine::Component* component)
{
    if (gameObject == nullptr)
        return false;

    if (type == NLS_TYPEOF(Engine::ObjectRef<Engine::GameObject>))
        return SetObjectRefInstanceId(value, type, gameObject->GetInstanceID());
    if (type == NLS_TYPEOF(Engine::ObjectRef<Engine::Component>))
    {
        if (component == nullptr)
            component = gameObject->GetTransform();
        return component != nullptr && SetObjectRefInstanceId(value, type, component->GetInstanceID());
    }

    if (IsGameObjectPointerType(type) || IsGenericObjectPointerType(type))
    {
        Object* object = gameObject;
        value = ObjectVariant(object);
        return true;
    }
    if (!IsComponentPointerType(type))
        return false;
    if (component != nullptr && component->gameobject() != gameObject)
        return false;

    if (component == nullptr && type.GetDecayedType() == NLS_TYPEOF(Engine::Component))
    {
        for (const auto& candidate : gameObject->GetComponents())
        {
            if (candidate != nullptr && candidate.get() != gameObject->GetTransform())
            {
                component = candidate.get();
                break;
            }
        }
        if (component == nullptr)
            component = gameObject->GetTransform();
    }
    else if (component == nullptr)
    {
        component = gameObject->GetComponent(type.GetDecayedType(), true);
    }
    if (!IsAssignableSceneComponent(type, component))
        return false;

    Object* object = component;
    value = ObjectVariant(object);
    return true;
}

std::vector<SceneObjectReferencePickerEntry> BuildInspectorSceneObjectReferencePickerEntries(
    const meta::Type& fieldType,
    const Engine::Scene* scene,
    const std::string_view searchText)
{
    std::vector<SceneObjectReferencePickerEntry> result;
    if (scene == nullptr || !IsInspectorSceneObjectReferenceType(fieldType))
        return result;

    const auto query = NormalizeSearchText(searchText);
    const auto append = [&result, &query](SceneObjectReferencePickerEntry entry)
    {
        if (query.empty() || NormalizeSearchText(entry.displayName).find(query) != std::string::npos)
            result.push_back(std::move(entry));
    };

    for (auto* gameObject : scene->GetGameObjects())
    {
        if (gameObject == nullptr || !gameObject->IsAlive() || gameObject->GetScene() != scene)
            continue;
        const auto hierarchyPath = BuildGameObjectHierarchyPath(*gameObject, scene);
        if (IsGameObjectPointerType(fieldType) || IsGenericObjectPointerType(fieldType) ||
            fieldType == NLS_TYPEOF(Engine::ObjectRef<Engine::GameObject>))
        {
            append({gameObject, nullptr, hierarchyPath + " (GameObject)"});
        }
        if (IsGameObjectPointerType(fieldType) || fieldType == NLS_TYPEOF(Engine::ObjectRef<Engine::GameObject>))
            continue;

        for (const auto& candidate : gameObject->GetComponents())
        {
            if (candidate == nullptr)
                continue;
            if (!IsGenericObjectPointerType(fieldType) &&
                fieldType != NLS_TYPEOF(Engine::ObjectRef<Engine::Component>) &&
                !IsAssignableSceneComponent(fieldType, candidate.get()))
            {
                continue;
            }
            append({gameObject, candidate.get(), hierarchyPath + " (" + ShortTypeName(candidate->GetType()) + ")"});
        }
    }
    return result;
}

std::optional<InspectorTargetHandle> GetInspectorObjectReferencePingTarget(
    const meta::Variant& value,
    const meta::Type& type)
{
    return ResolveObjectReference(value, type).ping;
}
} // namespace NLS::Editor
