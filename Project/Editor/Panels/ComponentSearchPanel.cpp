#include "Panels/ComponentSearchPanel.h"
#include "Panels/EditorPanelPrimitives.h"
#include "Inspector/NativeReflectionAdapter.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <cstring>
#include <functional>
#include <string_view>
#include <utility>

#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/TextField.h>

#include <Reflection/RuntimeMetaProperties.h>
#include <Reflection/TypeCreator.h>
#include <ServiceLocator.h>
#include <Scripting/ScriptComponent.h>
#include <Scripting/ScriptRuntime.h>

#include "Assets/BuiltInScriptRegistry.h"
#include "Assets/ScriptAssetUtility.h"
#include "Core/Context.h"
#include "Core/EditorActions.h"
#include "Inspector/ComponentStructureUndo.h"
#include "Inspector/InspectorUndo.h"
#include "Components/CameraComponent.h"
#include "Components/Component.h"
#include "Components/LightComponent.h"
#include "Components/MeshRenderer.h"
#include "Components/SkyBoxComponent.h"
#include "Components/TransformComponent.h"
#include "GameObject.h"

namespace NLS::Editor
{
namespace
{
using NLS::Engine::Component;
using NLS::Engine::TransformComponent;
using NLS::Scripting::ScriptComponent;

constexpr std::string_view kComponentSuffix = "Component";
constexpr std::string_view kPopupId = "##AddComponentPopup";

std::string GetSimpleTypeName(const NLS::meta::Type& p_type)
{
    std::string name = p_type.GetName();
    const size_t namespaceSeparator = name.rfind("::");
    if (namespaceSeparator != std::string::npos)
        name = name.substr(namespaceSeparator + 2);

    if (name.size() > kComponentSuffix.size()
        && name.compare(name.size() - kComponentSuffix.size(), kComponentSuffix.size(), kComponentSuffix) == 0)
    {
        name.erase(name.size() - kComponentSuffix.size());
    }

    return name;
}

std::string SplitCamelCase(std::string_view p_value)
{
    std::string result;
    result.reserve(p_value.size() + 4);

    for (size_t index = 0; index < p_value.size(); ++index)
    {
        const char current = p_value[index];
        const bool hasPrevious = index > 0;
        const bool hasNext = index + 1 < p_value.size();
        const char previous = hasPrevious ? p_value[index - 1] : '\0';
        const char next = hasNext ? p_value[index + 1] : '\0';

        const bool currentUpper = std::isupper(static_cast<unsigned char>(current)) != 0;
        const bool previousLower = hasPrevious && std::islower(static_cast<unsigned char>(previous)) != 0;
        const bool previousUpper = hasPrevious && std::isupper(static_cast<unsigned char>(previous)) != 0;
        const bool nextLower = hasNext && std::islower(static_cast<unsigned char>(next)) != 0;

        if (hasPrevious && currentUpper && (previousLower || (previousUpper && nextLower)))
            result.push_back(' ');

        result.push_back(current);
    }

    return result;
}

bool IsCandidateComponentType(const NLS::meta::Type& p_type)
{
    if (!p_type.IsValid() || !p_type.DerivesFrom(NLS_TYPEOF(Component)))
        return false;

    if (p_type == NLS_TYPEOF(Component)
        || p_type == NLS_TYPEOF(TransformComponent)
        // ScriptComponent is the shared native implementation for concrete
        // C#/Lua assets, not an empty component users should add directly.
        || p_type == NLS_TYPEOF(ScriptComponent))
        return false;

    return !p_type.GetDynamicConstructors().empty();
}

bool DisallowsMultiple(const NLS::meta::Type& p_type)
{
    return p_type.IsValid() &&
        p_type.GetMeta().HasTag("DisallowMultipleComponent");
}

std::vector<NLS::meta::Type> ResolveRequiredComponentTypes(const NLS::meta::Type& p_type)
{
    std::vector<NLS::meta::Type> result;
    const auto* requirement = p_type.IsValid()
        ? p_type.GetMeta().GetProperty<NLS::meta::RequireComponent>()
        : nullptr;
    if (requirement == nullptr || requirement->typeNames.empty())
        return result;

    size_t begin = 0u;
    while (begin < requirement->typeNames.size())
    {
        const size_t end = requirement->typeNames.find_first_of(";,", begin);
        const auto token = requirement->typeNames.substr(begin, end == std::string::npos
            ? std::string::npos
            : end - begin);
        if (!token.empty())
        {
            const auto type = NLS::meta::Type::GetFromName(token);
            if (type.IsValid() && type.DerivesFrom(NLS_TYPEOF(Component)))
                result.push_back(type);
        }
        if (end == std::string::npos)
            break;
        begin = end + 1u;
    }
    return result;
}

bool EnsureRequiredComponents(
    NLS::Engine::GameObject& p_gameObject,
    const NLS::meta::Type& p_type,
    std::vector<NLS::meta::Type>& p_visiting)
{
    if (std::find(p_visiting.begin(), p_visiting.end(), p_type) != p_visiting.end())
        return false;

    p_visiting.push_back(p_type);
    for (const auto& requiredType : ResolveRequiredComponentTypes(p_type))
    {
        if (p_gameObject.GetComponent(requiredType, false) != nullptr)
            continue;

        if (!EnsureRequiredComponents(p_gameObject, requiredType, p_visiting) ||
            p_gameObject.AddComponent(requiredType) == nullptr)
        {
            p_visiting.pop_back();
            return false;
        }
    }
    p_visiting.pop_back();
    return true;
}

bool ComponentMatchesRequiredType(const NLS::Engine::Component& p_component, const NLS::meta::Type& p_requiredType)
{
    return p_component.GetType().IsA(p_requiredType);
}

bool HasScriptAsset(
    const NLS::Engine::GameObject* p_gameObject,
    const NLS::Scripting::ScriptAsset& p_asset)
{
    if (!p_gameObject || !p_asset.assetId.IsValid())
        return false;

    for (const auto& component : p_gameObject->GetComponents())
    {
        const auto* script = component
            ? dynamic_cast<const ScriptComponent*>(component.get())
            : nullptr;
        if (script != nullptr && script->GetScriptAsset().assetId == p_asset.assetId)
            return true;
    }
    return false;
}

std::string ScriptLanguageLabel(const NLS::Scripting::ScriptLanguage p_language)
{
    return p_language == NLS::Scripting::ScriptLanguage::CSharp ? "C#" : "Lua";
}

std::string ScriptDisplayName(const NLS::Scripting::ScriptAsset& p_asset)
{
    const auto stem = std::filesystem::path(p_asset.sourcePath).stem().string();
    const auto name = stem.empty() ? p_asset.sourcePath : stem;
    return name + " (" + ScriptLanguageLabel(p_asset.language) + ")";
}

std::vector<std::string> SplitMenuPath(std::string_view p_path)
{
    std::vector<std::string> tokens;
    size_t start = 0;
    while (start < p_path.size())
    {
        const size_t separator = p_path.find('/', start);
        const size_t length = separator == std::string_view::npos ? p_path.size() - start : separator - start;
        if (length > 0)
            tokens.emplace_back(p_path.substr(start, length));

        if (separator == std::string_view::npos)
            break;

        start = separator + 1;
    }

    return tokens;
}


std::string GetEntryCategoryPath(const ComponentSearchEntry& p_entry)
{
    if (p_entry.menuPath.empty() || p_entry.menuPath == p_entry.displayName)
        return {};

    const std::string entrySuffix = "/" + p_entry.displayName;
    if (p_entry.menuPath.size() > entrySuffix.size() &&
        p_entry.menuPath.compare(
            p_entry.menuPath.size() - entrySuffix.size(),
            entrySuffix.size(),
            entrySuffix) == 0)
    {
        return p_entry.menuPath.substr(0u, p_entry.menuPath.size() - entrySuffix.size());
    }

    return p_entry.menuPath;
}

ComponentCategoryNode* FindOrCreateChild(ComponentCategoryNode& p_parent, const std::string& p_label)
{
    const auto it = std::find_if(
        p_parent.children.begin(),
        p_parent.children.end(),
        [&p_label](const ComponentCategoryNode& p_node)
        {
            return p_node.label == p_label;
        });

    if (it != p_parent.children.end())
        return &(*it);

    ComponentCategoryNode node;
    node.label = p_label;
    node.fullPath = p_parent.fullPath.empty() ? p_label : (p_parent.fullPath + "/" + p_label);
    p_parent.children.push_back(std::move(node));
    return &p_parent.children.back();
}

void SortCategoryTree(std::vector<ComponentCategoryNode>& p_nodes)
{
    std::sort(
        p_nodes.begin(),
        p_nodes.end(),
        [](const ComponentCategoryNode& p_left, const ComponentCategoryNode& p_right)
        {
            return p_left.label < p_right.label;
        });

    for (ComponentCategoryNode& node : p_nodes)
    {
        std::sort(
            node.entries.begin(),
            node.entries.end(),
            [](const ComponentSearchEntry& p_left, const ComponentSearchEntry& p_right)
            {
                return p_left.displayName < p_right.displayName;
            });

        SortCategoryTree(node.children);
    }
}
} // namespace

ComponentSearchPanel::ComponentSearchPanel() = default;

void ComponentSearchPanel::SetTargetGameObject(Engine::GameObject* object)
{
    if (!object) { ClearTarget(); return; }
    if (GetTargetGameObject() == object) return;
    m_target = InspectorTargetHandle::FromObject(*object, InspectorTargetKind::GameObject);
    RefreshEntries();
}

void ComponentSearchPanel::OpenForGameObject(Engine::GameObject* object)
{
    m_query.clear();
    SetTargetGameObject(object);
    if (!object) return;
    RefreshEntries();
    m_open = true;
}

void ComponentSearchPanel::RefreshEntries()
{
    std::filesystem::path projectAssetsFolder;
    const NLS::Scripting::ScriptRuntime* scriptRuntime = nullptr;
    if (NLS::Core::ServiceLocator::Contains<NLS::Editor::Context>())
    {
        const auto& context = NLS::Core::ServiceLocator::Get<NLS::Editor::Context>();
        projectAssetsFolder = context.projectAssetsPath;
        scriptRuntime = &context.scriptRuntime;
    }
    else if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
    {
        projectAssetsFolder = std::filesystem::path(EDITOR_CONTEXT(projectAssetsPath));
        scriptRuntime = &EDITOR_CONTEXT(scriptRuntime);
    }

    m_entries = BuildComponentEntries(GetTargetGameObject(), m_query, projectAssetsFolder, scriptRuntime);
    m_categories = NormalizeSearchText(m_query).empty()
        ? BuildCategoryTree(m_entries)
        : std::vector<ComponentCategoryNode> {};

    if (!GetTargetGameObject())
        SetStatusMessage("No GameObject selected", true);
    else if (GetViewModeForQuery(m_query) == ComponentPickerViewMode::SearchResults && m_entries.empty())
        SetStatusMessage("No components match your search", true);
    else if (GetViewModeForQuery(m_query) == ComponentPickerViewMode::Categories && m_categories.empty())
        SetStatusMessage("No components available", true);
    else
        SetStatusMessage({}, false);
}

void ComponentSearchPanel::ClearTarget()
{
    m_target = {};
    m_entries.clear();
    m_categories.clear();
    m_query.clear();
    SetStatusMessage("No GameObject selected", true);
    ClosePopup();
}

void ComponentSearchPanel::NotifyGameObjectComponentsChanged()
{
    RefreshEntries();
}

Engine::GameObject* ComponentSearchPanel::GetTargetGameObject() const
{
    return dynamic_cast<Engine::GameObject*>(NativeReflectionAdapter::ResolveObject(m_target));
}

std::string ComponentSearchPanel::NormalizeSearchText(std::string_view p_value)
{
    std::string normalized;
    normalized.reserve(p_value.size());

    for (char c : p_value)
    {
        if (std::isspace(static_cast<unsigned char>(c)) != 0)
            continue;

        normalized.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }

    return normalized;
}

std::string ComponentSearchPanel::MakeDisplayName(const meta::Type& p_type)
{
    if (!p_type.IsValid())
        return {};

    return SplitCamelCase(GetSimpleTypeName(p_type));
}

std::string ComponentSearchPanel::GetComponentMenuPath(const meta::Type& p_type)
{
    if (!p_type.IsValid())
        return {};

    if (const auto* menu = p_type.GetMeta().GetProperty<NLS::meta::ComponentMenu>())
    {
        if (!menu->path.empty())
            return menu->path;
    }

    return MakeDisplayName(p_type);
}

bool ComponentSearchPanel::IsTypeAddableToGameObject(const meta::Type& p_type, const Engine::GameObject* p_GameObject)
{
    return GetAddabilityReason(p_type, p_GameObject).empty();
}

std::vector<meta::Type> ComponentSearchPanel::GetRequiredComponentTypes(const meta::Type& p_type)
{
    return ResolveRequiredComponentTypes(p_type);
}

std::string ComponentSearchPanel::GetAddabilityReason(const meta::Type& p_type, const Engine::GameObject* p_gameObject)
{
    if (p_gameObject == nullptr)
        return "No GameObject selected";
    if (!IsCandidateComponentType(p_type))
        return "This type cannot be added as a component";
    if (DisallowsMultiple(p_type) && p_gameObject->GetComponent(p_type, false) != nullptr)
        return "This component does not allow multiple instances";

    const auto* requirement = p_type.GetMeta().GetProperty<NLS::meta::RequireComponent>();
    if (requirement != nullptr && !requirement->typeNames.empty() && ResolveRequiredComponentTypes(p_type).empty())
        return "One or more required component types are unavailable";
    return {};
}

std::string ComponentSearchPanel::GetRemovalBlockReason(const Engine::Component* p_component)
{
    if (p_component == nullptr || p_component->gameobject() == nullptr)
        return "The component no longer belongs to a GameObject";

    const auto* owner = p_component->gameobject();
    const auto targetType = p_component->GetType();
    for (const auto& candidate : owner->GetComponents())
    {
        const auto* dependent = candidate.get();
        if (dependent == nullptr || dependent == p_component)
            continue;

        for (const auto& requiredType : ResolveRequiredComponentTypes(dependent->GetType()))
        {
            if (!targetType.IsA(requiredType))
                continue;

            const bool hasAlternateProvider = std::any_of(
                owner->GetComponents().begin(), owner->GetComponents().end(),
                [p_component, &requiredType](const auto& other)
                {
                    return other != nullptr && other.get() != p_component &&
                        ComponentMatchesRequiredType(*other, requiredType);
                });
            if (!hasAlternateProvider)
                return MakeDisplayName(dependent->GetType()) + " requires " + MakeDisplayName(requiredType);
        }
    }
    return {};
}

std::vector<ComponentSearchEntry> ComponentSearchPanel::BuildComponentEntries(
    Engine::GameObject* p_GameObject,
    std::string_view p_query,
    const std::filesystem::path& p_projectAssetsFolder,
    const NLS::Scripting::ScriptRuntime* p_scriptRuntime)
{
    std::vector<ComponentSearchEntry> entries;
    if (!p_GameObject)
        return entries;

    const std::string normalizedQuery = NormalizeSearchText(p_query);

    const auto appendEntry = [&](const meta::Type& type)
    {
        if (!IsCandidateComponentType(type))
            return;

        if (std::any_of(
                entries.begin(),
                entries.end(),
                [&type](const ComponentSearchEntry& entry)
                {
                    return entry.componentType == type;
                }))
        {
            return;
        }

        ComponentSearchEntry entry;
        entry.componentType = type;
        entry.displayName = MakeDisplayName(type);
        entry.menuPath = GetComponentMenuPath(type);
        entry.searchKey = NormalizeSearchText(entry.displayName + " " + entry.menuPath);
        entry.availabilityReason = GetAddabilityReason(type, p_GameObject);
        entry.isAddable = entry.availabilityReason.empty();

        if (!normalizedQuery.empty() && entry.searchKey.find(normalizedQuery) == std::string::npos)
            return;

        entries.push_back(std::move(entry));
    };

    // The component family comes from the reflection graph, not from a scan
    // of every reflected type followed by a predicate.
    for (const meta::Type& type : NLS_TYPEOF(Component).GetDerivedTypes(true))
        appendEntry(type);

    // ScriptComponent is the shared native type for concrete script assets.
    // Keep it out of the generic list; the entries below carry the actual
    // C#/Lua asset that should be mounted on the GameObject.
    const auto scriptType = meta::Type::GetFromName("NLS::Scripting::ScriptComponent");
    if (scriptType.IsValid())
    {
        const auto appendScriptEntry = [&](NLS::Scripting::ScriptAsset asset, std::string menuPath)
        {
            if (p_scriptRuntime)
            {
                if (const auto semanticComponent = p_scriptRuntime->IsScriptComponentAsset(asset); semanticComponent.has_value())
                    asset.isComponent = *semanticComponent;
            }
            if (!asset.isComponent)
                return;

            if (std::any_of(
                    entries.begin(),
                    entries.end(),
                    [&asset](const ComponentSearchEntry& entry)
                    {
                        if (!entry.scriptAsset.has_value())
                            return false;
                        if (asset.assetId.IsValid() && entry.scriptAsset->assetId.IsValid())
                            return entry.scriptAsset->assetId == asset.assetId;
                        return entry.scriptAsset->language == asset.language &&
                            entry.scriptAsset->sourcePath == asset.sourcePath;
                    }))
            {
                return;
            }

            ComponentSearchEntry entry;
            entry.componentType = scriptType;
            entry.scriptAsset = std::move(asset);
            entry.displayName = ScriptDisplayName(*entry.scriptAsset);
            entry.menuPath = menuPath.empty()
                ? "Scripts/" + ScriptLanguageLabel(entry.scriptAsset->language)
                : std::move(menuPath);
            entry.searchKey = NormalizeSearchText(
                entry.displayName + " " + entry.menuPath + " " + entry.scriptAsset->sourcePath);
            // Script assets are repeatable by default. A future script-side
            // DisallowMultiple declaration can feed the same metadata path as
            // native components without changing this picker contract.
            entry.isAddable = true;

            if (!normalizedQuery.empty() && entry.searchKey.find(normalizedQuery) == std::string::npos)
                return;
            entries.push_back(std::move(entry));
        };

        for (auto& asset : NLS::Editor::FindProjectScriptAssets(p_projectAssetsFolder))
            appendScriptEntry(std::move(asset), {});

        // Built-in scripts use the same concrete ScriptComponent entry as
        // project scripts.  Their descriptor owns a stable AssetId and source
        // payload, so selecting one is indistinguishable from selecting an
        // imported project asset for mounting and serialization.
        for (const auto& descriptor : NLS::Editor::BuiltInScriptRegistry::GetAll())
            appendScriptEntry(descriptor.asset, descriptor.menuPath);
    }

    std::sort(
        entries.begin(),
        entries.end(),
        [](const ComponentSearchEntry& p_left, const ComponentSearchEntry& p_right)
        {
            if (p_left.displayName != p_right.displayName)
                return p_left.displayName < p_right.displayName;
            return p_left.menuPath < p_right.menuPath;
        });

    return entries;
}

std::vector<ComponentCategoryNode> ComponentSearchPanel::BuildCategoryTree(const std::vector<ComponentSearchEntry>& p_entries)
{
    ComponentCategoryNode root;
    for (const ComponentSearchEntry& entry : p_entries)
    {
        auto tokens = SplitMenuPath(entry.menuPath);
        if (tokens.empty())
            tokens = {entry.displayName};

        if (tokens.size() == 1)
        {
            ComponentCategoryNode* rootEntry = FindOrCreateChild(root, tokens.front());
            rootEntry->entries.push_back(entry);
            continue;
        }

        ComponentCategoryNode* current = &root;
        for (size_t index = 0; index + 1 < tokens.size(); ++index)
            current = FindOrCreateChild(*current, tokens[index]);

        current->entries.push_back(entry);
    }

    SortCategoryTree(root.children);
    return root.children;
}

ComponentPickerViewMode ComponentSearchPanel::GetViewModeForQuery(std::string_view p_query)
{
    return NormalizeSearchText(p_query).empty()
        ? ComponentPickerViewMode::Categories
        : ComponentPickerViewMode::SearchResults;
}

bool ComponentSearchPanel::TryAddComponentFromEntry(Engine::GameObject* p_GameObject, const ComponentSearchEntry& p_entry)
{
    if (!p_GameObject || !p_entry.componentType.IsValid() || !p_entry.isAddable)
        return false;

    if (p_entry.scriptAsset.has_value())
    {
        if (!p_entry.scriptAsset->isComponent || !p_entry.scriptAsset->assetId.IsValid())
            return false;

        auto* component = p_GameObject->AddComponent(p_entry.componentType);
        auto* script = component ? dynamic_cast<ScriptComponent*>(component) : nullptr;
        if (!script)
        {
            if (component)
                p_GameObject->RemoveComponent(component);
            return false;
        }
        script->SetScriptAsset(*p_entry.scriptAsset);
        return true;
    }

    if (!IsTypeAddableToGameObject(p_entry.componentType, p_GameObject))
        return false;

    std::vector<meta::Type> visiting;
    if (!EnsureRequiredComponents(*p_GameObject, p_entry.componentType, visiting))
        return false;

    return p_GameObject->AddComponent(p_entry.componentType) != nullptr;
}

bool ComponentSearchPanel::TryCommitEntry(const ComponentSearchEntry& p_entry)
{
    bool added = false;
    std::string failureReason;
    auto* object = GetTargetGameObject();
    if (object != nullptr && p_entry.isAddable &&
        NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
    {
        const auto owner = NLS::Editor::InspectorTargetHandle::FromObject(
            *object,
            NLS::Editor::InspectorTargetKind::GameObject);
        auto info = NLS::Editor::BuildInspectorUndoCommandInfo(
            "Add " + p_entry.displayName,
            {owner},
            NLS::Editor::PropertyPath("GameObject.components"));
        const auto before = NLS::Editor::CaptureComponentStructure(*object);
        info.estimatedBytes = sizeof(NLS::Editor::ComponentStructureSnapshot) +
            before.components.size() * sizeof(NLS::Editor::ComponentSnapshot);

        NLS::Editor::ComponentStructureEditOperation operation;
        operation.kind = NLS::Editor::ComponentStructureEditKind::Add;
        operation.componentTypeName = p_entry.componentType.GetName();
        operation.scriptAsset = p_entry.scriptAsset;
        const auto ownerTarget = NLS::Editor::CaptureComponentStructureOwner(
            *object,
            info);
        if (!ownerTarget.has_value())
        {
            failureReason = "The component owner no longer has a valid Scene or Prefab Stage Undo scope.";
        }
        else
        {
            const auto result = NLS::Editor::ExecuteComponentStructureEdit(
                NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>(),
                std::move(info),
                *ownerTarget,
                before,
                std::move(operation));
            added = result.Succeeded();
            failureReason = result.message;
        }
    }

    if (added)
    {
        SetStatusMessage("Added " + p_entry.displayName, false);
        RefreshEntries();
        ComponentAddedEvent.Invoke();
        ClosePopup();
        return true;
    }

    SetStatusMessage(
        p_entry.isAddable ? (failureReason.empty() ? ("Failed to add " + p_entry.displayName) : failureReason)
                           : (p_entry.availabilityReason.empty() ? "Component is not available" : p_entry.availabilityReason),
        true);
    RefreshEntries();
    return false;
}

std::unique_ptr<UI::UIElement> ComponentSearchPanel::BuildContent(float width, float height)
{
    if (!m_open || !GetTargetGameObject()) return {};
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "component-picker");
    auto place = [](UI::UIElement& element, float x, float y, float w, float h) {
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.offsetMin = {x, y};
        layout.size = {(std::max)(0.0f, w), (std::max)(0.0f, h)};
        layout.clipChildren = true;
        element.SetLayout(layout);
    };
    place(*root, 0, 0, width, height);
    ApplyPanelSurface(*root);
    auto search = std::make_unique<UI::TextField>("component-query");
    UI::TextFieldOptions options;
    options.commitMode = UI::ETextFieldCommitMode::Continuous;
    options.placeholder = "Search components";
    search->Synchronize(m_query, options);
    place(*search, 4, 4, width - 68, 25);
    search->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
        m_query = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
        RefreshEntries();
    });
    root->AddChild(std::move(search));
    auto close = std::make_unique<UI::Button>("component-picker-close");
    close->SetText("Back");
    close->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&) { ClosePopup(); });
    place(*close, width - 60, 4, 56, 25);
    root->AddChild(std::move(close));
    float top = 33;
    if (!m_statusMessage.empty())
    {
        auto label = std::make_unique<UI::Label>("component-message");
        label->SetText(m_statusMessage);
        auto style = label->GetStyle();
        if (m_statusIsError) style.color = {1.0f, 0.58f, 0.54f, 1.0f};
        label->SetStyle(style);
        place(*label, 4, top, width - 8, 25);
        root->AddChild(std::move(label));
        top += 28;
    }
    auto list = std::make_unique<UI::ScrollView>("component-entries/" + m_query);
    UI::ScrollViewOptions scroll;
    scroll.region.size = {width, (std::max)(1.0f, height - top)};
    scroll.region.offset = {0, top};
    scroll.region.border = false;
    list->Synchronize(scroll);
    float y = 4;
    if (!NormalizeSearchText(m_query).empty())
    {
        // A query shows flat results.
        for (const auto& entry : m_entries)
        {
            auto button = std::make_unique<UI::Button>(entry.searchKey);
            button->SetText(entry.menuPath.empty() ? entry.displayName : entry.menuPath + " / " + entry.displayName);
            button->SetEnabled(entry.isAddable);
            ApplyPanelControl(*button);
            if (entry.isAddable)
                button->AddEventListener(UI::UIEventType::Click, [this, entry](UI::UIEvent&) { TryCommitEntry(entry); });
            place(*button, 4, y, width - 8, 24);
            list->AddChild(std::move(button));
            y += 26;
        }
    }
    else
    {
        // Without a query the picker is a category list: a muted group header followed by its
        // components, indented once per nesting level.
        std::function<void(const ComponentCategoryNode&, unsigned)> appendCategory =
            [&](const ComponentCategoryNode& category, const unsigned depth)
        {
            const float indent = 8.0f + static_cast<float>((std::min)(depth, 4u)) * 12.0f;
            if (!category.label.empty())
            {
                auto header = std::make_unique<UI::Label>("component-category/" + category.fullPath);
                header->SetText(category.label);
                header->AddClass("editor-property-label");
                header->SetInteractive(false);
                place(*header, indent, y, (std::max)(0.0f, width - indent - 8.0f), 18);
                list->AddChild(std::move(header));
                y += 20;
            }
            for (const auto& entry : category.entries)
            {
                auto button = std::make_unique<UI::Button>(entry.searchKey);
                button->SetText(entry.displayName);
                button->SetEnabled(entry.isAddable);
                button->AddClass("editor-inspector-foldout-button");
                if (entry.isAddable)
                    button->AddEventListener(UI::UIEventType::Click, [this, entry](UI::UIEvent&) { TryCommitEntry(entry); });
                place(*button, indent, y, (std::max)(0.0f, width - indent - 8.0f), 20);
                list->AddChild(std::move(button));
                y += 22;
            }
            for (const auto& child : category.children)
                appendCategory(child, depth + 1u);
        };
        for (const auto& category : m_categories)
            appendCategory(category, 0u);
    }
    list->SetContentExtent({width, y});
    root->AddChild(std::move(list));
    return root;
}

void ComponentSearchPanel::SetStatusMessage(std::string p_message, bool p_isError)
{
    m_statusMessage = std::move(p_message);
    m_statusIsError = p_isError;
}
} // namespace NLS::Editor
