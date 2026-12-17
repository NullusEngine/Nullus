#include "UI/Rendering/UIRenderCommandAdapter.h"
#include "UI/Rendering/UIRenderTreeManager.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

TEST(RenderCommandAdapterTests, MetadataTracksGeometryAndRenderStateIndependentlyOfFrameAndOwner)
{
    UIRenderCommandList commands;
    UIRenderCommand triangle;
    triangle.vertices.resize(3u);
    triangle.indices = {0u, 1u, 2u};
    commands.Add(std::move(triangle));
    auto& command = commands.MutableCommands().front();
    uint64_t frame = 0u;
    const auto signature = [&]()
    {
        return BuildUIRenderCommandMetadata(commands, {160.0f, 90.0f}, {320.0f, 180.0f}, ++frame)->contentSignature;
    };
    const auto initial = signature();
    command.renderKey = 42u;
    EXPECT_EQ(signature(), initial);
    command.vertices.back().position[0] = 5.0f;
    const auto moved = signature();
    EXPECT_NE(moved, initial);
    command.indices.back() = 0u;
    const auto indexed = signature();
    EXPECT_NE(indexed, moved);
    command.sortKey = 1ull << 40u;
    const auto sorted = signature();
    EXPECT_NE(sorted, indexed);
    command.clipTextureIndex = 3u;
    const auto clipped = signature();
    EXPECT_NE(clipped, sorted);
    command.effect.type = UIRenderEffectType::DropShadow;
    const auto shadow = signature();
    EXPECT_NE(shadow, clipped);
    command.effect.color[3] = 0.25f;
    EXPECT_NE(signature(), shadow);
}

TEST(RenderCommandAdapterTests, MetadataTracksViewportTextureClippingAndStencilChanges)
{
    UIRenderCommandList commands;
    UIRenderCommand triangle;
    triangle.vertices.resize(3u);
    triangle.indices = {0u, 1u, 2u};
    commands.Add(std::move(triangle));
    auto& command = commands.MutableCommands().front();
    NLS::Maths::Vector2 size{160.0f, 90.0f};
    NLS::Maths::Vector2 pixels{320.0f, 180.0f};
    const auto signature = [&]()
    {
        return BuildUIRenderCommandMetadata(commands, size, pixels, 1u)->contentSignature;
    };
    uint64_t previous = signature();
    const auto expectChange = [&]()
    {
        const auto next = signature();
        EXPECT_NE(previous, next);
        previous = next;
    };
    size.x *= 2.0f;
    pixels.x *= 2.0f;
    expectChange();
    pixels.y *= 2.0f;
    expectChange();
    command.textureId = 42u;
    expectChange();
    command.textureGeneration = 2u;
    expectChange();
    command.clip.bottom = 15.0f;
    expectChange();
    command.shaderInfoIndex = 1u;
    expectChange();
    command.maskStackIndex = 0u;
    expectChange();
    command.stencilWriteRef = 1u;
    expectChange();
    command.stencilClear = true;
    expectChange();
}

TEST(RenderCommandAdapterTests, MetadataNormalizesFontAliasesAndIgnoresEmptyCommands)
{
    UIRenderCommandList commands;
    UIRenderCommand triangle;
    triangle.vertices.resize(3u);
    triangle.indices = {0u, 1u, 2u};
    commands.Add(std::move(triangle));
    const auto metadata = [&]()
    {
        return BuildUIRenderCommandMetadata(commands, {160.0f, 90.0f}, {160.0f, 90.0f}, 1u, {42u, 1u});
    };
    const auto initial = metadata();
    ASSERT_EQ(initial->drawLists.size(), 1u);
    ASSERT_EQ(initial->drawLists.front().commands.size(), 1u);
    const auto& output = initial->drawLists.front().commands.front();
    EXPECT_TRUE(output.usesFontAtlas);
    EXPECT_EQ(output.textureId.value, MakeUiFontAtlasTextureId(0u));
    EXPECT_EQ(output.textureId.generation, 1u);
    commands.Add({});
    commands.MutableCommands().front().textureId = 42u;
    EXPECT_EQ(initial->contentSignature, metadata()->contentSignature);
    commands.MutableCommands().front().textureId = MakeUiFontAtlasTextureId(2u);
    const auto page = metadata();
    EXPECT_NE(initial->contentSignature, page->contentSignature);
    EXPECT_EQ(page->drawLists.front().commands.front().textureId.value, MakeUiFontAtlasTextureId(2u));
}

