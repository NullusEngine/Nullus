#include "Panels/Inspector.h"
#include "Panels/AssetBrowser.h"
#include "Panels/EditorPanelPrimitives.h"

#include "Icons/ComponentIcons.h"
#include "Icons/Generated/IconIds.generated.h"
#include "Icons/IconPainter.h"
#include "Assets/AssetIconResolver.h"

#include "Inspector/EditorExtensionRegistration.h"
#include "Inspector/EditorSelectionService.h"
#include "Inspector/InspectorProjectionBuilder.h"
#include "Inspector/InspectorRegistry.h"
#include "Inspector/InspectorValueField.h"
#include "UI/Controls/TagLayerFields.h"
#include "Inspector/InspectorUndo.h"
#include "Inspector/NumericPropertyValue.h"
#include "Inspector/PrefabInspectorSupport.h"
#include <IMGUI/IMGUIContainer.h>
#include "Inspector/NativeReflectionAdapter.h"
#include "Inspector/ObjectReferenceSupport.h"
#include "Assets/AssetBrowserPresentation.h"
#include "Assets/EditorAssetDragPayload.h"
#include "Core/EditorActions.h"
#include "Core/EditorScreenColorPicker.h"
#include "Assets/EditorAssetDragPayload.h"
#include "Serialization/AccessorSerializedBackend.h"
#include "Serialization/ImporterDraftSerializedBackend.h"
#include "Serialization/MaterialSerializedBackend.h"
#include "Serialization/NativeReflectionSerializedBackend.h"
#include "Serialization/ProjectSettingsSerializedBackend.h"
#include "Serialization/SerializedObject.h"
#include "Serialization/SerializedProperty.h"
#include "Settings/TagLayerSettings.h"
#include "Settings/EditorPrefs.h"
#include "Undo/EditorUndoService.h"
#include <Components/TransformComponent.h>
#include <Core/ServiceLocator.h>
#include <GameObject.h>
#include <Math/Quaternion.h>
#include <Math/Vector3.h>
#include <Profiling/Profiler.h>
#include <Object/Object.h>
#include <Scripting/ScriptComponent.h>
#include <Serialize/SerializedSpecialTypes.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/GenericMenuElement.h>
#include <UI/Controls/DisclosureArrow.h>
#include <UI/Controls/HelpBox.h>
#include <UI/Controls/Image.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/PropertyField.h>
#include <UI/Controls/RemainingControls.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/Slider.h>
#include <UI/Controls/TextField.h>
#include <UI/Controls/Toggle.h>
#include <UI/Text/UIClipboard.h>
#include <UI/Core/IdentityScope.h>
#include <UI/Core/DisabledScope.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <exception>
#include <limits>
#include <optional>
#include <utility>

namespace NLS::Editor
{
namespace
{
uint64_t MixInspectorRevision(uint64_t hash, const uint64_t value)
{
    hash ^= value;
    hash *= 1099511628211ull;
    return hash;
}

uint64_t MixInspectorRevisionText(uint64_t hash, const std::string_view text)
{
    hash = MixInspectorRevision(hash, text.size());
    for (const char character : text)
        hash = MixInspectorRevision(hash, static_cast<uint8_t>(character));
    return hash;
}
// Inspector metrics: single-line height, control vertical spacing, indent per level, the
// inspector paddings and the label-width hierarchy rule, so every target adapter draws the
// same
// density instead of a per-panel approximation.
constexpr float rowHeight = 18.0f;
constexpr float gap = 2.0f;
constexpr float contentLeft = 18.0f;
constexpr float contentRight = 8.0f;
constexpr float contentTop = 4.0f;
constexpr float headerLeft = 8.0f;
constexpr float indentPerLevel = 18.0f;
constexpr float labelWidthRatio = 0.45f;
constexpr float labelWidthMargin = 40.0f;
constexpr float minimumLabelWidth = 120.0f;
constexpr float minimumValueWidth = 48.0f;
constexpr float titlebarMenuWidth = 24.0f;
constexpr float titlebarHeight = 24.0f;
constexpr float componentPadding = 4.0f;

constexpr float IndentForDepth(const unsigned depth)
{
    return static_cast<float>((std::min)(depth, 6u)) * indentPerLevel;
}

float PropertyRowX(const unsigned depth)
{
    return contentLeft + IndentForDepth(depth);
}

// The component titlebar spans the inspector width; only its contents are padded, so a
// component is not indented by the depth it happens to sit at in the presentation tree.
constexpr float componentRowLeft = 0.0f;

float InspectorLabelWidth(const float width, const float x, const float reservedRight = 0.0f)
{
    const float available = (std::max)(0.0f, width - x - reservedRight - contentRight);
    const float column = (std::max)(std::ceil(width * labelWidthRatio) - labelWidthMargin, minimumLabelWidth);
    const float requested = (std::min)(column, std::floor(width * 0.38f)) - (x - contentLeft);
    return (std::max)(0.0f, (std::min)(requested, available - minimumValueWidth));
}

struct HsvColor
{
    float hueDegrees = 0.0f;
    float saturation = 0.0f;
    float brightness = 0.0f;
};

HsvColor ToHsv(const Maths::Color& color)
{
    const float maximum = (std::max)({color.r, color.g, color.b});
    const float minimum = (std::min)({color.r, color.g, color.b});
    const float delta = maximum - minimum;
    HsvColor result;
    result.brightness = maximum;
    result.saturation = maximum <= 0.0f ? 0.0f : delta / maximum;
    if (delta <= 1.0e-6f)
        return result;

    if (maximum == color.r)
        result.hueDegrees = 60.0f * std::fmod((color.g - color.b) / delta, 6.0f);
    else if (maximum == color.g)
        result.hueDegrees = 60.0f * ((color.b - color.r) / delta + 2.0f);
    else
        result.hueDegrees = 60.0f * ((color.r - color.g) / delta + 4.0f);
    if (result.hueDegrees < 0.0f)
        result.hueDegrees += 360.0f;
    return result;
}

Maths::Color FromHsv(float hueDegrees, float saturation, float brightness, float alpha)
{
    const float hue = std::fmod((std::max)(0.0f, hueDegrees), 360.0f) / 60.0f;
    const float chroma = brightness * std::clamp(saturation, 0.0f, 1.0f);
    const float intermediate = chroma * (1.0f - std::abs(std::fmod(hue, 2.0f) - 1.0f));
    const float offset = brightness - chroma;
    std::array<float, 3> rgb{};
    switch (static_cast<int>(hue))
    {
    case 0: rgb = {chroma, intermediate, 0.0f}; break;
    case 1: rgb = {intermediate, chroma, 0.0f}; break;
    case 2: rgb = {0.0f, chroma, intermediate}; break;
    case 3: rgb = {0.0f, intermediate, chroma}; break;
    case 4: rgb = {intermediate, 0.0f, chroma}; break;
    default: rgb = {chroma, 0.0f, intermediate}; break;
    }
    return {rgb[0] + offset, rgb[1] + offset, rgb[2] + offset, alpha};
}

std::string ColorToHex(const Maths::Color& color, const bool showAlpha)
{
    static constexpr char digits[] = "0123456789ABCDEF";
    const auto byte = [](const float value)
    {
        return static_cast<unsigned>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    std::string result;
    result.reserve(showAlpha ? 9u : 7u);
    result.push_back('#');
    for (const unsigned value : {byte(color.r), byte(color.g), byte(color.b)})
    {
        result.push_back(digits[(value >> 4u) & 0xFu]);
        result.push_back(digits[value & 0xFu]);
    }
    if (showAlpha)
    {
        const unsigned alpha = byte(color.a);
        result.push_back(digits[(alpha >> 4u) & 0xFu]);
        result.push_back(digits[alpha & 0xFu]);
    }
    return result;
}

int HexDigitValue(const char character)
{
    if (character >= '0' && character <= '9')
        return character - '0';
    if (character >= 'a' && character <= 'f')
        return character - 'a' + 10;
    if (character >= 'A' && character <= 'F')
        return character - 'A' + 10;
    return -1;
}

// Accepts #RGB, #RGBA, #RRGGBB and #RRGGBBAA (the '#' is optional). A missing alpha keeps the
// field's current alpha, which is the behaviour when only the RGB digits are edited.
std::optional<Maths::Color> ParseHexColor(std::string_view text, const float fallbackAlpha)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0)
        text.remove_prefix(1u);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0)
        text.remove_suffix(1u);
    if (!text.empty() && text.front() == '#')
        text.remove_prefix(1u);
    if (text.size() != 3u && text.size() != 4u && text.size() != 6u && text.size() != 8u)
        return std::nullopt;

    std::array<unsigned, 8> values{};
    for (size_t index = 0u; index < text.size(); ++index)
    {
        const int digit = HexDigitValue(text[index]);
        if (digit < 0)
            return std::nullopt;
        values[index] = static_cast<unsigned>(digit);
    }

    Maths::Color color;
    if (text.size() <= 4u)
    {
        color.r = static_cast<float>(values[0] * 17u) / 255.0f;
        color.g = static_cast<float>(values[1] * 17u) / 255.0f;
        color.b = static_cast<float>(values[2] * 17u) / 255.0f;
        color.a = text.size() == 4u ? static_cast<float>(values[3] * 17u) / 255.0f : fallbackAlpha;
    }
    else
    {
        const auto pair = [&values](const size_t index)
        {
            return static_cast<float>(values[index] * 16u + values[index + 1u]) / 255.0f;
        };
        color.r = pair(0u);
        color.g = pair(2u);
        color.b = pair(4u);
        color.a = text.size() == 8u ? pair(6u) : fallbackAlpha;
    }
    return color;
}

std::vector<Maths::Color>& ColorPresets()
{
    static std::vector<Maths::Color> presets = []
    {
        std::vector<Maths::Color> result;
        const auto stored = EditorPrefs::Instance().GetString("Inspector_ColorPresets", {});
        size_t start = 0u;
        while (start < stored.size())
        {
            const auto end = stored.find(';', start);
            const auto token = stored.substr(start,
                end == std::string::npos ? std::string::npos : end - start);
            if (const auto color = ParseHexColor(token, 1.0f))
                result.push_back(*color);
            if (end == std::string::npos)
                break;
            start = end + 1u;
        }
        if (result.empty())
        {
            result = {
                {1.0f, 1.0f, 1.0f, 1.0f},
                {0.0f, 0.0f, 0.0f, 1.0f},
                {0.5f, 0.5f, 0.5f, 1.0f},
                {1.0f, 0.0f, 0.0f, 1.0f},
                {0.0f, 1.0f, 0.0f, 1.0f},
                {0.0f, 0.0f, 1.0f, 1.0f},
                {1.0f, 1.0f, 0.0f, 1.0f},
                {0.0f, 1.0f, 1.0f, 1.0f},
                {1.0f, 0.0f, 1.0f, 1.0f},
                {1.0f, 0.5f, 0.0f, 1.0f},
            };
        }
        return result;
    }();
    return presets;
}

// Moves a selected block of array elements as a unit. `insert` is the boundary in the original
// list (0..size) and the block keeps its internal order. Each step goes through MoveArrayElement,
// so the caller's staged mutation still applies as one transaction.
bool MoveArrayElementBlock(const SerializedProperty& array, const std::vector<size_t>& sourceIndices,
    const size_t insert)
{
    if (sourceIndices.empty() || !array.IsArray() || !array.IsEditable())
        return false;
    const size_t size = array.GetMinArraySize();
    if (insert > size || sourceIndices.back() >= size)
        return false;
    for (size_t index = 1u; index < sourceIndices.size(); ++index)
    {
        if (sourceIndices[index] <= sourceIndices[index - 1u])
            return false;
    }

    const size_t beforeInsert = static_cast<size_t>(std::count_if(
        sourceIndices.begin(), sourceIndices.end(),
        [insert](const size_t index) { return index < insert; }));
    const size_t destinationStart = insert - beforeInsert;

    bool contiguous = true;
    for (size_t index = 1u; index < sourceIndices.size(); ++index)
    {
        if (sourceIndices[index] != sourceIndices.front() + index)
        {
            contiguous = false;
            break;
        }
    }
    if (contiguous && destinationStart == sourceIndices.front())
        return true;

    if (destinationStart <= sourceIndices.front())
    {
        // Moving left: earlier moves do not shift the remaining source indices.
        for (size_t index = 0u; index < sourceIndices.size(); ++index)
        {
            const size_t current = sourceIndices[index];
            const size_t target = destinationStart + index;
            if (current != target && !array.MoveArrayElement(current, target))
                return false;
        }
    }
    else
    {
        // Moving right: process from the end so later elements never shift earlier ones.
        for (size_t index = sourceIndices.size(); index-- > 0u;)
        {
            const size_t current = sourceIndices[index];
            const size_t target = destinationStart + index;
            if (current != target && !array.MoveArrayElement(current, target))
                return false;
        }
    }
    return true;
}

void Place(UI::UIElement& element, float x, float y, float width, float height)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    if (element.GetElementType() == UI::UIElementType::Toggle)
    {
        constexpr float side = 16.0f;
        y += (std::max)(0.0f, (height - side) * 0.5f);
        width = (std::min)(width, side);
        height = (std::min)(height, side);
    }
    layout.offsetMin = {x, y};
    layout.size = {(std::max)(0.0f, width), (std::max)(0.0f, height)};
    // An EnumField wraps its dropdown: clipping it to its own rect would clip the dropdown's
    // popup to the field height, so the popup could never draw its rows.
    layout.clipChildren = element.GetElementType() != UI::UIElementType::EnumField;
    element.SetLayout(layout);
}

UI::Label& AddLabel(UI::UIElement& parent, std::string id, std::string text, float x, float y, float width,
    const bool propertyLabel = false)
{
    auto label = std::make_unique<UI::Label>(std::move(id));
    label->SetText(std::move(text));
    if (propertyLabel)
    {
        label->AddClass("editor-property-label");
        label->SetInteractive(true);
        label->SetFocusable(false);
    }
    Place(*label, x, y, width, rowHeight);
    auto& added = static_cast<UI::Label&>(parent.AddChild(std::move(label)));
    return added;
}

void AddButton(UI::UIElement& parent, std::string id, std::string text, float x, float y, float width,
    std::function<void()> action, bool enabled = true, const float height = rowHeight)
{
    auto button = std::make_unique<UI::Button>(std::move(id));
    button->SetText(std::move(text));
    button->SetEnabled(enabled);
    ApplyPanelControl(*button);
    auto style = button->GetStyle();
    style.textAlign = UI::UITextAlign::Center;
    button->SetStyle(style);
    Place(*button, x, y, width, height);
    if (enabled) button->AddEventListener(UI::UIEventType::Click, [action = std::move(action)](UI::UIEvent&) { action(); });
    parent.AddChild(std::move(button));
}

using Flags = Engine::StaticEditorFlags;
struct StaticFlagOption
{
    int32_t mask;
    const char* label;
};

constexpr std::array staticFlagOptions{
    StaticFlagOption{Flags::ContributeGI, "Contribute GI"},
    StaticFlagOption{Flags::BatchingStatic, "Batching Static"},
    StaticFlagOption{Flags::ReflectionProbeStatic, "Reflection Probe Static"},
};

size_t StaticHistoryCursor()
{
    return Core::ServiceLocator::Contains<EditorUndoService>() ? NLS_SERVICE(EditorUndoService).GetHistoryState().cursor : 0u;
}

UI::Toggle& AddStaticToggle(UI::UIElement& parent, const std::string& id, const std::string& label,
                            const Maths::Rect& rect, bool checked, bool mixed, bool editable,
                            std::function<void()> change)
{
    auto toggle = std::make_unique<UI::Toggle>(id);
    UI::ToggleOptions options;
    options.isOn = checked;
    options.isMixed = mixed;
    options.rowLayout = true;
    options.markSide = 14.0f;
    options.markPadding = 2.0f;
    options.control.disabled = !editable;
    toggle->Synchronize(options);
    toggle->SetEnabled(editable);
    toggle->SetAccessibilityLabel(label);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {rect.x, rect.y};
    layout.size = {rect.width, rect.height};
    toggle->SetLayout(layout);
    auto& caption = AddLabel(*toggle, id + "/label", label, 20.0f, (rect.height - rowHeight) * 0.5f, rect.width - 20.0f);
    if (parent.HasClass("editor-menu-popup"))
    {
        toggle->AddClass("editor-menu-row");
        caption.AddClass("editor-menu-label");
    }
    caption.SetInteractive(false);
    if (editable)
        toggle->AddEventListener(UI::UIEventType::ValueChanged, [change = std::move(change)](UI::UIEvent& event)
                                 {
            change();
            event.StopPropagation(); });
    return static_cast<UI::Toggle&>(parent.AddChild(std::move(toggle)));
}

// Component titlebar buttons are flat: the titlebar panel owns the background and the bottom
// rule, and a button inside it only paints a hover highlight. The row is one surface rather
// than a set of boxed controls.
void AddComponentMenuButton(UI::UIElement& parent, const std::string& id, IconPainter* painter,
                            float x, float height, std::function<void()> action)
{
    auto button = std::make_unique<UI::Button>("component-menu-button/" + id);
    button->AddClass("editor-component-titlebar-button");
    button->SetTooltip("Component settings");
    button->SetAccessibilityLabel("Component settings");
    Place(*button, x, 0.0f, titlebarMenuWidth, height);
    constexpr float size = 16.0f;
    auto icon = painter ? painter->MakeIconElement("component-menu-icon/" + id, GlyphMore, {size, size}, IconState::Normal) : nullptr;
    if (icon)
    {
        icon->SetInteractive(false);
        Place(*icon, (titlebarMenuWidth - size) * 0.5f, (height - size) * 0.5f, size, size);
        button->AddChild(std::move(icon));
    }
    else
        button->SetText("...");
    button->AddEventListener(UI::UIEventType::Click, [action = std::move(action)](UI::UIEvent&)
                             { action(); });
    parent.AddChild(std::move(button));
}

// The title is a label child rather than button text so an Added Component override can use
// the prefab accent colour.
UI::Button& AddTitlebarTitle(UI::UIElement& parent, std::string id, std::string text, float x, float y,
    float width, float height, bool prefabAdded, std::function<void()> action)
{
    auto button = std::make_unique<UI::Button>(std::move(id));
    button->AddClass("editor-component-titlebar-button");
    Place(*button, x, y, width, height);
    auto label = std::make_unique<UI::Label>("titlebar-title");
    button->SetTooltip(text);
    button->SetAccessibilityLabel(text);
    label->SetText(std::move(text));
    label->AddClass("editor-component-titlebar-title");
    auto titleStyle = label->GetStyle();
    titleStyle.fontStyle = UI::UIFontStyle::Bold;
    label->SetStyle(titleStyle);
    if (prefabAdded)
        label->AddClass("editor-component-titlebar-title--prefab-added");
    label->SetInteractive(false);
    Place(*label, 4.0f, 0.0f, (std::max)(0.0f, width - 8.0f), height);
    button->AddChild(std::move(label));
    button->AddEventListener(UI::UIEventType::Click, [action = std::move(action)](UI::UIEvent&) { action(); });
    return static_cast<UI::Button&>(parent.AddChild(std::move(button)));
}

// The prefab override margin: a thin accent line at the row's left edge.
void AddPrefabOverrideMargin(UI::UIElement& parent, std::string id, float x, float y, float height)
{
    auto margin = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, std::move(id));
    margin->AddClass("editor-prefab-override-margin");
    margin->SetInteractive(false);
    Place(*margin, x, y, 2.0f, height);
    parent.AddChild(std::move(margin));
}

// Group and array foldouts are flat rows rather than boxed buttons: they are drawn as part of
// the inspector surface, with only a hover highlight and a disclosure triangle before the name.
UI::Button& AddFoldoutRow(UI::UIElement& parent, std::string id, std::string text, bool open, float x, float y,
    float width, std::function<void(UI::UIEvent&)> action)
{
    auto button = std::make_unique<UI::Button>(std::move(id));
    button->AddClass("editor-inspector-foldout-button");
    Place(*button, x, y, width, rowHeight);
    auto arrow = std::make_unique<UI::DisclosureArrow>("foldout-arrow",
        open ? UI::DisclosureArrowDirection::Down : UI::DisclosureArrowDirection::Right);
    arrow->AddClass("editor-disclosure-arrow");
    Place(*arrow, 2.0f, (rowHeight - 8.0f) * 0.5f, 8.0f, 8.0f);
    button->AddChild(std::move(arrow));
    auto label = std::make_unique<UI::Label>("foldout-label");
    label->SetText(std::move(text));
    label->AddClass("editor-inspector-foldout-label");
    label->SetInteractive(false);
    Place(*label, 14.0f, 0.0f, (std::max)(0.0f, width - 14.0f), rowHeight);
    button->AddChild(std::move(label));
    button->AddEventListener(UI::UIEventType::Click,
        [action = std::move(action)](UI::UIEvent& event) { action(event); });
    return static_cast<UI::Button&>(parent.AddChild(std::move(button)));
}

UI::Button& AddFoldoutRow(UI::UIElement& parent, std::string id, std::string text, bool open, float x, float y,
    float width, std::function<void()> action)
{
    return AddFoldoutRow(parent, std::move(id), std::move(text), open, x, y, width,
        [action = std::move(action)](UI::UIEvent&) { action(); });
}

// A border drawn over an object-reference field while an asset drag hovers it.
void AddObjectDropHighlight(UI::UIElement& parent, std::string id, float x, float y, float width,
    float height)
{
    auto highlight = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, std::move(id));
    highlight->AddClass("editor-object-drop-target");
    highlight->SetInteractive(false);
    Place(*highlight, x, y, width, height);
    parent.AddChild(std::move(highlight));
}

std::shared_ptr<ISerializedTargetBackend> ResolveBackend(const InspectorTargetSet& targets,
    const SerializedInspectorMode mode)
{
    if (AccessorSerializedBackend::Supports(targets)) return AccessorSerializedBackend::Create();
    if (ProjectSettingsSerializedBackend::Supports(targets)) return ProjectSettingsSerializedBackend::Create();
    if (ImporterDraftSerializedBackend::Supports(targets)) return ImporterDraftSerializedBackend::Create();
    if (MaterialSerializedBackend::Supports(targets)) return MaterialSerializedBackend::Create();
    auto backend = NativeReflectionSerializedBackend::Create();
    return backend->BuildTypeTree(targets, mode).Succeeded() ? std::move(backend) : nullptr;
}

const PropertyNode* FindProjectionProperty(const PropertyNode& node, const std::string_view expectedPath)
{
    if (node.path.ToString() == expectedPath)
        return &node;
    for (const auto& child : node.children)
        if (const auto* found = FindProjectionProperty(child, expectedPath))
            return found;
    return nullptr;
}

const PropertyNode* FindProjectedProperty(
    const std::vector<PropertyNode>& roots, const std::string_view expectedPath)
{
    for (const auto& root : roots)
        if (const auto* found = FindProjectionProperty(root, expectedPath))
            return found;
    return nullptr;
}

// A component editor owns a SerializedObject over the component alone, so its field paths carry the
// editor schema root (for example "value.Field") while Inspector projection paths are rooted at the
// GameObject. Stripping the root is what lets one path find the same projection row.
std::string RelativeEditorPropertyPath(const SerializedObject& object, const std::string_view path)
{
    const auto stream = object.GetPrimaryByteStream();
    const auto schema = stream ? stream->GetSchema() : nullptr;
    const auto rootPath = schema ? schema->GetPath(schema->GetRoot()) : std::string{};
    if (!rootPath.empty() && path.size() > rootPath.size() &&
        path.starts_with(rootPath) && path[rootPath.size()] == '.')
        return std::string(path.substr(rootPath.size() + 1u));
    return std::string(path);
}

std::string LastPathComponent(const std::string_view path)
{
    const auto separator = path.find_last_of('.');
    return std::string(separator == std::string_view::npos ? path : path.substr(separator + 1u));
}

std::string LowerAscii(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](const unsigned char character)
    {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

std::optional<PrefabInspectorAction> FindPrefabRevertAction(const PropertyNode& node)
{
    if (node.prefabOverride == PrefabOverrideState::None)
        return std::nullopt;
    const auto actions = GetPrefabInspectorActions(node);
    const auto found = std::find_if(actions.begin(), actions.end(), [](const PrefabInspectorAction& action)
    {
        return action.kind == PrefabInspectorActionKind::Revert;
    });
    return found == actions.end() ? std::nullopt : std::optional<PrefabInspectorAction>(*found);
}

struct ArrayElementAddress
{
    std::string arrayPath;
    size_t index = 0u;
};

std::optional<ArrayElementAddress> ParseArrayElementAddress(const std::string_view path)
{
    constexpr std::string_view marker = ".Array.data[";
    const auto start = path.rfind(marker);
    if (start == std::string_view::npos)
        return std::nullopt;
    const auto indexStart = start + marker.size();
    const auto closing = path.find(']', indexStart);
    if (closing == std::string_view::npos || closing + 1u != path.size())
        return std::nullopt;
    size_t index = 0u;
    const auto result = std::from_chars(path.data() + indexStart, path.data() + closing, index);
    if (result.ec != std::errc{} || result.ptr != path.data() + closing)
        return std::nullopt;
    return ArrayElementAddress{std::string(path.substr(0u, start)), index};
}

std::unique_ptr<UI::UIElement> BuildImGuiPropertyDrawer(const PropertyNode& property,
    const meta::Variant& value, bool mixed, PropertyValueCommit commit,
    const PropertyDrawerRegistration& registration)
{
    struct DrawState
    {
        PropertyNode property;
        meta::Variant value;
        std::string widgetId;
        bool mixed = false;
        bool committed = false;
    };

    auto state = std::make_shared<DrawState>();
    state->property = property;
    state->value = value;
    state->widgetId = property.path.ToString();
    state->mixed = mixed;

    auto container = std::make_unique<IMGUI::IMGUIContainer>(property.path.ToString());
    container->SetOnGUI([state, commit = std::move(commit), registration](UI::UIDrawSnapshot& snapshot)
    {
        if (!registration.draw)
            return;
        InspectorPropertyDrawerContext context{state->property, state->value, state->widgetId};
        context.canvas = &snapshot;
        context.readOnly = !commit;
        context.preview = [state](meta::Variant next, std::string)
        {
            state->value = std::move(next);
            return true;
        };
        context.commit = [state, commit]
        {
            if (!commit || state->committed)
                return false;
            commit(state->value, ~0ull);
            state->committed = true;
            return true;
        };
        context.changed = false;
        (void)registration.draw(context);
        if (context.changed && !context.readOnly && !state->committed)
            commit(state->value, ~0ull);
        context.changed = false;
    });
    return container;
}
}

Inspector::Inspector(const std::string& title, bool opened, IconPainter* iconPainter, std::string identity)
    : UI::Panel({.name = title, .identity = std::move(identity), .dock = UI::EPanelDock::Right, .opened = opened})
    , m_iconPainter(iconPainter)
{
    EnsureEditorExtensionsRegistered();
}

