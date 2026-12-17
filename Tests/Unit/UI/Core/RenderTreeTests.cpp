#include "Jobs/JobSystem.h"
#include "UI/Rendering/UIRenderCommandList.h"
#include "UI/Rendering/UIRenderDevice.h"
#include "UI/Rendering/UIRenderTreeManager.h"
#include "UI/Core/UIElement.h"
#include "UI/Rendering/UIRenderClipTexture.h"
#include "UI/Rendering/UIShaderInfoAllocator.h"

#include <gtest/gtest.h>

#include <vector>

namespace
{
using namespace NLS::UI;

TEST(RenderDeviceTests, RollsToANewPageWhenAnAllocationDoesNotFit)
{
    UIRenderDevice device;
    const auto first = device.Allocate(40000u, 40000u);
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->page, 0u);
    EXPECT_EQ(first->firstVertex, 0u);

    const auto second = device.Allocate(30000u, 30000u);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->page, 1u);
    EXPECT_EQ(second->firstVertex, 0u);
    EXPECT_EQ(device.GetPageCount(), 2u);

    EXPECT_FALSE(device.Allocate(UIRenderDevice::MaxVerticesPerPage + 1u, 0u).has_value());
    device.Reset();
    EXPECT_EQ(device.GetPageCount(), 0u);
}

TEST(RenderCommandListTests, ReplayVisitsEveryCommand)
{
    UIRenderCommandList list;
    UIRenderCommand first;
    first.indices = { 0u, 1u, 2u };
    UIRenderCommand second;
    second.indices = { 0u, 1u, 2u, 2u, 3u, 0u };
    list.Add(std::move(first));
    list.Add(std::move(second));

    std::size_t visited = 0u;
    list.Replay([&visited](const UIRenderCommand&) { ++visited; });
    EXPECT_EQ(visited, 2u);
    EXPECT_EQ(list.GetCount(), 2u);
    list.Clear();
    EXPECT_EQ(list.GetCount(), 0u);
}

TEST(RenderTreeManagerTests, GeometrySignatureDistinguishesIndexAndLastVertexChanges)
{
    UIDrawSnapshot snapshot;
    snapshot.AddQuad(0.0f, 0.0f, 10.0f, 10.0f, {1.0f, 1.0f, 1.0f, 1.0f});
    snapshot.batches.front().renderKey = 12u;
    UIRenderTreeManager manager;
    ASSERT_TRUE(manager.SetSnapshot(snapshot));
    ASSERT_TRUE(manager.ProcessChanges());
    ++snapshot.frameId;
    EXPECT_FALSE(manager.SetSnapshot(snapshot));
    ++snapshot.frameId;
    snapshot.indices.back() = (snapshot.indices.back() + 1u) % 4u;
    ASSERT_TRUE(manager.SetSnapshot(snapshot));
    ASSERT_TRUE(manager.ProcessChanges());
    EXPECT_EQ(manager.GetReusedCommandCount(), 0u);
    ASSERT_EQ(manager.GetCommandCount(), 1u);
    EXPECT_EQ(manager.GetCommands().GetCommands().front().indices, snapshot.indices);
    ++snapshot.frameId;
    snapshot.vertices.back().sdf = 0.75f;
    ASSERT_TRUE(manager.SetSnapshot(snapshot));
    ASSERT_TRUE(manager.ProcessChanges());
    EXPECT_EQ(manager.GetReusedCommandCount(), 0u);
    ASSERT_EQ(manager.GetCommandCount(), 1u);
    EXPECT_FLOAT_EQ(manager.GetCommands().GetCommands().front().vertices.back().sdf, 0.75f);
}

