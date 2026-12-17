#include "Scripting/EditorScriptGuiFrame.h"
#include "Inspector/InspectorTypes.h"
#include "Scripting/EditorScriptHost.h"
#include "Assets/SerializedFile.h"

#include <algorithm>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

#include <Debug/Logger.h>
#include <Reflection/TypeConfig.h>

#include <Core/ServiceLocator.h>

#include "Core/EditorActions.h"
#include "Core/PanelsManager.h"
#include "Inspector/InspectorRegistry.h"
#include "Inspector/ScriptedComponentEditor.h"
#include "Panels/EditorTopBar.h"
#include "Scripting/EditorScriptWindowService.h"
#include "Shortcuts/EditorCommandInvocation.h"

namespace NLS::Editor
{
namespace
{
constexpr const char* kScriptEditorIdentifierPrefix = "script:";

template <typename T>
uint32_t CopyUtf8(const T& value, char* output, uint32_t capacity)
{
    const auto size = static_cast<uint32_t>(value.size());
    if (output != nullptr && capacity > 0u)
    {
        const auto copy = std::min(size, capacity - 1u);
        std::memcpy(output, value.data(), copy);
        output[copy] = '\0';
    }
    return size + 1u;
}

std::string_view SafeString(const char* value)
{
    return value != nullptr ? std::string_view(value) : std::string_view();
}

// --- Host table entry points.  Each one validates the handle before touching
// the target so a stale managed handle after a domain reload cannot crash the
// editor.

IEditorScriptTarget* TargetFor(EditorScriptHandle handle)
{
    return EditorScriptHost::Get().ResolveTarget(handle);
}

uint8_t HostRegisterComponentEditor(
    const char* editorTypeName,
    const char* targetTypeName,
    uint8_t editorForChildClasses,
    uint8_t supportsMultiObject,
    int32_t priority)
{
    EditorScriptDescriptor descriptor;
    descriptor.editorTypeName = std::string(SafeString(editorTypeName));
    descriptor.targetTypeName = std::string(SafeString(targetTypeName));
    descriptor.editorForChildClasses = editorForChildClasses != 0u;
    descriptor.supportsMultiObject = supportsMultiObject != 0u;
    descriptor.priority = priority;

    std::string error;
    if (!EditorScriptHost::Get().RegisterComponentEditor(descriptor, error))
    {
        EditorScriptHost::Get().LogError(std::move(error));
        return 0u;
    }
    return 1u;
}

uint8_t HostRegisterMenuItem(const char* menuPath, const char* editorTypeName)
{
    EditorScriptMenuItem item;
    item.menuPath = std::string(SafeString(menuPath));
    item.editorTypeName = std::string(SafeString(editorTypeName));

    std::string error;
    if (!EditorScriptHost::Get().RegisterMenuItem(item, error))
    {
        EditorScriptHost::Get().LogError(std::move(error));
        return 0u;
    }
    return 1u;
}

uint8_t HostRegisterMenuCommand(const char* path, const char* owner, const char* id)
{
    EditorScriptMenuItem item{std::string(SafeString(path)), std::string(SafeString(owner)), std::string(SafeString(id))};
    if (item.commandId.empty()) return 0;
    std::string error;
    if (EditorScriptHost::Get().RegisterMenuItem(item, error)) return 1;
    EditorScriptHost::Get().LogError(std::move(error));
    return 0;
}

uint8_t HostRegisterStaticPreviewProvider(const char* providerTypeName, const char* extensionsCsv)
{
    EditorScriptStaticPreviewProvider provider;
    provider.providerTypeName = std::string(SafeString(providerTypeName));
    std::string_view csv = SafeString(extensionsCsv);
    while (!csv.empty())
    {
        const auto comma = csv.find(',');
        const auto token = csv.substr(0u, comma);
        if (token.starts_with("type:"))
            provider.artifactTypes.push_back(NLS::Core::ArtifactTypeFromName(std::string(token.substr(5u))));
        else if (!token.empty())
            provider.extensions.emplace_back(token);
        if (comma == std::string_view::npos)
            break;
        csv = csv.substr(comma + 1u);
    }
    std::string error;
    if (!EditorScriptHost::Get().RegisterStaticPreviewProvider(provider, error))
    {
        EditorScriptHost::Get().LogError(std::move(error));
        return 0u;
    }
    return 1u;
}

void HostClearRegistrations()
{
    EditorScriptHost::Get().ClearRegistrations();
}

uint8_t HostIsHandleValid(EditorScriptHandle handle)
{
    return EditorScriptHost::Get().ResolveTarget(handle) != nullptr ? 1u : 0u;
}

uint32_t HostGetTargetCount(EditorScriptHandle handle)
{
    const auto* target = TargetFor(handle);
    const auto* targets = target != nullptr ? target->GetScriptTargets() : nullptr;
    return targets != nullptr ? static_cast<uint32_t>(targets->targets.size()) : 0u;
}

uint32_t HostGetTargetDisplayName(EditorScriptHandle handle, uint32_t index, char* output, uint32_t capacity)
{
    const auto* target = TargetFor(handle);
    const auto* targets = target != nullptr ? target->GetScriptTargets() : nullptr;
    if (targets == nullptr || index >= targets->targets.size())
        return CopyUtf8(std::string_view(), output, capacity);

    const auto& entry = targets->targets[index];
    const auto& text = !entry.resourcePath.empty() ? entry.resourcePath : entry.typeName;
    return CopyUtf8(text, output, capacity);
}

uint32_t HostGetSearchText(EditorScriptHandle handle, char* output, uint32_t capacity)
{
    const auto* target = TargetFor(handle);
    return CopyUtf8(target != nullptr ? target->GetScriptSearchText() : std::string_view(), output, capacity);
}

int32_t HostGetTargetInstanceId(EditorScriptHandle handle, uint32_t index)
{
    const auto* target = TargetFor(handle);
    const auto* targets = target != nullptr ? target->GetScriptTargets() : nullptr;
    if (targets == nullptr || index >= targets->targets.size())
        return 0;
    return static_cast<int32_t>(targets->targets[index].instanceId);
}

uint8_t HostIsMultiObject(EditorScriptHandle handle)
{
    const auto* target = TargetFor(handle);
    const auto* targets = target != nullptr ? target->GetScriptTargets() : nullptr;
    return targets != nullptr && targets->targets.size() > 1u ? 1u : 0u;
}

void HostReportError(EditorScriptHandle handle, const char* message)
{
    auto* target = TargetFor(handle);
    if (target != nullptr)
        target->ReportScriptError(SafeString(message));
    EditorScriptHost::Get().LogError(std::string(SafeString(message)));
}

uint8_t HostPropertyField(
    EditorScriptHandle handle,
    const char* propertyPath,
    const char* label,
    const char* tooltip,
    uint8_t includeChildren)
{
    auto* target = TargetFor(handle);
    if (target == nullptr || !target->IsInspectorTarget())
        return 0u;
    return target->ScriptPropertyField(
        SafeString(propertyPath),
        std::string(SafeString(label)),
        std::string(SafeString(tooltip)),
        includeChildren != 0u) ? 1u : 0u;
}

uint8_t HostDrawDefaultInspector(EditorScriptHandle handle)
{
    auto* target = TargetFor(handle);
    if (target == nullptr || !target->IsInspectorTarget())
        return 0u;
    return target->ScriptDrawDefaultInspector() ? 1u : 0u;
}

void HostLabel(EditorScriptHandle handle, const char* text, const char*)
{
    if (auto* frame = EditorScriptGuiFrame::For(handle)) frame->Label(std::string(SafeString(text)));
}

void HostSpace(EditorScriptHandle handle, float pixels)
{
    if (auto* frame = EditorScriptGuiFrame::For(handle)) frame->Space(pixels);
}

template<class T>
uint8_t ReadGuiField(EditorScriptHandle handle, const char* label, T value, T* output, InspectorPropertyKind kind,
    std::optional<float> minimum = {}, std::optional<float> maximum = {})
{
    auto* frame = EditorScriptGuiFrame::For(handle);
    if (!frame) return 0;
    const auto changed = frame->Field(std::string(SafeString(label)), meta::Variant(value), static_cast<uint8_t>(kind), minimum, maximum);
    if (!changed.IsValid()) return 0;
    if (output) *output = changed.GetValue<T>();
    return 1;
}

uint8_t HostToggle(EditorScriptHandle handle, const char* label, uint8_t value, uint8_t* output)
{
    bool toggled = false;
    const auto changed = ReadGuiField(handle, label, value != 0, &toggled, InspectorPropertyKind::Boolean);
    if (changed && output) *output = toggled ? 1u : 0u;
    return changed;
}

uint8_t HostIntField(EditorScriptHandle handle, const char* label, int32_t value, int32_t* output)
{
    return ReadGuiField(handle, label, value, output, InspectorPropertyKind::SignedInteger32);
}

uint8_t HostFloatField(EditorScriptHandle handle, const char* label, float value, float* output)
{
    return ReadGuiField(handle, label, value, output, InspectorPropertyKind::Float);
}

uint8_t HostSlider(EditorScriptHandle handle, const char* label, float value, float minimum, float maximum, float* output)
{
    return ReadGuiField(handle, label, value, output, InspectorPropertyKind::Float, minimum, maximum);
}

uint8_t HostTextField(EditorScriptHandle handle, const char* label, const char* value, char* output, uint32_t capacity)
{
    if (!output || !capacity) return 0;
    std::string current(SafeString(value));
    auto next = current;
    const auto changed = ReadGuiField(handle, label, current, &next, InspectorPropertyKind::String);
    size_t count = (std::min)(next.size(), static_cast<size_t>(capacity) - 1);
    while (count && count < next.size() && (static_cast<unsigned char>(next[count]) & 0xc0u) == 0x80u) --count;
    std::memcpy(output, next.data(), count);
    output[count] = '\0';
    return changed;
}

uint8_t HostButton(EditorScriptHandle handle, const char* label, const char*, uint8_t enabled)
{
    auto* frame = EditorScriptGuiFrame::For(handle);
    return frame && frame->Button(std::string(SafeString(label)), enabled != 0u) ? 1u : 0u;
}

void HostHelpBox(EditorScriptHandle handle, const char* text, int32_t kind)
{
    if (auto* frame = EditorScriptGuiFrame::For(handle))
    {
        const auto color = kind == static_cast<int32_t>(EditorScriptMessageKind::Error) ? Maths::Color{0.90f, 0.38f, 0.34f, 1} :
            kind == static_cast<int32_t>(EditorScriptMessageKind::Warning) ? Maths::Color{0.95f, 0.72f, 0.28f, 1} : Maths::Color{0.60f, 0.75f, 0.90f, 1};
        frame->Label(std::string(SafeString(text)), color);
    }
}

void HostBeginHorizontal(EditorScriptHandle handle)
{
    if (auto* frame = EditorScriptGuiFrame::For(handle)) frame->BeginGroup(true);
}

void HostEndHorizontal(EditorScriptHandle handle)
{
    if (auto* frame = EditorScriptGuiFrame::For(handle)) frame->EndGroup();
}

void HostBeginVertical(EditorScriptHandle handle)
{
    if (auto* frame = EditorScriptGuiFrame::For(handle)) frame->BeginGroup(false);
}

void HostEndVertical(EditorScriptHandle handle)
{
    if (auto* frame = EditorScriptGuiFrame::For(handle)) frame->EndGroup();
}

void HostOpenWindow(const char* editorTypeName)
{
    if (NLS::Core::ServiceLocator::Contains<EditorActions>())
        EDITOR_EXEC(DelayAction([name = std::string(SafeString(editorTypeName))] { EditorScriptHost::Get().OpenScriptWindow(name); }));
}

void HostCloseWindow(const char* editorTypeName)
{
    if (NLS::Core::ServiceLocator::Contains<EditorActions>())
        EDITOR_EXEC(DelayAction([name = std::string(SafeString(editorTypeName))] { EditorScriptHost::Get().CloseScriptWindow(name); }));
}

const EditorScriptHostApiTable& BuildHostApiTable()
{
    static const EditorScriptHostApiTable table = []
    {
        EditorScriptHostApiTable value;
        value.header.size = sizeof(EditorScriptHostApiTable);
        value.header.abiVersion = 1u;
        value.header.schemaHash = 0u;
        value.registerComponentEditor = &HostRegisterComponentEditor;
        value.registerMenuItem = &HostRegisterMenuItem;
        value.clearRegistrations = &HostClearRegistrations;
        value.isHandleValid = &HostIsHandleValid;
        value.getTargetCount = &HostGetTargetCount;
        value.getTargetDisplayName = &HostGetTargetDisplayName;
        value.getTargetInstanceId = &HostGetTargetInstanceId;
        value.getSearchText = &HostGetSearchText;
        value.isMultiObject = &HostIsMultiObject;
        value.reportError = &HostReportError;
        value.propertyField = &HostPropertyField;
        value.drawDefaultInspector = &HostDrawDefaultInspector;
        value.label = &HostLabel;
        value.space = &HostSpace;
        value.toggle = &HostToggle;
        value.intField = &HostIntField;
        value.floatField = &HostFloatField;
        value.slider = &HostSlider;
        value.textField = &HostTextField;
        value.button = &HostButton;
        value.helpBox = &HostHelpBox;
        value.beginHorizontal = &HostBeginHorizontal;
        value.endHorizontal = &HostEndHorizontal;
        value.beginVertical = &HostBeginVertical;
        value.endVertical = &HostEndVertical;
        value.openWindow = &HostOpenWindow;
        value.closeWindow = &HostCloseWindow;
        value.registerMenuCommand = &HostRegisterMenuCommand;
        value.registerStaticPreviewProvider = &HostRegisterStaticPreviewProvider;
        return value;
    }();
    return table;
}
} // namespace

const EditorScriptHostApiTable& GetEditorScriptHostApiTable()
{
    return BuildHostApiTable();
}

EditorScriptHost& EditorScriptHost::Get()
{
    static EditorScriptHost host;
    return host;
}

void EditorScriptHost::ClearRegistrations()
{
    if (NLS::Core::ServiceLocator::Contains<EditorShortcutService>())
    {
        auto& registry = NLS::Core::ServiceLocator::Get<EditorShortcutService>().GetRegistry();
        for (const auto& id : m_registeredMenuCommands) registry.UnregisterCommand(id);
    }
    if (NLS::Core::ServiceLocator::Contains<EditorActions>())
    {
        auto& panels = NLS::Core::ServiceLocator::Get<EditorActions>().GetPanelsManager();
        if (panels.HasPanel("Editor Top Bar"))
            for (const auto& item : m_menuItems) panels.GetPanelAs<EditorTopBar>("Editor Top Bar").UnregisterCommand(item.menuPath);
    }
    m_registeredMenuCommands.clear();
    m_descriptors.clear();
    m_menuItems.clear();
    m_staticPreviewProviders.clear();
}

bool EditorScriptHost::RegisterComponentEditor(const EditorScriptDescriptor& descriptor, std::string& error)
{
    if (descriptor.editorTypeName.empty() || descriptor.targetTypeName.empty())
    {
        error = "A scripted component editor descriptor must name both the editor and its target type.";
        return false;
    }

    const auto duplicate = std::find_if(m_descriptors.begin(), m_descriptors.end(), [&](const auto& existing)
    {
        return existing.targetTypeName == descriptor.targetTypeName &&
            existing.editorTypeName == descriptor.editorTypeName;
    });
    if (duplicate != m_descriptors.end())
    {
        error = "Duplicate scripted component editor for target '" + descriptor.targetTypeName + "'.";
        return false;
    }

    m_descriptors.push_back(descriptor);
    return true;
}

bool EditorScriptHost::RegisterMenuItem(const EditorScriptMenuItem& item, std::string& error)
{
    if (!item.commandId.empty() && !item.commandId.starts_with("script:"))
    { error = "Script CommandIds must use the script: namespace."; return false; }
    if (item.menuPath.empty())
    {
        error = "A scripted editor menu item must declare a menu path.";
        return false;
    }

    const auto duplicate = std::find_if(m_menuItems.begin(), m_menuItems.end(), [&](const auto& existing)
    {
        return existing.menuPath == item.menuPath || (!item.commandId.empty() && existing.commandId == item.commandId);
    });
    if (duplicate != m_menuItems.end())
    {
        error = "Duplicate scripted editor menu path '" + item.menuPath + "'.";
        return false;
    }

    m_menuItems.push_back(item);
    return true;
}

bool EditorScriptHost::RegisterStaticPreviewProvider(
    const EditorScriptStaticPreviewProvider& provider,
    std::string& error)
{
    if (provider.providerTypeName.empty() || (provider.extensions.empty() && provider.artifactTypes.empty()))
    {
        error = "A static preview provider needs a name and an extension or artifact type.";
        return false;
    }

    const auto duplicate = std::find_if(
        m_staticPreviewProviders.begin(),
        m_staticPreviewProviders.end(),
        [&](const EditorScriptStaticPreviewProvider& existing) {
            return existing.providerTypeName == provider.providerTypeName;
        });
    if (duplicate != m_staticPreviewProviders.end())
    {
        error = "Duplicate static preview provider '" + provider.providerTypeName + "'.";
        return false;
    }

    EditorScriptStaticPreviewProvider normalized;
    normalized.providerTypeName = provider.providerTypeName;
    for (const auto type : provider.artifactTypes)
    {
        if (type <= NLS::Core::ArtifactType::Unknown || type >= NLS::Core::ArtifactType::Count)
        {
            error = "Unknown static preview artifact type for '" + provider.providerTypeName + "'.";
            return false;
        }
        if (FindStaticPreviewProvider({}, type) != nullptr)
        {
            error = std::string("Duplicate static preview provider for ") + NLS::Core::ArtifactTypeName(type);
            return false;
        }
        if (std::find(normalized.artifactTypes.begin(), normalized.artifactTypes.end(), type) == normalized.artifactTypes.end())
            normalized.artifactTypes.push_back(type);
    }
    for (const auto& extension : provider.extensions)
    {
        std::string value = extension;
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
            return static_cast<char>(std::tolower(character));
        });
        if (value.empty() || value.front() != '.')
            value.insert(value.begin(), '.');
        if (std::find(normalized.extensions.begin(), normalized.extensions.end(), value) ==
            normalized.extensions.end())
            normalized.extensions.push_back(std::move(value));
    }
    m_staticPreviewProviders.push_back(std::move(normalized));
    return true;
}

