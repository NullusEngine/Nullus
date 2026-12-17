#include "Inspector/InspectorValueField.h"

#include "Assets/AssetBrowserPresentation.h"
#include "Inspector/EditorSelectionService.h"
#include "Inspector/NativeReflectionAdapter.h"
#include "Inspector/ObjectReferenceSupport.h"
#include "Inspector/PropertyTypeTraits.h"

#include <Components/Component.h>
#include <Base/Time/Hash128.h>
#include <Base/Guid.h>
#include <GameObject.h>
#include <LayerMask.h>
#include <Math/Bounds.h>
#include <Math/BoundsInt.h>
#include <Math/Matrix4.h>
#include <Math/Rect.h>
#include <Math/RectInt.h>
#include <Rendering/Geometry/BoundingSphere.h>
#include <Serialize/ObjectGraphDocument.h>
#include <Serialize/SerializedSpecialTypes.h>
#include <Serialize/SerializedEditorTypes.h>
#include <Math/Color.h>
#include <Math/Quaternion.h>
#include <Math/Vector2.h>
#include <Math/Vector3.h>
#include <Math/Vector2Int.h>
#include <Math/Vector3Int.h>
#include <Math/Vector4.h>
#include <Reflection/Enum.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/ColorField.h>
#include <UI/Controls/CurveControl.h>
#include <UI/Controls/CurveField.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/EditorFields.h>
#include <UI/Controls/EnumField.h>
#include <UI/Controls/GradientControl.h>
#include <UI/Controls/GradientField.h>
#include <UI/Controls/IdFields.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/PropertyField.h>
#include <UI/Controls/NumericExpression.h>
#include <UI/Controls/NumericField.h>
#include <UI/Controls/NumericFields.h>
#include <UI/Controls/TagLayerFields.h>
#include <UI/Controls/ValueFields.h>
#include <UI/Controls/Slider.h>
#include <UI/Controls/SelectionControls.h>
#include <UI/Controls/TextField.h>
#include <UI/Controls/Toggle.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/ValueFields.h>
#include <UI/Core/DisabledScope.h>

#include <Json/json.hpp>

#include "Settings/TagLayerSettings.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace NLS::Editor
{
namespace
{
void PlaceAnchored(UI::UIElement& element, float anchorLeft, float anchorRight,
    float leftPadding, float rightPadding);

std::string EnumLabel(const std::string_view key)
{
    auto label = FormatInspectorDisplayName(key);
    if (std::ranges::any_of(label, [](unsigned char c)
                            { return std::islower(c) != 0; }))
        return label;
    for (size_t start = 0; start < label.size();)
    {
        const size_t end = (std::min)(label.find(' ', start), label.size());
        if (end - start > 3u)
            for (size_t i = start + 1u; i < end; ++i)
                label[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(label[i])));
        start = end + 1u;
    }
    return label;
}

std::unique_ptr<UI::UIElement> Display(std::string id, std::string text)
{
    auto field = std::make_unique<UI::PropertyField>(std::move(id));
    field->SetValueText(std::move(text));
    field->SetReadOnly(true);
    return field;
}

bool SupportsDelayedCommit(const InspectorPropertyKind kind)
{
    static constexpr std::array supportedKinds{
        InspectorPropertyKind::String,
        InspectorPropertyKind::SignedInteger8,
        InspectorPropertyKind::UnsignedInteger8,
        InspectorPropertyKind::SignedInteger16,
        InspectorPropertyKind::UnsignedInteger16,
        InspectorPropertyKind::SignedInteger32,
        InspectorPropertyKind::UnsignedInteger32,
        InspectorPropertyKind::SignedInteger64,
        InspectorPropertyKind::UnsignedInteger64,
        InspectorPropertyKind::Float,
        InspectorPropertyKind::Double
    };
    return std::find(supportedKinds.begin(), supportedKinds.end(), kind) != supportedKinds.end();
}

std::unique_ptr<UI::UIElement> EditablePropertyField(const std::string& id, UI::UIPropertyKind kind,
    const std::string& text, bool mixed, bool multiline, std::function<void(std::string_view)> commit,
    const UI::ETextFieldCommitMode commitMode = UI::ETextFieldCommitMode::SingleLine)
{
    auto row = std::make_unique<UI::PropertyField>(id);
    row->SetKind(kind);
    row->SetMixed(mixed);
    row->SetValueText(mixed ? std::string{} : text);
    auto editor = std::make_unique<UI::TextField>(id + "/editor");
    UI::TextFieldOptions options;
    options.commitMode = multiline ? UI::ETextFieldCommitMode::MultiLine : commitMode;
    if (mixed) options.placeholder = "Mixed";
    editor->Synchronize(mixed ? std::string{} : text, options);
    editor->AddClass("ui-text-field");
    editor->AddEventListener(UI::UIEventType::ValueChanged,
        [commit = std::move(commit)](UI::UIEvent& event) {
            commit(static_cast<const UI::TextField&>(*event.target).GetEditBuffer());
        });
    row->SetValueEditor(std::move(editor));
    return row;
}

template<class Number>
Number ClampEndpoint(float value)
{
    const auto extended = static_cast<long double>(value);
    if (extended <= (std::numeric_limits<Number>::lowest)()) return (std::numeric_limits<Number>::lowest)();
    if (extended >= (std::numeric_limits<Number>::max)()) return (std::numeric_limits<Number>::max)();
    return static_cast<Number>(value);
}

template<class Value>
struct IdentifierEditorFactory
{
    static std::unique_ptr<UI::TextField> Create(const std::string& id)
    {
        return std::make_unique<UI::TextField>(id);
    }
};

template<>
struct IdentifierEditorFactory<NLS::Hash128>
{
    static std::unique_ptr<UI::TextField> Create(const std::string& id)
    {
        return std::make_unique<UI::Hash128Field>(id);
    }
};

template<>
struct IdentifierEditorFactory<NLS::Guid>
{
    static std::unique_ptr<UI::TextField> Create(const std::string& id)
    {
        return std::make_unique<UI::GUIDField>(id);
    }
};

template<>
struct IdentifierEditorFactory<Engine::EntityId>
{
    static std::unique_ptr<UI::TextField> Create(const std::string& id)
    {
        return std::make_unique<UI::EntityIdField>(id);
    }
};

template<class Number>
std::optional<std::pair<std::optional<Number>, std::optional<Number>>> NumericEndpoints(
    const EditorPropertyMetadata& metadata)
{
    const auto minimum = metadata.rangeMin ? metadata.rangeMin : metadata.min;
    const auto maximum = metadata.rangeMax ? metadata.rangeMax : metadata.max;
    Number lower = minimum ? ClampEndpoint<Number>(*minimum) : (std::numeric_limits<Number>::lowest)();
    Number upper = maximum ? ClampEndpoint<Number>(*maximum) : (std::numeric_limits<Number>::max)();
    std::string error;
    if (metadata.numericMinimum && !UI::EvaluateExpressionAs(*metadata.numericMinimum, lower, error))
        return std::nullopt;
    if (metadata.numericMaximum && !UI::EvaluateExpressionAs(*metadata.numericMaximum, upper, error))
        return std::nullopt;
    if (lower > upper)
        return std::nullopt;
    return std::pair<std::optional<Number>, std::optional<Number>>{ lower, upper };
}

template<class Number>
std::optional<Number> EvaluateNumber(std::string_view expression, const EditorPropertyMetadata& metadata)
{
    Number value{};
    std::string error;
    if (!UI::EvaluateExpressionAs(expression, value, error)) return std::nullopt;
    const auto endpoints = NumericEndpoints<Number>(metadata);
    if (!endpoints)
        return std::nullopt;
    if constexpr (std::is_floating_point_v<Number>) if (!std::isfinite(value)) return std::nullopt;
    return std::clamp(value, endpoints->first.value_or((std::numeric_limits<Number>::lowest)()),
        endpoints->second.value_or((std::numeric_limits<Number>::max)()));
}

template<class Number>
inline constexpr bool IsLeafNumberType = std::is_same_v<Number, float> || std::is_same_v<Number, int32_t> ||
    std::is_same_v<Number, double> || std::is_same_v<Number, int64_t> || std::is_same_v<Number, uint32_t> ||
    std::is_same_v<Number, uint64_t>;

template<class Number>
std::unique_ptr<UI::UIElement> MakeLeafNumberEditor(const std::string& id, const Number rawValue,
    const bool mixed, const EditorPropertyMetadata& metadata, PropertyValueCommit commit)
{
    const auto endpoints = NumericEndpoints<Number>(metadata);
    const auto applyEndpoints = [&](auto& options)
    {
        if (endpoints)
        {
            options.minimum = endpoints->first;
            options.maximum = endpoints->second;
        }
        options.mixed = mixed;
        options.delayed = metadata.delayed;
        options.control.disabled = !commit;
        options.control.readOnly = !commit;
    };
    if constexpr (std::is_same_v<Number, float>)
    {
        auto editor = std::make_unique<UI::FloatField>(id);
        UI::FloatFieldOptions options;
        options.value = rawValue;
        applyEndpoints(options);
        editor->Synchronize(options);
        editor->OnValueChanged = [commit](const float value)
        {
            if (commit)
                commit(meta::Variant(value), ~0ull);
        };
        return editor;
    }
    else if constexpr (std::is_same_v<Number, int32_t>)
    {
        auto editor = std::make_unique<UI::IntegerField>(id);
        UI::IntegerFieldOptions options;
        options.value = rawValue;
        applyEndpoints(options);
        editor->Synchronize(options);
        editor->OnValueChanged = [commit](const int32_t value)
        {
            if (commit)
                commit(meta::Variant(value), ~0ull);
        };
        return editor;
    }
    else if constexpr (std::is_same_v<Number, double>)
    {
        auto editor = std::make_unique<UI::DoubleField>(id);
        UI::DoubleFieldOptions options;
        options.value = rawValue;
        applyEndpoints(options);
        editor->Synchronize(options);
        editor->OnValueChanged = [commit](const double value)
        {
            if (commit)
                commit(meta::Variant(value), ~0ull);
        };
        return editor;
    }
    else if constexpr (std::is_same_v<Number, int64_t>)
    {
        auto editor = std::make_unique<UI::LongField>(id);
        UI::LongFieldOptions options;
        options.value = rawValue;
        applyEndpoints(options);
        editor->Synchronize(options);
        editor->OnValueChanged = [commit](const int64_t value)
        {
            if (commit)
                commit(meta::Variant(value), ~0ull);
        };
        return editor;
    }
    else if constexpr (std::is_same_v<Number, uint32_t>)
    {
        auto editor = std::make_unique<UI::UnsignedIntegerField>(id);
        UI::UnsignedIntegerFieldOptions options;
        options.value = rawValue;
        applyEndpoints(options);
        editor->Synchronize(options);
        editor->OnValueChanged = [commit](const uint32_t value)
        {
            if (commit)
                commit(meta::Variant(value), ~0ull);
        };
        return editor;
    }
    else
    {
        auto editor = std::make_unique<UI::UnsignedLongField>(id);
        UI::UnsignedLongFieldOptions options;
        options.value = rawValue;
        applyEndpoints(options);
        editor->Synchronize(options);
        editor->OnValueChanged = [commit](const uint64_t value)
        {
            if (commit)
                commit(meta::Variant(value), ~0ull);
        };
        return editor;
    }
}

template<class Number>
std::unique_ptr<UI::UIElement> NumberField(const PropertyNode& property, const meta::Variant& value,
    const bool mixed, PropertyValueCommit commit)
{
    const auto& metadata = property.metadata;
    const auto id = property.path.ToString();
    const auto kind = std::is_integral_v<Number> ? UI::UIPropertyKind::Int : UI::UIPropertyKind::Float;
    const auto text = UI::NumericField::FormatValue(value.GetValue<Number>());
    const auto mode = metadata.delayed ? UI::ETextFieldCommitMode::SingleLine : UI::ETextFieldCommitMode::Continuous;
    const auto apply = [metadata, commit](const std::string_view expression)
    {
        if (!commit)
            return;
        if (const auto number = EvaluateNumber<Number>(expression, metadata))
            commit(meta::Variant(*number), ~0ull);
    };
    const bool useLeaf = IsLeafNumberType<Number> && NumericEndpoints<Number>(metadata).has_value();
    const auto makeNumericRow = [&](const std::string& rowId) -> std::unique_ptr<UI::UIElement>
    {
        if (!useLeaf)
            return EditablePropertyField(rowId, kind, text, mixed, false, apply, mode);
        auto row = std::make_unique<UI::PropertyField>(rowId);
        row->SetKind(kind);
        row->SetMixed(mixed);
        row->SetValueText(mixed ? std::string{} : text);
        row->SetValueEditor(MakeLeafNumberEditor<Number>(rowId + "/editor",
            value.GetValue<Number>(), mixed, metadata, commit));
        return row;
    };

    if (metadata.rangeMin && metadata.rangeMax && *metadata.rangeMax >= *metadata.rangeMin)
    {
        UI::SliderOptions options;
        options.range.minimum = *metadata.rangeMin;
        options.range.maximum = *metadata.rangeMax;
        options.range.step = metadata.step.value_or(std::is_integral_v<Number> ? 1.0 : 0.0);
        options.value = static_cast<double>(value.GetValue<Number>());
        auto group = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id);
        auto slider = std::make_unique<UI::Slider>(id + "/slider");
        slider->Synchronize(options);
        slider->SetEnabled(static_cast<bool>(commit));
        slider->AddEventListener(UI::UIEventType::ValueChanged,
            [metadata, commit](UI::UIEvent& event)
            {
                if (!commit)
                    return;
                const auto sliderValue = static_cast<const UI::Slider&>(*event.target).GetValue();
                if (const auto number = EvaluateNumber<Number>(UI::NumericField::FormatValue(sliderValue), metadata))
                    commit(meta::Variant(*number), ~0ull);
            });
        // A slider row splits into the slider, a 5px spacing and a 50px number field, so the
        // slider stops 55px short.
        PlaceAnchored(*slider, 0.0f, 1.0f, 0.0f, -55.0f);
        group->AddChild(std::move(slider));

        auto numeric = makeNumericRow(id + "/numeric");
        UI::UILayoutParams numberLayout;
        numberLayout.mode = UI::UILayoutMode::Absolute;
        numberLayout.anchorMax.y = 1.0f;
        numberLayout.positionEdgeMask = 1u << 2u;
        numberLayout.size.x = 50.0f;
        numeric->SetLayout(numberLayout);
        group->AddChild(std::move(numeric));
        return group;
    }

    return makeNumericRow(id);
}