TEST(RenderTreeManagerTests, RecreatedOwnersKeepGeometryAndUseTheNewKeysOnTheNextReorder)
{
    UIDrawSnapshot snapshot;
    snapshot.AddQuad(0.0f, 0.0f, 10.0f, 10.0f, {1.0f, 1.0f, 1.0f, 1.0f});
    snapshot.AddQuad(10.0f, 0.0f, 20.0f, 10.0f, {0.0f, 1.0f, 0.0f, 1.0f});
    snapshot.batches[0].renderKey = 11u;
    snapshot.textRuns.emplace_back().text = "Selection";
    UIRenderTreeManager manager;
    ASSERT_TRUE(manager.SetSnapshot(snapshot));
    ASSERT_TRUE(manager.ProcessChanges());
    const auto generation = manager.GetDevice().GetGeneration();
    const auto version = manager.GetVersion();
    ASSERT_EQ(manager.GetCommandCount(), 2u);
    const auto* first = manager.GetCommands().GetCommands()[0].vertices.data();

    ++snapshot.frameId;
    snapshot.batches[0].renderKey = 21u;
    snapshot.batches[1].renderKey = 22u;
    snapshot.textRuns[0].renderKey = 23u;
    EXPECT_FALSE(manager.SetSnapshot(snapshot));
    EXPECT_FALSE(manager.ProcessChanges());
    EXPECT_EQ(manager.GetFrameId(), snapshot.frameId);
    EXPECT_EQ(manager.GetVersion(), version);
    EXPECT_EQ(manager.GetDevice().GetGeneration(), generation);
    EXPECT_EQ(manager.GetCommands().GetCommands()[0].vertices.data(), first);
    EXPECT_EQ(manager.GetCommands().GetCommands()[0].renderKey, 21u);
    ASSERT_EQ(manager.GetTextRuns().size(), 1u);
    EXPECT_EQ(manager.GetTextRuns()[0].renderKey, 23u);

    ++snapshot.frameId;
    std::swap(snapshot.batches[0], snapshot.batches[1]);
    ASSERT_TRUE(manager.SetSnapshot(snapshot));
    ASSERT_TRUE(manager.ProcessChanges());
    EXPECT_EQ(manager.GetReusedCommandCount(), 2u);
    EXPECT_EQ(manager.GetRebuiltCommandCount(), 0u);
    EXPECT_EQ(manager.GetCommands().GetCommands()[1].vertices.data(), first);
    EXPECT_EQ(manager.GetCommands().GetCommands()[1].renderKey, 21u);
}

TEST(RenderTreeManagerTests, TextMaskAndContentChangesStillRepaintWhenKeysChange)
{
    UIDrawSnapshot snapshot;
    snapshot.maskStacks.resize(2u);
    auto& run = snapshot.textRuns.emplace_back();
    run.text = "Label";
    run.maskStackIndex = 0u;
    UIRenderTreeManager manager;
    ASSERT_TRUE(manager.SetSnapshot(snapshot));
    ASSERT_TRUE(manager.ProcessChanges());
    ++snapshot.frameId;
    run.maskStackIndex = 1u;
    ++run.renderKey;
    ASSERT_TRUE(manager.SetSnapshot(snapshot));
    ASSERT_TRUE(manager.ProcessChanges());
    ASSERT_EQ(manager.GetTextRuns().size(), 1u);
    EXPECT_EQ(manager.GetTextRuns()[0].maskStackIndex, 1u);
    ++snapshot.frameId;
    run.text = "Edited";
    ++run.renderKey;
    ASSERT_TRUE(manager.SetSnapshot(snapshot));
    ASSERT_TRUE(manager.ProcessChanges());
    EXPECT_EQ(manager.GetTextRuns()[0].text, "Edited");
}

TEST(RenderTreeManagerTests, SkippedInvalidBatchCannotShiftTheKeysOfValidCommands)
{
    UIDrawSnapshot snapshot;
    snapshot.AddQuad(0.0f, 0.0f, 10.0f, 10.0f, {1.0f, 1.0f, 1.0f, 1.0f});
    snapshot.AddQuad(10.0f, 0.0f, 20.0f, 10.0f, {0.0f, 1.0f, 0.0f, 1.0f});
    snapshot.batches[0].indexCount = 0u;
    UIRenderTreeManager manager;
    ASSERT_TRUE(manager.SetSnapshot(snapshot));
    ASSERT_TRUE(manager.ProcessChanges());
    ASSERT_EQ(manager.GetCommandCount(), 1u);
    ++snapshot.frameId;
    snapshot.batches[0].renderKey = 11u;
    snapshot.batches[1].renderKey = 22u;
    ASSERT_TRUE(manager.SetSnapshot(snapshot));
    ASSERT_TRUE(manager.ProcessChanges());
    ASSERT_EQ(manager.GetCommandCount(), 1u);
    EXPECT_EQ(manager.GetCommands().GetCommands()[0].renderKey, 22u);
}