const EditorScriptStaticPreviewProvider* EditorScriptHost::FindStaticPreviewProvider(
    const std::string_view sourcePath, const NLS::Core::ArtifactType artifactType) const
{
    if (m_staticPreviewProviders.empty())
        return nullptr;
    if (artifactType != NLS::Core::ArtifactType::Unknown)
    {
        for (const auto& provider : m_staticPreviewProviders)
        {
            if (std::find(provider.artifactTypes.begin(), provider.artifactTypes.end(), artifactType) != provider.artifactTypes.end())
                return &provider;
        }
    }
    if (sourcePath.empty())
        return nullptr;
    const auto dot = sourcePath.find_last_of('.');
    std::string normalized(sourcePath.substr(dot == std::string_view::npos ? 0u : dot));
    std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    if (normalized.empty() || normalized.front() != '.')
        normalized.insert(normalized.begin(), '.');
    for (const auto& provider : m_staticPreviewProviders)
    {
        if (std::find(provider.extensions.begin(), provider.extensions.end(), normalized) !=
            provider.extensions.end())
            return &provider;
    }
    return nullptr;
}

void EditorScriptHost::ApplyMenuCommandRegistrations()
{
    if (!NLS::Core::ServiceLocator::Contains<EditorShortcutService>()) return;
    auto& service = NLS::Core::ServiceLocator::Get<EditorShortcutService>();
    for (const auto& item : m_menuItems)
    {
        if (item.commandId.empty() || std::find(m_registeredMenuCommands.begin(), m_registeredMenuCommands.end(), item.commandId) != m_registeredMenuCommands.end()) continue;
        if (service.GetRegistry().FindCommand(item.commandId)) { LogError("Script CommandId is already registered: " + item.commandId); continue; }
        ShortcutCommand command; command.id = item.commandId; command.displayName = item.menuPath; command.category = "Scripts";
        command.availability = [this] { return GetManagedApi() && GetManagedApi()->invokeMenuItem; };
        command.invoke = [this, id = item.commandId](const InvocationContext&)
        {
            const auto item = std::find_if(m_menuItems.begin(), m_menuItems.end(), [&](const auto& value) { return value.commandId == id; });
            const auto* api = GetManagedApi();
            if (item == m_menuItems.end() || !api || !api->invokeMenuItem) return CommandResult::TargetExpired;
            const auto path = item->menuPath;
            return api->invokeMenuItem(path.c_str()) ? CommandResult::Completed : CommandResult::Failed;
        };
        service.RegisterCommand(std::move(command)); m_registeredMenuCommands.push_back(item.commandId);
    }
}