template<class Field, class Options, class Vector, class Number>
std::unique_ptr<UI::UIElement> MakeVectorElementField(const PropertyNode& property, const meta::Variant& value,
    const bool mixed, PropertyValueCommit commit)
{
    const auto snapshot = value.GetValue<Vector>();
    const auto id = property.path.ToString();
    auto field = std::make_unique<Field>(id);
    Options options;
    options.value = snapshot;
    options.mixed = mixed;
    if (const auto endpoints = NumericEndpoints<Number>(property.metadata))
    {
        options.minimum = endpoints->first;
        options.maximum = endpoints->second;
    }
    options.control.disabled = !commit;
    options.control.readOnly = !commit;
    field->Synchronize(options);
    field->OnValueChanged = [commit](const Vector& next, const int32_t component)
    {
        if (commit)
            commit(meta::Variant(next), 1ull << static_cast<uint32_t>(component));
    };
    return field;
}

std::unique_ptr<UI::UIElement> Vector2ElementField(const PropertyNode& property, const meta::Variant& value,
    const bool mixed, PropertyValueCommit commit)
{
    return MakeVectorElementField<UI::Vector2Field, UI::Vector2FieldOptions, Maths::Vector2, float>(
        property, value, mixed, std::move(commit));
}

std::unique_ptr<UI::UIElement> Vector3ElementField(const PropertyNode& property, const meta::Variant& value,
    const bool mixed, PropertyValueCommit commit)
{
    return MakeVectorElementField<UI::Vector3Field, UI::Vector3FieldOptions, Maths::Vector3, float>(
        property, value, mixed, std::move(commit));
}

std::unique_ptr<UI::UIElement> Vector4ElementField(const PropertyNode& property, const meta::Variant& value,
    const bool mixed, PropertyValueCommit commit)
{
    return MakeVectorElementField<UI::Vector4Field, UI::Vector4FieldOptions, Maths::Vector4, float>(
        property, value, mixed, std::move(commit));
}

std::unique_ptr<UI::UIElement> Vector2IntElementField(const PropertyNode& property, const meta::Variant& value,
    const bool mixed, PropertyValueCommit commit)
{
    return MakeVectorElementField<UI::Vector2IntField, UI::Vector2IntFieldOptions, Maths::Vector2Int, int32_t>(
        property, value, mixed, std::move(commit));
}

std::unique_ptr<UI::UIElement> Vector3IntElementField(const PropertyNode& property, const meta::Variant& value,
    const bool mixed, PropertyValueCommit commit)
{
    return MakeVectorElementField<UI::Vector3IntField, UI::Vector3IntFieldOptions, Maths::Vector3Int, int32_t>(
        property, value, mixed, std::move(commit));
}

std::unique_ptr<UI::UIElement> RectElementField(const PropertyNode& property, const meta::Variant& value,
    const bool mixed, PropertyValueCommit commit)
{
    return MakeVectorElementField<UI::RectField, UI::RectFieldOptions, Maths::Rect, float>(
        property, value, mixed, std::move(commit));
}

std::unique_ptr<UI::UIElement> RectIntElementField(const PropertyNode& property, const meta::Variant& value,
    const bool mixed, PropertyValueCommit commit)
{
    return MakeVectorElementField<UI::RectIntField, UI::RectIntFieldOptions, Maths::RectInt, int32_t>(
        property, value, mixed, std::move(commit));
}

void AddColorSample(UI::UIElement& button, const std::string& id, Maths::Color color, bool showAlpha)
{
    const float alpha = std::clamp(color.a, 0.0f, 1.0f);
    color.a = 1.0f;
    auto sample = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id + "/sample");
    sample->SetInteractive(false);
    sample->SetBackgroundColor(color);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.anchorMax = {1.0f, 1.0f};
    layout.offsetMin = {1.0f, 1.0f};
    layout.offsetMax = {-1.0f, showAlpha ? -4.0f : -1.0f};
    sample->SetLayout(layout);
    button.AddChild(std::move(sample));
    if (!showAlpha)
        return;
    auto bar = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id + "/alpha");
    bar->SetInteractive(false);
    bar->SetBackgroundColor({1, 1, 1, 1});
    layout.anchorMin = {0.0f, 1.0f};
    layout.anchorMax = {alpha, 1.0f};
    layout.offsetMin = {1.0f, -4.0f};
    layout.offsetMax = {-1.0f, -1.0f};
    layout.size.y = 3.0f;
    bar->SetLayout(layout);
    button.AddChild(std::move(bar));
}

std::unique_ptr<UI::UIElement> ColorField(const PropertyNode& property, const meta::Variant& value,
    const bool mixed, PropertyValueCommit commit, PropertyColorPickerOpen colorPickerOpen)
{
    const auto snapshot = value.GetValue<Maths::Color>();
    const auto id = property.path.ToString();
    auto group = std::make_unique<UI::ColorField>(id);
    UI::ColorFieldOptions options;
    options.color = snapshot;
    options.showAlpha = property.metadata.colorShowAlpha;
    options.hdr = property.metadata.colorHdr;
    options.mixed = mixed;
    options.pickerEnabled = static_cast<bool>(colorPickerOpen);
    options.accessibleName = property.displayName;
    options.control.disabled = !commit;
    group->Synchronize(options);
    group->OnColorChanged = [commit](const Maths::Color& next, const int32_t channel)
    {
        if (commit)
            commit(meta::Variant(next), 1ull << static_cast<uint32_t>(channel));
    };
    group->OnOpenPicker = [open = std::move(colorPickerOpen), id, snapshot, mixed,
        showAlpha = property.metadata.colorShowAlpha,
        hdr = property.metadata.colorHdr, commit](const Maths::Vector2& position)
    {
        if (open)
            open(id, position, meta::Variant(snapshot), mixed, showAlpha, hdr, commit);
    };
    return group;
}

std::unique_ptr<UI::UIElement> QuaternionField(const PropertyNode& property, const meta::Variant& value,
    const bool mixed, PropertyValueCommit commit)
{
    constexpr std::array axisNames{"X", "Y", "Z"};
    const auto snapshot = value.GetValue<Maths::Quaternion>();
    const auto euler = Maths::Quaternion::EulerAngles(snapshot);
    const std::array<float Maths::Vector3::*, 3> members{
        &Maths::Vector3::x, &Maths::Vector3::y, &Maths::Vector3::z};
    const auto id = property.path.ToString();
    auto group = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id);
    for (std::size_t component = 0; component < members.size(); ++component)
    {
        const auto member = members[component];
        const auto text = mixed ? std::string{} : UI::NumericField::FormatValue(euler.*member);
        auto field = std::make_unique<UI::PropertyField>(id + "/" + axisNames[component]);
        field->SetAxis(axisNames[component]);
        field->AddClass("inspector-axis");
        field->AddClass(std::string("inspector-axis-") + axisNames[component]);
        field->SetKind(UI::UIPropertyKind::Float);
        field->SetMixed(mixed);
        field->SetValueText(text);
        auto editor = std::make_unique<UI::TextField>(id + "/" + axisNames[component] + "/editor");
        UI::TextFieldOptions options;
        options.commitMode = UI::ETextFieldCommitMode::Continuous;
        options.textPadding = UI::kAxisCaptionWidth;
        if (mixed)
            options.placeholder = "Mixed";
        editor->Synchronize(text, options);
        editor->AddClass("ui-text-field");
        editor->AddEventListener(UI::UIEventType::ValueChanged,
            [metadata = property.metadata, commit, euler, member, component](UI::UIEvent& event)
            {
                const auto number = EvaluateNumber<float>(
                    static_cast<const UI::TextField&>(*event.target).GetEditBuffer(), metadata);
                if (!number)
                    return;
                auto nextEuler = euler;
                nextEuler.*member = *number;
                commit(meta::Variant(Maths::Quaternion(nextEuler)), 1ull << component);
            });
        field->SetValueEditor(std::move(editor));
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        const auto componentCount = static_cast<float>(members.size());
        layout.anchorMin = {static_cast<float>(component) / componentCount, 0.0f};
        layout.anchorMax = {static_cast<float>(component + 1u) / componentCount, 1.0f};
        layout.offsetMax = {component + 1u == members.size() ? 0.0f : -2.0f, 0.0f};
        field->SetLayout(layout);
        group->AddChild(std::move(field));
    }
    return group;
}

template<class Value, class Parser>
std::unique_ptr<UI::UIElement> IdentifierField(const PropertyNode& property, const bool mixed,
    const std::string& text, PropertyValueCommit commit, Parser parser)
{
    const auto id = property.path.ToString();
    auto row = std::make_unique<UI::PropertyField>(id);
    row->SetKind(UI::UIPropertyKind::String);
    row->SetMixed(mixed);
    row->SetValueText(mixed ? std::string{} : text);
    auto editor = IdentifierEditorFactory<Value>::Create(id + "/editor");
    UI::TextFieldOptions options;
    if (mixed)
        options.placeholder = "Mixed";
    editor->Synchronize(mixed ? std::string{} : text, options);
    editor->AddClass("ui-text-field");
    editor->AddEventListener(UI::UIEventType::ValueChanged,
        [commit = std::move(commit), parser = std::move(parser)](UI::UIEvent& event)
        {
            if (const auto parsed = parser(static_cast<const UI::TextField&>(*event.target).GetEditBuffer()))
                commit(meta::Variant(*parsed), ~0ull);
        });
    row->SetValueEditor(std::move(editor));
    return row;
}