TEST(RenderTreeManagerTests, BuildsCommandsFromBatchesAndReusesUntilTheSourceChanges)
{
    UIDrawSnapshot snapshot;
    snapshot.frameId = 7u;
    snapshot.AddQuad(0.0f, 0.0f, 10.0f, 10.0f, { 1.0f, 1.0f, 1.0f, 1.0f });
    snapshot.AddQuad(10.0f, 0.0f, 20.0f, 10.0f, { 0.0f, 1.0f, 0.0f, 1.0f });

    UIRenderTreeManager manager;
    EXPECT_TRUE(manager.SetSnapshot(snapshot));
    EXPECT_TRUE(manager.ProcessChanges());
    EXPECT_EQ(manager.GetCommandCount(), 2u);
    EXPECT_EQ(manager.GetVersion(), 1u);
    ASSERT_EQ(manager.GetCommands().GetCommands().size(), 2u);
    EXPECT_EQ(manager.GetCommands().GetCommands()[1].indices[0], 0u);

    EXPECT_FALSE(manager.ProcessChanges());
    EXPECT_FALSE(manager.SetSnapshot(snapshot));
    EXPECT_EQ(manager.GetVersion(), 1u);

    std::size_t replayed = 0u;
    manager.Render([&replayed](const UIRenderCommand&) { ++replayed; });
    EXPECT_EQ(replayed, 2u);

    // A new frame id alone is not a source change: the retained stream survives identical content. Change the
    // geometry as well so this rebuild is actually required.
    snapshot.frameId = 8u;
    snapshot.vertices.front().position[0] = 99.0f;
    EXPECT_TRUE(manager.SetSnapshot(snapshot));
    EXPECT_TRUE(manager.ProcessChanges());
    EXPECT_EQ(manager.GetVersion(), 2u);
}

TEST(RenderTreeManagerTests, CarriesElementEffectOntoDrawCommands)
{
    UIDrawSnapshot snapshot;
    snapshot.frameId = 3u;
    snapshot.AddQuad(0.0f, 0.0f, 10.0f, 10.0f, { 1.0f, 1.0f, 1.0f, 1.0f });
    ASSERT_EQ(snapshot.batches.size(), 1u);
    snapshot.batches.front().effect.type = UIRenderEffectType::DropShadow;
    snapshot.batches.front().effect.radius = 4.0f;

    UIRenderTreeManager manager;
    ASSERT_TRUE(manager.SetSnapshot(snapshot));
    ASSERT_TRUE(manager.ProcessChanges());
    const auto& command = manager.GetCommands().GetCommands().front();
    EXPECT_EQ(command.effect.type, UIRenderEffectType::DropShadow);
    EXPECT_FLOAT_EQ(command.effect.radius, 4.0f);
}

TEST(UIElementTests, RenderEffectIsElementState)
{
    UIElement element(UIElementType::Panel, "effect-probe");
    EXPECT_EQ(element.GetRenderEffect().type, UIRenderEffectType::None);

    UIRenderEffect effect;
    effect.type = UIRenderEffectType::Blur;
    effect.radius = 8.0f;
    element.SetRenderEffect(effect);
    EXPECT_EQ(element.GetRenderEffect().type, UIRenderEffectType::Blur);
    EXPECT_FLOAT_EQ(element.GetRenderEffect().radius, 8.0f);
}
}