void EditorScriptHost::ApplyComponentEditorRegistrations()
{
    auto& registry = InspectorRegistry::Get();
    registry.UnregisterComponentEditorsByIdentifierPrefix(kScriptEditorIdentifierPrefix);
    ++m_registrationGeneration;

    int32_t fieldCount = 0;
    for (const auto& descriptor : m_descriptors)
    {
        const auto inspectedType = meta::ResolveTypeByName(descriptor.targetTypeName.c_str(), false);
        // A reflected engine component registers against its reflection type. A
        // C#/Lua Behaviour has no distinct reflection type - every script
        // component shares ScriptComponent - so it registers against the
        // script's own type name and is resolved through
        // ResolveScriptComponentEditor.
        const bool isScriptTarget = !inspectedType.IsValid();
        if (isScriptTarget && descriptor.targetTypeName.empty())
        {
            LogError("Scripted editor '" + descriptor.editorTypeName + "' targets an empty type name.");
            continue;
        }

        const auto editorTypeName = descriptor.editorTypeName;
        const auto targetTypeName = descriptor.targetTypeName;
        const auto scriptComponentType = meta::ResolveTypeByName("NLS::Scripting::ScriptComponent", false);
        if (isScriptTarget && !scriptComponentType.IsValid())
        {
            LogError("Scripted editor '" + descriptor.editorTypeName +
                "' targets script component '" + targetTypeName +
                "' but the ScriptComponent reflection type is unavailable.");
            continue;
        }

        ComponentEditorRegistration registration;
        registration.inspectedType = isScriptTarget ? scriptComponentType : inspectedType;
        registration.identifier = std::string(kScriptEditorIdentifierPrefix) +
            std::to_string(m_registrationGeneration) + ":" + editorTypeName;
        registration.editorForChildClasses = !isScriptTarget && descriptor.editorForChildClasses;
        registration.isFallback = false;
        registration.supportsMultiObject = descriptor.supportsMultiObject;
        registration.priority = descriptor.priority;
        registration.scriptTypeName = isScriptTarget ? targetTypeName : std::string {};
        registration.create = [editorTypeName, targetTypeName]
        {
            return std::make_unique<ScriptedComponentEditor>(editorTypeName, targetTypeName);
        };
        registry.RegisterComponentEditor(std::move(registration));
        ++fieldCount;
    }

    if (fieldCount > 0)
    {
        NLS::Debug::Logger::Log(
            "[Editor Scripts] Registered " + std::to_string(fieldCount) + " scripted component editor(s).",
            NLS::Debug::ELogLevel::LOG_INFO,
            NLS::Debug::ELogMode::CONSOLE);
    }
}