std::unique_ptr<UI::UIElement> LoadableSceneIdField(const PropertyNode& property,
    const meta::Variant& value, const bool mixed, PropertyValueCommit commit)
{
    struct Choice
    {
        std::string label;
        Engine::LoadableSceneId value;
    };

    const auto snapshot = value.GetValue<Engine::LoadableSceneId>();
    std::vector<Choice> choices;
    UI::DropdownOptions options;
    options.visibleRowCount = 12;
    choices.push_back({mixed ? "Mixed" : (snapshot.IsValid() ? snapshot.ToString() : "None"), snapshot});

    const auto entries = GetObjectReferencePickerEntries();
    if (!mixed && snapshot.IsValid())
    {
        for (const auto& entry : entries)
        {
            const auto artifactType = GetEditorAssetDragPayloadArtifactType(entry.payload);
            if (artifactType != NLS::Core::ArtifactType::Scene &&
                artifactType != NLS::Core::ArtifactType::ECSScene)
                continue;
            if (GetEditorAssetDragPayloadAssetId(entry.payload).GetGuid() == snapshot.sceneGuid)
            {
                choices.front().label = entry.displayName;
                break;
            }
        }
    }
    options.items.push_back(choices.front().label);
    options.selected = 0;

    const bool currentIsNone = !mixed && !snapshot.IsValid();
    if (!currentIsNone)
    {
        Engine::LoadableSceneId cleared;
        choices.push_back({"None", cleared});
        options.items.emplace_back("None");
    }

    for (const auto& entry : entries)
    {
        const auto artifactType = GetEditorAssetDragPayloadArtifactType(entry.payload);
        if (artifactType != NLS::Core::ArtifactType::Scene &&
            artifactType != NLS::Core::ArtifactType::ECSScene)
            continue;
        const auto assetId = GetEditorAssetDragPayloadAssetId(entry.payload);
        if (!assetId.IsValid())
            continue;
        if (!mixed && snapshot.IsValid() && assetId.GetGuid() == snapshot.sceneGuid)
            continue;

        auto candidate = snapshot;
        candidate.sceneGuid = assetId.GetGuid();
        choices.push_back({entry.displayName, candidate});
        options.items.push_back(entry.displayName);
    }

    const auto id = property.path.ToString();
    auto group = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id);
    auto picker = std::make_unique<UI::LoadableSceneIdField>(id + "/scene-picker");
    UI::LoadableSceneIdFieldOptions fieldOptions;
    fieldOptions.items = options.items;
    fieldOptions.selectedIndex = options.selected;
    fieldOptions.mixed = mixed;
    fieldOptions.control.disabled = !commit;
    picker->Synchronize(fieldOptions);
    picker->SetEnabled(static_cast<bool>(commit));
    picker->OnSelectionChanged = [choices = std::move(choices), commit](const int32_t selected)
    {
        if (!commit)
            return;
        if (selected <= 0 || static_cast<size_t>(selected) >= choices.size())
            return;
        commit(meta::Variant(choices[static_cast<size_t>(selected)].value), ~0ull);
    };
    PlaceAnchored(*picker, 0.0f, 0.82f, 0.0f, -2.0f);
    group->AddChild(std::move(picker));

    auto clear = std::make_unique<UI::Button>(id + "/clear");
    clear->SetText("Clear");
    clear->SetEnabled(static_cast<bool>(commit) && (snapshot.IsValid() || mixed));
    clear->AddEventListener(UI::UIEventType::Click,
        [commit](UI::UIEvent&)
        {
            if (commit)
                commit(meta::Variant(Engine::LoadableSceneId{}), ~0ull);
        });
    PlaceAnchored(*clear, 0.84f, 1.0f, 0.0f, 0.0f);
    group->AddChild(std::move(clear));
    return group;
}

std::unique_ptr<UI::UIElement> LoadableObjectIdField(const PropertyNode& property,
    const meta::Variant& value, const bool mixed, PropertyValueCommit commit)
{
    struct Choice
    {
        std::string label;
        Engine::LoadableObjectId value;
    };

    const auto snapshot = value.GetValue<Engine::LoadableObjectId>();
    const auto entries = GetObjectReferencePickerEntries();
    const auto makeIdentifier = [](const EditorAssetDragPayload& payload)
    {
        Engine::LoadableObjectId result;
        const auto assetId = GetEditorAssetDragPayloadAssetId(payload);
        if (!assetId.IsValid())
            return result;
        result.guid = assetId.GetGuid();
        result.localIdentifierInFile = Engine::MakeLocalIdentifierInFile(
            result.guid, GetEditorAssetDragPayloadSubAssetKey(payload));
        return result;
    };

    std::vector<Choice> choices;
    UI::DropdownOptions options;
    options.visibleRowCount = 12;
    choices.push_back({mixed ? "Mixed" : (snapshot.IsValid() ? snapshot.ToString() : "None"), snapshot});

    if (!mixed && snapshot.IsValid())
    {
        for (const auto& entry : entries)
        {
            const auto artifactType = GetEditorAssetDragPayloadArtifactType(entry.payload);
            if (artifactType == NLS::Core::ArtifactType::Scene ||
                artifactType == NLS::Core::ArtifactType::ECSScene)
                continue;
            const auto candidate = makeIdentifier(entry.payload);
            if (candidate.IsValid() && candidate.guid == snapshot.guid &&
                candidate.localIdentifierInFile == snapshot.localIdentifierInFile)
            {
                choices.front().label = entry.displayName;
                break;
            }
        }
    }
    options.items.push_back(choices.front().label);
    options.selected = 0;

    if (mixed || snapshot.IsValid())
    {
        choices.push_back({"None", Engine::LoadableObjectId{}});
        options.items.emplace_back("None");
    }

    for (const auto& entry : entries)
    {
        const auto artifactType = GetEditorAssetDragPayloadArtifactType(entry.payload);
        if (artifactType == NLS::Core::ArtifactType::Scene ||
            artifactType == NLS::Core::ArtifactType::ECSScene)
            continue;
        auto candidate = makeIdentifier(entry.payload);
        if (!candidate.IsValid())
            continue;
        if (!mixed && snapshot.IsValid() && candidate.guid == snapshot.guid &&
            candidate.localIdentifierInFile == snapshot.localIdentifierInFile)
            continue;
        choices.push_back({entry.displayName, std::move(candidate)});
        options.items.push_back(entry.displayName);
    }

    const auto id = property.path.ToString();
    auto group = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id);
    auto picker = std::make_unique<UI::LoadableObjectIdField>(id + "/object-picker");
    UI::LoadableObjectIdFieldOptions fieldOptions;
    fieldOptions.items = options.items;
    fieldOptions.selectedIndex = options.selected;
    fieldOptions.mixed = mixed;
    fieldOptions.control.disabled = !commit;
    picker->Synchronize(fieldOptions);
    picker->SetEnabled(static_cast<bool>(commit));
    picker->OnSelectionChanged = [choices = std::move(choices), commit](const int32_t selected)
    {
        if (!commit)
            return;
        if (selected <= 0 || static_cast<size_t>(selected) >= choices.size())
            return;
        commit(meta::Variant(choices[static_cast<size_t>(selected)].value), ~0ull);
    };
    PlaceAnchored(*picker, 0.0f, 0.82f, 0.0f, -2.0f);
    group->AddChild(std::move(picker));

    auto clear = std::make_unique<UI::Button>(id + "/clear");
    clear->SetText("Clear");
    clear->SetEnabled(static_cast<bool>(commit) && (snapshot.IsValid() || mixed));
    clear->AddEventListener(UI::UIEventType::Click,
        [commit](UI::UIEvent&)
        {
            if (commit)
                commit(meta::Variant(Engine::LoadableObjectId{}), ~0ull);
        });
    PlaceAnchored(*clear, 0.84f, 1.0f, 0.0f, 0.0f);
    group->AddChild(std::move(clear));
    return group;
}

template<class Mask, class ReadBits, class WriteBits>
std::unique_ptr<UI::UIElement> BitMaskField(const PropertyNode& property, const meta::Variant& value,
    const bool mixed, PropertyValueCommit commit, std::vector<std::string> options,
    ReadBits readBits, WriteBits writeBits)
{
    const auto snapshot = value.GetValue<Mask>();
    const auto bits = readBits(snapshot);
    auto field = std::make_unique<UI::LayerMaskField>(property.path.ToString());
    UI::LayerMaskFieldOptions fieldOptions;
    fieldOptions.layerNames = std::move(options);
    fieldOptions.mask = bits;
    fieldOptions.mixed = mixed;
    fieldOptions.control.disabled = !commit;
    fieldOptions.control.readOnly = !commit;
    field->Synchronize(fieldOptions);
    field->OnMaskChanged = [snapshot, commit = std::move(commit), writeBits](const uint32_t mask, const uint32_t changedBit)
    {
        if (!commit)
            return;
        auto next = snapshot;
        writeBits(next, mask);
        commit(meta::Variant(std::move(next)), changedBit == 0u ? ~0ull : changedBit);
    };
    return field;
}

std::unique_ptr<UI::UIElement> ChoiceField(const PropertyNode& property, const meta::Variant& value,
    bool mixed, PropertyValueCommit commit)
{
    UI::DropdownOptions options;
    options.visibleRowCount = 12;
    if (mixed)
        options.placeholder = "Mixed";
    std::vector<meta::Variant> choices;
    std::vector<uint64_t> changedBits;
    const auto add = [&](const std::string& name, meta::Variant choice, bool selected) {
        if (selected && !mixed) options.selected = static_cast<int32_t>(choices.size());
        options.items.push_back(name);
        choices.push_back(std::move(choice));
    };
    if (property.kind == InspectorPropertyKind::Choice)
    {
        const auto current = value.ToString();
        for (const auto& choice : property.choices)
        {
            if (!choice.enabled) continue;
            auto typed = choice.typedValue.IsValid() ? choice.typedValue : meta::Variant(choice.value);
            const bool selected = typed.ToString() == current;
            add(choice.label, std::move(typed), selected);
        }
    }
    else if (const auto enumeration = property.valueType.GetEnum(); enumeration)
    {
        if (property.metadata.enumButtons)
        {
            const bool flags = property.kind == InspectorPropertyKind::Flags;
            std::vector<std::string> labels;
            std::vector<meta::Variant> enumValues;
            std::vector<uint64_t> enumMasks;
            for (const auto& key : enumeration.GetKeys())
            {
                const bool obsolete = std::find(property.metadata.enumObsoleteNames.begin(),
                    property.metadata.enumObsoleteNames.end(), key) != property.metadata.enumObsoleteNames.end();
                if (obsolete && !property.metadata.enumIncludeObsolete)
                    continue;
                auto enumerator = enumeration.GetValue(key);
                if (!enumerator.IsValid())
                    continue;
                labels.push_back(EnumLabel(key));
                enumMasks.push_back(enumeration.GetBits(enumerator));
                enumValues.push_back(std::move(enumerator));
            }

            if (enumValues.empty())
                return Display(property.path.ToString(), value.ToString());

            const auto bits = enumeration.GetBits(value);
            UI::EnumFieldOptions fieldOptions;
            fieldOptions.items = labels;
            fieldOptions.useButtons = true;
            fieldOptions.multipleSelection = flags;
            fieldOptions.mixed = mixed;
            fieldOptions.control.disabled = property.readOnly || property.metadata.readOnly || !commit;
            if (flags)
            {
                for (const auto mask : enumMasks)
                    fieldOptions.checkedRows.push_back(mask == 0u ? bits == 0u : (bits & mask) == mask);
            }
            else if (!mixed)
            {
                for (size_t option = 0; option < enumMasks.size(); ++option)
                {
                    if (enumMasks[option] == bits)
                    {
                        fieldOptions.selected = static_cast<int32_t>(option);
                        break;
                    }
                }
            }

            auto field = std::make_unique<UI::EnumField>(property.path.ToString());
            field->Synchronize(fieldOptions);
            if (!property.metadata.tooltip.empty())
                field->SetTooltip(property.metadata.tooltip);

            field->OnSelectionChanged = [enumValues = std::move(enumValues), commit](const int32_t option)
            {
                if (commit && option >= 0 && static_cast<size_t>(option) < enumValues.size())
                    commit(enumValues[static_cast<size_t>(option)], ~0ull);
            };
            field->OnItemToggled = [enumMasks = std::move(enumMasks), enumeration,
                currentBits = mixed ? uint64_t{0} : bits, currentMixed = mixed,
                commit = std::move(commit)](const int32_t optionIndex, const bool checked) mutable
            {
                if (!commit || optionIndex < 0 || static_cast<size_t>(optionIndex) >= enumMasks.size())
                    return;
                const auto option = static_cast<size_t>(optionIndex);
                if (currentMixed)
                {
                    currentBits = 0u;
                    currentMixed = false;
                }
                const auto mask = enumMasks[option];
                if (mask == 0u)
                    currentBits = 0u;
                else if (checked)
                    currentBits |= mask;
                else
                    currentBits &= ~mask;
                commit(enumeration.FromBits(currentBits), mask ? mask : ~0ull);
            };
            return field;
        }

        const auto bits = enumeration.GetBits(value);
        for (const auto& key : enumeration.GetKeys())
        {
            if (!property.metadata.enumIncludeObsolete && std::ranges::find(property.metadata.enumObsoleteNames, key) != property.metadata.enumObsoleteNames.end())
                continue;
            auto enumerator = enumeration.GetValue(key);
            if (!enumerator.IsValid())
                continue;
            const auto mask = enumeration.GetBits(enumerator);
            if (property.kind == InspectorPropertyKind::Flags)
            {
                const bool enabled = mask ? (bits & mask) == mask : bits == 0;
                const auto label = EnumLabel(key);
                options.checkedRows.push_back(enabled && !mixed);
                changedBits.push_back(mask ? mask : ~0ull);
                if (enabled && !mixed)
                {
                    if (!options.placeholder.empty())
                        options.placeholder += " | ";
                    options.placeholder += label;
                }
                add(label,
                    enumeration.FromBits(mask == 0 ? 0 : enabled && !mixed ? bits & ~mask :
                                                                             bits | mask),
                    false);
            }
            else
                add(EnumLabel(key), std::move(enumerator), mask == bits);
        }
    }
    if (choices.empty()) return Display(property.path.ToString(), value.ToString());
    if (options.selected < 0 && options.placeholder.empty())
        options.placeholder = property.kind == InspectorPropertyKind::Flags ? "Nothing" : value.ToString();
    auto field = std::make_unique<UI::EnumField>(property.path.ToString());
    UI::EnumFieldOptions fieldOptions;
    fieldOptions.items = options.items;
    fieldOptions.selected = options.selected;
    fieldOptions.checkedRows = options.checkedRows;
    fieldOptions.placeholder = options.placeholder;
    fieldOptions.mixed = mixed;
    field->Synchronize(fieldOptions);
    field->OnSelectionChanged = [choices = std::move(choices), changedBits = std::move(changedBits), commit = std::move(commit)](const int32_t selected)
    {
        if (!commit || selected < 0 || static_cast<size_t>(selected) >= choices.size())
            return;
        commit(choices[selected], changedBits.empty() ? ~0ull : changedBits[static_cast<size_t>(selected)]);
    };
    return field;
}