TEST(ShaderInfoAllocatorTests, StoresTransformClipAndOpacity)
{
    UIShaderInfoAllocator allocator;
    UITransform2D transform;
    transform.translation = { 4.0f, 6.0f };
    transform.scale = { 2.0f, 2.0f };
    const auto index = allocator.Add(transform, { 1.0f, 2.0f, 30.0f, 40.0f }, 0.5f);
    const auto* info = allocator.Get(index);
    ASSERT_NE(info, nullptr);
    EXPECT_FLOAT_EQ(info->transform[0], 2.0f);
    EXPECT_FLOAT_EQ(info->transform[2], 4.0f);
    EXPECT_FLOAT_EQ(info->transform[5], 6.0f);
    EXPECT_FLOAT_EQ(info->clip[0], 1.0f);
    EXPECT_FLOAT_EQ(info->clip[2], 31.0f);
    EXPECT_FLOAT_EQ(info->opacity, 0.5f);

    EXPECT_TRUE(allocator.Update(index, {}, { 0.0f, 0.0f, 10.0f, 10.0f }, 1.0f));
    EXPECT_FLOAT_EQ(allocator.Get(index)->opacity, 1.0f);
    EXPECT_FALSE(allocator.Update(99u, {}, {}, 1.0f));
}

TEST(RenderTreeManagerTests, DevicePagesContainTheCommandGeometry)
{
    UIDrawSnapshot source;
    source.frameId = 11u;
    // No clip table is present, so the batch must use the "no clip" sentinel rather than index 0 (which would
    // address a clip that does not exist and be rejected as an invalid batch).
    source.AddTexturedQuad(0.0f, 0.0f, 10.0f, 10.0f, { 0.0f, 0.0f }, { 1.0f, 1.0f },
        { 1.0f, 1.0f, 1.0f, 1.0f }, UIClipIndexNone, 1u, 1u, 1u);
    UIRenderTreeManager manager;
    ASSERT_TRUE(manager.SetSnapshot(source));
    ASSERT_TRUE(manager.ProcessChanges());
    ASSERT_EQ(manager.GetCommandCount(), 1u);
    ASSERT_EQ(manager.GetDevice().GetPageCount(), 1u);
    const auto& page = manager.GetDevice().GetPage(0u);
    EXPECT_EQ(page.vertices.size(), 4u);
    EXPECT_EQ(page.indices.size(), 6u);
    EXPECT_FLOAT_EQ(page.vertices[0].position[0], 0.0f);
    EXPECT_FLOAT_EQ(page.vertices[2].position[0], 10.0f);
}

TEST(RenderTreeManagerTests, PageIndicesAddressEachQuadAfterReorderingAndAppending)
{
    UIDrawSnapshot source;
    source.viewportWidth = 64u;
    source.viewportHeight = 16u;
    source.AddQuad(2.0f, 0.0f, 12.0f, 10.0f, {1.0f, 0.0f, 0.0f, 1.0f});
    source.AddQuad(16.0f, 0.0f, 26.0f, 10.0f, {0.0f, 1.0f, 0.0f, 1.0f});
    ASSERT_EQ(source.batches.size(), 2u);
    source.batches[0].renderKey = 11u;
    source.batches[1].renderKey = 22u;

    UIRenderTreeManager manager;
    const auto verify = [&](float firstX, float secondX)
    {
        ++source.frameId;
        ASSERT_TRUE(manager.SetSnapshot(source));
        ASSERT_TRUE(manager.ProcessChanges());
        const auto& commands = manager.GetCommands().GetCommands();
        ASSERT_EQ(commands.size(), 2u);
        for (size_t i = 0; i < commands.size(); ++i)
        {
            const auto& command = commands[i];
            const auto& page = manager.GetDevice().GetPage(command.allocation.page);
            ASSERT_EQ(command.indices.size(), 6u);
            const float left = i == 0u ? firstX : secondX;
            for (size_t j = 0; j < command.indices.size(); ++j)
            {
                const auto index = page.indices.at(command.allocation.firstIndex + j);
                const auto& vertex = page.vertices.at(index);
                EXPECT_FLOAT_EQ(vertex.position[0], command.vertices.at(command.indices[j]).position[0]);
                EXPECT_GE(vertex.position[0], left);
                EXPECT_LE(vertex.position[0], left + 10.0f);
            }
        }
    };
    verify(2.0f, 16.0f);
    std::swap(source.batches[0], source.batches[1]);
    verify(16.0f, 2.0f);
    for (size_t i = 0; i < 4u; ++i)
        source.vertices[i].position[0] += 32.0f;
    verify(16.0f, 34.0f);
}