void Inspector::PrepareContent()
{
    NLS_PROFILE_NAMED_SCOPE("Inspector::PrepareContent");
    UpdateTargets();
    ObserveContent(m_targets.revision, m_targets.targets.size(), InspectorRegistry::Get().GetVersion());
    if (m_targets.IsGameObjectSelection())
    {
        ObserveContent(GetGameObjectIconRevision(), TagLayerSettings::GetRevision(), GetPrefabInspectorRevision());
        if (const auto* adapter = InspectorRegistry::Get().ResolveTargetAdapter(m_targets))
            ObserveContent(adapter->GetStructureVersion(m_targets));
        for (const auto& target : m_targets.targets)
        {
            const auto* object = dynamic_cast<const Engine::GameObject*>(NativeReflectionAdapter::ResolveObject(target));
            ObserveContent(object);
            if (!object)
                continue;
            for (const auto& component : object->GetComponents())
                if (component)
                    ObserveContent(component->IsSelfEnabled());
        }
    }
    for (auto& [path, entry] : m_componentEditors)
    {
        if (!entry.inCurrentLayout)
            continue;
        if (!entry.editor->CanRetainControls())
        {
            MarkContentDirty();
            continue;
        }
        auto& serialized = entry.editor->GetSerializedObject();
        (void)serialized.UpdateIfRequiredOrScript();
        ObserveContent(path, serialized.IsValid(), serialized.HasModifiedProperties(), serialized.GetContentRevision(), serialized.GetVersion().dataGeneration);
    }
    ObserveContent(m_serialized.get(), m_inspectorMode, m_serializedMode, IsLocked(), m_embedded, m_showSearch, m_search, m_error, m_collapsed, m_componentTarget, m_scrollOffsetY, m_scrollViewportHeight);
    if (m_serialized)
    {
        const auto version = m_serialized->GetVersion();
        ObserveContent(m_serialized->GetContentRevision(), version.dataGeneration, version.schemaGeneration, version.structureGeneration);
    }

    ObserveContent(m_openPrefabOverrides, m_openComponentMenu, m_openPropertyMenuPath, m_externalAssetHoverPath, m_componentPicker.IsOpen(), m_staticPopup.has_value(), m_arrayElementMenu.has_value(), m_numericDrag.has_value(), m_arrayDrag.has_value(), m_componentDrag.has_value(), m_colorPicker.has_value(), m_gradientPicker.has_value(), m_objectPicker.has_value());
    if (m_staticPopup)
        ObserveContent(StaticHistoryCursor(), m_staticPopup->mask, m_staticPopup->enabled);
    if (m_arraySelection)
        ObserveContent(m_arraySelection->arrayPath, m_arraySelection->indices);
    if (m_arrayDrag)
        ObserveContent(m_arrayDrag->dragging, m_arrayDrag->currentY);
    if (m_componentDrag)
        ObserveContent(m_componentDrag->dragging, m_componentDrag->currentY);
    if (m_referenceIconRevision)
        ObserveContent(*m_referenceIconRevision, AssetBrowser::GetActiveInstance(), GetObjectReferencePickerEntriesRevision());
    if (m_objectPicker)
    {
        const auto& picker = *m_objectPicker;
        ObserveContent(picker.propertyPath, picker.search, picker.page, picker.scrollOffset);
        if (picker.page != ObjectPickerSession::Page::Icons)
        {
            ObserveContent(GetObjectReferencePickerEntriesRevision(), AssetBrowser::GetActiveInstance());
            ObserveContent(picker.iconRevision ? *picker.iconRevision : 0u);
        }
    }
    if (m_colorPicker)
    {
        const auto& picker = *m_colorPicker;
        ObserveContent(picker.propertyPath, picker.hueDegrees, picker.saturation, picker.brightness, picker.value.a, picker.hexText, picker.eyedropperPicking);
        if (picker.eyedropperPicking)
            MarkContentDirty();
    }
}

Inspector::~Inspector()
{
    ClearComponentEditors();
}

void Inspector::ClearComponentEditors()
{
    for (auto& [key, entry] : m_componentEditors)
        if (entry.editor) entry.editor->Disable();
    m_componentEditors.clear();
}

void Inspector::Refresh()
{
    MarkContentDirty();
    if (m_serialized) m_serialized->Update();
}

void Inspector::SetEmbeddedTargets(InspectorTargetSet targets, std::string search)
{
    m_embedded = true;
    SetLocked(true);
    if (m_targets != targets)
    {
        ClearComponentEditors();
        m_colorPicker.reset();
        m_gradientPicker.reset();
        m_objectPicker.reset();
        m_staticPopup.reset();
        m_targets = std::move(targets);
        m_openPropertyMenuPath.clear();
        m_propertyMenu.Clear();
        m_numericDrag.reset();
        m_scrollOffsetY = 0.0f;
        m_serialized.reset();
        m_collapsed.clear();
        m_openComponentMenu.clear();
        m_componentMenuBuiltId.clear();
        m_openPrefabOverrides = false;
        m_prefabOverridesBuilt = false;
        m_arraySelection.reset();
        m_arrayElementMenu.reset();
        m_arrayElementMenuBuilt = false;
        m_componentDrag.reset();
        m_error.clear();
    }
    m_search = std::move(search);
}

void Inspector::UpdateTargets()
{
    const auto& selection = EditorSelectionService::Get().GetSelection();
    if (!IsLocked() && (m_targets.revision != selection.revision || m_targets != selection))
    {
        ClearComponentEditors();
        m_targets = selection;
        m_componentTarget = 0;
        m_componentPicker.ClearTarget();
        m_openPropertyMenuPath.clear();
        m_propertyMenu.Clear();
        m_numericDrag.reset();
        m_serialized.reset();
        m_colorPicker.reset();
        m_gradientPicker.reset();
        m_objectPicker.reset();
        m_staticPopup.reset();
        m_error.clear();
        m_collapsed.clear();
        m_openComponentMenu.clear();
        m_componentMenuBuiltId.clear();
        m_openPrefabOverrides = false;
        m_prefabOverridesBuilt = false;
        m_arraySelection.reset();
        m_arrayElementMenu.reset();
        m_arrayElementMenuBuilt = false;
        m_componentDrag.reset();
        m_scrollOffsetY = 0.0f;
    }
    if (!m_serialized || m_serializedMode != m_inspectorMode)
    {
        if (!m_targets.Empty())
        {
            if (auto backend = ResolveBackend(m_targets, m_inspectorMode))
            {
                m_serialized = std::make_shared<SerializedObject>(m_targets, std::move(backend), m_inspectorMode);
                m_serializedMode = m_inspectorMode;
            }
        }
    }
    else
    {
        (void)m_serialized->UpdateIfRequiredOrScript();
    }
}

void Inspector::SetInspectorMode(const SerializedInspectorMode mode)
{
    if (m_inspectorMode == mode)
        return;
    m_inspectorMode = mode;
    m_serialized.reset();
    m_serializedMode = mode;
    m_colorPicker.reset();
    m_gradientPicker.reset();
    m_objectPicker.reset();
    m_staticPopup.reset();
    m_openComponentMenu.clear();
    m_componentMenuBuiltId.clear();
    m_openPropertyMenuPath.clear();
    m_propertyMenu.Clear();
    m_openPrefabOverrides = false;
    m_prefabOverridesBuilt = false;
    m_arraySelection.reset();
    m_arrayElementMenu.reset();
    m_arrayElementMenuBuilt = false;
    m_componentDrag.reset();
    m_numericDrag.reset();
    m_collapsed.clear();
    m_error.clear();
    m_scrollOffsetY = 0.0f;
    Refresh();
}

std::string Inspector::GetDataModeName(const uint32_t index) const
{
    switch (index)
    {
    case 1u: return "Debug";
    case 2u: return "Debug Internal";
    default: return "Normal";
    }
}

uint32_t Inspector::GetDataMode() const
{
    switch (m_inspectorMode)
    {
    case SerializedInspectorMode::Debug: return 1u;
    case SerializedInspectorMode::DebugInternal: return 2u;
    default: return 0u;
    }
}

void Inspector::OnDisplayWindowMenu(UI::GenericMenu& menu)
{
    std::vector<UI::GenericMenuItem> modes;
    const uint32_t count = GetDataModeCount();
    modes.reserve(count);
    for (uint32_t index = 0u; index < count; ++index)
    {
        UI::GenericMenuItem item;
        item.label = GetDataModeName(index);
        item.checked = GetDataMode() == index;
        item.action = [this, index] { (void)SetDataMode(index); };
        modes.push_back(std::move(item));
    }
    menu.AddSubmenu("Data Mode", std::move(modes));
    menu.AddItem("Search Properties", [this]
                 {
        m_showSearch = !m_showSearch;
        if (!m_showSearch)
            m_search.clear();
        m_scrollOffsetY = 0.0f; },
                 m_showSearch);
    menu.AddItem("Lock", [this] { SetLocked(!IsLocked()); }, IsLocked());
}

void Inspector::OnLockChanged(const bool /*locked*/)
{
    Refresh();
}

void Inspector::OnDataModeChanged(const uint32_t /*previous*/, const uint32_t mode)
{
    switch (mode)
    {
    case 1u: SetInspectorMode(SerializedInspectorMode::Debug); break;
    case 2u: SetInspectorMode(SerializedInspectorMode::DebugInternal); break;
    default: SetInspectorMode(SerializedInspectorMode::Normal); break;
    }
}

Engine::Component* Inspector::ResolveComponent(int32_t componentId) const
{
    const auto id = componentId ? componentId : m_componentTarget;
    if (!id || !m_targets.IsSingleTarget()) return nullptr;
    auto* component = Object::IDToPointer<Engine::Component>(id);
    const auto* target = m_targets.Primary();
    auto* owner = target ? NativeReflectionAdapter::ResolveObject(*target) : nullptr;
    return component && component->gameobject() == owner ? component : nullptr;
}

bool Inspector::CanExecuteComponentCommand(const std::string& id, int32_t componentId) const
{
    const auto* component = ResolveComponent(componentId);
    if (!component || !component->gameobject()) return false;
    if (id == "copy") return true;
    if (!CaptureComponentObjectIdentifier(*component) || !NLS::Core::ServiceLocator::Contains<EditorUndoService>()) return false;
    const auto& undo = NLS_SERVICE(EditorUndoService);
    if (undo.IsFrozen() || undo.IsPending() || undo.IsPoisoned()) return false;
    if (id == "reset") return true;
    if (id == "paste")
    {
        if (!m_componentClipboard || m_componentClipboard->record.typeName.empty())
            return false;
        const auto type = component->GetType();
        return type.IsValid() && type.GetKey() == meta::MakeTypeKey(m_componentClipboard->record.typeName.c_str());
    }
    if (dynamic_cast<const Engine::TransformComponent*>(component)) return false;
    const auto& components = component->gameobject()->GetComponents();
    const auto found = std::find_if(components.begin(), components.end(), [component](const auto& candidate) {
        return candidate.get() == component;
    });
    if (found == components.end()) return false;
    const auto index = static_cast<size_t>(found - components.begin());
    if (id == "remove") return ComponentSearchPanel::GetRemovalBlockReason(component).empty();
    return (id == "up" && index > 1) || (id == "down" && index + 1 < components.size());
}

bool Inspector::ExecuteComponentCommand(const std::string& id, int32_t componentId)
{
    if (!CanExecuteComponentCommand(id, componentId)) return false;
    auto* component = ResolveComponent(componentId);
    auto* owner = component->gameobject();
    const auto& components = owner->GetComponents();
    const auto found = std::find_if(components.begin(), components.end(), [component](const auto& candidate) {
        return candidate.get() == component;
    });
    const auto index = static_cast<size_t>(found - components.begin());
    if (id == "copy")
    {
        m_componentClipboard = CaptureComponentSnapshot(*component, index);
        return m_componentClipboard.has_value();
    }
    ComponentStructureEditOperation operation;
    operation.componentIdentifier = *CaptureComponentObjectIdentifier(*component);
    if (id == "reset") operation.kind = ComponentStructureEditKind::Reset;
    else if (id == "paste")
    {
        operation.kind = ComponentStructureEditKind::PasteValues;
        operation.pastedValues = *m_componentClipboard;
    }
    else if (id == "remove") operation.kind = ComponentStructureEditKind::Remove;
    else
    {
        operation.kind = ComponentStructureEditKind::Move;
        operation.destinationIndex = id == "up" ? index - 1 : index + 1;
    }
    const auto handle = InspectorTargetHandle::FromObject(*owner, InspectorTargetKind::GameObject);
    auto info = BuildInspectorUndoCommandInfo(id + " " + component->GetType().GetName(), {handle},
        PropertyPath("GameObject.components"));
    auto before = CaptureComponentStructure(*owner);
    info.estimatedBytes = sizeof(ComponentStructureSnapshot) + before.components.size() * sizeof(ComponentSnapshot);
    const auto target = CaptureComponentStructureOwner(*owner, info);
    if (!target) return false;
    const auto result = ExecuteComponentStructureEdit(NLS_SERVICE(EditorUndoService), std::move(info), *target,
        std::move(before), std::move(operation));
    if (result.Succeeded()) Refresh();
    return result.Succeeded();
}

bool Inspector::MoveComponentToIndex(const int32_t componentId, const size_t destinationIndex)
{
    auto* component = ResolveComponent(componentId);
    if (!component || !component->gameobject() ||
        dynamic_cast<const Engine::TransformComponent*>(component))
        return false;
    if (!CaptureComponentObjectIdentifier(*component) ||
        !NLS::Core::ServiceLocator::Contains<EditorUndoService>())
        return false;
    const auto& undo = NLS_SERVICE(EditorUndoService);
    if (undo.IsFrozen() || undo.IsPending() || undo.IsPoisoned())
        return false;

    auto* owner = component->gameobject();
    const auto& components = owner->GetComponents();
    const auto found = std::find_if(components.begin(), components.end(),
        [component](const auto& candidate) { return candidate.get() == component; });
    if (found == components.end())
        return false;
    const size_t index = static_cast<size_t>(found - components.begin());
    if (components.size() < 2u)
        return false;
    const size_t destination = std::clamp(destinationIndex, size_t{1}, components.size() - 1u);
    if (destination == index)
        return false;

    ComponentStructureEditOperation operation;
    operation.componentIdentifier = *CaptureComponentObjectIdentifier(*component);
    operation.kind = ComponentStructureEditKind::Move;
    operation.destinationIndex = destination;

    const auto handle = InspectorTargetHandle::FromObject(*owner, InspectorTargetKind::GameObject);
    auto info = BuildInspectorUndoCommandInfo("Move " + component->GetType().GetName(), {handle},
        PropertyPath("GameObject.components"));
    auto before = CaptureComponentStructure(*owner);
    info.estimatedBytes = sizeof(ComponentStructureSnapshot) + before.components.size() * sizeof(ComponentSnapshot);
    const auto target = CaptureComponentStructureOwner(*owner, info);
    if (!target)
        return false;
    const auto result = ExecuteComponentStructureEdit(NLS_SERVICE(EditorUndoService), std::move(info), *target,
        std::move(before), std::move(operation));
    if (result.Succeeded())
        Refresh();
    return result.Succeeded();
}

std::optional<ComponentEditorRegistration> Inspector::ResolveComponentEditorFor(const PropertyNode& componentNode) const
{
    if (!componentNode.valueType.IsValid() || !componentNode.isComponent)
        return std::nullopt;

    auto& registry = InspectorRegistry::Get();
    const auto defaultEditor = [&componentNode]() -> std::optional<ComponentEditorRegistration>
    {
        ComponentEditorRegistration registration;
        registration.inspectedType = componentNode.valueType;
        registration.identifier = "builtin.default-component-editor";
        registration.isFallback = true;
        registration.supportsMultiObject = true;
        registration.create = [] { return std::make_unique<DefaultComponentEditor>(); };
        return registration;
    };

    const auto scriptComponentType = meta::ResolveTypeByName("NLS::Scripting::ScriptComponent", false);
    if (scriptComponentType.IsValid() && componentNode.valueType == scriptComponentType)
    {
        const auto* object = NativeReflectionAdapter::ResolveObject(componentNode.target);
        const auto* script = dynamic_cast<const NLS::Scripting::ScriptComponent*>(object);
        const auto* descriptor = script ? script->GetScriptTypeDescriptor() : nullptr;
        if (descriptor != nullptr && !descriptor->name.empty())
            if (const auto registration = registry.ResolveScriptComponentEditor(descriptor->name))
                return registration;
        return defaultEditor();
    }
    if (const auto registration = registry.ResolveComponentEditor(componentNode.valueType))
        return registration;
    return defaultEditor();
}

std::shared_ptr<ComponentEditor> Inspector::EnsureComponentEditor(
    const PropertyNode& componentNode, const ComponentEditorRegistration& registration)
{
    const auto key = componentNode.path.ToString();
    const auto found = m_componentEditors.find(key);
    if (found != m_componentEditors.end())
    {
        if (found->second.registration == registration.identifier)
        {
            found->second.inCurrentLayout = true;
            return found->second.editor;
        }
        if (found->second.editor)
            found->second.editor->Disable();
        m_componentEditors.erase(found);
    }

    auto editor = registration.create ? registration.create() : nullptr;
    if (!editor)
        return nullptr;
    ComponentEditorCacheEntry entry;
    entry.editor = std::move(editor);
    entry.registration = registration.identifier;
    entry.inCurrentLayout = true;
    const auto inserted = m_componentEditors.emplace(key, std::move(entry));
    return inserted.first->second.editor;
}

bool Inspector::ShouldBuildRow(const float y, const float height) const
{
    // The visible band plus one row on each side is mandatory. Rows further
    // into the overscan wait for budget; rows outside the overscan never
    // become elements, which is the point of viewport virtualisation.
    constexpr float overscanRows = 3.0f;
    const float visibleTop = m_scrollOffsetY - rowHeight;
    const float visibleBottom = m_scrollOffsetY + m_scrollViewportHeight + rowHeight;
    const bool inVisibleBand = y + height >= visibleTop && y <= visibleBottom;
    if (inVisibleBand)
        return true;
    const float overscan = overscanRows * rowHeight;
    const bool inOverscan = y + height >= visibleTop - overscan &&
        y <= visibleBottom + overscan;
    if (!inOverscan)
        return false;
    return std::chrono::steady_clock::now() <= m_buildDeadline;
}

