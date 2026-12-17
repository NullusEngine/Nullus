#include "EditorGridRenderer.h"
#include <Rendering/Resources/Shader.h>
#include <Rendering/RHI/BindingPointMap.h>
#include <Rendering/RHI/Core/RHIMesh.h>
#include <Rendering/Geometry/Vertex.h>
#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <utility>
#include <vector>

namespace NLS::Editor
{
namespace rhi = NLS::Render;
namespace
{
class GridMesh final : public rhi::RHIMesh
{
public:
    bool axes = false;
    std::shared_ptr<rhi::RHIBuffer> vertices,indices;
    std::shared_ptr<rhi::RHIBuffer> GetVertexBuffer() const override { return vertices; }
    std::shared_ptr<rhi::RHIBuffer> GetIndexBuffer() const override { return indices; }
    uint32_t GetVertexCount() const override { return axes ? 2 : 4; }
    uint32_t GetIndexCount() const override { return axes ? 2 : 6; }
    uint32_t GetVertexStride() const override { return sizeof(Render::Vertex); }
    rhi::IndexType GetIndexType() const override { return rhi::IndexType::UInt32; }
    Render::EPrimitiveMode GetPrimitiveMode() const override { return axes ? Render::EPrimitiveMode::LINES : Render::EPrimitiveMode::TRIANGLES; }
};
std::array<float,16> ShaderMatrix(const Maths::Matrix4& value)
{
    std::array<float,16> result{};
    for (size_t row = 0; row < 4; ++row) for (size_t column = 0; column < 4; ++column)
        result[column*4+row] = value.data[row*4+column];
    return result;
}
std::shared_ptr<rhi::RHIBuffer> UploadBytes(const std::shared_ptr<rhi::RHIDevice>& device,
    const void* data,size_t size,rhi::BufferUsageFlags usage)
{
    rhi::RHIBufferDesc desc; desc.size = size; desc.usage = usage; desc.memoryUsage = rhi::MemoryUsage::CPUToGPU;
    desc.debugName = "EditorGrid";
    rhi::RHIBufferUploadDesc upload; upload.data = data; upload.dataSize = size;
    return device->CreateBuffer(desc,upload);
}
template<class T> std::shared_ptr<rhi::RHIBuffer> Upload(const std::shared_ptr<rhi::RHIDevice>& device,
    const T& value,rhi::BufferUsageFlags usage)
{ return UploadBytes(device,&value,sizeof(value),usage); }
}
std::array<Render::DebugDrawPrimitive, 3> BuildEditorOriginAxes(const Maths::Vector3& eye, float extent, const Maths::Vector3& origin)
{
    std::array<Render::DebugDrawPrimitive,3> axes{};
    for (size_t axis = 0; axis < axes.size(); ++axis)
    {
        auto& line = axes[axis];
        line.type = Render::DebugDrawPrimitiveType::Line;
        line.options.category = Render::DebugDrawCategory::Grid;
        line.options.lifetime = Render::DebugDrawLifetime::Persistent();
        line.options.style.lineWidth = 1.0f;
        line.options.style.depthMode = Render::DebugDrawDepthMode::DepthTest;
        line.options.style.color = Maths::Vector3::Zero;
        line.options.style.color[axis] = 1;
        line.points[0] = line.points[1] = origin;
        line.points[0][axis] = eye[axis]-extent;
        line.points[1][axis] = eye[axis]+extent;
    }
    return axes;
}
Maths::Matrix4 BuildEditorGridModelMatrix(const Maths::Vector3& eye, const SceneGrid& grid, const float extent)
{
    const int axis = (std::clamp)(grid.normal, 0, 2);
    auto position = eye;
    position[axis] = grid.origin[axis];
    const std::array<Maths::Vector3, 3> rotations{{{0, 0, 90}, {0, 0, 0}, {-90, 0, 0}}};
    return Maths::Matrix4::Translation(position) * Maths::Matrix4::Rotation(Maths::Quaternion(rotations[axis])) * Maths::Matrix4::Scaling({extent, 1.0f, extent});
}
std::shared_ptr<const EditorGridShaders> CaptureEditorGridShaders(const Render::Shader& shader,rhi::NativeBackendType backend)
{
    const auto target = backend == rhi::NativeBackendType::DX12 ? Render::ShaderTargetPlatform::DXIL : Render::ShaderTargetPlatform::SPIRV;
    auto result = std::make_shared<EditorGridShaders>(); result->generation = shader.GetGeneration();
    for (const auto& artifact : shader.GetCompiledArtifacts())
    {
        if (artifact.targetPlatform != target || artifact.keywordHash != 0 || artifact.output.status != Render::ShaderCompilationStatus::Succeeded) continue;
        auto* module = artifact.stage == Render::ShaderCompilationStage::Vertex ? &result->vertex : artifact.stage == Render::ShaderCompilationStage::Pixel ? &result->fragment : nullptr;
        if (!module) continue;
        module->stage = artifact.stage == Render::ShaderCompilationStage::Vertex ? rhi::ShaderStage::Vertex : rhi::ShaderStage::Fragment;
        module->targetBackend = backend; module->entryPoint = artifact.entryPoint; module->bytecode = artifact.output.bytecode;
    }
    return result->vertex.bytecode.empty() || result->fragment.bytecode.empty() ? nullptr : result;
}
struct EditorGridRenderer::State
{
    struct PreparedDraw
    {
        std::vector<std::byte> frameConstants, materialConstants, modelConstants;
        Render::RecordedDrawCommandInput draw;
    };
    struct ConstantBlock
    {
        std::vector<std::byte> bytes;
        std::shared_ptr<rhi::RHIBuffer> buffer;
        std::shared_ptr<rhi::RHIBindingSet> bindings;
    };
    std::shared_ptr<rhi::RHIDevice> device;
    std::shared_ptr<const EditorGridShaders> shaders;
    rhi::RHIRenderTargetLayoutDesc targets;
    std::shared_ptr<rhi::RHIGraphicsPipeline> pipeline;
    std::array<std::shared_ptr<rhi::RHIBindingLayout>,3> layouts;
    std::shared_ptr<GridMesh> mesh;
    // Keep one plane or all three axes. Replaced snapshots remain owned by
    // already published draws, so camera changes never rewrite in-flight data.
    std::array<PreparedDraw,3> preparedDraws;
    size_t preparedDrawCount = 0;
    size_t nextPreparedDraw = 0;
    std::array<std::vector<ConstantBlock>,3> constantBlocks;
    struct UploadPage
    {
        std::shared_ptr<rhi::RHIBuffer> buffer;
        uint64_t cursor = 0;
    };
    std::vector<UploadPage> uploadPages;
    size_t activeUploadPage = 0;

