/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** RuntimeMetaProperties.h
** --------------------------------------------------------------------------*/

#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "MetaProperty.h"
#include "Type.h"
#include "Reflection/RuntimeMetaProperties.generated.h"

#define NLS_META_PROPERTY_CLONE(type)                           \
    NLS::meta::MetaProperty* CloneMetaProperty() const override \
    {                                                           \
        return new type(*this);                                 \
    }

namespace NLS::meta
{
// General-purpose labels for reflected types, fields and functions. Supply
// multiple labels in one Tag so MetaManager retains them as one property.
CLASS(NLS_BASE_API Tag) : public MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(Tag)

    explicit Tag(const char* input);

    template<typename... Args>
    Tag(const char* first, Args... rest) : Tag(first)
    {
        (Parse(rest), ...);
    }

    bool HasTag(std::string_view name) const;
    // The returned view remains valid while this Tag is alive and unchanged.
    std::string_view GetTag(std::string_view name) const;
    void Parse(std::string_view input);
    void Parse(const char* input) { if (input) Parse(std::string_view(input)); }

private:
    struct KeyHash
    {
        using is_transparent = void;
        std::size_t operator()(std::string_view value) const noexcept
        {
            return std::hash<std::string_view>{}(value);
        }
    };

    void ParseSingle(std::string_view input);
    std::unordered_map<std::string, std::string, KeyHash, std::equal_to<>> m_tags;
};

// Declares which factory tag name(s) a control class answers for: the class names its
// document type name(s) itself and a factory discovers the mapping by scanning the
// reflection registry, so no central registration table is kept. Names travel as strings
// because this module sits below every UI module that owns the tag enum; the
// consumer maps them back through its own name table and ignores names it does not know.
CLASS(NLS_BASE_API ElementType) : public MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(ElementType)

    explicit ElementType(const char* name);
    ElementType(const char* first, const char* second);

    [[nodiscard]] const std::vector<std::string>& Names() const { return m_names; }

private:
    std::vector<std::string> m_names;
};

// Editor overlay declaration channel. The fields are editorWindowType, id, displayName,
// ussName, defaultDisplay, defaultDockZone, defaultDockPosition, defaultDockIndex,
// defaultLayout, default/min/max size, priority and group. MetaParser accepts both the
// named form
//     Overlay(SceneView, "Orientation", defaultDockZone = RightColumn,
//             defaultSize = {85, 109}, priority = Orientation)
// and the legacy positional form
//     Overlay(SceneView, "Orientation", RightColumn, 0, 85, 109[, priority]).
// An unknown dock/layout/priority, empty id or non-positive size fails generation, so a
// typo cannot quietly turn into an overlay that falls back to defaults.
CLASS(NLS_BASE_API OverlayAttribute) : public MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(OverlayAttribute)

    // A non-positive value means "not set", which avoids requiring <limits> in generated code.
    static constexpr float UnsetSize = -1.0f;
    // The default dock index is int.MaxValue, meaning "append".
    static constexpr int UnsetDockIndex = 2147483647;

    OverlayAttribute(const char* windowType, const char* id, const char* displayName, const char* ussName, int defaultDockZone, int defaultDockPosition, int defaultDockIndex, int defaultLayout, bool defaultDisplay, float defaultWidth, float defaultHeight, float minWidth, float minHeight, float maxWidth, float maxHeight, int priority, const char* group);

    // Legacy positional constructor kept so generated code from an older MetaParser still
    // compiles; its odd dock encoding is translated to the DockZone values below.
    OverlayAttribute(const char* windowType, const char* id, int dock, int order,
        float width, float height, int priority);

    OverlayAttribute() = default;
    OverlayAttribute(const OverlayAttribute&) = default;
    OverlayAttribute& operator=(const OverlayAttribute&) = default;

    [[nodiscard]] const std::string& WindowType() const { return m_windowType; }
    [[nodiscard]] const std::string& Id() const { return m_id; }
    [[nodiscard]] const std::string& DisplayName() const
    {
        return m_displayName;
    }
    [[nodiscard]] const std::string& UssName() const
    {
        return m_ussName;
    }
    [[nodiscard]] bool DefaultDisplay() const
    {
        return m_defaultDisplay;
    }
    [[nodiscard]] int DefaultDockZone() const
    {
        return m_defaultDockZone;
    }
    [[nodiscard]] int DefaultDockPosition() const
    {
        return m_defaultDockPosition;
    }
    [[nodiscard]] int DefaultDockIndex() const
    {
        return m_defaultDockIndex;
    }
    [[nodiscard]] int DefaultLayout() const
    {
        return m_defaultLayout;
    }
    [[nodiscard]] float DefaultWidth() const
    {
        return m_defaultWidth;
    }
    [[nodiscard]] float DefaultHeight() const
    {
        return m_defaultHeight;
    }
    [[nodiscard]] float MinWidth() const
    {
        return m_minWidth;
    }
    [[nodiscard]] float MinHeight() const
    {
        return m_minHeight;
    }
    [[nodiscard]] float MaxWidth() const
    {
        return m_maxWidth;
    }
    [[nodiscard]] float MaxHeight() const
    {
        return m_maxHeight;
    }
    [[nodiscard]] int Priority() const { return m_priority; }
    [[nodiscard]] const std::string& Group() const
    {
        return m_group;
    }

    [[nodiscard]] bool HasDefaultSize() const
    {
        return m_defaultWidth > 0.0f && m_defaultHeight > 0.0f;
    }
    [[nodiscard]] bool HasMinSize() const
    {
        return m_minWidth > 0.0f && m_minHeight > 0.0f;
    }
    [[nodiscard]] bool HasMaxSize() const
    {
        return m_maxWidth > 0.0f && m_maxHeight > 0.0f;
    }
    [[nodiscard]] bool HasDockIndex() const
    {
        return m_defaultDockIndex != UnsetDockIndex;
    }

    // Legacy accessors kept for existing call sites that predate the current fields.
    [[nodiscard]] int Dock() const
    {
        return m_defaultDockZone;
    }
    [[nodiscard]] int Order() const
    {
        return m_defaultDockIndex;
    }
    [[nodiscard]] float Width() const
    {
        return m_defaultWidth;
    }
    [[nodiscard]] float Height() const
    {
        return m_defaultHeight;
    }

