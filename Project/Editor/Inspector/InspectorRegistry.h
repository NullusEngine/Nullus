#pragma once

#include <functional>
#include <unordered_map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Inspector/ComponentEditor.h"
#include "Inspector/InspectorTypes.h"
#include "Inspector/InspectorValueField.h"
#include <UI/Controls/ControlResult.h>
#include <stdexcept>
#include <typeindex>

namespace NLS::Engine { class Component; }
namespace NLS::UI { struct UIDrawSnapshot; }

namespace NLS::Editor
{
struct InspectorObjectReferencePickerState;
namespace Serialization = NLS::Editor;

enum class InspectorDrawerScope : uint8_t
{
    Field,
    ExplicitMetadata,
    ExactType,
    TypeFamily,
    ReadOnlyFallback,
    Builtin
};

struct ComponentEditorRegistration
{
    meta::Type inspectedType;
    std::string identifier;
    // Mirrors the external editor's CustomEditor(inspectedType, editorForChildClasses,
    // isFallback) selection rules.
    bool editorForChildClasses = false;
    bool isFallback = false;
    // Mirrors the external editor's [CanEditMultipleObjects]. Custom editors that do not opt
    // in receive a host-level diagnostic for multi-selection.
    bool supportsMultiObject = false;
    std::function<std::unique_ptr<ComponentEditor>()> create;
    // Higher priority wins inside the existing exact/derived/fallback phase.
    // The descriptor registry rejects duplicate target/inheritance/priority
    // registrations before this reaches the resolver.
    int32_t priority = 0;
    // Reflected script type name for an editor that targets a C#/Lua script
    // component. Every script component shares one native reflection type, so
    // such an editor is matched by the script's own type name instead of by the
    // component type. Empty for native component editors.
    std::string scriptTypeName;
};

class PropertyDrawerState
{
public:
    template<class T>
    T& Get()
    {
        auto& value = m_extensions[std::type_index(typeid(T))];
        if (!value) value = std::make_shared<T>();
        return *static_cast<T*>(value.get());
    }

private:
    std::unordered_map<std::type_index, std::shared_ptr<void>> m_extensions;
};

// Property drawers never receive a raw target pointer. They operate on the
// staged SerializedProperty and commit through its SerializedObject boundary.
struct InspectorPropertyDrawerContext
{
    const PropertyNode& property;
    meta::Variant& value;
    const std::string& widgetId;
    float uiScale = 1.0f;
    bool changed = false;
    std::function<bool(meta::Variant, std::string)> preview;
    std::function<bool()> commit;
    InspectorObjectReferencePickerState* objectReferencePickerState = nullptr;
    // Canonical property cursor for drawers that need to read/write staged
    // values directly. PropertyNode is presentation metadata only.
    SerializedProperty* serializedProperty = nullptr;
    UI::ControlResult interaction;
    bool structureChanged = false;
    // Compatibility hook; forwards to the registered shared collection drawer.
    std::function<UI::ControlResult()> drawCollection;
    SerializedObject* serializedObject = nullptr;
    bool readOnly = false;
    float labelColumnWidth = 0;
    std::function<UI::ControlResult(const PropertyNode&)> drawChild;
    std::function<void(const PropertyNode&)> notifyChanged;
    std::function<void()> drawMenu;
    // Canvas supplied by the IMGUIContainer bridge for immediate-mode drawers.
    // Retained drawers receive their target element instead and leave this null.
    NLS::UI::UIDrawSnapshot* canvas = nullptr;
    std::function<void(std::string_view,bool)> setExpanded;
    std::optional<bool> expandedOverride;
    std::function<UI::ControlResult()> drawStructure;
    std::function<UI::ControlResult()> drawReference;
    PropertyDrawerState* state = nullptr;
    template<class T> T& GetState() const
    {
        if(!state) throw std::logic_error("Property drawer state is only available during Draw");
        return state->Get<T>();
    }

};

struct InspectorDecoratorDrawerContext
{
    const PropertyNode& property;
    float uiScale = 1.0f;
};

struct PropertyDrawerRegistration
{
    InspectorDrawerScope scope = InspectorDrawerScope::ReadOnlyFallback;
    std::string identifier;
    PropertyPath fieldPath;
    std::string metadataKey;
    meta::Type valueType;
    // Return true after drawing, including when the control was not changed.
    // A false return asks InspectorPropertyEditor to continue with its shared drawer.
    std::function<bool(InspectorPropertyDrawerContext&)> draw;
    std::function<std::unique_ptr<UI::UIElement>(const PropertyNode&, const meta::Variant&, bool, PropertyValueCommit)> build;
    // Field paths are only meaningful inside their declaring type. Empty keeps
    // the legacy wildcard contract for existing generated registrations.
    std::string ownerTypeName;
    std::optional<InspectorPropertyKind> propertyKind;
};

struct DecoratorDrawerRegistration
{
    std::string metadataKey;
    std::string identifier;
    std::function<void(const InspectorDecoratorDrawerContext&)> draw;
};

class InspectorRegistry final
{
public:
    static InspectorRegistry& Get();
    InspectorRegistry();
    InspectorRegistry(const InspectorRegistry&) = delete;
    InspectorRegistry& operator=(const InspectorRegistry&) = delete;