TEST(RenderTreeManagerTests, InvalidatedMiddleBatchDoesNotDisplaceTheFollowingGeometry)
{
    UIDrawSnapshot frame;
    frame.viewportWidth = 60u;
    frame.viewportHeight = 20u;
    for (uint32_t i = 0; i < 3u; ++i)
    {
        const float left = 20.0f * i;
        frame.AddQuad(left, 0, left + 10.0f, 10, {1, 1, 1, 1});
        frame.batches.back().renderKey = 100u + i;
    }

    UIRenderTreeManager tree;
    ASSERT_TRUE(tree.SetSnapshot(frame));
    ASSERT_TRUE(tree.ProcessChanges());
    ASSERT_EQ(tree.GetCommandCount(), 3u);
    const auto last = tree.GetCommands().GetCommands().back().allocation;
    ++frame.frameId;
    frame.batches[1].clipIndex = 1u;
    ASSERT_TRUE(tree.SetSnapshot(frame));
    ASSERT_TRUE(tree.ProcessChanges());
    const auto& remaining = tree.GetCommands().GetCommands();
    ASSERT_EQ(remaining.size(), 2u);
    EXPECT_EQ(remaining[1].renderKey, 102u);
    EXPECT_EQ(remaining[1].allocation.firstIndex, last.firstIndex);
    EXPECT_FLOAT_EQ(remaining[1].vertices.front().position[0], 40.0f);
    ++frame.frameId;
    frame.batches[1].clipIndex = UIClipIndexNone;
    ASSERT_TRUE(tree.SetSnapshot(frame));
    ASSERT_TRUE(tree.ProcessChanges());
    ASSERT_EQ(tree.GetCommandCount(), 3u);
    EXPECT_FLOAT_EQ(tree.GetCommands().GetCommands()[1].vertices.front().position[0], 20.0f);
    EXPECT_EQ(tree.GetCommands().GetCommands()[2].allocation.firstIndex, last.firstIndex);
}

TEST(RenderTreeManagerTests, ReorderAndInvalidationKeepTheSurvivingGeometryAndBatchState)
{
    UIDrawSnapshot frame;
    frame.viewportWidth = 100u;
    frame.viewportHeight = 20u;
    for (uint32_t index = 0; index < 5u; ++index)
    {
        const auto x = static_cast<float>(index) * 20.0f;
        frame.AddQuad(x, 0.0f, x + 10.0f, 10.0f, {1, 1, 1, 1});
        frame.batches.back().renderKey = index + 1u;
    }
    UIRenderTreeManager tree;
    ASSERT_TRUE(tree.SetSnapshot(frame));
    ASSERT_TRUE(tree.ProcessChanges());
    ASSERT_EQ(tree.GetCommandCount(), 5u);
    const auto allocation = tree.GetCommands().GetCommands().back().allocation;

    ++frame.frameId;
    std::swap(frame.batches[0], frame.batches[4]);
    std::swap(frame.batches[4], frame.batches[2]);
    frame.indices[frame.batches[1].firstIndex] = frame.batches[1].vertexCount;
    frame.batches[3].stencilWriteRef = 2u;
    frame.batches[3].textureId = 96u;
    frame.batches[3].textureGeneration = 3u;
    ASSERT_TRUE(tree.SetSnapshot(frame));
    ASSERT_TRUE(tree.ProcessChanges());

    const auto& commands = tree.GetCommands().GetCommands();
    ASSERT_EQ(commands.size(), 4u);
    EXPECT_EQ(tree.GetReusedCommandCount(), 3u);
    EXPECT_EQ(tree.GetRebuiltCommandCount(), 1u);
    EXPECT_EQ(commands[0].allocation.firstIndex, allocation.firstIndex);
    EXPECT_FLOAT_EQ(commands[0].vertices.front().position[0], 80.0f);
    EXPECT_FLOAT_EQ(commands[1].vertices.front().position[0], 0.0f);
    EXPECT_EQ(commands[2].stencilWriteRef, 2u);
    EXPECT_EQ(commands[2].textureId, 96u);
    EXPECT_EQ(commands[2].textureGeneration, 3u);
    EXPECT_FLOAT_EQ(commands[3].vertices.front().position[0], 40.0f);
}

