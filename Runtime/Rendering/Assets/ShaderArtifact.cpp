#include "Rendering/Assets/ShaderArtifact.h"
#include "Assets/ArtifactReader.h"
#include "Assets/ContentSource.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>

#include <spirv_cross_util.hpp>
#include <spirv_glsl.hpp>

#include "Assets/ArtifactManifest.h"
#include "Assets/SerializedFile.h"
#include "Rendering/ShaderCompiler/ShaderCompiler.h"

namespace NLS::Render
{
namespace
{
std::string Trim(std::string value)
{
    auto begin = value.begin();
    while (begin != value.end() && std::isspace(static_cast<unsigned char>(*begin)))
        ++begin;

    auto end = value.end();
    while (end != begin && std::isspace(static_cast<unsigned char>(*(end - 1))))
        --end;

    return std::string(begin, end);
}

std::string ToLower(std::string value)
{
    std::transform(
        value.begin(),
        value.end(),
        value.begin(),
        [](const unsigned char character)
        {
            return static_cast<char>(std::tolower(character));
        });
    return value;
}

std::string EscapeValue(const std::string& value)
{
    std::string escaped;
    escaped.reserve(value.size());
    for (const auto character : value)
    {
        switch (character)
        {
        case '\\': escaped += "\\\\"; break;
        case '\n': escaped += "\\n"; break;
        case '\r': escaped += "\\r"; break;
        default: escaped.push_back(character); break;
        }
    }
    return escaped;
}

std::string UnescapeValue(const std::string& value)
{
    std::string unescaped;
    unescaped.reserve(value.size());
    for (size_t index = 0u; index < value.size(); ++index)
    {
        if (value[index] != '\\' || index + 1u >= value.size())
        {
            unescaped.push_back(value[index]);
            continue;
        }

        const auto escaped = value[++index];
        switch (escaped)
        {
        case 'n': unescaped.push_back('\n'); break;
        case 'r': unescaped.push_back('\r'); break;
        case '\\': unescaped.push_back('\\'); break;
        default:
            unescaped.push_back('\\');
            unescaped.push_back(escaped);
            break;
        }
    }
    return unescaped;
}

const char* ToString(const ShaderCompilationStage stage)
{
    switch (stage)
    {
    case ShaderCompilationStage::Vertex: return "Vertex";
    case ShaderCompilationStage::Pixel: return "Pixel";
    case ShaderCompilationStage::Compute: return "Compute";
    default: return "Vertex";
    }
}

std::optional<ShaderCompilationStage> ParseStage(const std::string& value)
{
    const auto lowered = ToLower(value);
    if (lowered == "vertex" || lowered == "vs")
        return ShaderCompilationStage::Vertex;
    if (lowered == "pixel" || lowered == "fragment" || lowered == "ps")
        return ShaderCompilationStage::Pixel;
    if (lowered == "compute" || lowered == "cs")
        return ShaderCompilationStage::Compute;
    return std::nullopt;
}

const char* ToString(const ShaderTargetPlatform target)
{
    switch (target)
    {
    case ShaderTargetPlatform::DXIL: return "DXIL";
    case ShaderTargetPlatform::SPIRV: return "SPIRV";
    case ShaderTargetPlatform::GLSL: return "GLSL";
    case ShaderTargetPlatform::Unknown:
    default: return "Unknown";
    }
}

std::optional<ShaderTargetPlatform> ParseTarget(const std::string& value)
{
    const auto lowered = ToLower(value);
    if (lowered == "dxil")
        return ShaderTargetPlatform::DXIL;
    if (lowered == "spirv" || lowered == "spir-v")
        return ShaderTargetPlatform::SPIRV;
    if (lowered == "glsl")
        return ShaderTargetPlatform::GLSL;
    if (lowered == "unknown")
        return ShaderTargetPlatform::Unknown;
    return std::nullopt;
}

uint32_t ToStageMaskValue(const ShaderCompilationStage stage)
{
    switch (stage)
    {
    case ShaderCompilationStage::Vertex:
        return static_cast<uint32_t>(ShaderStageMask::Vertex);
    case ShaderCompilationStage::Compute:
        return static_cast<uint32_t>(ShaderStageMask::Compute);
    case ShaderCompilationStage::Pixel:
    default:
        return static_cast<uint32_t>(ShaderStageMask::Fragment);
    }
}

std::optional<ShaderLabCullMode> ParseShaderLabCullMode(const std::string& value)
{
    const auto lowered = ToLower(value);
    if (lowered == "off")
        return ShaderLabCullMode::Off;
    if (lowered == "front")
        return ShaderLabCullMode::Front;
    if (lowered == "back")
        return ShaderLabCullMode::Back;
    return std::nullopt;
}

const char* ToString(const EComparaisonAlgorithm compare)
{
    switch (compare)
    {
    case EComparaisonAlgorithm::NEVER: return "Never";
    case EComparaisonAlgorithm::LESS: return "Less";
    case EComparaisonAlgorithm::EQUAL: return "Equal";
    case EComparaisonAlgorithm::LESS_EQUAL: return "LessEqual";
    case EComparaisonAlgorithm::GREATER: return "Greater";
    case EComparaisonAlgorithm::NOTEQUAL: return "NotEqual";
    case EComparaisonAlgorithm::GREATER_EQUAL: return "GreaterEqual";
    case EComparaisonAlgorithm::ALWAYS: return "Always";
    default: return "Less";
    }
}

std::optional<EComparaisonAlgorithm> ParseCompareOp(const std::string& value)
{
    const auto lowered = ToLower(value);
    if (lowered == "never")
        return EComparaisonAlgorithm::NEVER;
    if (lowered == "less")
        return EComparaisonAlgorithm::LESS;
    if (lowered == "equal")
        return EComparaisonAlgorithm::EQUAL;
    if (lowered == "lessequal" || lowered == "less-equal")
        return EComparaisonAlgorithm::LESS_EQUAL;
    if (lowered == "greater")
        return EComparaisonAlgorithm::GREATER;
    if (lowered == "notequal" || lowered == "not-equal")
        return EComparaisonAlgorithm::NOTEQUAL;
    if (lowered == "greaterequal" || lowered == "greater-equal")
        return EComparaisonAlgorithm::GREATER_EQUAL;
    if (lowered == "always")
        return EComparaisonAlgorithm::ALWAYS;
    return std::nullopt;
}

const char* ToString(const RHIBlendFactor factor)
{
    switch (factor)
    {
    case RHIBlendFactor::Zero: return "Zero";
    case RHIBlendFactor::One: return "One";
    case RHIBlendFactor::SrcColor: return "SrcColor";
    case RHIBlendFactor::InvSrcColor: return "InvSrcColor";
    case RHIBlendFactor::SrcAlpha: return "SrcAlpha";
    case RHIBlendFactor::InvSrcAlpha: return "InvSrcAlpha";
    case RHIBlendFactor::DstAlpha: return "DstAlpha";
    case RHIBlendFactor::InvDstAlpha: return "InvDstAlpha";
    case RHIBlendFactor::DstColor: return "DstColor";
    case RHIBlendFactor::InvDstColor: return "InvDstColor";
    default: return "One";
    }
}

std::optional<RHIBlendFactor> ParseBlendFactor(const std::string& value)
{
    const auto lowered = ToLower(value);
    if (lowered == "zero")
        return RHIBlendFactor::Zero;
    if (lowered == "one")
        return RHIBlendFactor::One;
    if (lowered == "srccolor" || lowered == "src-color")
        return RHIBlendFactor::SrcColor;
    if (lowered == "invsrccolor" || lowered == "inv-src-color")
        return RHIBlendFactor::InvSrcColor;
    if (lowered == "srcalpha" || lowered == "src-alpha")
        return RHIBlendFactor::SrcAlpha;
    if (lowered == "invsrcalpha" || lowered == "inv-src-alpha")
        return RHIBlendFactor::InvSrcAlpha;
    if (lowered == "dstalpha" || lowered == "dst-alpha")
        return RHIBlendFactor::DstAlpha;
    if (lowered == "invdstalpha" || lowered == "inv-dst-alpha")
        return RHIBlendFactor::InvDstAlpha;
    if (lowered == "dstcolor" || lowered == "dst-color")
        return RHIBlendFactor::DstColor;
    if (lowered == "invdstcolor" || lowered == "inv-dst-color")
        return RHIBlendFactor::InvDstColor;
    return std::nullopt;
}

const char* ToString(const RHIBlendOp op)
{
    switch (op)
    {
    case RHIBlendOp::Add: return "Add";
    case RHIBlendOp::Subtract: return "Subtract";
    case RHIBlendOp::ReverseSubtract: return "ReverseSubtract";
    case RHIBlendOp::Min: return "Min";
    case RHIBlendOp::Max: return "Max";
    default: return "Add";
    }
}

std::optional<RHIBlendOp> ParseBlendOp(const std::string& value)
{
    const auto lowered = ToLower(value);
    if (lowered == "add")
        return RHIBlendOp::Add;
    if (lowered == "subtract")
        return RHIBlendOp::Subtract;
    if (lowered == "reversesubtract" || lowered == "reverse-subtract")
        return RHIBlendOp::ReverseSubtract;
    if (lowered == "min")
        return RHIBlendOp::Min;
    if (lowered == "max")
        return RHIBlendOp::Max;
    return std::nullopt;
}

const char* ToString(const RHIColorWriteMask mask)
{
    switch (mask)
    {
    case RHIColorWriteMask::None: return "None";
    case RHIColorWriteMask::Red: return "Red";
    case RHIColorWriteMask::Green: return "Green";
    case RHIColorWriteMask::Blue: return "Blue";
    case RHIColorWriteMask::Alpha: return "Alpha";
    case RHIColorWriteMask::All: return "All";
    default: return "All";
    }
}

std::optional<RHIColorWriteMask> ParseColorWriteMask(const std::string& value)
{
    const auto lowered = ToLower(value);
    if (lowered == "none")
        return RHIColorWriteMask::None;
    if (lowered == "red")
        return RHIColorWriteMask::Red;
    if (lowered == "green")
        return RHIColorWriteMask::Green;
    if (lowered == "blue")
        return RHIColorWriteMask::Blue;
    if (lowered == "alpha")
        return RHIColorWriteMask::Alpha;
    if (lowered == "all")
        return RHIColorWriteMask::All;
    return std::nullopt;
}

const char* ToString(const ShaderCompilationStatus status)
{
    switch (status)
    {
    case ShaderCompilationStatus::Succeeded: return "Succeeded";
    case ShaderCompilationStatus::Failed: return "Failed";
    case ShaderCompilationStatus::NotCompiled:
    default: return "NotCompiled";
    }
}

std::optional<ShaderCompilationStatus> ParseStatus(const std::string& value)
{
    const auto lowered = ToLower(value);
    if (lowered == "succeeded" || lowered == "success")
        return ShaderCompilationStatus::Succeeded;
    if (lowered == "failed" || lowered == "failure")
        return ShaderCompilationStatus::Failed;
    if (lowered == "notcompiled" || lowered == "not-compiled")
        return ShaderCompilationStatus::NotCompiled;
    return std::nullopt;
}

const char* ToString(const ShaderResourceKind kind)
{
    switch (kind)
    {
    case ShaderResourceKind::Value: return "Value";
    case ShaderResourceKind::SampledTexture: return "SampledTexture";
    case ShaderResourceKind::Sampler: return "Sampler";
    case ShaderResourceKind::UniformBuffer: return "UniformBuffer";
    case ShaderResourceKind::StructuredBuffer: return "StructuredBuffer";
    case ShaderResourceKind::StorageBuffer: return "StorageBuffer";
    case ShaderResourceKind::StorageTexture: return "StorageTexture";
    default: return "Value";
    }
}

std::optional<ShaderResourceKind> ParseResourceKind(const std::string& value)
{
    const auto lowered = ToLower(value);
    if (lowered == "value")
        return ShaderResourceKind::Value;
    if (lowered == "sampledtexture" || lowered == "sampled-texture")
        return ShaderResourceKind::SampledTexture;
    if (lowered == "sampler")
        return ShaderResourceKind::Sampler;
    if (lowered == "uniformbuffer" || lowered == "uniform-buffer")
        return ShaderResourceKind::UniformBuffer;
    if (lowered == "structuredbuffer" || lowered == "structured-buffer")
        return ShaderResourceKind::StructuredBuffer;
    if (lowered == "storagebuffer" || lowered == "storage-buffer")
        return ShaderResourceKind::StorageBuffer;
    if (lowered == "storagetexture" || lowered == "storage-texture")
        return ShaderResourceKind::StorageTexture;
    return std::nullopt;
}

const char* ToString(const UniformType type)
{
    switch (type)
    {
    case UniformType::UNIFORM_BOOL: return "bool";
    case UniformType::UNIFORM_INT: return "int";
    case UniformType::UNIFORM_FLOAT: return "float";
    case UniformType::UNIFORM_FLOAT_VEC2: return "vec2";
    case UniformType::UNIFORM_FLOAT_VEC3: return "vec3";
    case UniformType::UNIFORM_FLOAT_VEC4: return "vec4";
    case UniformType::UNIFORM_FLOAT_MAT4: return "mat4";
    case UniformType::UNIFORM_DOUBLE_MAT4: return "dmat4";
    case UniformType::UNIFORM_SAMPLER_2D: return "sampler2D";
    case UniformType::UNIFORM_SAMPLER_CUBE: return "samplerCube";
    default: return "float";
    }
}

std::optional<UniformType> ParseUniformType(const std::string& value)
{
    const auto lowered = ToLower(value);
    if (lowered == "bool")
        return UniformType::UNIFORM_BOOL;
    if (lowered == "int")
        return UniformType::UNIFORM_INT;
    if (lowered == "float")
        return UniformType::UNIFORM_FLOAT;
    if (lowered == "vec2" || lowered == "float2")
        return UniformType::UNIFORM_FLOAT_VEC2;
    if (lowered == "vec3" || lowered == "float3")
        return UniformType::UNIFORM_FLOAT_VEC3;
    if (lowered == "vec4" || lowered == "float4")
        return UniformType::UNIFORM_FLOAT_VEC4;
    if (lowered == "mat4" || lowered == "float4x4")
        return UniformType::UNIFORM_FLOAT_MAT4;
    if (lowered == "dmat4" || lowered == "double4x4")
        return UniformType::UNIFORM_DOUBLE_MAT4;
    if (lowered == "sampler2d" || lowered == "texture2d")
        return UniformType::UNIFORM_SAMPLER_2D;
    if (lowered == "samplercube" || lowered == "texturecube")
        return UniformType::UNIFORM_SAMPLER_CUBE;
    return std::nullopt;
}

template<typename T>
std::optional<T> ParseNumber(const std::string& value)
{
    T result {};
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc {} || parsed.ptr != value.data() + value.size())
        return std::nullopt;
    return result;
}

char ToHexDigit(const uint8_t value)
{
    return value < 10u
        ? static_cast<char>('0' + value)
        : static_cast<char>('A' + (value - 10u));
}

std::string ToHex(const std::vector<uint8_t>& bytes)
{
    std::string hex;
    hex.reserve(bytes.size() * 2u);
    for (const auto byte : bytes)
    {
        hex.push_back(ToHexDigit((byte >> 4u) & 0x0Fu));
        hex.push_back(ToHexDigit(byte & 0x0Fu));
    }
    return hex;
}

std::optional<uint8_t> FromHexDigit(const char character)
{
    if (character >= '0' && character <= '9')
        return static_cast<uint8_t>(character - '0');
    if (character >= 'a' && character <= 'f')
        return static_cast<uint8_t>(10 + character - 'a');
    if (character >= 'A' && character <= 'F')
        return static_cast<uint8_t>(10 + character - 'A');
    return std::nullopt;
}

std::optional<std::vector<uint8_t>> FromHex(const std::string& hex)
{
    if (hex.size() % 2u != 0u)
        return std::nullopt;

    std::vector<uint8_t> bytes;
    bytes.reserve(hex.size() / 2u);
    for (size_t index = 0u; index < hex.size(); index += 2u)
    {
        const auto high = FromHexDigit(hex[index]);
        const auto low = FromHexDigit(hex[index + 1u]);
        if (!high.has_value() || !low.has_value())
            return std::nullopt;

        bytes.push_back(static_cast<uint8_t>((*high << 4u) | *low));
    }
    return bytes;
}

std::vector<std::string> SplitDependencyPaths(const std::string& value)
{
    std::vector<std::string> paths;
    std::stringstream stream(value);
    std::string path;
    while (std::getline(stream, path, ';'))
    {
        path = Trim(UnescapeValue(path));
        if (!path.empty())
            paths.push_back(std::move(path));
    }
    return paths;
}

std::vector<uint32_t> ToSpirvWords(const std::vector<uint8_t>& bytecode)
{
    if (bytecode.empty() || bytecode.size() % sizeof(uint32_t) != 0u)
        return {};

    std::vector<uint32_t> words(bytecode.size() / sizeof(uint32_t));
    std::memcpy(words.data(), bytecode.data(), bytecode.size());
    return words;
}

uint32_t GetOpenGLTextureBindingPoint(uint32_t bindingSpace, uint32_t bindingIndex)
{
    return bindingSpace * 16u + bindingIndex;
}

uint32_t GetOpenGLUniformBufferBindingPoint(uint32_t bindingSpace, uint32_t bindingIndex)
{
    return 8u + bindingSpace * 4u + bindingIndex;
}

std::filesystem::path GetGlslArtifactPath(const std::string& spirvArtifactPath, ShaderCompilationStage stage)
{
    auto path = std::filesystem::path(spirvArtifactPath);
    switch (stage)
    {
    case ShaderCompilationStage::Vertex:
        path.replace_extension(".vert.glsl");
        break;
    case ShaderCompilationStage::Compute:
        path.replace_extension(".comp.glsl");
        break;
    case ShaderCompilationStage::Pixel:
    default:
        path.replace_extension(".frag.glsl");
        break;
    }
    return path;
}

std::string CrossCompileSpirvToGlsl(const ShaderCompilationOutput& spirvOutput)
{
    const auto spirv = ToSpirvWords(spirvOutput.bytecode);
    if (spirv.empty())
        return {};

    try
    {
        spirv_cross::CompilerGLSL compiler(spirv);
        auto options = compiler.get_common_options();
        options.version = 430;
        options.es = false;
        options.vulkan_semantics = true;
        options.separate_shader_objects = false;
        options.enable_420pack_extension = true;
        options.vertex.flip_vert_y = false;
        options.vertex.fixup_clipspace = true;
        compiler.set_common_options(options);

        const auto resources = compiler.get_shader_resources();
        compiler.build_combined_image_samplers();
        spirv_cross_util::inherit_combined_sampler_bindings(compiler);

        for (const auto& resource : resources.uniform_buffers)
        {
            const auto descriptorSet = compiler.has_decoration(resource.id, spv::DecorationDescriptorSet)
                ? compiler.get_decoration(resource.id, spv::DecorationDescriptorSet)
                : 0u;
            const auto binding = compiler.has_decoration(resource.id, spv::DecorationBinding)
                ? compiler.get_decoration(resource.id, spv::DecorationBinding)
                : 0u;
            compiler.unset_decoration(resource.id, spv::DecorationDescriptorSet);
            compiler.set_decoration(
                resource.id,
                spv::DecorationBinding,
                GetOpenGLUniformBufferBindingPoint(descriptorSet, binding));
        }

        for (const auto& resource : resources.sampled_images)
        {
            const auto descriptorSet = compiler.has_decoration(resource.id, spv::DecorationDescriptorSet)
                ? compiler.get_decoration(resource.id, spv::DecorationDescriptorSet)
                : 0u;
            const auto binding = compiler.has_decoration(resource.id, spv::DecorationBinding)
                ? compiler.get_decoration(resource.id, spv::DecorationBinding)
                : 0u;
            compiler.unset_decoration(resource.id, spv::DecorationDescriptorSet);
            compiler.set_decoration(
                resource.id,
                spv::DecorationBinding,
                GetOpenGLTextureBindingPoint(descriptorSet, binding));
        }

        for (const auto& combined : compiler.get_combined_image_samplers())
        {
            const auto descriptorSet = compiler.has_decoration(combined.combined_id, spv::DecorationDescriptorSet)
                ? compiler.get_decoration(combined.combined_id, spv::DecorationDescriptorSet)
                : (compiler.has_decoration(combined.image_id, spv::DecorationDescriptorSet)
                    ? compiler.get_decoration(combined.image_id, spv::DecorationDescriptorSet)
                    : 0u);
            const auto binding = compiler.has_decoration(combined.combined_id, spv::DecorationBinding)
                ? compiler.get_decoration(combined.combined_id, spv::DecorationBinding)
                : (compiler.has_decoration(combined.image_id, spv::DecorationBinding)
                    ? compiler.get_decoration(combined.image_id, spv::DecorationBinding)
                    : 0u);

            compiler.unset_decoration(combined.combined_id, spv::DecorationDescriptorSet);
            compiler.set_decoration(
                combined.combined_id,
                spv::DecorationBinding,
                GetOpenGLTextureBindingPoint(descriptorSet, binding));
            compiler.set_name(combined.combined_id, compiler.get_name(combined.image_id));
        }

        return compiler.compile();
    }
    catch (const spirv_cross::CompilerError&)
    {
        return {};
    }
    catch (const std::exception&)
    {
        return {};
    }
    catch (...)
    {
        return {};
    }
}

void AppendLine(std::string& text, const char* key, const std::string& value)
{
    text += key;
    text += '=';
    text += EscapeValue(value);
    text += '\n';
}

void SerializeReflection(std::string& text, const ShaderReflection& reflection)
{
    for (const auto& buffer : reflection.constantBuffers)
    {
        text += "CBUFFER_BEGIN\n";
        AppendLine(text, "NAME", buffer.name);
        AppendLine(text, "STAGE", ToString(buffer.stage));
        AppendLine(text, "STAGE_MASK", std::to_string(static_cast<uint32_t>(buffer.stageMask)));
        AppendLine(text, "SPACE", std::to_string(buffer.bindingSpace));
        AppendLine(text, "BINDING", std::to_string(buffer.bindingIndex));
        AppendLine(text, "BYTE_SIZE", std::to_string(buffer.byteSize));
        for (const auto& member : buffer.members)
        {
            text += "MEMBER_BEGIN\n";
            AppendLine(text, "NAME", member.name);
            AppendLine(text, "TYPE", ToString(member.type));
            AppendLine(text, "BYTE_OFFSET", std::to_string(member.byteOffset));
            AppendLine(text, "BYTE_SIZE", std::to_string(member.byteSize));
            AppendLine(text, "ARRAY_SIZE", std::to_string(member.arraySize));
            text += "MEMBER_END\n";
        }
        text += "CBUFFER_END\n";
    }

    for (const auto& property : reflection.properties)
    {
        text += "PROPERTY_BEGIN\n";
        AppendLine(text, "NAME", property.name);
        AppendLine(text, "TYPE", ToString(property.type));
        AppendLine(text, "KIND", ToString(property.kind));
        AppendLine(text, "STAGE", ToString(property.stage));
        AppendLine(text, "STAGE_MASK", std::to_string(static_cast<uint32_t>(property.stageMask)));
        AppendLine(text, "SPACE", std::to_string(property.bindingSpace));
        AppendLine(text, "BINDING", std::to_string(property.bindingIndex));
        AppendLine(text, "LOCATION", std::to_string(property.location));
        AppendLine(text, "ARRAY_SIZE", std::to_string(property.arraySize));
        AppendLine(text, "BYTE_OFFSET", std::to_string(property.byteOffset));
        AppendLine(text, "BYTE_SIZE", std::to_string(property.byteSize));
        AppendLine(text, "PARENT_CBUFFER", property.parentConstantBuffer);
        AppendLine(text, "TEXTURE_DIMENSION", std::to_string(static_cast<uint32_t>(property.textureDimension)));
        text += "PROPERTY_END\n";
    }
}

void SerializeShaderLabPassState(std::string& text, const ShaderLabPassState& state)
{
    text += "SHADERLAB_PASS_STATE_BEGIN\n";
    AppendLine(text, "CULL", ToString(state.cullMode));
    AppendLine(text, "DEPTH_WRITE", state.depthWrite ? "true" : "false");
    AppendLine(text, "DEPTH_COMPARE", ToString(state.depthCompare));
    AppendLine(text, "BLEND_ENABLED", state.blend.enabled ? "true" : "false");
    AppendLine(text, "BLEND_COLOR_WRITE", state.blend.colorWrite ? "true" : "false");
    AppendLine(text, "ALPHA_TO_COVERAGE", state.blend.alphaToCoverageEnable ? "true" : "false");
    AppendLine(text, "INDEPENDENT_BLEND", state.blend.independentBlendEnable ? "true" : "false");
    for (const auto& target : state.blend.renderTargets)
    {
        text += "BLEND_TARGET_BEGIN\n";
        AppendLine(text, "BLEND_ENABLE", target.blendEnable ? "true" : "false");
        AppendLine(text, "SRC_COLOR", ToString(target.srcColor));
        AppendLine(text, "DST_COLOR", ToString(target.dstColor));
        AppendLine(text, "COLOR_OP", ToString(target.colorOp));
        AppendLine(text, "SRC_ALPHA", ToString(target.srcAlpha));
        AppendLine(text, "DST_ALPHA", ToString(target.dstAlpha));
        AppendLine(text, "ALPHA_OP", ToString(target.alphaOp));
        AppendLine(text, "COLOR_WRITE_MASK", ToString(target.colorWriteMask));
        text += "BLEND_TARGET_END\n";
    }
    text += "SHADERLAB_PASS_STATE_END\n";
}

bool ApplyStageField(ShaderArtifactStage& stage, const std::string& key, const std::string& value)
{
    if (key == "STAGE")
    {
        const auto parsed = ParseStage(value);
        if (!parsed.has_value())
            return false;
        stage.stage = *parsed;
    }
    else if (key == "TARGET")
    {
        const auto parsed = ParseTarget(value);
        if (!parsed.has_value())
            return false;
        stage.targetPlatform = *parsed;
    }
    else if (key == "ENTRY")
    {
        stage.entryPoint = value;
    }
    else if (key == "PROFILE")
    {
        stage.targetProfile = value;
    }
    else if (key == "KEYWORD_HASH")
    {
        const auto parsed = ParseNumber<uint64_t>(value);
        if (!parsed.has_value())
            return false;
        stage.keywordHash = *parsed;
    }
    else if (key == "STATUS")
    {
        const auto parsed = ParseStatus(value);
        if (!parsed.has_value())
            return false;
        stage.output.status = *parsed;
    }
    else if (key == "CACHE_KEY")
    {
        stage.output.cacheKey = value;
    }
    else if (key == "ARTIFACT_PATH")
    {
        stage.output.artifactPath = value;
    }
    else if (key == "DIAGNOSTICS")
    {
        stage.output.diagnostics = value;
    }
    else if (key == "DEPENDENCY")
    {
        if (!value.empty())
            stage.output.dependencyPaths.push_back(value);
    }
    else if (key == "DEPENDENCIES")
    {
        stage.output.dependencyPaths = SplitDependencyPaths(value);
    }
    else if (key == "BYTECODE_HEX")
    {
        const auto parsed = FromHex(value);
        if (!parsed.has_value())
            return false;
        stage.output.bytecode = *parsed;
    }
    return true;
}

bool ApplyConstantBufferField(ShaderConstantBufferDesc& buffer, const std::string& key, const std::string& value)
{
    if (key == "NAME")
        buffer.name = value;
    else if (key == "STAGE")
    {
        const auto parsed = ParseStage(value);
        if (!parsed.has_value())
            return false;
        buffer.stage = *parsed;
        if (buffer.stageMask == ShaderStageMask::Vertex)
            buffer.stageMask = static_cast<ShaderStageMask>(ToStageMaskValue(buffer.stage));
    }
    else if (key == "STAGE_MASK")
    {
        const auto parsed = ParseNumber<uint32_t>(value);
        if (!parsed.has_value())
            return false;
        buffer.stageMask = static_cast<ShaderStageMask>(*parsed);
    }
    else if (key == "SPACE")
    {
        const auto parsed = ParseNumber<uint32_t>(value);
        if (!parsed.has_value())
            return false;
        buffer.bindingSpace = *parsed;
    }
    else if (key == "BINDING")
    {
        const auto parsed = ParseNumber<uint32_t>(value);
        if (!parsed.has_value())
            return false;
        buffer.bindingIndex = *parsed;
    }
    else if (key == "BYTE_SIZE")
    {
        const auto parsed = ParseNumber<uint32_t>(value);
        if (!parsed.has_value())
            return false;
        buffer.byteSize = *parsed;
    }
    return true;
}

bool ApplyConstantBufferMemberField(ShaderCBufferMemberDesc& member, const std::string& key, const std::string& value)
{
    if (key == "NAME")
        member.name = value;
    else if (key == "TYPE")
    {
        const auto parsed = ParseUniformType(value);
        if (!parsed.has_value())
            return false;
        member.type = *parsed;
    }
    else if (key == "BYTE_OFFSET")
    {
        const auto parsed = ParseNumber<uint32_t>(value);
        if (!parsed.has_value())
            return false;
        member.byteOffset = *parsed;
    }
    else if (key == "BYTE_SIZE")
    {
        const auto parsed = ParseNumber<uint32_t>(value);
        if (!parsed.has_value())
            return false;
        member.byteSize = *parsed;
    }
    else if (key == "ARRAY_SIZE")
    {
        const auto parsed = ParseNumber<uint32_t>(value);
        if (!parsed.has_value())
            return false;
        member.arraySize = *parsed;
    }
    return true;
}

bool ApplyPropertyField(ShaderPropertyDesc& property, const std::string& key, const std::string& value)
{
    if (key == "NAME")
        property.name = value;
    else if (key == "TYPE")
    {
        const auto parsed = ParseUniformType(value);
        if (!parsed.has_value())
            return false;
        property.type = *parsed;
    }
    else if (key == "KIND")
    {
        const auto parsed = ParseResourceKind(value);
        if (!parsed.has_value())
            return false;
        property.kind = *parsed;
    }
    else if (key == "STAGE")
    {
        const auto parsed = ParseStage(value);
        if (!parsed.has_value())
            return false;
        property.stage = *parsed;
        if (property.stageMask == ShaderStageMask::Vertex)
            property.stageMask = static_cast<ShaderStageMask>(ToStageMaskValue(property.stage));
    }
    else if (key == "STAGE_MASK")
    {
        const auto parsed = ParseNumber<uint32_t>(value);
        if (!parsed.has_value())
            return false;
        property.stageMask = static_cast<ShaderStageMask>(*parsed);
    }
    else if (key == "SPACE")
    {
        const auto parsed = ParseNumber<uint32_t>(value);
        if (!parsed.has_value())
            return false;
        property.bindingSpace = *parsed;
    }
    else if (key == "BINDING")
    {
        const auto parsed = ParseNumber<uint32_t>(value);
        if (!parsed.has_value())
            return false;
        property.bindingIndex = *parsed;
    }
    else if (key == "LOCATION")
    {
        const auto parsed = ParseNumber<int32_t>(value);
        if (!parsed.has_value())
            return false;
        property.location = *parsed;
    }
    else if (key == "ARRAY_SIZE")
    {
        const auto parsed = ParseNumber<int32_t>(value);
        if (!parsed.has_value())
            return false;
        property.arraySize = *parsed;
    }
    else if (key == "BYTE_OFFSET")
    {
        const auto parsed = ParseNumber<uint32_t>(value);
        if (!parsed.has_value())
            return false;
        property.byteOffset = *parsed;
    }
    else if (key == "BYTE_SIZE")
    {
        const auto parsed = ParseNumber<uint32_t>(value);
        if (!parsed.has_value())
            return false;
        property.byteSize = *parsed;
    }
    else if (key == "PARENT_CBUFFER")
        property.parentConstantBuffer = value;
    else if (key == "TEXTURE_DIMENSION")
    {
        const auto parsed = ParseNumber<uint32_t>(value);
        if (!parsed || *parsed > static_cast<uint32_t>(TextureDimension::TextureCubeArray))
            return false;
        property.textureDimension = static_cast<TextureDimension>(*parsed);
    }
    return true;
}

bool ApplyShaderLabPassStateField(ShaderLabPassState& state, const std::string& key, const std::string& value)
{
    if (key == "CULL")
    {
        const auto parsed = ParseShaderLabCullMode(value);
        if (!parsed.has_value())
            return false;
        state.cullMode = *parsed;
    }
    else if (key == "DEPTH_WRITE")
    {
        state.depthWrite = value == "true" || value == "1";
    }
    else if (key == "DEPTH_COMPARE")
    {
        const auto parsed = ParseCompareOp(value);
        if (!parsed.has_value())
            return false;
        state.depthCompare = *parsed;
    }
    else if (key == "BLEND_ENABLED")
    {
        state.blend.enabled = value == "true" || value == "1";
    }
    else if (key == "BLEND_COLOR_WRITE")
    {
        state.blend.colorWrite = value == "true" || value == "1";
    }
    else if (key == "ALPHA_TO_COVERAGE")
    {
        state.blend.alphaToCoverageEnable = value == "true" || value == "1";
    }
    else if (key == "INDEPENDENT_BLEND")
    {
        state.blend.independentBlendEnable = value == "true" || value == "1";
    }
    return true;
}

bool ApplyBlendTargetField(RHIRenderTargetBlendStateDesc& target, const std::string& key, const std::string& value)
{
    if (key == "BLEND_ENABLE")
    {
        target.blendEnable = value == "true" || value == "1";
    }
    else if (key == "SRC_COLOR")
    {
        const auto parsed = ParseBlendFactor(value);
        if (!parsed.has_value())
            return false;
        target.srcColor = *parsed;
    }
    else if (key == "DST_COLOR")
    {
        const auto parsed = ParseBlendFactor(value);
        if (!parsed.has_value())
            return false;
        target.dstColor = *parsed;
    }
    else if (key == "COLOR_OP")
    {
        const auto parsed = ParseBlendOp(value);
        if (!parsed.has_value())
            return false;
        target.colorOp = *parsed;
    }
    else if (key == "SRC_ALPHA")
    {
        const auto parsed = ParseBlendFactor(value);
        if (!parsed.has_value())
            return false;
        target.srcAlpha = *parsed;
    }
    else if (key == "DST_ALPHA")
    {
        const auto parsed = ParseBlendFactor(value);
        if (!parsed.has_value())
            return false;
        target.dstAlpha = *parsed;
    }
    else if (key == "ALPHA_OP")
    {
        const auto parsed = ParseBlendOp(value);
        if (!parsed.has_value())
            return false;
        target.alphaOp = *parsed;
    }
    else if (key == "COLOR_WRITE_MASK")
    {
        const auto parsed = ParseColorWriteMask(value);
        if (!parsed.has_value())
            return false;
        target.colorWriteMask = *parsed;
    }
    return true;
}
}