private:
    std::string m_windowType;
    std::string m_id;
    std::string m_displayName;
    std::string m_ussName;
    bool m_defaultDisplay = true;
    int m_defaultDockZone = 5;     // DockZone.RightColumn
    int m_defaultDockPosition = 1; // DockPosition.Bottom
    int m_defaultDockIndex = UnsetDockIndex;
    int m_defaultLayout = 4; // Layout.Panel
    float m_defaultWidth = UnsetSize;
    float m_defaultHeight = UnsetSize;
    float m_minWidth = UnsetSize;
    float m_minHeight = UnsetSize;
    float m_maxWidth = UnsetSize;
    float m_maxHeight = UnsetSize;
    int m_priority = -100000; // OverlayPriority.Default
    std::string m_group;
};

enum class SerializationFieldIntent
{
    Value,
    Transient,
    OwnedReference,
    ObjectReference,
    AssetReference
};

CLASS(SerializationIntent) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(SerializationIntent)

    SerializationIntent() = default;
    explicit SerializationIntent(SerializationFieldIntent p_intent)
        : intent(p_intent)
    {
    }

    SerializationFieldIntent GetIntent() const
    {
        return intent;
    }

    SerializationFieldIntent intent = SerializationFieldIntent::Value;
};

CLASS(AssetReference) : public SerializationIntent
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(AssetReference)

    AssetReference()
        : SerializationIntent(SerializationFieldIntent::AssetReference)
    {
    }

    AssetReference(std::string guidField, std::string pathField, std::string subAssetField = "subAssetKey")
        : AssetReference()
    {
        this->guidField = std::move(guidField);
        this->pathField = std::move(pathField);
        this->subAssetField = std::move(subAssetField);
    }

    std::string guidField = "guid";
    std::string pathField = "path";
    std::string subAssetField = "subAssetKey";
};

CLASS(FormerlySerializedAs) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(FormerlySerializedAs)

    FormerlySerializedAs() = default;
    explicit FormerlySerializedAs(const char* p_name)
        : name(p_name ? p_name : "")
    {
    }

    std::string name;
};

CLASS(StableTypeName) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(StableTypeName)

    StableTypeName() = default;
    explicit StableTypeName(const char* p_name)
        : name(p_name ? p_name : "")
    {
    }

    std::string name;
};

CLASS(FormerlyTypeName) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(FormerlyTypeName)

    FormerlyTypeName() = default;
    explicit FormerlyTypeName(const char* p_name)
        : name(p_name ? p_name : "")
    {
    }

    std::string name;
};

CLASS(ComponentMenu) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(ComponentMenu)

    ComponentMenu() = default;
    explicit ComponentMenu(const char* p_path)
        : path(p_path ? p_path : "")
    {
    }

    std::string path;
};