void PlaceAnchored(UI::UIElement& element, const float anchorLeft, const float anchorRight,
    const float leftPadding, const float rightPadding)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.anchorMin = {anchorLeft, 0.0f};
    layout.anchorMax = {anchorRight, 1.0f};
    layout.offsetMin = {leftPadding, 0.0f};
    layout.offsetMax = {rightPadding, 0.0f};
    element.SetLayout(layout);
}

std::unique_ptr<UI::UIElement> ObjectReferenceField(const PropertyNode& property,
                                                    const meta::Variant& value, const bool mixed, PropertyValueCommit commit,
                                                    PropertyObjectPickerOpen objectPickerOpen, std::unique_ptr<UI::UIElement> objectIcon = {})
{
    const auto type = property.valueType.IsValid() ? property.valueType : value.GetType();
    if (!type.IsValid() || !IsSupportedInspectorObjectReferenceType(type))
        return Display(property.path.ToString(), mixed ? "Mixed" : value.ToString());

    const auto currentDisplay = mixed ? std::string("Mixed") : GetInspectorObjectReferenceDisplay(value, type);
    if (objectPickerOpen)
    {
        // The host owns the searchable picker window; this control is the field that opens it.
        auto group = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, property.path.ToString());
        auto field = std::make_unique<UI::Button>(property.path.ToString() + "/object-field");
        field->SetText(currentDisplay);
        field->AddClass("editor-object-field");
        field->SetEnabled(static_cast<bool>(commit));
        field->AddEventListener(UI::UIEventType::Click,
            [open = std::move(objectPickerOpen), path = property.path.ToString(), property,
                value, mixed, commit](UI::UIEvent& event)
            {
                if (open)
                    open(path, event.position, property, value, mixed, commit);
            });
        float fieldLeft = 0.0f;
        if (objectIcon && !mixed)
        {
            objectIcon->SetInteractive(false);
            UI::UILayoutParams iconLayout;
            iconLayout.mode = UI::UILayoutMode::Absolute;
            iconLayout.anchorMin = iconLayout.anchorMax = {0.0f, 0.5f};
            iconLayout.offsetMin = {0.0f, -8.0f};
            iconLayout.offsetMax = {16.0f, 8.0f};
            objectIcon->SetLayout(iconLayout);
            group->AddChild(std::move(objectIcon));
            fieldLeft = 18.0f;
        }
        PlaceAnchored(*field, 0.0f, 0.84f, fieldLeft, -2.0f);
        group->AddChild(std::move(field));

        const auto pingTarget = GetInspectorObjectReferencePingTarget(value, type);
        auto ping = std::make_unique<UI::Button>(property.path.ToString() + "/ping");
        ping->SetText("Ping");
        ping->SetEnabled(pingTarget.has_value());
        if (pingTarget)
            ping->AddEventListener(UI::UIEventType::Click, [target = *pingTarget](UI::UIEvent&)
            {
                EditorSelectionService::Get().Select(target);
            });
        PlaceAnchored(*ping, 0.86f, 1.0f, 0.0f, 0.0f);
        group->AddChild(std::move(ping));
        return group;
    }

    struct Choice
    {
        meta::Variant value;
        std::optional<size_t> catalogIndex;
    };
    std::vector<Choice> choices;
    UI::DropdownOptions options;
    options.visibleRowCount = 12;
    choices.push_back({mixed ? meta::Variant{} : value, {}});
    options.items.push_back(currentDisplay);
    options.selected = 0;

    auto cleared = value;
    const bool clearChanged = ClearInspectorObjectReference(cleared, type);
    if (clearChanged || mixed || currentDisplay.rfind("None", 0u) == 0u)
    {
        choices.push_back({std::move(cleared), {}});
        options.items.push_back("None");
    }

    const auto revision = GetObjectReferencePickerEntriesRevision();
    if (IsInspectorAssetObjectReferenceType(type))
    {
        const auto& catalog = GetObjectReferencePickerEntries();
        for (const auto index : GetInspectorAssetPickerIndices(type))
        {
            choices.push_back({{}, index});
            options.items.push_back(catalog[index].displayName);
        }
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
            choices.push_back({std::move(candidate), {}});
            options.items.push_back(entry.displayName);
        }
    }

    auto group = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, property.path.ToString());
    auto dropdown = std::make_unique<UI::Dropdown>(property.path.ToString() + "/picker");
    (void)dropdown->Synchronize(options);
    dropdown->SetEnabled(static_cast<bool>(commit));
    dropdown->AddEventListener(UI::UIEventType::ValueChanged,
                               [choices = std::move(choices), commit, type, value, revision](UI::UIEvent& event)
                               {
                                   if (!commit)
                                       return;
                                   const auto selected = static_cast<const UI::Dropdown&>(*event.target).GetSelected();
                                   if (selected < 0 || static_cast<size_t>(selected) >= choices.size())
                                       return;
                                   const auto& choice = choices[static_cast<size_t>(selected)];
                                   if (choice.catalogIndex)
                                   {
                                       auto candidate = value;
                                       if (AssignInspectorAssetPickerEntry(candidate, type, *choice.catalogIndex, revision))
                                           commit(candidate, ~0ull);
                                   }
                                   else if (choice.value.IsValid())
                                       commit(choice.value, ~0ull);
                               });
    // The object field is one wide field; clearing is the "None" row in the picker rather than
    // a separate button. Ping stays as a compact action on the right.
    PlaceAnchored(*dropdown, 0.0f, 0.84f, 0.0f, -2.0f);
    group->AddChild(std::move(dropdown));

    const auto pingTarget = GetInspectorObjectReferencePingTarget(value, type);
    auto ping = std::make_unique<UI::Button>(property.path.ToString() + "/ping");
    ping->SetText("Ping");
    ping->SetEnabled(pingTarget.has_value());
    if (pingTarget)
        ping->AddEventListener(UI::UIEventType::Click, [target = *pingTarget](UI::UIEvent&)
        {
            EditorSelectionService::Get().Select(target);
        });
    PlaceAnchored(*ping, 0.86f, 1.0f, 0.0f, 0.0f);
    group->AddChild(std::move(ping));
    return group;
}

void PlaceGridSpan(UI::UIElement& element, const size_t column, const size_t row,
    const size_t columnSpan, const size_t columns, const size_t rows,
    const size_t rowSpan = 1u, const float leftIndent = 0.0f)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.anchorMin = {static_cast<float>(column) / static_cast<float>(columns),
        static_cast<float>(row) / static_cast<float>(rows)};
    layout.anchorMax = {static_cast<float>(column + columnSpan) / static_cast<float>(columns),
        static_cast<float>(row + rowSpan) / static_cast<float>(rows)};
    layout.offsetMin = {leftIndent, 0.0f};
    layout.offsetMax = {-2.0f, -2.0f};
    element.SetLayout(layout);
}

using ManagedReferenceJson = nlohmann::ordered_json;

constexpr size_t kManagedReferenceMaxDepth = 24u;

std::optional<size_t> ParseManagedReferenceArrayIndex(const std::string_view text)
{
    size_t index = 0u;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), index);
    if (error != std::errc{} || end != text.data() + text.size())
        return std::nullopt;
    return index;
}

ManagedReferenceJson* FindManagedReferenceJsonChild(
    ManagedReferenceJson& parent, const std::string_view segment)
{
    if (parent.is_object())
    {
        const auto iterator = parent.find(std::string(segment));
        return iterator == parent.end() ? nullptr : &iterator.value();
    }
    if (!parent.is_array())
        return nullptr;
    const auto index = ParseManagedReferenceArrayIndex(segment);
    return index && *index < parent.size() ? &parent[*index] : nullptr;
}

const ManagedReferenceJson* FindManagedReferenceJsonChild(
    const ManagedReferenceJson& parent, const std::string_view segment)
{
    if (parent.is_object())
    {
        const auto iterator = parent.find(std::string(segment));
        return iterator == parent.end() ? nullptr : &iterator.value();
    }
    if (!parent.is_array())
        return nullptr;
    const auto index = ParseManagedReferenceArrayIndex(segment);
    return index && *index < parent.size() ? &parent[*index] : nullptr;
}

ManagedReferenceJson* FindManagedReferenceJson(
    ManagedReferenceJson& root, const std::vector<std::string>& path)
{
    auto* current = &root;
    for (const auto& segment : path)
    {
        current = FindManagedReferenceJsonChild(*current, segment);
        if (current == nullptr)
            return nullptr;
    }
    return current;
}

const ManagedReferenceJson* FindManagedReferenceJson(
    const ManagedReferenceJson& root, const std::vector<std::string>& path)
{
    auto* current = &root;
    for (const auto& segment : path)
    {
        current = FindManagedReferenceJsonChild(*current, segment);
        if (current == nullptr)
            return nullptr;
    }
    return current;
}

bool SetManagedReferenceJsonValue(
    ManagedReferenceJson& root, const std::vector<std::string>& path, ManagedReferenceJson value)
{
    if (path.empty())
    {
        root = std::move(value);
        return true;
    }
    auto parentPath = path;
    const auto segment = std::move(parentPath.back());
    parentPath.pop_back();
    auto* parent = FindManagedReferenceJson(root, parentPath);
    if (parent == nullptr)
        return false;
    if (parent->is_object())
    {
        const auto iterator = parent->find(segment);
        if (iterator == parent->end())
            return false;
        iterator.value() = std::move(value);
        return true;
    }
    if (parent->is_array())
    {
        const auto index = ParseManagedReferenceArrayIndex(segment);
        if (!index || *index >= parent->size())
            return false;
        (*parent)[*index] = std::move(value);
        return true;
    }
    return false;
}

bool EraseManagedReferenceJsonValue(
    ManagedReferenceJson& root, const std::vector<std::string>& path)
{
    if (path.empty())
        return false;
    auto parentPath = path;
    const auto segment = std::move(parentPath.back());
    parentPath.pop_back();
    auto* parent = FindManagedReferenceJson(root, parentPath);
    if (parent == nullptr)
        return false;
    if (parent->is_object())
        return parent->erase(segment) != 0u;
    if (!parent->is_array())
        return false;
    const auto index = ParseManagedReferenceArrayIndex(segment);
    if (!index || *index >= parent->size())
        return false;
    parent->erase(parent->begin() + static_cast<std::ptrdiff_t>(*index));
    return true;
}

void CollectManagedReferenceJsonIds(const ManagedReferenceJson& value,
    std::vector<std::string>& ids)
{
    if (value.is_object())
    {
        if (const auto id = value.find("$id"); id != value.end() && id->is_string())
            ids.push_back(id->get<std::string>());
        for (const auto& [key, child] : value.items())
        {
            (void)key;
            CollectManagedReferenceJsonIds(child, ids);
        }
    }
    else if (value.is_array())
    {
        for (const auto& child : value)
            CollectManagedReferenceJsonIds(child, ids);
    }
}

void RemapManagedReferenceJsonDefinitions(ManagedReferenceJson& value,
    std::unordered_map<std::string, std::string>& remappedIds, size_t& nextId)
{
    if (value.is_object())
    {
        if (auto id = value.find("$id"); id != value.end() && id->is_string())
        {
            auto replacement = std::to_string(nextId++);
            remappedIds.insert_or_assign(id->get<std::string>(), replacement);
            *id = std::move(replacement);
        }
        for (auto& [key, child] : value.items())
        {
            (void)key;
            RemapManagedReferenceJsonDefinitions(child, remappedIds, nextId);
        }
    }
    else if (value.is_array())
    {
        for (auto& child : value)
            RemapManagedReferenceJsonDefinitions(child, remappedIds, nextId);
    }
}