bool Inspector::AppendDefaultComponentBody(UI::UIElement& content, const PropertyNode& componentNode,
                                           const std::shared_ptr<ComponentEditor>& editor, const InspectorTargetSet& editorTargets,
                                           const unsigned componentDepth, float& y, const float width, const bool componentAvailable)
{
    // Component fields are padded from the inspector edge, not from the component's depth in the
    // presentation tree: the titlebar spans the width and its body starts at the same left edge.
    (void)componentDepth;
    auto& serialized = editor->GetSerializedObject();
    const auto componentPrefix = componentNode.path.ToString() + ".";
    std::unordered_set<std::string> relativeCollapsed;
    for (const auto& path : m_collapsed)
        if (path.starts_with(componentPrefix))
            relativeCollapsed.insert(path.substr(componentPrefix.size()));
    const auto properties = InspectorProjectionBuilder::BuildPropertyProjection(
        serialized, editorTargets, m_search, &relativeCollapsed);
    const auto revision = m_targets.revision;

    const auto applyArrayMutation = [this, editor, revision, componentAvailable, componentPrefix](
                                        const std::string& arrayPath, const PropertyNode& node, auto&& mutate)
    {
        if (!componentAvailable || (!IsLocked() && EditorSelectionService::Get().GetSelection().revision != revision))
            return;
        auto& object = editor->GetSerializedObject();
        const auto array = object.FindProperty(arrayPath);
        if (!array || !array.IsArray() || !array.IsEditable() || !mutate(array))
            return;
        if (!object.ApplyModifiedProperties())
        {
            m_error = object.GetLastError();
            object.DiscardModifiedProperties();
            return;
        }
        const auto elementPrefix = arrayPath + ".Array.data[";
        std::erase_if(m_collapsed, [&](const std::string& path)
        {
            const auto fullPrefix = componentPrefix + elementPrefix;
            return path.starts_with(fullPrefix);
        });
        m_error.clear();
        if (m_propertyCommitted)
            m_propertyCommitted(node);
    };

    std::function<void(const PropertyNode&, unsigned)> append;
    append = [&](const PropertyNode& projected, const unsigned nestedDepth)
    {
        const auto rawPath = projected.path.ToString();
        PropertyNode node = projected;
        if (componentNode.isTransform && nestedDepth == 0u && m_inspectorMode == SerializedInspectorMode::Normal)
        {
            struct TransformField
            {
                std::string_view path;
                const char* label;
                const char* tooltip;
                meta::Variant initial;
            };
            static const std::array fields{
                TransformField{"localPosition", "Position", "Position relative to the parent.", meta::Variant(Maths::Vector3::Zero)},
                TransformField{"localRotation", "Rotation", "Euler angles in degrees relative to the parent.", meta::Variant(Maths::Quaternion::Identity)},
                TransformField{"localScale", "Scale", "Scale relative to the parent.", meta::Variant(Maths::Vector3::One)}};
            const auto it = std::find_if(fields.begin(), fields.end(), [&](const auto& field)
                                         { return field.path == rawPath; });
            if (it != fields.end())
            {
                node.displayName = it->label;
                node.metadata.tooltip = it->tooltip;
                node.defaultValue = it->initial;
            }
        }
        if (m_inspectorMode != SerializedInspectorMode::Normal && !node.fieldName.empty())
            node.displayName = node.fieldName;
        node.path = componentNode.path.Field(rawPath);
        node.target = componentNode.target;
        SetPropertyNodeTargets(node, editorTargets.targets);
        const auto cursor = serialized.FindProperty(rawPath);
        if (!cursor)
            return;
        const float x = contentLeft + IndentForDepth(nestedDepth);
        y += (std::max)(0.0f, node.metadata.spaceBefore);
        if (!node.metadata.header.empty())
        {
            if (ShouldBuildRow(y, rowHeight))
                AddLabel(content, "component-property-header/" + node.path.ToString(),
                    node.metadata.header, x, y, width - x - contentRight);
            y += rowHeight + gap;
        }
        const auto element = ParseArrayElementAddress(rawPath);
        const auto* arrayProjection = element ? FindProjectedProperty(properties, element->arrayPath) : nullptr;
        const bool canReorderArrayElements = arrayProjection == nullptr || !arrayProjection->metadata.nonReorderable;
        const bool hasChildren = !projected.children.empty() || projected.kind == InspectorPropertyKind::Array;
        if (hasChildren)
        {
            const auto displayPath = node.path.ToString();
            const bool open = !m_collapsed.contains(displayPath) || !m_search.empty();
            const bool buildHeader = ShouldBuildRow(y, rowHeight);
            if (projected.kind == InspectorPropertyKind::Array && buildHeader)
            {
                const float addWidth = 24.0f;
                const float sizeWidth = 60.0f;
                const float sizeLabel = 28.0f;
                const float foldoutWidth = (std::max)(0.0f,
                    width - x - addWidth - sizeWidth - sizeLabel - 2.0f * gap - contentRight);
                AddFoldoutRow(content, "component-array/" + displayPath, node.displayName, open,
                    x, y, foldoutWidth,
                    [this, displayPath, open]
                    {
                        if (open) m_collapsed.insert(displayPath);
                        else m_collapsed.erase(displayPath);
                    });
                const auto sizes = cursor.GetArraySizes();
                const bool mixedSize = sizes.size() > 1u &&
                    std::any_of(sizes.begin() + 1, sizes.end(), [&](const size_t size) { return size != sizes.front(); });
                const auto currentSize = cursor.IsFixedBuffer() ? cursor.GetFixedBufferSize() : cursor.GetArraySize();
                PruneArraySelection(rawPath, currentSize);
                const bool resizable = componentAvailable && cursor.IsEditable() && !cursor.IsFixedBuffer();
                PropertyNode sizeNode = node;
                sizeNode.path = node.path.ArraySize();
                sizeNode.kind = InspectorPropertyKind::SignedInteger32;
                sizeNode.valueType = NLS_TYPEOF(int32_t);
                sizeNode.displayName = "Size";
                sizeNode.metadata = {};
                sizeNode.metadata.min = 0.0f;
                PropertyValueCommit sizeCommit;
                if (resizable)
                    sizeCommit = [this, applyArrayMutation, rawPath, sizeNode](meta::Variant value, uint64_t)
                    {
                        const auto requested = value.GetValue<int32_t>();
                        if (requested >= 0)
                        {
                            applyArrayMutation(rawPath, sizeNode, [requested](const SerializedProperty& array)
                            {
                                return array.SetArraySize(static_cast<size_t>(requested));
                            });
                            if (m_arraySelection && m_arraySelection->arrayPath == rawPath)
                                m_arraySelection.reset();
                        }
                    };
                auto& sizeCaption = AddLabel(content, "component-array-size/" + displayPath, "Size",
                    x + foldoutWidth + gap, y, sizeLabel, true);
                if (!resizable)
                    sizeCaption.AddClass("editor-property-label--read-only");
                const auto sizeValue = static_cast<int32_t>((std::min)(
                    currentSize, static_cast<size_t>((std::numeric_limits<int32_t>::max)())));
                auto sizeField = BuildInspectorValueField(sizeNode, meta::Variant(sizeValue), mixedSize,
                    std::move(sizeCommit));
                Place(*sizeField, x + foldoutWidth + gap + sizeLabel, y, sizeWidth, rowHeight);
                content.AddChild(std::move(sizeField));
                AddButton(content, "component-array-add/" + displayPath, "+",
                    width - contentRight - addWidth, y, addWidth,
                    [applyArrayMutation, rawPath, node]
                    {
                        applyArrayMutation(rawPath, node, [](const SerializedProperty& array)
                        {
                            if (array.GetArraySize() >= static_cast<size_t>((std::numeric_limits<int32_t>::max)()))
                                return false;
                            return array.SetArraySize(array.GetArraySize() + 1u);
                        });
                    }, resizable);
            }
            else if (element && buildHeader)
            {
                const float elementControlsWidth = canReorderArrayElements ? 86.0f : 42.0f;
                const float foldoutWidth = (std::max)(0.0f, width - x - elementControlsWidth - contentRight);
                const auto displayPath = node.path.ToString();
                const bool open = !m_collapsed.contains(displayPath) || !m_search.empty();
                const auto arrayPath = element->arrayPath;
                const size_t elementIndex = element->index;
                const auto array = serialized.FindProperty(arrayPath);
                const bool canDrag = canReorderArrayElements && componentAvailable && array && array.IsEditable() && !array.IsFixedBuffer();
                const size_t arraySize = array ? array.GetMinArraySize() : 0u;
                const auto* arrayProjection = FindProjectedProperty(properties, arrayPath);
                const PropertyNode arrayNode = arrayProjection ? *arrayProjection : node;
                auto& header = AddFoldoutRow(content, "component-array-element/" + displayPath,
                    node.displayName, open, x, y, foldoutWidth,
                    [this, arrayPath, elementIndex, displayPath, open](UI::UIEvent& event)
                    {
                        if (m_suppressArrayClick)
                        {
                            m_suppressArrayClick = false;
                            return;
                        }
                        const bool additive = (event.modifiers &
                            static_cast<uint32_t>(UI::UIInputModifierControl | UI::UIInputModifierSuper)) != 0u;
                        const bool range = (event.modifiers & UI::UIInputModifierShift) != 0u;
                        if (additive || range)
                        {
                            SelectArrayElement(arrayPath, elementIndex, additive, range);
                            return;
                        }
                        SelectArrayElement(arrayPath, elementIndex, false, false);
                        if (open) m_collapsed.insert(displayPath);
                        else m_collapsed.erase(displayPath);
                    });
                if (IsArrayElementSelected(arrayPath, elementIndex))
                    header.AddClass("editor-array-element--selected");
                header.AddEventListener(UI::UIEventType::ContextMenu,
                    [this, applyArrayMutation, arrayPath, arrayNode, elementIndex, displayPath, arraySize,
                        canReorder = canReorderArrayElements](UI::UIEvent& event)
                    {
                        if (!IsArrayElementSelected(arrayPath, elementIndex))
                            SelectArrayElement(arrayPath, elementIndex, false, false);
                        std::vector<size_t> indices;
                        if (m_arraySelection && m_arraySelection->arrayPath == arrayPath)
                            indices = m_arraySelection->indices;
                        if (std::find(indices.begin(), indices.end(), elementIndex) == indices.end())
                            indices.assign(1u, elementIndex);
                        const auto apply = [applyArrayMutation, arrayPath, arrayNode](
                            const std::function<bool(const SerializedProperty&)>& mutate)
                        {
                            applyArrayMutation(arrayPath, arrayNode,
                                [&mutate](const SerializedProperty& arrayProperty)
                                {
                                    return mutate(arrayProperty);
                                });
                        };
                        OpenArrayElementMenu(arrayPath, displayPath, indices, elementIndex, arraySize,
                            canReorder, event.position, apply);
                        m_openPropertyMenuPath.clear();
                        event.StopPropagation();
                    });
                m_arrayRows.push_back({arrayPath, elementIndex,
                    m_scrollRegionTop + y - m_scrollOffsetY, rowHeight});
                if (canDrag)
                {
                    const auto move = [this, applyArrayMutation, arrayPath, arrayNode](
                        const std::vector<size_t>& sources, const size_t insert)
                    {
                        bool moved = false;
                        applyArrayMutation(arrayPath, arrayNode,
                            [&moved, &sources, insert](const SerializedProperty& arrayProperty)
                            {
                                moved = MoveArrayElementBlock(arrayProperty, sources, insert);
                                return moved;
                            });
                        if (moved)
                            UpdateArraySelectionAfterMove(arrayPath, sources, insert);
                    };
                    header.AddEventListener(UI::UIEventType::PointerDown,
                        [this, arrayPath, arrayNode, elementIndex, move](UI::UIEvent& event)
                        {
                            BeginArrayDrag(arrayPath, arrayNode, elementIndex, move, event.position.y);
                        });
                    header.AddEventListener(UI::UIEventType::PointerMove,
                        [this, arrayPath, elementIndex](UI::UIEvent& event)
                        {
                            if (!m_arrayDrag || m_arrayDrag->arrayPath != arrayPath ||
                                m_arrayDrag->sourceIndex != elementIndex)
                                return;
                            UpdateArrayDragPointer(event.position.y);
                        });
                    header.AddEventListener(UI::UIEventType::PointerUp, [this](UI::UIEvent&)
                    {
                        if (!m_arrayDrag)
                            return;
                        if (m_arrayDrag->dragging)
                        {
                            m_suppressArrayClick = true;
                            EndArrayDrag();
                        }
                        else
                        {
                            m_arrayDrag.reset();
                        }
                    });
                }
                const auto commonSize = array ? array.GetMinArraySize() : 0u;
                const bool canEditArray = array && array.IsEditable() && !array.IsFixedBuffer();
                constexpr float controlWidth = 20.0f;
                constexpr float controlGap = 2.0f;
                const auto addElementCommand = [&](const std::string& command, const std::string& label,
                                                   const float offset, const bool enabled)
                {
                    AddButton(content, "component-array-" + command + "/" + displayPath, label,
                        width - contentRight - elementControlsWidth + offset, y, controlWidth,
                        [applyArrayMutation, element = *element, node, command]
                        {
                            applyArrayMutation(element.arrayPath, node, [element, command](const SerializedProperty& arrayProperty)
                            {
                                if (command == "up")
                                    return element.index > 0u && arrayProperty.MoveArrayElement(element.index, element.index - 1u);
                                if (command == "down")
                                    return arrayProperty.MoveArrayElement(element.index, element.index + 1u);
                                if (command == "duplicate")
                                {
                                    const std::array<size_t, 1> indices{element.index};
                                    return arrayProperty.DuplicateArrayElements(indices);
                                }
                                return arrayProperty.DeleteArrayElementAtIndex(element.index);
                            });
                        }, enabled);
                };
                const float duplicateOffset = canReorderArrayElements ? 2.0f * (controlWidth + controlGap) : 0.0f;
                if (canReorderArrayElements)
                {
                    addElementCommand("up", "^", 0.0f, componentAvailable && canEditArray && element->index > 0u && element->index < commonSize);
                    addElementCommand("down", "v", controlWidth + controlGap, componentAvailable && canEditArray && element->index + 1u < commonSize);
                }
                addElementCommand("duplicate", "+", duplicateOffset, componentAvailable && canEditArray && element->index < commonSize);
                addElementCommand("remove", "x", duplicateOffset + controlWidth + controlGap, componentAvailable && canEditArray && element->index < commonSize);
            }
            else if (buildHeader)
            {
                const auto displayPath = node.path.ToString();
                const bool open = !m_collapsed.contains(displayPath) || !m_search.empty();
                AddFoldoutRow(content, "component-group/" + displayPath, node.displayName, open,
                    x, y, width - x - contentRight,
                    [this, displayPath, open]
                    {
                        if (open) m_collapsed.insert(displayPath);
                        else m_collapsed.erase(displayPath);
                    });
            }
            y += rowHeight + gap;
            if (open)
                for (const auto& child : projected.children)
                    append(child, nestedDepth + 1u);
            return;
        }

        const auto value = cursor.GetValue();
        const float fieldHeight = GetInspectorValueFieldHeight(node, value, cursor.IsEditable() && componentAvailable);
        const bool build = ShouldBuildRow(y, fieldHeight);
        const float elementControlsWidth = element ? (canReorderArrayElements ? 86.0f : 42.0f) : 0.0f;
        const auto prefabRevert = FindPrefabRevertAction(node);
        const float prefabControlWidth = prefabRevert.has_value() ? 48.0f : 0.0f;
        float labelWidth = InspectorLabelWidth(width, x, elementControlsWidth + prefabControlWidth);
        if (componentNode.isTransform && m_inspectorMode == SerializedInspectorMode::Normal)
            labelWidth = (std::min)(labelWidth, (std::max)(68.0f, width - 212.0f));
        const auto displayName = node.displayName;
        const bool prefabOverride = node.prefabOverride != PrefabOverrideState::None;
        // The Transform's Scale row carries the proportional-scale toggle at the end of its
        // label area, the way the reference editor does: the toggle is the flag's only editor,
        // and the flag itself is hidden from the body.
        const bool scaleRow = componentNode.isTransform && m_inspectorMode == SerializedInspectorMode::Normal &&
            rawPath == "localScale";
        UI::Label* propertyLabel = nullptr;
        if (build)
        {
            auto& label = AddLabel(content, "component-property-label/" + node.path.ToString(), displayName,
                x, y, labelWidth - gap - (scaleRow ? gap + rowHeight : 0.0f), true);
            propertyLabel = &label;
            if (prefabOverride)
            {
                label.AddClass("editor-property-label--prefab-override");
                AddPrefabOverrideMargin(content, "component-prefab-margin/" + node.path.ToString(),
                    x - 4.0f, y, fieldHeight);
            }
            if (scaleRow)
            {
                bool constrain = false;
                const auto flag = serialized.FindProperty("constrainProportionsScale");
                const auto flagValue = flag.GetValue();
                if (flagValue.IsValid())
                    constrain = flagValue.GetValue<bool>();
                auto toggle = std::make_unique<UI::Button>("component-constrain-scale/" + node.path.ToString());
                toggle->AddClass("editor-constrain-scale-button");
                toggle->SetSelected(constrain);
                toggle->SetTooltip(constrain ? "Disable constrained proportions" : "Enable constrained proportions");
                toggle->SetAccessibilityLabel(toggle->GetTooltip());
                Place(*toggle, x + labelWidth - gap - rowHeight, y, rowHeight, fieldHeight);
                if (m_iconPainter)
                {
                    auto icon = m_iconPainter->MakeIconElement("component-constrain-scale-icon/" + node.path.ToString(),
                        InspectorConstrainScale, {12.0f, 12.0f}, IconState::Normal);
                    if (icon)
                    {
                        icon->SetInteractive(false);
                        Place(*icon, (rowHeight - 12.0f) * 0.5f, (fieldHeight - 12.0f) * 0.5f, 12.0f, 12.0f);
                        toggle->AddChild(std::move(icon));
                    }
                }
                toggle->AddEventListener(UI::UIEventType::Click,
                    [this, editor, revision, constrain](UI::UIEvent&)
                    {
                        if (!IsLocked() && EditorSelectionService::Get().GetSelection().revision != revision)
                            return;
                        auto& object = editor->GetSerializedObject();
                        const auto flag = object.FindProperty("constrainProportionsScale");
                        if (!flag || !flag.SetValue(meta::Variant(!constrain)))
                            return;
                        if (!object.ApplyModifiedProperties())
                        {
                            m_error = object.GetLastError();
                            object.DiscardModifiedProperties();
                        }
                        else
                        {
                            m_error.clear();
                            Refresh();
                        }
                    });
                content.AddChild(std::move(toggle));
            }
        }
        PropertyValueCommit commit;
        const bool propertyEnabled = cursor.IsEditable() && !node.readOnly && !node.metadata.readOnly;
        if (build && !propertyEnabled)
            propertyLabel->AddClass("editor-property-label--read-only");
        if (propertyEnabled && componentAvailable)
        {
            // The Transform's Scale row honours its proportional-scale flag: editing one axis
            // multiplies the other two by the same ratio, so the three stay in the proportion
            // they had. Every other vector row commits only the edited component.
            const bool proportionalScaleRow = componentNode.isTransform && rawPath == "localScale";
            commit = [this, editor, rawPath, node, revision, value, proportionalScaleRow](meta::Variant next, uint64_t componentMask)
            {
                if (!IsLocked() && EditorSelectionService::Get().GetSelection().revision != revision)
                    return;
                auto& object = editor->GetSerializedObject();
                const auto target = object.FindProperty(rawPath);
                if (!target || !target.IsEditable())
                    return;
                if (proportionalScaleRow && componentMask != ~0ull && value.IsValid() &&
                    next.IsValid() && next.GetType() == NLS_TYPEOF(Maths::Vector3))
                {
                    const auto flag = object.FindProperty("constrainProportionsScale");
                    const auto flagValue = flag.GetValue();
                    if (flagValue.IsValid() && flagValue.GetValue<bool>())
                    {
                        const auto before = value.GetValue<Maths::Vector3>();
                        const auto after = next.GetValue<Maths::Vector3>();
                        size_t edited = 3u;
                        for (size_t index = 0u; index < 3u; ++index)
                        {
                            if ((componentMask & (1ull << index)) != 0u)
                            {
                                edited = index;
                                break;
                            }
                        }
                        const float from = before.array[edited];
                        if (edited < 3u && from != 0.0f)
                        {
                            const float ratio = after.array[edited] / from;
                            auto scaled = before;
                            scaled.array[edited] = after.array[edited];
                            for (size_t index = 0u; index < 3u; ++index)
                            {
                                // The edited axis keeps the value the user typed; the other two
                                // take the same ratio so the proportion is preserved.
                                if (index != edited)
                                    scaled.array[index] = before.array[index] * ratio;
                            }
                            next = meta::Variant(scaled);
                            componentMask = 0b111ull;
                        }
                    }
                }
                const bool staged = componentMask == ~0ull
                    ? target.SetValue(next)
                    : target.SetValueComponents(next, componentMask);
                if (!staged)
                    return;
                if (!object.ApplyModifiedProperties())
                {
                    m_error = object.GetLastError();
                    object.DiscardModifiedProperties();
                }
                else
                {
                    m_error.clear();
                    if (m_propertyCommitted)
                        m_propertyCommitted(node);
                }
            };
        }
        if (build)
        {
            const auto referenceCommit = commit;
            std::unique_ptr<UI::UIElement> field;
            if (const auto registration = InspectorRegistry::Get().ResolvePropertyDrawer(node))
            {
                if (registration->build)
                    field = registration->build(node, value, cursor.HasMultipleDifferentValues(), commit);
                else if (registration->draw)
                    field = BuildImGuiPropertyDrawer(node, value, cursor.HasMultipleDifferentValues(), commit, *registration);
            }
            if (!field)
                field = BuildValueField(node, value, cursor.HasMultipleDifferentValues(), std::move(commit));
            if (!node.metadata.tooltip.empty())
                field->SetTooltip(node.metadata.tooltip);
            const bool fieldEnabled = componentAvailable && propertyEnabled;
            field->SetEnabled(fieldEnabled);
            if (!fieldEnabled)
                UI::DisabledScope::Apply(*field);
            const float fieldX = x + labelWidth;
            const float fieldWidth = width - x - labelWidth - contentRight - elementControlsWidth - prefabControlWidth;
            Place(*field, fieldX, y, fieldWidth, fieldHeight);
            BindPropertyActions(*propertyLabel, *field, node, cursor, value, referenceCommit);
            content.AddChild(std::move(field));
            if (node.kind == InspectorPropertyKind::ObjectReference && fieldEnabled &&
                referenceCommit)
            {
                m_externalAssetDropZones.push_back(
                    { { fieldX, m_scrollRegionTop + y - m_scrollOffsetY, fieldWidth, fieldHeight },
                        node, value, referenceCommit });
                if (m_externalAssetHoverPath == node.path.ToString())
                    AddObjectDropHighlight(content, "component-reference-drop/" + node.path.ToString(),
                        fieldX, y, fieldWidth, fieldHeight);
            }
            if (prefabRevert)
            {
                const auto target = node;
                AddButton(content, "component-prefab-revert/" + node.path.ToString(), prefabRevert->label,
                    width - contentRight - elementControlsWidth - prefabControlWidth, y, prefabControlWidth,
                    [this, target, editor]
                    {
                        std::string error;
                        if (!ExecutePrefabInspectorAction(target, PrefabInspectorActionKind::Revert, error))
                            m_error = std::move(error);
                        else
                        {
                            m_error.clear();
                            editor->GetSerializedObject().Update();
                        }
                    }, prefabRevert->enabled);
            }
            if (element)
            {
                const auto array = serialized.FindProperty(element->arrayPath);
                const auto commonSize = array ? array.GetMinArraySize() : 0u;
                const bool canEditArray = array && array.IsEditable() && !array.IsFixedBuffer();
                constexpr float controlWidth = 20.0f;
                constexpr float controlGap = 2.0f;
                const auto addElementCommand = [&](const std::string& command, const std::string& label,
                                                   const float offset, const bool enabled)
                {
                    AddButton(content, "component-array-" + command + "/" + node.path.ToString(), label,
                        width - contentRight - elementControlsWidth + offset, y, controlWidth,
                        [applyArrayMutation, element = *element, node, command]
                        {
                            applyArrayMutation(element.arrayPath, node, [element, command](const SerializedProperty& arrayProperty)
                            {
                                if (command == "up")
                                    return element.index > 0u && arrayProperty.MoveArrayElement(element.index, element.index - 1u);
                                if (command == "down")
                                    return arrayProperty.MoveArrayElement(element.index, element.index + 1u);
                                if (command == "duplicate")
                                {
                                    const std::array<size_t, 1> indices{element.index};
                                    return arrayProperty.DuplicateArrayElements(indices);
                                }
                                return arrayProperty.DeleteArrayElementAtIndex(element.index);
                            });
                        }, enabled);
                };
                const float duplicateOffset = canReorderArrayElements ? 2.0f * (controlWidth + controlGap) : 0.0f;
                if (canReorderArrayElements)
                {
                    addElementCommand("up", "^", 0.0f, componentAvailable && canEditArray && element->index > 0u && element->index < commonSize);
                    addElementCommand("down", "v", controlWidth + controlGap, componentAvailable && canEditArray && element->index + 1u < commonSize);
                }
                addElementCommand("duplicate", "+", duplicateOffset, componentAvailable && canEditArray && element->index < commonSize);
                addElementCommand("remove", "x", duplicateOffset + controlWidth + controlGap, componentAvailable && canEditArray && element->index < commonSize);
            }
        }
        y += fieldHeight + gap;
    };
    for (const auto& property : properties)
        append(property, 0u);
    if (properties.empty())
    {
        AddPanelMessage(content, "component-default-empty/" + componentNode.path.ToString(),
            "No matching properties", contentLeft, y, width - contentLeft - contentRight);
        y += rowHeight + gap;
    }
    return true;
}

bool Inspector::AppendComponentEditorBody(UI::UIElement& content, const PropertyNode& componentNode,
    const unsigned depth, float& y, const float width)
{
    (void)depth;
    const auto registration = ResolveComponentEditorFor(componentNode);
    if (!registration)
        return false;
    InspectorTargetSet editorTargets;
    editorTargets.targets = GetPropertyNodeTargets(componentNode);
    editorTargets.revision = m_targets.revision;
    editorTargets.Normalize();
    if (!editorTargets.IsSingleTarget() && !registration->supportsMultiObject)
    {
        AddLabel(content, "component-editor-multi/" + componentNode.path.ToString(),
            "This component editor does not support multi-object editing", contentLeft, y,
            width - contentLeft - contentRight);
        y += rowHeight + gap;
        return false;
    }

    const auto editor = EnsureComponentEditor(componentNode, *registration);
    if (!editor)
        return false;
    editor->UpdateSerializedObject(componentNode, m_inspectorMode);
    // A disabled behaviour still exposes its serialized properties in the Inspector.
    const bool componentAvailable = std::all_of(editorTargets.targets.begin(), editorTargets.targets.end(), [](const auto& target)
                                                { return dynamic_cast<const Engine::Component*>(NativeReflectionAdapter::ResolveObject(target)) != nullptr; });
    if (registration->identifier == "builtin.default-component-editor")
        return AppendDefaultComponentBody(content, componentNode, editor, editorTargets, depth, y, width, componentAvailable);

    const auto startY = y;
    int32_t rowIndex = 0;
    const auto nextId = [&](const std::string_view prefix)
    {
        return std::string(prefix) + "/" + componentNode.path.ToString() + "/" + std::to_string(rowIndex++);
    };

    ComponentEditorContextCallbacks callbacks;
    callbacks.drawProperty = [this, &content, &y, width, depth, componentNode, editor, nextId, componentAvailable](
                                 const SerializedProperty& property, const ComponentEditorPropertyOptions& options) mutable
    {
        if (!property)
            return false;
        const std::string rawPath(property.GetPropertyPath());
        const std::string relativePath = RelativeEditorPropertyPath(editor->GetSerializedObject(), rawPath);
        const std::string expectedPath = componentNode.path.ToString() + "." + relativePath;
        const auto* projected = FindProjectionProperty(componentNode, expectedPath);

        PropertyNode node = projected ? *projected : componentNode;
        node.path = PropertyPath(expectedPath);
        node.fieldName = LastPathComponent(relativePath);
        node.displayName = options.label.empty() ? (projected ? projected->displayName : node.fieldName) : options.label;
        if (m_inspectorMode != SerializedInspectorMode::Normal)
            node.displayName = node.fieldName;
        node.kind = options.kind.value_or(projected ? projected->kind
            : InspectorProjectionBuilder::GetPropertyKind(property));
        node.metadata = property.GetMetadata();
        node.readOnly = !property.IsEditable();
        node.valueState = property.GetValueState();
        node.prefabOverride = property.IsPrefabOverride()
            ? PrefabOverrideState::PropertyOverride
            : PrefabOverrideState::None;
        node.target = componentNode.target;
        if (!options.choices.empty())
            node.choices = options.choices;
        if (!options.tooltip.empty())
            node.metadata.tooltip = options.tooltip;
        if (!options.forceVisible && node.metadata.hideInInspector)
            return false;

        const float x = contentLeft;
        y += (std::max)(0.0f, node.metadata.spaceBefore);
        if (!node.metadata.header.empty())
        {
            if (ShouldBuildRow(y, rowHeight))
                AddLabel(content, nextId("component-property-header"), node.metadata.header,
                    x, y, width - x - contentRight);
            y += rowHeight + gap;
        }
        const float labelWidth = InspectorLabelWidth(width, x);
        const auto value = property.GetValue();
        const bool mixed = property.HasMultipleDifferentValues();
        const float fieldHeight = GetInspectorValueFieldHeight(node, value);
        const bool build = ShouldBuildRow(y, fieldHeight);

        const auto revision = m_targets.revision;
        PropertyValueCommit commit;
        if (property.IsEditable() && !node.readOnly && !node.metadata.readOnly && componentAvailable)
        {
            commit = [this, editor, rawPath, node, revision](meta::Variant value, uint64_t componentMask)
            {
                if (!IsLocked() && EditorSelectionService::Get().GetSelection().revision != revision)
                    return;
                auto& object = editor->GetSerializedObject();
                auto target = object.FindProperty(rawPath);
                if (!target || !target.IsEditable())
                    return;
                const bool staged = componentMask == ~0ull
                    ? target.SetValue(value)
                    : target.SetValueComponents(value, componentMask);
                if (!staged)
                    return;
                if (!object.ApplyModifiedProperties())
                {
                    m_error = object.GetLastError();
                    object.DiscardModifiedProperties();
                }
                else
                {
                    m_error.clear();
                    if (m_propertyCommitted) m_propertyCommitted(node);
                }
            };
        }

        if (build)
        {
            const auto referenceCommit = commit;
            auto field = BuildValueField(node, value, mixed, std::move(commit));
            if (!node.metadata.tooltip.empty())
                field->SetTooltip(node.metadata.tooltip);
            auto& label = AddLabel(content, nextId("component-editor-label"), node.displayName, x, y, labelWidth - gap, true);
            if (!referenceCommit)
                label.AddClass("editor-property-label--read-only");
            BindPropertyActions(label, *field, node, property, value, referenceCommit);
            if (!referenceCommit)
                UI::DisabledScope::Apply(*field);
            const float fieldX = x + labelWidth;
            const float fieldWidth = width - x - labelWidth - contentRight;
            Place(*field, fieldX, y, fieldWidth, fieldHeight);
            content.AddChild(std::move(field));
            if (node.kind == InspectorPropertyKind::ObjectReference && componentAvailable && referenceCommit)
            {
                m_externalAssetDropZones.push_back(
                    { { fieldX, m_scrollRegionTop + y - m_scrollOffsetY, fieldWidth, fieldHeight },
                        node, value, referenceCommit });
                if (m_externalAssetHoverPath == node.path.ToString())
                    AddObjectDropHighlight(content, "component-editor-reference-drop/" + node.path.ToString(),
                        fieldX, y, fieldWidth, fieldHeight);
            }
        }
        y += fieldHeight + gap;
        return true;
    };
    callbacks.drawButton = [this, &content, &y, width, depth, nextId, componentAvailable](const ComponentEditorAction& action)
    {
        const float x = contentLeft;
        if (ShouldBuildRow(y, rowHeight))
            AddButton(content, nextId("component-editor-button"), action.label, x, y, width - x - contentRight, action.execute, action.enabled && componentAvailable);
        y += rowHeight + gap;
        return true;
    };
    callbacks.drawHelpBox = [this, &content, &y, width, depth, nextId](const ComponentEditorMessage& message)
    {
        // A real help box: severity icon and tinted border carry the level the "[Error]"
        // text prefix used to spell out, and the box advances the cursor by its own height.
        constexpr float helpBoxHeight = 26.0f;
        if (ShouldBuildRow(y, helpBoxHeight))
        {
            auto box = std::make_unique<UI::HelpBox>(nextId("component-editor-help"));
            box->SetMessage(message.text);
            box->SetSeverity(static_cast<uint32_t>(message.kind));
            Place(*box, contentLeft, y, width - contentLeft - contentRight, helpBoxHeight);
            (void)content.AddChild(std::move(box));
        }
        y += helpBoxHeight + gap;
    };
    callbacks.applyModifiedProperties = [editor] { return editor->GetSerializedObject().ApplyModifiedProperties(); };
    callbacks.discardModifiedProperties = [editor] { editor->GetSerializedObject().DiscardModifiedProperties(); return true; };

    ComponentEditorContext context(editor->GetSerializedObject(), std::move(editorTargets), m_search, std::move(callbacks));
    try
    {
        editor->Draw(context);
    }
    catch (const std::exception& exception)
    {
        AddLabel(content, "component-editor-exception/" + componentNode.path.ToString(),
            std::string("[Error] ") + exception.what(), contentLeft, y, width - contentLeft - contentRight);
        y += rowHeight + gap;
    }
    catch (...)
    {
        AddLabel(content, "component-editor-exception/" + componentNode.path.ToString(),
            "[Error] Component editor failed.", contentLeft, y, width - contentLeft - contentRight);
        y += rowHeight + gap;
    }
    if (y == startY)
    {
        AddPanelMessage(content, "component-editor-empty/" + componentNode.path.ToString(),
            "No matching properties", contentLeft, y, width - contentLeft - contentRight);
        y += rowHeight + gap;
    }
    return true;
}

