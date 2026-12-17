#include "UI/Documents/UITreeReconciler.h"
#include "UI/Controls/RichText.h"
#include "UI/Controls/DisclosureArrow.h"
#include "UI/Controls/ColorField.h"
#include "UI/Controls/CurveEditor.h"
#include "UI/Controls/CurveField.h"
#include "UI/Controls/Dropdown.h"
#include "UI/Controls/EnumField.h"
#include "UI/Controls/GradientField.h"
#include "UI/Controls/ObjectField.h"
#include "UI/Controls/GenericMenuElement.h"
#include "UI/Controls/Image.h"
#include "UI/Controls/ListViewElement.h"
#include "UI/Controls/MinMaxSlider.h"
#include "UI/Controls/CategoryDropdownField.h"
#include "UI/Controls/EditorFields.h"
#include "UI/Controls/MultiColumnTreeView.h"
#include "UI/Controls/NodeCanvasElement.h"
#include "UI/Controls/NumericFields.h"
#include "UI/Controls/PopupField.h"
#include "UI/Controls/SliderInt.h"
#include "UI/Controls/StyleFields.h"
#include "UI/Controls/ToolbarBreadcrumbs.h"
#include "UI/Controls/ToolbarMenu.h"
#include "UI/Controls/ToolbarPopupSearchField.h"
#include "UI/Controls/TagLayerFields.h"
#include "UI/Controls/ValueFields.h"
#include "UI/Controls/PropertyField.h"
#include "UI/Controls/RemainingControls.h"
#include "UI/Controls/ScrollView.h"
#include "UI/Controls/Scroller.h"
#include "UI/Controls/Shape.h"
#include "UI/Controls/Slider.h"
#include "UI/Controls/TextField.h"
#include "UI/Controls/Toggle.h"

#include <algorithm>
#include <unordered_map>