std::vector<uint8_t> SerializeShaderArtifactPayload(const ShaderArtifact& artifact)
{
    std::string text;
    text += "NULLUS_IMPORTED_SHADER_ARTIFACT=2\n";
    AppendLine(text, "SOURCE", artifact.sourcePath);
    AppendLine(text, "SUB_ASSET", artifact.subAssetKey);
    AppendLine(text, "TARGET_PLATFORM", artifact.targetPlatform);
    AppendLine(text,"MATERIAL_INTERFACE",SerializeMaterialShaderInterface(artifact.materialInterface));
    if (!artifact.dependencySnapshotId.empty()) AppendLine(text,"DEPENDENCY_SNAPSHOT",artifact.dependencySnapshotId);
    if (!artifact.shaderLabLightMode.empty())
        AppendLine(text, "SHADERLAB_LIGHT_MODE", artifact.shaderLabLightMode);
    if (artifact.shaderLabPassState.has_value())
        SerializeShaderLabPassState(text, *artifact.shaderLabPassState);
    SerializeReflection(text, artifact.reflection);
    if (!artifact.parameterSchema.parameters.empty())
        AppendLine(text, "MATERIAL_PARAMETER_SCHEMA", SerializeMaterialParameterSchema(artifact.parameterSchema));
    for (const auto& variant : artifact.variantReflections)
    {
        text += "VARIANT_LAYOUT_BEGIN\n";
        AppendLine(text, "VARIANT_TARGET", ToString(variant.targetPlatform));
        AppendLine(text, "VARIANT_KEYWORD_HASH", std::to_string(variant.keywordHash));
        SerializeReflection(text, variant.reflection);
        text += "VARIANT_LAYOUT_END\n";
    }

    for (const auto& stage : artifact.stages)
    {
        text += "STAGE_BEGIN\n";
        AppendLine(text, "STAGE", ToString(stage.stage));
        AppendLine(text, "TARGET", ToString(stage.targetPlatform));
        AppendLine(text, "ENTRY", stage.entryPoint);
        AppendLine(text, "PROFILE", stage.targetProfile);
        AppendLine(text, "KEYWORD_HASH", std::to_string(stage.keywordHash));
        AppendLine(text, "STATUS", ToString(stage.output.status));
        AppendLine(text, "CACHE_KEY", stage.output.cacheKey);
        AppendLine(text, "ARTIFACT_PATH", stage.output.artifactPath);
        if (!stage.output.diagnostics.empty())
            AppendLine(text, "DIAGNOSTICS", stage.output.diagnostics);
        for (const auto& dependencyPath : stage.output.dependencyPaths)
        {
            if (!dependencyPath.empty())
                AppendLine(text, "DEPENDENCY", dependencyPath);
        }
        AppendLine(text, "BYTECODE_HEX", ToHex(stage.output.bytecode));
        text += "STAGE_END\n";
    }

    return std::vector<uint8_t>(text.begin(), text.end());
}