void RemapManagedReferenceJsonReferences(ManagedReferenceJson& value,
    const std::unordered_map<std::string, std::string>& remappedIds)
{
    if (value.is_object())
    {
        if (auto reference = value.find("$ref"); reference != value.end() && reference->is_string())
        {
            const auto replacement = remappedIds.find(reference->get<std::string>());
            if (replacement != remappedIds.end())
                *reference = replacement->second;
        }
        for (auto& [key, child] : value.items())
        {
            (void)key;
            RemapManagedReferenceJsonReferences(child, remappedIds);
        }
    }
    else if (value.is_array())
    {
        for (auto& child : value)
            RemapManagedReferenceJsonReferences(child, remappedIds);
    }
}

ManagedReferenceJson MakeManagedReferenceArrayElement(const ManagedReferenceJson& root,
    const ManagedReferenceJson& array)
{
    if (array.empty())
        return nullptr;
    auto clone = array.back();
    std::vector<std::string> ids;
    CollectManagedReferenceJsonIds(root, ids);
    size_t nextId = 1u;
    for (const auto& id : ids)
    {
        size_t parsed = 0u;
        const auto [end, error] = std::from_chars(id.data(), id.data() + id.size(), parsed);
        if (error == std::errc{} && end == id.data() + id.size())
            nextId = (std::max)(nextId, parsed + 1u);
    }
    std::unordered_map<std::string, std::string> remappedIds;
    RemapManagedReferenceJsonDefinitions(clone, remappedIds, nextId);
    RemapManagedReferenceJsonReferences(clone, remappedIds);
    return clone;
}

size_t ManagedReferenceJsonRows(const ManagedReferenceJson& value, const size_t depth,
    const bool editable)
{
    if (depth >= kManagedReferenceMaxDepth)
        return 1u;
    size_t rows = 1u;
    if (value.is_object())
    {
        if (value.contains("$ref"))
            return rows;
        for (const auto& [key, child] : value.items())
        {
            if (key == "$id")
                continue;
            rows += ManagedReferenceJsonRows(child, depth + 1u, editable);
        }
    }
    else if (value.is_array())
    {
        for (const auto& child : value)
            rows += ManagedReferenceJsonRows(child, depth + 1u, editable);
        if (editable)
            ++rows;
    }
    return rows;
}

std::string ManagedReferenceJsonValueText(const ManagedReferenceJson& value)
{
    if (value.is_string())
        return value.get<std::string>();
    if (value.is_null())
        return "null";
    return value.dump();
}

void DrawManagedReferenceJsonNode(UI::UIElement& group, const std::string& id,
    const std::string& label, const ManagedReferenceJson& value,
    const std::vector<std::string>& path, const size_t depth, size_t& row,
    const size_t rows, const ManagedReferenceJson& root,
    const Engine::ManagedReference& snapshot, const bool mixed,
    const bool editable, const PropertyValueCommit& commit)
{
    const auto rowId = id + "/json-node-" + std::to_string(row);
    const auto displayLabel = std::string(depth * 2u, ' ') + label;
    const auto indent = static_cast<float>(depth) * 8.0f;
    const auto commitValue = [root, snapshot, commit](const std::vector<std::string>& valuePath,
        ManagedReferenceJson replacement)
    {
        auto nextJson = root;
        if (!SetManagedReferenceJsonValue(nextJson, valuePath, std::move(replacement)))
            return;
        auto next = snapshot;
        next.json = nextJson.dump();
        commit(meta::Variant(std::move(next)), ~0ull);
    };

    if (value.is_object() || value.is_array())
    {
        std::string summary;
        if (value.contains("$ref"))
            summary = "Reference " + ManagedReferenceJsonValueText(value["$ref"]);
        else if (value.is_array())
            summary = "Array (" + std::to_string(value.size()) + ")";
        else
        {
            size_t fields = 0u;
            for (const auto& [key, child] : value.items())
            {
                (void)child;
                if (key != "$id")
                    ++fields;
            }
            summary = "Object (" + std::to_string(fields) + ")";
        }
        auto field = Display(rowId, std::move(summary));
        if (auto* propertyField = dynamic_cast<UI::PropertyField*>(field.get()))
            propertyField->SetLabel(displayLabel);
        PlaceGridSpan(*field, 0u, row++, 1u, 1u, rows, 1u, indent);
        group.AddChild(std::move(field));

        if (depth >= kManagedReferenceMaxDepth || (value.is_object() && value.contains("$ref")))
            return;
        if (value.is_object())
        {
            for (const auto& [key, child] : value.items())
            {
                if (key == "$id")
                    continue;
                auto childPath = path;
                childPath.push_back(key);
                DrawManagedReferenceJsonNode(group, id, key, child, childPath, depth + 1u,
                    row, rows, root, snapshot, mixed, editable, commit);
            }
            return;
        }

        for (size_t index = 0u; index < value.size(); ++index)
        {
            auto childPath = path;
            childPath.push_back(std::to_string(index));
            const auto childLabel = "[" + std::to_string(index) + "]";
            const auto childRow = row;
            DrawManagedReferenceJsonNode(group, id, childLabel, value[index], childPath,
                depth + 1u, row, rows, root, snapshot, mixed, editable, commit);
            if (editable)
            {
                auto remove = std::make_unique<UI::Button>(rowId + "/remove-" + std::to_string(index));
                remove->SetText("−");
                remove->AddEventListener(UI::UIEventType::Click,
                    [root, snapshot, commit, childPath](UI::UIEvent&)
                    {
                        auto nextJson = root;
                        if (!EraseManagedReferenceJsonValue(nextJson, childPath))
                            return;
                        auto next = snapshot;
                        next.json = nextJson.dump();
                        commit(meta::Variant(std::move(next)), ~0ull);
                    });
                PlaceGridSpan(*remove, 9u, childRow, 1u, 10u, rows, 1u, indent);
                group.AddChild(std::move(remove));
            }
        }
        if (editable)
        {
            auto add = std::make_unique<UI::Button>(rowId + "/add-element");
            add->SetText("Add Element");
            add->SetEnabled(static_cast<bool>(commit));
            add->AddEventListener(UI::UIEventType::Click,
                [root, snapshot, commit, path](UI::UIEvent&)
                {
                    auto nextJson = root;
                    auto* target = FindManagedReferenceJson(nextJson, path);
                    const auto* source = FindManagedReferenceJson(root, path);
                    if (target == nullptr || source == nullptr || !target->is_array())
                        return;
                    target->push_back(MakeManagedReferenceArrayElement(root, *source));
                    auto next = snapshot;
                    next.json = nextJson.dump();
                    commit(meta::Variant(std::move(next)), ~0ull);
                });
            PlaceGridSpan(*add, 1u, row++, 8u, 10u, rows, 1u, indent);
            group.AddChild(std::move(add));
        }
        return;
    }

    if (!editable || value.is_null())
    {
        auto field = Display(rowId, ManagedReferenceJsonValueText(value));
        if (auto* propertyField = dynamic_cast<UI::PropertyField*>(field.get()))
            propertyField->SetLabel(displayLabel);
        PlaceGridSpan(*field, 0u, row++, 1u, 1u, rows, 1u, indent);
        group.AddChild(std::move(field));
        return;
    }

    if (value.is_boolean())
    {
        auto field = std::make_unique<UI::PropertyField>(rowId);
        field->SetLabel(displayLabel);
        field->SetKind(UI::UIPropertyKind::Bool);
        auto toggle = std::make_unique<UI::Toggle>(rowId + "/toggle");
        UI::ToggleOptions options;
        options.isOn = value.get<bool>();
        toggle->Synchronize(options);
        toggle->AddEventListener(UI::UIEventType::ValueChanged,
            [valuePath = path, commitValue](UI::UIEvent& event)
            {
                const auto enabled = static_cast<const UI::Toggle&>(*event.target).IsOn();
                commitValue(valuePath, enabled);
            });
        field->SetValueEditor(std::move(toggle));
        PlaceGridSpan(*field, 0u, row++, 1u, 1u, rows, 1u, indent);
        group.AddChild(std::move(field));
        return;
    }

    const auto kind = value.is_number() ?
        (value.is_number_integer() || value.is_number_unsigned() ? UI::UIPropertyKind::Int : UI::UIPropertyKind::Float) :
        UI::UIPropertyKind::String;
    auto field = EditablePropertyField(rowId, kind, ManagedReferenceJsonValueText(value), mixed, false,
        [valuePath = path, original = value, commitValue](const std::string_view text)
        {
            if (original.is_string())
            {
                commitValue(valuePath, std::string(text));
                return;
            }
            auto parsed = ManagedReferenceJson::parse(text.begin(), text.end(), nullptr, false);
            if (parsed.is_discarded() || !parsed.is_number())
                return;
            commitValue(valuePath, std::move(parsed));
        });
    if (auto* propertyField = dynamic_cast<UI::PropertyField*>(field.get()))
        propertyField->SetLabel(displayLabel);
    PlaceGridSpan(*field, 0u, row++, 1u, 1u, rows, 1u, indent);
    group.AddChild(std::move(field));
}

std::unique_ptr<UI::UIElement> ExposedReferenceField(const PropertyNode& property,
    const meta::Variant& value, const bool mixed, PropertyValueCommit commit)
{
    const auto snapshot = value.GetValue<Engine::ExposedReference>();
    const auto id = property.path.ToString();
    auto group = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id);
    PropertyNode referenceProperty = property;
    referenceProperty.path = property.path.Field("defaultValue");
    referenceProperty.fieldName = "defaultValue";
    referenceProperty.displayName = "Default Value";
    referenceProperty.valueType = NLS_TYPEOF(Engine::ObjectRef<Engine::GameObject>);
    referenceProperty.kind = InspectorPropertyKind::ObjectReference;
    const auto referenceCommit = [snapshot, commit](meta::Variant reference, uint64_t)
    {
        auto next = snapshot;
        next.defaultValue = reference.GetValue<Engine::ObjectRef<Engine::GameObject>>();
        commit(meta::Variant(std::move(next)), ~0ull);
    };
    auto reference = ObjectReferenceField(referenceProperty, meta::Variant(snapshot.defaultValue), mixed,
        commit ? referenceCommit : PropertyValueCommit{}, {});
    PlaceGridSpan(*reference, 0u, 0u, 1u, 1u, 2u);
    group->AddChild(std::move(reference));

    const auto namePath = property.path.Field("exposedName");
    if (commit && !property.readOnly && !property.metadata.readOnly)
    {
        auto name = EditablePropertyField(id + "/exposedName", UI::UIPropertyKind::String,
            snapshot.exposedName, mixed, false,
            [snapshot, commit](const std::string_view text)
            {
                auto next = snapshot;
                next.exposedName = std::string(text);
                commit(meta::Variant(std::move(next)), ~0ull);
            });
        if (auto* row = dynamic_cast<UI::PropertyField*>(name.get()))
            row->SetLabel("Exposed Name");
        PlaceGridSpan(*name, 0u, 1u, 1u, 1u, 2u);
        group->AddChild(std::move(name));
    }
    else
    {
        auto name = Display(namePath.ToString(), mixed ? "Mixed" : snapshot.exposedName);
        PlaceGridSpan(*name, 0u, 1u, 1u, 1u, 2u);
        group->AddChild(std::move(name));
    }
    return group;
}