TEST(RenderTreeManagerTests, CommandsCarryShaderInfoRanges)
{
    UIDrawSnapshot source;
    source.frameId = 19u;
    source.AddQuad(0.0f, 0.0f, 10.0f, 10.0f, { 1.0f, 1.0f, 1.0f, 1.0f });
    UIRenderTreeManager manager;
    ASSERT_TRUE(manager.SetSnapshot(source));
    ASSERT_TRUE(manager.ProcessChanges());
    ASSERT_EQ(manager.GetShaderInfos().GetCount(), manager.GetCommandCount());
    EXPECT_LT(manager.GetClipTexture().GetCount(), 2u);
    for (const auto& command : manager.GetCommands().GetCommands())
    {
        ASSERT_LT(command.shaderInfoIndex, manager.GetShaderInfos().GetCount());
        ASSERT_LT(command.clipTextureIndex, manager.GetClipTexture().GetCount());
        EXPECT_NE(manager.GetShaderInfos().Get(command.shaderInfoIndex), nullptr);
    }
}

TEST(RenderTreeManagerTests, ParallelMeshJobPreservesCommandOrder)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 2u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::AcquireJobSystem(config));
    struct SchedulerLease
    {
        ~SchedulerLease() { NLS::Base::ReleaseJobSystem(); }
    } lease;

    constexpr uint32_t batchCount = 1025u;
    UIDrawSnapshot source;
    source.frameId = 31u;
    for (uint32_t index = 0u; index < batchCount; ++index)
    {
        const float x = static_cast<float>(index) * 10.0f;
        source.AddQuad(x, 0.0f, x + 10.0f, 10.0f, {1.0f, 1.0f, 1.0f, 1.0f});
        source.batches.back().renderKey = index + 1u;
    }

    UIRenderTreeManager manager;
    ASSERT_TRUE(manager.SetSnapshot(source));
    ASSERT_TRUE(manager.ProcessChanges());
    ASSERT_EQ(manager.GetCommandCount(), batchCount);
    ASSERT_EQ(manager.GetDevice().GetPageCount(), 1u);
    EXPECT_EQ(manager.GetDevice().GetPage(0u).vertices.size(), batchCount * 4u);
    for (uint32_t index = 0u; index < batchCount; ++index)
    {
        const auto& command = manager.GetCommands().GetCommands()[index];
        EXPECT_EQ(command.renderKey, index + 1u);
        EXPECT_FLOAT_EQ(command.vertices.front().position[0], static_cast<float>(index) * 10.0f);
    }

    ++source.frameId;
    source.vertices.back().color[0] = 0.25f;
    ASSERT_TRUE(manager.SetSnapshot(source));
    ASSERT_TRUE(manager.ProcessChanges());
    EXPECT_EQ(manager.GetReusedCommandCount(), batchCount - 1u);
    EXPECT_EQ(manager.GetRebuiltCommandCount(), 1u);
    ASSERT_EQ(manager.GetCommandCount(), batchCount);
    EXPECT_FLOAT_EQ(manager.GetCommands().GetCommands().back().vertices.back().color[0], 0.25f);
}