    std::pair<std::shared_ptr<rhi::RHIBuffer>,uint64_t> UploadConstants(std::span<const std::byte> bytes)
    {
        constexpr uint64_t pageSize = 64u * 1024u;
        constexpr uint64_t alignment = 256u;
        constexpr size_t maxPages = 8;
        if (bytes.empty() || bytes.size() > pageSize)
            return {UploadBytes(device,bytes.data(),bytes.size(),rhi::BufferUsageFlags::Uniform),0};
        const uint64_t alignedSize = (bytes.size()+alignment-1) & ~(alignment-1);
        size_t selected = uploadPages.size();
        if (!uploadPages.empty() && alignedSize <= pageSize-uploadPages[activeUploadPage].cursor)
            selected = activeUploadPage;
        else
            for (size_t index = 0; index < uploadPages.size(); ++index)
                if (uploadPages[index].buffer.use_count() == 1)
                {
                    // Published bindings and commands retain strong buffer owners.
                    // Rewind only after every captured range has been released.
                    selected = index;
                    uploadPages[index].cursor = 0;
                    break;
                }
        if (selected == uploadPages.size())
        {
            if (uploadPages.size() == maxPages)
                return {UploadBytes(device,bytes.data(),bytes.size(),rhi::BufferUsageFlags::Uniform),0};
            rhi::RHIBufferDesc desc;
            desc.size = pageSize; desc.usage = rhi::BufferUsageFlags::Uniform;
            desc.memoryUsage = rhi::MemoryUsage::CPUToGPU; desc.debugName = "EditorGridConstantPage";
            auto page = device->CreateBuffer(desc);
            if (!page) return {};
            uploadPages.push_back({std::move(page),0});
        }
        auto& page = uploadPages[selected];
        rhi::RHIBufferUploadDesc upload;
        upload.data = bytes.data(); upload.dataSize = bytes.size(); upload.destinationOffset = page.cursor;
        upload.debugName = "EditorGridConstantRange";
        if (!page.buffer->UpdateData(upload).Succeeded()) return {};
        const auto offset = page.cursor;
        page.cursor += alignedSize;
        activeUploadPage = selected;
        return {page.buffer,offset};
    }
};
EditorGridRenderer::EditorGridRenderer() = default;
EditorGridRenderer::~EditorGridRenderer() = default;
std::optional<Render::RecordedDrawCommandInput> EditorGridRenderer::Prepare(
    std::shared_ptr<rhi::RHIDevice> device,const std::shared_ptr<const EditorGridShaders>& shaders,
    const rhi::RHIRenderTargetLayoutDesc& targets,const Maths::Matrix4& viewProjection,
    const Maths::Vector3& eye,const Maths::Vector3& color,std::string& error,const bool planarXY)
{
    return Prepare(std::move(device), shaders, targets, viewProjection, eye, color, error, SceneGrid{planarXY ? 2 : 1});
}

std::optional<Render::RecordedDrawCommandInput> EditorGridRenderer::Prepare(
    std::shared_ptr<rhi::RHIDevice> device, const std::shared_ptr<const EditorGridShaders>& shaders,
    const rhi::RHIRenderTargetLayoutDesc& targets, const Maths::Matrix4& viewProjection,
    const Maths::Vector3& eye, const Maths::Vector3& color, std::string& error, const SceneGrid& grid)
{
    const std::array<float, 12> material{color.x, color.y, color.z, static_cast<float>(grid.normal), grid.spacing.x, grid.spacing.y, grid.spacing.z, grid.opacity, grid.origin.x, grid.origin.y, grid.origin.z, 0};
    return PrepareHelper(m_state, false, std::move(device), shaders, targets, viewProjection, eye, std::as_bytes(std::span(material)), error, grid);
}
std::optional<std::array<Render::RecordedDrawCommandInput, 3>> EditorGridRenderer::PrepareAxes(
    std::shared_ptr<rhi::RHIDevice> device, const std::shared_ptr<const EditorGridShaders>& shaders,
    const rhi::RHIRenderTargetLayoutDesc& targets, const Maths::Matrix4& viewProjection, const Maths::Vector3& eye, std::string& error,
    const Maths::Vector3& origin)
{
    std::array<Render::RecordedDrawCommandInput,3> draws;
    const auto axes = BuildEditorOriginAxes(eye, 5000.0f, origin);
    for (size_t index = 0; index < axes.size(); ++index)
    {
        const auto& axis = axes[index];
        const std::array<std::array<float,4>,4> material{{
            {axis.points[0].x,axis.points[0].y,axis.points[0].z,0},
            {axis.points[1].x,axis.points[1].y,axis.points[1].z,0},{0,0,0,0},
            {axis.options.style.color.x,axis.options.style.color.y,axis.options.style.color.z,0}}};
        auto draw = PrepareHelper(m_axesState,true,device,shaders,targets,viewProjection,eye,std::as_bytes(std::span(&material,1)),error);
        if (!draw) return std::nullopt;
        draws[index] = std::move(*draw);
    }
    return draws;
}
std::optional<Render::RecordedDrawCommandInput> EditorGridRenderer::PrepareHelper(
    std::unique_ptr<State>& cache, bool axes, std::shared_ptr<rhi::RHIDevice> device,
    const std::shared_ptr<const EditorGridShaders>& shaders, const rhi::RHIRenderTargetLayoutDesc& targets,
    const Maths::Matrix4& viewProjection, const Maths::Vector3& eye, std::span<const std::byte> material, std::string& error, const SceneGrid& grid)
{
    if (!device || !shaders || targets.colorFormats.size() != 1) { error = "Editor grid shader or render target is unavailable"; return std::nullopt; }
    const auto sameTargets = [](const auto& a,const auto& b)
    { return a.colorFormats == b.colorFormats && a.colorSpaces == b.colorSpaces && a.depthFormat == b.depthFormat && a.hasDepth == b.hasDepth && a.sampleCount == b.sampleCount; };
    if (!cache || cache->device != device || cache->shaders != shaders || !sameTargets(cache->targets,targets))
    {
        auto state = std::make_unique<State>(); state->device = device; state->shaders = shaders; state->targets = targets;
        rhi::RHIPipelineLayoutDesc pipelineLayout; pipelineLayout.bindingLayouts.resize(3);
        constexpr std::array<uint32_t,3> spaces{0,2,3};
        for (size_t index = 0; index < spaces.size(); ++index)
        {
            rhi::RHIBindingLayoutDesc layout;
            layout.entries.push_back({"EditorGridConstants",rhi::BindingType::UniformBuffer,static_cast<uint32_t>(index),0,1,rhi::ShaderStageMask::AllGraphics,spaces[index],0});
            state->layouts[index] = device->CreateBindingLayout(layout); pipelineLayout.bindingLayouts[index] = state->layouts[index];
            if (!state->layouts[index]) { error = "Editor grid binding layout creation failed"; return std::nullopt; }
        }
        rhi::RHIGraphicsPipelineDesc pipeline; pipeline.pipelineLayout = device->CreatePipelineLayout(pipelineLayout);
        pipeline.vertexShader = device->CreateShaderModule(shaders->vertex); pipeline.fragmentShader = device->CreateShaderModule(shaders->fragment);
        pipeline.renderTargetLayout = targets; pipeline.rasterState.cullEnabled = false;
        pipeline.depthStencilState.depthTest = targets.hasDepth; pipeline.depthStencilState.depthWrite = false;
        pipeline.blendState.enabled = !axes; rhi::RHIRenderTargetBlendStateDesc blend; blend.blendEnable = !axes;
        pipeline.blendState.renderTargets = {blend}; pipeline.debugName = axes ? "EditorOriginAxes" : "EditorGrid";
        pipeline.primitiveTopology = axes ? rhi::PrimitiveTopology::LineList : rhi::PrimitiveTopology::TriangleList;
        using Vertex = Render::Vertex;
        pipeline.vertexBuffers = {{0,sizeof(Vertex),false}};
        pipeline.vertexAttributes = {
            {0,0,offsetof(Vertex,position),12,rhi::RHIVertexSemantic::Position,0},
            {1,0,offsetof(Vertex,texCoords),8,rhi::RHIVertexSemantic::TexCoord,0},
            {2,0,offsetof(Vertex,normals),12,rhi::RHIVertexSemantic::Normal,0},
            {3,0,offsetof(Vertex,tangent),12,rhi::RHIVertexSemantic::TexCoord,1},
            {4,0,offsetof(Vertex,bitangent),12,rhi::RHIVertexSemantic::TexCoord,2}};
        state->pipeline = device->CreateGraphicsPipeline(pipeline);
        constexpr std::array<float,12> positions{-1,0,-1,1,0,-1,1,0,1,-1,0,1};
        std::array<Vertex,4> vertices{};
        for (size_t index = 0; index < vertices.size(); ++index) std::copy_n(positions.data()+3*index,3,vertices[index].position);
        constexpr std::array<uint32_t,6> indices{0,1,2,0,2,3};
        state->mesh = std::make_shared<GridMesh>();
        state->mesh->axes = axes;
        state->mesh->vertices = Upload(device,vertices,rhi::BufferUsageFlags::Vertex);
        state->mesh->indices = Upload(device,indices,rhi::BufferUsageFlags::Index);
        if (!state->pipeline || !state->mesh->vertices || !state->mesh->indices) { error = "Editor grid pipeline creation failed"; return std::nullopt; }
        cache = std::move(state);
    }
    struct Frame { std::array<float,16> viewProjection; std::array<float,4> eye; std::array<float,16> noTranslation{}; };
    static_assert(sizeof(Frame) == sizeof(float) * 36);
    const Frame frame{ShaderMatrix(viewProjection),{eye.x,eye.y,eye.z,0},{}};
    const auto model = ShaderMatrix(BuildEditorGridModelMatrix(eye, grid));
    const auto frameBytes = std::as_bytes(std::span(&frame,1));
    const auto modelBytes = std::as_bytes(std::span(&model,1));
    const auto matches = [](const std::vector<std::byte>& saved,std::span<const std::byte> current)
    { return std::equal(saved.begin(),saved.end(),current.begin(),current.end()); };
    for (size_t index = 0; index < cache->preparedDrawCount; ++index)
    {
        const auto& prepared = cache->preparedDraws[index];
        if (matches(prepared.frameConstants,frameBytes) && matches(prepared.materialConstants,material) &&
            matches(prepared.modelConstants,modelBytes))
        {
            error.clear();
            return prepared.draw;
        }
    }
    struct Owner { std::array<std::shared_ptr<rhi::RHIBuffer>,3> buffers; std::shared_ptr<rhi::RHIDevice> device; };
    auto owner = std::make_shared<Owner>(); owner->device = device;
    std::array<std::shared_ptr<rhi::RHIBindingSet>,3> sets;
    const std::array<std::span<const std::byte>,3> constants{frameBytes,material,modelBytes};
    for (size_t index = 0; index < sets.size(); ++index)
    {
        auto& blocks = cache->constantBlocks[index];
        for (size_t block = 0; block < blocks.size(); ++block)
            if (matches(blocks[block].bytes,constants[index]))
            {
                owner->buffers[index] = blocks[block].buffer;
                sets[index] = blocks[block].bindings;
                // Keep all axes' material blocks hot while their camera
                // constants change; published blocks remain immutable.
                std::rotate(blocks.begin()+block,blocks.begin()+block+1,blocks.end());
                break;
            }
        if (sets[index]) continue;
        const auto uploaded = cache->UploadConstants(constants[index]);
        owner->buffers[index] = uploaded.first;
        if (!owner->buffers[index]) { error = "Editor grid constants allocation failed"; return std::nullopt; }
        rhi::RHIBindingSetDesc desc; desc.layout = cache->layouts[index];
        rhi::RHIBindingSetEntry entry; entry.type = rhi::BindingType::UniformBuffer; entry.buffer = owner->buffers[index];
        entry.bufferOffset = uploaded.second; entry.bufferRange = constants[index].size();
        desc.entries = {entry}; sets[index] = device->CreateBindingSet(desc);
        if (!sets[index]) { error = "Editor grid constants binding failed"; return std::nullopt; }

        {
            State::ConstantBlock block;
            block.bytes.assign(constants[index].begin(),constants[index].end());
            block.buffer = owner->buffers[index]; block.bindings = sets[index];
            const size_t capacity = axes && index == 1 ? 3u : 1u;
            if (blocks.size() == capacity) blocks.erase(blocks.begin());
            blocks.push_back(std::move(block));
        }
    }
    Render::RecordedDrawCommandInput draw; draw.pipeline = cache->pipeline; draw.mesh = cache->mesh;
    draw.frameBindingSet = sets[0]; draw.materialBindingSet = sets[1]; draw.objectBindingSet = sets[2];
    draw.instanceCount = 1; draw.vertexCount = cache->mesh->GetIndexCount(); draw.objectBindingImmutable = true; draw.resourceOwner = owner;

    {
        State::PreparedDraw prepared;
        prepared.frameConstants.assign(frameBytes.begin(),frameBytes.end());
        prepared.materialConstants.assign(material.begin(),material.end());
        prepared.modelConstants.assign(modelBytes.begin(),modelBytes.end());
        prepared.draw = draw;
        cache->preparedDraws[cache->nextPreparedDraw] = std::move(prepared);
        const size_t capacity = axes ? 3u : 1u;
        cache->preparedDrawCount = std::min(cache->preparedDrawCount + 1,capacity);
        cache->nextPreparedDraw = (cache->nextPreparedDraw + 1) % capacity;
    }
    error.clear(); return draw;
}
void EditorGridRenderer::Record(rhi::RHICommandBuffer& commands,const Render::RecordedDrawCommandInput& draw,const rhi::RHIRenderPassDesc& pass)
{
    // These targets can already contain scene/preview pixels. Use the same
    // explicit attachment transitions as the particle renderer to preserve them.
    rhi::RHIBarrierDesc barriers;
    const auto transition = [&](const std::shared_ptr<rhi::RHITextureView>& view,rhi::ResourceState state,rhi::PipelineStageMask stages,rhi::AccessMask access)
    {
        barriers.textureBarriers.push_back({view->GetTexture(),view->GetTexture()->GetState(),state,view->GetDesc().subresourceRange,
            rhi::PipelineStageMask::AllCommands,stages,rhi::AccessMask::MemoryRead|rhi::AccessMask::MemoryWrite,access});
    };
    for (const auto& color : pass.colorAttachments)
        transition(color.view,rhi::ResourceState::RenderTarget,rhi::PipelineStageMask::RenderTarget,rhi::AccessMask::ColorAttachmentRead|rhi::AccessMask::ColorAttachmentWrite);
    if (pass.depthStencilAttachment)
        transition(pass.depthStencilAttachment->view,pass.depthStencilAttachment->readOnlyDepthStencil ? rhi::ResourceState::DepthRead : rhi::ResourceState::DepthWrite,
            rhi::PipelineStageMask::DepthStencil,pass.depthStencilAttachment->readOnlyDepthStencil ? rhi::AccessMask::DepthStencilRead : rhi::AccessMask::DepthStencilRead|rhi::AccessMask::DepthStencilWrite);
    const auto transitioned = commands.BarrierChecked(barriers);
    if (!transitioned.Succeeded()) throw std::runtime_error(transitioned.message);
    auto external = pass; external.attachmentsRequireExternalStateTransitions = true;
    commands.BeginRenderPass(external); commands.SetViewport({0,0,static_cast<float>(pass.renderArea.width),static_cast<float>(pass.renderArea.height),0,1});
    commands.SetScissor(pass.renderArea); commands.BindGraphicsPipeline(draw.pipeline);
    commands.BindBindingSet(rhi::BindingPointMap::kFrameDescriptorSet,draw.frameBindingSet);
    commands.BindBindingSet(rhi::BindingPointMap::kMaterialDescriptorSet,draw.materialBindingSet);
    commands.BindBindingSet(rhi::BindingPointMap::kObjectDescriptorSet,draw.objectBindingSet);
    commands.BindVertexBuffer(0,{draw.mesh->GetVertexBuffer(),0,draw.mesh->GetVertexStride()});
    commands.BindIndexBuffer({draw.mesh->GetIndexBuffer(),0,draw.mesh->GetIndexType()});
    commands.DrawIndexed(draw.vertexCount,draw.instanceCount,draw.vertexStart,0,0); commands.EndRenderPass();
}
}