std::unique_ptr<UI::UIElement> ManagedReferenceField(const PropertyNode& property,
    const meta::Variant& value, const bool mixed, PropertyValueCommit commit)
{
    const auto snapshot = value.GetValue<Engine::ManagedReference>();
    const auto id = property.path.ToString();
    const bool editable = static_cast<bool>(commit) && !property.readOnly && !property.metadata.readOnly;
    const bool canClear = editable;
    ManagedReferenceJson parsed;
    const bool hasJson = !snapshot.json.empty();
    const bool validJson = hasJson && (parsed = ManagedReferenceJson::parse(
        snapshot.json, nullptr, false), !parsed.is_discarded());
    const bool showFieldTree = validJson && !mixed;
    size_t rows = 1u;
    if (showFieldTree)
        rows += ManagedReferenceJsonRows(parsed, 0u, editable);
    else if (hasJson && !validJson && editable && !mixed)
        rows += 3u;
    else
        ++rows;
    if (canClear)
        ++rows;
    auto group = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id);

    auto type = editable
        ? EditablePropertyField(id + "/type", UI::UIPropertyKind::String,
            snapshot.typeName, mixed, false,
            [snapshot, commit](const std::string_view text)
            {
                auto next = snapshot;
                next.typeName = std::string(text);
                if (!next.typeName.empty() && next.json.empty())
                    next.json = "{}";
                commit(meta::Variant(std::move(next)), ~0ull);
            })
        : Display(id + "/type", mixed ? "Mixed" : snapshot.typeName.empty() ? "None" : snapshot.typeName);
    if (auto* field = dynamic_cast<UI::PropertyField*>(type.get()))
        field->SetLabel("Type");
    PlaceGridSpan(*type, 0u, 0u, 1u, 1u, rows);
    group->AddChild(std::move(type));

    size_t row = 1u;
    if (showFieldTree)
    {
        DrawManagedReferenceJsonNode(*group, id, "Data", parsed, {}, 0u, row, rows,
            parsed, snapshot, mixed, editable, commit);
    }
    else if (hasJson && !validJson && editable && !mixed)
    {
        auto data = EditablePropertyField(id + "/data", UI::UIPropertyKind::String,
            snapshot.json, false, true,
            [snapshot, commit](const std::string_view text)
            {
                const auto updated = ManagedReferenceJson::parse(text.begin(), text.end(), nullptr, false);
                if (updated.is_discarded())
                    return;
                auto next = snapshot;
                next.json = std::string(text);
                commit(meta::Variant(std::move(next)), ~0ull);
            });
        if (auto* field = dynamic_cast<UI::PropertyField*>(data.get()))
            field->SetLabel("Data (Invalid JSON)");
        PlaceGridSpan(*data, 0u, row, 1u, 1u, rows, 3u);
        row += 3u;
        group->AddChild(std::move(data));
    }
    else
    {
        auto data = Display(id + "/data", mixed ? "Mixed" : hasJson ? snapshot.json : "None");
        if (auto* field = dynamic_cast<UI::PropertyField*>(data.get()))
            field->SetLabel("Data");
        PlaceGridSpan(*data, 0u, row++, 1u, 1u, rows);
        group->AddChild(std::move(data));
    }

    if (canClear)
    {
        auto clear = std::make_unique<UI::Button>(id + "/clear");
        clear->SetText("Clear");
        clear->SetEnabled(!snapshot.IsNull() || mixed);
        clear->AddEventListener(UI::UIEventType::Click, [commit](UI::UIEvent&)
        {
            commit(meta::Variant(Engine::ManagedReference{}), ~0ull);
        });
        PlaceGridSpan(*clear, 0u, row, 1u, 1u, rows);
        group->AddChild(std::move(clear));
    }
    return group;
}

UI::CurveData AnimationCurveToCurveData(const Engine::AnimationCurve& snapshot)
{
    UI::CurveData curve;
    curve.channels = 1u;
    curve.preWrap = snapshot.preWrapMode;
    curve.postWrap = snapshot.postWrapMode;
    curve.wrap = true;
    curve.keys.reserve(snapshot.keys.size());
    for (const auto& key : snapshot.keys)
    {
        UI::CurveKey curveKey;
        curveKey.time = key.time;
        curveKey.value[0] = key.value;
        curveKey.inTangent[0] = key.inTangent;
        curveKey.outTangent[0] = key.outTangent;
        curveKey.inWeight = key.inWeight;
        curveKey.outWeight = key.outWeight;
        curveKey.weightedMode = key.weightedMode;
        curve.weights |= key.weightedMode != 0;
        curve.keys.push_back(curveKey);
    }
    std::stable_sort(curve.keys.begin(), curve.keys.end(),
        [](const UI::CurveKey& left, const UI::CurveKey& right) { return left.time < right.time; });
    return curve;
}

Engine::AnimationCurve CurveDataToAnimationCurve(const UI::CurveData& curve)
{
    Engine::AnimationCurve result;
    result.preWrapMode = curve.preWrap;
    result.postWrapMode = curve.postWrap;
    result.keys.reserve(curve.keys.size());
    for (const auto& key : curve.keys)
    {
        Engine::AnimationCurveKeyframe engineKey;
        engineKey.time = static_cast<float>(key.time);
        engineKey.value = key.value[0];
        engineKey.inTangent = key.inTangent[0];
        engineKey.outTangent = key.outTangent[0];
        engineKey.inWeight = key.inWeight;
        engineKey.outWeight = key.outWeight;
        engineKey.weightedMode = key.weightedMode;
        result.keys.push_back(engineKey);
    }
    return result;
}

std::unique_ptr<UI::UIElement> AnimationCurveField(const PropertyNode& property,
    const meta::Variant& value, const bool mixed, PropertyValueCommit commit,
    PropertyCurveEditorOpen curveEditorOpen)
{
    const auto snapshot = value.GetValue<Engine::AnimationCurve>();
    const auto id = property.path.ToString();
    auto field = std::make_unique<UI::CurveField>(id);
    UI::CurveFieldOptions options;
    options.curve = AnimationCurveToCurveData(snapshot);
    options.mixed = mixed;
    options.control.disabled = !commit;
    options.control.readOnly = !commit;
    field->Synchronize(options);
    field->OnOpenEditor = [open = std::move(curveEditorOpen), property, snapshot, mixed, commit]() mutable
    {
        if (!open)
            return;
        open(property.path.ToString(), property, AnimationCurveToCurveData(snapshot), mixed,
            [commit](const UI::CurveData& curve) mutable
            {
                if (commit)
                    commit(meta::Variant(CurveDataToAnimationCurve(curve)), ~0ull);
            });
    };
    return field;
}

std::unique_ptr<UI::UIElement> GradientEditorContents(const PropertyNode& property,
    const meta::Variant& value, const bool mixed, PropertyValueCommit commit,
    PropertyColorPickerOpen colorPickerOpen)
{
    const auto snapshot = value.GetValue<Engine::Gradient>();
    const auto id = property.path.ToString() + "/gradient-editor";
    constexpr size_t maxKeys = 8u;
    const size_t rows = 3u + snapshot.colorKeys.size() * 2u + snapshot.alphaKeys.size();
    auto group = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id);
    const bool linearColorSpace = property.metadata.gradientColorSpace == 1;
    const auto toGamma = [](const float linear)
    {
        return linear <= 0.0031308f
            ? linear * 12.92f
            : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
    };

    UI::GradientData preview;
    preview.mode = snapshot.mode;
    preview.colorSpace = property.metadata.gradientColorSpace;
    preview.colors.reserve(snapshot.colorKeys.size());
    preview.alphas.reserve(snapshot.alphaKeys.size());
    for (const auto& key : snapshot.colorKeys)
        preview.colors.push_back({key.time, key.color});
    for (const auto& key : snapshot.alphaKeys)
        preview.alphas.push_back({key.time, key.alpha});
    std::stable_sort(preview.colors.begin(), preview.colors.end(),
        [](const UI::GradientColorKey& left, const UI::GradientColorKey& right) { return left.time < right.time; });
    std::stable_sort(preview.alphas.begin(), preview.alphas.end(),
        [](const UI::GradientAlphaKey& left, const UI::GradientAlphaKey& right) { return left.time < right.time; });

    auto swatches = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id + "/gradient-preview");
    // 64 samples: at the old 24 the banding was visible on a 300px field; the bar must read
    // continuous.
    constexpr size_t sampleCount = 64u;
    for (size_t index = 0u; index < sampleCount; ++index)
    {
        const auto color = UI::EvaluateGradient(preview,
            static_cast<float>(index) / static_cast<float>(sampleCount - 1u));
        const auto displayColor = linearColorSpace
            ? NLS::Maths::Color{toGamma(color.r), toGamma(color.g), toGamma(color.b), color.a}
            : color;
        auto swatch = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
            id + "/gradient-preview/" + std::to_string(index));
        swatch->SetBackgroundColor({displayColor.r, displayColor.g, displayColor.b, displayColor.a});
        PlaceAnchored(*swatch, static_cast<float>(index) / sampleCount, static_cast<float>(index + 1u) / sampleCount, 0.0f, 0.0f);
        swatches->AddChild(std::move(swatch));
    }
    PlaceGridSpan(*swatches, 0u, 0u, 1u, 1u, rows);
    group->AddChild(std::move(swatches));

    const auto addNumber = [&](const std::string& name, const auto current,
                               const size_t row, const size_t column, const size_t columns,
                               auto update, const bool colorChannel = false,
                               const bool unitInterval = false)
    {
        using Number = std::decay_t<decltype(current)>;
        auto field = EditablePropertyField(id + "/" + name,
                                           std::is_integral_v<Number> ? UI::UIPropertyKind::Int : UI::UIPropertyKind::Float,
                                           UI::NumericField::FormatValue(current),
                                           mixed,
                                           false,
                                           [metadata = property.metadata, snapshot, update, commit, colorChannel, unitInterval](const std::string_view text)
                                           {
                                               auto number = EvaluateNumber<Number>(text, metadata);
                                               if (!number)
                                                   return;
                                               if constexpr (std::is_floating_point_v<Number>)
                                               {
                                                   if (unitInterval)
                                                       *number = std::clamp(*number, 0.0f, 1.0f);
                                                   if (colorChannel && !metadata.gradientHdr)
                                                       *number = std::clamp(*number, 0.0f, 1.0f);
                                               }
                                               auto next = snapshot;
                                               next.colorSpace = metadata.gradientColorSpace;
                                               update(next, *number);
                                               commit(meta::Variant(std::move(next)), ~0ull);
                                           });
        if (auto* propertyField = dynamic_cast<UI::PropertyField*>(field.get()))
        {
            const auto token = name.substr(name.find_last_of(' ') + 1);
            propertyField->SetLabel(token == "Time" ? "T" : token == "Alpha" ? "A" :
                                                                               token);
            propertyField->SetTooltip(name);
            propertyField->SetAccessibilityLabel(name);
        }
        PlaceGridSpan(*field, column, row, 1u, columns, rows);
        group->AddChild(std::move(field));
    };
    const std::array<std::pair<int32_t, const char*>, 3> modes{{
        {0, "Blend"}, {1, "Fixed"}, {2, "Perceptual Blend"}}};
    for (size_t index = 0u; index < modes.size(); ++index)
    {
        const auto [mode, label] = modes[index];
        const bool selected = snapshot.mode == mode;
        auto modeButton = std::make_unique<UI::Button>(id + "/mode/" + std::to_string(mode));
        modeButton->SetText(label);
        modeButton->AddClass("inspector-segment");
        modeButton->SetSelected(selected);
        modeButton->SetTooltip(label);
        modeButton->AddEventListener(UI::UIEventType::Click,
            [snapshot, mode, colorSpace = property.metadata.gradientColorSpace, commit](UI::UIEvent&)
            {
                if (snapshot.mode == mode)
                    return;
                auto next = snapshot;
                next.mode = mode;
                next.colorSpace = colorSpace;
                commit(meta::Variant(std::move(next)), ~0ull);
            });
        PlaceGridSpan(*modeButton, index, 1u, 1u, modes.size(), rows);
        group->AddChild(std::move(modeButton));
    }

    auto addColor = std::make_unique<UI::Button>(id + "/add-color-key");
    addColor->SetText("Add Color Key");
    addColor->SetEnabled(snapshot.colorKeys.size() < maxKeys);
    addColor->AddEventListener(UI::UIEventType::Click,
        [snapshot, colorSpace = property.metadata.gradientColorSpace, commit](UI::UIEvent&)
    {
        if (snapshot.colorKeys.size() >= 8u)
            return;
        auto next = snapshot;
        next.colorSpace = colorSpace;
        next.colorKeys.push_back({NLS::Maths::Color{1.0f, 1.0f, 1.0f, 1.0f}, 0.5f});
        commit(meta::Variant(std::move(next)), ~0ull);
    });
    PlaceGridSpan(*addColor, 0u, 2u, 2u, 4u, rows);
    group->AddChild(std::move(addColor));
    auto addAlpha = std::make_unique<UI::Button>(id + "/add-alpha-key");
    addAlpha->SetText("Add Alpha Key");
    addAlpha->SetEnabled(snapshot.alphaKeys.size() < maxKeys);
    addAlpha->AddEventListener(UI::UIEventType::Click,
        [snapshot, colorSpace = property.metadata.gradientColorSpace, commit](UI::UIEvent&)
    {
        if (snapshot.alphaKeys.size() >= 8u)
            return;
        auto next = snapshot;
        next.colorSpace = colorSpace;
        next.alphaKeys.push_back({1.0f, 0.5f});
        commit(meta::Variant(std::move(next)), ~0ull);
    });
    PlaceGridSpan(*addAlpha, 2u, 2u, 2u, 4u, rows);
    group->AddChild(std::move(addAlpha));

    for (size_t index = 0u; index < snapshot.colorKeys.size(); ++index)
    {
        const auto& key = snapshot.colorKeys[index];
        const size_t row = 3u + index * 2u;
        const auto setFloat = [index](auto member)
        {
            return [index, member](Engine::Gradient& gradient, const float number)
            {
                gradient.colorKeys[index].*member = number;
            };
        };
        addNumber("Color Key " + std::to_string(index) + " Time", key.time, row, 0u, 3u, setFloat(&Engine::GradientColorKey::time), false, true);
        addNumber("Color Key " + std::to_string(index) + " R", key.color.r, row + 1u, 0u, 4u, [index](Engine::Gradient& gradient, const float number)
                  { gradient.colorKeys[index].color.r = number; },
                  true);
        addNumber("Color Key " + std::to_string(index) + " G", key.color.g, row + 1u, 1u, 4u, [index](Engine::Gradient& gradient, const float number)
                  { gradient.colorKeys[index].color.g = number; },
                  true);
        addNumber("Color Key " + std::to_string(index) + " B", key.color.b, row + 1u, 2u, 4u, [index](Engine::Gradient& gradient, const float number)
                  { gradient.colorKeys[index].color.b = number; },
                  true);
        addNumber("Color Key " + std::to_string(index) + " A", key.color.a, row + 1u, 3u, 4u, [index](Engine::Gradient& gradient, const float number)
                  { gradient.colorKeys[index].color.a = number; },
                  false,
                  true);

        auto colorPicker = std::make_unique<UI::Button>(id + "/color-key/" + std::to_string(index) + "/picker");
        if (mixed)
            colorPicker->SetText("—");
        else
            AddColorSample(*colorPicker, colorPicker->GetName(), key.color, true);
        colorPicker->SetEnabled(static_cast<bool>(colorPickerOpen));
        colorPicker->SetTooltip("Edit color");
        colorPicker->AddEventListener(UI::UIEventType::Click,
            [open = colorPickerOpen, id, snapshot, index, key, mixed,
                hdr = property.metadata.gradientHdr,
                colorSpace = property.metadata.gradientColorSpace, commit](UI::UIEvent& event)
            {
                if (!open)
                    return;
                open(id + "/color-key/" + std::to_string(index), event.position,
                    meta::Variant(key.color), mixed, true, hdr,
                    [snapshot, index, colorSpace, commit](meta::Variant value, const uint64_t mask)
                    {
                        if (!value.IsValid() || value.GetType() != NLS_TYPEOF(NLS::Maths::Color))
                            return;
                        auto next = snapshot;
                        next.colorSpace = colorSpace;
                        next.colorKeys[index].color = value.GetValue<NLS::Maths::Color>();
                        commit(meta::Variant(std::move(next)), mask);
                    });
            });
        PlaceGridSpan(*colorPicker, 1u, row, 1u, 3u, rows);
        group->AddChild(std::move(colorPicker));

        auto remove = std::make_unique<UI::Button>(id + "/color-key/" + std::to_string(index) + "/remove");
        remove->SetText("x");
        remove->SetEnabled(snapshot.colorKeys.size() > 1u);
        remove->AddEventListener(UI::UIEventType::Click,
            [snapshot, index, colorSpace = property.metadata.gradientColorSpace, commit](UI::UIEvent&)
        {
            if (snapshot.colorKeys.size() <= 1u)
                return;
            auto next = snapshot;
            next.colorSpace = colorSpace;
            next.colorKeys.erase(next.colorKeys.begin() + static_cast<std::ptrdiff_t>(index));
            commit(meta::Variant(std::move(next)), ~0ull);
        });
        PlaceGridSpan(*remove, 2u, row, 1u, 3u, rows);
        group->AddChild(std::move(remove));
    }

    const size_t alphaStart = 3u + snapshot.colorKeys.size() * 2u;
    for (size_t index = 0u; index < snapshot.alphaKeys.size(); ++index)
    {
        const auto& key = snapshot.alphaKeys[index];
        const size_t row = alphaStart + index;
        addNumber("Alpha Key " + std::to_string(index) + " Time", key.time, row, 0u, 4u,
            [index](Engine::Gradient& gradient, const float number) { gradient.alphaKeys[index].time = number; },
            false, true);
        addNumber("Alpha Key " + std::to_string(index) + " Alpha", key.alpha, row, 1u, 4u,
            [index](Engine::Gradient& gradient, const float number) { gradient.alphaKeys[index].alpha = number; },
            false, true);
        auto remove = std::make_unique<UI::Button>(id + "/alpha-key/" + std::to_string(index) + "/remove");
        remove->SetText("x");
        remove->SetEnabled(snapshot.alphaKeys.size() > 1u);
        remove->AddEventListener(UI::UIEventType::Click,
            [snapshot, index, colorSpace = property.metadata.gradientColorSpace, commit](UI::UIEvent&)
        {
            if (snapshot.alphaKeys.size() <= 1u)
                return;
            auto next = snapshot;
            next.colorSpace = colorSpace;
            next.alphaKeys.erase(next.alphaKeys.begin() + static_cast<std::ptrdiff_t>(index));
            commit(meta::Variant(std::move(next)), ~0ull);
        });
        PlaceGridSpan(*remove, 2u, row, 2u, 4u, rows);
        group->AddChild(std::move(remove));
    }
    return group;
}

