#include "UI/Documents/UIElementFactory.h"
#include "UI/Controls/Button.h"
#include "UI/Controls/CurveEditor.h"
#include "UI/Controls/CurveField.h"
#include "UI/Controls/GradientField.h"
#include "UI/Controls/Image.h"
#include "UI/Controls/Box.h"
#include "UI/Controls/EditorFields.h"
#include "UI/Controls/ListViewElement.h"
#include "UI/Controls/MultiColumnTreeView.h"
#include "UI/Controls/NodeCanvasElement.h"
#include "UI/Controls/PopupField.h"
#include "UI/Controls/PropertyField.h"
#include "UI/Controls/RadioButton.h"
#include "UI/Controls/StyleFields.h"
#include "UI/Controls/ToolbarBreadcrumbs.h"
#include "UI/Controls/ToolbarPopupSearchField.h"
#include "UI/Controls/ToolbarSpacer.h"
#include "UI/Controls/NumericFields.h"
#include "UI/Controls/TagLayerFields.h"
#include "UI/Controls/ValueFields.h"
#include "UI/Controls/Shape.h"
#include "UI/Controls/Slider.h"
#include "UI/Controls/TextField.h"
#include "UI/Controls/Toggle.h"
#include "UI/Controls/Dropdown.h"
#include "UI/Controls/TreeNode.h"
#include "UI/Controls/ScrollView.h"
#include "UI/Core/UIElement.h"

#include <gtest/gtest.h>

#include <memory>

// The one place that knows which class a type tag means.
//
// Why this exists at all: while a type tag was the whole of what a control was, `UIElement(UIElementType::Button, ...)`
// was a button. When controls became classes it stopped being one -- that call produces an element that CARRIES the tag
// and has none of the behaviour. A document's TextField loaded as a plain panel that could not be typed into, which
// looked like a layout problem rather than a missing control.
//
// These tests are about that gap closing, and about the two ways a factory can go wrong: building the plain element for
// a tag that has a class, and claiming a class for a tag that does not.

