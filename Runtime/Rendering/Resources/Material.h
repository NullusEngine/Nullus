#pragma once

#include <algorithm>
#include <any>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <type_traits>
#include <vector>

#include "Object/Object.h"
#include "Reflection/Macros.h"
#include "Rendering/Data/StateMask.h"
#include "Rendering/Data/PipelineState.h"
#include "Rendering/RHI/Core/RHIPipeline.h"
#include "Rendering/Resources/MaterialLayout.h"
#include "Rendering/Resources/MaterialParameterBlock.h"
#include "Rendering/Resources/MaterialResourceSet.h"
#include "Rendering/Resources/ResourceBinding.h"
#include "Rendering/Settings/EComparaisonAlgorithm.h"
#include "Rendering/Settings/ECullFace.h"
#include "Rendering/Settings/EPrimitiveMode.h"
#include "Rendering/ShaderLab/ShaderLabTypes.h"
#include "Rendering/ShaderLab/ShaderLabVariant.h"
#include "Resources/Material.generated.h"
#include "RenderDef.h"

namespace NLS::Render { struct MaterialAsset; }

namespace NLS::Render
{
    struct MaterialRuntimeResource;
    struct MaterialPipelineStateOverrides;
    enum class MaterialSurfaceMode : uint8_t;
    class Material;
    class Shader;
    struct ShaderPropertyDesc;
    struct ShaderConstantBufferDesc;

    struct MaterialMutationRecord
    {
        const Material* material = nullptr;
        uint64_t instanceId = 0u;
    };
    class Texture2D;
}
namespace NLS::Render
{
    class RHIDevice;
    class RHIBindingLayout;
    class RHIBindingSet;
    class PipelineCache;
    class RHIPipelineLayout;
    class RHIGraphicsPipeline;
}

namespace NLS::Render
{
class Driver;
}

namespace NLS::Render
{
class ABaseRenderer;
}

namespace NLS::Render
{
struct MaterialPipelineStateOverrides
{
    static constexpr size_t kInlineColorFormatCapacity = 4u;
    static constexpr size_t kInlineColorSpaceCapacity = 4u;
    static constexpr size_t kInlineRenderTargetBlendStateCapacity = 4u;
    std::optional<bool> depthWrite, colorWrite, blending, depthTest, hasDepthAttachment, culling, stencilTest;
    std::optional<bool> alphaToCoverage, independentBlend, wireframe;
    std::optional<uint32_t> stencilWriteMask, sampleCount;
    std::optional<uint32_t> stencilReadMask,stencilReference;
    std::optional<EComparaisonAlgorithm> stencilCompare;
    std::optional<EOperation> stencilPassOp;
    std::optional<EComparaisonAlgorithm> depthCompare;
    std::optional<ECullFace> cullFace;
    std::optional<TextureFormat> depthFormat;
    std::optional<std::vector<TextureFormat>> colorFormats;
    std::optional<std::vector<TextureColorSpace>> colorSpaces;
    std::optional<std::vector<RHIRenderTargetBlendStateDesc>> renderTargetBlendStates;
    std::array<TextureFormat, kInlineColorFormatCapacity> inlineColorFormats {};
    std::array<TextureColorSpace, kInlineColorSpaceCapacity> inlineColorSpaces {};
    std::array<RHIRenderTargetBlendStateDesc, kInlineRenderTargetBlendStateCapacity> inlineRenderTargetBlendStates {};
    size_t inlineColorFormatCount = 0u;
    size_t inlineColorSpaceCount = 0u;
    size_t inlineRenderTargetBlendStateCount = 0u;
    bool inlineColorFormatsSet = false;
    bool inlineColorSpacesSet = false;
    bool inlineRenderTargetBlendStatesSet = false;
    void SetColorFormats(std::span<const TextureFormat> formats)
    {
        inlineColorFormatCount = 0u;
        inlineColorFormatsSet = true;
        colorFormats.reset();
        if (formats.size() <= inlineColorFormats.size())
        {
            for (size_t i = 0u; i < formats.size(); ++i)
                inlineColorFormats[i] = formats[i];
            inlineColorFormatCount = formats.size();
            return;
        }

        colorFormats = std::vector<TextureFormat>(formats.begin(), formats.end());
        inlineColorFormatsSet = false;
    }

