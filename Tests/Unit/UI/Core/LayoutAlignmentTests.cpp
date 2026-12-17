#include "UI/Core/UIElement.h"
#include "UI/Layout/UICommon.h"

#include <gtest/gtest.h>

#include <memory>

namespace
{
using namespace NLS::UI;

TEST(LayoutAlignmentTests, JustifyCenterPlacesTheStackInTheMiddle)
{
    UIElement root(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Horizontal;
    rootLayout.align = UIAlign::Start;
    rootLayout.justify = UIJustify::Center;
    rootLayout.size = { 200.0f, 100.0f };
    root.SetLayout(rootLayout);

    auto child = std::make_unique<UIElement>(UIElementType::Panel, "child");
    UILayoutParams childLayout;
    childLayout.size = { 50.0f, 20.0f };
    child->SetLayout(childLayout);
    auto* childRaw = child.get();
    root.AddChild(std::move(child));

    root.LayoutWith({ 200.0f, 100.0f });
    EXPECT_NEAR(childRaw->GetLayoutRect().x, 75.0f, 1.0f);
}

TEST(LayoutAlignmentTests, AlignSelfEndMovesTheChildToTheCrossAxisEnd)
{
    UIElement root(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Horizontal;
    rootLayout.align = UIAlign::Start;
    rootLayout.size = { 200.0f, 100.0f };
    root.SetLayout(rootLayout);

    auto child = std::make_unique<UIElement>(UIElementType::Panel, "child");
    UILayoutParams childLayout;
    childLayout.size = { 50.0f, 20.0f };
    childLayout.alignSelf = UIAlignSelf::End;
    child->SetLayout(childLayout);
    auto* childRaw = child.get();
    root.AddChild(std::move(child));

    root.LayoutWith({ 200.0f, 100.0f });
    EXPECT_NEAR(childRaw->GetLayoutRect().y, 80.0f, 1.0f);
}

TEST(LayoutAlignmentTests, WrapStartsANewRow)
{
    UIElement root(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Horizontal;
    rootLayout.wrap = UIFlexWrap::Wrap;
    rootLayout.size = { 200.0f, 100.0f };
    root.SetLayout(rootLayout);

    auto first = std::make_unique<UIElement>(UIElementType::Panel, "first");
    UILayoutParams childLayout;
    childLayout.size = { 120.0f, 20.0f };
    first->SetLayout(childLayout);
    auto second = std::make_unique<UIElement>(UIElementType::Panel, "second");
    second->SetLayout(childLayout);
    auto* secondRaw = second.get();
    root.AddChild(std::move(first));
    root.AddChild(std::move(second));

    root.LayoutWith({ 200.0f, 100.0f });
    EXPECT_GE(secondRaw->GetLayoutRect().y, 20.0f);
}
}

TEST(LayoutAlignmentTests, EmitsGeometryChangedOnlyWhenTheRectChanges)
{
    UIElement root(UIElementType::Panel, "root");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.size = { 100.0f, 50.0f };
    root.SetLayout(layout);

    int changes = 0;
    NLS::Maths::Rect lastNew{};
    root.AddEventCallback(UIEventClass::GeometryChanged, [&](EventBase& event)
    {
        ++changes;
        lastNew = static_cast<GeometryChangedEvent&>(event).newRect;
    }, false);

    root.LayoutWith({ 100.0f, 50.0f });
    EXPECT_EQ(changes, 1);
    EXPECT_FLOAT_EQ(lastNew.width, 100.0f);
    root.LayoutWith({ 100.0f, 50.0f });
    EXPECT_EQ(changes, 1);

    layout.size = { 120.0f, 60.0f };
    root.SetLayout(layout);
    root.LayoutWith({ 120.0f, 60.0f });
    EXPECT_EQ(changes, 2);
}