EditorScriptHandle EditorScriptHost::RegisterTarget(IEditorScriptTarget& target)
{
    uint32_t slot = 0;
    if (!m_freeSlots.empty())
    {
        slot = m_freeSlots.back();
        m_freeSlots.pop_back();
    }
    else
    {
        m_slots.push_back({});
        slot = static_cast<uint32_t>(m_slots.size() - 1u);
    }

    auto& entry = m_slots[slot];
    entry.target = &target;
    entry.alive = true;
    entry.generation = static_cast<uint16_t>(entry.generation + 1u);
    if (entry.generation == 0u)
        entry.generation = 1u;

    return (static_cast<uint64_t>(entry.generation) << 32u) | static_cast<uint64_t>(slot + 1u);
}

void EditorScriptHost::UnregisterTarget(EditorScriptHandle handle)
{
    const auto slot = static_cast<uint32_t>(handle & 0xFFFFFFFFu);
    const auto generation = static_cast<uint16_t>(handle >> 32u);
    if (slot == 0u || slot > m_slots.size())
        return;

    auto& entry = m_slots[slot - 1u];
    if (!entry.alive || entry.generation != generation)
        return;

    entry.target = nullptr;
    entry.alive = false;
    m_freeSlots.push_back(slot - 1u);
}

IEditorScriptTarget* EditorScriptHost::ResolveTarget(EditorScriptHandle handle) const
{
    const auto slot = static_cast<uint32_t>(handle & 0xFFFFFFFFu);
    const auto generation = static_cast<uint16_t>(handle >> 32u);
    if (slot == 0u || slot > m_slots.size())
        return nullptr;

    const auto& entry = m_slots[slot - 1u];
    if (!entry.alive || entry.generation != generation)
        return nullptr;
    return entry.target;
}

