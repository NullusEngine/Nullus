#pragma once

#include <string>
#include <string_view>
#include <filesystem>
#include <optional>
#include <vector>

#include <Eventing/Event.h>
#include <UI/Core/UIElement.h>
#include "Inspector/InspectorTypes.h"
#include <Reflection/Type.h>
#include <Scripting/ScriptTypes.h>

namespace NLS::Engine
{
  class GameObject;
  class Component;
}

namespace NLS::Scripting
{
class ScriptRuntime;
}

namespace NLS::Editor
{
struct ComponentSearchEntry
{
    meta::Type componentType;
    std::string displayName;
    std::string menuPath;
    std::string searchKey;
    // Concrete project script. The component type remains the shared
    // ScriptComponent so all languages use the same native lifecycle.
    std::optional<NLS::Scripting::ScriptAsset> scriptAsset;
    bool isAddable = false;
    std::string availabilityReason;
};

struct ComponentCategoryNode
{
    std::string label;
    std::string fullPath;
    std::vector<ComponentCategoryNode> children;
    std::vector<ComponentSearchEntry> entries;
};

enum class ComponentPickerViewMode
{
    Categories,
    SearchResults
};

class ComponentSearchPanel
{
public:
    ComponentSearchPanel();

    void SetTargetGameObject(Engine::GameObject* p_GameObject);
    void OpenForGameObject(Engine::GameObject* p_GameObject);
    void RefreshEntries();
    void ClearTarget();
    void NotifyGameObjectComponentsChanged();

    Engine::GameObject* GetTargetGameObject() const;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height);
    bool IsOpen() const { return m_open; }
    void ClosePopup() { m_open = false; }

    static std::string NormalizeSearchText(std::string_view p_value);
    static std::string MakeDisplayName(const meta::Type& p_type);
    static std::string GetComponentMenuPath(const meta::Type& p_type);
    static std::vector<meta::Type> GetRequiredComponentTypes(const meta::Type& p_type);
    static bool IsTypeAddableToGameObject(const meta::Type& p_type, const Engine::GameObject* p_GameObject);
    static std::string GetAddabilityReason(const meta::Type& p_type, const Engine::GameObject* p_gameObject);
    static std::string GetRemovalBlockReason(const Engine::Component* p_component);
    static std::vector<ComponentSearchEntry> BuildComponentEntries(
        Engine::GameObject* p_GameObject,
        std::string_view p_query = {},
        const std::filesystem::path& p_projectAssetsFolder = {},
        const NLS::Scripting::ScriptRuntime* p_scriptRuntime = nullptr);
    static std::vector<ComponentCategoryNode> BuildCategoryTree(const std::vector<ComponentSearchEntry>& p_entries);
    static ComponentPickerViewMode GetViewModeForQuery(std::string_view p_query);
    static bool TryAddComponentFromEntry(Engine::GameObject* p_GameObject, const ComponentSearchEntry& p_entry);

    NLS::Event<> ComponentAddedEvent;

private:
    bool TryCommitEntry(const ComponentSearchEntry& entry);
    void SetStatusMessage(std::string p_message, bool p_isError);

private:
    InspectorTargetHandle m_target;
    std::vector<ComponentSearchEntry> m_entries;
    std::vector<ComponentCategoryNode> m_categories;
    std::string m_query;
    std::string m_statusMessage;
    bool m_statusIsError = false;
    bool m_open = false;
};
} // namespace NLS::Editor