void Inspector::BindPropertyActions(UI::UIElement& label, UI::UIElement& field, const PropertyNode& node,
                                    const SerializedProperty& property, const meta::Variant& value, const PropertyValueCommit& commit)
{
    const auto open = [this, node, value, commit](UI::UIEvent& event)
    {
        m_numericDrag.reset();
        m_openComponentMenu.clear();
        m_propertyMenu.Clear();
        m_openPropertyMenuPath = node.path.ToString();
        m_propertyMenuAnchor = event.position;
        if (node.defaultValue.IsValid() && commit)
            m_propertyMenu.AddItem("Reset", [commit, initial = node.defaultValue]
                                   { commit(initial, ~0ull); });
        else
            m_propertyMenu.AddDisabledItem("Reset");
        if (value.IsValid() && node.valueState != PropertyValueState::Mixed)
            m_propertyMenu.AddItem("Copy Property", [this, value]
                                   { m_propertyClipboard = value; });
        else
            m_propertyMenu.AddDisabledItem("Copy Property");
        if (commit && value.IsValid() && m_propertyClipboard.IsValid() && m_propertyClipboard.GetType() == value.GetType())
            m_propertyMenu.AddItem("Paste Property", [commit, snapshot = m_propertyClipboard]
                                   { commit(snapshot, ~0ull); });
        else
            m_propertyMenu.AddDisabledItem("Paste Property");
        m_propertyMenu.AddItem("Copy Property Path", [path = m_openPropertyMenuPath]
                               {
            if (auto* clipboard = UI::UIClipboardSystem::Get())
                clipboard->SetText(path); });
        if (node.prefabOverride != PrefabOverrideState::None)
        {
            m_propertyMenu.AddSeparator();
            for (const auto& action : GetPrefabInspectorActions(node))
            {
                m_propertyMenu.AddItem(action.label, [this, node, kind = action.kind]
                                       {
                    std::string error;
                    if (!ExecutePrefabInspectorAction(node, kind, error))
                        m_error = std::move(error);
                    else
                    {
                        m_error.clear();
                        Refresh();
                    } },
                                       false,
                                       action.enabled);
            }
        }
        event.StopPropagation();
    };
    label.AddEventListener(UI::UIEventType::ContextMenu, open);
    field.AddEventListener(UI::UIEventType::ContextMenu, open);
    label.SetTooltip(node.metadata.tooltip.empty() ? label.GetText() : node.metadata.tooltip);
    const auto bindScrub = [this, &node](UI::UIElement& handle, const UI::NumericValue& numeric, PropertyValueCommit apply)
    {
        handle.SetInteractive(true);
        handle.SetFocusable(false);
        handle.AddClass("inspector-numeric-scrub");
        handle.AddEventListener(UI::UIEventType::PointerDown, [this, node, numeric, apply](UI::UIEvent& event)
                                {
            if (m_numericDrag || event.target != event.currentTarget)
                return;
            UI::NumericFieldOptions options;
            std::string error;
            if (!NumericPropertyValue::NumericOptions(node, numeric, options, error))
                return;
            NumericDragSession session;
            if (!session.field.Synchronize(numeric, options, false))
                return;
            session.field.BeginDrag();
            session.commit = apply;
            session.lastX = event.position.x;
            m_numericDrag = std::move(session);
            event.StopPropagation(); });
        handle.AddEventListener(UI::UIEventType::PointerUp, [this](UI::UIEvent&)
                                {
            if (m_numericDrag)
            {
                (void)m_numericDrag->field.EndDrag();
                m_numericDrag.reset();
            } });
    };
    if (commit && NumericPropertyValue::SupportsNumeric(node.kind))
    {
        if (const auto scalar = NumericPropertyValue::ReadNumeric(value))
            bindScrub(label, *scalar, commit);
    }
    if (!NumericPropertyValue::SupportsVector(node.kind))
        return;
    const auto axes = NumericPropertyValue::ReadVector(value);
    if (!axes || field.GetChildren().size() != axes->count)
        return;
    const bool mixed = node.valueState == PropertyValueState::Mixed;
    const auto mixedAxes = mixed ? NumericPropertyValue::MixedVectorComponents(value, property.GetTargetValues()) : 0ull;
    for (size_t i = 0; i < axes->count; ++i)
    {
        auto* axis = dynamic_cast<UI::PropertyField*>(field.GetChildren()[i].get());
        if (!axis)
            continue;
        if (mixed && !(mixedAxes & (1ull << i)))
        {
            const auto text = UI::NumericField::FormatValue(axes->values[i]);
            axis->SetMixed(false);
            axis->SetValueText(text);
            if (auto* input = dynamic_cast<UI::TextField*>(axis->GetValueEditor()))
            {
                auto options = input->GetOptions();
                options.placeholder.clear();
                input->Synchronize(text, options);
            }
        }
        // The axis classes style the caption inside the field, so a read-only vector still
        // shows its coloured letters.
        axis->AddClass("inspector-axis");
        axis->AddClass("inspector-axis-" + axis->GetAxis());
        axis->SetAccessibilityLabel(node.displayName + " " + axis->GetAxis());
        if (!commit)
            continue;
        // The caption inside the field is the scrub handle: a press on the letter starts the
        // drag, while a press on the number reaches the editor underneath it.
        if (auto* caption = axis->GetAxisCaption())
            bindScrub(*caption, axes->values[i], [commit, value, initial = *axes, i](meta::Variant next, uint64_t)
                      {
            auto replacement = initial;
            const auto number = NumericPropertyValue::ReadNumeric(next);
            if (!number)
                return;
            replacement.values[i] = *number;
            const auto mask = 1ull << i;
            if (auto edited = NumericPropertyValue::WriteVector(value, replacement, mask))
                commit(std::move(*edited), mask); });
    }
}

std::unique_ptr<UI::UIElement> Inspector::BuildValueField(const PropertyNode& property,
    const meta::Variant& value, const bool mixed, std::function<void(meta::Variant, uint64_t)> commit)
{
    std::unique_ptr<UI::UIElement> icon;
    if (!mixed && property.kind == InspectorPropertyKind::ObjectReference)
    {
        const auto type = property.valueType.IsValid() ? property.valueType : value.GetType();
        const auto reference = GetInspectorTextureReference(value, type);
        if (!reference.Empty())
        {
            if (!m_referenceIconRevision)
                m_referenceIconRevision = std::make_shared<uint64_t>(0u);
            const auto name = property.path.ToString() + "/object-icon";
            if (auto* browser = AssetBrowser::GetActiveInstance())
                icon = browser->MakeReferenceImage(name, reference, m_referenceIconRevision);
            if (!icon && m_iconPainter)
                icon = m_iconPainter->MakeIconElement(name, AssetIconResolver::Default().ResolvePath(reference.path), {16.0f, 16.0f}, IconState::Normal);
        }
    }
    return BuildInspectorValueField(property, value, mixed, std::move(commit), [this](std::string propertyPath, const Maths::Vector2 anchor, meta::Variant color, const bool isMixed, const bool showAlpha, const bool hdr, std::function<void(meta::Variant, uint64_t)> apply)
                                    { OpenColorPicker(std::move(propertyPath), anchor, std::move(color), isMixed, showAlpha, hdr, std::move(apply)); },
                                    [this](std::string propertyPath, const Maths::Vector2 anchor, const PropertyNode& gradientProperty, meta::Variant gradient, const bool isMixed, PropertyValueCommit apply, PropertyColorPickerOpen colorPickerOpen)
                                    { OpenGradientPicker(std::move(propertyPath), anchor, gradientProperty, std::move(gradient), isMixed, std::move(apply), std::move(colorPickerOpen)); },
                                    [this](std::string propertyPath, const Maths::Vector2 anchor, const PropertyNode& objectProperty, meta::Variant objectValue, const bool isMixed, PropertyValueCommit apply)
                                    { OpenObjectPicker(std::move(propertyPath), anchor, objectProperty, std::move(objectValue), isMixed, std::move(apply)); },
                                    [this](std::string propertyPath, const PropertyNode& curveProperty, UI::CurveData curve, const bool isMixed, std::function<void(const UI::CurveData&)> onChanged)
                                    {
            if (m_curveEditorOpener)
                m_curveEditorOpener(std::move(propertyPath), curveProperty, std::move(curve),
                    isMixed, std::move(onChanged)); },
                                    std::move(icon));
}

void Inspector::OpenColorPicker(std::string propertyPath, const Maths::Vector2 anchor,
    meta::Variant value, const bool mixed, const bool showAlpha, const bool hdr,
    std::function<void(meta::Variant, uint64_t)> commit)
{
    if (m_gradientPicker && propertyPath.rfind(m_gradientPicker->propertyPath, 0u) != 0u)
        m_gradientPicker.reset();
    m_objectPicker.reset();
    const Maths::Color color = value.GetValue<Maths::Color>();
    const auto hsv = ToHsv(color);
    ColorPickerSession session;
    session.propertyPath = std::move(propertyPath);
    session.anchor = anchor;
    session.value = color;
    session.hueDegrees = hsv.hueDegrees;
    session.saturation = hsv.saturation;
    session.brightness = hdr ? (std::max)(0.0f, hsv.brightness) : std::clamp(hsv.brightness, 0.0f, 1.0f);
    session.brightnessMaximum = hdr ? (std::max)(8.0f, session.brightness) : 1.0f;
    session.mixed = mixed;
    session.showAlpha = showAlpha;
    session.hdr = hdr;
    session.hexText = ColorToHex(color, showAlpha);
    session.commit = std::move(commit);
    m_colorPicker = std::move(session);
}

void Inspector::OpenGradientPicker(std::string propertyPath, const Maths::Vector2 anchor,
    const PropertyNode& property, meta::Variant value, const bool mixed,
    PropertyValueCommit commit, PropertyColorPickerOpen colorPickerOpen)
{
    m_colorPicker.reset();
    m_objectPicker.reset();
    GradientPickerSession session;
    session.propertyPath = std::move(propertyPath);
    session.property = property;
    session.anchor = anchor;
    session.value = value;
    session.mixed = mixed;
    const auto sessionPath = session.propertyPath;
    session.commit = [this, sessionPath, apply = std::move(commit)](
                         meta::Variant next, const uint64_t mask) mutable
    {
        if (!m_gradientPicker || m_gradientPicker->propertyPath != sessionPath)
            return;
        m_gradientPicker->value = next;
        m_gradientPicker->mixed = false;
        MarkContentDirty();
        if (apply)
            apply(std::move(next), mask);
    };
    session.colorPickerOpen = std::move(colorPickerOpen);
    m_gradientPicker = std::move(session);
}

void Inspector::AppendColorPicker(UI::UIElement& root, const float width, const float height)
{
    if (!m_colorPicker || width <= 0.0f || height <= 0.0f)
        return;

    const std::string propertyPath = m_colorPicker->propertyPath;
    const float popupWidth = (std::min)(320.0f, (std::max)(180.0f, width - 12.0f));
    const float sliderRows = m_colorPicker->showAlpha ? 4.0f : 3.0f;
    const float popupHeight = 48.0f + sliderRows * 28.0f + 28.0f;
    const float popupX = std::clamp(m_colorPicker->anchor.x - popupWidth * 0.5f,
        6.0f, (std::max)(6.0f, width - popupWidth - 6.0f));
    float popupY = m_colorPicker->anchor.y + 8.0f;
    if (popupY + popupHeight > height - 6.0f)
        popupY = m_colorPicker->anchor.y - popupHeight - 8.0f;
    popupY = std::clamp(popupY, 6.0f, (std::max)(6.0f, height - popupHeight - 6.0f));

    const bool pickingSupported = IsScreenColorPickingSupported();
    const auto setSessionColor = [this, propertyPath](const Maths::Color& color)
    {
        if (!m_colorPicker || m_colorPicker->propertyPath != propertyPath)
            return false;
        auto& session = *m_colorPicker;
        session.value = color;
        const auto hsv = ToHsv(color);
        session.hueDegrees = hsv.hueDegrees;
        session.saturation = hsv.saturation;
        session.brightness = session.hdr
            ? (std::max)(0.0f, hsv.brightness)
            : std::clamp(hsv.brightness, 0.0f, 1.0f);
        session.mixed = false;
        session.hexText = ColorToHex(color, session.showAlpha);
        return true;
    };
    const auto commitSessionColor = [this, propertyPath]()
    {
        if (!m_colorPicker || m_colorPicker->propertyPath != propertyPath)
            return;
        if (m_colorPicker->commit)
            m_colorPicker->commit(meta::Variant(m_colorPicker->value), ~0ull);
    };

    if (m_colorPicker->eyedropperPicking)
    {
        auto& session = *m_colorPicker;
        if (!pickingSupported || IsEscapeKeyDown())
        {
            session.eyedropperPicking = false;
            setSessionColor(session.eyedropperOriginalColor);
        }
        else if (WasPrimaryMouseButtonClicked())
        {
            if (const auto sampled = SampleScreenColorUnderCursor())
            {
                Maths::Color picked = *sampled;
                picked.a = session.value.a;
                setSessionColor(picked);
            }
            session.eyedropperPicking = false;
            commitSessionColor();
        }
        else if (const auto sampled = SampleScreenColorUnderCursor())
        {
            // Live preview follows the cursor; the commit happens on the pick click.
            Maths::Color previewColor = *sampled;
            previewColor.a = session.value.a;
            setSessionColor(previewColor);
        }
    }

    const std::string id = "inspector-color-picker/" + propertyPath;
    auto layer = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id + "/layer");
    Place(*layer, 0.0f, 0.0f, width, height);
    layer->SetInteractive(false);

    auto backdrop = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id + "/backdrop");
    backdrop->SetInteractive(true);
    backdrop->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
    Place(*backdrop, 0.0f, 0.0f, width, height);
    const auto dismiss = [this, propertyPath](UI::UIEvent& event)
    {
        if (m_colorPicker && m_colorPicker->propertyPath == propertyPath)
            m_colorPicker.reset();
        event.StopPropagation();
    };
    backdrop->AddEventListener(UI::UIEventType::PointerDown, dismiss);
    backdrop->AddEventListener(UI::UIEventType::ContextMenu, dismiss);
    layer->AddChild(std::move(backdrop));

    auto popup = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id);
    popup->SetInteractive(true);
    popup->SetBackgroundColor({0.17f, 0.18f, 0.20f, 1.0f});
    Place(*popup, popupX, popupY, popupWidth, popupHeight);

    auto border = std::make_unique<UI::Shape>(id + "/border");
    border->SetInteractive(false);
    border->AddShapePolygon({{0.0f, 0.0f}, {popupWidth, 0.0f},
        {popupWidth, popupHeight}, {0.0f, popupHeight}}, {0.17f, 0.18f, 0.20f, 1.0f});
    border->AddShapePolyline({{0.5f, 0.5f}, {popupWidth - 0.5f, 0.5f},
        {popupWidth - 0.5f, popupHeight - 0.5f}, {0.5f, popupHeight - 0.5f},
        {0.5f, 0.5f}}, 1.0f, {0.40f, 0.42f, 0.45f, 1.0f});
    Place(*border, 0.0f, 0.0f, popupWidth, popupHeight);
    popup->AddChild(std::move(border));
    AddLabel(*popup, id + "/title",
        m_colorPicker->eyedropperPicking ? "Click anywhere to pick, Esc to cancel" :
        (m_colorPicker->hdr ? "HDR Color" : (m_colorPicker->mixed ? "Color (Mixed)" : "Color")),
        8.0f, 3.0f, popupWidth - 16.0f);

    auto preview = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id + "/preview");
    preview->SetInteractive(false);
    preview->SetBackgroundColor({m_colorPicker->value.r, m_colorPicker->value.g,
        m_colorPicker->value.b, m_colorPicker->value.a});
    Place(*preview, 8.0f, 29.0f, 26.0f, 14.0f);
    popup->AddChild(std::move(preview));

    constexpr float hexLabelWidth = 22.0f;
    constexpr float pickWidth = 34.0f;
    const float hexX = 40.0f + hexLabelWidth + 2.0f;
    const float hexWidth = (std::max)(40.0f, popupWidth - hexX - 8.0f -
        (pickingSupported ? pickWidth + 4.0f : 0.0f));
    AddLabel(*popup, id + "/hex-label", "Hex", 40.0f, 26.0f, hexLabelWidth);
    auto hex = std::make_unique<UI::TextField>(id + "/hex");
    UI::TextFieldOptions hexOptions;
    hexOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
    hex->Synchronize(m_colorPicker->hexText, hexOptions);
    hex->AddClass("editor-color-hex");
    hex->SetTooltip("Hex color (#RRGGBB or #RRGGBBAA)");
    hex->AddEventListener(UI::UIEventType::ValueChanged, [this, propertyPath](UI::UIEvent& event)
    {
        if (!m_colorPicker || m_colorPicker->propertyPath != propertyPath)
            return;
        auto& session = *m_colorPicker;
        session.hexText = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
        const auto parsed = ParseHexColor(session.hexText, session.value.a);
        if (!parsed)
            return;
        session.value = *parsed;
        const auto hsv = ToHsv(session.value);
        session.hueDegrees = hsv.hueDegrees;
        session.saturation = hsv.saturation;
        session.brightness = session.hdr
            ? (std::max)(0.0f, hsv.brightness)
            : std::clamp(hsv.brightness, 0.0f, 1.0f);
        session.mixed = false;
        if (session.commit)
            session.commit(meta::Variant(session.value), ~0ull);
    });
    Place(*hex, hexX, 27.0f, hexWidth, 18.0f);
    popup->AddChild(std::move(hex));

    if (pickingSupported)
    {
        auto pick = std::make_unique<UI::Button>(id + "/pick");
        pick->SetText(m_colorPicker->eyedropperPicking ? "..." : "Pick");
        ApplyPanelControl(*pick, m_colorPicker->eyedropperPicking);
        Place(*pick, popupWidth - pickWidth - 8.0f, 27.0f, pickWidth, 18.0f);
        pick->SetTooltip("Pick a color from the screen");
        pick->AddEventListener(UI::UIEventType::PointerDown, [this, propertyPath](UI::UIEvent&)
        {
            if (m_colorPicker && m_colorPicker->propertyPath == propertyPath)
                m_colorPicker->eyedropperPickButtonPressed = m_colorPicker->eyedropperPicking;
        });
        pick->AddEventListener(UI::UIEventType::Click, [this, propertyPath](UI::UIEvent&)
        {
            if (!m_colorPicker || m_colorPicker->propertyPath != propertyPath)
                return;
            auto& session = *m_colorPicker;
            const bool pressedWhilePicking = session.eyedropperPickButtonPressed;
            session.eyedropperPickButtonPressed = false;
            if (pressedWhilePicking || session.eyedropperPicking)
                return;
            session.eyedropperPicking = true;
            session.eyedropperOriginalColor = session.value;
            // Consume the click that armed the picker so it cannot complete the pick immediately.
            (void)WasPrimaryMouseButtonClicked();
        });
        popup->AddChild(std::move(pick));
    }

    float nextSliderY = 46.0f;
    const auto addSlider = [this, &popup, &id, propertyPath, popupWidth, &nextSliderY](
        const std::string& channel, const std::string& label, const float current,
        const float minimum, const float maximum,
        std::function<void(ColorPickerSession&, float)> update)
    {
        const float y = nextSliderY;
        nextSliderY += 28.0f;
        AddLabel(*popup, id + "/label/" + channel, label, 8.0f, y, 64.0f);
        auto slider = std::make_unique<UI::Slider>(id + "/slider/" + channel);
        UI::SliderOptions options;
        options.range = {minimum, maximum, 0.0};
        options.value = current;
        slider->Synchronize(options);
        slider->AddEventListener(UI::UIEventType::ValueChanged,
            [this, propertyPath, update = std::move(update)](UI::UIEvent& event)
            {
                if (!m_colorPicker || m_colorPicker->propertyPath != propertyPath)
                    return;
                auto& session = *m_colorPicker;
                update(session, static_cast<float>(static_cast<const UI::Slider&>(*event.target).GetValue()));
                session.value = FromHsv(session.hueDegrees, session.saturation,
                    session.brightness, session.value.a);
                session.mixed = false;
                session.hexText = ColorToHex(session.value, session.showAlpha);
                if (session.commit)
                    session.commit(meta::Variant(session.value), ~0ull);
            });
        const float numericWidth = 42.0f;
        const float sliderX = 72.0f;
        Place(*slider, sliderX, y + 3.0f,
            popupWidth - sliderX - numericWidth - 8.0f, 18.0f);
        popup->AddChild(std::move(slider));
        std::string text = std::to_string(current);
        const auto decimal = text.find('.');
        if (decimal != std::string::npos)
        {
            while (text.size() > decimal + 1u && text.back() == '0') text.pop_back();
            if (text.back() == '.') text.pop_back();
        }
        AddLabel(*popup, id + "/value/" + channel, std::move(text),
            popupWidth - numericWidth - 4.0f, y, numericWidth);
    };

    addSlider("Hue", "Hue", m_colorPicker->hueDegrees, 0.0f, 360.0f,
        [](ColorPickerSession& session, const float value) { session.hueDegrees = value; });
    addSlider("Saturation", "Saturation", m_colorPicker->saturation, 0.0f, 1.0f,
        [](ColorPickerSession& session, const float value) { session.saturation = value; });
    addSlider("Value", "Value", m_colorPicker->brightness, 0.0f, m_colorPicker->brightnessMaximum,
        [](ColorPickerSession& session, const float value) { session.brightness = value; });
    if (m_colorPicker->showAlpha)
        addSlider("Alpha", "Alpha", m_colorPicker->value.a, 0.0f, 1.0f,
            [](ColorPickerSession& session, const float value) { session.value.a = value; });

    const float presetY = 48.0f + sliderRows * 28.0f + 2.0f;
    AddLabel(*popup, id + "/swatches-label", "Swatches", 8.0f, presetY, 52.0f);
    float swatchX = 62.0f;
    constexpr float swatchSize = 14.0f;
    constexpr float swatchGap = 3.0f;
    const float swatchRight = popupWidth - 8.0f;
    const auto applyPreset = [this, propertyPath](const Maths::Color& color)
    {
        if (!m_colorPicker || m_colorPicker->propertyPath != propertyPath)
            return;
        auto& session = *m_colorPicker;
        session.value = color;
        const auto hsv = ToHsv(color);
        session.hueDegrees = hsv.hueDegrees;
        session.saturation = hsv.saturation;
        session.brightness = session.hdr
            ? (std::max)(0.0f, hsv.brightness)
            : std::clamp(hsv.brightness, 0.0f, 1.0f);
        session.mixed = false;
        session.hexText = ColorToHex(session.value, session.showAlpha);
        if (session.commit)
            session.commit(meta::Variant(session.value), ~0ull);
    };
    auto& presets = ColorPresets();
    size_t swatchIndex = 0u;
    for (const auto& preset : presets)
    {
        if (swatchX + swatchSize > swatchRight - (swatchSize + swatchGap))
            break;
        auto swatch = std::make_unique<UI::UIElement>(
            UI::UIElementType::Panel, id + "/swatch/" + std::to_string(swatchIndex++));
        swatch->SetInteractive(true);
        swatch->SetBackgroundColor(preset);
        swatch->SetTooltip(ColorToHex(preset, true));
        Place(*swatch, swatchX, presetY + 2.0f, swatchSize, swatchSize);
        swatch->AddEventListener(UI::UIEventType::PointerDown,
            [applyPreset, preset](UI::UIEvent& event)
            {
                applyPreset(preset);
                event.StopPropagation();
            });
        popup->AddChild(std::move(swatch));
        swatchX += swatchSize + swatchGap;
    }
    if (swatchX + swatchSize <= swatchRight)
    {
        auto save = std::make_unique<UI::Button>(id + "/swatch-add");
        save->SetText("+");
        ApplyPanelControl(*save);
        Place(*save, swatchX, presetY + 1.0f, swatchSize, swatchSize);
        save->SetTooltip("Save the current color as a preset");
        save->AddEventListener(UI::UIEventType::Click, [this, propertyPath](UI::UIEvent&)
        {
            if (!m_colorPicker || m_colorPicker->propertyPath != propertyPath)
                return;
            auto& presets = ColorPresets();
            const auto color = m_colorPicker->value;
            const auto same = [](const Maths::Color& lhs, const Maths::Color& rhs)
            {
                return std::abs(lhs.r - rhs.r) < 0.002f && std::abs(lhs.g - rhs.g) < 0.002f &&
                    std::abs(lhs.b - rhs.b) < 0.002f && std::abs(lhs.a - rhs.a) < 0.002f;
            };
            if (std::none_of(presets.begin(), presets.end(),
                    [&](const Maths::Color& preset) { return same(preset, color); }))
            {
                if (presets.size() >= 16u)
                    presets.erase(presets.begin());
                presets.push_back(color);
                std::string serialized;
                for (const auto& preset : presets)
                {
                    if (!serialized.empty())
                        serialized.push_back(';');
                    serialized += ColorToHex(preset, true);
                }
                EditorPrefs::Instance().SetString("Inspector_ColorPresets", serialized);
            }
            MarkContentDirty();
        });
        popup->AddChild(std::move(save));
    }

    layer->AddChild(std::move(popup));
    root.AddChild(std::move(layer));
}

void Inspector::AppendGradientPicker(UI::UIElement& root, const float width, const float height)
{
    if (!m_gradientPicker || width <= 0.0f || height <= 0.0f || !m_gradientPicker->value.IsValid())
        return;

    const auto propertyPath = m_gradientPicker->propertyPath;
    const auto& gradient = m_gradientPicker->value.GetValue<Engine::Gradient>();
    const size_t rowCount = 3u + gradient.colorKeys.size() * 2u + gradient.alphaKeys.size();
    const float popupWidth = std::clamp(width - 12.0f, 0.0f, 400.0f);
    const float editorHeight = 22.0f * static_cast<float>(rowCount);
    const float popupHeight = std::clamp(height - 12.0f, 0.0f, editorHeight + 34.0f);
    const float popupX = std::clamp(m_gradientPicker->anchor.x - popupWidth * 0.5f,
        6.0f, (std::max)(6.0f, width - popupWidth - 6.0f));
    float popupY = m_gradientPicker->anchor.y + 8.0f;
    if (popupY + popupHeight > height - 6.0f)
        popupY = m_gradientPicker->anchor.y - popupHeight - 8.0f;
    popupY = std::clamp(popupY, 6.0f, (std::max)(6.0f, height - popupHeight - 6.0f));

    const std::string id = "inspector-gradient-picker/" + propertyPath;
    auto layer = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id + "/layer");
    Place(*layer, 0.0f, 0.0f, width, height);
    layer->SetInteractive(false);

    auto backdrop = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id + "/backdrop");
    backdrop->SetInteractive(true);
    backdrop->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
    Place(*backdrop, 0.0f, 0.0f, width, height);
    const auto dismiss = [this, propertyPath](UI::UIEvent& event)
    {
        if (m_gradientPicker && m_gradientPicker->propertyPath == propertyPath)
            m_gradientPicker.reset();
        event.StopPropagation();
    };
    backdrop->AddEventListener(UI::UIEventType::PointerDown, dismiss);
    backdrop->AddEventListener(UI::UIEventType::ContextMenu, dismiss);
    layer->AddChild(std::move(backdrop));

    auto popup = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id);
    popup->SetInteractive(true);
    popup->SetBackgroundColor({0.17f, 0.18f, 0.20f, 1.0f});
    Place(*popup, popupX, popupY, popupWidth, popupHeight);
    auto border = std::make_unique<UI::Shape>(id + "/border");
    border->SetInteractive(false);
    border->AddShapePolygon({{0.0f, 0.0f}, {popupWidth, 0.0f},
        {popupWidth, popupHeight}, {0.0f, popupHeight}}, {0.17f, 0.18f, 0.20f, 1.0f});
    border->AddShapePolyline({{0.5f, 0.5f}, {popupWidth - 0.5f, 0.5f},
        {popupWidth - 0.5f, popupHeight - 0.5f}, {0.5f, popupHeight - 0.5f},
        {0.5f, 0.5f}}, 1.0f, {0.40f, 0.42f, 0.45f, 1.0f});
    Place(*border, 0.0f, 0.0f, popupWidth, popupHeight);
    popup->AddChild(std::move(border));

    std::string title = m_gradientPicker->property.metadata.gradientHdr
        ? "HDR Gradient Editor" : "Gradient Editor";
    if (m_gradientPicker->property.metadata.gradientColorSpace == 1)
        title += " (linear)";
    AddLabel(*popup, id + "/title", std::move(title), 8.0f, 3.0f, popupWidth - 16.0f);
    auto content = BuildInspectorGradientPickerContent(m_gradientPicker->property,
        m_gradientPicker->value, m_gradientPicker->mixed, m_gradientPicker->commit,
        m_gradientPicker->colorPickerOpen);
    auto scroll = std::make_unique<UI::ScrollView>(id + "/scroll");
    UI::ScrollViewOptions options;
    options.region.offset = {8.0f, 27.0f};
    options.region.size = {(std::max)(0.0f, popupWidth - 16.0f), (std::max)(0.0f, popupHeight - 34.0f)};
    options.region.border = false;
    options.region.padding = {};
    scroll->Synchronize(options);
    Place(*content, 0.0f, 0.0f, options.region.size.x, editorHeight);
    scroll->SetContentExtent({options.region.size.x, editorHeight});
    scroll->AddChild(std::move(content));
    popup->AddChild(std::move(scroll));
    layer->AddChild(std::move(popup));
    root.AddChild(std::move(layer));
}