TEST(RenderCommandAdapterTests, PreparedDrawSignatureTracksClipTableAndEffectChanges)
{
    UiDrawDataSnapshot snapshot;
    auto& command = snapshot.drawLists.emplace_back().commands.emplace_back();
    command.elementCount = 3u;
    const auto signature = [&]
    { return ComputeUiDrawDataContentSignature(snapshot); };
    const auto initial = signature();
    command.clipTextureIndex = 2u;
    const auto clipped = signature();
    EXPECT_NE(clipped, initial);
    command.effect.type = UIRenderEffectType::DropShadow;
    const auto shadow = signature();
    EXPECT_NE(shadow, clipped);
    command.effect.color[3] = 0.25f;
    EXPECT_NE(signature(), shadow);
}

TEST(RenderCommandAdapterTests, CommandsBecomeDrawCommandsWithOffsetsAndTexture)
{
    UIDrawSnapshot snapshot;
    snapshot.frameId = 3u;
    snapshot.viewportWidth = 200u;
    snapshot.viewportHeight = 100u;
    snapshot.dpiScale = 2.0f;
    snapshot.AddQuad(0.0f, 0.0f, 10.0f, 10.0f, { 1.0f, 1.0f, 1.0f, 1.0f });
    snapshot.AddQuad(10.0f, 0.0f, 20.0f, 10.0f, { 1.0f, 0.0f, 0.0f, 1.0f }, NLS::UI::UIClipIndexNone, 42u, 1u);

    UIRenderTreeManager manager;
    ASSERT_TRUE(manager.SetSnapshot(snapshot));
    ASSERT_TRUE(manager.ProcessChanges());
    const auto drawData = AdaptUIRenderCommands(manager.GetCommands(), manager.GetTextRuns(),
        3u, 200u, 100u, 2.0f);

    ASSERT_NE(drawData, nullptr);
    ASSERT_EQ(drawData->drawLists.size(), 1u);
    EXPECT_EQ(drawData->drawLists[0].commands.size(), manager.GetCommandCount());
    EXPECT_EQ(drawData->totalVertexCount, manager.GetCommands().GetCommands()[0].vertices.size() +
        manager.GetCommands().GetCommands()[1].vertices.size());
    EXPECT_EQ(drawData->drawLists[0].commands[1].vertexOffset, 4u);
    ASSERT_TRUE(drawData->drawLists[0].commands[1].textureId.IsValid());
    EXPECT_EQ(drawData->drawLists[0].commands[1].textureId.value, 42u);
    EXPECT_FLOAT_EQ(drawData->framebufferScale[0], 2.0f);
}

TEST(RenderCommandAdapterTests, UntexturedCommandsSampleTheReservedWhiteTexel)
{
    UIDrawSnapshot snapshot;
    snapshot.AddQuad(0.0f, 0.0f, 10.0f, 10.0f, { 0.0f, 0.0f, 1.0f, 1.0f });
    UIRenderTreeManager manager;
    ASSERT_TRUE(manager.SetSnapshot(snapshot));
    ASSERT_TRUE(manager.ProcessChanges());

    UIRenderCommandAdaptOptions options;
    options.whitePixelUv = { 0.25f, 0.25f };
    const auto drawData = AdaptUIRenderCommands(manager.GetCommands(), manager.GetTextRuns(),
        0u, 100u, 100u, 1.0f, options);
    ASSERT_NE(drawData, nullptr);
    ASSERT_FALSE(drawData->drawLists.empty());
    ASSERT_FALSE(drawData->drawLists[0].vertices.empty());
    EXPECT_FLOAT_EQ(drawData->drawLists[0].vertices[0].uv[0], 0.25f);
    EXPECT_FLOAT_EQ(drawData->drawLists[0].vertices[0].uv[1], 0.25f);
}
}

TEST(RenderCommandAdapterTests, PreservesThePerVertexSdfFlag)
{
    UIRenderCommandList commands;
    UIRenderCommand command;
    UIDrawVertex vertex;
    vertex.position[0] = 1.0f;
    vertex.sdf = 1.0f;
    command.vertices.push_back(vertex);
    command.indices = { 0u };
    commands.Add(std::move(command));
    const auto snapshot = AdaptUIRenderCommands(commands, {}, 1u, 16u, 16u, 1.0f);
    ASSERT_NE(snapshot, nullptr);
    ASSERT_EQ(snapshot->totalVertexCount, 1u);
    EXPECT_FLOAT_EQ(snapshot->drawLists[0].vertices[0].sdf, 1.0f);
}
