#include <gtest/gtest.h>

#include "Rendering/EditorPipelineStatePresets.h"

namespace
{
    class PresetTestRenderer final
    {
    public:
        NLS::Render::PipelineState CreatePipelineState() const
        {
            return m_baseState;
        }

        NLS::Render::PipelineState m_baseState{};
    };
}

TEST(EditorPipelineStatePresetsTests, OverlayPresetDisablesDepthWritingDepthTestAndCulling)
{
    NLS::Render::PipelineState baseState;
    baseState.rasterizationMode = NLS::Render::ERasterizationMode::LINE;
    baseState.depthWriting = true;
    baseState.depthTest = true;
    baseState.culling = true;
    baseState.blending = false;

    const auto overlayState = NLS::Editor::CreateEditorOverlayPipelineState(baseState);

    EXPECT_FALSE(overlayState.depthWriting);
    EXPECT_FALSE(overlayState.depthTest);
    EXPECT_FALSE(overlayState.culling);
    EXPECT_FALSE(overlayState.blending);
    EXPECT_EQ(overlayState.rasterizationMode, NLS::Render::ERasterizationMode::FILL);
}

TEST(EditorPipelineStatePresetsTests, TransparentOverlayPresetEnablesBlending)
{
    NLS::Render::PipelineState baseState;
    baseState.rasterizationMode = NLS::Render::ERasterizationMode::LINE;
    baseState.depthWriting = true;
    baseState.depthTest = true;
    baseState.culling = true;
    baseState.blending = false;

    const auto overlayState = NLS::Editor::CreateEditorTransparentOverlayPipelineState(baseState);

    EXPECT_FALSE(overlayState.depthWriting);
    EXPECT_FALSE(overlayState.depthTest);
    EXPECT_FALSE(overlayState.culling);
    EXPECT_TRUE(overlayState.blending);
    EXPECT_EQ(overlayState.rasterizationMode, NLS::Render::ERasterizationMode::FILL);
}

TEST(EditorPipelineStatePresetsTests, CameraIconPresetUsesDepthForSelfOcclusion)
{
    NLS::Render::PipelineState baseState;
    baseState.rasterizationMode = NLS::Render::ERasterizationMode::LINE;
    baseState.depthTest = false;
    baseState.depthWriting = false;
    baseState.depthFunc = NLS::Render::EComparaisonAlgorithm::GREATER;
    baseState.blending = true;
    baseState.culling = false;

    const auto state = NLS::Editor::CreateEditorCameraIconPipelineState(baseState);

    EXPECT_TRUE(state.depthTest);
    EXPECT_TRUE(state.depthWriting);
    EXPECT_EQ(state.depthFunc, NLS::Render::EComparaisonAlgorithm::LESS);
    EXPECT_FALSE(state.blending);
    EXPECT_TRUE(state.culling);
    EXPECT_EQ(state.cullFace, NLS::Render::ECullFace::BACK);
    EXPECT_EQ(state.rasterizationMode, NLS::Render::ERasterizationMode::FILL);
}

TEST(EditorPipelineStatePresetsTests, NoDepthPresetOnlyDisablesDepthTest)
{
    NLS::Render::PipelineState baseState;
    baseState.depthWriting = true;
    baseState.depthTest = true;
    baseState.culling = true;

    const auto noDepthState = NLS::Editor::CreateEditorNoDepthPipelineState(baseState);

    EXPECT_TRUE(noDepthState.depthWriting);
    EXPECT_FALSE(noDepthState.depthTest);
    EXPECT_TRUE(noDepthState.culling);
}

TEST(EditorPipelineStatePresetsTests, OutlineStencilPresetConfiguresStencilWriteAndBackfaceCulling)
{
    NLS::Render::PipelineState baseState;
    baseState.rasterizationMode = NLS::Render::ERasterizationMode::LINE;
    const auto stencilState = NLS::Editor::CreateEditorOutlineStencilPipelineState(baseState, 0xFFu, 3);

    EXPECT_TRUE(stencilState.stencilTest);
    EXPECT_EQ(stencilState.stencilWriteMask, 0xFFu);
    EXPECT_EQ(stencilState.stencilFuncRef, 3);
    EXPECT_EQ(stencilState.stencilFuncMask, 0xFFu);
    EXPECT_EQ(stencilState.stencilOpFail, NLS::Render::EOperation::REPLACE);
    EXPECT_EQ(stencilState.depthOpFail, NLS::Render::EOperation::REPLACE);
    EXPECT_EQ(stencilState.bothOpFail, NLS::Render::EOperation::REPLACE);
    EXPECT_EQ(stencilState.colorWriting.mask, 0x00);
    EXPECT_FALSE(stencilState.depthTest);
    EXPECT_TRUE(stencilState.culling);
    EXPECT_EQ(stencilState.cullFace, NLS::Render::ECullFace::BACK);
    EXPECT_EQ(stencilState.rasterizationMode, NLS::Render::ERasterizationMode::FILL);
}

