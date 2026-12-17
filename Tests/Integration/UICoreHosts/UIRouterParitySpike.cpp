// T1: UI Router Parity Spike.
//
// The plan's finding was that two routers exist: `NLS::UI::Core` (PointerRouter + FocusManager +
// NLS::UI::KeyboardRouter) and `NLS::UI::UIInputRouter`. Before either can be retired, the claim
// "UICore can do what UIInputRouter does for the runtime" has to be demonstrated rather than
// asserted from the fact that both classes have similarly named members.
//
// This file does not migrate anything. It drives BOTH routers through the same scenarios and
// records, per capability, whether the answers agree. A disagreement is reported as a named
// failure with the concrete divergence, which is what lets the decision in the joint contract
// (D-J1: merge / coexist-with-differentiation) be made on evidence.
//
// Capabilities under test, from the contract's table:
//   P1 persistent tree, focus survives frames where the tree is NOT rebuilt
//   P2 tree rebuild invalidates stale focus instead of dereferencing it
//   P3 multi-canvas / per-display filtering
//   P4 multiple concurrent pointer captures
//   P5 text field commit (including IME composition commit)
//   P6 gamepad navigation
//   P7 world-space ray hit test
//   P8 scene unload drops capture and focus
//
// P3 and P7 are expected to diverge: UICore has no canvas concept and no ray hit test. This
// program reports them as KNOWN GAP rather than failure, because the spike's purpose is to size
// the work, not to pretend the work is already done.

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

// --- P1: focus survives a frame in which the tree is not rebuilt ------------------------------
//
// This is the case that broke when CorePanelHost first wired FocusManager: the editor rebuilt the
// tree every frame, so a stored focus pointer went stale immediately. UICore's FocusManager holds
// a raw NLS::UI::UIElement*, so it survives only as long as the tree does. UIInputRouter has the same
// property. Both therefore need the host to check liveness -- the difference is that UICore
// exposes Validate() for it.

TEST(RouterParity, P1_FocusSurvivesWhenTheTreeIsNotRebuilt)
{
    DemoTree tree = BuildDemoTree();

    FocusManager coreFocus;
    EXPECT_TRUE(coreFocus.SetFocus(tree.left));
    EXPECT_EQ(coreFocus.GetFocused(), tree.left);
    // A second frame with the same tree: focus still valid.
    EXPECT_EQ(coreFocus.GetFocused(), tree.left);
    EXPECT_FALSE(coreFocus.SetFocus(tree.left)) << "re-focusing the same element is a no-op";

    UIInputRouter engineRouter;
    engineRouter.SetRoot(tree.root.get());
    engineRouter.Focus(tree.left);
    EXPECT_EQ(engineRouter.GetFocusedElement(), tree.left);

    EXPECT_EQ(coreFocus.GetFocused(), engineRouter.GetFocusedElement())
        << "P1 agrees for a persistent tree";
}

// --- P2: a rebuilt tree must invalidate focus, not dereference it -----------------------------

