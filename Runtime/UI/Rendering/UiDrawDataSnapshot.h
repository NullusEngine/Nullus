#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "UI/UIDef.h"
#include "UI/Rendering/UIDrawSnapshot.h"

namespace NLS::UI
{
    enum class UiDrawCallbackKind : uint8_t
    {
        None = 0,
        ResetRenderState,
        Unsupported
    };

    enum class UiTextureSynchronizationScope : uint8_t
    {
        PreviousFrameOrStatic = 0,
        SameFrameProducer
    };

    // Font-atlas commands name the atlas page they sample. The page index lives
    // in the low 16 bits of the marker so one texture id selects one page texture.
    constexpr uint64_t kUiFontAtlasTextureMarker = 0x4e55000000000000ull;
    constexpr uint32_t kUiFontAtlasPageMask = 0xffffu;

    /** @brief Builds the texture id that names a font-atlas page. */
    [[nodiscard]] constexpr uint64_t MakeUiFontAtlasTextureId(uint32_t pageIndex)
    {
        return kUiFontAtlasTextureMarker | (static_cast<uint64_t>(pageIndex) & kUiFontAtlasPageMask);
    }

    /** @brief Extracts the page index from a font-atlas texture id. */
    [[nodiscard]] constexpr uint32_t DecodeUiFontAtlasPage(uint64_t textureId)
    {
        return static_cast<uint32_t>(textureId & kUiFontAtlasPageMask);
    }

    struct UiTextureId
    {
        uint64_t value = 0u;
        uint32_t generation = 0u;

        [[nodiscard]] bool IsFontAtlas() const
        {
            if (value == 0u && generation == 0u)
                return true;
            // Packed scene texture ids carry the marker in the high 16 bits of the
            // 64-bit value; the 32-bit form appears when only the id is preserved.
            constexpr uint64_t sceneTextureMarker = 0x4e55000000000000ull;
            constexpr uint64_t sceneTextureMarkerMask = 0xffff000000000000ull;
            if ((value & sceneTextureMarkerMask) == sceneTextureMarker)
                return true;
            return (value & 0xffff0000ull) == 0x4e550000ull;
        }
        [[nodiscard]] bool IsValid() const { return value != 0u && generation != 0u; }
    };

    struct UiDrawVertex
    {
        float position[2] {};
        float uv[2] {};
        float color[4] {};
        float sdf = 0.0f;
    };

    struct UiDrawCommandSnapshot
    {
        uint32_t elementCount = 0u;
        uint32_t indexOffset = 0u;
        uint32_t vertexOffset = 0u;
        float clipRect[4] {};
        uint32_t clipTextureIndex = 0u;
        bool usesFontAtlas = false;
        UiTextureId textureId {};
        UiDrawCallbackKind callbackKind = UiDrawCallbackKind::None;
        bool hasUnsupportedTextureId = false;
        UIRenderEffect effect {};
        // Active mask stack for this command, or UIMaskStackNone.
        uint32_t maskStackIndex = UIMaskStackNone;
        // Non-zero marks a stencil-mask-write command; stencilClear zeroes stencil over the command geometry.
        uint32_t stencilWriteRef = 0u;
        bool stencilClear = false;
    };

    struct UiDrawListSnapshot
    {
        std::vector<UiDrawVertex> vertices;
        std::vector<uint32_t> indices;
        std::vector<UiDrawCommandSnapshot> commands;
    };

    struct UiDrawDataCopyDiagnostics
    {
        uint64_t cpuTimeNanoseconds = 0u;
        uint64_t copiedVertexBytes = 0u;
        uint64_t copiedIndexBytes = 0u;
        uint32_t copiedCommandCount = 0u;
    };

    // Text remains metadata until the shaping/font atlas path is available.
    // Keeping it on the common snapshot prevents a text-only change from
    // being mistaken for an unchanged frame and gives future UI renderers a
    // stable hand-off without another adapter type.
    struct UiTextRunSnapshot
    {
        std::string text;
        float x = 0.0f;
        float y = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        float fontSize = 16.0f;
        float color[4] { 1.0f, 1.0f, 1.0f, 1.0f };
        uint32_t clipIndex = UIClipIndexNone;
        uint64_t fontAssetId = 0u;
        uint64_t sortKey = 0u;
        uint16_t fontPixelSize = 16u;
        uint32_t maskStackIndex = UIMaskStackNone;
    };

    struct UiDrawDataSnapshot
    {
        uint64_t frameId = 0u;
        uint64_t contentSignature = 0u;
        // Opaque retained command stream attached by the host. The UI module does not depend on the renderer type;
        // the RHI overlay casts it to its own command-stream snapshot when the field is set.
        std::shared_ptr<const void> commandStream;
        float displayPos[2] {};
        float displaySize[2] {};
        float framebufferScale[2] { 1.0f, 1.0f };
        uint32_t totalVertexCount = 0u;
        uint32_t totalIndexCount = 0u;
        uint32_t drawListCount = 0u;
        bool hasVisibleDraws = false;
        // True when this snapshot was flattened from a retained UIRenderDevice. The command-stream path has
        // append-only page prefixes, so a renderer can upload only the tail after the layout generation it already
        // has. An adapted draw list is rebuilt wholesale and always needs a full upload.
        bool fromCommandStream = false;
        uint64_t deviceGeneration = 0u;
        bool containsUnsupportedUserCallback = false;
        bool containsUnsupportedTextureId = false;
        bool containsDeferredText = false;
        UiDrawDataCopyDiagnostics copyDiagnostics;
        std::vector<UiDrawListSnapshot> drawLists;
        std::vector<UiTextRunSnapshot> textRuns;
        std::vector<UIDrawMaskLayer> maskLayers;
        std::vector<UIDrawMaskStack> maskStacks;
    };

    // Returns the innermost layer of the requested kind active for this stack, or null. The SDF shader can express one
    // rounded rectangle per draw, so a nested RectMask2D uses the layer closest to the content; stencil layers are not
    // resolved here.
    inline const UIDrawMaskLayer* FindInnermostMaskLayer(
        const UiDrawDataSnapshot& snapshot, const uint32_t stackIndex, const UIMaskKind kind)
    {
        if (stackIndex == UIMaskStackNone || stackIndex >= snapshot.maskStacks.size())
            return nullptr;
        const auto& stack = snapshot.maskStacks[stackIndex];
        for (auto iterator = stack.layerIndices.rbegin(); iterator != stack.layerIndices.rend(); ++iterator)
        {
            const uint32_t layerIndex = *iterator;
            if (layerIndex >= snapshot.maskLayers.size())
                continue;
            if (snapshot.maskLayers[layerIndex].kind == kind)
                return &snapshot.maskLayers[layerIndex];
        }
        return nullptr;
    }

    NLS_UI_API uint64_t PackUiTextureId(UiTextureId id);
    NLS_UI_API std::optional<UiTextureId> UnpackUiTextureId(uint64_t encodedTextureId);
    NLS_UI_API uint64_t ComputeUiDrawDataContentSignature(const UiDrawDataSnapshot& snapshot);
    NLS_UI_API uint64_t ResolveUiDrawDataContentSignature(const UiDrawDataSnapshot& snapshot);
}