std::unique_ptr<UI::UIElement> GradientField(const PropertyNode& property,
    const meta::Variant& value, const bool mixed, PropertyValueCommit commit,
    PropertyColorPickerOpen colorPickerOpen, PropertyGradientPickerOpen gradientPickerOpen)
{
    const auto snapshot = value.GetValue<Engine::Gradient>();
    const auto id = property.path.ToString();
    auto field = std::make_unique<UI::GradientField>(id);

    UI::GradientFieldOptions options;
    options.gradient.mode = snapshot.mode;
    options.gradient.colorSpace = property.metadata.gradientColorSpace;
    options.gradient.colors.reserve(snapshot.colorKeys.size());
    options.gradient.alphas.reserve(snapshot.alphaKeys.size());
    for (const auto& key : snapshot.colorKeys)
        options.gradient.colors.push_back({key.time, key.color});
    for (const auto& key : snapshot.alphaKeys)
        options.gradient.alphas.push_back({key.time, key.alpha});
    std::stable_sort(options.gradient.colors.begin(), options.gradient.colors.end(),
        [](const UI::GradientColorKey& left, const UI::GradientColorKey& right) { return left.time < right.time; });
    std::stable_sort(options.gradient.alphas.begin(), options.gradient.alphas.end(),
        [](const UI::GradientAlphaKey& left, const UI::GradientAlphaKey& right) { return left.time < right.time; });
    options.mixed = mixed;
    options.linearColorSpace = property.metadata.gradientColorSpace == 1;
    options.control.disabled = !commit;
    options.control.readOnly = !commit;
    field->Synchronize(options);
    field->OnOpenEditor = [open = std::move(gradientPickerOpen), property, snapshot, mixed, commit,
        colorPickerOpen](const Maths::Vector2 anchor) mutable
    {
        if (!open)
            return;
        auto pickerValue = snapshot;
        pickerValue.colorSpace = property.metadata.gradientColorSpace;
        open(property.path.ToString(), anchor, property,
            meta::Variant(std::move(pickerValue)), mixed, commit, colorPickerOpen);
    };
    return field;
}

template<class Aggregate, class Number, std::size_t Count, class Getter, class Setter>
std::unique_ptr<UI::UIElement> AggregateField(const PropertyNode& property, const meta::Variant& value,
    const bool mixed, PropertyValueCommit commit, const std::array<std::string_view, Count>& labels,
    const size_t requestedColumns, Getter getter, Setter setter)
{
    const auto snapshot = value.GetValue<Aggregate>();
    const auto id = property.path.ToString();
    auto group = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id);
    const auto columns = (std::max)(size_t{1}, (std::min)(requestedColumns, Count));
    const auto rows = (Count + columns - 1u) / columns;
    for (std::size_t component = 0; component < Count; ++component)
    {
        const auto componentId = id + "/" + std::string(labels[component]);
        const auto current = getter(snapshot, component);
        const auto apply = [metadata = property.metadata, commit, snapshot, setter, component](const std::string_view text)
        {
            const auto number = EvaluateNumber<Number>(text, metadata);
            if (!number || !commit)
                return;
            auto next = snapshot;
            setter(next, component, *number);
            commit(meta::Variant(std::move(next)), 1ull << component);
        };
        const auto kind = std::is_integral_v<Number> ? UI::UIPropertyKind::Int : UI::UIPropertyKind::Float;
        auto field = EditablePropertyField(componentId, kind, UI::NumericField::FormatValue(current), mixed, false, apply, UI::ETextFieldCommitMode::Continuous);
        if (auto* row = dynamic_cast<UI::PropertyField*>(field.get()))
        {
            const auto caption = labels[component];
            const auto shortName = caption.find(' ') != std::string_view::npos ? caption.substr(caption.size() - 1u) :
                                   caption.size() > 3u                         ? caption.substr(0u, 1u) :
                                                                                 caption;
            row->SetLabel(std::string(shortName));
            row->SetTooltip(std::string(caption));
            row->SetAccessibilityLabel(property.displayName + " " + std::string(caption));
        }
        const auto column = component % columns;
        const auto rowIndex = component / columns;
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.anchorMin = {static_cast<float>(column) / static_cast<float>(columns),
            static_cast<float>(rowIndex) / static_cast<float>(rows)};
        layout.anchorMax = {static_cast<float>(column + 1u) / static_cast<float>(columns),
            static_cast<float>(rowIndex + 1u) / static_cast<float>(rows)};
        layout.offsetMax = {column + 1u == columns ? 0.0f : -2.0f, rowIndex + 1u == rows ? 0.0f : -2.0f};
        field->SetLayout(layout);
        group->AddChild(std::move(field));
    }
    return group;
}

std::string CharacterText(uint16_t value)
{
    if (value == 0u)
        return {};

    uint32_t scalar = value;
    if (scalar >= 0xD800u && scalar <= 0xDFFFu)
        scalar = 0xFFFDu;

    std::string text;
    if (scalar <= 0x7Fu)
        text.push_back(static_cast<char>(scalar));
    else if (scalar <= 0x7FFu)
    {
        text.push_back(static_cast<char>(0xC0u | (scalar >> 6u)));
        text.push_back(static_cast<char>(0x80u | (scalar & 0x3Fu)));
    }
    else
    {
        text.push_back(static_cast<char>(0xE0u | (scalar >> 12u)));
        text.push_back(static_cast<char>(0x80u | ((scalar >> 6u) & 0x3Fu)));
        text.push_back(static_cast<char>(0x80u | (scalar & 0x3Fu)));
    }
    return text;
}

bool TryParseCharacter(const std::string_view text, uint16_t& value)
{
    if (text.empty())
    {
        value = 0;
        return true;
    }

    const auto first = static_cast<uint8_t>(text[0]);
    uint32_t scalar = 0u;
    uint32_t minimum = 0u;
    size_t length = 0u;
    if (first <= 0x7Fu)
    {
        scalar = first;
        length = 1u;
    }
    else if (first >= 0xC2u && first <= 0xDFu)
    {
        scalar = first & 0x1Fu;
        minimum = 0x80u;
        length = 2u;
    }
    else if (first >= 0xE0u && first <= 0xEFu)
    {
        scalar = first & 0x0Fu;
        minimum = 0x800u;
        length = 3u;
    }
    else if (first >= 0xF0u && first <= 0xF4u)
    {
        scalar = first & 0x07u;
        minimum = 0x10000u;
        length = 4u;
    }
    else
        return false;

    if (text.size() != length)
        return false;
    for (size_t index = 1u; index < length; ++index)
    {
        const auto continuation = static_cast<uint8_t>(text[index]);
        if (continuation < 0x80u || continuation > 0xBFu)
            return false;
        scalar = (scalar << 6u) | (continuation & 0x3Fu);
    }

    if (scalar == 0u || scalar < minimum || scalar > 0xFFFFu ||
        (scalar >= 0xD800u && scalar <= 0xDFFFu))
    {
        return false;
    }
    value = static_cast<uint16_t>(scalar);
    return true;
}

}