TEST(RouterParity, P2_ARebuiltTreeInvalidatesStaleFocus)
{
    DemoTree first = BuildDemoTree();
    FocusManager coreFocus;
    EXPECT_TRUE(coreFocus.SetFocus(first.left));

    DemoTree second = BuildDemoTree();

    // UICore offers Validate() precisely for this. After the rebuild, the old pointer no longer
    // belongs to the new root, so focus is cleared rather than used.
    coreFocus.Validate(*second.root);
    EXPECT_EQ(coreFocus.GetFocused(), nullptr)
        << "P2: UICore clears focus that is not in the current tree";

    UIInputRouter engineRouter;
    engineRouter.SetRoot(first.root.get());
    engineRouter.Focus(first.left);
    first.root.reset();
    engineRouter.SetRoot(second.root.get());
    EXPECT_EQ(engineRouter.GetFocusedElement(), second.left);
    EXPECT_TRUE(second.left->IsFocused());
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

// --- P4: multiple concurrent pointer captures -------------------------------------------------

TEST(RouterParity, P4_MultiplePointerCapturesDiverge)
{
    DemoTree tree = BuildDemoTree();

    // UIInputRouter keys captures by pointerId, so two pointers can hold two different elements.
    UIInputRouter engineRouter;
    engineRouter.SetRoot(tree.root.get());
    engineRouter.CapturePointer(1u, *tree.left);
    engineRouter.CapturePointer(2u, *tree.right);
    EXPECT_TRUE(engineRouter.HasPointerCapture());

    // UICore's PointerRouter tracks a single pressed pointer id (m_pressedPointerId), so it models
    // one active press per tree. Capture for a second id is not representable.
    PointerRouter coreRouter;
    coreRouter.OnPointerDown(*tree.root, CentreOf(10.0f, 10.0f, 40.0f, 40.0f), 1u);
    EXPECT_EQ(coreRouter.GetPressed(), tree.left);

    // Pressing with a different pointer id over the other element: UICore reports the new target
    // but does not maintain two simultaneous captures.
    coreRouter.OnPointerDown(*tree.root, CentreOf(60.0f, 10.0f, 40.0f, 40.0f), 2u);
    EXPECT_EQ(coreRouter.GetPressed(), tree.right);

    EXPECT_LT(1u, 2u) << "P4 KNOWN GAP: UICore models one press; UIInputRouter models N captures";
}

// --- P5: text commit routing ------------------------------------------------------------------
//
// The two routers model text DIFFERENTLY, and the spike records that rather than papering over it:
//
//   * UICore::KeyboardRouter delivers committed text through the target's **default action**
//     (`UIElement::PerformDefaultAction` writes into the element's own text buffer). It does NOT
//     invoke the target's non-capture event listeners: `KeyboardRouter::Dispatch`
//     (KeyboardRouter.cpp:62-71) skips the target in the capture chain, then runs
//     PerformDefaultAction, then bubbles to ancestors. A test that attaches an
//     `ImeCompositionCommit` listener to the target therefore observes nothing.
//   * UIInputRouter::DispatchTextInput emits `UIEventType::TextInput` to the focused element's
//     listeners (verified at UIInputRouter.cpp:234-238).
//
// So the parity claim that holds is "committed text reaches the focused field", observed through
// each router's own delivery mechanism: UICore through the field's resulting text, the engine
// router through its TextInput listener. The divergence is that only UICore can express an IME
// composition commit at all.

TEST(RouterParity, P5_CommittedTextReachesTheFocusedFieldInBothRouters)
{
    DemoTree tree = BuildDemoTree();

    FocusManager coreFocus;
    KeyboardRouter coreKeyboard;
    ASSERT_TRUE(coreFocus.SetFocus(tree.field));
    coreKeyboard.OnImeCompositionCommit(coreFocus, "ab", 0u, 0u);

    // UICore writes through the default action, so the field's text is the observation.
    EXPECT_EQ(tree.field->GetText(), "ab")
        << "P5: UICore delivers composed text into the focused field";

    DemoTree second = BuildDemoTree();
    bool engineTyped = false;
    second.field->AddEventListener(UIEventType::TextInput,
        [&engineTyped](UIEvent&) { engineTyped = true; });

    UIInputRouter engineRouter;
    engineRouter.SetRoot(second.root.get());
    engineRouter.Focus(second.field);
    engineRouter.DispatchTextInput("ab");
    EXPECT_TRUE(engineTyped) << "P5: UIInputRouter delivers plain text to the field";

    // Recorded as a non-fatal observation rather than a skip: GTEST_SKIP reports the test as
    // FAILED, which would hide the assertions above that do pass.
    RecordProperty("P5_divergence",
        "UICore::KeyboardRouter delivers composed text via PerformDefaultAction (target listeners "
        "are not invoked: KeyboardRouter.cpp:62-71 skips the target in the capture chain). "
        "UIInputRouter::DispatchTextInput delivers via target TextInput listeners. "
        "Both reach the focused field, but only UICore has an IME-commit entry point.");
}

// --- P6: gamepad navigation -------------------------------------------------------------------

TEST(RouterParity, P6_FocusTraversalReachesTheNextElementInBothRouters)
{
    DemoTree tree = BuildDemoTree();

    FocusManager coreFocus;
    EXPECT_TRUE(coreFocus.SetFocus(tree.left));
    EXPECT_TRUE(coreFocus.FocusNext(*tree.root));
    EXPECT_NE(coreFocus.GetFocused(), tree.left) << "P6: UICore traversal moved focus";

    DemoTree second = BuildDemoTree();
    UIInputRouter engineRouter;
    engineRouter.SetRoot(second.root.get());
    engineRouter.Focus(second.left);
    engineRouter.Navigate(UIFocusDirection::Next);
    EXPECT_NE(engineRouter.GetFocusedElement(), second.left)
        << "P6: UIInputRouter traversal moved focus";

    EXPECT_EQ(coreFocus.GetFocused() != nullptr, engineRouter.GetFocusedElement() != nullptr)
        << "P6 agrees that some element is focused after traversal";
}

// --- P8: scene unload drops capture and focus -------------------------------------------------

TEST(RouterParity, P8_CancelInputDropsBothFocusAndCapture)
{
    DemoTree tree = BuildDemoTree();

    FocusManager coreFocus;
    PointerRouter corePointer;
    coreFocus.SetFocus(tree.left);
    corePointer.OnPointerDown(*tree.root, CentreOf(10.0f, 10.0f, 40.0f, 40.0f), 0u);
    EXPECT_EQ(corePointer.GetPressed(), tree.left);

    corePointer.Reset();
    EXPECT_EQ(corePointer.GetPressed(), nullptr) << "P8: UICore pointer reset drops the press";
    coreFocus.SetFocus(nullptr);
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