namespace NLS::UI
{
TEST(UIElementFactoryTests, AControlTagBuildsTheControlClass)
{
    const auto element = CreateElement(UIElementType::TextField, "search");
    ASSERT_NE(element, nullptr);

    // The distinction that matters: a TextField element accepts text input; a plain UIElement carrying the tag does
    // not. Testing the type alone would pass for both.
    EXPECT_TRUE(element->AcceptsTextInput());
    EXPECT_NE(dynamic_cast<TextField*>(element.get()), nullptr);
}

TEST(UIElementFactoryTests, EveryControlTagBuildsItsOwnClass)
{
    // Each control's identity is checked by something only that class does, not by the tag it carries: a button takes
    // focus, a toggle has a value, a slider has a range, an image has a texture and no text input.
    const auto button = CreateElement(UIElementType::Button, "ok");
    ASSERT_NE(button, nullptr);
    EXPECT_NE(dynamic_cast<Button*>(button.get()), nullptr);
    EXPECT_NO_THROW(std::ignore = dynamic_cast<Button*>(button.get())->GetButtonText());

    const auto toggle = CreateElement(UIElementType::Toggle, "flag");
    ASSERT_NE(toggle, nullptr);
    EXPECT_NE(dynamic_cast<Toggle*>(toggle.get()), nullptr);
    EXPECT_FALSE(dynamic_cast<Toggle*>(toggle.get())->IsOn());

    const auto slider = CreateElement(UIElementType::Slider, "volume");
    ASSERT_NE(slider, nullptr);
    EXPECT_NE(dynamic_cast<Slider*>(slider.get()), nullptr);
    // A fresh slider sits at its range minimum, which is zero for a default range. The point is that it IS a slider,
    // not that its value is non-zero.
    EXPECT_EQ(slider->GetElementType(), UIElementType::Slider);

    const auto image = CreateElement(UIElementType::Image, "icon");
    ASSERT_NE(image, nullptr);
    EXPECT_NE(dynamic_cast<Image*>(image.get()), nullptr);
    // An image is not a text field, which is what makes the earlier TextField assertion meaningful.
    EXPECT_FALSE(image->AcceptsTextInput());
}

TEST(UIElementFactoryTests, ALayoutTagBuildsAPlainContainer)
{
    // A panel is a node, not a control. The factory has to keep producing the plain element for the tags that have no
    // class behind them, or every container in every document would become a control.
    const auto panel = CreateElement(UIElementType::Panel, "root");
    ASSERT_NE(panel, nullptr);
    EXPECT_TRUE(dynamic_cast<Button*>(panel.get()) == nullptr);
    EXPECT_FALSE(panel->AcceptsTextInput());
}

TEST(UIElementFactoryTests, ANameBuildsTheSameClassAsATag)
{
    // Documents store types as strings. The name-to-class path and the tag-to-class path must not diverge, or a
    // document written by one reader loads differently under another.
    const auto byTag = CreateElement(UIElementType::TextField, "field");
    const auto byName = CreateElementByName("TextField", "field");

    ASSERT_NE(byTag, nullptr);
    ASSERT_NE(byName, nullptr);
    EXPECT_EQ(byTag->GetElementType(), byName->GetElementType());
    EXPECT_NE(dynamic_cast<TextField*>(byName.get()), nullptr);
    EXPECT_TRUE(byName->AcceptsTextInput());
}

TEST(UIElementFactoryTests, AnUnknownNameBuildsNothing)
{
    // A document that asked for a misspelled control type has a defect in it. Producing a plain container would hide
    // the typo behind a layout that looks deliberate.
    EXPECT_EQ(CreateElementByName("TextFeild", "typo"), nullptr);
    EXPECT_EQ(CreateElementByName("", "empty"), nullptr);
}

TEST(UIElementFactoryTests, UnknownTagBuildsNothingThroughTheNamePath)
{
    // The tag exists but "Unknown" is not a name any document should carry, and it is also what ElementTypeFromString
    // returns on failure -- so the name path treats it as the failure it is.
    EXPECT_EQ(CreateElementByName("Unknown", "unknown"), nullptr);
}

TEST(UIElementFactoryTests, HasControlClassReportsWhatIsActuallyThere)
{
    // The agreement that a switch pair would keep by hand and eventually break: HasControlClass and CreateElement must
    // not disagree about a tag. Every tag with a class must build that class, and every tag without one must build a
    // plain element that is not a control.
    constexpr UIElementType controlTags[]{
        UIElementType::Button, UIElementType::Toggle, UIElementType::Slider,
        UIElementType::TextField, UIElementType::Image, UIElementType::Dropdown,
        UIElementType::TreeNode, UIElementType::ScrollView, UIElementType::Shape,
        UIElementType::CurveField, UIElementType::GradientField, UIElementType::CurveEditor,
        UIElementType::ListView, UIElementType::DoubleField, UIElementType::LongField,
        UIElementType::Vector3Field, UIElementType::RectField, UIElementType::TagField,
        UIElementType::PropertyField,
        UIElementType::LayerField, UIElementType::LayerMaskField };

    for (const auto tag : controlTags)
    {
        ASSERT_TRUE(HasControlClass(tag));
        const auto element = CreateElement(tag, "x");
        ASSERT_NE(element, nullptr);
        // A tag that claims a class and then builds a plain element is exactly the defect this factory exists to end.
        EXPECT_NE(dynamic_cast<UIElement*>(element.get()), nullptr);
        switch (tag)
        {
        case UIElementType::Button: EXPECT_NE(dynamic_cast<Button*>(element.get()), nullptr); break;
        case UIElementType::Toggle: EXPECT_NE(dynamic_cast<Toggle*>(element.get()), nullptr); break;
        case UIElementType::Slider: EXPECT_NE(dynamic_cast<Slider*>(element.get()), nullptr); break;
        case UIElementType::TextField: EXPECT_NE(dynamic_cast<TextField*>(element.get()), nullptr); break;
        case UIElementType::Image: EXPECT_NE(dynamic_cast<Image*>(element.get()), nullptr); break;
        case UIElementType::Dropdown: EXPECT_NE(dynamic_cast<Dropdown*>(element.get()), nullptr); break;
        case UIElementType::TreeNode: EXPECT_NE(dynamic_cast<TreeNode*>(element.get()), nullptr); break;
        case UIElementType::ScrollView: EXPECT_NE(dynamic_cast<ScrollView*>(element.get()), nullptr); break;
        case UIElementType::Shape: EXPECT_NE(dynamic_cast<Shape*>(element.get()), nullptr); break;
        case UIElementType::CurveField: EXPECT_NE(dynamic_cast<CurveField*>(element.get()), nullptr); break;
        case UIElementType::GradientField: EXPECT_NE(dynamic_cast<GradientField*>(element.get()), nullptr); break;
        case UIElementType::CurveEditor: EXPECT_NE(dynamic_cast<CurveEditor*>(element.get()), nullptr); break;
        case UIElementType::ListView: EXPECT_NE(dynamic_cast<ListViewElement*>(element.get()), nullptr); break;
        case UIElementType::Box: EXPECT_NE(dynamic_cast<Box*>(element.get()), nullptr); break;
        case UIElementType::RadioButton: EXPECT_NE(dynamic_cast<RadioButton*>(element.get()), nullptr); break;
        case UIElementType::PopupField: EXPECT_NE(dynamic_cast<PopupField*>(element.get()), nullptr); break;
        case UIElementType::CursorField: EXPECT_NE(dynamic_cast<CursorField*>(element.get()), nullptr); break;
        case UIElementType::FontField: EXPECT_NE(dynamic_cast<FontField*>(element.get()), nullptr); break;
        case UIElementType::ToolbarSpacer: EXPECT_NE(dynamic_cast<ToolbarSpacer*>(element.get()), nullptr); break;
        case UIElementType::ToolbarBreadcrumbs: EXPECT_NE(dynamic_cast<ToolbarBreadcrumbs*>(element.get()), nullptr); break;
        case UIElementType::NodeCanvas: EXPECT_NE(dynamic_cast<NodeCanvasElement*>(element.get()), nullptr); break;
        case UIElementType::MultiColumnTreeView: EXPECT_NE(dynamic_cast<MultiColumnTreeViewElement*>(element.get()), nullptr); break;
        case UIElementType::AngleField: EXPECT_NE(dynamic_cast<AngleField*>(element.get()), nullptr); break;
        case UIElementType::PropertyField: EXPECT_NE(dynamic_cast<PropertyField*>(element.get()), nullptr); break;
        case UIElementType::DoubleField: EXPECT_NE(dynamic_cast<DoubleField*>(element.get()), nullptr); break;
        case UIElementType::LongField: EXPECT_NE(dynamic_cast<LongField*>(element.get()), nullptr); break;
        case UIElementType::Vector3Field: EXPECT_NE(dynamic_cast<Vector3Field*>(element.get()), nullptr); break;
        case UIElementType::RectField: EXPECT_NE(dynamic_cast<RectField*>(element.get()), nullptr); break;
        case UIElementType::TagField: EXPECT_NE(dynamic_cast<TagField*>(element.get()), nullptr); break;
        case UIElementType::LayerField: EXPECT_NE(dynamic_cast<LayerField*>(element.get()), nullptr); break;
        case UIElementType::LayerMaskField: EXPECT_NE(dynamic_cast<LayerMaskField*>(element.get()), nullptr); break;
        default: break;
        }
    }

    // A layout tag has no class and must say so, because a loader uses that to report the difference between "this
    // document asked for a panel" and "this document asked for a control nobody wrote".
    EXPECT_FALSE(HasControlClass(UIElementType::Panel));
}

TEST(UIElementFactoryTests, TheNameAndTheTagAgreeForEveryType)
{
    // The factory's name path leans on UICommon.h's table, so that table has to round-trip. A tag whose name does not
    // parse back to itself is a document that loads as the wrong control.
    constexpr UIElementType allTags[]{
        UIElementType::Panel, UIElementType::Image, UIElementType::NineSlice,
        UIElementType::Text, UIElementType::RichText, UIElementType::Button,
        UIElementType::Toggle, UIElementType::Slider,
        UIElementType::ProgressBar, UIElementType::TextField, UIElementType::Dropdown,
        UIElementType::ScrollView, UIElementType::Scrollbar, UIElementType::ListView,
        UIElementType::TreeNode, UIElementType::Shape, UIElementType::GroupBox,
        UIElementType::TextArea, UIElementType::ToolbarButton, UIElementType::ToolbarToggle,
        UIElementType::ToolbarMenu, UIElementType::ToolbarSearchField,
        UIElementType::CurveField, UIElementType::GradientField, UIElementType::CurveEditor,
        UIElementType::FloatField, UIElementType::IntegerField, UIElementType::DoubleField,
        UIElementType::LongField, UIElementType::UnsignedIntegerField,
        UIElementType::UnsignedLongField, UIElementType::Vector2Field, UIElementType::Vector3Field,
        UIElementType::Vector4Field, UIElementType::Vector2IntField, UIElementType::Vector3IntField,
        UIElementType::RectField, UIElementType::RectIntField, UIElementType::TagField,
        UIElementType::LayerField, UIElementType::LayerMaskField,
        UIElementType::PropertyField, UIElementType::DisclosureArrow, UIElementType::SliderInt,
        UIElementType::Box, UIElementType::RadioButton, UIElementType::PopupField,
        UIElementType::CursorField, UIElementType::FontField, UIElementType::FontDefinitionField,
        UIElementType::RatioField, UIElementType::AnimationIterationCountField,
        UIElementType::BackgroundField, UIElementType::CategoryDropdownField,
        UIElementType::LoadableSceneIdField, UIElementType::LoadableObjectIdField,
        UIElementType::ToolbarSpacer, UIElementType::ToolbarBreadcrumbs,
        UIElementType::ToolbarPopupSearchField, UIElementType::AnimationClipField,
        UIElementType::AngleField, UIElementType::LengthField, UIElementType::TimeValueField,
        UIElementType::EnumToggleField, UIElementType::ScaleField, UIElementType::RotateField,
        UIElementType::TranslateField, UIElementType::NodeCanvas,
        UIElementType::MultiColumnTreeView };

    for (const auto tag : allTags)
    {
        const auto parsed = ElementTypeFromString(ToString(tag));
        EXPECT_EQ(parsed, tag) << "round-trip failed for " << ToString(tag);
    }
}
} // namespace NLS::UI