bool EditorScriptHost::IsHandleValid(EditorScriptHandle handle) const
{
    return ResolveTarget(handle) != nullptr;
}

void EditorScriptHost::SetManagedApi(const ManagedEditorScriptApiTable* api)
{
    m_managed = api;
}

void EditorScriptHost::ResetManagedApi()
{
    m_managed = nullptr;
    ClearRegistrations();
}

void EditorScriptHost::RescanManagedRegistrations()
{
    if (m_managed == nullptr || m_managed->scan == nullptr)
        return;

    ClearErrors();
    ClearRegistrations();
    try
    {
        m_managed->scan();
    }
    catch (const std::exception& exception)
    {
        LogError(std::string("Scripted editor scan failed: ") + exception.what());
        return;
    }
    catch (...)
    {
        LogError("Scripted editor scan failed with an unknown exception.");
        return;
    }

    // Registration and refresh are independent steps: a failure in one must not
    // leave the other half-applied, and none of them may escape into editor
    // startup or a frame.
    try
    {
        ApplyComponentEditorRegistrations();
    }
    catch (const std::exception& exception)
    {
        LogError(std::string("Scripted editor registration failed: ") + exception.what());
    }
    catch (...)
    {
        LogError("Scripted editor registration failed with an unknown exception.");
    }

    // The reloaded domain owns new instances, so drop the managed objects the
    // previous domain created and let the native adapters rebuild them. Native
    // handles are slot+generation values, so a stale handle left behind by an
    // editor that is still alive resolves to null instead of dereferencing.
    try
    {
        if (m_managed != nullptr)
            EditorScriptWindowService::Get().ReleaseManagedInstances();
        // A reload can add or remove menu paths; publish any new entries.
        InstallScriptMenuEntries();
    }
    catch (const std::exception& exception)
    {
        LogError(std::string("Scripted editor window/menu refresh failed: ") + exception.what());
    }
    catch (...)
    {
        LogError("Scripted editor window/menu refresh failed with an unknown exception.");
    }
}

