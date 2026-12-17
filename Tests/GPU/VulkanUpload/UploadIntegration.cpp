#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "Rendering/RHI/Backends/RHIDeviceFactory.h"
#include "Rendering/RHI/Backends/Vulkan/VulkanExplicitDeviceFactory.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Utils/UploadContext/UploadContext.h"

namespace
{
    void Require(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    std::shared_ptr<NLS::Render::RHIDevice> CreateDevice()
    {
        // A real Vulkan device without a window, Editor, Node or model service.
        VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        application.pApplicationName = "NullusUploadIntegration";
        application.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        instanceInfo.pApplicationInfo = &application;
        VkInstance instance{};
        Require(vkCreateInstance(&instanceInfo, nullptr, &instance) == VK_SUCCESS, "vkCreateInstance failed");
        uint32_t count = 0;
        Require(vkEnumeratePhysicalDevices(instance, &count, nullptr) == VK_SUCCESS && count, "No Vulkan device");
        std::vector<VkPhysicalDevice> physicalDevices(count);
        Require(vkEnumeratePhysicalDevices(instance, &count, physicalDevices.data()) == VK_SUCCESS, "Device enumeration failed");
        const auto physical = physicalDevices.front();
        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families.data());
        uint32_t family = 0;
        while (family < familyCount && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) ++family;
        Require(family < familyCount, "No graphics queue");
        const float priority = 1.0f;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueFamilyIndex = family;
        queueInfo.queueCount = 1;
        queueInfo.pQueuePriorities = &priority;
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.queueCreateInfoCount = 1;
        deviceInfo.pQueueCreateInfos = &queueInfo;
        VkDevice nativeDevice{};
        Require(vkCreateDevice(physical, &deviceInfo, nullptr, &nativeDevice) == VK_SUCCESS, "vkCreateDevice failed");
        VkQueue queue{};
        vkGetDeviceQueue(nativeDevice, family, 0, &queue);
        return NLS::Render::CreateNativeVulkanExplicitDevice(
            instance, physical, nativeDevice, queue, nullptr, nullptr, family, {}, "Test", "Vulkan GPU");
    }

#if defined(NULLUS_UI_VERTEX_SPIRV)
    void VerifyOverlayPixels(const std::shared_ptr<NLS::Render::RHIDevice>& device)
    {
        using namespace NLS::Render;
        const auto shader = [&](const char* path, ShaderStage stage, const char* entry) {
            std::ifstream file(path, std::ios::binary);
            Require(file.good(), "Compiled overlay shader missing");
            RHIShaderModuleDesc desc;
            desc.stage = stage;
            desc.targetBackend = NativeBackendType::Vulkan;
            desc.entryPoint = entry;
            desc.bytecode.assign(std::istreambuf_iterator<char>(file), {});
            return device->CreateShaderModule(desc);
        };
        RHIBindingLayoutDesc bindings;
        bindings.entries.push_back({"FontAtlasTexture", BindingType::Texture, 0, 0, 1, ShaderStageMask::Fragment});
        bindings.entries.push_back({"FontAtlasSampler", BindingType::Sampler, 0, 1, 1, ShaderStageMask::Fragment});
        auto layout = device->CreateBindingLayout(bindings);
        RHIPipelineLayoutDesc pipelineLayout;
        pipelineLayout.bindingLayouts.push_back(layout);
        pipelineLayout.pushConstants.push_back({ShaderStageMask::Vertex, 0, 16});
        RHIGraphicsPipelineDesc pipelineDesc;
        pipelineDesc.pipelineLayout = device->CreatePipelineLayout(pipelineLayout);
        pipelineDesc.vertexShader = shader(NULLUS_UI_VERTEX_SPIRV, ShaderStage::Vertex, "VSMain");
        pipelineDesc.fragmentShader = shader(NULLUS_UI_PIXEL_SPIRV, ShaderStage::Fragment, "PSMain");
        pipelineDesc.renderTargetLayout.colorFormats.push_back(TextureFormat::RGBA8);
        pipelineDesc.rasterState.cullEnabled = false;
        pipelineDesc.depthStencilState.depthTest = false;
        pipelineDesc.depthStencilState.depthWrite = false;
        // Same vertex locations/stride as RHIUiOverlayRenderer, with a known
        // nonzero RGBA value. A shader input mismatch must fail pixel comparison.
        pipelineDesc.vertexBuffers.push_back({0, 32, false});
        pipelineDesc.vertexAttributes.push_back({0, 0, 0, 8});
        pipelineDesc.vertexAttributes.push_back({1, 0, 8, 8});
        pipelineDesc.vertexAttributes.push_back({2, 0, 16, 16, RHIVertexSemantic::TexCoord, 1});
        auto pipeline = device->CreateGraphicsPipeline(pipelineDesc);
        Require(pipeline != nullptr, "Overlay pipeline creation failed");
        RHITextureDesc atlasDesc;
        atlasDesc.extent = {1, 1, 1};
        atlasDesc.usage = TextureUsageFlags::Sampled | TextureUsageFlags::CopyDst;
        const std::array<uint8_t, 4> white{255, 255, 255, 255};
        RHITextureUploadDesc atlasUpload;
        atlasUpload.data = white.data();atlasUpload.dataSize = white.size();
        atlasUpload.rowPitch = 4;atlasUpload.slicePitch = 4;
        auto atlas = device->CreateTexture(atlasDesc, atlasUpload);
        Require(atlas != nullptr, "White atlas creation failed");
        RHIBindingSetDesc setDesc;
        setDesc.layout = layout;
        RHIBindingSetEntry textureEntry;
        textureEntry.type = BindingType::Texture;
        textureEntry.textureView = device->CreateTextureView(atlas, {});
        setDesc.entries.push_back(textureEntry);
        RHIBindingSetEntry samplerEntry;
        samplerEntry.type = BindingType::Sampler;samplerEntry.binding = 1;
        samplerEntry.sampler = device->CreateSampler({}, "OverlayPixelSampler");
        setDesc.entries.push_back(samplerEntry);
        auto bindingSet = device->CreateBindingSet(setDesc);
        Require(bindingSet != nullptr, "Overlay binding set creation failed");
        const std::array<float, 24> vertices{
            -1, -1, .5f, .5f, .25f, .5f, .75f, 1,
             3, -1, .5f, .5f, .25f, .5f, .75f, 1,
            -1,  3, .5f, .5f, .25f, .5f, .75f, 1};
        RHIBufferDesc vertexDesc;
        vertexDesc.size = sizeof(vertices);vertexDesc.usage = BufferUsageFlags::Vertex;
        vertexDesc.memoryUsage = MemoryUsage::CPUToGPU;
        RHIBufferUploadDesc vertexUpload;
        vertexUpload.data = vertices.data();vertexUpload.dataSize = sizeof(vertices);
        auto vertexBuffer = device->CreateBuffer(vertexDesc, vertexUpload);
        RHITextureDesc targetDesc;
        targetDesc.extent = {32, 32, 1};
        targetDesc.usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::CopySrc;
        auto target = device->CreateTexture(targetDesc, {});
        Require(vertexBuffer && target, "Overlay draw resources unavailable");
        auto pool = device->CreateCommandPool(QueueType::Graphics, "OverlayPixelPool");
        auto commands = pool->CreateCommandBuffer("OverlayPixelDraw");
        auto fence = device->CreateFence("OverlayPixelFence");fence->Reset();
        commands->Begin();
        RHIRenderPassDesc pass;
        pass.renderArea = {0, 0, 32, 32};
        pass.colorAttachments.push_back({device->CreateTextureView(target, {})});
        commands->BeginRenderPass(pass);
        commands->BindGraphicsPipeline(pipeline);
        commands->BindBindingSet(0, bindingSet);
        commands->BindVertexBuffer(0, {vertexBuffer, 0, 32});
        commands->SetViewport({0, 0, 32, 32, 0, 1});commands->SetScissor({0, 0, 32, 32});
        const std::array<float, 4> projection{1, 1, 0, 0};
        commands->PushConstants(ShaderStageMask::Vertex, 0, sizeof(projection), projection.data());
        commands->Draw(3);commands->EndRenderPass();commands->End();
        RHISubmitDesc submit;
        submit.commandBuffers.push_back(commands);submit.signalFence = fence;
        Require(device->GetQueue(QueueType::Graphics)->SubmitChecked(submit).Succeeded(), "Overlay submit failed");
        Require(fence->Wait(5'000'000'000ull), "Overlay draw fence timed out");
        std::array<uint8_t, 4> pixel{};
        const auto readback = device->ReadPixelsChecked(target, 16, 16, 1, 1,
            EPixelDataFormat::RGBA, EPixelDataType::UNSIGNED_BYTE, pixel.data());
        Require(readback.Succeeded() && pixel[0] >= 63 && pixel[0] <= 65 && pixel[1] >= 127 && pixel[1] <= 129 &&
            pixel[2] >= 190 && pixel[2] <= 192 && pixel[3] == 255, "UI shader RGBA inputs did not reach the rendered pixel");
        std::cout << "PASS production UI shader vertex locations and RGBA verified by GPU draw/readback\n";
    }
#endif

    void Run()
    {
        using namespace NLS::Render;
        auto device = CreateDevice();
        Require(device && device->IsBackendReady(), "Vulkan RHI device unavailable");
        auto uploads = Backend::CreateUploadContextForRhiDevice(device);
        auto pool = device->CreateCommandPool(QueueType::Graphics, "UploadTestPool");
        Require(uploads && pool, "Upload context or command pool unavailable");
        auto commands = pool->CreateCommandBuffer("UploadTestCommands");
        auto fence = device->CreateFence("UploadTestFence");
        Require(commands && fence, "Command buffer or fence unavailable");
        fence->Reset();
        uploads->BeginFrame(1);
        commands->Begin();

        RHITextureDesc textureDesc;
        textureDesc.extent = {3, 2, 1};
        textureDesc.format = TextureFormat::RGBA8;
        textureDesc.usage = TextureUsageFlags::Sampled | TextureUsageFlags::CopySrc | TextureUsageFlags::CopyDst;
        auto texture = device->CreateTexture(textureDesc, {});
        Require(texture != nullptr, "Texture creation failed");
        // Two padded rows: the padding bytes must never reach the image.
        std::array<uint8_t, 32> source{};
        for (size_t i = 0; i < source.size(); ++i) source[i] = static_cast<uint8_t>(i + 31);
        std::array<uint8_t, 24> expectedPixels{};
        std::copy_n(source.begin(), 12, expectedPixels.begin());
        std::copy_n(source.begin() + 16, 12, expectedPixels.begin() + 12);
        UploadTextureRequest textureUpload;
        textureUpload.destination = texture;
        textureUpload.data = source.data();
        textureUpload.dataSize = source.size();
        textureUpload.rowPitch = 16;
        textureUpload.slicePitch = 32;
        textureUpload.extent = {3, 2, 1};

        RHIBufferDesc bufferDesc;
        bufferDesc.size = 16;
        bufferDesc.usage = BufferUsageFlags::CopyDst | BufferUsageFlags::CopySrc;
        const std::array<uint8_t, 16> zeros{};
        RHIBufferUploadDesc initial;
        initial.data = zeros.data();
        initial.dataSize = zeros.size();
        auto buffer = device->CreateBuffer(bufferDesc, initial);
        Require(buffer != nullptr, "Buffer creation failed");
        std::array<uint8_t, 8> bufferSource{8, 4, 2, 1, 7, 3, 5, 9};
        std::array<uint8_t, 16> expectedBuffer{};
        std::copy(bufferSource.begin(), bufferSource.end(), expectedBuffer.begin() + 4);
        UploadBufferRequest bufferUpload;
        bufferUpload.destination = buffer;
        bufferUpload.destinationOffset = 4;
        bufferUpload.data = bufferSource.data();
        bufferUpload.size = bufferSource.size();

        UploadBatchRequest invalid;
        auto invalidTexture = textureUpload;
        invalidTexture.extent.width = 4;
        invalid.textureUploads.push_back(invalidTexture);
        invalid.requireRecordedBackendWork = true;
        const auto rejectedTexture = uploads->SubmitUploadBatch(*commands, invalid);
        Require(!rejectedTexture.accepted && !rejectedTexture.recordedBackendWork, "Out-of-bounds texture accepted");
        invalid.textureUploads.clear();
        auto invalidBuffer = bufferUpload;
        invalidBuffer.destinationOffset = 12;
        invalid.bufferUploads.push_back(invalidBuffer);
        const auto rejectedBuffer = uploads->SubmitUploadBatch(*commands, invalid);
        Require(!rejectedBuffer.accepted && !rejectedBuffer.recordedBackendWork, "Out-of-bounds buffer accepted");
        std::cout << "PASS invalid texture and buffer requests rejected before recording\n";

        UploadBatchRequest batch;
        batch.textureUploads.push_back(textureUpload);
        batch.bufferUploads.push_back(bufferUpload);
        batch.completionFence = fence;
        batch.requireRecordedBackendWork = true;
        auto submission = uploads->SubmitUploadBatch(*commands, batch);
        Require(submission.accepted && submission.recordedBackendWork, "Upload did not record actual GPU work");
        Require(submission.acceptedBufferUploads == 1 && submission.acceptedTextureUploads == 1, "Batch counts incorrect");
        Require(submission.completion && submission.completion->Poll().code == RHICompletionStatusCode::Pending,
            "Upload reported completion before queue submission");
        std::cout << "PASS real upload records a batch and waits for its fence\n";
        source.fill(0);
        bufferSource.fill(0); // Caller storage may be reused after SubmitUploadBatch.
        commands->End();
        RHISubmitDesc submit;
        submit.commandBuffers.push_back(commands);
        submit.signalFence = fence;
        auto queue = device->GetQueue(QueueType::Graphics);
        Require(queue != nullptr, "Graphics queue unavailable");
        Require(queue->SubmitChecked(submit).Succeeded(), "Queue submission failed");
        Require(submission.completion->Wait(5'000'000'000ull).code == RHICompletionStatusCode::Success, "Upload fence timed out");

        std::array<uint8_t, 24> pixels{};
        const auto readback = device->ReadPixelsChecked(texture, 0, 0, 3, 2,
            EPixelDataFormat::RGBA, EPixelDataType::UNSIGNED_BYTE, pixels.data());
        Require(readback.Succeeded() && pixels == expectedPixels, "Padded-row texture bytes did not survive GPU upload/readback");
        std::cout << "PASS padded RGBA8 rows and staging data lifetime verified by GPU readback\n";
        std::array<uint8_t, 16> bytes{};
        RHIBufferReadbackDesc readBuffer;
        readBuffer.source = buffer;
        readBuffer.sourceState = ResourceState::CopyDst;
        readBuffer.size = bytes.size();
        readBuffer.data = bytes.data();
        const auto bufferReadback = device->BeginReadBuffer(readBuffer);
        Require(bufferReadback.Succeeded() && bufferReadback.completion, "Buffer readback failed");
        Require(bufferReadback.completion->Wait(5'000'000'000ull).code == RHICompletionStatusCode::Success,
            "Buffer readback fence timed out");
        Require(bytes == expectedBuffer, "GPU buffer copy corrupted offset or surrounding bytes");
        std::cout << "PASS buffer offset and untouched bytes verified by GPU readback\n";
        uploads->EndFrame(2);
#if defined(NULLUS_UI_VERTEX_SPIRV)
        VerifyOverlayPixels(device);
#endif
    }
}

int main()
{
    try { Run(); return 0; }
    catch (const std::exception& error) { std::cerr << "FAIL " << error.what() << '\n'; return 1; }
}
