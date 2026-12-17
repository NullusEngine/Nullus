#include "Rendering/Context/FrameDebugCapture.h"

#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/BindingPointMap.h"
#include "Rendering/RHI/Core/RHICommand.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/RHI/Core/RHISync.h"

#include <unordered_map>
#include <utility>

namespace NLS::Render
{
std::shared_ptr<RHITexture> DriverUIAccess::ReplayFrameDebugToEvent(
    Driver& driver,
    const std::vector<FrameReplayCommand>& stream,
    const size_t targetEventIndex,
    std::string& error,
    const int32_t attachment)
{
    error.clear();
    const auto device = DriverRendererAccess::GetExplicitDevice(driver);
    if (device == nullptr)
    {
        error = "no explicit device available";
        return nullptr;
    }
    const auto queue = device->GetQueue(QueueType::Graphics);
    const auto pool = device->CreateCommandPool(QueueType::Graphics, "FrameDebugReplay");
    const auto fence = device->CreateFence("FrameDebugReplayFence");
    if (queue == nullptr || pool == nullptr || fence == nullptr)
    {
        error = "replay queue/pool/fence creation failed";
        return nullptr;
    }
    const auto commandBuffer = pool->CreateCommandBuffer("FrameDebugReplayFrame");
    if (commandBuffer == nullptr)
    {
        error = "replay command buffer creation failed";
        return nullptr;
    }

    std::unordered_map<RHITexture*, std::shared_ptr<RHITexture>> textureClones;
    std::unordered_map<RHITextureView*, std::shared_ptr<RHITextureView>> viewClones;
    const auto cloneTexture = [&](const std::shared_ptr<RHITexture>& source) -> std::shared_ptr<RHITexture> {
        if (source == nullptr)
            return nullptr;
        const auto found = textureClones.find(source.get());
        if (found != textureClones.end())
            return found->second;
        auto desc = source->GetDesc();
        desc.usage = static_cast<TextureUsageFlags>(static_cast<uint32_t>(desc.usage) & ~static_cast<uint32_t>(TextureUsageFlags::Present));
        desc.usage = desc.usage | TextureUsageFlags::Sampled | TextureUsageFlags::CopySrc | TextureUsageFlags::CopyDst;
        desc.debugName += "_Replay";
        auto clone = device->CreateTexture(desc);
        if (clone != nullptr)
            textureClones.emplace(source.get(), clone);
        return clone;
    };
    const auto cloneView = [&](const std::shared_ptr<RHITextureView>& sourceView) -> std::shared_ptr<RHITextureView> {
        if (sourceView == nullptr)
            return nullptr;
        const auto found = viewClones.find(sourceView.get());
        if (found != viewClones.end())
            return found->second;
        const auto cloneTex = cloneTexture(sourceView->GetTexture());
        if (cloneTex == nullptr)
            return nullptr;
        auto clone = device->CreateTextureView(cloneTex, sourceView->GetDesc());
        if (clone != nullptr)
            viewClones.emplace(sourceView.get(), clone);
        return clone;
    };

    std::unordered_map<RHIBuffer*, std::shared_ptr<RHIBuffer>> bufferClones;
    std::unordered_map<RHIBindingSet*, std::shared_ptr<RHIBindingSet>> setClones;
    const auto prepareWrites = [&](const std::shared_ptr<RHIBindingSet>& set)
    {
        if (!set)
            return true;
        for (const auto& binding : set->GetDesc().entries)
        {
            if (binding.type == BindingType::RWTexture && binding.textureView && !cloneView(binding.textureView))
                return false;
            if (binding.type != BindingType::StorageBuffer || !binding.buffer || bufferClones.contains(binding.buffer.get()))
                continue;
            auto desc = binding.buffer->GetDesc();
            desc.debugName += "_Replay";
            desc.usage = desc.usage | BufferUsageFlags::CopyDst | BufferUsageFlags::CopySrc;
            desc.memoryUsage = MemoryUsage::GPUOnly;
            auto target = device->CreateBuffer(desc);
            if (!target)
                return false;
            bufferClones.emplace(binding.buffer.get(), std::move(target));
        }
        return true;
    };
    for (const auto& entry : stream)
    {
        if (entry.eventIndex > targetEventIndex)
            break;
        if (!prepareWrites(entry.frameSet) || !prepareWrites(entry.materialSet) || !prepareWrites(entry.passSet) || !prepareWrites(entry.objectSet))
        {
            error = "graphics write resource clone failed";
            return nullptr;
        }
        for (const auto& [slot, set] : entry.computeSets)
        {
            if (!prepareWrites(set))
            {
                error = "compute write resource clone failed";
                return nullptr;
            }
        }
    }
    const auto resolveBuffer = [&](const std::shared_ptr<RHIBuffer>& buffer)
    {
        const auto found = bufferClones.find(buffer.get());
        return found == bufferClones.end() ? buffer : found->second;
    };
    const auto bindSet = [&](uint32_t slot, const std::shared_ptr<RHIBindingSet>& set)
    {
        if (!set)
            return true;
        auto desc = set->GetDesc();
        bool changed = false;
        for (auto& binding : desc.entries)
        {
            if (binding.buffer && bufferClones.contains(binding.buffer.get()))
            {
                binding.buffer = resolveBuffer(binding.buffer);
                changed = true;
            }
            if (binding.textureView && textureClones.contains(binding.textureView->GetTexture().get()))
            {
                binding.textureView = cloneView(binding.textureView);
                if (!binding.textureView)
                    return false;
                changed = true;
            }
        }
        if (!changed)
        {
            commandBuffer->BindBindingSet(slot, set);
            return true;
        }
        auto& replacement = setClones[set.get()];
        if (!replacement)
            replacement = device->CreateBindingSet(desc);
        if (!replacement)
            return false;
        commandBuffer->BindBindingSet(slot, replacement);
        return true;
    };
    commandBuffer->Begin();
    bool inPass = false;
    std::shared_ptr<RHITexture> currentTarget;
    for (const auto& entry : stream)
    {
        if (entry.eventIndex > targetEventIndex)
            break;
        switch (entry.kind)
        {
        case FrameReplayKind::PassBegin:
        {
            auto passDesc = entry.passDesc;
            for (auto& attachment : passDesc.colorAttachments)
                attachment.view = cloneView(attachment.view);
            if (passDesc.depthStencilAttachment.has_value() &&
                passDesc.depthStencilAttachment->view != nullptr)
                passDesc.depthStencilAttachment->view = cloneView(passDesc.depthStencilAttachment->view);
            passDesc.attachmentsRequireExternalStateTransitions = false;
            for (auto& color : passDesc.colorAttachments)
                color.storeOp = StoreOp::Store;
            if (passDesc.depthStencilAttachment)
            {
                passDesc.depthStencilAttachment->depthStoreOp = StoreOp::Store;
                passDesc.depthStencilAttachment->stencilStoreOp = StoreOp::Store;
            }
            commandBuffer->BeginRenderPass(passDesc);
            inPass = true;
            currentTarget.reset();
            if (attachment < 0 && passDesc.depthStencilAttachment && passDesc.depthStencilAttachment->view)
                currentTarget = passDesc.depthStencilAttachment->view->GetTexture();
            if (attachment >= 0 && static_cast<size_t>(attachment) < passDesc.colorAttachments.size())
            {
                const auto& view = passDesc.colorAttachments[attachment].view;
                if (view)
                    currentTarget = view->GetTexture();
            }
            if (entry.hasViewport)
            {
                commandBuffer->SetViewport(entry.viewport);
                commandBuffer->SetScissor({static_cast<int32_t>(entry.viewport.x),
                    static_cast<int32_t>(entry.viewport.y),
                    static_cast<uint32_t>(entry.viewport.width),
                    static_cast<uint32_t>(entry.viewport.height)});
            }
            break;
        }
        case FrameReplayKind::PassEnd:
            if (inPass)
            {
                commandBuffer->EndRenderPass();
                inPass = false;
            }
            break;
        case FrameReplayKind::Draw:
        {
            if (entry.pipeline != nullptr)
                commandBuffer->BindGraphicsPipeline(entry.pipeline);
            if (!bindSet(BindingPointMap::kFrameDescriptorSet, entry.frameSet) || !bindSet(BindingPointMap::kObjectDescriptorSet, entry.objectSet) || !bindSet(BindingPointMap::kPassDescriptorSet, entry.passSet) || !bindSet(BindingPointMap::kMaterialDescriptorSet, entry.materialSet))
            {
                error = "graphics binding set clone failed";
                commandBuffer->EndRenderPass();
                commandBuffer->End();
                return nullptr;
            }
            if (entry.pushConstantBytesUsed > 0u)
            {
                commandBuffer->PushConstants(
                    static_cast<ShaderStageMask>(entry.pushConstantStageMask),
                    0u,
                    entry.pushConstantBytesUsed,
                    entry.pushConstantBytes.data());
            }
            if (entry.vertexBuffer != nullptr)
                commandBuffer->BindVertexBuffer(0, {resolveBuffer(entry.vertexBuffer), entry.vertexBufferOffset, entry.vertexStride});
            if (entry.indexBuffer != nullptr)
                commandBuffer->BindIndexBuffer({resolveBuffer(entry.indexBuffer), entry.indexOffset, entry.indexType});
            switch (entry.drawVariant)
            {
            case FrameReplayDrawVariant::DirectNonIndexed:
                (void)commandBuffer->DrawChecked(entry.countA, entry.countB, entry.countC,
                    static_cast<uint32_t>(entry.countD));
                break;
            case FrameReplayDrawVariant::DirectIndexed:
                (void)commandBuffer->DrawIndexedChecked(entry.countA, entry.countB, entry.countC,
                    entry.countD, 0u);
                break;
            case FrameReplayDrawVariant::ProceduralIndirect:
                if (entry.indirectArguments != nullptr)
                    (void)commandBuffer->DrawIndirect(resolveBuffer(entry.indirectArguments), entry.indirectOffset);
                break;
            case FrameReplayDrawVariant::IndexedIndirect:
                if (entry.indirectArguments != nullptr)
                    (void)commandBuffer->DrawIndexedIndirect(resolveBuffer(entry.indirectArguments), entry.indirectOffset);
                break;
            }
            break;
        }
        case FrameReplayKind::Dispatch:
        {
            if (entry.computePipeline != nullptr)
                commandBuffer->BindComputePipeline(entry.computePipeline);
            for (const auto& [setIndex, bindingSet] : entry.computeSets)
            {
                if (!bindSet(setIndex, bindingSet))
                {
                    error = "compute binding set clone failed";
                    commandBuffer->End();
                    return nullptr;
                }
            }
            if (entry.dispatchIndirect)
            {
                if (entry.indirectArguments != nullptr)
                    (void)commandBuffer->DispatchIndirect(resolveBuffer(entry.indirectArguments), entry.indirectOffset);
            }
            else
            {
                commandBuffer->Dispatch(entry.countA, entry.countB, entry.countC);
            }
            break;
        }
        case FrameReplayKind::CopyTexture:
        {
            auto copyDesc = entry.copyDesc;
            if (copyDesc.source != nullptr)
            {
                if (const auto found = textureClones.find(copyDesc.source.get()); found != textureClones.end())
                    copyDesc.source = found->second;
            }
            copyDesc.destination = cloneTexture(copyDesc.destination);
            if (copyDesc.source && copyDesc.destination)
            {
                commandBuffer->CopyTexture(copyDesc);
                currentTarget = copyDesc.destination;
            }
            break;
        }
        default:
            break;
        }
    }
    if (inPass)
        commandBuffer->EndRenderPass();
    if (currentTarget != nullptr)
    {
        RHIBarrierDesc toReadable;
        toReadable.textureBarriers.push_back(
            {currentTarget, ResourceState::Unknown, attachment < 0 ? ResourceState::CopySrc : ResourceState::ShaderRead});
        commandBuffer->Barrier(toReadable);
    }
    commandBuffer->End();

    RHISubmitDesc submit;
    submit.commandBuffers = {commandBuffer};
    submit.signalFence = fence;
    const auto submitted = queue->SubmitChecked(submit);
    if (!submitted.Succeeded())
    {
        error = submitted.message;
        return nullptr;
    }
    if (!fence->Wait(10ull * 1000ull * 1000ull * 1000ull))
    {
        error = "replay fence wait failed";
        return nullptr;
    }
    fence->Reset();
    if (currentTarget == nullptr)
        error = "selected attachment unavailable at the target event";
    return currentTarget;
}
}