    bool HasColorFormatsOverride() const { return inlineColorFormatsSet || colorFormats.has_value(); }

    void SetColorSpaces(std::span<const TextureColorSpace> spaces)
    {
        inlineColorSpaceCount = 0u;
        inlineColorSpacesSet = true;
        colorSpaces.reset();
        if (spaces.size() <= inlineColorSpaces.size())
        {
            for (size_t i = 0u; i < spaces.size(); ++i)
                inlineColorSpaces[i] = spaces[i];
            inlineColorSpaceCount = spaces.size();
            return;
        }

        colorSpaces = std::vector<TextureColorSpace>(spaces.begin(), spaces.end());
        inlineColorSpacesSet = false;
    }

    bool HasColorSpacesOverride() const { return inlineColorSpacesSet || colorSpaces.has_value(); }

    void SetRenderTargetBlendStates(std::span<const RHIRenderTargetBlendStateDesc> states)
    {
        inlineRenderTargetBlendStateCount = 0u;
        inlineRenderTargetBlendStatesSet = true;
        renderTargetBlendStates.reset();
        if (states.size() <= inlineRenderTargetBlendStates.size())
        {
            for (size_t i = 0u; i < states.size(); ++i)
                inlineRenderTargetBlendStates[i] = states[i];
            inlineRenderTargetBlendStateCount = states.size();
            return;
        }

        renderTargetBlendStates = std::vector<RHIRenderTargetBlendStateDesc>(states.begin(), states.end());
        inlineRenderTargetBlendStatesSet = false;
    }

    bool HasRenderTargetBlendStatesOverride() const
    {
        return inlineRenderTargetBlendStatesSet || renderTargetBlendStates.has_value();
    }

    std::span<const RHIRenderTargetBlendStateDesc> GetRenderTargetBlendStates() const
    {
        if (renderTargetBlendStates.has_value())
            return std::span<const RHIRenderTargetBlendStateDesc>(*renderTargetBlendStates);
        if (inlineRenderTargetBlendStatesSet)
            return std::span<const RHIRenderTargetBlendStateDesc>(
                inlineRenderTargetBlendStates.data(),
                inlineRenderTargetBlendStateCount);
        return {};
    }

    std::span<const TextureFormat> GetColorFormats() const
    {
        if (colorFormats.has_value())
            return std::span<const TextureFormat>(*colorFormats);
        if (inlineColorFormatsSet)
            return std::span<const TextureFormat>(inlineColorFormats.data(), inlineColorFormatCount);
        return {};
    }

    std::span<const TextureColorSpace> GetColorSpaces() const
    {
        if (colorSpaces.has_value())
            return std::span<const TextureColorSpace>(*colorSpaces);
        if (inlineColorSpacesSet)
            return std::span<const TextureColorSpace>(inlineColorSpaces.data(), inlineColorSpaceCount);
        return {};
    }

    friend bool operator==(const MaterialPipelineStateOverrides& lhs, const MaterialPipelineStateOverrides& rhs)
    {
        return lhs.depthWrite == rhs.depthWrite &&
            lhs.colorWrite == rhs.colorWrite &&
            lhs.blending == rhs.blending &&
            lhs.depthTest == rhs.depthTest &&
            lhs.hasDepthAttachment == rhs.hasDepthAttachment &&
            lhs.culling == rhs.culling &&
            lhs.stencilTest == rhs.stencilTest &&
            lhs.alphaToCoverage == rhs.alphaToCoverage &&
            lhs.independentBlend == rhs.independentBlend &&
            lhs.wireframe == rhs.wireframe &&
            lhs.stencilWriteMask == rhs.stencilWriteMask &&
            lhs.stencilReadMask==rhs.stencilReadMask && lhs.stencilReference==rhs.stencilReference &&
            lhs.stencilCompare==rhs.stencilCompare && lhs.stencilPassOp==rhs.stencilPassOp &&
            lhs.sampleCount == rhs.sampleCount &&
            lhs.depthCompare == rhs.depthCompare &&
            lhs.cullFace == rhs.cullFace &&
            lhs.depthFormat == rhs.depthFormat &&
            lhs.HasColorFormatsOverride() == rhs.HasColorFormatsOverride() &&
            lhs.GetColorFormats().size() == rhs.GetColorFormats().size() &&
            std::equal(
                lhs.GetColorFormats().begin(),
                lhs.GetColorFormats().end(),
                rhs.GetColorFormats().begin()) &&
            lhs.HasColorSpacesOverride() == rhs.HasColorSpacesOverride() &&
            lhs.GetColorSpaces().size() == rhs.GetColorSpaces().size() &&
            std::equal(
                lhs.GetColorSpaces().begin(),
                lhs.GetColorSpaces().end(),
                rhs.GetColorSpaces().begin()) &&
            lhs.HasRenderTargetBlendStatesOverride() == rhs.HasRenderTargetBlendStatesOverride() &&
            lhs.GetRenderTargetBlendStates().size() == rhs.GetRenderTargetBlendStates().size() &&
            std::equal(
                lhs.GetRenderTargetBlendStates().begin(),
                lhs.GetRenderTargetBlendStates().end(),
                rhs.GetRenderTargetBlendStates().begin());
    }

