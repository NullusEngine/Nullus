#include <gtest/gtest.h>

#include <UI/Events/FocusManager.h>
#include <UI/Events/KeyboardRouter.h>
#include <UI/Events/PointerRouter.h>

#include <UI/Controls/Dropdown.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/UIElement.h>
#include <UI/Core/UIEvent.h>
#include <UI/Events/UIInputRouter.h>
#include <UI/Events/UIWorldHitTest.h>

#include <memory>
#include <string>
#include <vector>

using namespace NLS::UI;

namespace
{
// Builds a root panel with two 40x40 buttons and a text field, laid out and ready to hit-test.
struct DemoTree
{
    std::unique_ptr<NLS::UI::UIElement> root;
    NLS::UI::UIElement* left = nullptr;
    NLS::UI::UIElement* right = nullptr;
    NLS::UI::UIElement* field = nullptr;
};

std::unique_ptr<NLS::UI::UIElement> MakeLeaf(UIElementType type, const char* name, float x, float y,
    float w, float h)
{
    std::unique_ptr<UIElement> element;
    if (type == UIElementType::TextField)
        element = std::make_unique<TextField>(name);
    else
        element = std::make_unique<UIElement>(type, name);
    UILayoutParams layout;
    // Absolute mode positions a leaf with offsetMin; there is no `position` field.
    layout.mode = UILayoutMode::Absolute;
    layout.offsetMin = { x, y };
    layout.size = { w, h };
    element->SetLayout(layout);

    element->SetFocusable(type != UIElementType::Panel);
    UIStyle style = element->GetStyle();
    style.visible = true;
    style.enabled = true;
    style.interactive = true;
    element->SetStyle(style);
    return element;
}

DemoTree BuildDemoTree()
{
    DemoTree tree;
    tree.root = std::make_unique<NLS::UI::UIElement>(UIElementType::Panel, "Root");
    UILayoutParams rootLayout;
    rootLayout.size = { 200.0f, 100.0f };
    rootLayout.mode = UILayoutMode::Overlay;
    tree.root->SetLayout(rootLayout);

    tree.left = &tree.root->AddChild(MakeLeaf(UIElementType::Button, "Left", 10.0f, 10.0f, 40.0f, 40.0f));
    tree.right = &tree.root->AddChild(MakeLeaf(UIElementType::Button, "Right", 60.0f, 10.0f, 40.0f, 40.0f));
    tree.field = &tree.root->AddChild(MakeLeaf(UIElementType::TextField, "Field", 10.0f, 60.0f, 120.0f, 30.0f));

    tree.root->Measure({ 200.0f, 100.0f });
    tree.root->LayoutWith({200.0f, 100.0f});
    return tree;
}

// Centre of a 40x40 leaf placed at (x,y) inside the root's coordinate space.
NLS::Maths::Vector2 CentreOf(float x, float y, float w, float h)
{
    return { x + w * 0.5f, y + h * 0.5f };
}
}

TEST(RouterParity, ValidatingPersistentFocusDoesNotRepeatFocusEvents)
{
    auto tree = BuildDemoTree();
    int gained = 0;
    tree.left->AddEventListener(UIEventType::FocusGained, [&](UIEvent&)
                                { ++gained; });
    FocusManager focus;
    ASSERT_TRUE(focus.SetFocus(tree.left));
    focus.Validate(*tree.root);
    EXPECT_EQ(focus.GetFocused(), tree.left);
    EXPECT_FALSE(focus.SetFocus(tree.left));
    EXPECT_EQ(gained, 1);
}

TEST(RouterParity, FocusRebindsOnlyToAUniqueSurvivingControl)
{
    auto first = BuildDemoTree();
    auto second = BuildDemoTree();
    FocusManager focus;
    ASSERT_TRUE(focus.SetFocus(first.left));
    first.root.reset();
    focus.Validate(*second.root);
    EXPECT_EQ(focus.GetFocused(), second.left);
    EXPECT_TRUE(second.left->IsFocused());

    auto ambiguous = BuildDemoTree();
    ambiguous.right->SetName("Left");
    second.root.reset();
    focus.Validate(*ambiguous.root);
    EXPECT_EQ(focus.GetFocused(), nullptr);
    EXPECT_FALSE(ambiguous.left->IsFocused());
    EXPECT_FALSE(ambiguous.right->IsFocused());
}

