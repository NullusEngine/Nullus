#include <gtest/gtest.h>

#include <type_traits>
#include <utility>

#include "Rendering/DeferredSceneRenderer.h"
#include "Rendering/ForwardSceneRenderer.h"
#include "Rendering/SceneLightingProvider.h"
#include "Rendering/ScenePipelineStatePresets.h"
#include "Rendering/Data/LightingDescriptor.h"
#include "Rendering/Resources/Material.h"

namespace
{
    class ScenePresetTestRenderer final
    {
    public:
        NLS::Render::PipelineState CreatePipelineState() const
        {
            return m_baseState;
        }

        NLS::Render::PipelineState m_baseState{};
    };
}

TEST(ScenePipelineStatePresetsTests, SkyboxPresetOnlyRelaxesDepthCompare)
{
    NLS::Render::PipelineState baseState;
    baseState.depthTest = true;
    baseState.depthWriting = true;
    baseState.culling = true;
    baseState.depthFunc = NLS::Render::EComparaisonAlgorithm::LESS;

    const auto skyboxState = NLS::Engine::CreateSceneSkyboxPipelineState(baseState);

    EXPECT_TRUE(skyboxState.depthTest);
    EXPECT_TRUE(skyboxState.depthWriting);
    EXPECT_TRUE(skyboxState.culling);
    EXPECT_EQ(skyboxState.depthFunc, NLS::Render::EComparaisonAlgorithm::LESS_EQUAL);
}

TEST(ScenePipelineStatePresetsTests, GBufferPresetCopiesMaterialDepthColorAndCullingState)
{
    NLS::Render::PipelineState baseState;
    baseState.depthTest = false;
    baseState.depthWriting = false;
    baseState.colorWriting.mask = 0x00;
    baseState.culling = false;
    baseState.cullFace = NLS::Render::ECullFace::FRONT;

    NLS::Render::Material material;
    material.SetDepthTest(true);
    material.SetDepthWriting(true);
    material.SetColorWriting(true);
    material.SetBackfaceCulling(true);
    material.SetFrontfaceCulling(false);

    const auto gbufferState = NLS::Engine::CreateSceneGBufferPipelineState(baseState, material);

    EXPECT_TRUE(gbufferState.depthTest);
    EXPECT_TRUE(gbufferState.depthWriting);
    EXPECT_EQ(gbufferState.colorWriting.mask, 0x0F);
    EXPECT_TRUE(gbufferState.culling);
    EXPECT_EQ(gbufferState.cullFace, NLS::Render::ECullFace::BACK);
}

TEST(ScenePipelineStatePresetsTests, FullscreenCompositePresetDisablesDepthAndCullingWhileKeepingColorWritesEnabled)
{
    NLS::Render::PipelineState baseState;
    baseState.depthTest = true;
    baseState.depthWriting = true;
    baseState.culling = true;
    baseState.colorWriting.mask = 0x00;

    const auto compositeState = NLS::Engine::CreateSceneFullscreenCompositePipelineState(baseState);

    EXPECT_FALSE(compositeState.depthTest);
    EXPECT_FALSE(compositeState.depthWriting);
    EXPECT_FALSE(compositeState.culling);
    EXPECT_EQ(compositeState.colorWriting.mask, 0x0F);
}

TEST(ScenePipelineStatePresetsTests, DefaultPresetCanBeCreatedDirectlyFromRendererBaseState)
{
    ScenePresetTestRenderer renderer;
    renderer.m_baseState.depthTest = true;
    renderer.m_baseState.depthWriting = false;
    renderer.m_baseState.culling = true;
    renderer.m_baseState.depthFunc = NLS::Render::EComparaisonAlgorithm::GREATER;

    const auto state = NLS::Engine::CreateSceneDefaultPipelineState(renderer);

    EXPECT_TRUE(state.depthTest);
    EXPECT_FALSE(state.depthWriting);
    EXPECT_TRUE(state.culling);
    EXPECT_EQ(state.depthFunc, NLS::Render::EComparaisonAlgorithm::GREATER);
}

TEST(ScenePipelineStatePresetsTests, SkyboxPresetCanBeCreatedDirectlyFromRendererBaseState)
{
    ScenePresetTestRenderer renderer;
    renderer.m_baseState.depthTest = true;
    renderer.m_baseState.depthWriting = true;
    renderer.m_baseState.culling = true;
    renderer.m_baseState.depthFunc = NLS::Render::EComparaisonAlgorithm::LESS;

    const auto state = NLS::Engine::CreateSceneSkyboxPipelineState(renderer);

    EXPECT_TRUE(state.depthTest);
    EXPECT_TRUE(state.depthWriting);
    EXPECT_TRUE(state.culling);
    EXPECT_EQ(state.depthFunc, NLS::Render::EComparaisonAlgorithm::LESS_EQUAL);
}

TEST(ScenePipelineStatePresetsTests, GBufferPresetCanBeCreatedDirectlyFromRendererBaseStateAndMaterialState)
{
    ScenePresetTestRenderer renderer;
    renderer.m_baseState.depthTest = false;
    renderer.m_baseState.depthWriting = false;
    renderer.m_baseState.colorWriting.mask = 0x00;
    renderer.m_baseState.culling = false;
    renderer.m_baseState.cullFace = NLS::Render::ECullFace::FRONT;

    NLS::Render::Material material;
    material.SetDepthTest(true);
    material.SetDepthWriting(true);
    material.SetColorWriting(true);
    material.SetBackfaceCulling(false);
    material.SetFrontfaceCulling(true);

    const auto state = NLS::Engine::CreateSceneGBufferPipelineState(renderer, material);

    EXPECT_TRUE(state.depthTest);
    EXPECT_TRUE(state.depthWriting);
    EXPECT_EQ(state.colorWriting.mask, 0x0F);
    EXPECT_TRUE(state.culling);
    EXPECT_EQ(state.cullFace, NLS::Render::ECullFace::FRONT);
}

TEST(ScenePipelineStatePresetsTests, FullscreenCompositePresetCanBeCreatedDirectlyFromRendererBaseState)
{
    ScenePresetTestRenderer renderer;
    renderer.m_baseState.depthTest = true;
    renderer.m_baseState.depthWriting = true;
    renderer.m_baseState.culling = true;
    renderer.m_baseState.colorWriting.mask = 0x00;

    const auto state = NLS::Engine::CreateSceneFullscreenCompositePipelineState(renderer);

    EXPECT_FALSE(state.depthTest);
    EXPECT_FALSE(state.depthWriting);
    EXPECT_FALSE(state.culling);
    EXPECT_EQ(state.colorWriting.mask, 0x0F);
}

TEST(ScenePipelineStatePresetsTests, ForwardAndDeferredRenderersResolveLightingFromSharedDescriptorType)
{
    using ForwardLightingDescriptorRef =
        decltype(std::declval<NLS::Engine::ForwardSceneRenderer&>().GetSceneLightingProvider().GetLightingDescriptor());
    using DeferredLightingDescriptorRef =
        decltype(std::declval<NLS::Engine::DeferredSceneRenderer&>().GetSceneLightingProvider().GetLightingDescriptor());
    constexpr bool kForwardUsesSharedDescriptor =
        std::is_same_v<ForwardLightingDescriptorRef, const NLS::Render::LightingDescriptor&>;
    constexpr bool kDeferredUsesSharedDescriptor =
        std::is_same_v<DeferredLightingDescriptorRef, const NLS::Render::LightingDescriptor&>;

    EXPECT_TRUE(kForwardUsesSharedDescriptor);
    EXPECT_TRUE(kDeferredUsesSharedDescriptor);
}
