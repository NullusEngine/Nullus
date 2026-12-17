#include "Panels/FrameDebugInspection.h"

#include "Rendering/RHI/BindingPointMap.h"
#include "Rendering/RHI/Core/RHIDevice.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>

namespace NLS::Editor
{
namespace
{
using namespace NLS::Render;

bool Complete(const RHIReadbackResult& result, std::string& error)
{
    if (!result.Succeeded())
    {
        error = result.message;
        return false;
    }
    if (result.completion && !result.completion->Wait().Succeeded())
    {
        error = "GPU readback did not complete";
        return false;
    }
    return true;
}

template<typename T>
T ReadValue(const std::byte* address)
{
    T value;
    std::memcpy(&value, address, sizeof(value));
    return value;
}

std::vector<std::byte> ReadBuffer(RHIDevice& device, const std::shared_ptr<RHIBuffer>& source,
                                  uint64_t offset, uint64_t count, std::string& error)
{
    if (!source || offset > source->GetDesc().size || !count || count > source->GetDesc().size - offset || count > 1024u * 1024u)
    {
        error = "Invalid buffer range or over 1 MiB";
        return {};
    }
    RHIBufferReadbackDesc read;
    std::vector<std::byte> bytes(static_cast<size_t>(count));
    read.source = source;
    read.sourceOffset = offset;
    read.size = count;
    read.data = bytes.data();
    read.sourceState = source->GetDesc().memoryUsage == MemoryUsage::CPUToGPU ? ResourceState::GenericRead : source->GetState();
    read.debugName = "FrameDebuggerInspection";
    if (!Complete(device.BeginReadBuffer(read), error))
        bytes.clear();
    return bytes;
}
} // namespace

bool FrameDebugPixels::Read(Render::RHIDevice& device, const std::shared_ptr<Render::RHITexture>& texture,
                            const int32_t plane, std::string& error)
{
    *this = {};
    if (!texture)
    {
        error = "No attachment";
        return false;
    }
    const auto& desc = texture->GetDesc();
    const uint64_t count = static_cast<uint64_t>(desc.extent.width) * desc.extent.height;
    if (!count || count > 16777216 || desc.sampleCount != 1)
    {
        error = "Display conversion requires a single-sample image up to 16 megapixels";
        return false;
    }
    const bool hdr = desc.format == TextureFormat::RGBA16F || desc.format == TextureFormat::RGBA32F;
    const bool stencil = plane == -2;
    const bool depth = plane == -1;
    if ((stencil && desc.format != TextureFormat::Depth24Stencil8) || (depth && desc.format != TextureFormat::Depth32F && desc.format != TextureFormat::Depth24Stencil8) || (plane >= 0 && desc.format != TextureFormat::RGBA8 && !hdr))
    {
        error = "Unsupported attachment format for display conversion";
        return false;
    }
    const auto format = stencil ? EPixelDataFormat::STENCIL_INDEX : (depth ? EPixelDataFormat::DEPTH_COMPONENT : EPixelDataFormat::RGBA);
    if (hdr)
    {
        samples.resize(count);
        if (!Complete(device.BeginReadPixels(texture, 0, 0, desc.extent.width, desc.extent.height, format, EPixelDataType::FLOAT, samples.data()), error))
        {
            samples.clear();
            return false;
        }
        width = desc.extent.width;
        height = desc.extent.height;
        return true;
    }
    std::vector<uint8_t> raw(count * (stencil ? 1u : 4u));
    if (!Complete(device.BeginReadPixels(texture, 0, 0, desc.extent.width, desc.extent.height, format, depth ? EPixelDataType::FLOAT : EPixelDataType::UNSIGNED_BYTE, raw.data()), error))
        return false;
    width = desc.extent.width;
    height = desc.extent.height;
    samples.resize(count);
    for (size_t i = 0; i < count; ++i)
    {
        if (plane < 0)
        {
            const float value = stencil ? raw[i] / 255.0f : ReadValue<float>(reinterpret_cast<const std::byte*>(raw.data()) + 4 * i);
            samples[i] = {value, value, value, 1};
        }
        else
        {
            for (size_t channel = 0; channel < 4; ++channel)
                samples[i][channel] = raw[4 * i + channel] / 255.0f;
        }
    }
    return true;
}

std::vector<uint8_t> FrameDebugPixels::Display(const uint8_t mask, const float black, const float white) const
{
    if (!mask || mask > 15 || !(white > black) || samples.size() != static_cast<uint64_t>(width) * height)
        return {};
    std::vector<uint8_t> pixels(samples.size() * 4, 255);
    const bool mono = std::has_single_bit(mask);
    const auto channel = std::countr_zero(mask);
    const auto convert = [black, white](float value)
    {
        if (!std::isfinite(value))
            return uint8_t{0};
        return static_cast<uint8_t>(std::lround(std::clamp((value - black) / (white - black), 0.0f, 1.0f) * 255));
    };
    for (size_t i = 0; i < samples.size(); ++i)
    {
        for (size_t component = 0; component < 3; ++component)
        {
            const bool show = mono || (mask & (1u << component));
            pixels[i * 4 + component] = show ? convert(samples[i][mono ? channel : component]) : 0;
        }
        if (!mono && (mask & 8))
            pixels[i * 4 + 3] = convert(samples[i][3]);
    }
    return pixels;
}

std::string DecodeFrameDebugUniform(std::span<const std::byte> bytes, const Render::ShaderCBufferMemberDesc& member)
{
    using Type = Render::UniformType;
    if (member.byteOffset > bytes.size() || member.byteSize > bytes.size() - member.byteOffset)
        return "Out of range";
    const auto slice = bytes.subspan(member.byteOffset, member.byteSize);
    const size_t components[] = {1, 1, 1, 2, 3, 4, 16, 16};
    const size_t type = static_cast<size_t>(member.type);
    if (type >= std::size(components))
        return "Unsupported uniform type";
    const size_t size = member.type == Type::UNIFORM_DOUBLE_MAT4 ? 8 : 4;
    const size_t count = (std::max)(1u, member.arraySize);
    const size_t stride = count == 1 ? components[type] * size : (std::max)(size_t{16}, components[type] * size);
    if ((count - 1) * stride + components[type] * size > slice.size())
        return "Out of range";
    std::string result;
    for (size_t item = 0; item < count; ++item)
    {
        if (item)
            result += " | ";
        for (size_t element = 0; element < components[type]; ++element)
        {
            if (element)
                result += element % 4 ? ", " : " / ";
            const auto* address = slice.data() + item * stride + element * size;
            switch (member.type)
            {
                case Type::UNIFORM_BOOL:
                    result += ReadValue<uint32_t>(address) ? "true" : "false";
                    break;
                case Type::UNIFORM_INT:
                    result += std::to_string(ReadValue<int32_t>(address));
                    break;
                case Type::UNIFORM_DOUBLE_MAT4:
                    result += std::format("{:.8g}", ReadValue<double>(address));
                    break;
                default:
                    result += std::format("{:.6g}", ReadValue<float>(address));
                    break;
            }
        }
    }
    return result;
}

void InspectFrameDebugCommand(const Render::FrameReplayCommand& command, Render::RHIDevice* device,
                              std::vector<FrameDebugProperty>& mesh, std::vector<FrameDebugProperty>& parameters)
{
    const auto add = [](auto& list, const char* prefix, std::string name, std::string value)
    {
        list.push_back({prefix + std::to_string(list.size()), std::move(name), std::move(value)});
    };
    const auto shader = [&](std::string key, std::string value)
    { add(parameters, "shader/", std::move(key), std::move(value)); };
    const auto geometry = [&](std::string key, std::string value)
    { add(mesh, "mesh/", std::move(key), std::move(value)); };
    const auto* pipeline = command.pipeline ? &command.pipeline->GetDesc() : nullptr;
    if (command.vertexBuffer && command.vertexStride)
    {
        const auto size = command.vertexBuffer->GetDesc().size;
        const auto count = size > command.vertexBufferOffset ? (size - command.vertexBufferOffset) / command.vertexStride : 0;
        geometry("Vertex buffer", command.vertexBuffer->GetDesc().debugName);
        geometry("Capacity", std::format("{} vertices, stride {} B", count, command.vertexStride));
        geometry("Draw range", std::format("First {}   Count {}   Instances {}", command.countC, command.countA, command.countB));
        if (pipeline)
        {
            for (const auto& attr : pipeline->vertexAttributes)
                geometry("Attribute " + std::to_string(attr.location), std::format("Slot {}   offset {}   size {}", attr.binding, attr.offset, attr.elementSize));
        }
        if (device && count)
        {
            std::string error;
            const auto bytes = ReadBuffer(*device, command.vertexBuffer, command.vertexBufferOffset, (std::min)(count, uint64_t{16}) * command.vertexStride, error);
            if (bytes.empty())
                geometry("Vertex readback", error);
            for (size_t offset = 0; offset < bytes.size(); offset += command.vertexStride)
            {
                std::string row;
                for (size_t i = 0; i + 4 <= command.vertexStride; i += 4)
                    row += std::format("{:08x} ", ReadValue<uint32_t>(bytes.data() + offset + i));
                geometry("Vertex " + std::to_string(offset / command.vertexStride), std::move(row));
            }
        }
    }
    if (command.indexBuffer)
    {
        const size_t size = command.indexType == IndexType::UInt16 ? 2 : 4;
        geometry("Index format", size == 2 ? "UInt16" : "UInt32");
        geometry("Index offset", std::to_string(command.indexOffset));
        if (device && command.countA)
        {
            std::string error;
            const auto bytes = ReadBuffer(*device, command.indexBuffer, command.indexOffset + command.countC * size, (std::min)(32u, command.countA) * size, error);
            std::string values;
            for (size_t i = 0; i < bytes.size(); i += size)
                values += std::to_string(size == 2 ? ReadValue<uint16_t>(&bytes[i]) : ReadValue<uint32_t>(&bytes[i])) + " ";
            geometry("Indices", bytes.empty() ? error : values);
        }
    }
    for (size_t i = 0; i + 4 <= (std::min)(static_cast<size_t>(command.pushConstantBytesUsed), command.pushConstantBytes.size()); i += 4)
        shader("Push +" + std::to_string(i), std::format("0x{:08x}", ReadValue<uint32_t>(&command.pushConstantBytes[i])));
    const auto inspect = [&](uint32_t set, const std::shared_ptr<RHIBindingSet>& binding)
    {
        if (!binding)
            return;
        const auto& desc = binding->GetDesc();
        for (const auto& entry : desc.entries)
        {
            const auto slot = std::format("Set {}  Slot {}", set, entry.binding);
            if (entry.textureView && entry.textureView->GetTexture())
            {
                const auto& texture = entry.textureView->GetTexture()->GetDesc();
                shader(slot, std::format("{}   {}x{}  {}", texture.debugName, texture.extent.width, texture.extent.height, GetTextureFormatName(texture.format)));
            }
            if (!entry.buffer)
                continue;
            const auto& buffer = entry.buffer->GetDesc();
            const uint64_t available = buffer.size > entry.bufferOffset ? buffer.size - entry.bufferOffset : 0;
            const uint64_t range = entry.bufferRange ? (std::min)(entry.bufferRange, available) : available;
            shader(slot, std::format("{}   +{}   {} B", buffer.debugName, entry.bufferOffset, range));
            if (!pipeline || !pipeline->reflection || entry.type != BindingType::UniformBuffer)
                continue;
            for (const auto& block : pipeline->reflection->constantBuffers)
            {
                if (BindingPointMap::GetDescriptorSetIndex(block.bindingSpace) != set || block.bindingIndex != entry.binding)
                    continue;
                std::vector<std::byte> bytes;
                std::string error;
                if (device)
                    bytes = ReadBuffer(*device, entry.buffer, entry.bufferOffset, (std::min)(range, uint64_t{block.byteSize}), error);
                if (!error.empty())
                    shader(block.name, error);
                for (const auto& member : block.members)
                    shader(block.name + "." + member.name, bytes.empty() ? std::format("+{}   {} B", member.byteOffset, member.byteSize) : DecodeFrameDebugUniform(bytes, member));
            }
        }
    };
    inspect(BindingPointMap::kFrameDescriptorSet, command.frameSet);
    inspect(BindingPointMap::kMaterialDescriptorSet, command.materialSet);
    inspect(BindingPointMap::kObjectDescriptorSet, command.objectSet);
    inspect(BindingPointMap::kPassDescriptorSet, command.passSet);
    for (const auto& [set, binding] : command.computeSets)
        inspect(set, binding);
}
} // namespace NLS::Editor