namespace NLS::UI
{
namespace
{
    // What an element's own properties are, copied from `from` onto `into` when the two are matched.
    //
    // Neither geometry nor identity is copied. Identity is what matched them, so it already agrees. Geometry
    // is the layout engine's, and a stale rectangle copied onto a reused element is undone by the next
    // Calculate -- copying it would only make the frame in between read the old box.
    void CopyElementProperties(UIElement& from, UIElement& into, bool refreshDeclaredListeners)
    {
        // Reused scroll views retain the user's offset but must update their travel as their content changes.
        if (const auto* source = dynamic_cast<const ScrollView*>(&from))
        {
            if (auto* target = dynamic_cast<ScrollView*>(&into))
            {
                const auto offset = source->GetOptions().syncOffsetOnReconcile ? source->GetScrollOffset() : target->GetScrollOffset();
                if (source->UsesLayoutExtent())
                    target->SynchronizeToLayout(source->GetOptions());
                else
                    target->Synchronize(source->GetOptions());
                target->SetContentExtent(source->GetContentExtent());
                if (target->GetScrollOffset() != offset)
                    target->SetOffset(offset);
            }
        }
        // Type is not copied: a matched pair with different types is replaced rather than reused, so by the
        // time this runs the types agree.
        // A document node can carry several authored classes plus host-added state classes. Copying only the first
        // class makes state and component-specific NSS selectors disappear on the next rebuild (for example
        // `hub-icon-button project-view-button selected`). Keep the complete ordered class list in sync.
        if (into.GetClasses() != from.GetClasses())
        {
            into.ClearClasses();
            for (const auto& className : from.GetClasses())
                into.AddClass(className);
        }
        into.SetBindingPath(from.GetBindingPath());
        into.SetTooltip(from.GetTooltip());
        into.SetAccessibilityLabel(from.GetAccessibilityLabel());
        into.SetLayout(from.GetLayout());
        const auto& nextTransform = from.GetTransform();
        const auto& transform = into.GetTransform();
        if (transform.translation != nextTransform.translation || transform.scale != nextTransform.scale || transform.rotation != nextTransform.rotation)
            into.SetTransform(nextTransform);
        into.SetStyle(from.GetStyle());
        into.SetFont(from.GetFontAssetId(), from.GetFontPixelSize());
        if (const auto* source = dynamic_cast<const Label*>(&from))
            if (auto* target = dynamic_cast<Label*>(&into))
                target->SetMasked(source->IsMasked());

        const auto* richSource = dynamic_cast<const RichText*>(&from);
        auto* richTarget = dynamic_cast<RichText*>(&into);
        if (richSource && richTarget && !richSource->GetTextSpans().empty())
            richTarget->SetTextSpans(richSource->GetTextSpans());
        else
            into.SetText(from.GetText());
        into.SetValue(from.GetValue());
        if (auto* toggle = dynamic_cast<Toggle*>(&into))
        {
            if (const auto* source = dynamic_cast<const Toggle*>(&from))
                toggle->Synchronize(source->GetOptions());
        }
        else
            into.SetChecked(from.IsChecked());
        if (const auto* source = dynamic_cast<const DisclosureArrow*>(&from))
            if (auto* arrow = dynamic_cast<DisclosureArrow*>(&into))
                arrow->SetDirection(source->GetDirection());
        into.SetSelected(from.IsSelected());
        into.SetExpanded(from.IsExpanded());
        into.SetVisible(from.IsVisible());
        into.SetEnabled(from.GetStyle().enabled);
        into.SetInteractive(from.GetStyle().interactive);
        into.SetPickingMode(from.GetPickingMode());
        into.SetFocusable(from.IsFocusable());
        into.SetTabIndex(from.GetTabIndex());
        into.SetInlineStyleRule(from.GetInlineStyleRule());
        if (auto* source = dynamic_cast<Shape*>(&from))
            if (auto* target = dynamic_cast<Shape*>(&into))
            {
                target->TakeGeometryFrom(*source);
            }
        if (auto* source = dynamic_cast<Scroller*>(&from))
        {
            if (auto* target = dynamic_cast<Scroller*>(&into))
            {
                if (target->GetDirection() != source->GetDirection())
                    target->SetDirection(source->GetDirection());
                if (target->GetBoundScrollView())
                    target->RefreshFromScrollView();
                else
                {
                    auto listener = std::move(target->OnValueChanged);
                    target->OnValueChanged = {};
                    target->SetPageSize(source->GetPageSize());
                    target->SetFieldValue(source->GetValue());
                    target->OnValueChanged = refreshDeclaredListeners ? std::move(source->OnValueChanged) : std::move(listener);
                }
            }
        }
        if (auto* source = dynamic_cast<MinMaxSlider*>(&from))
        {
            if (auto* slider = dynamic_cast<MinMaxSlider*>(&into))
            {
                auto listener = std::move(slider->OnValueChanged);
                slider->OnValueChanged = {};
                if (slider->GetMinimum() != source->GetMinimum() || slider->GetMaximum() != source->GetMaximum())
                    slider->SetRange(source->GetMinimum(), source->GetMaximum());
                if (slider->GetDirection() != source->GetDirection())
                {
                    slider->SetDirection(source->GetDirection());
                    slider->MarkPaintDirty();
                }
                slider->SetStep(source->GetStep());
                slider->SetValues(source->GetLowValue(), source->GetHighValue());
                slider->OnValueChanged = refreshDeclaredListeners ? std::move(source->OnValueChanged) : std::move(listener);
            }
        }
        if (const auto* source = dynamic_cast<const Slider*>(&from))
        {
            if (auto* slider = dynamic_cast<Slider*>(&into))
                slider->Synchronize(source->GetOptions());
        }
        if (const auto* source = dynamic_cast<const PropertyField*>(&from))
        {
            if (auto* field = dynamic_cast<PropertyField*>(&into))
            {
                if (field->GetLabel() != source->GetLabel())
                    field->SetLabel(source->GetLabel());
                if (field->GetAxis() != source->GetAxis())
                    field->SetAxis(source->GetAxis());
                if (field->GetKind() != source->GetKind())
                    field->SetKind(source->GetKind());
                if (field->IsMixed() != source->IsMixed())
                    field->SetMixed(source->IsMixed());
                if (field->IsReadOnly() != source->IsReadOnly())
                    field->SetReadOnly(source->IsReadOnly());
            }
        }
        if (const auto* dropdown = dynamic_cast<const Dropdown*>(&from))
            if (auto* target = dynamic_cast<Dropdown*>(&into))
                (void)target->Synchronize(dropdown->GetOptions());
        if (const auto* enumField = dynamic_cast<const EnumField*>(&from))
        {
            if (auto* target = dynamic_cast<EnumField*>(&into))
            {
                target->Synchronize(enumField->GetOptions());
                // The callbacks themselves are plain members the generic sync cannot copy, and
                // the declaration's copy captures this frame's host state (revision-checked
                // commits): a retained element keeping the first frame's closure would commit
                // against a stale revision and be refused.
                target->OnSelectionChanged = enumField->OnSelectionChanged;
                target->OnItemToggled = enumField->OnItemToggled;
            }
        }
        if (const auto* colorField = dynamic_cast<const ColorField*>(&from))
        {
            if (auto* target = dynamic_cast<ColorField*>(&into))
            {
                target->Synchronize(colorField->GetOptions());
                target->OnColorChanged = colorField->OnColorChanged;
                target->OnOpenPicker = colorField->OnOpenPicker;
            }
        }
        if (const auto* objectField = dynamic_cast<const ObjectField*>(&from))
        {
            if (auto* target = dynamic_cast<ObjectField*>(&into))
            {
                target->Synchronize(objectField->GetOptions());
                target->OnOpenRequested = objectField->OnOpenRequested;
                target->OnPingRequested = objectField->OnPingRequested;
            }
        }
        if (const auto* curveField = dynamic_cast<const CurveField*>(&from))
        {
            if (auto* target = dynamic_cast<CurveField*>(&into))
            {
                target->Synchronize(curveField->GetOptions());
                target->OnOpenEditor = curveField->OnOpenEditor;
            }
        }
        if (const auto* gradientField = dynamic_cast<const GradientField*>(&from))
        {
            if (auto* target = dynamic_cast<GradientField*>(&into))
            {
                target->Synchronize(gradientField->GetOptions());
                target->OnOpenEditor = gradientField->OnOpenEditor;
            }
        }
        if (const auto* curveEditor = dynamic_cast<const CurveEditor*>(&from))
        {
            if (auto* target = dynamic_cast<CurveEditor*>(&into))
            {
                target->Synchronize(curveEditor->GetOptions());
                target->OnCurveChanged = curveEditor->OnCurveChanged;
                target->OnSelectionChanged = curveEditor->OnSelectionChanged;
            }
        }
        if (const auto* popupField = dynamic_cast<const PopupField*>(&from))
        {
            if (auto* target = dynamic_cast<PopupField*>(&into))
            {
                target->Synchronize(popupField->GetOptions());
                target->OnSelectionChanged = popupField->OnSelectionChanged;
            }
        }
        if (const auto* cursorField = dynamic_cast<const CursorField*>(&from))
        {
            if (auto* target = dynamic_cast<CursorField*>(&into))
            {
                target->Synchronize(cursorField->GetOptions());
                target->OnSelectionChanged = cursorField->OnSelectionChanged;
            }
        }
        if (const auto* fontField = dynamic_cast<const FontField*>(&from))
        {
            if (auto* target = dynamic_cast<FontField*>(&into))
            {
                target->Synchronize(fontField->GetOptions());
                target->OnSelectionChanged = fontField->OnSelectionChanged;
            }
        }
        if (const auto* loadableSceneIdField = dynamic_cast<const LoadableSceneIdField*>(&from))
        {
            if (auto* target = dynamic_cast<LoadableSceneIdField*>(&into))
            {
                target->Synchronize(loadableSceneIdField->GetOptions());
                target->OnSelectionChanged = loadableSceneIdField->OnSelectionChanged;
            }
        }
        if (const auto* loadableObjectIdField = dynamic_cast<const LoadableObjectIdField*>(&from))
        {
            if (auto* target = dynamic_cast<LoadableObjectIdField*>(&into))
            {
                target->Synchronize(loadableObjectIdField->GetOptions());
                target->OnSelectionChanged = loadableObjectIdField->OnSelectionChanged;
            }
        }
        if (const auto* fontDefinitionField = dynamic_cast<const FontDefinitionField*>(&from))
        {
            if (auto* target = dynamic_cast<FontDefinitionField*>(&into))
            {
                target->Synchronize(fontDefinitionField->GetOptions());
                target->OnValueChanged = fontDefinitionField->OnValueChanged;
            }
        }
        if (const auto* ratioField = dynamic_cast<const RatioField*>(&from))
        {
            if (auto* target = dynamic_cast<RatioField*>(&into))
            {
                target->Synchronize(ratioField->GetOptions());
                target->OnValueChanged = ratioField->OnValueChanged;
            }
        }
        if (const auto* animationIterationCountField = dynamic_cast<const AnimationIterationCountField*>(&from))
        {
            if (auto* target = dynamic_cast<AnimationIterationCountField*>(&into))
            {
                target->Synchronize(animationIterationCountField->GetOptions());
                target->OnValueChanged = animationIterationCountField->OnValueChanged;
            }
        }
        if (const auto* backgroundField = dynamic_cast<const BackgroundField*>(&from))
        {
            if (auto* target = dynamic_cast<BackgroundField*>(&into))
            {
                target->Synchronize(backgroundField->GetOptions());
                target->OnBackgroundChanged = backgroundField->OnBackgroundChanged;
                target->OnOpenEditor = backgroundField->OnOpenEditor;
            }
        }
        if (const auto* angleField = dynamic_cast<const AngleField*>(&from))
        {
            if (auto* target = dynamic_cast<AngleField*>(&into))
            {
                target->Synchronize(angleField->GetOptions());
                target->OnValueChanged = angleField->OnValueChanged;
            }
        }
        if (const auto* lengthField = dynamic_cast<const LengthField*>(&from))
        {
            if (auto* target = dynamic_cast<LengthField*>(&into))
            {
                target->Synchronize(lengthField->GetOptions());
                target->OnValueChanged = lengthField->OnValueChanged;
            }
        }
        if (const auto* timeValueField = dynamic_cast<const TimeValueField*>(&from))
        {
            if (auto* target = dynamic_cast<TimeValueField*>(&into))
            {
                target->Synchronize(timeValueField->GetOptions());
                target->OnValueChanged = timeValueField->OnValueChanged;
            }
        }
        if (const auto* scaleField = dynamic_cast<const ScaleField*>(&from))
        {
            if (auto* target = dynamic_cast<ScaleField*>(&into))
            {
                target->Synchronize(scaleField->GetOptions());
                target->OnValueChanged = scaleField->OnValueChanged;
            }
        }
        if (const auto* rotateField = dynamic_cast<const RotateField*>(&from))
        {
            if (auto* target = dynamic_cast<RotateField*>(&into))
            {
                target->Synchronize(rotateField->GetOptions());
                target->OnValueChanged = rotateField->OnValueChanged;
            }
        }
        if (const auto* translateField = dynamic_cast<const TranslateField*>(&from))
        {
            if (auto* target = dynamic_cast<TranslateField*>(&into))
            {
                target->Synchronize(translateField->GetOptions());
                target->OnValueChanged = translateField->OnValueChanged;
            }
        }
        if (const auto* toolbarMenu = dynamic_cast<const ToolbarMenu*>(&from))
            if (auto* target = dynamic_cast<ToolbarMenu*>(&into))
                target->Synchronize(*toolbarMenu);
        if (const auto* categoryField = dynamic_cast<const CategoryDropdownField*>(&from))
            if (auto* target = dynamic_cast<CategoryDropdownField*>(&into))
                target->Synchronize(*categoryField);
        if (const auto* popupSearch = dynamic_cast<const ToolbarPopupSearchField*>(&from))
            if (auto* target = dynamic_cast<ToolbarPopupSearchField*>(&into))
                target->Synchronize(*popupSearch);
        if (const auto* breadcrumbs = dynamic_cast<const ToolbarBreadcrumbs*>(&from))
            if (auto* target = dynamic_cast<ToolbarBreadcrumbs*>(&into))
                target->Synchronize(*breadcrumbs);
        if (const auto* nodeCanvas = dynamic_cast<const NodeCanvasElement*>(&from))
            if (auto* target = dynamic_cast<NodeCanvasElement*>(&into))
                target->Synchronize(*nodeCanvas);
        if (const auto* multiColumnTree = dynamic_cast<const MultiColumnTreeViewElement*>(&from))
            if (auto* target = dynamic_cast<MultiColumnTreeViewElement*>(&into))
                target->Synchronize(*multiColumnTree);
        if (const auto* sliderInt = dynamic_cast<const SliderInt*>(&from))
        {
            if (auto* target = dynamic_cast<SliderInt*>(&into))
            {
                target->SetRange(sliderInt->GetMinimum(), sliderInt->GetMaximum());
                target->SetSliderValue(sliderInt->GetSliderValue());
            }
        }
        if (const auto* floatField = dynamic_cast<const FloatField*>(&from))
        {
            if (auto* target = dynamic_cast<FloatField*>(&into))
            {
                target->Synchronize(floatField->GetOptions());
                target->OnValueChanged = floatField->OnValueChanged;
            }
        }
        if (const auto* integerField = dynamic_cast<const IntegerField*>(&from))
        {
            if (auto* target = dynamic_cast<IntegerField*>(&into))
            {
                target->Synchronize(integerField->GetOptions());
                target->OnValueChanged = integerField->OnValueChanged;
            }
        }
        if (const auto* doubleField = dynamic_cast<const DoubleField*>(&from))
        {
            if (auto* target = dynamic_cast<DoubleField*>(&into))
            {
                target->Synchronize(doubleField->GetOptions());
                target->OnValueChanged = doubleField->OnValueChanged;
            }
        }
        if (const auto* longField = dynamic_cast<const LongField*>(&from))
        {
            if (auto* target = dynamic_cast<LongField*>(&into))
            {
                target->Synchronize(longField->GetOptions());
                target->OnValueChanged = longField->OnValueChanged;
            }
        }
        if (const auto* unsignedIntegerField = dynamic_cast<const UnsignedIntegerField*>(&from))
        {
            if (auto* target = dynamic_cast<UnsignedIntegerField*>(&into))
            {
                target->Synchronize(unsignedIntegerField->GetOptions());
                target->OnValueChanged = unsignedIntegerField->OnValueChanged;
            }
        }
        if (const auto* unsignedLongField = dynamic_cast<const UnsignedLongField*>(&from))
        {
            if (auto* target = dynamic_cast<UnsignedLongField*>(&into))
            {
                target->Synchronize(unsignedLongField->GetOptions());
                target->OnValueChanged = unsignedLongField->OnValueChanged;
            }
        }
        if (const auto* vector2Field = dynamic_cast<const Vector2Field*>(&from))
        {
            if (auto* target = dynamic_cast<Vector2Field*>(&into))
            {
                target->Synchronize(vector2Field->GetOptions());
                target->OnValueChanged = vector2Field->OnValueChanged;
            }
        }
        if (const auto* vector3Field = dynamic_cast<const Vector3Field*>(&from))
        {
            if (auto* target = dynamic_cast<Vector3Field*>(&into))
            {
                target->Synchronize(vector3Field->GetOptions());
                target->OnValueChanged = vector3Field->OnValueChanged;
            }
        }
        if (const auto* vector4Field = dynamic_cast<const Vector4Field*>(&from))
        {
            if (auto* target = dynamic_cast<Vector4Field*>(&into))
            {
                target->Synchronize(vector4Field->GetOptions());
                target->OnValueChanged = vector4Field->OnValueChanged;
            }
        }
        if (const auto* vector2IntField = dynamic_cast<const Vector2IntField*>(&from))
        {
            if (auto* target = dynamic_cast<Vector2IntField*>(&into))
            {
                target->Synchronize(vector2IntField->GetOptions());
                target->OnValueChanged = vector2IntField->OnValueChanged;
            }
        }
        if (const auto* vector3IntField = dynamic_cast<const Vector3IntField*>(&from))
        {
            if (auto* target = dynamic_cast<Vector3IntField*>(&into))
            {
                target->Synchronize(vector3IntField->GetOptions());
                target->OnValueChanged = vector3IntField->OnValueChanged;
            }
        }
        if (const auto* rectField = dynamic_cast<const RectField*>(&from))
        {
            if (auto* target = dynamic_cast<RectField*>(&into))
            {
                target->Synchronize(rectField->GetOptions());
                target->OnValueChanged = rectField->OnValueChanged;
            }
        }
        if (const auto* rectIntField = dynamic_cast<const RectIntField*>(&from))
        {
            if (auto* target = dynamic_cast<RectIntField*>(&into))
            {
                target->Synchronize(rectIntField->GetOptions());
                target->OnValueChanged = rectIntField->OnValueChanged;
            }
        }
        if (const auto* tagField = dynamic_cast<const TagField*>(&from))
        {
            if (auto* target = dynamic_cast<TagField*>(&into))
            {
                target->Synchronize(tagField->GetOptions());
                target->OnSelectionChanged = tagField->OnSelectionChanged;
            }
        }
        if (const auto* layerField = dynamic_cast<const LayerField*>(&from))
        {
            if (auto* target = dynamic_cast<LayerField*>(&into))
            {
                target->Synchronize(layerField->GetOptions());
                target->OnSelectionChanged = layerField->OnSelectionChanged;
            }
        }
        if (const auto* layerMaskField = dynamic_cast<const LayerMaskField*>(&from))
        {
            if (auto* target = dynamic_cast<LayerMaskField*>(&into))
            {
                target->Synchronize(layerMaskField->GetOptions());
                target->OnMaskChanged = layerMaskField->OnMaskChanged;
            }
        }
        if (const auto* image = dynamic_cast<const Image*>(&from))
            if (auto* target = dynamic_cast<Image*>(&into))
                (void)target->Synchronize(image->GetOptions());
        if (const auto* field = dynamic_cast<const TextField*>(&from))
            if (auto* target = dynamic_cast<TextField*>(&into))
                target->Synchronize(field->GetText(), field->GetOptions());
        if (const auto* source = dynamic_cast<const GridViewControl*>(&from))
            if (auto* target = dynamic_cast<GridViewControl*>(&into))
                target->Synchronize(*source);
        if (const auto* source = dynamic_cast<const ListViewElement*>(&from))
            if (auto* target = dynamic_cast<ListViewElement*>(&into))
                target->Synchronize(*source);
        // A menu element references the menu its owner keeps across rebuilds. Copying that reference
        // is what lets the reused element draw the rebuilt declaration's menu instead of the one the
        // previous frame happened to name.
        if (const auto* source = dynamic_cast<const GenericMenuElement*>(&from))
            if (auto* target = dynamic_cast<GenericMenuElement*>(&into))
                target->Synchronize(*source);
        if (refreshDeclaredListeners)
            into.ReplaceDeclaredListeners(from);
    }