void Inspector::OpenObjectPicker(std::string propertyPath, const Maths::Vector2 anchor,
    const PropertyNode& property, meta::Variant value, const bool mixed, PropertyValueCommit commit)
{
    const auto type = property.valueType.IsValid() ? property.valueType : value.GetType();
    if (!type.IsValid() || !IsSupportedInspectorObjectReferenceType(type))
        return;

    ObjectPickerSession session;
    session.catalogRevision = GetObjectReferencePickerEntriesRevision();
    session.propertyPath = std::move(propertyPath);
    session.property = property;
    session.anchor = anchor;
    session.value = value;
    session.mixed = mixed;
    session.commit = std::move(commit);

    const auto currentDisplay = mixed ? std::string("Mixed") : GetInspectorObjectReferenceDisplay(value, type);
    if (!mixed && currentDisplay.rfind("None", 0u) != 0u)
        session.commonEntries.push_back({currentDisplay, value, "editor.icon.asset.default"});

    auto cleared = value;
    const bool clearChanged = ClearInspectorObjectReference(cleared, type);
    if (clearChanged || mixed || currentDisplay.rfind("None", 0u) == 0u)
        session.commonEntries.push_back({GetInspectorObjectReferenceDisplay(cleared, type), cleared, {}});

    if (IsInspectorAssetObjectReferenceType(type))
    {
        const auto& catalog = GetObjectReferencePickerEntries();
        for (const auto index : GetInspectorAssetPickerIndices(type))
            session.assetEntries.push_back({catalog[index].displayName, {}, {}, index});
    }

    const Engine::Scene* scene = nullptr;
    const auto resolveScene = [&scene](const InspectorTargetHandle& target)
    {
        auto* object = NativeReflectionAdapter::ResolveObject(target);
        if (auto* gameObject = dynamic_cast<Engine::GameObject*>(object))
            scene = gameObject->GetScene();
        else if (auto* component = dynamic_cast<Engine::Component*>(object))
            scene = component->gameobject() != nullptr ? component->gameobject()->GetScene() : nullptr;
    };
    if (property.target.IsValid())
        resolveScene(property.target);
    if (scene == nullptr && !property.targets.empty())
        resolveScene(property.targets.front());
    if (scene != nullptr && IsInspectorSceneObjectReferenceType(type))
    {
        for (const auto& entry : BuildInspectorSceneObjectReferencePickerEntries(type, scene))
        {
            auto candidate = value;
            if (!AssignInspectorSceneReference(candidate, type, entry.gameObject, entry.component))
                continue;
            const auto icon = entry.component != nullptr
                ? ResolveComponentIcon(*entry.component)
                : IconId{"editor.icon.asset.default"};
            session.sceneEntries.push_back(
                {entry.displayName, std::move(candidate), std::string(icon.value)});
        }
    }

    session.page = session.assetEntries.empty() && !session.sceneEntries.empty()
        ? ObjectPickerSession::Page::Scene
        : ObjectPickerSession::Page::Assets;

    m_objectPicker = std::move(session);
    m_colorPicker.reset();
    m_gradientPicker.reset();
    m_numericDrag.reset();
    m_arrayDrag.reset();
}

void Inspector::ChangeStaticFlags(const PropertyNode& node, const int32_t mask, const bool enabled, const std::optional<bool> includeChildren)
{
    if (!m_serialized || (!IsLocked() && EditorSelectionService::Get().GetSelection().revision != m_targets.revision))
        return;

    std::vector<Engine::GameObject*> objects;
    std::unordered_set<Engine::GameObject*> visited;
    for (const auto& handle : m_targets.targets)
    {
        auto* object = dynamic_cast<Engine::GameObject*>(NativeReflectionAdapter::ResolveObject(handle));
        if (!object)
            return;
        if (!includeChildren && !object->GetChildren().empty())
        {
            m_staticPopup = StaticPopup{StaticHistoryCursor(), mask, enabled};
            return;
        }
        if (visited.insert(object).second)
            objects.push_back(object);
    }

    auto edit = m_serialized;
    if (includeChildren.value_or(false))
    {
        auto targets = m_targets;
        for (size_t index = 0; index < objects.size(); ++index)
        {
            for (auto* child : objects[index]->GetChildren())
            {
                if (!child || !visited.insert(child).second)
                    continue;
                objects.push_back(child);
                targets.targets.push_back(InspectorTargetHandle::FromObject(*child, InspectorTargetKind::GameObject));
            }
        }
        edit = std::make_shared<SerializedObject>(std::move(targets), AccessorSerializedBackend::Create());
    }
    if (includeChildren)
        m_staticPopup.reset();
    const auto field = edit->FindProperty(node.path.ToString());
    if (!field || !field.IsEditable())
        return;
    if (!field.SetIntBits(mask, enabled))
        return;
    if (!edit->ApplyModifiedProperties("Change Static Flags"))
    {
        m_error = edit->GetLastError();
        edit->DiscardModifiedProperties();
        return;
    }
    if (m_staticPopup)
        m_staticPopup->historyCursor = StaticHistoryCursor();
    if (edit != m_serialized)
        m_serialized->Update();
    m_error.clear();
    if (m_propertyCommitted)
        m_propertyCommitted(node);
}

void Inspector::AppendStaticPopup(UI::UIElement& root, const PropertyNode& node, const float width, const float height)
{
    if (!m_staticPopup)
        return;
    const auto property = m_serialized->FindProperty(node.path.ToString());
    if (!property || !property.IsEditable() || m_staticPopup->historyCursor != StaticHistoryCursor())
    {
        m_staticPopup.reset();
        return;
    }

    const auto dismiss = [this](UI::UIEvent& event)
    {
        m_staticPopup.reset();
        event.StopPropagation();
        event.PreventDefault();
    };
    root.AddEventListener(UI::UIEventType::KeyDown, [dismiss](UI::UIEvent& event)
                          {
        if (event.keyCode == 27u)
            dismiss(event); },
                          true);
    auto backdrop = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "static-backdrop");
    backdrop->SetInteractive(true);
    backdrop->SetBackgroundColor({0, 0, 0, 0});
    Place(*backdrop, 0, 0, width, height);
    backdrop->AddEventListener(UI::UIEventType::PointerDown, dismiss);
    backdrop->AddEventListener(UI::UIEventType::ContextMenu, dismiss);
    root.AddChild(std::move(backdrop));

    const auto session = *m_staticPopup;
    const bool confirm = session.mask != 0;
    const auto popupWidth = (std::min)((std::max)(width - 8.0f, 0.0f), confirm ? 300.0f : 210.0f);
    constexpr float itemHeight = 22.0f;
    constexpr float menuHeight = itemHeight * (staticFlagOptions.size() + 2) + 8.0f;
    const float extent = confirm ? 128.0f : menuHeight;
    const auto popupHeight = (std::min)((std::max)(height - 8.0f, 0.0f), extent);
    const auto anchorY = m_scrollRegionTop + rowHeight + gap - m_scrollOffsetY;
    const auto popupY = confirm ? (height - popupHeight) * 0.5f :
                                  std::clamp(anchorY, 4.0f, (std::max)(4.0f, height - popupHeight - 4.0f));
    auto popup = std::make_unique<UI::ScrollView>(confirm ? "static-confirm" : "static-menu");
    UI::ScrollViewOptions options;
    options.region.size = {popupWidth, popupHeight};
    options.region.offset = {confirm ? (width - popupWidth) * 0.5f : width - popupWidth - contentRight, popupY};
    options.region.padding = {0, 0};
    popup->Synchronize(options);
    popup->AddClass("editor-menu-popup");
    popup->SetInteractive(true);
    popup->SetContentExtent({popupWidth, extent});

    const auto change = [this, owner = std::weak_ptr(m_serialized), node](int32_t mask, bool enabled, std::optional<bool> children = std::nullopt)
    {
        if (owner.lock() == m_serialized && m_staticPopup)
            ChangeStaticFlags(node, mask, enabled, children);
    };
    if (confirm)
    {
        const auto flag = std::find_if(staticFlagOptions.begin(), staticFlagOptions.end(), [session](const auto& entry)
                                       { return entry.mask == session.mask; });
        const std::string name = flag == staticFlagOptions.end() ? "all static flags" : flag->label;
        const std::string action = session.enabled ? "Enable " : "Disable ";
        auto& heading = AddLabel(*popup, "static-confirm-title", "Change Static Flags", 8, 4, popupWidth - 16);
        auto headingStyle = heading.GetStyle();
        headingStyle.fontStyle = UI::UIFontStyle::Bold;
        heading.SetStyle(headingStyle);
        AddLabel(*popup, "static-confirm-flag", action + name, 8, 24, popupWidth - 16);
        AddLabel(*popup, "static-confirm-question", "for child objects as well?", 8, 42, popupWidth - 16);
        const float buttonWidth = (popupWidth - 20.0f) * 0.5f;
        AddButton(*popup, "static-children-yes", "Change Children", 8, 68, buttonWidth, [change, session]
                  { change(session.mask, session.enabled, true); },
                  true,
                  22.0f);
        AddButton(*popup, "static-children-no", "Selected Only", 12 + buttonWidth, 68, buttonWidth, [change, session]
                  { change(session.mask, session.enabled, false); },
                  true,
                  22.0f);
        AddButton(*popup, "static-cancel", "Cancel", 8, 96, popupWidth - 16, [this]
                  { m_staticPopup.reset(); },
                  true,
                  22.0f);
    }
    else
    {
        const auto values = property.GetTargetValues();
        float y = 4.0f;
        const auto addItem = [&](const std::string& label, int32_t mask, bool clear = false)
        {
            const auto count = std::count_if(values.begin(), values.end(), [mask, clear](const meta::Variant& value)
                                             {
                const auto bits = value.GetValue<int32_t>() & Flags::All;
                return clear ? bits == 0 : (bits & mask) == mask; });
            const bool checked = count != 0;
            const bool mixed = checked && count != std::ssize(values);
            const bool enable = !clear && (mask == Flags::All || !checked);
            const auto select = [change, mask, enable]
            { change(mask, enable); };
            AddStaticToggle(*popup, "static-menu/" + label, label, {4.0f, y, popupWidth - 8.0f, itemHeight}, checked, mixed, true, select);
            y += itemHeight;
        };
        addItem("Nothing", Flags::All, true);
        addItem("Everything", Flags::All);
        for (const auto& flag : staticFlagOptions)
            addItem(flag.label, flag.mask);
    }
    root.AddChild(std::move(popup));
}

void Inspector::AppendObjectPicker(UI::UIElement& root, const float width, const float height)
{
    if (!m_objectPicker || width <= 0.0f || height <= 0.0f)
        return;

    if (m_objectPicker->page != ObjectPickerSession::Page::Icons && m_objectPicker->catalogRevision != GetObjectReferencePickerEntriesRevision())
    {
        const auto previous = std::move(*m_objectPicker);
        m_objectPicker.reset();
        OpenObjectPicker(previous.propertyPath, previous.anchor, previous.property, previous.value, previous.mixed, previous.commit);
        if (!m_objectPicker)
            return;
        m_objectPicker->search = previous.search;
        if (previous.page == ObjectPickerSession::Page::Scene && !m_objectPicker->sceneEntries.empty())
            m_objectPicker->page = previous.page;
    }
    const std::string path = m_objectPicker->propertyPath;
    const bool icons = m_objectPicker->page == ObjectPickerSession::Page::Icons;
    const float popupWidth = (std::min)((std::max)(0.0f, width - 12.0f), icons ? 240.0f : std::clamp(width * 0.9f, 240.0f, 360.0f));
    const float popupHeight = (std::min)((std::max)(0.0f, height - 12.0f), icons ? 234.0f : std::clamp(height * 0.7f, 180.0f, 420.0f));
    const float popupX = std::clamp(m_objectPicker->anchor.x - popupWidth * 0.5f, 6.0f,
        (std::max)(6.0f, width - popupWidth - 6.0f));
    float popupY = m_objectPicker->anchor.y + 8.0f;
    if (popupY + popupHeight > height - 6.0f)
        popupY = m_objectPicker->anchor.y - popupHeight - 8.0f;
    popupY = std::clamp(popupY, 6.0f, (std::max)(6.0f, height - popupHeight - 6.0f));

    const std::string id = "inspector-object-picker/" + path;
    auto layer = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id + "/layer");
    layer->SetInteractive(false);
    Place(*layer, 0.0f, 0.0f, width, height);

    auto backdrop = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id + "/backdrop");
    backdrop->SetInteractive(true);
    backdrop->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
    Place(*backdrop, 0.0f, 0.0f, width, height);
    backdrop->AddEventListener(UI::UIEventType::PointerDown, [this, path](UI::UIEvent& event)
    {
        if (m_objectPicker && m_objectPicker->propertyPath == path)
            m_objectPicker.reset();
        event.StopPropagation();
    });
    backdrop->AddEventListener(UI::UIEventType::ContextMenu, [this, path](UI::UIEvent& event)
    {
        if (m_objectPicker && m_objectPicker->propertyPath == path)
            m_objectPicker.reset();
        event.StopPropagation();
    });
    layer->AddChild(std::move(backdrop));

    auto popup = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id);
    popup->SetInteractive(true);
    popup->AddClass("editor-menu-popup");
    Place(*popup, popupX, popupY, popupWidth, popupHeight);

    auto search = std::make_unique<UI::TextField>(id + "/search");
    UI::TextFieldOptions searchOptions;
    searchOptions.placeholder = icons ? "Search icons" : "Search";
    searchOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
    search->Synchronize(m_objectPicker->search, searchOptions);
    search->AddEventListener(UI::UIEventType::ValueChanged, [this, path](UI::UIEvent& event)
    {
        if (m_objectPicker && m_objectPicker->propertyPath == path)
            m_objectPicker->search = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
    });
    const auto choose = [this, path](const meta::Variant& next)
    {
        if (!m_objectPicker || m_objectPicker->propertyPath != path)
            return;
        auto commit = m_objectPicker->commit;
        m_objectPicker.reset();
        if (commit)
            commit(next, ~0ull);
    };
    if (icons)
        AddButton(*popup, id + "/none", "None", popupWidth - 54.0f, 6.0f, 48.0f, [choose]
                  { choose(meta::Variant(std::string{})); },
                  true,
                  20.0f);
    Place(*search, 6.0f, 6.0f, popupWidth - (icons ? 64.0f : 12.0f), 20.0f);
    popup->AddChild(std::move(search));
    popup->AddEventListener(UI::UIEventType::KeyDown, [this](UI::UIEvent& event)
                            {
        if (event.keyCode == 27u)
        {
            m_objectPicker.reset();
            event.StopPropagation();
        } });

    const bool showTabs = !m_objectPicker->assetEntries.empty() && !m_objectPicker->sceneEntries.empty();
    float listTop = 30.0f;
    if (showTabs)
    {
        // The object selector separates Assets and Scene when both can satisfy the field.
        const float tabWidth = (popupWidth - 16.0f) * 0.5f;
        const auto addTab = [&](const char* label, const std::string& tabId, const float x,
                                const ObjectPickerSession::Page page)
        {
            auto tab = std::make_unique<UI::Button>(id + tabId);
            tab->SetText(label);
            ApplyPanelControl(*tab, m_objectPicker->page == page);
            Place(*tab, x, 30.0f, tabWidth, 18.0f);
            tab->AddEventListener(UI::UIEventType::Click, [this, path, page](UI::UIEvent&)
            {
                if (m_objectPicker && m_objectPicker->propertyPath == path)
                    m_objectPicker->page = page;
            });
            popup->AddChild(std::move(tab));
        };
        addTab("Assets", "/tab/assets", 6.0f, ObjectPickerSession::Page::Assets);
        addTab("Scene", "/tab/scene", 10.0f + tabWidth, ObjectPickerSession::Page::Scene);
        listTop = 52.0f;
    }

    auto list = std::make_unique<UI::ScrollView>(id + "/list");
    UI::ScrollViewOptions scroll;
    scroll.region.size = {popupWidth - 8.0f, (std::max)(20.0f, popupHeight - listTop - 4.0f)};
    scroll.region.offset = {4.0f, listTop};
    scroll.region.border = false;
    scroll.region.padding = {0.0f, 0.0f};
    scroll.syncOffsetOnReconcile = true;
    list->Synchronize(scroll);

    auto& picker = *m_objectPicker;
    const auto& catalog = GetObjectReferencePickerEntries();
    auto* browser = picker.page == ObjectPickerSession::Page::Assets ? AssetBrowser::GetActiveInstance() : nullptr;
    picker.iconRevision = browser ? std::make_shared<uint64_t>(picker.iconRevision ? *picker.iconRevision : 0u) : nullptr;
    const auto& pageEntries = picker.page == ObjectPickerSession::Page::Scene ? picker.sceneEntries : picker.assetEntries;
    const size_t commonCount = picker.commonEntries.size();
    const size_t total = commonCount + pageEntries.size();
    const auto entryAt = [&](size_t index) -> const ObjectPickerSession::Entry&
    {
        return index < commonCount ? picker.commonEntries[index] : pageEntries[index - commonCount];
    };
    if (picker.filteredPage != picker.page || picker.filteredSearch != picker.search)
    {
        picker.filteredPage = picker.page;
        picker.filteredSearch = picker.search;
        picker.scrollOffset = 0.0f;
        picker.matches.clear();
        const auto needle = LowerAscii(picker.search);
        if (!needle.empty())
        {
            for (size_t index = 0; index < total; ++index)
                if (LowerAscii(entryAt(index).label).find(needle) != std::string::npos)
                    picker.matches.push_back(index);
        }
    }
    const size_t count = picker.search.empty() ? total : picker.matches.size();
    const auto listIdentity = MixInspectorRevisionText(list->GetIdentity(), picker.search);
    list->SetIdentity(MixInspectorRevision(listIdentity, static_cast<uint64_t>(picker.page)));
    constexpr float cellSize = 28.0f;
    constexpr float rowHeight = 20.0f;
    constexpr float topInset = 2.0f;
    const float pitch = icons ? cellSize : rowHeight + 2.0f;
    const size_t columns = icons ? static_cast<size_t>((std::max)(1.0f, std::floor(scroll.region.size.x / cellSize))) : 1u;
    const size_t rows = (count + columns - 1u) / columns;
    const float extent = topInset + (count ? static_cast<float>(rows) * pitch : rowHeight);
    list->SetContentExtent({scroll.region.size.x, extent});
    list->SetOffset({0.0f, picker.scrollOffset});
    picker.scrollOffset = list->GetScrollOffset().y;
    const auto scrollChanged = [this, path](Maths::Vector2 offset)
    {
        if (m_objectPicker && m_objectPicker->propertyPath == path)
            m_objectPicker->scrollOffset = offset.y;
    };
    list->SetScrollChangedCallback(scrollChanged);

    const auto first = static_cast<size_t>((std::max)(0.0f, picker.scrollOffset - topInset) / pitch);
    const auto end = static_cast<size_t>(std::ceil((picker.scrollOffset + scroll.region.size.y) / pitch));
    const size_t beginIndex = (first ? first - 1u : 0u) * columns;
    const size_t endIndex = (std::min)(count, (end + 1u) * columns);
    for (size_t rowIndex = beginIndex; rowIndex < endIndex; ++rowIndex)
    {
        const auto& entry = entryAt(picker.search.empty() ? rowIndex : picker.matches[rowIndex]);
        const float y = topInset + static_cast<float>(rowIndex / columns) * pitch;
        const auto select = [this, choose, next = entry.value, index = entry.catalogIndex, revision = picker.catalogRevision, path](UI::UIEvent&)
        {
            if (!index)
            {
                choose(next);
                return;
            }
            if (!m_objectPicker || m_objectPicker->propertyPath != path || m_objectPicker->catalogRevision != revision)
                return;
            auto candidate = m_objectPicker->value;
            const auto& declared = m_objectPicker->property.valueType;
            if (AssignInspectorAssetPickerEntry(candidate, declared.IsValid() ? declared : candidate.GetType(), *index, revision))
                choose(candidate);
        };
        if (icons)
        {
            const bool selected = !m_objectPicker->mixed && entry.iconId == m_objectPicker->value.GetValue<std::string>();
            const auto cellId = id + "/icon/" + entry.iconId;
            auto cell = std::make_unique<UI::Button>(cellId);
            ApplyPanelControl(*cell, selected);
            cell->SetTooltip(entry.label);
            const float left = 2.0f + static_cast<float>(rowIndex % columns) * cellSize;
            Place(*cell, left, y, cellSize - gap, cellSize - gap);
            auto image = m_iconPainter->MakeIconElement(cellId + "/image", IconId{entry.iconId}, {20.0f, 20.0f}, IconState::Normal);
            if (image)
            {
                image->SetInteractive(false);
                Place(*image, 3.0f, 3.0f, 20.0f, 20.0f);
                cell->AddChild(std::move(image));
            }
            else
                cell->SetText(entry.label.substr(entry.label.find_last_of('.') + 1u, 2u));
            cell->AddEventListener(UI::UIEventType::Click, select);
            list->AddChild(std::move(cell));
            continue;
        }
        auto row = std::make_unique<UI::Button>(id + "/row/" + std::to_string(rowIndex));
        row->AddClass("editor-inspector-foldout-button");
        Place(*row, 4.0f, y, popupWidth - 16.0f, rowHeight);
        float labelX = 8.0f;
        bool hasPreview = false;
        if (browser && entry.catalogIndex && *entry.catalogIndex < catalog.size())
        {
            auto image = browser->MakeReferenceImage(id + "/row-preview/" + std::to_string(rowIndex),
                                                     catalog[*entry.catalogIndex].payload,
                                                     picker.iconRevision);
            if (image)
            {
                Place(*image, 4.0f, (rowHeight - 16.0f) * 0.5f, 16.0f, 16.0f);
                row->AddChild(std::move(image));
                labelX = 24.0f;
                hasPreview = true;
            }
        }
        if (!hasPreview && m_iconPainter && (entry.catalogIndex || !entry.iconId.empty()))
        {
            const auto iconId = entry.catalogIndex && *entry.catalogIndex < catalog.size() ? AssetIconResolver::Default().ResolvePath(GetEditorAssetDragPayloadPath(catalog[*entry.catalogIndex].payload)) : IconId{entry.iconId};
            auto icon = m_iconPainter->MakeIconElement(
                id + "/row-icon/" + std::to_string(rowIndex),
                iconId,
                {16.0f, 16.0f},
                IconState::Normal);
            if (icon)
            {
                Place(*icon, 4.0f, (rowHeight - 16.0f) * 0.5f, 16.0f, 16.0f);
                row->AddChild(std::move(icon));
                labelX = 24.0f;
            }
        }
        auto label = std::make_unique<UI::Label>(id + "/row-label/" + std::to_string(rowIndex));
        label->SetText(entry.label);
        label->AddClass("editor-inspector-foldout-label");
        label->SetInteractive(false);
        Place(*label, labelX, 0.0f, (std::max)(0.0f, popupWidth - 16.0f - labelX - 4.0f), rowHeight);
        row->AddChild(std::move(label));
        row->AddEventListener(UI::UIEventType::Click, select);
        list->AddChild(std::move(row));
    }
    if (!count)
    {
        auto empty = std::make_unique<UI::Label>(id + "/empty");
        empty->SetText(icons ? "No matching icons" : "No matching objects");
        empty->AddClass("editor-property-label");
        empty->SetInteractive(false);
        Place(*empty, 8.0f, topInset, popupWidth - 16.0f, 18.0f);
        list->AddChild(std::move(empty));
    }
    popup->AddChild(std::move(list));

    layer->AddChild(std::move(popup));
    root.AddChild(std::move(layer));
}

void Inspector::BeginArrayDrag(const std::string& arrayPath, const PropertyNode& arrayNode,
    const size_t index, std::function<void(const std::vector<size_t>&, size_t)> move, const float pointerY)
{
    if (m_arrayDrag)
        return;
    ArrayDragSession session;
    session.arrayPath = arrayPath;
    session.arrayNode = arrayNode;
    session.sourceIndex = index;
    session.startY = pointerY;
    session.currentY = pointerY;
    session.move = std::move(move);
    for (const auto& row : m_arrayRows)
        if (row.arrayPath == arrayPath)
            session.rows.push_back(row);
    if (session.rows.empty())
        return;

    // A press on a selected row drags the whole selection; an unselected row starts a single-row
    // drag. The click handler or the successful move updates the selection itself.
    if (IsArrayElementSelected(arrayPath, index) && m_arraySelection &&
        m_arraySelection->arrayPath == arrayPath)
    {
        session.sourceIndices = m_arraySelection->indices;
    }
    else
    {
        session.sourceIndices = {index};
    }
    std::sort(session.sourceIndices.begin(), session.sourceIndices.end());
    session.sourceIndices.erase(
        std::unique(session.sourceIndices.begin(), session.sourceIndices.end()),
        session.sourceIndices.end());
    if (std::find(session.sourceIndices.begin(), session.sourceIndices.end(), index) ==
        session.sourceIndices.end())
    {
        session.sourceIndices = {index};
    }
    m_arrayDrag = std::move(session);
}

void Inspector::UpdateArrayDragPointer(const float pointerY)
{
    if (!m_arrayDrag)
        return;
    m_arrayDrag->currentY = pointerY;
    if (!m_arrayDrag->dragging && std::abs(pointerY - m_arrayDrag->startY) > 4.0f)
        m_arrayDrag->dragging = true;
}

size_t Inspector::ArrayInsertIndex(const std::vector<ArrayElementRow>& rows, const float pointerY)
{
    for (const auto& row : rows)
    {
        if (pointerY < row.panelTop + row.height * 0.5f)
            return row.index;
    }
    return rows.empty() ? 0u : rows.back().index + 1u;
}

size_t Inspector::ArrayDragInsertIndex() const
{
    if (!m_arrayDrag)
        return 0u;
    return ArrayInsertIndex(m_arrayDrag->rows, m_arrayDrag->currentY);
}

void Inspector::EndArrayDrag()
{
    if (!m_arrayDrag)
        return;
    auto session = std::move(*m_arrayDrag);
    m_arrayDrag.reset();
    if (!session.dragging || !session.move || session.sourceIndices.empty())
        return;

    const size_t insert = ArrayInsertIndex(session.rows, session.currentY);
    const auto& sources = session.sourceIndices;
    const size_t beforeInsert = static_cast<size_t>(std::count_if(
        sources.begin(), sources.end(),
        [insert](const size_t source) { return source < insert; }));
    const size_t destinationStart = insert - beforeInsert;
    bool contiguous = true;
    for (size_t index = 1u; index < sources.size(); ++index)
    {
        if (sources[index] != sources.front() + index)
        {
            contiguous = false;
            break;
        }
    }
    if (contiguous && destinationStart == sources.front())
        return;
    session.move(sources, insert);
}