TEST(RouterParity, RebuildRebindsHoverPressAndCaptureToTheSurvivingControl)
{
    auto first = BuildDemoTree();
    auto second = BuildDemoTree();
    first.left->SetIdentity(42u);
    second.right->SetIdentity(42u);
    UIInputRouter router;
    router.SetRoot(first.root.get());
    const auto position = CentreOf(10.0f, 10.0f, 40.0f, 40.0f);
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerMove, position, 7u));
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, position, 7u));
    router.CapturePointer(7u, *first.left);
    int clicks = 0;
    second.right->AddEventListener(UIEventType::Click, [&](UIEvent&)
                                   { ++clicks; });
    first.root.reset();
    router.SetRoot(second.root.get());
    EXPECT_EQ(router.GetHoveredElement(), second.right);
    EXPECT_EQ(router.GetFocusedElement(), second.right);
    EXPECT_TRUE(second.right->IsHovered());
    EXPECT_TRUE(second.right->IsPressed());
    EXPECT_TRUE(router.HasPointerCapture(7u));
    EXPECT_TRUE(router.DispatchPointer(UIEventType::PointerUp, position, 7u));
    EXPECT_EQ(clicks, 1);
    EXPECT_FALSE(second.right->IsPressed());
    EXPECT_FALSE(router.HasPointerCapture());
    EXPECT_FALSE(router.HasPointerDown());
}

TEST(RouterParity, RemovedOrAmbiguousControlsLoseInputWithoutRedirectingClicks)
{
    auto first = BuildDemoTree();
    auto second = BuildDemoTree();
    second.right->SetName("Left");
    UIInputRouter router;
    router.SetRoot(first.root.get());
    const auto position = CentreOf(10.0f, 10.0f, 40.0f, 40.0f);
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerMove, position, 7u));
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, position, 7u));
    router.CapturePointer(7u, *first.left);
    router.CapturePointer(8u, *first.right);
    first.root.reset();
    router.SetRoot(second.root.get());
    EXPECT_EQ(router.GetFocusedElement(), nullptr);
    EXPECT_EQ(router.GetHoveredElement(), nullptr);
    EXPECT_FALSE(router.HasPointerCapture());
    EXPECT_FALSE(router.HasPointerDown());
    int clicks = 0;
    second.left->AddEventListener(UIEventType::Click, [&](UIEvent&)
                                  { ++clicks; });
    router.DispatchPointer(UIEventType::PointerUp, position, 7u);
    EXPECT_EQ(clicks, 0);
}

TEST(RouterParity, UnkeyedDropdownStaysOpenAndSelectsARowAcrossRebuilds)
{
    const auto build = []
    {
        auto root = MakeLeaf(UIElementType::Panel, "viewport", 0, 0, 200, 120);
        auto dropdown = std::make_unique<Dropdown>("resolution");
        dropdown->SetDropdownItems({"16:9", "4:3"});
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.size = {120.0f, 24.0f};
        dropdown->SetLayout(layout);
        root->AddChild(std::move(dropdown));
        root->LayoutWith({200.0f, 120.0f});
        return root;
    };
    auto root = build();
    UIInputRouter router;
    router.SetRoot(root.get());
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, {4.0f, 4.0f}));
    root = build();
    router.SetRoot(root.get());
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerUp, {4.0f, 4.0f}));
    root = build();
    router.SetRoot(root.get());
    auto* dropdown = dynamic_cast<Dropdown*>(router.GetFocusedElement());
    ASSERT_NE(dropdown, nullptr);
    ASSERT_TRUE(dropdown->IsOpen());
    const auto rect = dropdown->GetLayoutRect();
    const NLS::Maths::Vector2 row{rect.x + 4.0f, rect.y + rect.height * 2.5f};
    ASSERT_EQ(dropdown->HitTestSurfaceRow(row), 1);
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, row));
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerUp, row));
    EXPECT_EQ(dropdown->GetSelected(), 1);
    EXPECT_FALSE(dropdown->IsOpen());
    root = build();
    router.SetRoot(root.get());
    dropdown = dynamic_cast<Dropdown*>(router.GetFocusedElement());
    ASSERT_NE(dropdown, nullptr);
    EXPECT_FALSE(dropdown->IsOpen());
}

TEST(RouterParity, ConcurrentPointersKeepSeparatePressAndReleaseTargets)
{
    auto tree = BuildDemoTree();
    PointerRouter router;
    const auto left = CentreOf(10.0f, 10.0f, 40.0f, 40.0f);
    const auto right = CentreOf(60.0f, 10.0f, 40.0f, 40.0f);
    int leftClicks = 0;
    int rightClicks = 0;
    tree.left->AddEventListener(UIEventType::Click, [&](UIEvent&)
                                { ++leftClicks; });
    tree.right->AddEventListener(UIEventType::Click, [&](UIEvent&)
                                 { ++rightClicks; });
    tree.left->AddEventListener(UIEventType::PointerDown, [](UIEvent& event)
                                { event.requestPointerCapture = true; });
    tree.right->AddEventListener(UIEventType::PointerDown, [](UIEvent& event)
                                 { event.requestPointerCapture = true; });

    EXPECT_EQ(router.OnPointerDown(*tree.root, left, 1u).pressed, tree.left);
    EXPECT_EQ(router.OnPointerDown(*tree.root, right, 2u).pressed, tree.right);
    EXPECT_TRUE(router.OnPointerUp(*tree.root, left, 1u).clicked);
    EXPECT_EQ(router.GetPressed(), tree.right);
    EXPECT_TRUE(router.OnPointerUp(*tree.root, right, 2u).clicked);
    EXPECT_EQ(leftClicks, 1);
    EXPECT_EQ(rightClicks, 1);
}