std::vector<uint8_t> SerializeShaderArtifact(const ShaderArtifact& artifact)
{
    auto payload = SerializeShaderArtifactPayload(artifact);
    if (payload.empty())
        return {};
    NLS::Core::SerializedFileMetadata metadata;
    metadata.artifactType = NLS::Core::ArtifactType::Shader;
    metadata.schemaName = "shader";
    metadata.schemaVersion = 1u;
    metadata.subAssetKey = artifact.subAssetKey;
    metadata.targetPlatform = artifact.targetPlatform;
    return NLS::Core::WriteSerializedFile(std::move(metadata), payload);
}

std::optional<ShaderArtifact> DeserializeShaderArtifact(std::string_view text)
{
    ShaderArtifact artifact;
    bool sawHeader = false;
    bool inStage = false;
    bool inConstantBuffer = false;
    bool inConstantBufferMember = false;
    bool inProperty = false;
    bool inShaderLabPassState = false;
    bool inBlendTarget = false;
    bool inVariantLayout = false;
    ShaderVariantReflection currentVariant;
    ShaderArtifactStage currentStage;
    ShaderConstantBufferDesc currentConstantBuffer;
    ShaderCBufferMemberDesc currentConstantBufferMember;
    ShaderPropertyDesc currentProperty;
    ShaderLabPassState currentShaderLabPassState;
    RHIRenderTargetBlendStateDesc currentBlendTarget;

    std::stringstream stream {std::string(text)};
    std::string line;
    while (std::getline(stream, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        line = Trim(std::move(line));
        if (line.empty())
            continue;

        if (line == "VARIANT_LAYOUT_BEGIN")
        {
            if (inVariantLayout || inStage || inConstantBuffer || inProperty || inShaderLabPassState)
                return std::nullopt;
            inVariantLayout = true;
            currentVariant = {};
            continue;
        }
        if (line == "VARIANT_LAYOUT_END")
        {
            if (!inVariantLayout || inConstantBuffer || inProperty ||
                currentVariant.targetPlatform == ShaderTargetPlatform::Unknown)
                return std::nullopt;
            if (std::any_of(artifact.variantReflections.begin(), artifact.variantReflections.end(),
                [&currentVariant](const auto& existing) { return existing.targetPlatform == currentVariant.targetPlatform &&
                    existing.keywordHash == currentVariant.keywordHash; }))
                return std::nullopt;
            artifact.variantReflections.push_back(std::move(currentVariant));
            inVariantLayout = false;
            continue;
        }

        if (line == "STAGE_BEGIN")
        {
            if (inStage || inConstantBuffer || inConstantBufferMember || inProperty || inShaderLabPassState || inBlendTarget)
                return std::nullopt;
            inStage = true;
            currentStage = {};
            continue;
        }

        if (line == "STAGE_END")
        {
            if (!inStage)
                return std::nullopt;
            artifact.stages.push_back(std::move(currentStage));
            currentStage = {};
            inStage = false;
            continue;
        }

        if (line == "CBUFFER_BEGIN")
        {
            if (inStage || inConstantBuffer || inConstantBufferMember || inProperty || inShaderLabPassState || inBlendTarget)
                return std::nullopt;
            inConstantBuffer = true;
            currentConstantBuffer = {};
            continue;
        }

        if (line == "CBUFFER_END")
        {
            if (!inConstantBuffer || inConstantBufferMember)
                return std::nullopt;
            auto& reflection = inVariantLayout ? currentVariant.reflection : artifact.reflection;
            reflection.constantBuffers.push_back(std::move(currentConstantBuffer));
            currentConstantBuffer = {};
            inConstantBuffer = false;
            continue;
        }

        if (line == "MEMBER_BEGIN")
        {
            if (!inConstantBuffer || inConstantBufferMember)
                return std::nullopt;
            inConstantBufferMember = true;
            currentConstantBufferMember = {};
            continue;
        }

        if (line == "MEMBER_END")
        {
            if (!inConstantBufferMember)
                return std::nullopt;
            currentConstantBuffer.members.push_back(std::move(currentConstantBufferMember));
            currentConstantBufferMember = {};
            inConstantBufferMember = false;
            continue;
        }

        if (line == "PROPERTY_BEGIN")
        {
            if (inStage || inConstantBuffer || inConstantBufferMember || inProperty || inShaderLabPassState || inBlendTarget)
                return std::nullopt;
            inProperty = true;
            currentProperty = {};
            continue;
        }

        if (line == "PROPERTY_END")
        {
            if (!inProperty)
                return std::nullopt;
            auto& reflection = inVariantLayout ? currentVariant.reflection : artifact.reflection;
            reflection.properties.push_back(std::move(currentProperty));
            currentProperty = {};
            inProperty = false;
            continue;
        }

        if (line == "SHADERLAB_PASS_STATE_BEGIN")
        {
            if (inStage || inConstantBuffer || inConstantBufferMember || inProperty || inShaderLabPassState || inBlendTarget)
                return std::nullopt;
            inShaderLabPassState = true;
            currentShaderLabPassState = {};
            continue;
        }

        if (line == "SHADERLAB_PASS_STATE_END")
        {
            if (!inShaderLabPassState || inBlendTarget)
                return std::nullopt;
            artifact.shaderLabPassState = std::move(currentShaderLabPassState);
            currentShaderLabPassState = {};
            inShaderLabPassState = false;
            continue;
        }

        if (line == "BLEND_TARGET_BEGIN")
        {
            if (!inShaderLabPassState || inBlendTarget)
                return std::nullopt;
            inBlendTarget = true;
            currentBlendTarget = {};
            continue;
        }

        if (line == "BLEND_TARGET_END")
        {
            if (!inBlendTarget)
                return std::nullopt;
            currentShaderLabPassState.blend.renderTargets.push_back(currentBlendTarget);
            currentBlendTarget = {};
            inBlendTarget = false;
            continue;
        }

        const auto equals = line.find('=');
        if (equals == std::string::npos)
            return std::nullopt;

        const auto key = line.substr(0u, equals);
        const auto value = UnescapeValue(line.substr(equals + 1u));
        if (key == "NULLUS_IMPORTED_SHADER_ARTIFACT")
        {
            sawHeader = value == "1" || value == "2";
            continue;
        }

        if (inStage)
        {
            if (!ApplyStageField(currentStage, key, value))
                return std::nullopt;
            continue;
        }

        if (inConstantBufferMember)
        {
            if (!ApplyConstantBufferMemberField(currentConstantBufferMember, key, value))
                return std::nullopt;
            continue;
        }

        if (inConstantBuffer)
        {
            if (!ApplyConstantBufferField(currentConstantBuffer, key, value))
                return std::nullopt;
            continue;
        }

        if (inProperty)
        {
            if (!ApplyPropertyField(currentProperty, key, value))
                return std::nullopt;
            continue;
        }

        if (inBlendTarget)
        {
            if (!ApplyBlendTargetField(currentBlendTarget, key, value))
                return std::nullopt;
            continue;
        }

        if (inShaderLabPassState)
        {
            if (!ApplyShaderLabPassStateField(currentShaderLabPassState, key, value))
                return std::nullopt;
            continue;
        }

        if (inVariantLayout)
        {
            if (key == "VARIANT_TARGET")
            {
                const auto target = ParseTarget(value);
                if (!target) return std::nullopt;
                currentVariant.targetPlatform = *target;
            }
            else if (key == "VARIANT_KEYWORD_HASH")
            {
                const auto hash = ParseNumber<uint64_t>(value);
                if (!hash) return std::nullopt;
                currentVariant.keywordHash = *hash;
            }
            else return std::nullopt;
            continue;
        }

        if (key == "SOURCE")
            artifact.sourcePath = value;
        else if (key == "SUB_ASSET")
            artifact.subAssetKey = value;
        else if (key == "TARGET_PLATFORM")
            artifact.targetPlatform = value;
        else if (key == "DEPENDENCY_SNAPSHOT")
            artifact.dependencySnapshotId = value;
        else if(key=="MATERIAL_INTERFACE")
        {auto interface=DeserializeMaterialShaderInterface(value);if(!interface)return std::nullopt;artifact.materialInterface=std::move(*interface);}
        else if (key == "SHADERLAB_LIGHT_MODE")
            artifact.shaderLabLightMode = value;
        else if (key == "MATERIAL_PARAMETER_SCHEMA")
        {
            auto schema = DeserializeMaterialParameterSchema(value);
            if (!schema) return std::nullopt;
            artifact.parameterSchema = std::move(*schema);
        }
    }

    if (!sawHeader ||
        inStage || inVariantLayout ||
        inConstantBuffer ||
        inConstantBufferMember ||
        inProperty ||
        inShaderLabPassState ||
        inBlendTarget ||
        artifact.sourcePath.empty() ||
        artifact.subAssetKey.empty())
    {
        return std::nullopt;
    }
    return artifact;
}

std::optional<ShaderArtifact> DeserializeShaderArtifact(const std::vector<uint8_t>& bytes)
{
    const auto container = NLS::Core::ReadSerializedFile(
        bytes,
        NLS::Core::ArtifactType::Shader,
        1u);
    if (!container.has_value())
        return std::nullopt;

    return DecodeShaderArtifact(*container);
}

std::optional<ShaderArtifact> DecodeShaderArtifact(const Core::SerializedFile& artifact)
{
    if (artifact.metadata.artifactType != Core::ArtifactType::Shader || artifact.metadata.schemaVersion != 1u ||
        artifact.payload.empty())
        return std::nullopt;

    return DeserializeShaderArtifact(std::string_view(
        reinterpret_cast<const char*>(artifact.payload.data()), artifact.payload.size()));
}

std::optional<ShaderArtifact> LoadShaderArtifact(
    const std::filesystem::path& path,
    const bool requireRuntimeAuthorization)
{
    std::string error;
    const auto container = NLS::Core::ReadArtifactFileChunked(
        path,
        {
            NLS::Core::ArtifactType::Shader,
            "shader",
            NLS::Core::SerializedFilePayloadValidation::VerifyHash,
            UINT64_MAX,
#if defined(NLS_ENABLE_TEST_HOOKS)
            requireRuntimeAuthorization
#else
            true
#endif
        },
        &error);
    if (!container.has_value())
        return std::nullopt;
    return DecodeShaderArtifact(*container);
}

void AppendGlslShaderArtifactStages(ShaderArtifact& artifact)
{
    std::vector<ShaderVariantReflection> glslLayouts;
    for (const auto& variant : artifact.variantReflections)
        if (variant.targetPlatform == ShaderTargetPlatform::SPIRV &&
            std::none_of(artifact.variantReflections.begin(), artifact.variantReflections.end(),
                [&variant](const auto& existing) { return existing.targetPlatform == ShaderTargetPlatform::GLSL &&
                    existing.keywordHash == variant.keywordHash; }))
            glslLayouts.push_back({ShaderTargetPlatform::GLSL, variant.keywordHash, variant.reflection});
    artifact.variantReflections.insert(artifact.variantReflections.end(), glslLayouts.begin(), glslLayouts.end());
    std::vector<ShaderArtifactStage> glslStages;
    for (const auto& stage : artifact.stages)
    {
        if (stage.targetPlatform != ShaderTargetPlatform::SPIRV ||
            stage.output.status != ShaderCompilationStatus::Succeeded ||
            stage.output.artifactPath.empty())
        {
            continue;
        }

        auto glslPath = GetGlslArtifactPath(stage.output.artifactPath, stage.stage);

        std::string glslText;
        if (std::ifstream input(glslPath, std::ios::binary); input)
        {
            glslText = {
                std::istreambuf_iterator<char>(input),
                std::istreambuf_iterator<char>()};
        }
        if (glslText.empty())
        {
            glslText = CrossCompileSpirvToGlsl(stage.output);
            if (!glslText.empty())
            {
                std::string diagnostics;
                WriteShaderArtifactTextAtomic(glslPath.string(), glslText, &diagnostics);
            }
        }
        if (glslText.empty())
            continue;

        auto glslStage = stage;
        glslStage.targetPlatform = ShaderTargetPlatform::GLSL;
        glslStage.entryPoint = "main";
        glslStage.targetProfile = "glsl_430";
        glslStage.output.status = ShaderCompilationStatus::Succeeded;
        glslStage.output.bytecode.assign(glslText.begin(), glslText.end());
        glslStage.output.diagnostics = "Generated from SPIR-V.";
        glslStage.output.artifactPath = glslPath.string();
        glslStages.push_back(std::move(glslStage));
    }

    for (auto& glslStage : glslStages)
    {
        const auto exists = std::any_of(
            artifact.stages.begin(),
            artifact.stages.end(),
            [&glslStage](const ShaderArtifactStage& existing)
            {
                return existing.stage == glslStage.stage &&
                    existing.targetPlatform == glslStage.targetPlatform &&
                    existing.keywordHash == glslStage.keywordHash;
            });
        if (!exists)
            artifact.stages.push_back(std::move(glslStage));
    }
}

bool HasUsableShaderArtifactStage(const ShaderArtifact& artifact)
{
    return std::any_of(
        artifact.stages.begin(),
        artifact.stages.end(),
        [](const ShaderArtifactStage& stage)
        {
            return stage.output.status == ShaderCompilationStatus::Succeeded &&
                stage.targetPlatform != ShaderTargetPlatform::Unknown &&
                !stage.output.bytecode.empty();
        });
}

bool HasUsableShaderArtifactStage(
    const ShaderArtifact& artifact,
    ShaderTargetPlatform targetPlatform)
{
    return std::any_of(
        artifact.stages.begin(),
        artifact.stages.end(),
        [targetPlatform](const ShaderArtifactStage& stage)
        {
            return stage.targetPlatform == targetPlatform &&
                stage.output.status == ShaderCompilationStatus::Succeeded &&
                !stage.output.bytecode.empty();
        });
}
}