void Inspector::UpdateArraySelectionAfterMove(const std::string& arrayPath,
    const std::vector<size_t>& sourceIndices, const size_t insert)
{
    if (!m_arraySelection || m_arraySelection->arrayPath != arrayPath || sourceIndices.empty())
        return;
    const size_t beforeInsert = static_cast<size_t>(std::count_if(
        sourceIndices.begin(), sourceIndices.end(),
        [insert](const size_t source) { return source < insert; }));
    const size_t destinationStart = insert - beforeInsert;
    m_arraySelection->indices.clear();
    m_arraySelection->indices.reserve(sourceIndices.size());
    for (size_t index = 0u; index < sourceIndices.size(); ++index)
        m_arraySelection->indices.push_back(destinationStart + index);
    m_arraySelection->anchor = destinationStart;
    MarkContentDirty();
}

bool Inspector::IsArrayElementSelected(const std::string& arrayPath, const size_t index) const
{
    if (!m_arraySelection || m_arraySelection->arrayPath != arrayPath)
        return false;
    return std::find(m_arraySelection->indices.begin(), m_arraySelection->indices.end(), index) !=
        m_arraySelection->indices.end();
}

void Inspector::SelectArrayElement(const std::string& arrayPath, const size_t index,
    const bool additive, const bool range)
{
    if (!m_arraySelection || m_arraySelection->arrayPath != arrayPath)
    {
        m_arraySelection = ArraySelectionState{arrayPath, {index}, index};
        MarkContentDirty();
        return;
    }

    auto& selection = *m_arraySelection;
    if (range)
    {
        const size_t first = (std::min)(selection.anchor, index);
        const size_t last = (std::max)(selection.anchor, index);
        selection.indices.clear();
        selection.indices.reserve(last - first + 1u);
        for (size_t current = first; current <= last; ++current)
            selection.indices.push_back(current);
        MarkContentDirty();
        return;
    }

    if (additive)
    {
        const auto found = std::find(selection.indices.begin(), selection.indices.end(), index);
        if (found != selection.indices.end())
            selection.indices.erase(found);
        else
        {
            selection.indices.push_back(index);
            std::sort(selection.indices.begin(), selection.indices.end());
        }
        selection.anchor = index;
        MarkContentDirty();
        return;
    }

    selection.indices.assign(1u, index);
    selection.anchor = index;
    MarkContentDirty();
}

void Inspector::PruneArraySelection(const std::string& arrayPath, const size_t size)
{
    if (!m_arraySelection || m_arraySelection->arrayPath != arrayPath)
        return;
    const auto removed = std::erase_if(m_arraySelection->indices,
        [size](const size_t index) { return index >= size; });
    if (removed == 0u)
        return;
    if (m_arraySelection->indices.empty())
        m_arraySelection.reset();
    else
        m_arraySelection->anchor = (std::min)(m_arraySelection->anchor, m_arraySelection->indices.back());
    MarkContentDirty();
}

void Inspector::OpenArrayElementMenu(const std::string& arrayPath, const std::string& elementPath,
    const std::vector<size_t>& indices, const size_t clickedIndex, const size_t arraySize,
    const bool canReorder, const Maths::Vector2 anchor, ArrayMutationApplier apply)
{
    ArrayElementMenuSession session;
    session.arrayPath = arrayPath;
    session.elementPath = elementPath;
    session.indices = indices;
    session.clickedIndex = clickedIndex;
    session.arraySize = arraySize;
    session.canReorder = canReorder;
    session.anchor = anchor;
    session.apply = std::move(apply);
    m_arrayElementMenu = std::move(session);
    m_arrayElementMenuBuilt = false;
    MarkContentDirty();
}

void Inspector::AppendArrayElementMenu(UI::UIElement& root, const float width, const float height)
{
    if (!m_arrayElementMenu)
        return;

    if (!m_arrayElementMenuBuilt)
    {
        auto& session = *m_arrayElementMenu;
        m_arrayElementMenuControl.Clear();
        const auto apply = session.apply;
        const auto indices = session.indices;
        const auto index = session.clickedIndex;
        const auto size = session.arraySize;
        const bool single = indices.size() == 1u;
        const bool validSelection = !indices.empty() && indices.back() < size;
        const auto add = [&](const char* label, const bool enabled,
            std::function<bool(const SerializedProperty&)> mutation)
        {
            if (enabled)
            {
                m_arrayElementMenuControl.AddItem(label,
                    [this, apply, mutation = std::move(mutation)]
                    {
                        apply(mutation);
                        m_arraySelection.reset();
                        m_arrayElementMenu.reset();
                        m_arrayElementMenuBuilt = false;
                    });
            }
            else
            {
                m_arrayElementMenuControl.AddDisabledItem(label);
            }
        };

        add("Insert Above", index < size, [index](const SerializedProperty& array)
        {
            return array.InsertArrayElementAtIndex(index);
        });
        add("Insert Below", index < size, [index](const SerializedProperty& array)
        {
            return array.InsertArrayElementAtIndex(index + 1u);
        });
        add("Duplicate", validSelection, [indices](const SerializedProperty& array)
        {
            return array.DuplicateArrayElements(indices);
        });
        if (session.canReorder)
        {
            add("Move Up", single && index > 0u && index < size, [index](const SerializedProperty& array)
            {
                return array.MoveArrayElement(index, index - 1u);
            });
            add("Move Down", single && index + 1u < size, [index](const SerializedProperty& array)
            {
                return array.MoveArrayElement(index, index + 1u);
            });
        }
        m_arrayElementMenuControl.AddSeparator();
        add("Delete", validSelection, [indices](const SerializedProperty& array)
        {
            return array.RemoveArrayElements(indices);
        });
        m_arrayElementMenuControl.ShowAt(session.anchor, {0.0f, 0.0f, width, height});
        m_arrayElementMenuBuilt = true;
    }

    auto element = std::make_unique<UI::GenericMenuElement>(
        m_arrayElementMenuControl, "array-element-menu");
    Place(*element, 0.0f, 0.0f, width, height);
    element->Tick();
    RequestContentFocus(UI::IdentityScope::CombineName("array-element-menu"));
    element->SetClosedHandler([this]
    {
        m_arrayElementMenu.reset();
        m_arrayElementMenuBuilt = false;
    });
    root.AddChild(std::move(element));
}

void Inspector::BeginComponentDrag(const int32_t componentId, const float pointerY)
{
    if (m_componentDrag || !m_targets.IsSingleTarget())
        return;
    ComponentDragSession session;
    session.componentId = componentId;
    session.startY = pointerY;
    session.currentY = pointerY;
    session.rows = m_componentRows;
    const auto found = std::find_if(session.rows.begin(), session.rows.end(),
        [componentId](const ComponentRow& row) { return row.componentId == componentId; });
    if (found == session.rows.end())
        return;
    session.sourceIndex = found->index;
    m_componentDrag = std::move(session);
}

void Inspector::UpdateComponentDragPointer(const float pointerY)
{
    if (!m_componentDrag)
        return;
    m_componentDrag->currentY = pointerY;
    if (!m_componentDrag->dragging && std::abs(pointerY - m_componentDrag->startY) > 4.0f)
        m_componentDrag->dragging = true;
}

size_t Inspector::ComponentDragInsertIndex() const
{
    if (!m_componentDrag || m_componentDrag->rows.empty())
        return 0u;
    for (size_t index = 0u; index < m_componentDrag->rows.size(); ++index)
    {
        const auto& row = m_componentDrag->rows[index];
        if (m_componentDrag->currentY < row.panelTop + row.height * 0.5f)
            return index;
    }
    return m_componentDrag->rows.size();
}

void Inspector::EndComponentDrag()
{
    if (!m_componentDrag)
        return;
    auto session = std::move(*m_componentDrag);
    m_componentDrag.reset();
    if (!session.dragging || session.rows.size() < 2u)
        return;

    size_t insertRow = session.rows.size();
    for (size_t index = 0u; index < session.rows.size(); ++index)
    {
        const auto& row = session.rows[index];
        if (session.currentY < row.panelTop + row.height * 0.5f)
        {
            insertRow = index;
            break;
        }
    }
    // Rows exclude the Transform, so the row boundary maps to component index insertRow + 1.
    const size_t targetIndex = insertRow + 1u;
    size_t destination = session.sourceIndex < targetIndex ? targetIndex - 1u : targetIndex;
    // The Transform is always the first component; a drop above it lands after it.
    destination = std::clamp(destination, size_t{1}, session.rows.size());
    if (destination == session.sourceIndex)
        return;
    MoveComponentToIndex(session.componentId, destination);
}


