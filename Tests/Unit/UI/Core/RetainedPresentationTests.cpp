#include "UI/Rendering/UIRenderCommandAdapter.h"
#include "UI/Rendering/UIRenderTreeManager.h"
#include "UI/Controls/TextField.h"
#include "UI/Events/UIInputRouter.h"

#include <gtest/gtest.h>
#include <vector>

namespace
{
using namespace NLS::UI;

TEST(RetainedPresentationTests, TriangleFanKeepsItsLocalIndicesAfterAQuad)
{
    UIDrawSnapshot source;
    source.AddQuad(0.0f, 0.0f, 80.0f, 40.0f, { 0.0f, 0.0f, 0.0f, 1.0f });
    source.AddFilledCircle({ 20.0f, 20.0f }, 10.0f, { 1.0f, 1.0f, 1.0f, 1.0f }, 12u);

    ASSERT_EQ(source.batches.size(), 2u);
    const auto& fan = source.batches.back();
    ASSERT_LT(fan.firstVertex, fan.vertexCount);
    const std::vector<uint32_t> expected(source.indices.begin() + fan.firstIndex, source.indices.end());

    UIRenderTreeManager tree;
    ASSERT_TRUE(tree.SetSnapshot(source));
    ASSERT_TRUE(tree.ProcessChanges());
    const auto& commands = tree.GetCommands().GetCommands();
    ASSERT_EQ(commands.size(), 2u);
    EXPECT_EQ(commands.back().indices, expected);
}

TEST(RetainedPresentationTests, CaretMovesChangeTheSignatureBeforeAnyBlink)
{
    TextField field("search");
    TextFieldOptions options;
    options.commitMode = ETextFieldCommitMode::Continuous;
    field.Synchronize("abcd", options);
    UILayoutParams layout;
    layout.size = { 240.0f, 28.0f };
    field.SetLayout(layout);
    field.LayoutWith({ 240.0f, 28.0f }, 1.0f);
    UIInputRouter input;
    input.SetRoot(&field);
    // The first press enters the field and selects the value; the second clears that selection
    // by placing the caret, so the frames below compare a plain caret rather than a range.
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, { 200.0f, 12.0f }));
    input.DispatchPointer(UIEventType::PointerUp, { 200.0f, 12.0f });
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, { 200.0f, 12.0f }));
    input.DispatchPointer(UIEventType::PointerUp, { 200.0f, 12.0f });
    ASSERT_FALSE(field.HasSelection());

    const auto frame = [&](uint64_t id)
    {
        UIDrawSnapshot source;
        source.frameId = id;
        field.BuildDrawSnapshot(source);
        UIRenderTreeManager tree;
        tree.SetSnapshot(source);
        tree.ProcessChanges();
        return BuildUIRenderCommandMetadata(tree.GetCommands(), { 240.0f, 28.0f },
            { 240.0f, 28.0f }, id);
    };
    const auto before = frame(1u);
    const float originalX = TextField::GetFocusedCaretClientRect().x;
    const auto unchanged = frame(2u);
    EXPECT_EQ(before->contentSignature, unchanged->contentSignature);
    // The caret sits at the end of the value; a left arrow moves it one character back.
    ASSERT_TRUE(input.DispatchKey(UIEventType::KeyDown, 37u));
    const auto after = frame(3u);
    EXPECT_LT(TextField::GetFocusedCaretClientRect().x, originalX);
    ASSERT_EQ(before->drawLists.size(), 1u);
    ASSERT_EQ(after->drawLists.size(), 1u);
    EXPECT_EQ(before->drawLists[0].commands.size(), after->drawLists[0].commands.size());
    EXPECT_NE(before->contentSignature, after->contentSignature)
        << "same command count must not suppress a caret-only repaint";
    EXPECT_TRUE(after->drawLists[0].vertices.empty())
        << "presentation metadata must keep geometry in the retained stream";

    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, { 9.0f, 12.0f }));
    const auto clicked = frame(4u);
    EXPECT_NE(after->contentSignature, clicked->contentSignature);
}

TEST(RetainedPresentationTests, SameSizedGeometryAndEffectChangesInvalidatePresentation)
{
    const auto frame = [](float x, float red, float blur)
    {
        UIDrawSnapshot source;
        source.AddQuad(x, 0.0f, x + 1.0f, 20.0f, { red, 1.0f, 1.0f, 1.0f });
        source.batches.back().effect.type = UIRenderEffectType::Blur;
        source.batches.back().effect.radius = blur;
        UIRenderTreeManager tree;
        tree.SetSnapshot(source);
        tree.ProcessChanges();
        return BuildUIRenderCommandMetadata(tree.GetCommands(), { 100.0f, 30.0f },
            { 150.0f, 45.0f }, 1u)->contentSignature;
    };
    const auto initial = frame(2.0f, 1.0f, 1.0f);
    EXPECT_EQ(initial, frame(2.0f, 1.0f, 1.0f));
    EXPECT_NE(initial, frame(3.0f, 1.0f, 1.0f));
    EXPECT_NE(initial, frame(2.0f, 0.5f, 1.0f));
    EXPECT_NE(initial, frame(2.0f, 1.0f, 2.0f));
}