    void RegisterTargetAdapter(std::shared_ptr<IInspectorTargetAdapter> adapter);
    [[nodiscard]] const IInspectorTargetAdapter* ResolveTargetAdapter(const InspectorTargetSet& targets) const;

    void RegisterComponentEditor(ComponentEditorRegistration registration);
    // Registers the predicate that decides whether a metadata key applies to a
    // property row. A drawer registered with that metadataKey is then selected
    // for rows the predicate matches. This is what lets a third party attach a
    // drawer to its own reflected metadata without editing this table.
    //
    // The built-in keys (Flags, Range, Multiline, ...) go through the same path
    // from the constructor. Re-registering any key, built-in or not, throws.
    using MetadataKeyResolver = std::function<bool(const PropertyNode&)>;
    void RegisterMetadataKey(std::string key, MetadataKeyResolver resolver);
    // True when `key` applies to this row: either the row names its drawer
    // explicitly with that key, or the registered predicate matches.
    [[nodiscard]] bool MatchesMetadataKey(const PropertyNode& node, const std::string& key) const;
    // Removes every component editor whose identifier starts with the given
    // prefix.  The scripted editor registry owns identifiers prefixed with
    // "script:" and re-registers them after a domain reload, so it must be
    // able to drop its own entries without touching native registrations.
    void UnregisterComponentEditorsByIdentifierPrefix(std::string_view prefix);
    void RegisterPropertyDrawer(PropertyDrawerRegistration registration);
    bool UnregisterPropertyDrawer(std::string_view identifier);
    uint64_t AddPropertyDrawerInvalidationListener(std::function<void()> listener);
    void RemovePropertyDrawerInvalidationListener(uint64_t id);

    [[nodiscard]] std::weak_ptr<const void> GetLifetime() const { return m_lifetime; }
    void RegisterDecoratorDrawer(DecoratorDrawerRegistration registration);

    [[nodiscard]] std::optional<PropertyDrawerRegistration> ResolvePropertyDrawer(const PropertyNode& node) const;
    [[nodiscard]] std::optional<PropertyDrawerRegistration> ResolveBuiltinPropertyDrawer(const PropertyNode& node) const;
    [[nodiscard]] std::vector<DecoratorDrawerRegistration> ResolveDecoratorDrawers(const PropertyNode& node) const;
    [[nodiscard]] std::optional<ComponentEditorRegistration> ResolveComponentEditor(const meta::Type& type) const;
    // Resolves an editor registered for a script component by the script's
    // reflected type name (for example "Nullus.GameScripts.RotatingCube").
    [[nodiscard]] std::optional<ComponentEditorRegistration> ResolveScriptComponentEditor(
        std::string_view scriptTypeName) const;
    [[nodiscard]] uint64_t GetVersion() const;

    [[nodiscard]] uint64_t GetLifecycleId() const;
private:
    [[nodiscard]] bool IsDuplicate(const PropertyDrawerRegistration& registration) const;

    std::vector<std::shared_ptr<IInspectorTargetAdapter>> m_adapters;
    std::vector<ComponentEditorRegistration> m_componentEditors;
    std::vector<PropertyDrawerRegistration> m_propertyDrawers;
    std::vector<DecoratorDrawerRegistration> m_decoratorDrawers;
    // Metadata key to predicate. The built-in keys are installed here by the
    // constructor rather than living in a hardcoded if-chain, so a registered
    // key and a built-in one are the same kind of thing.
    std::unordered_map<std::string, MetadataKeyResolver> m_metadataKeys;
    uint64_t m_version = 1u;
    uint64_t m_lifecycleId = 0u;
    std::shared_ptr<const void> m_lifetime = std::make_shared<int>();
    uint64_t m_nextDrawerListener=1;
    std::unordered_map<uint64_t,std::function<void()>> m_drawerListeners;

};
} // namespace NLS::Editor