std::unique_ptr<UI::UIElement> Inspector::BuildContent(float width, float height)
{
    NLS_PROFILE_NAMED_SCOPE("Inspector::BuildContent");
    m_referenceIconRevision.reset();
    for (auto& [path, entry] : m_componentEditors)
        entry.inCurrentLayout = false;
    m_buildDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
    m_arrayRows.clear();
    m_componentRows.clear();
    m_externalAssetDropZones.clear();
    m_suppressArrayClick = false;
    m_suppressComponentClick = false;
    const bool componentPickerOpen = m_componentPicker.IsOpen();
    if (componentPickerOpen)
    {
        m_colorPicker.reset();
        m_gradientPicker.reset();
        m_objectPicker.reset();
        m_staticPopup.reset();
    }
    UI::IdentityScopeGuard panelIdentity(GetContentIdentity());
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "inspector-root");
    root->AddClass("editor-inspector");
    Place(*root, 0, 0, width, height);
    ApplyPanelSurface(*root);
    float top = contentTop;
    if (!m_embedded && m_showSearch)
    {
        auto search = std::make_unique<UI::TextField>("search");
        UI::TextFieldOptions options;
        options.placeholder = "Search properties";
        options.commitMode = UI::ETextFieldCommitMode::Continuous;
        search->Synchronize(m_search, options);
        ApplyPanelSearchField(*search);
        const float searchWidth = (std::max)(0.0f, width - headerLeft - contentRight - rowHeight - gap);
        Place(*search, headerLeft, top, searchWidth, rowHeight);
        search->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event)
                                 {
            m_search = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
            m_scrollOffsetY = 0.0f; });
        root->AddChild(std::move(search));
        AddButton(*root, "close-search", "×", headerLeft + searchWidth + gap, top, rowHeight, [this]
                  {
                m_search.clear();
                m_showSearch = false;
                m_scrollOffsetY = 0.0f; });
        top = contentTop + rowHeight + gap;
    }
    if (m_inspectorMode != SerializedInspectorMode::Normal)
    {
        constexpr float exitWidth = 116.0f;
        AddLabel(*root, "inspector-debug-banner",
            m_inspectorMode == SerializedInspectorMode::Debug ? "Debug Mode" : "Debug Internal Mode",
            contentLeft, top, width - contentLeft - contentRight - exitWidth - gap, true);
        AddButton(*root, "inspector-debug-exit", "Exit Debug Mode",
            width - contentRight - exitWidth, top, exitWidth,
            [this] { SetInspectorMode(SerializedInspectorMode::Normal); });
        top += rowHeight + gap;
    }
    if (!m_error.empty())
    {
        AddLabel(*root, "property-error", m_error, contentLeft, top,
            width - contentLeft - contentRight);
        top += rowHeight;
    }
    if (!m_serialized)
    {
        if (!m_targets.Empty())
            AddLabel(*root, "empty-selection", "Properties are unavailable", contentLeft, top, width - contentLeft - contentRight);
        return root;
    }

    const auto* targetAdapter = InspectorRegistry::Get().ResolveTargetAdapter(m_targets);
    InspectorPresentation presentation;
    if (targetAdapter != nullptr)
        presentation = targetAdapter->BuildPresentation(m_targets, InspectorBuildContext{m_search, false});
    const auto fieldProjection = InspectorProjectionBuilder::BuildPropertyProjection(*m_serialized, m_targets, m_search, &m_collapsed);
    const bool gameObjectSelection = m_targets.IsGameObjectSelection();
    std::optional<PropertyNode> staticPopupNode;
    std::vector<PropertyNode> properties;
    if (gameObjectSelection && !presentation.roots.empty())
    {
        properties = presentation.roots.front().children;
    }
    else if (!presentation.roots.empty())
    {
        auto presentationRoot = presentation.roots.front();
        if (presentationRoot.isComponent)
            properties.push_back(std::move(presentationRoot));
        else
        {
            presentationRoot.children = fieldProjection;
            properties.push_back(std::move(presentationRoot));
        }
    }
    else
    {
        properties = fieldProjection;
    }

    if (m_inspectorMode != SerializedInspectorMode::Normal)
    {
        // Debug mode shows internal field names and the serialized path; the TypeTree already
        // includes hidden fields.
        std::function<void(PropertyNode&)> applyDebugNames = [&](PropertyNode& node)
        {
            if (!node.fieldName.empty())
                node.displayName = node.fieldName;
            const auto typeName = node.valueType.IsValid() ? node.valueType.GetName() : std::string{};
            node.metadata.tooltip = node.path.ToString() +
                (typeName.empty() ? std::string{} : " (" + typeName + ")");
            for (auto& child : node.children)
                applyDebugNames(child);
        };
        for (auto& node : properties)
            applyDebugNames(node);
        for (auto& node : presentation.auxiliary)
            applyDebugNames(node);
    }

    const std::weak_ptr<SerializedObject> owner = m_serialized;
    const auto revision = m_targets.revision;
    const auto makeCommit = [this, owner, revision](const PropertyNode& node)
    {
        const auto id = node.path.ToString();
        return PropertyValueCommit([this, owner, revision, id, node](meta::Variant value, uint64_t componentMask)
        {
            const auto object = owner.lock();
            if (!object || object != m_serialized ||
                (!IsLocked() && EditorSelectionService::Get().GetSelection().revision != revision))
                return;
            const auto target = object->FindProperty(id);
            if (!target || !target.IsEditable())
                return;
            const bool staged = componentMask == ~0ull
                ? target.SetValue(value)
                : target.SetValueComponents(value, componentMask);
            if (!staged)
                return;
            if (!object->ApplyModifiedProperties())
            {
                m_error = object->GetLastError();
                object->DiscardModifiedProperties();
            }
            else
            {
                m_error.clear();
                if (m_propertyCommitted)
                    m_propertyCommitted(node);
            }
        });
    };
    const auto applyArrayMutation = [this, owner, revision](
        const std::string& arrayPath, const PropertyNode& node, auto&& mutate)
    {
        const auto object = owner.lock();
        if (!object || object != m_serialized ||
            (!IsLocked() && EditorSelectionService::Get().GetSelection().revision != revision))
            return;
        const auto array = object->FindProperty(arrayPath);
        if (!array || !array.IsArray() || !array.IsEditable() || !mutate(array))
            return;
        if (!object->ApplyModifiedProperties())
        {
            m_error = object->GetLastError();
            object->DiscardModifiedProperties();
        }
        else
        {
            const auto elementPrefix = arrayPath + ".Array.data[";
            std::erase_if(m_collapsed, [&](const std::string& path)
            {
                return path.starts_with(elementPrefix);
            });
            m_error.clear();
            if (m_propertyCommitted)
                m_propertyCommitted(node);
        }
    };

    m_scrollRegionTop = top;
    m_scrollViewportHeight = (std::max)(0.0f, height - top);
    auto content = std::make_unique<UI::ScrollView>("inspector-properties");
    // Reconciliation preserves the previous offset for the same scroll view.
    auto scrollIdentity = MixInspectorRevision(content->GetIdentity(), m_targets.revision);
    scrollIdentity = MixInspectorRevision(scrollIdentity, GetDataMode());
    content->SetIdentity(MixInspectorRevisionText(scrollIdentity, m_search));
    UI::ScrollViewOptions scroll;
    scroll.region.padding = {0.0f, 0.0f};
    scroll.region.size = {width, m_scrollViewportHeight};
    scroll.region.offset = {0, top};
    scroll.region.border = false;
    content->Synchronize(scroll);
    top = 0.0f;

    const bool hasSyntheticTitle = !gameObjectSelection && !presentation.roots.empty() &&
        !presentation.roots.front().isComponent && !presentation.roots.front().displayName.empty();
    if (hasSyntheticTitle)
    {
        float titleX = contentLeft;
        if (m_iconPainter && presentation.roots.front().target.IsValid())
        {
            const auto& resourcePath = presentation.roots.front().target.resourcePath;
            if (!resourcePath.empty())
            {
                auto icon = m_iconPainter->MakeIconElement("asset-inspector-icon",
                    AssetIconResolver::Default().ResolvePath(resourcePath),
                    {16.0f, 16.0f}, IconState::Normal);
                if (icon)
                {
                    Place(*icon, contentLeft, top + 1.0f, 16.0f, 16.0f);
                    content->AddChild(std::move(icon));
                    titleX += 20.0f;
                }
            }
        }
        AddLabel(*content, "target-title", presentation.roots.front().displayName, titleX, top, width - titleX - contentRight);
        top += rowHeight + gap;
    }
    if (gameObjectSelection)
    {
        struct HeaderField final
        {
            PropertyNode node;
            SerializedProperty cursor;
            meta::Variant value;
            bool mixed = false;
        };
        const auto resolveHeaderField = [&](const std::string_view fieldName) -> std::optional<HeaderField>
        {
            const auto auxiliary = std::find_if(presentation.auxiliary.begin(), presentation.auxiliary.end(),
                [fieldName](const PropertyNode& property) { return property.fieldName == fieldName; });
            if (auxiliary == presentation.auxiliary.end())
                return std::nullopt;

            auto cursor = m_serialized->FindProperty(auxiliary->path.ToString());
            if (!cursor)
                return std::nullopt;

            PropertyNode node = *auxiliary;
            for (const auto& projectedRoot : fieldProjection)
                if (const auto* projected = FindProjectionProperty(projectedRoot, auxiliary->path.ToString()))
                {
                    node = *projected;
                    break;
                }
            node.path = auxiliary->path;
            node.kind = InspectorProjectionBuilder::GetPropertyKind(cursor);
            node.valueType = cursor.GetValue().IsValid() ? cursor.GetValue().GetType() : auxiliary->valueType;
            node.readOnly = !cursor.IsEditable();
            auto value = cursor.GetValue();
            const bool mixed = cursor.HasMultipleDifferentValues();
            return HeaderField{std::move(node), std::move(cursor), std::move(value), mixed};
        };

        constexpr std::string_view activeFieldName = "active";
        constexpr std::string_view nameFieldName = "name";
        constexpr std::string_view tagFieldName = "tag";
        constexpr std::string_view layerFieldName = "layer";
        constexpr std::string_view iconFieldName = "iconId";
        constexpr std::string_view staticFieldName = "staticEditorFlags";
        const auto staticFlags = resolveHeaderField(staticFieldName);
        const auto active = resolveHeaderField(activeFieldName);
        const auto objectName = resolveHeaderField(nameFieldName);
        const auto tag = resolveHeaderField(tagFieldName);
        const auto layer = resolveHeaderField(layerFieldName);

        float fieldsLeft = headerLeft;
        const auto objectIcon = resolveHeaderField(iconFieldName);
        if (m_iconPainter && objectIcon && m_targets.Active())
        {
            const auto* object = dynamic_cast<const Engine::GameObject*>(NativeReflectionAdapter::ResolveObject(*m_targets.Active()));
            const float iconSize = width >= 320.0f ? 32.0f : 24.0f;
            if (object)
            {
                auto button = std::make_unique<UI::Button>("gameobject-icon");
                button->SetAccessibilityLabel("Select Icon");
                button->AddClass("editor-component-titlebar-button");
                button->SetTooltip(objectIcon->mixed ? "Mixed icons" : "Select Icon");
                button->SetEnabled(objectIcon->cursor.IsEditable());
                Place(*button, headerLeft, top + (2.0f * rowHeight + gap - iconSize) * 0.5f, iconSize + 8.0f, iconSize);
                auto icon = m_iconPainter->MakeIconElement("gameobject-icon-image", ResolveGameObjectIcon(*object), {iconSize, iconSize}, IconState::Normal);
                if (icon && !objectIcon->mixed)
                {
                    icon->SetInteractive(false);
                    Place(*icon, 0.0f, 0.0f, iconSize, iconSize);
                    button->AddChild(std::move(icon));
                }
                else
                    button->SetText(objectIcon->mixed ? "—" : "Icon");
                auto arrow = std::make_unique<UI::DisclosureArrow>("gameobject-icon-arrow", UI::DisclosureArrowDirection::Down);
                arrow->SetInteractive(false);
                Place(*arrow, iconSize, iconSize - 8.0f, 7.0f, 7.0f);
                button->AddChild(std::move(arrow));
                const auto openIcons = [this, field = *objectIcon, commit = makeCommit(objectIcon->node)](UI::UIEvent& event)
                {
                    ObjectPickerSession picker;
                    picker.page = ObjectPickerSession::Page::Icons;
                    picker.propertyPath = field.node.path.ToString();
                    picker.anchor = event.position;
                    picker.value = field.value;
                    picker.mixed = field.mixed;
                    picker.commit = commit;
                    for (const auto& definition : m_iconPainter->GetService().GetRegistry().GetDefinitions())
                    {
                        if (definition.kind == IconKind::Generated || definition.kind == IconKind::Glyph)
                            continue;
                        const auto label = definition.id.substr(IconRegistry::IdPrefix.size());
                        picker.assetEntries.push_back({label, meta::Variant(definition.id), definition.id});
                    }
                    m_objectPicker = std::move(picker);
                    event.StopPropagation();
                };
                button->AddEventListener(UI::UIEventType::Click, openIcons);
                content->AddChild(std::move(button));
                fieldsLeft += iconSize + 12.0f;
            }
        }
        if (active || objectName)
        {
            constexpr float staticWidth = 76.0f;
            constexpr float toggleWidth = 16.0f;
            const float nameRight = width - contentRight - (staticFlags ? staticWidth + gap : 0.0f);
            if (active)
            {
                auto toggle = std::make_unique<UI::Toggle>("gameobject-active");
                UI::ToggleOptions options;
                options.isOn = active->value.ToBool();
                options.isMixed = active->mixed;
                toggle->Synchronize(options);
                toggle->SetEnabled(active->cursor.IsEditable());
                toggle->SetTooltip(active->node.metadata.tooltip.empty() ? "Active" : active->node.metadata.tooltip);
                toggle->SetAccessibilityLabel("Active");
                toggle->AddEventListener(UI::UIEventType::ValueChanged,
                                         [commit = makeCommit(active->node)](UI::UIEvent& event)
                                         {
                                             const auto& source = static_cast<const UI::Toggle&>(*event.target);
                                             commit(meta::Variant(source.IsOn()), ~0ull);
                                         });
                Place(*toggle, fieldsLeft, top + (rowHeight - toggleWidth) * 0.5f, toggleWidth, toggleWidth);
                content->AddChild(std::move(toggle));
            }

            if (objectName)
            {
                auto field = std::make_unique<UI::TextField>("gameobject-name");
                UI::TextFieldOptions options;
                if (objectName->mixed)
                    options.placeholder = "Mixed";
                const auto text = objectName->mixed
                    ? std::string{}
                    : objectName->value.GetValue<std::string>();
                field->Synchronize(text, options);
                field->AddClass("ui-text-field");
                auto nameStyle = field->GetStyle();
                nameStyle.fontStyle = UI::UIFontStyle::Bold;
                field->SetStyle(nameStyle);
                field->AddEventListener(UI::UIEventType::ValueChanged,
                                        [commit = makeCommit(objectName->node), text](UI::UIEvent& event)
                                        {
                                            auto& source = static_cast<UI::TextField&>(*event.target);
                                            if (source.GetEditBuffer().empty())
                                            {
                                                source.SetText(text);
                                                return;
                                            }
                                            commit(meta::Variant(source.GetEditBuffer()), ~0ull);
                                        });
                field->SetTooltip(objectName->node.metadata.tooltip.empty() ? text : objectName->node.metadata.tooltip);
                field->SetAccessibilityLabel("Name");
                field->SetEnabled(objectName->cursor.IsEditable());
                const float nameX = fieldsLeft + (active ? toggleWidth + gap : 0.0f);
                if (m_targets.targets.size() > 1u)
                {
                    // Show the number of inspected objects beside a multi-selection name.
                    constexpr float countWidth = 30.0f;
                    Place(*field, nameX, top, (std::max)(0.0f, nameRight - countWidth - nameX), rowHeight);
                    content->AddChild(std::move(field));
                    AddLabel(*content, "gameobject-selection-count", "(" + std::to_string(m_targets.targets.size()) + ")", nameRight - countWidth, top, countWidth);
                }
                else
                {
                    Place(*field, nameX, top, (std::max)(0.0f, nameRight - nameX), rowHeight);
                    content->AddChild(std::move(field));
                }
            }
            if (staticFlags)
            {
                const auto bits = staticFlags->value.GetValue<int32_t>() & Flags::All;
                const bool full = bits == Flags::All;
                const bool mixed = (bits != 0 && !full) || (staticFlags->mixed && std::ranges::any_of(staticFlags->cursor.GetTargetValues(), [bits](const meta::Variant& value)
                                                                                                      { return (value.GetValue<int32_t>() & Flags::All) != bits; }));
                const bool editable = staticFlags->cursor.IsEditable();
                constexpr float arrowWidth = 16.0f;
                const float x = nameRight + gap;
                auto& toggle = AddStaticToggle(*content, "gameobject-static", "Static", {x, top, staticWidth - arrowWidth, rowHeight}, full && !mixed, mixed, editable, [this, owner = std::weak_ptr(m_serialized), node = staticFlags->node, enable = !full || mixed]
                                               {
                        if (owner.lock() == m_serialized)
                            ChangeStaticFlags(node, Flags::All, enable); });
                toggle.SetTooltip(mixed ? "Mixed static flags" : full ? "Clear all static flags" :
                                                                        "Enable all static flags");
                auto button = std::make_unique<UI::Button>("gameobject-static-dropdown");
                button->SetAccessibilityLabel("Static flags");
                button->SetEnabled(editable);
                button->AddClass("editor-component-titlebar-button");
                button->SetTooltip("Choose individual static flags");
                Place(*button, x + staticWidth - arrowWidth, top, arrowWidth, rowHeight);
                auto arrow = std::make_unique<UI::DisclosureArrow>("gameobject-static-arrow", UI::DisclosureArrowDirection::Down);
                arrow->SetInteractive(false);
                Place(*arrow, 4.0f, 5.0f, 8.0f, 8.0f);
                button->AddChild(std::move(arrow));
                button->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent& event)
                                         {
                    m_staticPopup = StaticPopup{StaticHistoryCursor()};
                    event.StopPropagation(); });
                content->AddChild(std::move(button));
                if (m_staticPopup)
                    staticPopupNode = staticFlags->node;
            }
            top += rowHeight + gap;
        }

        const auto buildChoiceField = [&](HeaderField field, std::vector<InspectorPropertyChoice> choices)
        {
            field.node.kind = InspectorPropertyKind::Choice;
            field.node.choices = std::move(choices);
            auto control = BuildInspectorValueField(field.node, field.value, field.mixed,
                field.cursor.IsEditable() ? makeCommit(field.node) : PropertyValueCommit{});
            control->SetEnabled(field.cursor.IsEditable());
            if (!field.node.metadata.tooltip.empty())
                control->SetTooltip(field.node.metadata.tooltip);
            return control;
        };

        const float headerSpacing = width >= 320.0f ? 10.0f : 5.0f;
        constexpr float tagLabelWidth = 24.0f;
        constexpr float layerLabelWidth = 34.0f;
        const float fieldWidth = std::floor((std::max)(0.0f, width - fieldsLeft - contentRight - tagLabelWidth - layerLabelWidth - headerSpacing - 2.0f * gap) * 0.5f);
        if (tag || layer)
        {
            if (tag)
            {
                auto commit = tag->cursor.IsEditable() ? makeCommit(tag->node) : PropertyValueCommit{};
                auto field = std::make_unique<UI::TagField>(tag->node.path.ToString());
                UI::TagFieldOptions options;
                options.items = TagLayerSettings::GetTags();
                options.value = tag->value.GetValue<std::string>();
                options.mixed = tag->mixed;
                options.control.disabled = !commit;
                options.control.readOnly = !commit;
                field->Synchronize(options);
                field->OnSelectionChanged = [commit](const std::string& value) mutable
                {
                    if (commit)
                        commit(meta::Variant(value), ~0ull);
                };
                field->SetEnabled(tag->cursor.IsEditable());
                if (!tag->node.metadata.tooltip.empty())
                    field->SetTooltip(tag->node.metadata.tooltip);
                AddLabel(*content, "gameobject-tag-label", "Tag", fieldsLeft, top, tagLabelWidth);
                const float fieldX = fieldsLeft + tagLabelWidth + gap;
                Place(*field, fieldX, top, fieldWidth, rowHeight);
                content->AddChild(std::move(field));
            }

            if (layer)
            {
                auto commit = layer->cursor.IsEditable() ? makeCommit(layer->node) : PropertyValueCommit{};
                auto field = std::make_unique<UI::LayerField>(layer->node.path.ToString());
                UI::LayerFieldOptions options;
                const auto& layers = TagLayerSettings::GetLayers();
                options.items.reserve(layers.size());
                for (const auto& layerName : layers)
                    options.items.push_back(layerName);
                options.value = layer->value.GetValue<int32_t>();
                options.mixed = layer->mixed;
                options.control.disabled = !commit;
                options.control.readOnly = !commit;
                field->Synchronize(options);
                field->OnSelectionChanged = [commit](const int32_t value) mutable
                {
                    if (commit)
                        commit(meta::Variant(value), ~0ull);
                };
                field->SetEnabled(layer->cursor.IsEditable());
                if (!layer->node.metadata.tooltip.empty())
                    field->SetTooltip(layer->node.metadata.tooltip);
                const float layerX = fieldsLeft + tagLabelWidth + gap + fieldWidth + headerSpacing;
                AddLabel(*content, "gameobject-layer-label", "Layer", layerX, top, layerLabelWidth);
                const float fieldX = layerX + layerLabelWidth + gap;
                Place(*field, fieldX, top, width - fieldX - contentRight, rowHeight);
                content->AddChild(std::move(field));
            }
            top += rowHeight + gap;
        }

        constexpr std::array headerFields{activeFieldName, nameFieldName, tagFieldName, layerFieldName, iconFieldName, staticFieldName};
        for (const auto& auxiliary : presentation.auxiliary)
        {
            if (std::find(headerFields.begin(), headerFields.end(), auxiliary.fieldName) != headerFields.end())
                continue;
            const auto cursor = m_serialized->FindProperty(auxiliary.path.ToString());
            if (!cursor)
                continue;
            PropertyNode node = auxiliary;
            for (const auto& projectedRoot : fieldProjection)
                if (const auto* projected = FindProjectionProperty(projectedRoot, auxiliary.path.ToString()))
                {
                    node = *projected;
                    break;
                }
            node.path = auxiliary.path;
            node.kind = InspectorProjectionBuilder::GetPropertyKind(cursor);
            node.valueType = cursor.GetValue().IsValid() ? cursor.GetValue().GetType() : auxiliary.valueType;
            node.readOnly = !cursor.IsEditable();
            const auto value = cursor.GetValue();
            const bool mixed = cursor.HasMultipleDifferentValues();
            const float labelWidth = InspectorLabelWidth(width, headerLeft);
            auto& headerCaption = AddLabel(*content, "header-label/" + node.path.ToString(), node.displayName,
                headerLeft, top, labelWidth - gap, true);
            const auto commit = cursor.IsEditable() ? makeCommit(node) : PropertyValueCommit{};
            if (!commit)
                headerCaption.AddClass("editor-property-label--read-only");
            auto field = BuildValueField(node, value, mixed, commit);
            if (!node.metadata.tooltip.empty())
                field->SetTooltip(node.metadata.tooltip);
            const float fieldX = headerLeft + labelWidth;
            const float fieldWidth = width - headerLeft - labelWidth - contentRight;
            Place(*field, fieldX, top, fieldWidth, rowHeight);
            content->AddChild(std::move(field));
            if (node.kind == InspectorPropertyKind::ObjectReference && commit)
            {
                m_externalAssetDropZones.push_back(
                    {{fieldX, m_scrollRegionTop + top - m_scrollOffsetY, fieldWidth, rowHeight}, node, value, commit});
                if (m_externalAssetHoverPath == node.path.ToString())
                    AddObjectDropHighlight(*content, "header-reference-drop/" + node.path.ToString(), fieldX, top, fieldWidth, rowHeight);
            }
            top += rowHeight + gap;
        }
    }

    if (targetAdapter != nullptr)
    {
        const auto actions = targetAdapter->GetActions(m_targets);
        size_t actionIndex = 0u;
        for (const auto& action : actions)
        {
            const auto actionTargets = m_targets;
            const auto* adapter = targetAdapter;
            AddButton(*content, "target-action/" + std::to_string(actionIndex++), action.label, contentLeft, top, width - contentLeft - contentRight, [this, adapter, actionTargets, kind = action.kind]
                      {
                    std::string error;
                    if (!adapter->ExecuteAction(actionTargets, kind, error))
                        m_error = std::move(error);
                    else
                    {
                        m_error.clear();
                        if (m_serialized)
                            m_serialized->Update();
                    } },
                      action.enabled);
            top += rowHeight + gap;
        }
    }
    std::unique_ptr<UI::GenericMenuElement> openPrefabOverridesMenu;
    if (gameObjectSelection)
    {
        // Show the Prefab header for every prefab instance, including one without overrides. Only
        // the menu build pays for override discovery.
        if (IsPrefabInstanceTarget(m_targets))
        {
            AddLabel(*content, "prefab-toolbar-label", "Prefab", headerLeft, top, 44.0f);
            constexpr float overridesWidth = 84.0f;
            constexpr float selectWidth = 52.0f;
            constexpr float openWidth = 44.0f;
            const float openX = width - contentRight - openWidth;
            const float selectX = openX - gap - selectWidth;
            const float overridesX = selectX - gap - overridesWidth;
            const float assetX = headerLeft + 48.0f;
            const float assetWidth = (std::max)(0.0f, overridesX - gap - assetX);
            const auto overridesY = top;
            const auto pingPrefabAsset = [this]
            {
                const auto path = ResolvePrefabSourceAssetPath(m_targets);
                if (path.empty())
                {
                    m_error = "The prefab source asset path could not be resolved.";
                    return;
                }
                m_error.clear();
                EDITOR_EXEC(PingAsset(path));
            };
            const auto assetName = GetPrefabSourceDisplayName(m_targets);
            AddButton(*content, "prefab-asset", assetName.empty() ? "Prefab" : assetName, assetX, top, assetWidth, pingPrefabAsset);
            AddButton(*content, "prefab-select", "Select", selectX, top, selectWidth, pingPrefabAsset);
            AddButton(*content, "prefab-open", "Open", openX, top, openWidth, [this]
                      {
                const auto path = ResolvePrefabSourceAssetPath(m_targets);
                if (path.empty())
                {
                    m_error = "The prefab source asset path could not be resolved.";
                    return;
                }
                std::string error;
                if (!EDITOR_EXEC(OpenPrefabStageFromAsset(path, GetPrefabSourceSubAssetKey(m_targets), error)))
                    m_error = std::move(error);
                else
                    m_error.clear(); });
            AddButton(*content, "prefab-overrides", "Overrides", overridesX, overridesY, overridesWidth, [this]
                      {
                    m_openPrefabOverrides = true;
                    m_prefabOverridesBuilt = false; });
            if (m_openPrefabOverrides)
            {
                if (!m_prefabOverridesBuilt)
                {
                    m_prefabOverridesMenu.Clear();
                    const auto overrideItems = GetPrefabOverrideMenuItems(m_targets);
                    const auto addOverrideAction = [this](const std::string& identity,
                        const PrefabInspectorActionKind kind, const char* label, const bool enabled,
                        std::vector<UI::GenericMenuItem>& submenu)
                    {
                        UI::GenericMenuItem item;
                        item.label = label;
                        item.enabled = enabled;
                        item.action = [this, targets = m_targets, identity, kind]
                        {
                            std::string error;
                            if (!ExecutePrefabOverrideMenuItem(targets, identity, kind, error))
                                m_error = std::move(error);
                            else
                            {
                                m_error.clear();
                                if (m_serialized)
                                    m_serialized->Update();
                            }
                            m_openPrefabOverrides = false;
                            m_prefabOverridesBuilt = false;
                        };
                        submenu.push_back(std::move(item));
                    };
                    for (const auto& overrideItem : overrideItems)
                    {
                        std::vector<UI::GenericMenuItem> submenu;
                        addOverrideAction(overrideItem.identity, PrefabInspectorActionKind::Apply,
                            "Apply to Prefab", overrideItem.canApply, submenu);
                        addOverrideAction(overrideItem.identity, PrefabInspectorActionKind::Revert,
                            "Revert", overrideItem.canRevert, submenu);
                        m_prefabOverridesMenu.AddSubmenu(overrideItem.label, std::move(submenu));
                    }
                    if (overrideItems.empty())
                        m_prefabOverridesMenu.AddDisabledItem("No Overrides");
                    else
                        m_prefabOverridesMenu.AddSeparator();
                    const auto prefabActions = GetPrefabInspectorActions(m_targets);
                    for (const auto& action : prefabActions)
                    {
                        const auto actionTargets = m_targets;
                        if (action.enabled)
                        {
                            m_prefabOverridesMenu.AddItem(action.label,
                                [this, actionTargets, kind = action.kind]
                                {
                                    std::string error;
                                    if (!ExecutePrefabInspectorAction(actionTargets, kind, error))
                                        m_error = std::move(error);
                                    else
                                    {
                                        m_error.clear();
                                        if (m_serialized)
                                            m_serialized->Update();
                                    }
                                    m_openPrefabOverrides = false;
                                    m_prefabOverridesBuilt = false;
                                });
                        }
                        else
                        {
                            m_prefabOverridesMenu.AddDisabledItem(action.label);
                        }
                    }
                    m_prefabOverridesMenu.ShowAt({overridesX, m_scrollRegionTop + overridesY - m_scrollOffsetY + rowHeight + gap},
                                                 {0.0f, 0.0f, width, height});
                    m_prefabOverridesBuilt = true;
                }
                auto element = std::make_unique<UI::GenericMenuElement>(
                    m_prefabOverridesMenu, "prefab-overrides-menu");
                Place(*element, 0.0f, 0.0f, width, height);
                element->Tick();
                RequestContentFocus(UI::IdentityScope::CombineName("prefab-overrides-menu"));
                element->SetClosedHandler([this]
                {
                    m_openPrefabOverrides = false;
                    m_prefabOverridesBuilt = false;
                });
                openPrefabOverridesMenu = std::move(element);
            }
            top += rowHeight + gap;
        }
    }

    const bool showAddComponent = gameObjectSelection && m_targets.Primary() != nullptr;
    float y = top + (top > 0.0f ? contentTop : 0.0f);
    std::unique_ptr<UI::GenericMenuElement> openComponentMenu;
    auto append = [&](auto&& self, const PropertyNode& node, unsigned depth) -> void {
        const auto id = node.path.ToString();
        const float x = node.isComponent ? componentRowLeft : PropertyRowX(depth);
        const bool hasChildren = !node.children.empty() || node.isComponent || node.kind == InspectorPropertyKind::Array;
        auto cursor = m_serialized->FindProperty(id);
        const auto arrayElement = ParseArrayElementAddress(id);
        const auto* arrayProjection = arrayElement
            ? FindProjectedProperty(properties, arrayElement->arrayPath)
            : nullptr;
        const bool canReorderArrayElements = arrayProjection == nullptr || !arrayProjection->metadata.nonReorderable;
        const float elementControlsWidth = arrayElement
            ? (canReorderArrayElements ? 86.0f : 42.0f)
            : 0.0f;
        y += (std::max)(0.0f, node.metadata.spaceBefore);
        if (!node.metadata.header.empty())
        {
            if (ShouldBuildRow(y, rowHeight))
                AddLabel(*content, "property-header/" + id, node.metadata.header, x, y, width - x - contentRight);
            y += rowHeight + gap;
        }
        const auto drawArrayElementActions = [&](const PropertyNode& elementNode, const ArrayElementAddress& address,
                                                 const float startX)
        {
            const auto parent = m_serialized->FindProperty(address.arrayPath);
            if (!parent || !parent.IsArray() || !parent.IsEditable() || parent.IsFixedBuffer())
                return;
            const auto* arrayNode = FindProjectedProperty(properties, address.arrayPath);
            const bool canReorder = arrayNode == nullptr || !arrayNode->metadata.nonReorderable;
            const auto commonSize = parent.GetMinArraySize();
            const auto index = address.index;
            constexpr float controlWidth = 20.0f;
            constexpr float controlGap = 2.0f;
            const float controlsX = startX;
            const float duplicateOffset = canReorder ? 2.0f * (controlWidth + controlGap) : 0.0f;
            if (canReorder)
            {
                AddButton(*content, "array-up/" + elementNode.path.ToString(), "^", controlsX, y,
                    controlWidth, [applyArrayMutation, address, elementNode, index]
                {
                    if (index == 0u)
                        return;
                    applyArrayMutation(address.arrayPath, elementNode, [index](const SerializedProperty& array)
                    {
                        return array.MoveArrayElement(index, index - 1u);
                    });
                    }, index > 0u && index < commonSize);
                AddButton(*content, "array-down/" + elementNode.path.ToString(), "v",
                    controlsX + controlWidth + controlGap, y, controlWidth,
                    [applyArrayMutation, address, elementNode, index]
                {
                    applyArrayMutation(address.arrayPath, elementNode, [index](const SerializedProperty& array)
                    {
                        return array.MoveArrayElement(index, index + 1u);
                    });
                    }, index + 1u < commonSize);
            }
            AddButton(*content, "array-duplicate/" + elementNode.path.ToString(), "+",
                controlsX + duplicateOffset, y, controlWidth,
                [applyArrayMutation, address, elementNode, index]
                {
                    applyArrayMutation(address.arrayPath, elementNode, [index](const SerializedProperty& array)
                    {
                        const std::array<size_t, 1> selected{index};
                        return array.DuplicateArrayElements(selected);
                    });
                }, index < commonSize);
            AddButton(*content, "array-remove/" + elementNode.path.ToString(), "x",
                controlsX + duplicateOffset + controlWidth + controlGap, y, controlWidth,
                [applyArrayMutation, address, elementNode, index]
                {
                    applyArrayMutation(address.arrayPath, elementNode, [index](const SerializedProperty& array)
                    {
                        return array.DeleteArrayElementAtIndex(index);
                    });
                }, index < commonSize);
        };
        if (hasChildren)
        {
            const bool open = !m_collapsed.contains(id) || !m_search.empty();
            const float headerHeight = node.isComponent ? titlebarHeight : rowHeight;
            const bool buildHeader = ShouldBuildRow(y, headerHeight);
            if (node.isComponent)
            {
                const int32_t componentId = static_cast<int32_t>(node.target.instanceId);
                const float menuWidth = titlebarMenuWidth;
                const float enabledWidth = node.isTransform ? 0.0f : 16.0f;
                const float titlebarWidth = (std::max)(0.0f, width - x);
                const float titleRight = (std::max)(0.0f,
                    titlebarWidth - menuWidth - enabledWidth - 2.0f * gap);
                const bool addedComponent = IsAddedPrefabComponent(node);
                if (node.isRemovedComponent)
                {
                    if (buildHeader)
                    {
                        constexpr float revertWidth = 60.0f;
                        const float revertX = (std::max)(0.0f, titlebarWidth - revertWidth - gap);
                        auto titlebar = std::make_unique<UI::UIElement>(
                            UI::UIElementType::Panel, "component-titlebar/" + id);
                        titlebar->AddClass("editor-component-titlebar");
                        titlebar->AddClass("editor-component-titlebar--prefab-removed");
                        titlebar->SetAccessibilityRole(UI::UIAccessibilityRole::Group);
                        Place(*titlebar, x, y, titlebarWidth, headerHeight);
                        auto& titleButton = AddTitlebarTitle(*titlebar, "group/" + id,
                            node.displayName + " (Removed)", 14.0f, 0,
                            (std::max)(0.0f, revertX - 14.0f - gap), headerHeight, false, [] {});
                        titleButton.AddClass("editor-component-titlebar-button--prefab-removed");
                        AddButton(*titlebar, "component-restore/" + id, "Revert",
                            revertX, 0, revertWidth, [this, targets = m_targets,
                                sourceId = node.prefabSourceObjectId]
                            {
                                std::string error;
                                if (!RestoreRemovedPrefabComponent(targets, sourceId, error))
                                    m_error = std::move(error);
                                else
                                {
                                    m_error.clear();
                                    Refresh();
                                }
                            }, true, headerHeight);
                        content->AddChild(std::move(titlebar));
                    }
                    y += headerHeight + gap;
                    return;
                }
                if (buildHeader)
                {
                    auto titlebar = std::make_unique<UI::UIElement>(
                        UI::UIElementType::Panel, "component-titlebar/" + id);
                    titlebar->AddClass("editor-component-titlebar");
                    if (addedComponent)
                        titlebar->AddClass("editor-component-titlebar--prefab-added");
                    titlebar->SetAccessibilityRole(UI::UIAccessibilityRole::Group);
                    titlebar->SetInteractive(true);
                    Place(*titlebar, x, y, titlebarWidth, headerHeight);
                    // The component menu opens from anywhere on the titlebar, not only from the
                    // options button; the button stays as the discoverable entry point.
                    titlebar->AddEventListener(UI::UIEventType::ContextMenu, [this, id](UI::UIEvent& event)
                    {
                        m_openComponentMenu = id;
                        event.StopPropagation();
                    });

                    // The titlebar is an arrow, then the component icon, then the name; the icon is
                    // what lets a user tell components apart without reading the title.
                    constexpr float foldoutArrowWidth = 13.0f;
                    constexpr float componentIconSize = 16.0f;
                    auto foldoutButton = std::make_unique<UI::Button>("component-foldout/" + id);
                    foldoutButton->AddClass("editor-component-titlebar-button");
                    foldoutButton->SetTooltip((open ? "Collapse " : "Expand ") + node.displayName);
                    foldoutButton->SetAccessibilityLabel(foldoutButton->GetTooltip());
                    auto arrow = std::make_unique<UI::DisclosureArrow>("component-foldout-arrow/" + id,
                        open ? UI::DisclosureArrowDirection::Down : UI::DisclosureArrowDirection::Right);
                    arrow->AddClass("editor-disclosure-arrow");
                    arrow->SetInteractive(false);
                    Place(*arrow, 6.0f, (headerHeight - 8.0f) * 0.5f, 8.0f, 8.0f);
                    foldoutButton->AddChild(std::move(arrow));
                    foldoutButton->AddEventListener(UI::UIEventType::Click, [this, id, open](UI::UIEvent&)
                    {
                        if (open) m_collapsed.insert(id);
                        else m_collapsed.erase(id);
                    });
                    float titleX = foldoutArrowWidth + 4.0f;
                    if (m_iconPainter)
                    {
                        if (const auto* component = dynamic_cast<const Engine::Component*>(
                                NativeReflectionAdapter::ResolveObject(node.target)))
                        {
                            auto icon = m_iconPainter->MakeIconElement("component-icon/" + id,
                                ResolveComponentIcon(*component),
                                {componentIconSize, componentIconSize}, IconState::Normal);
                            if (icon)
                            {
                                Place(*icon, titleX + 2.0f, (headerHeight - componentIconSize) * 0.5f,
                                    componentIconSize, componentIconSize);
                                icon->SetInteractive(false);
                                foldoutButton->AddChild(std::move(icon));
                                titleX += componentIconSize + 4.0f;
                            }
                        }
                    }

                    Place(*foldoutButton, 0, 0, titleX, headerHeight);
                    titlebar->AddChild(std::move(foldoutButton));
                    auto& titleButton = AddTitlebarTitle(*titlebar, "group/" + id, node.displayName, titleX, 0,
                        (std::max)(0.0f, titleRight - titleX), headerHeight, addedComponent, [this, id, open]
                        {
                            if (m_suppressComponentClick)
                            {
                                m_suppressComponentClick = false;
                                return;
                            }
                            if (open) m_collapsed.insert(id);
                            else m_collapsed.erase(id);
                        });
                    if (m_targets.IsSingleTarget() && !node.isTransform)
                    {
                        if (const auto* component = ResolveComponent(componentId);
                            component != nullptr && component->gameobject() != nullptr)
                        {
                            const auto& components = component->gameobject()->GetComponents();
                            const auto found = std::find_if(components.begin(), components.end(),
                                [component](const auto& candidate) { return candidate.get() == component; });
                            if (found != components.end())
                            {
                                m_componentRows.push_back({componentId,
                                    static_cast<size_t>(found - components.begin()),
                                    m_scrollRegionTop + y - m_scrollOffsetY, headerHeight});
                            }
                        }
                        titleButton.AddEventListener(UI::UIEventType::PointerDown,
                            [this, componentId](UI::UIEvent& event)
                            {
                                BeginComponentDrag(componentId, event.position.y);
                            });
                        titleButton.AddEventListener(UI::UIEventType::PointerMove,
                            [this, componentId](UI::UIEvent& event)
                            {
                                if (!m_componentDrag || m_componentDrag->componentId != componentId)
                                    return;
                                UpdateComponentDragPointer(event.position.y);
                            });
                        titleButton.AddEventListener(UI::UIEventType::PointerUp, [this](UI::UIEvent&)
                        {
                            if (!m_componentDrag)
                                return;
                            if (m_componentDrag->dragging)
                            {
                                m_suppressComponentClick = true;
                                EndComponentDrag();
                            }
                            else
                            {
                                m_componentDrag.reset();
                            }
                        });
                    }

                    const auto componentTargets = GetPropertyNodeTargets(node);
                    if (!node.isTransform && AccessorSerializedBackend::SupportsComponentHeader(InspectorTargetSet{componentTargets}))
                    {
                        bool anyEnabled = false;
                        bool anyDisabled = false;
                        for (const auto& target : componentTargets)
                            if (const auto* component = dynamic_cast<const Engine::Component*>(NativeReflectionAdapter::ResolveObject(target)))
                            {
                                anyEnabled |= component->IsSelfEnabled();
                                anyDisabled |= !component->IsSelfEnabled();
                            }
                        const auto enabledCommit = [this, componentTargets, revision](meta::Variant value, uint64_t)
                        {
                            if (!IsLocked() && EditorSelectionService::Get().GetSelection().revision != revision)
                                return;
                            auto backend = AccessorSerializedBackend::CreateComponentHeader();
                            if (!AccessorSerializedBackend::SupportsComponentHeader(InspectorTargetSet{componentTargets}))
                                return;
                            auto object = std::make_shared<SerializedObject>(InspectorTargetSet{componentTargets}, std::move(backend));
                            const auto property = object->FindProperty("enabled");
                            if (!property || !property.SetValue(value))
                                return;
                            if (!object->ApplyModifiedProperties())
                            {
                                m_error = object->GetLastError();
                                object->DiscardModifiedProperties();
                            }
                            else
                            {
                                m_error.clear();
                                if (m_serialized)
                                    m_serialized->Update();
                            }
                        };
                        auto toggle = std::make_unique<UI::Toggle>("component-enabled/" + id);
                        UI::ToggleOptions toggleOptions;
                        toggleOptions.isOn = anyEnabled;
                        toggleOptions.isMixed = anyEnabled && anyDisabled;
                        toggle->Synchronize(toggleOptions);
                        toggle->SetTooltip("Enable " + node.displayName);
                        toggle->SetAccessibilityLabel(toggle->GetTooltip());
                        toggle->AddEventListener(UI::UIEventType::ValueChanged,
                            [toggleCommit = enabledCommit](UI::UIEvent& event)
                            {
                                const auto& source = static_cast<const UI::Toggle&>(*event.target);
                                toggleCommit(meta::Variant(source.IsOn()), ~0ull);
                            });
                        Place(*toggle, titlebarWidth - 4.0f - enabledWidth, (headerHeight - enabledWidth) * 0.5f, enabledWidth, enabledWidth);
                        titlebar->AddChild(std::move(toggle));
                    }

                    AddComponentMenuButton(*titlebar, id, m_iconPainter, titleRight, headerHeight, [this, id]
                                           { m_openComponentMenu = id; });

                    content->AddChild(std::move(titlebar));

                    if (m_openComponentMenu == id)
                    {
                        if (m_componentMenuBuiltId != id)
                        {
                            m_componentMenu.Clear();
                            const auto addCommand = [&](const std::string& command, const std::string& label)
                            {
                                if (CanExecuteComponentCommand(command, componentId))
                                    m_componentMenu.AddItem(label, [this, command, componentId]
                                    {
                                        static_cast<void>(ExecuteComponentCommand(command, componentId));
                                        m_openComponentMenu.clear();
                                    });
                                else
                                    m_componentMenu.AddDisabledItem(label);
                            };
                            addCommand("reset", "Reset");
                            addCommand("copy", "Copy Component");
                            addCommand("paste", "Paste Component Values");
                            m_componentMenu.AddSeparator();
                            addCommand("up", "Move Up");
                            addCommand("down", "Move Down");
                            m_componentMenu.AddSeparator();
                            addCommand("remove", "Remove Component");
                            const auto prefabActions = GetPrefabInspectorActions(node);
                            if (!prefabActions.empty())
                            {
                                m_componentMenu.AddSeparator();
                                for (const auto& action : prefabActions)
                                {
                                    if (action.enabled)
                                    {
                                        const auto componentNode = node;
                                        m_componentMenu.AddItem(action.label,
                                            [this, componentNode, kind = action.kind]
                                            {
                                                std::string error;
                                                if (!ExecutePrefabInspectorAction(componentNode, kind, error))
                                                    m_error = std::move(error);
                                                else
                                                {
                                                    m_error.clear();
                                                    if (m_serialized)
                                                        m_serialized->Update();
                                                }
                                                m_openComponentMenu.clear();
                                            });
                                    }
                                    else
                                    {
                                        m_componentMenu.AddDisabledItem(action.label);
                                    }
                                }
                            }
                            m_componentMenu.ShowAt(
                                {width - 184.0f, m_scrollRegionTop + y - m_scrollOffsetY + headerHeight},
                                {0.0f, 0.0f, width, height});
                            m_componentMenuBuiltId = id;
                        }
                        auto element = std::make_unique<UI::GenericMenuElement>(
                            m_componentMenu, "component-menu/" + id);
                        Place(*element, 0.0f, 0.0f, width, height);
                        element->Tick();
                        RequestContentFocus(UI::IdentityScope::CombineName("component-menu/" + id));
                        element->SetClosedHandler([this]
                        {
                            m_openComponentMenu.clear();
                            m_componentMenuBuiltId.clear();
                        });
                        if (!openComponentMenu)
                            openComponentMenu = std::move(element);
                    }
                }
                if (m_targets.IsSingleTarget())
                    m_componentTarget = componentId;
            }
            else if (node.kind == InspectorPropertyKind::Array && buildHeader)
            {
                const float addButtonWidth = 24.0f;
                const float sizeFieldWidth = 64.0f;
                const float sizeLabelWidth = 30.0f;
                const float foldoutWidth = (std::max)(0.0f,
                    width - x - addButtonWidth - sizeFieldWidth - sizeLabelWidth - 2.0f * gap - contentRight);
                AddFoldoutRow(*content, "group/" + id, node.displayName, open,
                    x, y, foldoutWidth, [this, id, open]
                    {
                        if (open) m_collapsed.insert(id);
                        else m_collapsed.erase(id);
                    });
                const auto sizes = cursor ? cursor.GetArraySizes() : std::vector<size_t>{};
                const bool mixedSize = sizes.size() > 1u &&
                    std::any_of(sizes.begin() + 1, sizes.end(), [&](const size_t value) { return value != sizes.front(); });
                const auto currentSize = cursor
                    ? (cursor.IsFixedBuffer() ? cursor.GetFixedBufferSize() : cursor.GetArraySize())
                    : 0u;
                PruneArraySelection(id, currentSize);
                const bool resizable = cursor && cursor.IsEditable() && !cursor.IsFixedBuffer();
                PropertyNode sizeNode = node;
                sizeNode.path = PropertyPath(id).ArraySize();
                sizeNode.fieldName = "size";
                sizeNode.displayName = "Size";
                sizeNode.kind = InspectorPropertyKind::SignedInteger32;
                sizeNode.valueType = NLS_TYPEOF(int32_t);
                sizeNode.metadata = {};
                sizeNode.metadata.min = 0.0f;
                sizeNode.readOnly = !resizable;
                PropertyValueCommit sizeCommit;
                if (resizable)
                {
                    sizeCommit = [this, applyArrayMutation, id, sizeNode](meta::Variant value, uint64_t)
                    {
                        const auto requested = value.GetValue<int32_t>();
                        if (requested < 0)
                            return;
                        applyArrayMutation(id, sizeNode, [requested](const SerializedProperty& array)
                        {
                            return array.SetArraySize(static_cast<size_t>(requested));
                        });
                        if (m_arraySelection && m_arraySelection->arrayPath == id)
                            m_arraySelection.reset();
                    };
                }
                const auto sizeValue = static_cast<int32_t>((std::min)(
                    currentSize, static_cast<size_t>((std::numeric_limits<int32_t>::max)())));
                auto& sizeCaption = AddLabel(*content, "array-size-label/" + id, "Size", x + foldoutWidth + gap,
                    y, sizeLabelWidth, true);
                if (!resizable)
                    sizeCaption.AddClass("editor-property-label--read-only");
                auto sizeField = BuildInspectorValueField(sizeNode, meta::Variant(sizeValue), mixedSize,
                    std::move(sizeCommit));
                Place(*sizeField, x + foldoutWidth + gap + sizeLabelWidth, y,
                    sizeFieldWidth, rowHeight);
                content->AddChild(std::move(sizeField));
                AddButton(*content, "array-add/" + id, "+",
                    width - contentRight - addButtonWidth, y, addButtonWidth,
                    [applyArrayMutation, id, node]
                    {
                        applyArrayMutation(id, node, [](const SerializedProperty& array)
                        {
                            if (array.GetArraySize() >= static_cast<size_t>((std::numeric_limits<int32_t>::max)()))
                                return false;
                            return array.SetArraySize(array.GetArraySize() + 1u);
                        });
                    }, resizable);
            }
            else if (arrayElement && buildHeader)
            {
                const float foldoutWidth = (std::max)(0.0f, width - x - elementControlsWidth - contentRight);
                const auto arrayPath = arrayElement->arrayPath;
                const size_t elementIndex = arrayElement->index;
                const auto arrayCursor = m_serialized->FindProperty(arrayPath);
                const bool canDrag = canReorderArrayElements && arrayCursor &&
                    arrayCursor.IsEditable() && !arrayCursor.IsFixedBuffer();
                const auto commonSize = arrayCursor ? arrayCursor.GetMinArraySize() : 0u;
                const auto* arrayProjection = FindProjectedProperty(properties, arrayPath);
                const PropertyNode arrayNode = arrayProjection ? *arrayProjection : node;
                auto& header = AddFoldoutRow(*content, "group/" + id, node.displayName, open,
                    x, y, foldoutWidth, [this, arrayPath, elementIndex, id, open](UI::UIEvent& event)
                    {
                        if (m_suppressArrayClick)
                        {
                            m_suppressArrayClick = false;
                            return;
                        }
                        const bool additive = (event.modifiers &
                            static_cast<uint32_t>(UI::UIInputModifierControl | UI::UIInputModifierSuper)) != 0u;
                        const bool range = (event.modifiers & UI::UIInputModifierShift) != 0u;
                        if (additive || range)
                        {
                            SelectArrayElement(arrayPath, elementIndex, additive, range);
                            return;
                        }
                        SelectArrayElement(arrayPath, elementIndex, false, false);
                        if (open) m_collapsed.insert(id);
                        else m_collapsed.erase(id);
                    });
                if (IsArrayElementSelected(arrayPath, elementIndex))
                    header.AddClass("editor-array-element--selected");
                header.AddEventListener(UI::UIEventType::ContextMenu,
                    [this, applyArrayMutation, arrayPath, arrayNode, elementIndex, id, commonSize,
                        canReorder = canReorderArrayElements](UI::UIEvent& event)
                    {
                        if (!IsArrayElementSelected(arrayPath, elementIndex))
                            SelectArrayElement(arrayPath, elementIndex, false, false);
                        std::vector<size_t> indices;
                        if (m_arraySelection && m_arraySelection->arrayPath == arrayPath)
                            indices = m_arraySelection->indices;
                        if (std::find(indices.begin(), indices.end(), elementIndex) == indices.end())
                            indices.assign(1u, elementIndex);
                        const auto apply = [applyArrayMutation, arrayPath, arrayNode](
                            const std::function<bool(const SerializedProperty&)>& mutate)
                        {
                            applyArrayMutation(arrayPath, arrayNode,
                                [&mutate](const SerializedProperty& array) { return mutate(array); });
                        };
                        OpenArrayElementMenu(arrayPath, id, indices, elementIndex, commonSize,
                            canReorder, event.position, apply);
                        m_openPropertyMenuPath.clear();
                        event.StopPropagation();
                    });
                m_arrayRows.push_back({arrayPath, elementIndex,
                    m_scrollRegionTop + y - m_scrollOffsetY, rowHeight});
                if (canDrag)
                {
                    const auto move = [this, applyArrayMutation, arrayPath, arrayNode](
                        const std::vector<size_t>& sources, const size_t insert)
                    {
                        bool moved = false;
                        applyArrayMutation(arrayPath, arrayNode,
                            [&moved, &sources, insert](const SerializedProperty& array)
                            {
                                moved = MoveArrayElementBlock(array, sources, insert);
                                return moved;
                            });
                        if (moved)
                            UpdateArraySelectionAfterMove(arrayPath, sources, insert);
                    };
                    header.AddEventListener(UI::UIEventType::PointerDown,
                        [this, arrayPath, arrayNode, elementIndex, move](UI::UIEvent& event)
                        {
                            BeginArrayDrag(arrayPath, arrayNode, elementIndex, move, event.position.y);
                        });
                    header.AddEventListener(UI::UIEventType::PointerMove,
                        [this, arrayPath, elementIndex](UI::UIEvent& event)
                        {
                            if (!m_arrayDrag || m_arrayDrag->arrayPath != arrayPath ||
                                m_arrayDrag->sourceIndex != elementIndex)
                                return;
                            UpdateArrayDragPointer(event.position.y);
                        });
                    header.AddEventListener(UI::UIEventType::PointerUp, [this](UI::UIEvent&)
                    {
                        if (!m_arrayDrag)
                            return;
                        if (m_arrayDrag->dragging)
                        {
                            m_suppressArrayClick = true;
                            EndArrayDrag();
                        }
                        else
                        {
                            m_arrayDrag.reset();
                        }
                    });
                }
                drawArrayElementActions(node, *arrayElement, width - contentRight - elementControlsWidth);
            }
            else if (buildHeader)
            {
                AddFoldoutRow(*content, "group/" + id, node.displayName, open,
                    x, y, width - x - contentRight, [this, id, open]
                    {
                        if (open) m_collapsed.insert(id);
                        else m_collapsed.erase(id);
                    });
            }
            y += headerHeight + gap;
            if (open)
            {
                if (node.isComponent)
                    y += componentPadding - gap;
                if (!node.isComponent || !AppendComponentEditorBody(*content, node, depth, y, width))
                    for (const auto& child : node.children)
                        self(self, child, depth + 1);
                if (node.isComponent)
                    y += componentPadding;
            }
            return;
        }
        if (!cursor) return;
        const auto value = cursor.GetValue();
        const bool mixed = cursor.HasMultipleDifferentValues();
        const float fieldHeight = GetInspectorValueFieldHeight(node, value);
        const bool build = ShouldBuildRow(y, fieldHeight);
        const auto prefabRevert = FindPrefabRevertAction(node);
        const float prefabControlWidth = prefabRevert.has_value() ? 48.0f : 0.0f;
        // Preferences rows for settings targets show a visible per-field Reset when the value
        // differs from its declared default.
        const bool settingsFieldReset = node.target.kind == InspectorTargetKind::ProjectSettings &&
            node.modifiedFromDefault && node.defaultValue.IsValid() && cursor.IsEditable() &&
            !node.metadata.readOnly && !prefabRevert.has_value();
        const float settingsResetWidth = settingsFieldReset ? 48.0f : 0.0f;
        const float labelWidth = InspectorLabelWidth(width, x, elementControlsWidth + prefabControlWidth + settingsResetWidth);
        const auto displayName = node.displayName;
        const bool prefabOverride = node.prefabOverride != PrefabOverrideState::None;
        UI::Label* propertyLabel = nullptr;
        if (build)
        {
            propertyLabel = &AddLabel(*content, "label/" + id, displayName, x, y, labelWidth - gap, true);
            if (!m_search.empty())
            {
                const auto lower = [](std::string text) {
                    std::transform(text.begin(), text.end(), text.begin(),
                        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                    return text;
                };
                const std::string haystack = lower(displayName + " " + node.fieldName);
                if (haystack.find(lower(m_search)) != std::string::npos)
                    propertyLabel->AddClass("editor-search-highlight");
            }
            if (prefabOverride)
            {
                propertyLabel->AddClass("editor-property-label--prefab-override");
                AddPrefabOverrideMargin(*content, "prefab-margin/" + id, x - 4.0f, y, fieldHeight);
            }
        }
        PropertyValueCommit commit;
        if (cursor.IsEditable() && !node.readOnly && !node.metadata.readOnly)
            commit = makeCommit(node);
        if (build && !commit)
            propertyLabel->AddClass("editor-property-label--read-only");
        if (build)
        {
            std::unique_ptr<UI::UIElement> field;
            if (const auto registration = InspectorRegistry::Get().ResolvePropertyDrawer(node))
            {
                if (registration->build)
                    field = registration->build(node, value, mixed, commit);
                else if (registration->draw)
                    field = BuildImGuiPropertyDrawer(node, value, mixed, std::move(commit), *registration);
            }
            const auto referenceCommit = commit;
            if (!field) field = BuildValueField(node, value, mixed, std::move(commit));
            if (!node.metadata.tooltip.empty())
                field->SetTooltip(node.metadata.tooltip);
            Place(*field, x + labelWidth, y,
                width - x - labelWidth - contentRight - elementControlsWidth - prefabControlWidth - settingsResetWidth, fieldHeight);
            BindPropertyActions(*propertyLabel, *field, node, cursor, value, referenceCommit);
            content->AddChild(std::move(field));
            if (node.kind == InspectorPropertyKind::ObjectReference && referenceCommit)
            {
                const float fieldX = x + labelWidth;
                const float fieldWidth = width - x - labelWidth - contentRight - elementControlsWidth - prefabControlWidth - settingsResetWidth;
                m_externalAssetDropZones.push_back(
                    { { fieldX, m_scrollRegionTop + y - m_scrollOffsetY, fieldWidth, fieldHeight },
                        node, value, referenceCommit });
                if (m_externalAssetHoverPath == node.path.ToString())
                    AddObjectDropHighlight(*content, "property-reference-drop/" + node.path.ToString(),
                        fieldX, y, fieldWidth, fieldHeight);
            }
            if (settingsFieldReset && commit)
            {
                AddButton(*content, "settings-field-reset/" + id, "Reset",
                    width - contentRight - elementControlsWidth - prefabControlWidth - settingsResetWidth, y, settingsResetWidth,
                    [commit, defaultValue = node.defaultValue]
                    {
                        commit(defaultValue, ~0ull);
                    }, true);
            }
            if (prefabRevert)
            {
                const auto target = node;
                AddButton(*content, "prefab-property-revert/" + id, prefabRevert->label,
                    width - contentRight - elementControlsWidth - prefabControlWidth, y, prefabControlWidth,
                    [this, target]
                    {
                        std::string error;
                        if (!ExecutePrefabInspectorAction(target, PrefabInspectorActionKind::Revert, error))
                            m_error = std::move(error);
                        else
                        {
                            m_error.clear();
                            if (m_serialized)
                                m_serialized->Update();
                        }
                    }, prefabRevert->enabled);
            }
            if (arrayElement)
                drawArrayElementActions(node, *arrayElement, width - contentRight - elementControlsWidth);
        }
        y += fieldHeight + gap;
    };
    const bool flattenSyntheticRoot = hasSyntheticTitle && properties.size() == 1u &&
        !properties.front().isComponent && !properties.front().children.empty();
    if (flattenSyntheticRoot)
    {
        for (const auto& child : properties.front().children)
            append(append, child, 0);
    }
    else
    {
        for (const auto& property : properties)
            append(append, property, 0);
    }
    if (properties.empty())
    {
        AddPanelMessage(*content, "no-matching-properties", "No matching properties", contentLeft, y, width - contentLeft - contentRight);
        y += rowHeight + gap;
    }
    if (m_arrayDrag && m_arrayDrag->dragging && !m_arrayDrag->rows.empty())
    {
        const size_t insert = ArrayDragInsertIndex();
        const float panelY = [&]
        {
            for (const auto& row : m_arrayDrag->rows)
            {
                if (row.index >= insert)
                    return row.panelTop - 1.0f;
            }
            return m_arrayDrag->rows.back().panelTop + m_arrayDrag->rows.back().height;
        }();
        const float contentY = panelY - m_scrollRegionTop + m_scrollOffsetY;
        auto indicator = std::make_unique<UI::UIElement>(
            UI::UIElementType::Panel, "array-drop-indicator");
        indicator->AddClass("editor-array-drop-indicator");
        indicator->SetInteractive(false);
        Place(*indicator, contentLeft, contentY, width - contentLeft - contentRight, 2.0f);
        content->AddChild(std::move(indicator));
    }
    if (m_componentDrag && m_componentDrag->dragging && !m_componentDrag->rows.empty())
    {
        const size_t insert = ComponentDragInsertIndex();
        const float panelY = insert < m_componentDrag->rows.size()
            ? m_componentDrag->rows[insert].panelTop - 1.0f
            : m_componentDrag->rows.back().panelTop + m_componentDrag->rows.back().height;
        const float contentY = panelY - m_scrollRegionTop + m_scrollOffsetY;
        auto indicator = std::make_unique<UI::UIElement>(
            UI::UIElementType::Panel, "component-drop-indicator");
        indicator->AddClass("editor-component-drop-indicator");
        indicator->SetInteractive(false);
        Place(*indicator, componentRowLeft, contentY,
            width - componentRowLeft - contentRight, 2.0f);
        content->AddChild(std::move(indicator));
    }
    constexpr float addComponentHeight = 30.0f;
    const float addComponentY = y + 9.0f;
    if (showAddComponent)
    {
        auto separator = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "add-component-separator");
        separator->AddClass("editor-menu-separator");
        Place(*separator, 0.0f, y, width, 1.0f);
        content->AddChild(std::move(separator));
        const float buttonWidth = std::clamp(width - 2.0f * headerLeft, 0.0f, 160.0f);
        const auto target = *m_targets.Primary();
        AddButton(*content, "add-component", "Add Component", (width - buttonWidth) * 0.5f, addComponentY, buttonWidth, [this, target]
                  {
                auto* object = dynamic_cast<Engine::GameObject*>(NativeReflectionAdapter::ResolveObject(target));
                m_componentPicker.OpenForGameObject(object); },
                  true,
                  addComponentHeight);
        y += 45.0f;
    }
    content->SetContentExtent({width, y + (showAddComponent ? 0.0f : rowHeight)});
    content->SetScrollChangedCallback([this](const Maths::Vector2 offset)
                                      { m_scrollOffsetY = offset.y; });
    content->SetOffset({0.0f, m_scrollOffsetY});
    root->AddChild(std::move(content));
    if (!m_openPropertyMenuPath.empty())
    {
        if (!m_propertyMenu.IsOpen())
            m_propertyMenu.ShowAt(m_propertyMenuAnchor, {0.0f, 0.0f, width, height});
        const auto identity = "property-menu/" + m_openPropertyMenuPath;
        auto element = std::make_unique<UI::GenericMenuElement>(m_propertyMenu, identity);
        Place(*element, 0.0f, 0.0f, width, height);
        element->Tick();
        RequestContentFocus(UI::IdentityScope::CombineName(identity));
        element->SetClosedHandler([this]
                                  {
            m_openPropertyMenuPath.clear();
            m_propertyMenu.Clear(); });
        root->AddChild(std::move(element));
    }
    if (openComponentMenu)
        root->AddChild(std::move(openComponentMenu));
    if (openPrefabOverridesMenu)
        root->AddChild(std::move(openPrefabOverridesMenu));
    if (m_numericDrag)
    {
        // The label that started the scrub is rebuilt every frame, so the drag is owned by the
        // panel: a transparent top layer receives moves and the release until the gesture ends.
        auto layer = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "numeric-drag-layer");
        layer->SetInteractive(true);
        layer->SetFocusable(false);
        layer->AddClass("inspector-numeric-scrub");
        layer->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
        Place(*layer, 0.0f, 0.0f, width, height);
        layer->AddEventListener(UI::UIEventType::PointerMove, [this](UI::UIEvent& event)
        {
            if (!m_numericDrag)
                return;
            const float delta = event.position.x - m_numericDrag->lastX;
            m_numericDrag->lastX = event.position.x;
            const bool fine = (event.modifiers & UI::UIInputModifierShift) != 0u;
            const auto edit = m_numericDrag->field.Drag(delta, fine);
            if (edit.changed)
            {
                m_numericDrag->commit(NumericPropertyValue::WriteNumeric(edit.value), ~0ull);
            }
            event.StopPropagation();
        });
        const auto endDrag = [this](UI::UIEvent& event)
        {
            if (!m_numericDrag)
                return;
            (void)m_numericDrag->field.EndDrag();
            m_numericDrag.reset();
            event.StopPropagation();
        };
        layer->AddEventListener(UI::UIEventType::PointerUp, endDrag);
        layer->AddEventListener(UI::UIEventType::PointerCancel, endDrag);
        // A press on the layer means the previous gesture never saw its release (for example the
        // pointer left the window); end it instead of leaving the inspector blocked.
        layer->AddEventListener(UI::UIEventType::PointerDown, endDrag);
        root->AddChild(std::move(layer));
    }
    if (m_arrayDrag && m_arrayDrag->dragging)
    {
        // Array reordering follows the pointer after the header press crosses its drag threshold;
        // the same full-panel layer pattern keeps the gesture alive across per-frame rebuilds.
        auto layer = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "array-drag-layer");
        layer->SetInteractive(true);
        layer->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
        Place(*layer, 0.0f, 0.0f, width, height);
        layer->AddEventListener(UI::UIEventType::PointerMove, [this](UI::UIEvent& event)
        {
            UpdateArrayDragPointer(event.position.y);
            event.StopPropagation();
        });
        const auto endDrag = [this](UI::UIEvent& event)
        {
            EndArrayDrag();
            event.StopPropagation();
        };
        layer->AddEventListener(UI::UIEventType::PointerUp, endDrag);
        layer->AddEventListener(UI::UIEventType::PointerCancel, endDrag);
        layer->AddEventListener(UI::UIEventType::PointerDown, endDrag);
        root->AddChild(std::move(layer));
    }
    if (m_componentDrag && m_componentDrag->dragging)
    {
        // Component reordering uses the same retained layer as array reordering.
        auto layer = std::make_unique<UI::UIElement>(
            UI::UIElementType::Panel, "component-drag-layer");
        layer->SetInteractive(true);
        layer->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
        Place(*layer, 0.0f, 0.0f, width, height);
        layer->AddEventListener(UI::UIEventType::PointerMove, [this](UI::UIEvent& event)
        {
            UpdateComponentDragPointer(event.position.y);
            event.StopPropagation();
        });
        const auto endDrag = [this](UI::UIEvent& event)
        {
            EndComponentDrag();
            event.StopPropagation();
        };
        layer->AddEventListener(UI::UIEventType::PointerUp, endDrag);
        layer->AddEventListener(UI::UIEventType::PointerCancel, endDrag);
        layer->AddEventListener(UI::UIEventType::PointerDown, endDrag);
        root->AddChild(std::move(layer));
    }
    AppendArrayElementMenu(*root, width, height);
    AppendGradientPicker(*root, width, height);
    AppendColorPicker(*root, width, height);
    AppendObjectPicker(*root, width, height);
    if (staticPopupNode)
        AppendStaticPopup(*root, *staticPopupNode, width, height);
    if (componentPickerOpen)
    {
        // Add Component opens as a floating window near the button. Keeping the inspector visible
        // behind the picker is what makes the control feel like a window rather than a mode
        // switch, so the picker is layered over the built content.
        auto layer = std::make_unique<UI::UIElement>(
            UI::UIElementType::Panel, "component-picker-layer");
        layer->SetInteractive(false);
        Place(*layer, 0.0f, 0.0f, width, height);

        auto backdrop = std::make_unique<UI::UIElement>(
            UI::UIElementType::Panel, "component-picker-backdrop");
        backdrop->SetInteractive(true);
        backdrop->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
        Place(*backdrop, 0.0f, 0.0f, width, height);
        backdrop->AddEventListener(UI::UIEventType::PointerDown, [this](UI::UIEvent& event)
        {
            m_componentPicker.ClosePopup();
            event.StopPropagation();
        });
        layer->AddChild(std::move(backdrop));

        const float popupWidth = (std::min)((std::max)(0.0f, width - 8.0f), std::clamp(width * 0.85f, 240.0f, 360.0f));
        const float popupHeight = std::clamp(height - 8.0f, 0.0f, 380.0f);
        const float popupX = (width - popupWidth) * 0.5f;
        const float buttonTop = m_scrollRegionTop + addComponentY - m_scrollOffsetY;
        const float below = buttonTop + addComponentHeight + gap;
        const float popupY = std::clamp(below + popupHeight <= height - 4.0f ? below : buttonTop - popupHeight - gap,
                                        4.0f,
                                        (std::max)(4.0f, height - popupHeight - 4.0f));
        auto popup = std::make_unique<UI::UIElement>(
            UI::UIElementType::Panel, "component-picker-window");
        popup->SetInteractive(true);
        popup->AddClass("editor-menu-popup");
        Place(*popup, popupX, popupY, popupWidth, popupHeight);
        if (auto picker = m_componentPicker.BuildContent(popupWidth, popupHeight))
        {
            const auto refresh = [this](UI::UIEvent&)
            { MarkContentDirty(); };
            if (auto* query = picker->FindByName("component-query"))
                query->AddEventListener(UI::UIEventType::ValueChanged, refresh);
            picker->AddEventListener(UI::UIEventType::Click, refresh, true);
            popup->AddChild(std::move(picker));
        }
        layer->AddChild(std::move(popup));
        root->AddChild(std::move(layer));
    }
    return root;
}