void EditorScriptHost::OpenScriptWindow(std::string_view editorTypeName)
{
    EditorScriptWindowService::Get().OpenWindow(editorTypeName);
}

void EditorScriptHost::CloseScriptWindow(std::string_view editorTypeName)
{
    EditorScriptWindowService::Get().CloseWindow(editorTypeName);
}

void EditorScriptHost::LogError(std::string message)
{
    if (message.empty())
        return;
    if (std::find(m_errors.begin(), m_errors.end(), message) != m_errors.end())
        return;
    m_errors.push_back(message);
    NLS::Debug::Logger::Log(
        "[Editor Scripts] " + message,
        NLS::Debug::ELogLevel::LOG_ERROR,
        NLS::Debug::ELogMode::CONSOLE);
}

void InstallScriptMenuEntries()
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
        return;

    auto& manager = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorActions>().GetPanelsManager();
    // The top bar only exists once Editor construction has created the panels.
    if (!manager.HasPanel("Editor Top Bar"))
        return;

    auto& topBar = manager.GetPanelAs<NLS::Editor::EditorTopBar>("Editor Top Bar");
    EditorScriptHost::Get().ApplyMenuCommandRegistrations();
    for (const auto& item : EditorScriptHost::Get().GetMenuItems())
    {
        const auto editorTypeName = item.editorTypeName;
        const auto menuPath = item.menuPath;
        const auto commandId = item.commandId;
        try
        {
            const auto registered = topBar.RegisterCommand(menuPath, [editorTypeName, menuPath, commandId]
            {
                if (!commandId.empty()) { InvokeEditorCommand(commandId, CommandSource::Menu); return; }
                auto& host = EditorScriptHost::Get();
                const auto* api = host.GetManagedApi();
                if (api != nullptr && api->invokeMenuItem != nullptr)
                {
                    api->invokeMenuItem(menuPath.c_str());
                    return;
                }
                // Without a live managed side the only meaningful action left is
                // to show the window shell so the user sees why it is empty.
                host.OpenScriptWindow(editorTypeName);
            });
            if (!registered)
                continue;
        }
        catch (const std::exception& exception)
        {
            EditorScriptHost::Get().LogError(
                "Scripted editor menu '" + menuPath + "' could not be registered: " + exception.what());
        }
        catch (...)
        {
            EditorScriptHost::Get().LogError(
                "Scripted editor menu '" + menuPath + "' could not be registered: unknown exception.");
        }
    }
}
} // namespace NLS::Editor
