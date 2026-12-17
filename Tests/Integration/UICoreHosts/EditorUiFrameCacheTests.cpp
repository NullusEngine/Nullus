#include "UI/EditorUiFrameCache.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;
using NLS::Editor::EditorUiFrameCache;
using NLS::Render::RHIUiCommandStreamSnapshot;

std::shared_ptr<const RHIUiCommandStreamSnapshot> GetStream(const UiDrawDataSnapshot& snapshot)
{
    return std::static_pointer_cast<const RHIUiCommandStreamSnapshot>(snapshot.commandStream);
}

TEST(EditorUiFrameCacheTests, ContiguousGlyphsShareADrawWithoutChangingDocumentGeometry)
{
    EditorUiFrameCache cache;
    UIDrawSnapshot frame;
    frame.frameId = 1u;
    const auto addGlyph = [&](float x, uint32_t page, uint64_t sortKey)
    {
        frame.AddTexturedQuad(x, 0, x + 8, 12, {0, 0}, {1, 1}, {1, 1, 1, 1}, UIClipIndexNone, MakeUiFontAtlasTextureId(page), sortKey, 2u);
    };
    addGlyph(0, 0, 5);
    addGlyph(8, 0, 5);
    addGlyph(16, 1, 5);
    addGlyph(24, 1, 6);
    frame.AddQuad(32, 0, 40, 12, {1, 0, 0, 1});
    addGlyph(40, 1, 6);

    const auto published = cache.Build(frame, {64, 32}, {64, 32}, 1u, {}, {});
    const auto stream = GetStream(*published);
    const auto& draws = stream->commands.GetCommands();
    ASSERT_EQ(draws.size(), 5u);
    EXPECT_EQ(frame.batches.size(), 6u);
    EXPECT_EQ(frame.indices[6], 0u);
    ASSERT_EQ(draws[0].indices.size(), 12u);
    EXPECT_EQ(draws[0].indices[6], 4u);
    EXPECT_EQ(draws[0].indices.back(), 7u);
    EXPECT_FLOAT_EQ(draws[0].vertices.at(4).position[0], 8.0f);
    EXPECT_EQ(draws[1].textureId, MakeUiFontAtlasTextureId(1u));
    EXPECT_EQ(draws[2].sortKey, 6u);
    EXPECT_EQ(draws[3].textureId, 0u);
    EXPECT_FLOAT_EQ(draws[4].vertices.front().position[0], 40.0f);
}

TEST(EditorUiFrameCacheTests, HeldSubmissionsSurviveRebuildsAndSlotReuse)
{
    EditorUiFrameCache cache;
    UIDrawSnapshot frame;
    frame.AddQuad(0.0f, 0.0f, 64.0f, 32.0f, {1.0f, 1.0f, 1.0f, 1.0f});
    const auto build = [&]()
    {
        ++frame.frameId;
        return cache.Build(frame, {64.0f, 32.0f}, {64.0f, 32.0f}, frame.frameId, {}, {});
    };

    auto first = build();
    const auto original = GetStream(*first);
    first.reset();
    auto second = build();
    auto third = build();
    ASSERT_NE(original, GetStream(*second));
    ASSERT_NE(original, GetStream(*third));
    ASSERT_NE(GetStream(*second), GetStream(*third));
    const auto secondSlot = second->commandStream.get();
    second.reset();

    frame.vertices.front().position[0] = 3.0f;
    const auto changed = build();
    EXPECT_EQ(changed->commandStream.get(), secondSlot);
    EXPECT_NE(changed->contentSignature, third->contentSignature);
    EXPECT_EQ(original->params.frameId, 1u);
    EXPECT_EQ(GetStream(*third)->params.frameId, 3u);
    EXPECT_EQ(GetStream(*changed)->params.frameId, 4u);
    EXPECT_FLOAT_EQ(original->commands.GetCommands().front().vertices.front().position[0], 0.0f);
    EXPECT_FLOAT_EQ(GetStream(*changed)->commands.GetCommands().front().vertices.front().position[0], 3.0f);
}

