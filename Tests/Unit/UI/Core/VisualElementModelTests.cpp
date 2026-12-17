#include "UI/Core/UIElement.h"
#include "UI/Core/VisualElement.h"
#include "UI/Layout/UICommon.h"
#include "UI/Core/UIScheduler.h"
#include "UI/Core/UQuery.h"

#include <gtest/gtest.h>

#include <memory>

namespace
{
using namespace NLS::UI;

TEST(VisualElementModel, ClassListIsAdditiveAndRemovable)
{
    UIElement element(UIElementType::Panel, "element");
    element.SetClassName("base");
    EXPECT_TRUE(element.HasClass("base"));
    EXPECT_EQ(element.GetClassName(), "base");

    element.AddClass("wide");
    element.AddClass("wide");
    EXPECT_TRUE(element.HasClass("wide"));
    EXPECT_EQ(element.GetClasses().size(), 2u);

    EXPECT_TRUE(element.RemoveClass("wide"));
    EXPECT_FALSE(element.HasClass("wide"));
    element.ClearClasses();
    EXPECT_TRUE(element.GetClasses().empty());
    EXPECT_TRUE(element.GetClassName().empty());
}

TEST(VisualElementModel, PickingModeIgnoreRemovesTheElementFromHitTesting)
{
    UIElement root(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.size = { 100.0f, 100.0f };
    root.SetLayout(rootLayout);
    root.SetInteractive(false);

    auto child = std::make_unique<UIElement>(UIElementType::Panel, "child");
    UILayoutParams childLayout;
    childLayout.size = { 20.0f, 20.0f };
    child->SetLayout(childLayout);
    child->SetInteractive(true);
    auto* childRaw = child.get();
    root.AddChild(std::move(child));
    root.LayoutWith({ 100.0f, 100.0f });

    EXPECT_EQ(root.HitTest({ 10.0f, 10.0f }), childRaw);
    childRaw->SetPickingMode(UIPickingMode::Ignore);
    EXPECT_EQ(root.HitTest({ 10.0f, 10.0f }), nullptr);
}

TEST(VisualElementModel, InteractiveSeedsFocusableAndTheModelCarriesTooltipAndUsageHints)
{
    UIElement element(UIElementType::Button, "button");
    EXPECT_FALSE(element.IsFocusable());
    element.SetInteractive(true);
    EXPECT_TRUE(element.IsFocusable());
    element.SetFocusable(false);
    EXPECT_FALSE(element.IsFocusable());

    element.SetTooltip("hint");
    EXPECT_EQ(element.GetTooltip(), "hint");
    element.SetUsageHints(UIUsageHints::DynamicTransform | UIUsageHints::DynamicColor);
    EXPECT_EQ(static_cast<uint32_t>(element.GetUsageHints() & UIUsageHints::DynamicTransform), 1u);
    EXPECT_EQ(static_cast<uint32_t>(element.GetUsageHints() & UIUsageHints::DynamicColor), 8u);

    VisualElement* alias = &element;
    EXPECT_EQ(alias, &element);
}
}

TEST(VisualElementModel, SchedulerRunsOnceRepeatsAndCancels)
{
    UIScheduler scheduler;
    int once = 0;
    int repeated = 0;
    const auto onceHandle = scheduler.ScheduleOnce(0.5, [&once] { ++once; });
    const auto repeatHandle = scheduler.ScheduleRepeating(1.0, [&repeated] { ++repeated; });
    EXPECT_NE(onceHandle, 0u);
    EXPECT_NE(repeatHandle, 0u);

    scheduler.Update(0.4);
    EXPECT_EQ(once, 0);
    scheduler.Update(0.2);
    EXPECT_EQ(once, 1);
    EXPECT_EQ(repeated, 0);

    scheduler.Update(1.0);
    EXPECT_EQ(repeated, 1);
    EXPECT_EQ(scheduler.GetPendingCount(), 1u);
    EXPECT_TRUE(scheduler.Cancel(repeatHandle));
    EXPECT_EQ(scheduler.GetPendingCount(), 0u);

    UIElement element(UIElementType::Panel, "scheduled");
    element.GetScheduler().ScheduleOnce(0.0, [] {});
    EXPECT_EQ(element.GetScheduler().GetPendingCount(), 1u);
}

TEST(VisualElementModel, QueryFiltersByTypeNameAndClass)
{
    UIElement root(UIElementType::Panel, "root");
    auto first = std::make_unique<UIElement>(UIElementType::Button, "alpha");
    first->AddClass("primary");
    auto second = std::make_unique<UIElement>(UIElementType::Button, "beta");
    auto third = std::make_unique<UIElement>(UIElementType::Panel, "alpha");
    auto* firstRaw = first.get();
    auto* thirdRaw = third.get();
    root.AddChild(std::move(first));
    root.AddChild(std::move(second));
    root.AddChild(std::move(third));

    EXPECT_EQ(UQuery(root).Name("alpha").First(), firstRaw);
    EXPECT_EQ(UQuery(root).ClassName("primary").First(), firstRaw);
    EXPECT_EQ(UQuery(root).Type(UIElementType::Button).Count(), 2u);
    EXPECT_EQ(UQuery(root).Type(UIElementType::Panel).Name("alpha").First(), thirdRaw);
    EXPECT_EQ(UQuery(root).Name("missing").First(), nullptr);
}

TEST(VisualElementModel, TransformPropagationComposesParentAndChild)
{
    UIElement root(UIElementType::Panel, "root");
    UITransform2D rootTransform;
    rootTransform.translation = { 10.0f, 20.0f };
    rootTransform.scale = { 2.0f, 2.0f };
    root.SetTransform(rootTransform);

    auto child = std::make_unique<UIElement>(UIElementType::Panel, "child");
    UITransform2D childTransform;
    childTransform.translation = { 5.0f, 5.0f };
    child->SetTransform(childTransform);
    auto* childRaw = child.get();
    root.AddChild(std::move(child));

    root.PropagateRenderData();
    const auto& world = childRaw->GetRenderData().worldTransform;
    EXPECT_FLOAT_EQ(world.translation.x, 20.0f);
    EXPECT_FLOAT_EQ(world.translation.y, 30.0f);
    EXPECT_FLOAT_EQ(world.scale.x, 2.0f);
    EXPECT_FLOAT_EQ(world.scale.y, 2.0f);
}

TEST(VisualElementModel, AccessibilityRoleLabelAndHintAreModelState)
{
    UIElement element(UIElementType::Button, "ok");
    element.SetAccessibilityRole(UIAccessibilityRole::Button);
    element.SetAccessibilityLabel("Confirm");
    element.SetAccessibilityHint("Activates the action");
    EXPECT_EQ(element.GetAccessibilityRole(), UIAccessibilityRole::Button);
    EXPECT_EQ(element.GetAccessibilityLabel(), "Confirm");
    EXPECT_EQ(element.GetAccessibilityHint(), "Activates the action");
}