TEST(EditorPipelineStatePresetsTests, OutlineStrokePresetConfiguresLineRasterizationAndStencilCompare)
{
    NLS::Render::PipelineState baseState;
    const auto outlineState = NLS::Editor::CreateEditorOutlineStrokePipelineState(baseState, 5, 0xFFu, 3.0f);

    EXPECT_TRUE(outlineState.stencilTest);
    EXPECT_EQ(outlineState.stencilOpFail, NLS::Render::EOperation::KEEP);
    EXPECT_EQ(outlineState.depthOpFail, NLS::Render::EOperation::KEEP);
    EXPECT_EQ(outlineState.bothOpFail, NLS::Render::EOperation::REPLACE);
    EXPECT_EQ(outlineState.stencilFuncOp, NLS::Render::EComparaisonAlgorithm::NOTEQUAL);
    EXPECT_EQ(outlineState.stencilFuncRef, 5);
    EXPECT_EQ(outlineState.stencilFuncMask, 0xFFu);
    EXPECT_EQ(outlineState.rasterizationMode, NLS::Render::ERasterizationMode::LINE);
    EXPECT_FALSE(outlineState.depthTest);
}

TEST(EditorPipelineStatePresetsTests, OutlineShellPresetKeepsDepthTestAndDisablesDepthWriting)
{
    NLS::Render::PipelineState baseState;
    baseState.depthWriting = true;
    baseState.depthTest = true;

    const auto outlineState = NLS::Editor::CreateEditorOutlineShellPipelineState(baseState, 7, 0xAAu);

    EXPECT_TRUE(outlineState.stencilTest);
    EXPECT_EQ(outlineState.stencilFuncOp, NLS::Render::EComparaisonAlgorithm::NOTEQUAL);
    EXPECT_EQ(outlineState.stencilFuncRef, 7);
    EXPECT_EQ(outlineState.stencilFuncMask, 0xAAu);
    EXPECT_TRUE(outlineState.depthTest);
    EXPECT_FALSE(outlineState.depthWriting);
    EXPECT_TRUE(outlineState.culling);
    EXPECT_EQ(outlineState.cullFace, NLS::Render::ECullFace::FRONT);
}

TEST(EditorPipelineStatePresetsTests, UnculledPresetDisablesCullingOnly)
{
    NLS::Render::PipelineState baseState;
    baseState.depthWriting = true;
    baseState.depthTest = true;
    baseState.culling = true;

    const auto unculledState = NLS::Editor::CreateEditorUnculledPipelineState(baseState);

    EXPECT_TRUE(unculledState.depthWriting);
    EXPECT_TRUE(unculledState.depthTest);
    EXPECT_FALSE(unculledState.culling);
}

TEST(EditorPipelineStatePresetsTests, GridPresetDisablesDepthWritingAndCullingWhileKeepingDepthTest)
{
    NLS::Render::PipelineState baseState;
    baseState.depthWriting = true;
    baseState.depthTest = true;
    baseState.culling = true;
    baseState.blending = false;

    const auto gridState = NLS::Editor::CreateEditorGridPipelineState(baseState);

    EXPECT_FALSE(gridState.depthWriting);
    EXPECT_TRUE(gridState.depthTest);
    EXPECT_FALSE(gridState.culling);
    EXPECT_TRUE(gridState.blending);
}

TEST(EditorPipelineStatePresetsTests, DebugLinePresetDisablesDepthWritingAndCullingWhileKeepingDepthTest)
{
    NLS::Render::PipelineState baseState;
    baseState.depthWriting = true;
    baseState.depthTest = true;
    baseState.culling = true;

    const auto debugLineState = NLS::Editor::CreateEditorDebugLinePipelineState(baseState);

    EXPECT_FALSE(debugLineState.depthWriting);
    EXPECT_TRUE(debugLineState.depthTest);
    EXPECT_FALSE(debugLineState.culling);
}

TEST(EditorPipelineStatePresetsTests, OverlayPresetCanBeCreatedDirectlyFromRendererBaseState)
{
    PresetTestRenderer renderer;
    renderer.m_baseState.depthWriting = true;
    renderer.m_baseState.depthTest = true;
    renderer.m_baseState.culling = true;

    const auto overlayState = NLS::Editor::CreateEditorOverlayPipelineState(renderer);

    EXPECT_FALSE(overlayState.depthWriting);
    EXPECT_FALSE(overlayState.depthTest);
    EXPECT_FALSE(overlayState.culling);
}

TEST(EditorPipelineStatePresetsTests, OutlineStrokePresetCanBeCreatedDirectlyFromRendererBaseState)
{
    PresetTestRenderer renderer;
    renderer.m_baseState.depthWriting = true;
    renderer.m_baseState.depthTest = true;

    const auto outlineState = NLS::Editor::CreateEditorOutlineStrokePipelineState(renderer, 7, 0xAAu, 2.5f);

    EXPECT_TRUE(outlineState.stencilTest);
    EXPECT_EQ(outlineState.stencilFuncRef, 7);
    EXPECT_EQ(outlineState.stencilFuncMask, 0xAAu);
    EXPECT_EQ(outlineState.rasterizationMode, NLS::Render::ERasterizationMode::LINE);
    EXPECT_FALSE(outlineState.depthTest);
}