TEST(RetainedPresentationTests, IdenticalContentAcrossFramesKeepsTheRetainedStream)
{
    UIRenderTreeManager tree;
    UIDrawSnapshot first;
    first.frameId = 1u;
    first.AddQuad(0.0f, 0.0f, 20.0f, 10.0f, { 0.2f, 0.4f, 0.6f, 1.0f });
    ASSERT_TRUE(tree.SetSnapshot(first));
    ASSERT_TRUE(tree.ProcessChanges());
    const uint32_t version = tree.GetVersion();
    const std::size_t commandCount = tree.GetCommandCount();

    // A new frame id with the same geometry is "a new frame with nothing to rebuild". It must not copy the snapshot
    // and rebuild the command stream, but it must still advance the frame id the caller sees.
    UIDrawSnapshot second = first;
    second.frameId = 2u;
    EXPECT_FALSE(tree.SetSnapshot(second));
    EXPECT_FALSE(tree.ProcessChanges());
    EXPECT_EQ(tree.GetVersion(), version);
    EXPECT_EQ(tree.GetCommandCount(), commandCount);
    EXPECT_EQ(tree.GetFrameId(), 2u);

    // One changed vertex is enough to require a rebuild.
    UIDrawSnapshot third = first;
    third.frameId = 3u;
    third.vertices.front().position[0] = 99.0f;
    ASSERT_TRUE(tree.SetSnapshot(third));
    ASSERT_TRUE(tree.ProcessChanges());
    EXPECT_GT(tree.GetVersion(), version);
}

TEST(RetainedPresentationTests, ChangingOnlyIndicesUpdatesTheRetainedGeometry)
{
    UIRenderTreeManager tree;
    UIDrawSnapshot source;
    source.frameId = 1u;
    source.AddQuad(0.0f, 0.0f, 20.0f, 10.0f, {1.0f, 0.0f, 0.0f, 1.0f});
    ASSERT_TRUE(tree.SetSnapshot(source));
    ASSERT_TRUE(tree.ProcessChanges());

    ++source.frameId;
    std::swap(source.indices[0], source.indices[1]);
    ASSERT_TRUE(tree.SetSnapshot(source));
    ASSERT_TRUE(tree.ProcessChanges());
    ASSERT_EQ(tree.GetCommandCount(), 1u);
    EXPECT_EQ(tree.GetCommands().GetCommands().front().indices, source.indices);
}
TEST(RetainedPresentationTests, ZIndexReordersSiblingPaintAndHitTest)
{
    UIElement root(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Overlay;
    rootLayout.size = { 100.0f, 100.0f };
    root.SetLayout(rootLayout);

    const auto makeChild = [](const char* name, const float red, const float green, const int32_t zIndex)
    {
        auto child = std::make_unique<UIElement>(UIElementType::Panel, name);
        UILayoutParams layout;
        layout.mode = UILayoutMode::Overlay;
        layout.size = { 20.0f, 20.0f };
        child->SetLayout(layout);
        UIStyle style;
        style.zIndex = zIndex;
        style.interactive = true;
        style.backgroundColor = { red, green, 0.0f, 1.0f };
        child->SetStyle(style);
        return child;
    };

    // Document order is higher then lower; z-index must put the lower one first on screen and last for a hit.
    root.AddChild(makeChild("higher", 1.0f, 0.0f, 1));
    root.AddChild(makeChild("lower", 0.0f, 1.0f, 0));

    root.LayoutWith({ 100.0f, 100.0f });
    UIDrawSnapshot snapshot;
    root.BuildDrawSnapshot(snapshot);

    ASSERT_GE(snapshot.batches.size(), 2u);
    const auto& first = snapshot.vertices[snapshot.batches[0].firstVertex].color;
    const auto& second = snapshot.vertices[snapshot.batches[1].firstVertex].color;
    EXPECT_FLOAT_EQ(first[1], 1.0f) << "the lower z-index element paints first";
    EXPECT_FLOAT_EQ(second[0], 1.0f) << "the higher z-index element paints last";

    UIElement* hit = root.HitTest({ 10.0f, 10.0f });
    ASSERT_NE(hit, nullptr);
    EXPECT_EQ(hit->GetName(), "higher")
        << "hit testing must walk the paint order backwards";
}
}