TEST(RenderTreeManagerTests, KeyedBatchesReuseTheirCommandAndPageAllocation)
{
    UIDrawSnapshot first;
    first.frameId = 1u;
    first.AddQuad(0.0f, 0.0f, 10.0f, 10.0f, { 1.0f, 0.0f, 0.0f, 1.0f });
    first.AddQuad(10.0f, 0.0f, 20.0f, 10.0f, { 0.0f, 1.0f, 0.0f, 1.0f });
    ASSERT_EQ(first.batches.size(), 2u);
    first.batches[0].renderKey = 11u;
    first.batches[1].renderKey = 22u;

    UIRenderTreeManager manager;
    ASSERT_TRUE(manager.SetSnapshot(first));
    ASSERT_TRUE(manager.ProcessChanges());
    ASSERT_EQ(manager.GetCommandCount(), 2u);
    const auto pageGeneration = manager.GetDevice().GetGeneration();
    const auto firstAllocation0 = manager.GetCommands().GetCommands()[0].allocation;
    const auto firstAllocation1 = manager.GetCommands().GetCommands()[1].allocation;
    EXPECT_EQ(manager.GetReusedCommandCount(), 0u);
    EXPECT_EQ(manager.GetRebuiltCommandCount(), 2u);

    // Same keys and geometry except for one colour on the second batch. The first command and its page range have to
    // survive untouched; the second is appended as a new range rather than rebuilding the list from scratch.
    UIDrawSnapshot second = first;
    second.frameId = 2u;
    second.vertices[4].color[0] = 0.25f;
    ASSERT_TRUE(manager.SetSnapshot(second));
    ASSERT_TRUE(manager.ProcessChanges());
    EXPECT_EQ(manager.GetReusedCommandCount(), 1u);
    EXPECT_EQ(manager.GetRebuiltCommandCount(), 1u);
    ASSERT_EQ(manager.GetCommandCount(), 2u);
    const auto& commands = manager.GetCommands().GetCommands();
    EXPECT_EQ(commands[0].allocation.page, firstAllocation0.page);
    EXPECT_EQ(commands[0].allocation.firstVertex, firstAllocation0.firstVertex);
    EXPECT_EQ(commands[0].allocation.vertexCount, firstAllocation0.vertexCount);
    EXPECT_EQ(commands[1].allocation.page, firstAllocation1.page);
    EXPECT_GT(commands[1].allocation.firstVertex, firstAllocation1.firstVertex);
    EXPECT_EQ(manager.GetVersion(), 2u);
    // Appending a changed batch kept the page layout, which is what lets the renderer upload only the tail.
    EXPECT_EQ(manager.GetDevice().GetGeneration(), pageGeneration);
}

TEST(RenderTreeManagerTests, InvalidateForcesANewPageGeneration)
{
    UIDrawSnapshot source;
    source.frameId = 1u;
    source.AddQuad(0.0f, 0.0f, 10.0f, 10.0f, { 1.0f, 1.0f, 1.0f, 1.0f });
    UIRenderTreeManager manager;
    ASSERT_TRUE(manager.SetSnapshot(source));
    ASSERT_TRUE(manager.ProcessChanges());
    const auto generation = manager.GetDevice().GetGeneration();

    manager.Invalidate();
    source.frameId = 2u;
    ASSERT_TRUE(manager.SetSnapshot(source));
    ASSERT_TRUE(manager.ProcessChanges());
    // A forced rebuild resets the pages; the renderer must upload the whole flattened range again.
    EXPECT_NE(manager.GetDevice().GetGeneration(), generation);
}

TEST(RenderDeviceTests, AppendsKeepTheGenerationAndResetChangesIt)
{
    UIRenderDevice device;
    const auto generation = device.GetGeneration();
    ASSERT_TRUE(device.Allocate(4u, 6u).has_value());
    EXPECT_EQ(device.GetGeneration(), generation);
    device.Reset();
    EXPECT_NE(device.GetGeneration(), generation);
}

TEST(ShaderInfoAllocatorTests, ReusesIdenticalClipRanges)
{
    UIShaderInfoAllocator allocator;
    const UITransform2D identity;
    const uint32_t first = allocator.Add(identity, { 0.0f, 0.0f, 10.0f, 10.0f }, 1.0f);
    const uint32_t second = allocator.Add(identity, { 0.0f, 0.0f, 10.0f, 10.0f }, 1.0f);
    const uint32_t other = allocator.Add(identity, { 0.0f, 0.0f, 20.0f, 20.0f }, 1.0f);
    EXPECT_EQ(first, second);
    EXPECT_NE(first, other);
    EXPECT_EQ(allocator.GetCount(), 2u);
}

TEST(RenderClipTextureTests, DeduplicatesClipRects)
{
    UIRenderClipTexture clips;
    const UIClipRect rect{ 1.0f, 2.0f, 30.0f, 40.0f };
    EXPECT_EQ(clips.Add(rect), 0u);
    EXPECT_EQ(clips.Add(rect), 0u);
    EXPECT_EQ(clips.Add({ 0.0f, 0.0f, 10.0f, 10.0f }), 1u);
    EXPECT_EQ(clips.GetCount(), 2u);
    ASSERT_NE(clips.Get(0u), nullptr);
    EXPECT_FLOAT_EQ((*clips.Get(0u))[2], 30.0f);
}