TEST(RouterParity, TargetListenersCanCancelACompositionBeforeItMutatesTheField)
{
    auto tree = BuildDemoTree();
    PointerRouter pointer;
    KeyboardRouter keyboard;
    pointer.OnPointerDown(*tree.root, {40.0f, 70.0f});
    pointer.OnPointerUp(*tree.root, {40.0f, 70.0f});
    auto& focus = pointer.GetFocusManager();
    ASSERT_EQ(focus.GetFocused(), tree.field);
    int commits = 0;
    tree.field->AddEventListener(UIEventType::ImeCompositionCommit, [&](UIEvent& event)
                                 {
        if (++commits == 1)
            event.PreventDefault(); });

    const auto rejected = keyboard.OnImeCompositionCommit(focus, "rejected", 0u, 0u);
    EXPECT_TRUE(rejected.consumed);
    EXPECT_FALSE(rejected.textChanged);
    EXPECT_TRUE(tree.field->GetEditableText().empty());
    EXPECT_TRUE(keyboard.OnImeCompositionCommit(focus, "ab", 0u, 0u).textChanged);
    EXPECT_TRUE(keyboard.OnImeCompositionCommit(focus, "c", 1u, 0u).textChanged);
    EXPECT_EQ(tree.field->GetEditableText(), "ac");
    EXPECT_EQ(commits, 3);
}

TEST(RouterParity, TraversalSkipsDisabledControlsInBothDirections)
{
    auto tree = BuildDemoTree();
    tree.right->SetEnabled(false);
    FocusManager focus;
    ASSERT_TRUE(focus.SetFocus(tree.left));
    ASSERT_TRUE(focus.FocusNext(*tree.root));
    EXPECT_EQ(focus.GetFocused(), tree.field);
    ASSERT_TRUE(focus.FocusPrevious(*tree.root));
    EXPECT_EQ(focus.GetFocused(), tree.left);
}

TEST(RouterParity, P8_CancelInputDropsBothFocusAndCapture)
{
    DemoTree tree = BuildDemoTree();

    PointerRouter corePointer;
    auto& coreFocus = corePointer.GetFocusManager();
    corePointer.OnPointerDown(*tree.root, CentreOf(10.0f, 10.0f, 40.0f, 40.0f), 0u);
    EXPECT_EQ(corePointer.GetPressed(), tree.left);

    corePointer.Reset();
    EXPECT_EQ(corePointer.GetPressed(), nullptr) << "P8: UICore pointer reset drops the press";
    EXPECT_EQ(coreFocus.GetFocused(), nullptr);

    UIInputRouter engineRouter;
    engineRouter.SetRoot(tree.root.get());
    engineRouter.Focus(tree.left);
    engineRouter.CapturePointer(0u, *tree.left);
    engineRouter.CancelInput(true);
    EXPECT_EQ(engineRouter.GetFocusedElement(), nullptr) << "P8: UIInputRouter cancel clears focus";
    EXPECT_FALSE(engineRouter.HasPointerCapture()) << "P8: UIInputRouter cancel clears capture";

    EXPECT_EQ(corePointer.GetPressed(), nullptr);
    EXPECT_EQ(engineRouter.GetFocusedElement(), nullptr);
    EXPECT_EQ(coreFocus.GetFocused(), nullptr);
}

// --- P3 and P7: capabilities UICore does not have ---------------------------------------------

TEST(RouterParity, P3_MultiCanvasIsAbsentFromUICore)
{
    // UIInputRouter is driven by UIRuntimeService, which iterates registered canvases and filters
    // by target display. UICore has no canvas concept: PointerRouter takes a bare root.
    //
    // This is recorded as a known gap, not a failure: the spike's job is to size the adapter work
    // needed before any decision about retiring either router.
    GTEST_SKIP() << "P3 KNOWN GAP: UICore has no multi-canvas/display concept; "
        "UIInputRouter owns it via UIRuntimeService.";
}

TEST(RouterParity, P7_WorldSpaceRayHitTestExistsOnlyInEngineUI)
{
    // UIWorldHitTest provides ray-plane and ray-triangle intersection for world-space canvases.
    // UICore's PointerRouter is strictly 2D.
    const UIRay3 ray{ { 0.0f, 0.0f, 5.0f }, { 0.0f, 0.0f, -1.0f } };
    UIWorldHitResult result;
    const bool hit = IntersectWorldCanvasPlane(
        ray, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f },
        { 100.0f, 100.0f }, result);

    EXPECT_TRUE(hit) << "P7: engine world hit test resolves the ray against the canvas plane";
    EXPECT_GT(result.localPosition.x, -1.0f) << "P7 produces a canvas-local position";

    // There is no UICore equivalent, so the gap is recorded rather than asserted away.
    GTEST_SKIP() << "P7 KNOWN GAP: UICore has no world-space hit test; Engine/UI owns it.";
}