    friend bool operator!=(const MaterialPipelineStateOverrides& lhs, const MaterialPipelineStateOverrides& rhs)
    {
        return !(lhs == rhs);
    }

    NLS_RENDER_API size_t GetHash() const;
};

NLS_RENDER_API MaterialPipelineStateOverrides BuildMaterialPipelineStateOverrides(
    const NLS::Render::ShaderLabPassState& state);

enum class MaterialBindingDiagnosticSeverity : uint8_t
{
    Info,
    Warning,
    Error
};

struct MaterialBindingDiagnostic
{
    MaterialBindingDiagnosticSeverity severity = MaterialBindingDiagnosticSeverity::Info;
    std::string bindingName;
    std::string message;
};

NLS_RENDER_API bool CaptureMaterialConstantBuffer(const ShaderConstantBufferDesc& layout, const MaterialParameterBlock& parameters,
    std::vector<uint8_t>& bytes, std::string& error);

/**
 * A material is a combination of a shader and some settings (Material settings and shader settings)
 */
CLASS(NLS_RENDER_API Material) : public NLS::NamedObject
{
public:
    GENERATED_BODY()

    using ShaderType = Shader;
    using Texture2DType = Texture2D;

    /**
     * Creates a material
     * @param p_shader
     */
    Material(Shader* p_shader = nullptr);
    ~Material();
    // The public Material identity stays stable when a published base changes.
    void CopyRuntimeFrom(const Material& source);
    std::unique_ptr<Material> CreateDynamicCopy() const;

    /// @brief Captures material inputs for deferred scene rendering.
    /// @return A render-owned copy shared by proxies until the source changes.
    /// @note Only the render thread may update the copy's resolved resources.
    [[nodiscard]] std::shared_ptr<Material> CaptureRenderSnapshot() const;
    void SetExternalBuffer(std::string name,std::shared_ptr<RHIBuffer> buffer);
    bool IsDynamicInstance() const { return m_dynamicInstance; }
    std::shared_ptr<const MaterialRuntimeResource> CaptureRuntimeResource(
        const std::shared_ptr<RHIDevice>& device,const Shader* effectiveShader = nullptr) const;
    void SetAssetData(std::shared_ptr<const NLS::Render::MaterialAsset> asset)
    { m_assetData=std::move(asset); m_assetBaseline.reset(); }
    const std::shared_ptr<const NLS::Render::MaterialAsset>& GetAssetData() const { return m_assetData; }
    void SetAssetBaseline(std::shared_ptr<const NLS::Render::MaterialAsset> baseline)
    { m_assetBaseline=std::move(baseline); }
    const std::shared_ptr<const NLS::Render::MaterialAsset>& GetAssetBaseline() const { return m_assetBaseline; }

    /**
     * Defines the shader to attach to this material instance
     * @param p_shader
     */
    void SetShader(Shader* p_shader);

    /**
     * Fill uniform with default uniform values
     */
    void FillUniform();

    void SyncParameterLayout();

    void RebuildBindingLayout();
    void RebuildBindingSet() const;
    void RebuildBindingSet(const Shader* effectiveShader, const std::shared_ptr<RHIDevice>& device = {}) const;

    /**
     * Set a shader uniform value
     * @param p_key
     * @param p_value
     */
    template<typename T>
    void Set(const std::string& p_key, const T& p_value);

    /**
     * Set a shader uniform value
     * @param p_key
     */
    template<typename T>
    const T& Get(const std::string p_key) const;

    /**
     * Returns the attached shader
     */
    Shader* GetShader();
    const Shader* GetShader() const;
    Shader* ResolveShaderForLightMode(std::string_view lightMode) const;
    void SetShaderLabSourcePath(std::string sourcePath);
    const std::string& GetShaderLabSourcePath() const;
    bool HasExplicitShaderLabSourcePath() const;
    void SetShaderReferencePath(std::string shaderPath);
    const std::string& GetShaderReferencePath() const;
    void RegisterShaderLabPassShader(Shader* shader);
    void ClearShaderReferences(const Shader* shader);
    static void ClearShaderReferencesFromLiveMaterials(const Shader* shader);

    /**
     * Returns true if the material has a shader attached
     */
    bool HasShader() const;

    /**
     * Returns true if the material is valid
     */
    bool IsValid() const;

    /**
     * Defines if the material is blendable for legacy opaque/transparent callers.
     * Decal materials stay blendable; call SetSurfaceMode(Opaque) or
     * SetSurfaceMode(Transparent) to leave Decal mode.
     * @param p_blendable
     */
    void SetBlendable(bool p_blendable);
    void SetSurfaceMode(MaterialSurfaceMode surfaceMode);

    /**
     * Defines if the material has backface culling
     * @param p_backfaceCulling
     */
    void SetBackfaceCulling(bool p_backfaceCulling);

    /**
     * Defines if the material has frontface culling
     * @param p_frontfaceCulling
     */
    void SetFrontfaceCulling(bool p_frontfaceCulling);

    /**
     * Defines if the material has depth test
     * @param p_depthTest
     */
    void SetDepthTest(bool p_depthTest);

    /**
     * Defines if the material has depth writting
     * @param p_depthWriting
     */
    void SetDepthWriting(bool p_depthWriting);

    /**
     * Defines if the material has color writting
     * @param p_colorWriting
     */
    void SetColorWriting(bool p_colorWriting);

    /**
     * Defines the number of instances
     * @param p_instances
     */
    void SetGPUInstances(int p_instances);
    void EnableKeyword(std::string keyword);
    void DisableKeyword(std::string_view keyword);
    bool IsKeywordEnabled(std::string_view keyword) const;
    std::vector<std::string> GetShaderLabKeywordNames() const;
    /// @brief Copies the enabled keywords for this material.
    /// @return The keywords at the time of the call.
    NLS::Render::ShaderLabKeywordSet GetShaderLabKeywords() const;

    /**
     * Returns true if the material is blendable
     */
    bool IsBlendable() const;
    MaterialSurfaceMode GetSurfaceMode() const;
    bool IsDecal() const;
    bool IsTransparentSurface() const;

    /**
     * Returns true if the material has backface culling
     */
    bool HasBackfaceCulling() const;

    /**
     * Returns true if the material has frontface culling
     */
    bool HasFrontfaceCulling() const;

    /**
     * Returns true if the material has depth test
     */
    bool HasDepthTest() const;

    /**
     * Returns true if the material has depth writing
     */
    bool HasDepthWriting() const;

    /**
     * Returns true if the material has color writing
     */
    bool HasColorWriting() const;

    /**
     * Returns the number of instances
     */
    int GetGPUInstances() const;

    /**
     * Generate a state mask with the current material settings
     */
    const StateMask GenerateStateMask() const;

    const MaterialParameterBlock& GetParameterBlock() const;

    /**
     * Returns the uniforms data of the material
     */
    const std::map<std::string, std::any>& GetUniformsData() const;

    // Formal RHI methods - exposed for renderer direct access
    std::shared_ptr<RHIGraphicsPipeline> BuildRecordedGraphicsPipeline(
        const std::shared_ptr<RHIDevice>& device,
        const std::shared_ptr<PipelineCache>& pipelineCache,
        EPrimitiveMode primitiveMode,
        const PipelineState& pipelineState,
        MaterialPipelineStateOverrides overrides = {},
        bool* hasPipelineLayout = nullptr,
        bool* hasVertexShader = nullptr,
        bool* hasFragmentShader = nullptr,
        const Shader* effectiveShader = nullptr) const;
    void ResetRuntimeState() const;
    void EnsureShaderGenerationCacheCurrent() const;
    void InvalidateExplicitBindingSetCache() const;
    std::shared_ptr<RHIBindingSet> GetRecordedBindingSet(const std::shared_ptr<RHIDevice>& device) const;
    std::shared_ptr<RHIBindingSet> GetRecordedBindingSet(
        const std::shared_ptr<RHIDevice>& device,
        const Shader* effectiveShader) const;
    /// @brief Rebuilds the material resources and captures their bindings.
    /// @return A copy independent of subsequent cache invalidations.
    MaterialResourceSet GetBindingSet() const;
    /// @brief Resolves the material binding layout.
    /// @param device Device that owns the resource.
    /// @return A retained handle, or null if resolution failed.
    std::shared_ptr<RHIBindingLayout> GetExplicitBindingLayout(const std::shared_ptr<RHIDevice>& device) const;
    /// @brief Resolves the material binding layout.
    /// @param device Device that owns the resource.
    /// @param effectiveShader Pass shader, or null to use the primary shader.
    /// @return A retained handle, or null if resolution failed.
    std::shared_ptr<RHIBindingLayout> GetExplicitBindingLayout(
        const std::shared_ptr<RHIDevice>& device,
        const Shader* effectiveShader) const;
    /// @brief Resolves the material binding set.
    /// @param device Device that owns the resource.
    /// @return A retained handle, or null if resolution failed.
    std::shared_ptr<RHIBindingSet> GetExplicitBindingSet(const std::shared_ptr<RHIDevice>& device) const;
    /// @brief Resolves the material binding set.
    /// @param device Device that owns the resource.
    /// @param effectiveShader Pass shader, or null to use the primary shader.
    /// @return A retained handle, or null if resolution failed.
    std::shared_ptr<RHIBindingSet> GetExplicitBindingSet(
        const std::shared_ptr<RHIDevice>& device,
        const Shader* effectiveShader) const;
    /// @brief Resolves the graphics pipeline layout.
    /// @param device Device that owns the resource.
    /// @return A retained handle, or null if resolution failed.
    std::shared_ptr<RHIPipelineLayout> GetExplicitPipelineLayout(const std::shared_ptr<RHIDevice>& device) const;
    /// @brief Resolves the graphics pipeline layout.
    /// @param device Device that owns the resource.
    /// @param effectiveShader Pass shader, or null to use the primary shader.
    /// @return A retained handle, or null if resolution failed.
    std::shared_ptr<RHIPipelineLayout> GetExplicitPipelineLayout(
        const std::shared_ptr<RHIDevice>& device,
        const Shader* effectiveShader) const;
    /// @brief Captures the latest explicit binding diagnostics.
    /// @return Diagnostics independent of subsequent binding requests.
    std::vector<MaterialBindingDiagnostic> GetLastExplicitBindingDiagnostics() const;
    bool HasExplicitBindingErrors() const;
    bool RequiresPassDescriptorSet() const;
    bool RequiresPassDescriptorSet(const Shader* effectiveShader) const;
    // Call only after render work and GPU fences for this device have drained.
    static void ReleaseDefaultTexturesForDevice(uint64_t deviceIdentity);
    void SetRawParameter(const std::string& name, std::any value);
    void MarkParametersDirty();
#if defined(NLS_ENABLE_TEST_HOOKS)
    struct ExplicitShaderCacheEntryCountsForTesting
    {
        size_t bindingLayouts = 0u;
        size_t bindingSets = 0u;
        size_t pipelineLayouts = 0u;
    };

    uint64_t GetCachedShaderGenerationForTesting() const;
    uint64_t GetIndexedObjectDataShaderValidationCountForTesting() const;
    ExplicitShaderCacheEntryCountsForTesting GetExplicitShaderCacheEntryCountsForTesting(
        uint64_t shaderInstanceId,
        uint64_t shaderGeneration) const;
    size_t GetExplicitBindingDiagnosticCountForTesting(
        uint64_t shaderInstanceId,
        uint64_t shaderGeneration) const;
#endif
    void SetTextureResourcePath(const std::string& name, std::string path);
    void SetOwnedCubeTexture(const std::string& name,std::shared_ptr<class TextureCube> texture);
    void SetOwnedTexture2D(const std::string& name,std::shared_ptr<class Texture2D> texture);
    void ClearTextureResourcePath(const std::string& name);
    std::string GetTextureResourcePath(const std::string& name) const;
    const std::map<std::string, std::string>& GetTextureResourcePaths() const;
    void SetSamplerOverride(const std::string& name, const SamplerDesc& sampler);
    void ClearSamplerOverride(const std::string& name);
    void ClearSamplerOverrides();
    const SamplerDesc* GetSamplerOverride(const std::string& name) const;
    const std::map<std::string, SamplerDesc>& GetSamplerOverrides() const;
    uint64_t GetInstanceId() const;
    uint64_t GetParameterRevision() const;
    uint64_t GetRenderStateRevision() const;
    static uint64_t GetGlobalMutationEpoch() noexcept;
    static bool GetMutationsSince(
        uint64_t sinceEpoch,
        MaterialMutationRecord* mutations,
        size_t capacity,
        size_t& mutationCount);
    static uint64_t GetLiveRegistryGeneration() noexcept;
    static bool IsLive(const Material* material) noexcept;
    uint64_t GetBindingRevision() const;
    uint64_t GetExplicitBindingSetCreationCount() const;
    uint64_t GetExplicitSnapshotBufferCreationCount() const;

    std::string path;

protected:
    std::optional<ShaderPropertyDesc> FindMaterialProperty(const std::string& key) const;
    bool EnsureMaterialParameterExists(const std::string& key);

    Shader* m_shader = nullptr;
    std::string m_shaderLabSourcePath;
    bool m_shaderLabSourcePathExplicit = false;
    std::string m_shaderReferencePath;
    std::unordered_map<std::string, Shader*> m_shaderLabPassShadersByLightMode;
    MaterialParameterBlock m_parameterBlock;
    std::map<std::string, std::string> m_textureResourcePaths;
    std::map<std::string, SamplerDesc> m_samplerOverrides;
    std::map<std::string,std::shared_ptr<RHIBuffer>> m_externalBuffers;
    NLS::Render::ShaderLabKeywordSet m_shaderLabKeywords;
    MaterialLayout m_materialLayout;
    ResourceBindingLayout m_bindingLayout;
    // Shader generation refresh can re-enter binding construction through FillUniform.
    mutable std::recursive_mutex m_runtimeMutex;

    bool m_blendable = false;
    bool m_dynamicInstance = false;
    std::shared_ptr<const NLS::Render::MaterialAsset> m_assetData;
    std::shared_ptr<const NLS::Render::MaterialAsset> m_assetBaseline;
    std::map<std::string,std::shared_ptr<class TextureCube>> m_ownedCubeTextures;
    std::map<std::string,std::shared_ptr<class Texture2D>> m_ownedTextures2D;
    MaterialSurfaceMode m_surfaceMode;
    bool m_backfaceCulling = true;
    bool m_frontfaceCulling = false;
    bool m_depthTest = true;
    bool m_depthWriting = true;
    bool m_colorWriting = true;
    int m_gpuInstances = 1;
    uint64_t m_instanceId = 0u;
    uint64_t m_renderStateRevision = 1u;
    mutable uint64_t m_bindingRevision = 1u;

private:
    struct MaterialRuntimeState;
    std::unique_ptr<MaterialRuntimeState> m_runtimeState;

    /// @brief Copies shader and parameter inputs while both materials are locked.
    /// @param source Material supplying the inputs.
    void CopyInputsFrom(const Material& source);
    void TouchRenderStateRevision();
    void PruneStaleExplicitShaderGenerationEntries(
        uint64_t shaderInstanceId,
        uint64_t shaderGeneration) const;

    friend class NLS::Render::Driver;
    friend class NLS::Render::ABaseRenderer;
};

enum class MaterialSurfaceMode : uint8_t
{
    Opaque = 0,
    Transparent,
    Decal
};

NLS_RENDER_API const char* MaterialSurfaceModeName(MaterialSurfaceMode mode);
NLS_RENDER_API std::optional<MaterialSurfaceMode> ParseMaterialSurfaceMode(const std::string& value);
NLS_RENDER_API bool MaterialIdentitySuggestsDecal(
    std::string_view displayName,
    std::string_view sourceSubAsset);
} // namespace NLS::Render

#include "Rendering/Resources/Material.inl"
