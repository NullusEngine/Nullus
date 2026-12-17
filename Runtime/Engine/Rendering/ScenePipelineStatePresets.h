#pragma once

#include <concepts>

#include "Rendering/Data/PipelineState.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Settings/EComparaisonAlgorithm.h"

namespace NLS::Engine
{
    template<typename T>
    concept PipelineStateProvider = requires(const T& value)
    {
        { value.CreatePipelineState() } -> std::same_as<NLS::Render::PipelineState>;
    };

    inline NLS::Render::PipelineState CreateSceneDefaultPipelineState(
        NLS::Render::PipelineState baseState)
    {
        return baseState;
    }

    template<PipelineStateProvider T>
    inline NLS::Render::PipelineState CreateSceneDefaultPipelineState(
        const T& renderer)
    {
        return CreateSceneDefaultPipelineState(renderer.CreatePipelineState());
    }

    inline NLS::Render::PipelineState CreateSceneGBufferPipelineState(
        NLS::Render::PipelineState baseState,
        const NLS::Render::Material& sourceMaterial)
    {
        baseState.depthTest = sourceMaterial.HasDepthTest();
        baseState.depthWriting = sourceMaterial.HasDepthWriting();
        baseState.colorWriting.mask = 0xFF;
        baseState.culling = sourceMaterial.HasBackfaceCulling() || sourceMaterial.HasFrontfaceCulling();
        baseState.cullFace = sourceMaterial.HasBackfaceCulling() && sourceMaterial.HasFrontfaceCulling()
            ? NLS::Render::ECullFace::FRONT_AND_BACK
            : sourceMaterial.HasFrontfaceCulling()
                ? NLS::Render::ECullFace::FRONT
                : NLS::Render::ECullFace::BACK;
        return baseState;
    }

    template<PipelineStateProvider T>
    inline NLS::Render::PipelineState CreateSceneGBufferPipelineState(
        const T& renderer,
        const NLS::Render::Material& sourceMaterial)
    {
        return CreateSceneGBufferPipelineState(CreateSceneDefaultPipelineState(renderer), sourceMaterial);
    }

    inline NLS::Render::PipelineState CreateSceneSkyboxPipelineState(
        NLS::Render::PipelineState baseState)
    {
        baseState.depthFunc = NLS::Render::EComparaisonAlgorithm::LESS_EQUAL;
        return baseState;
    }

    template<PipelineStateProvider T>
    inline NLS::Render::PipelineState CreateSceneSkyboxPipelineState(
        const T& renderer)
    {
        return CreateSceneSkyboxPipelineState(CreateSceneDefaultPipelineState(renderer));
    }

    inline NLS::Render::PipelineState CreateSceneFullscreenCompositePipelineState(
        NLS::Render::PipelineState baseState)
    {
        baseState.depthTest = false;
        baseState.depthWriting = false;
        baseState.culling = false;
        baseState.colorWriting.mask = 0x0F;
        return baseState;
    }

    template<PipelineStateProvider T>
    inline NLS::Render::PipelineState CreateSceneFullscreenCompositePipelineState(
        const T& renderer)
    {
        return CreateSceneFullscreenCompositePipelineState(CreateSceneDefaultPipelineState(renderer));
    }
}
