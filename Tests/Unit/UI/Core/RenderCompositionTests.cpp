#include "UI/Rendering/UIDynamicAtlas.h"
#include "UI/Rendering/UIRenderTreeCompositor.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

TEST(DynamicAtlasTests, PacksShelfRowsAndRollsPages)
{
    UIDynamicAtlas atlas(128u);
    const auto first = atlas.Add(64u, 16u);
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->page, 0u);
    EXPECT_EQ(first->x, 0u);
    EXPECT_EQ(first->y, 0u);
    EXPECT_NEAR(first->uvMax[0], 0.5f, 0.001f);

    const auto second = atlas.Add(48u, 16u);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->page, 0u);
    EXPECT_EQ(second->x, 65u);
    EXPECT_EQ(second->y, 0u);

    const auto third = atlas.Add(100u, 16u);
    ASSERT_TRUE(third.has_value());
    EXPECT_EQ(third->page, 0u);
    EXPECT_EQ(third->y, 17u);

    const auto fourth = atlas.Add(100u, 100u);
    ASSERT_TRUE(fourth.has_value());
    EXPECT_EQ(fourth->page, 1u);
    EXPECT_EQ(atlas.GetPageCount(), 2u);
    EXPECT_EQ(atlas.GetRegionCount(), 4u);
}

TEST(RenderTreeCompositorTests, SortsLayersAndFoldsOpacityIntoVertices)
{
    auto makeCommand = [](float alpha)
    {
        UIRenderCommand command;
        UIDrawVertex vertex;
        vertex.color[3] = alpha;
        command.vertices.push_back(vertex);
        command.indices = { 0u, 0u, 0u };
        return command;
    };

    UIRenderCommandList low;
    low.Add(makeCommand(1.0f));
    UIRenderCommandList high;
    high.Add(makeCommand(1.0f));

    UIRenderTreeCompositor compositor;
    compositor.AddLayer(high, 0.5f, 10u);
    compositor.AddLayer(low, 0.75f, 5u);
    UIRenderCommandList output;
    compositor.Compose(output);

    ASSERT_EQ(output.GetCount(), 2u);
    EXPECT_FLOAT_EQ(output.GetCommands()[0].vertices[0].color[3], 0.75f);
    EXPECT_FLOAT_EQ(output.GetCommands()[1].vertices[0].color[3], 0.5f);
    EXPECT_EQ(compositor.GetLayerCount(), 2u);
}
}

TEST(RenderTreeCompositorTests, PropagatesLayerEffects)
{
    UIRenderCommandList layer;
    UIRenderCommand command;
    command.vertices.push_back(UIDrawVertex{});
    command.indices = { 0u };
    layer.Add(std::move(command));

    UIRenderTreeCompositor compositor;
    UIRenderEffect effect;
    effect.type = UIRenderEffectType::Backdrop;
    effect.radius = 4.0f;
    compositor.AddLayer(layer, 1.0f, 0u, effect);
    UIRenderCommandList output;
    compositor.Compose(output);
    ASSERT_EQ(output.GetCount(), 1u);
    EXPECT_EQ(output.GetCommands()[0].effect.type, UIRenderEffectType::Backdrop);
    EXPECT_FLOAT_EQ(output.GetCommands()[0].effect.radius, 4.0f);
}

TEST(RenderTreeCompositorTests, ExpandsDropShadowIntoTemporaryGeometry)
{
    UIRenderCommandList layer;
    UIRenderCommand command;
    UIDrawVertex vertex;
    vertex.position[0] = 10.0f;
    vertex.position[1] = 20.0f;
    vertex.color[3] = 1.0f;
    command.vertices.push_back(vertex);
    command.indices = { 0u };
    layer.Add(std::move(command));

    UIRenderTreeCompositor compositor;
    UIRenderEffect effect;
    effect.type = UIRenderEffectType::DropShadow;
    effect.offsetX = 3.0f;
    effect.offsetY = 4.0f;
    effect.color[3] = 0.5f;
    compositor.AddLayer(layer, 1.0f, 0u, effect);
    UIRenderCommandList output;
    compositor.Compose(output);
    ASSERT_EQ(output.GetCount(), 2u);
    EXPECT_EQ(output.GetCommands()[0].effect.type, UIRenderEffectType::None);
    EXPECT_FLOAT_EQ(output.GetCommands()[0].vertices[0].position[0], 13.0f);
    EXPECT_FLOAT_EQ(output.GetCommands()[0].vertices[0].position[1], 24.0f);
    EXPECT_FLOAT_EQ(output.GetCommands()[1].vertices[0].position[0], 10.0f);
}

TEST(RenderTreeCompositorTests, SoftDropShadowSamplesTheRadius)
{
    UIRenderCommandList layer;
    UIRenderCommand command;
    UIDrawVertex vertex;
    vertex.position[0] = 10.0f;
    vertex.position[1] = 20.0f;
    vertex.color[3] = 1.0f;
    command.vertices.push_back(vertex);
    command.indices = { 0u };
    layer.Add(std::move(command));

    UIRenderTreeCompositor compositor;
    UIRenderEffect effect;
    effect.type = UIRenderEffectType::DropShadow;
    effect.offsetX = 1.0f;
    effect.offsetY = 1.0f;
    effect.radius = 2.0f;
    effect.color[3] = 0.5f;
    compositor.AddLayer(layer, 1.0f, 0u, effect);
    UIRenderCommandList output;
    compositor.Compose(output);
    ASSERT_EQ(output.GetCount(), 6u);
    EXPECT_FLOAT_EQ(output.GetCommands()[0].vertices[0].position[0], 11.0f);
    EXPECT_FLOAT_EQ(output.GetCommands()[1].vertices[0].position[0], 9.0f);
    EXPECT_FLOAT_EQ(output.GetCommands()[0].vertices[0].color[3], 0.1f);
}

TEST(RenderTreeCompositorTests, BlurSamplesTheLayerIntoOffsetCopies)
{
    UIRenderCommandList layer;
    UIRenderCommand command;
    UIDrawVertex vertex;
    vertex.position[0] = 10.0f;
    vertex.position[1] = 20.0f;
    vertex.color[3] = 1.0f;
    command.vertices.push_back(vertex);
    command.indices = { 0u };
    layer.Add(std::move(command));

    UIRenderTreeCompositor compositor;
    UIRenderEffect effect;
    effect.type = UIRenderEffectType::Blur;
    effect.radius = 2.0f;
    compositor.AddLayer(layer, 1.0f, 0u, effect);
    UIRenderCommandList output;
    compositor.Compose(output);
    ASSERT_EQ(output.GetCount(), 9u);
    EXPECT_FLOAT_EQ(output.GetCommands()[0].vertices[0].position[0], 8.0f);
    EXPECT_FLOAT_EQ(output.GetCommands()[0].vertices[0].position[1], 18.0f);
    EXPECT_NEAR(output.GetCommands()[0].vertices[0].color[3], 1.0f / 9.0f, 0.0001f);
}
