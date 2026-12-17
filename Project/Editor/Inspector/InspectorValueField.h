#pragma once

#include "Inspector/InspectorTypes.h"
#include "UI/Controls/CurveControl.h"

#include <Math/Vector2.h>
#include <functional>
#include <memory>

namespace NLS::UI { class UIElement; }

namespace NLS::Editor
{
using PropertyValueCommit = std::function<void(meta::Variant, uint64_t componentMask)>;
using PropertyColorPickerOpen = std::function<void(std::string propertyPath,
    NLS::Maths::Vector2 anchor, meta::Variant value, bool mixed, bool showAlpha,
    bool hdr, PropertyValueCommit commit)>;
using PropertyGradientPickerOpen = std::function<void(std::string propertyPath,
    NLS::Maths::Vector2 anchor, const PropertyNode& property, meta::Variant value,
    bool mixed, PropertyValueCommit commit, PropertyColorPickerOpen colorPickerOpen)>;
// Opens the searchable object picker owned by the host. A host that does not provide this keeps
// the inline dropdown fallback in the value field.
using PropertyObjectPickerOpen = std::function<void(std::string propertyPath,
    NLS::Maths::Vector2 anchor, const PropertyNode& property, meta::Variant value,
    bool mixed, PropertyValueCommit commit)>;
// Opens the curve editor window owned by the host, bound to one property's curve. The window
// reports whole-curve edits through `onChanged`; the host converts back to the property type and
// commits there, so undo grouping stays with the property system. A host that does not provide
// this keeps the field as a preview only.
using PropertyCurveEditorOpen = std::function<void(std::string propertyPath,
    const PropertyNode& property, UI::CurveData curve, bool mixed,
    std::function<void(const UI::CurveData&)> onChanged)>;

// Builds the field from a presentation node and a value snapshot. The owner
// supplies the write boundary, so the control never retains a target pointer.
std::unique_ptr<UI::UIElement> BuildInspectorValueField(const PropertyNode& property,
                                                        const meta::Variant& value, bool mixed, PropertyValueCommit commit,
                                                        PropertyColorPickerOpen colorPickerOpen = {},
                                                        PropertyGradientPickerOpen gradientPickerOpen = {},
                                                        PropertyObjectPickerOpen objectPickerOpen = {},
                                                        PropertyCurveEditorOpen curveEditorOpen = {},
                                                        std::unique_ptr<UI::UIElement> objectIcon = {});
std::unique_ptr<UI::UIElement> BuildInspectorGradientPickerContent(const PropertyNode& property,
    const meta::Variant& value, bool mixed, PropertyValueCommit commit,
    PropertyColorPickerOpen colorPickerOpen = {});
[[nodiscard]] float GetInspectorValueFieldHeight(
    const PropertyNode& property, const meta::Variant& value, bool canEdit = true);
}