    // The identity to match on. An element with identity 0 cannot be matched -- every such element would
    // collide with every other -- so it is treated as new and replaced.
    uint64_t MatchKey(const UIElement& element)
    {
        return element.GetIdentity();
    }
}

UITreeReconciler::UITreeReconciler() = default;
UITreeReconciler::~UITreeReconciler() = default;

namespace
{
    // Reconciles the children lists of two elements, matching by identity.
    void ReconcileChildren(
        UIElement& existingParent,
        std::vector<std::unique_ptr<UIElement>> nextChildren,
        ReconcileReport& report, bool refreshDeclaredListeners)
    {
        // The existing children, indexed by identity, so matching is a lookup rather than a nested scan. A
        // rebuild of a thousand-row list against the previous thousand would otherwise be a million compares.
        //
        // Taken out of the parent first: an element still in the old list cannot be moved into the new one, and
        // the parent's list is rebuilt from the result at the end.
        std::vector<std::unique_ptr<UIElement>> previousChildren = existingParent.TakeChildren();

        std::unordered_map<uint64_t, std::unique_ptr<UIElement>> existingByIdentity;
        std::vector<std::unique_ptr<UIElement>> unmatchedExisting;

        for (auto& child : previousChildren)
        {
            const uint64_t key = MatchKey(*child);
            if (key != 0u)
                existingByIdentity.emplace(key, std::move(child));
            else
                unmatchedExisting.push_back(std::move(child));
        }

        std::vector<std::unique_ptr<UIElement>> result;
        result.reserve(nextChildren.size());

        for (auto& next : nextChildren)
        {
            const uint64_t key = MatchKey(*next);
            auto found = key != 0u ? existingByIdentity.find(key) : existingByIdentity.end();

            if (found == existingByIdentity.end())
            {
                // New. A reused element from the old list that no longer has a counterpart is dropped below;
                // this one enters as it was built.
                report.records.push_back({EReconcileAction::Added, next.get(), key});
                ++report.addedCount;
                result.push_back(std::move(next));
                continue;
            }

            auto existing = std::move(found->second);
            existingByIdentity.erase(found);

            // Type mismatch: a row that became a button is a different control, and reusing the row's object
            // for it would leave a button carrying a row's behaviour.
            // Strip buttons capture their owning strip and its option indices.
            if (existing->GetElementType() != next->GetElementType() || (refreshDeclaredListeners && next->GetElementType() == UIElementType::ButtonStripField))
            {
                report.records.push_back({EReconcileAction::Added, next.get(), key});
                ++report.addedCount;
                report.records.push_back({EReconcileAction::Removed, nullptr, key});
                ++report.removedCount;
                result.push_back(std::move(next));
                continue;
            }

            // Matched. Copy the properties, then reconcile its own children against the new ones.
            CopyElementProperties(*next, *existing, refreshDeclaredListeners);

            std::vector<std::unique_ptr<UIElement>> grandchildren = next->TakeChildren();
            ReconcileChildren(*existing, std::move(grandchildren), report, refreshDeclaredListeners);

            report.records.push_back({EReconcileAction::Updated, existing.get(), key});
            ++report.reusedCount;
            result.push_back(std::move(existing));
        }

        // Anything left in the index had no counterpart in the new subtree, so it is gone.
        for (auto& [key, orphan] : existingByIdentity)
        {
            report.records.push_back({EReconcileAction::Removed, nullptr, key});
            ++report.removedCount;
        }
        for (auto& orphan : unmatchedExisting)
        {
            report.records.push_back({EReconcileAction::Removed, nullptr, 0u});
            ++report.removedCount;
        }

        existingParent.SetChildren(std::move(result));
    }
}

ReconcileReport UITreeReconciler::Reconcile(UIElement& existing, std::unique_ptr<UIElement> next, bool refreshDeclaredListeners)
{
    ReconcileReport report;
    if (!next)
        return report;

    // The root is not replaced. The panel holds it, and a caller that kept a handle to it would lose the
    // element it refers to -- the point of reusing elements is that references into the tree survive.
    CopyElementProperties(*next, existing, refreshDeclaredListeners);

    // The new tree's children are what is reconciled; the existing root keeps its own identity and its place.
    // TakeChildren detaches them so they are not destroyed with `next`.
    std::vector<std::unique_ptr<UIElement>> nextChildren = next->TakeChildren();
    ReconcileChildren(existing, std::move(nextChildren), report, refreshDeclaredListeners);

    return report;
}
} // namespace NLS::UI