namespace
{
std::unique_ptr<UI::UIElement> BuildInspectorValueFieldImpl(const PropertyNode& property,
                                                            const meta::Variant& value, bool mixed, PropertyValueCommit commit,
                                                            PropertyColorPickerOpen colorPickerOpen, PropertyGradientPickerOpen gradientPickerOpen,
                                                            PropertyObjectPickerOpen objectPickerOpen, PropertyCurveEditorOpen curveEditorOpen,
                                                            std::unique_ptr<UI::UIElement> objectIcon)
{
    const auto id = property.path.ToString();
    if (!value.IsValid()) return Display(id, property.diagnostic.empty() ? "Unavailable" : property.diagnostic);
    if (property.kind == InspectorPropertyKind::ObjectReference)
    {
        if (property.valueType == NLS_TYPEOF(Engine::ExposedReference))
        {
            if (property.readOnly || property.metadata.readOnly)
                commit = {};
            return ExposedReferenceField(property, value, mixed, std::move(commit));
        }
        if (property.readOnly || property.metadata.readOnly)
            commit = {};
        return ObjectReferenceField(property, value, mixed, std::move(commit), std::move(objectPickerOpen), std::move(objectIcon));
    }
    if (property.kind == InspectorPropertyKind::ManagedReference)
    {
        if (property.readOnly || property.metadata.readOnly)
            commit = {};
        return ManagedReferenceField(property, value, mixed, std::move(commit));
    }
    if (property.kind == InspectorPropertyKind::Boolean)
    {
        auto field = std::make_unique<UI::Toggle>(id);
        UI::ToggleOptions options;
        options.isOn = value.GetValue<bool>();
        options.isMixed = mixed;
        field->Synchronize(options);
        field->SetEnabled(!property.readOnly && !property.metadata.readOnly && static_cast<bool>(commit));
        if (!property.metadata.tooltip.empty())
            field->SetTooltip(property.metadata.tooltip);
        field->AddEventListener(UI::UIEventType::ValueChanged,
            [commit = std::move(commit)](UI::UIEvent& event)
            {
                if (!commit)
                    return;
                commit(meta::Variant(static_cast<const UI::Toggle&>(*event.target).IsOn()), ~0ull);
            });
        return field;
    }
    switch (property.kind)
    {
    case InspectorPropertyKind::String:
        return EditablePropertyField(id, UI::UIPropertyKind::String,
            value.GetValue<std::string>(), mixed, property.metadata.multiline,
            [commit = std::move(commit)](std::string_view text) {
                commit(meta::Variant(std::string(text)), ~0ull);
            }, property.metadata.delayed
                ? UI::ETextFieldCommitMode::SingleLine
                : UI::ETextFieldCommitMode::Continuous);
    case InspectorPropertyKind::Character:
        return EditablePropertyField(id, UI::UIPropertyKind::String,
            CharacterText(value.GetValue<uint16_t>()), mixed, false,
            [commit = std::move(commit)](const std::string_view text)
            {
                uint16_t character = 0u;
                if (TryParseCharacter(text, character))
                    commit(meta::Variant(character), ~0ull);
            }, UI::ETextFieldCommitMode::Continuous);
    case InspectorPropertyKind::Choice:
    case InspectorPropertyKind::Enum:
    case InspectorPropertyKind::Flags:
        return ChoiceField(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::SignedInteger8: return NumberField<int8_t>(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::UnsignedInteger8: return NumberField<uint8_t>(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::SignedInteger16: return NumberField<int16_t>(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::UnsignedInteger16: return NumberField<uint16_t>(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::SignedInteger32: return NumberField<int32_t>(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::UnsignedInteger32: return NumberField<uint32_t>(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::SignedInteger64: return NumberField<int64_t>(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::UnsignedInteger64: return NumberField<uint64_t>(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::Float: return NumberField<float>(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::Double: return NumberField<double>(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::Vector2:
        return Vector2ElementField(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::Vector3:
        if (property.metadata.colorUsage)
        {
            auto rgb = property;
            rgb.metadata.colorShowAlpha = false;
            const auto source = value.GetValue<Maths::Vector3>();
            PropertyValueCommit apply;
            if (commit)
                apply = [commit = std::move(commit)](meta::Variant next, uint64_t mask)
                {
                    const auto color = next.GetValue<Maths::Color>();
                    commit(meta::Variant(Maths::Vector3{color.r, color.g, color.b}), mask);
                };
            return ColorField(rgb, meta::Variant(Maths::Color{source.x, source.y, source.z, 1.0f}), mixed, std::move(apply), std::move(colorPickerOpen));
        }
        return Vector3ElementField(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::Vector4:
        return Vector4ElementField(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::Vector2Int:
        return Vector2IntElementField(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::Vector3Int:
        return Vector3IntElementField(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::Quaternion:
        return QuaternionField(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::Color:
        return ColorField(property, value, mixed, std::move(commit), std::move(colorPickerOpen));
    case InspectorPropertyKind::Hash128:
        return IdentifierField<NLS::Hash128>(property, mixed, value.GetValue<NLS::Hash128>().ToString(),
            std::move(commit), &NLS::Hash128::TryParse);
    case InspectorPropertyKind::Guid:
        return IdentifierField<NLS::Guid>(property, mixed, value.GetValue<NLS::Guid>().ToString(),
            std::move(commit), &NLS::Guid::TryParse);
    case InspectorPropertyKind::EntityId:
        return IdentifierField<Engine::EntityId>(property, mixed, value.GetValue<Engine::EntityId>().ToString(),
            std::move(commit), &Engine::EntityId::TryParse);
    case InspectorPropertyKind::LoadableObjectId:
        return LoadableObjectIdField(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::LoadableSceneId:
        return LoadableSceneIdField(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::Rect:
        return RectElementField(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::RectInt:
        return RectIntElementField(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::Bounds:
    {
        const std::array<std::string_view, 6> labels{
            "Center X", "Center Y", "Center Z", "Size X", "Size Y", "Size Z"};
        return AggregateField<Maths::Bounds, float, 6>(property, value, mixed, std::move(commit), labels, 3,
            [](const Maths::Bounds& bounds, const size_t index)
            {
                const auto& vector = index < 3u ? bounds.center : bounds.size;
                return vector.array[index % 3u];
            },
            [](Maths::Bounds& bounds, const size_t index, const float number)
            {
                auto& vector = index < 3u ? bounds.center : bounds.size;
                vector.array[index % 3u] = number;
            });
    }
    case InspectorPropertyKind::BoundsInt:
    {
        const std::array<std::string_view, 6> labels{
            "Position X", "Position Y", "Position Z", "Size X", "Size Y", "Size Z"};
        return AggregateField<Maths::BoundsInt, int32_t, 6>(property, value, mixed, std::move(commit), labels, 3,
            [](const Maths::BoundsInt& bounds, const size_t index)
            {
                const auto& vector = index < 3u ? bounds.position : bounds.size;
                const auto component = index % 3u;
                return component == 0u ? vector.x : component == 1u ? vector.y : vector.z;
            },
            [](Maths::BoundsInt& bounds, const size_t index, const int32_t number)
            {
                auto& vector = index < 3u ? bounds.position : bounds.size;
                const auto component = index % 3u;
                if (component == 0u) vector.x = number;
                else if (component == 1u) vector.y = number;
                else vector.z = number;
            });
    }
    case InspectorPropertyKind::BoundingSphere:
    {
        const std::array<std::string_view, 4> labels{"X", "Y", "Z", "Radius"};
        return AggregateField<Render::BoundingSphere, float, 4>(property, value, mixed, std::move(commit), labels, 4,
            [](const Render::BoundingSphere& sphere, const size_t index)
            {
                return index < 3u ? sphere.position.array[index] : sphere.radius;
            },
            [](Render::BoundingSphere& sphere, const size_t index, const float number)
            {
                if (index < 3u) sphere.position.array[index] = number;
                else sphere.radius = number;
            });
    }
    case InspectorPropertyKind::Matrix:
    {
        static constexpr std::array<std::string_view, 16> labels{
            "M00", "M01", "M02", "M03", "M10", "M11", "M12", "M13",
            "M20", "M21", "M22", "M23", "M30", "M31", "M32", "M33"};
        return AggregateField<Maths::Matrix4, float, 16>(property, value, mixed, std::move(commit), labels, 4,
            [](const Maths::Matrix4& matrix, const size_t index) { return matrix.data[index]; },
            [](Maths::Matrix4& matrix, const size_t index, const float number) { matrix.data[index] = number; });
    }
    case InspectorPropertyKind::LayerMask:
    {
        const auto& layers = TagLayerSettings::GetLayers();
        return BitMaskField<Engine::LayerMask>(property, value, mixed, std::move(commit),
            std::vector<std::string>(layers.begin(), layers.end()),
            [](const Engine::LayerMask& mask) { return mask.GetMask(); },
            [](Engine::LayerMask& mask, const uint32_t bits) { mask.SetMask(bits); });
    }
    case InspectorPropertyKind::RenderingLayerMask:
    {
        const auto& layers = TagLayerSettings::GetRenderingLayers();
        std::vector<std::string> options;
        options.reserve(32u);
        for (uint32_t index = 0u; index < 32u; ++index)
        {
            options.push_back(layers[index].empty()
                ? "Rendering Layer " + std::to_string(index)
                : layers[index]);
        }
        return BitMaskField<Engine::RenderingLayerMask>(property, value, mixed, std::move(commit),
            std::move(options),
            [](const Engine::RenderingLayerMask& mask) { return mask.value; },
            [](Engine::RenderingLayerMask& mask, const uint32_t bits) { mask.value = bits; });
    }
    case InspectorPropertyKind::ManagedReference:
        return ManagedReferenceField(property, value, mixed, std::move(commit));
    case InspectorPropertyKind::AnimationCurve:
        return AnimationCurveField(property, value, mixed, std::move(commit), std::move(curveEditorOpen));
    case InspectorPropertyKind::Gradient:
        return GradientField(property, value, mixed, std::move(commit),
            std::move(colorPickerOpen), std::move(gradientPickerOpen));
    default: return Display(id, mixed ? "Mixed" : value.ToString());
    }
}
}

std::unique_ptr<UI::UIElement> BuildInspectorValueField(const PropertyNode& property,
                                                        const meta::Variant& value, const bool mixed, PropertyValueCommit commit,
                                                        PropertyColorPickerOpen colorPickerOpen, PropertyGradientPickerOpen gradientPickerOpen,
                                                        PropertyObjectPickerOpen objectPickerOpen, PropertyCurveEditorOpen curveEditorOpen,
                                                        std::unique_ptr<UI::UIElement> objectIcon)
{
    const bool editable = !property.readOnly && !property.metadata.readOnly && static_cast<bool>(commit);
    if (!editable)
        commit = {};

    if (property.metadata.delayed && !SupportsDelayedCommit(property.kind))
        return Display(property.path.ToString(), "Use Delayed with float, int or string when using IMGUI.");

    auto field = BuildInspectorValueFieldImpl(
        property, value, mixed, std::move(commit), std::move(colorPickerOpen), std::move(gradientPickerOpen), std::move(objectPickerOpen), std::move(curveEditorOpen), std::move(objectIcon));
    if (field && !editable)
        UI::DisabledScope::Apply(*field);
    return field;
}

std::unique_ptr<UI::UIElement> BuildInspectorGradientPickerContent(const PropertyNode& property,
    const meta::Variant& value, const bool mixed, PropertyValueCommit commit,
    PropertyColorPickerOpen colorPickerOpen)
{
    if (!value.IsValid() || value.GetType() != NLS_TYPEOF(Engine::Gradient))
        return Display(property.path.ToString() + "/gradient-picker", "Gradient is unavailable.");
    return GradientEditorContents(property, value, mixed, std::move(commit), std::move(colorPickerOpen));
}

float GetInspectorValueFieldHeight(
    const PropertyNode& property, const meta::Variant& value, const bool canEdit)
{
    constexpr float fieldRowHeight = 18.0f;
    if (property.kind == InspectorPropertyKind::ManagedReference)
    {
        const bool editable = canEdit && !property.readOnly && !property.metadata.readOnly;
        if (!value.IsValid())
            return fieldRowHeight;
        if (property.valueState == PropertyValueState::Mixed)
            return fieldRowHeight * (editable ? 3.0f : 2.0f);
        const auto& reference = value.GetValue<Engine::ManagedReference>();
        if (reference.json.empty())
            return fieldRowHeight * (editable ? 3.0f : 2.0f);
        const auto parsed = ManagedReferenceJson::parse(reference.json, nullptr, false);
        if (parsed.is_discarded())
            return fieldRowHeight * (editable ? 5.0f : 2.0f);
        return fieldRowHeight * static_cast<float>(1u +
            ManagedReferenceJsonRows(parsed, 0u, editable) + (editable ? 1u : 0u));
    }
    if (property.metadata.multiline)
        return 72.0f;
    switch (property.kind)
    {
    case InspectorPropertyKind::ObjectReference:
        return property.valueType == NLS_TYPEOF(Engine::ExposedReference)
            ? fieldRowHeight * 2.0f
            : fieldRowHeight;
    case InspectorPropertyKind::Bounds:
    case InspectorPropertyKind::BoundsInt:
        return fieldRowHeight * 2.0f;
    case InspectorPropertyKind::Matrix:
        return fieldRowHeight * 4.0f;
    case InspectorPropertyKind::AnimationCurve:
        return fieldRowHeight;
    case InspectorPropertyKind::Gradient:
        return fieldRowHeight;
    default:
        (void)value;
        return fieldRowHeight;
    }
}
}