DragVisualMode Inspector::HandleExternalAssetDrag(const EditorAssetDragPayload* payload,
                                                  const Maths::Vector2 localPosition, const bool delivered)
{
    if (payload == nullptr)
    {
        m_externalAssetHoverPath.clear();
        return DragVisualMode::None;
    }

    const ExternalAssetDropZone* hovered = nullptr;
    for (const auto& zone : m_externalAssetDropZones)
    {
        if (localPosition.x >= zone.rect.x && localPosition.x < zone.rect.x + zone.rect.width && localPosition.y >= zone.rect.y && localPosition.y < zone.rect.y + zone.rect.height)
        {
            hovered = &zone;
            break;
        }
    }

    const std::string path = hovered != nullptr ? hovered->node.path.ToString() : std::string{};
    m_externalAssetHoverPath = path;
    if (!delivered || hovered == nullptr)
        return hovered != nullptr ? DragVisualMode::Copy : DragVisualMode::None;

    auto value = hovered->value;
    if (!AssignInspectorAssetReference(value, hovered->node.valueType, *payload))
        return DragVisualMode::Rejected;
    hovered->commit(std::move(value), ~0ull);
    m_externalAssetHoverPath.clear();
    return DragVisualMode::Copy;
}

DragVisualMode Inspector::HandleExternalSceneObjectDrag(const std::vector<InspectorTargetHandle>* targets,
                                                        const Maths::Vector2 localPosition, const bool delivered)
{
    if (targets == nullptr || targets->empty())
    {
        m_externalAssetHoverPath.clear();
        return DragVisualMode::None;
    }

    const ExternalAssetDropZone* hovered = nullptr;
    for (const auto& zone : m_externalAssetDropZones)
    {
        if (localPosition.x >= zone.rect.x && localPosition.x < zone.rect.x + zone.rect.width && localPosition.y >= zone.rect.y && localPosition.y < zone.rect.y + zone.rect.height)
        {
            hovered = &zone;
            break;
        }
    }

    const std::string path = hovered != nullptr ? hovered->node.path.ToString() : std::string{};
    m_externalAssetHoverPath = path;
    if (!delivered || hovered == nullptr)
        return hovered != nullptr ? DragVisualMode::Move : DragVisualMode::None;

    const auto type = hovered->node.valueType.IsValid() ? hovered->node.valueType : hovered->value.GetType();
    if (!IsSupportedInspectorObjectReferenceType(type) || !IsInspectorSceneObjectReferenceType(type))
        return DragVisualMode::Rejected;

    auto value = hovered->value;
    bool assigned = false;
    for (const auto& target : *targets)
    {
        auto* object = NativeReflectionAdapter::ResolveObject(target);
        if (auto* gameObject = dynamic_cast<Engine::GameObject*>(object))
            assigned = AssignInspectorSceneReference(value, type, gameObject);
        else if (auto* component = dynamic_cast<Engine::Component*>(object))
            assigned = AssignInspectorSceneReference(value, type, component->gameobject(), component);
        if (assigned)
            break;
    }
    if (!assigned)
        return DragVisualMode::Rejected;
    hovered->commit(std::move(value), ~0ull);
    m_externalAssetHoverPath.clear();
    return DragVisualMode::Move;
}
} // namespace NLS::Editor
