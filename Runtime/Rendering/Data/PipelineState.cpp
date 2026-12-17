/**
* @project: Overload
* @author: Overload Tech.
* @licence: MIT
*/

#include "Rendering/Data/PipelineState.h"

NLS::Render::PipelineState::PipelineState() :
    colorWriting{true, true, true, true},
    blending(false),
    depthWriting(true),
    culling(true),
    dither(false),
    polygonOffsetFill(false),
    sampleAlphaToCoverage(false),
    depthTest(true),
    scissorTest(false),
    stencilTest(false),
    multisample(true),
    rasterizationMode(ERasterizationMode::FILL),
    stencilFuncOp(EComparaisonAlgorithm::ALWAYS),
    stencilFuncRef(0x00),
    stencilFuncMask(0xFF),
    stencilWriteMask(0xFF),
    stencilOpFail(EOperation::KEEP),
    depthOpFail(EOperation::KEEP),
    bothOpFail(EOperation::KEEP),
    depthFunc(EComparaisonAlgorithm::LESS),
    cullFace(ECullFace::BACK),
    lineWidthPow2(0x00)
{
}