TEST(EditorUiFrameCacheTests, PreparedSignatureSurvivesOwnerChangesButTracksAdaptedGeometry)
{
    EditorUiFrameCache cache;
    UIDrawSnapshot frame;
    frame.AddQuad(0, 0, 64, 32, {1, 1, 1, 1});
    const auto publish = [&](uint64_t id, float u, float scale = 1.0f)
    {
        frame.frameId = id;
        return GetStream(*cache.Build(frame, {64, 32}, {64 * scale, 32 * scale}, id, {42u, 1u}, {u, 0.3f}));
    };
    const auto first = publish(1u, 0.2f);
    ASSERT_TRUE(first->preparedDrawSignature);
    first->preparedDrawSignature->store(937u);
    frame.batches.front().renderKey = 99u;
    const auto second = publish(2u, 0.2f);
    EXPECT_EQ(second->preparedDrawSignature->load(), 937u);
    EXPECT_EQ(second->commands.GetCommands().front().renderKey, 99u);

    const auto remapped = publish(3u, 0.4f);
    EXPECT_EQ(remapped->preparedDrawSignature->load(), 0u);
    remapped->preparedDrawSignature->store(938u);
    const auto resized = publish(4u, 0.4f, 2.0f);
    EXPECT_EQ(resized->preparedDrawSignature->load(), 0u);
    resized->preparedDrawSignature->store(939u);
    frame.vertices.front().position[0] = 3.0f;
    const auto moved = publish(5u, 0.4f, 2.0f);
    EXPECT_EQ(moved->preparedDrawSignature->load(), 0u);
    EXPECT_EQ(first->preparedDrawSignature->load(), 937u);
}

TEST(EditorUiFrameCacheTests, UnchangedGeometryRefreshesKeysScaleAndFontBinding)
{
    EditorUiFrameCache cache;
    UIDrawSnapshot frame;
    frame.frameId = 1u;
    frame.AddQuad(0.0f, 0.0f, 64.0f, 32.0f, {1.0f, 1.0f, 1.0f, 1.0f});
    frame.batches.front().textureId = 42u;
    auto first = cache.Build(frame, {64, 32}, {64, 32}, 1u, {42u, 1u}, {0.2f, 0.3f});
    ASSERT_TRUE(first->drawLists.front().commands.front().usesFontAtlas);
    const auto initial = first->contentSignature;
    const auto slot = first->commandStream.get();
    first.reset();

    frame.frameId = 2u;
    frame.batches.front().renderKey = 99u;
    auto second = cache.Build(frame, {64, 32}, {64, 32}, 2u, {42u, 1u}, {0.5f, 0.6f});
    EXPECT_EQ(second->commandStream.get(), slot);
    EXPECT_EQ(second->contentSignature, initial);
    EXPECT_EQ(GetStream(*second)->commands.GetCommands().front().renderKey, 99u);
    EXPECT_EQ(GetStream(*second)->params.frameId, 2u);
    EXPECT_FLOAT_EQ(GetStream(*second)->params.adaptOptions.whitePixelUv[0], 0.5f);
    second.reset();

    frame.frameId = 3u;
    auto third = cache.Build(frame, {64, 32}, {64, 32}, 3u, {}, {});
    EXPECT_NE(third->contentSignature, initial);
    EXPECT_FALSE(third->drawLists.front().commands.front().usesFontAtlas);
    EXPECT_EQ(GetStream(*third)->params.adaptOptions.untexturedTextureId, 0u);
    frame.frameId = 4u;
    const auto resized = cache.Build(frame, {64, 32}, {128, 96}, 4u, {}, {});
    EXPECT_NE(resized->contentSignature, third->contentSignature);
    EXPECT_FLOAT_EQ(GetStream(*resized)->params.dpiScale, 2.0f);
    EXPECT_FLOAT_EQ(GetStream(*resized)->params.framebufferScaleY, 3.0f);
}
} // namespace