// A semantic icon id is an editor hint; component declarations do not depend
// on editor resources or rendering code.
CLASS(Icon) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(Icon)

    Icon() = default;
    explicit Icon(const char* p_value)
        : value(p_value ? p_value : "")
    {
    }

    std::string value;
};

// Component constraints are type metadata, so every editor surface and the
// runtime-facing add-component helpers can make the same decision without a
// panel-specific allow-list.
CLASS(RequireComponent) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(RequireComponent)
    RequireComponent() = default;
    explicit RequireComponent(const char* p_typeNames)
        : typeNames(p_typeNames ? p_typeNames : "")
    {
    }

    // A semicolon-delimited list keeps the reflection macro invocation simple
    // while allowing a component to declare more than one prerequisite.
    std::string typeNames;
};

CLASS(Range) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(Range)

    Range() = default;
    Range(float p_min, float p_max)
    {
        min = p_min;
        max = p_max;
    }

    float min = 0.0f;
    float max = 1.0f;
};

// Inspector presentation metadata deliberately lives beside reflection rather
// than in an editor widget. Native and generated script fields can therefore
// describe the same surface without acquiring an Editor dependency.
CLASS(DisplayName) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(DisplayName)

    DisplayName() = default;
    explicit DisplayName(const char* p_value)
        : value(p_value ? p_value : "")
    {
    }

    std::string value;
};

CLASS(Tooltip) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(Tooltip)

    Tooltip() = default;
    explicit Tooltip(const char* p_value)
        : value(p_value ? p_value : "")
    {
    }

    std::string value;
};

CLASS(Header) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(Header)

    Header() = default;
    explicit Header(const char* p_value)
        : value(p_value ? p_value : "")
    {
    }

    std::string value;
};

CLASS(Space) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(Space)

    Space() = default;
    explicit Space(float p_value)
        : value(p_value)
    {
    }

    float value = 0.0f;
};

CLASS(Min) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(Min)

    Min() = default;
    explicit Min(float p_value)
        : value(p_value)
    {
    }

    float value = 0.0f;
};

CLASS(Max) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(Max)

    Max() = default;
    explicit Max(float p_value)
        : value(p_value)
    {
    }

    float value = 0.0f;
};

// Persisted .meta key for a field. The reflected member name remains the
// stable serialized field name; MetaKey only changes the key=value spelling
// written to and read from AssetMeta. This keeps renamed C++ members
// compatible with existing asset files without treating a UI DisplayName as
// persistent storage.
CLASS(MetaKey) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(MetaKey)

    MetaKey() = default;
    explicit MetaKey(const char* p_value)
        : value(p_value ? p_value : "")
    {
    }

    std::string value;
};

// Persisted keys for a composite field whose components live in several
// independent .meta entries (for example a Vector2 stored as PIVOT_X/PIVOT_Y).
// Values are a semicolon-delimited list in component order. When absent the
// field's MetaKey (or reflected name) owns the whole value.
CLASS(MetaKeys) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(MetaKeys)

    MetaKeys() = default;
    explicit MetaKeys(const char* p_values)
        : values(p_values ? p_values : "")
    {
    }

    std::string values;
};

// Inspector section grouping for reflected configuration fields. Category
// names are presentation-only; they never participate in persistence.
CLASS(Category) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(Category)

    Category() = default;
    explicit Category(const char* p_value)
        : value(p_value ? p_value : "")
    {
    }

    std::string value;
};

// Stable ordering inside a Category. Reflected fields without an explicit
// order keep declaration order.
CLASS(Order) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(Order)

    Order() = default;
    explicit Order(float p_value)
        : value(p_value)
    {
    }

    float value = 0.0f;
};

// Explicit PropertyDrawer identifier for a reflected field. Unlike a UI path
// match this is declared beside the storage type and survives layout changes.
CLASS(CustomDrawer) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(CustomDrawer)

    CustomDrawer() = default;
    explicit CustomDrawer(const char* p_value)
        : value(p_value ? p_value : "")
    {
    }

    std::string value;
};

CLASS(ReferenceTypeConstraint) : public NLS::meta::MetaProperty
{
public:
    GENERATED_BODY()
    NLS_META_PROPERTY_CLONE(ReferenceTypeConstraint)

    ReferenceTypeConstraint() = default;
    explicit ReferenceTypeConstraint(const char* p_value)
        : value(p_value ? p_value : "")
    {
    }

    std::string value;
};
} // namespace NLS::meta

#undef NLS_META_PROPERTY_CLONE
