#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <Assets/ArtifactManifest.h>
#include <Assets/AssetReference.h>

#include "Inspector/InspectorTypes.h"

namespace NLS::Editor
{
struct EditorAssetDragPayload;
}

namespace NLS::Engine
{
class GameObject;
class Component;
class Scene;
}

namespace NLS::Editor
{
struct SceneObjectReferencePickerEntry
{
    Engine::GameObject* gameObject = nullptr;
    Engine::Component* component = nullptr;
    std::string displayName;
};

// These helpers are intentionally independent from InspectorView. They are
// shared by native fields, nested array elements, and script SerializedObject
// fields without preserving any transient object pointer in a PropertyNode.

// What a third-party reference type needs in order to behave like a built-in
// asset reference: which artifact it points at, so the picker filters to the
// right assets, and a label for the display text.
struct InspectorObjectReferenceTypeRegistration
{
    meta::Type type;
    NLS::Core::ArtifactType artifactKind = NLS::Core::ArtifactType::Unknown;
    // Shown in the row's value text and in tooltips, for example "Animation
    // Clip".
    std::string displayName;
    // Turns the stored value into the text the row shows. Empty falls back to
    // displayName, which is enough when the value has no source path worth
    // showing.
    std::function<std::string(const meta::Variant&)> display;
};

// Registers a reflected reference type so the Inspector offers the shared
// picker for it. Until this exists the supported set is a closed list: an
// engine module that adds a new asset reference has to edit these helpers.
// Re-registering the same type throws.
void RegisterObjectReferenceType(InspectorObjectReferenceTypeRegistration registration);
// Removes a registration. Returns false when the type was never registered, so
// a caller removing its own extension cannot disturb a built-in.
bool UnregisterObjectReferenceType(const meta::Type& type);
[[nodiscard]] const InspectorObjectReferenceTypeRegistration* FindObjectReferenceType(
    const meta::Type& type);

[[nodiscard]] bool IsSupportedInspectorObjectReferenceType(const meta::Type& type);
[[nodiscard]] bool IsInspectorSceneObjectReferenceType(const meta::Type& type);
[[nodiscard]] bool IsInspectorAssetObjectReferenceType(const meta::Type& type);
[[nodiscard]] bool IsCompatibleInspectorReferenceArtifact(
    const meta::Type& type,
    NLS::Core::ArtifactType artifactType);
/**
 * @brief Identifies an assigned texture without loading or instantiating the referenced object.
 * @param value Current field snapshot.
 * @param type Declared reference type.
 * @return A source and its optional selector, or an empty reference.
 */
[[nodiscard]] Core::AssetReference GetInspectorTextureReference(const meta::Variant& value, const meta::Type& type);

[[nodiscard]] std::string GetInspectorObjectReferenceDisplay(
    const meta::Variant& value,
    const meta::Type& type);

bool ClearInspectorObjectReference(meta::Variant& value, const meta::Type& type);
/**
 * @brief Filters the published picker catalog without loading assets or allocating instance IDs.
 * @param type Declared type of the bound object reference.
 * @return Indices into the current picker catalog, in display order.
 */
[[nodiscard]] std::vector<size_t> GetInspectorAssetPickerIndices(const meta::Type& type);

/**
 * @brief Assigns a selected row only while it belongs to the original catalog.
 * @param value Reference to update on success.
 * @param type Declared type of the bound object reference.
 * @param index Index from GetInspectorAssetPickerIndices.
 * @param revision Catalog revision captured with the indices.
 * @return Whether the selected asset could be assigned.
 */
[[nodiscard]] bool AssignInspectorAssetPickerEntry(
    meta::Variant& value, const meta::Type& type, size_t index, uint64_t revision);
bool AssignInspectorAssetReference(
    meta::Variant& value,
    const meta::Type& type,
    const EditorAssetDragPayload& payload);
bool AssignInspectorSceneReference(
    meta::Variant& value,
    const meta::Type& type,
    Engine::GameObject* gameObject,
    Engine::Component* component = nullptr);

[[nodiscard]] std::vector<SceneObjectReferencePickerEntry> BuildInspectorSceneObjectReferencePickerEntries(
    const meta::Type& fieldType,
    const Engine::Scene* scene,
    std::string_view searchText = {});
[[nodiscard]] std::optional<InspectorTargetHandle> GetInspectorObjectReferencePingTarget(
    const meta::Variant& value,
    const meta::Type& type);
} // namespace NLS::Editor
