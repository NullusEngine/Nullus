#include "UI/Rendering/UiDrawDataSnapshot.h"

#include <bit>
#include <cstdint>
#include <chrono>
#include <cstring>
#include <string>

#include "Debug/Logger.h"
#include "Profiling/Profiler.h"

// The vendored implementation supplies an internal-linkage bulk hash without
// adding a runtime library dependency. UI signatures are process-local cache keys.
#define XXH_INLINE_ALL
#include "zstd/lib/common/xxhash.h"

namespace NLS::UI
{
    namespace
    {
        constexpr uint64_t kUiTextureIdSceneMarkerMask = 0xffff000000000000ull;
        constexpr uint64_t kUiTextureIdSceneMarker = 0x4e55000000000000ull;
        constexpr uint64_t kInvalidUiTextureIdSceneMarker = 0x4e5f000000000000ull;
        constexpr uint64_t kUiTextureIdValueMask = 0xffffffffull;
        constexpr uint64_t kUiTextureIdGenerationMask = 0xffffull;
        constexpr uint64_t kUiContentHashOffsetBasis = 14695981039346656037ull;
        constexpr uint64_t kUiContentHashPrime = 1099511628211ull;

        class UiContentSignatureBuilder
        {
        public:
            void AddUint64(const uint64_t value)
            {
                for (uint32_t byteIndex = 0u; byteIndex < sizeof(value); ++byteIndex)
                {
                    m_hash ^= (value >> (byteIndex * 8u)) & 0xffu;
                    m_hash *= kUiContentHashPrime;
                }
            }

            void AddUint32(const uint32_t value)
            {
                AddUint64(value);
            }

            void AddFloat(const float value)
            {
                uint32_t bits = 0u;
                std::memcpy(&bits, &value, sizeof(bits));
                AddUint32(bits);
            }

            void AddBool(const bool value)
            {
                AddUint32(value ? 1u : 0u);
            }

            // Bulk members such as the vertex and index arrays are hashed as raw
            // packed bytes instead of one value at a time, which removes a memcpy
            // and an eight-iteration loop per float.
            void AddBytes(const void* data, const size_t size)
            {
                if (data == nullptr || size == 0u)
                    return;

                AddUint64(XXH64(data, size, 0u));
            }

            [[nodiscard]] uint64_t Finish() const
            {
                return m_hash != 0u ? m_hash : 1u;
            }

        private:
            uint64_t m_hash = kUiContentHashOffsetBasis;
        };

    }

    uint64_t PackUiTextureId(const UiTextureId id)
    {
        if (id.IsFontAtlas())
            return 0u;
        if (id.generation == 0u ||
            id.value == 0u ||
            id.value > kUiTextureIdValueMask ||
            id.generation > kUiTextureIdGenerationMask)
        {
            return kInvalidUiTextureIdSceneMarker;
        }

        return kUiTextureIdSceneMarker |
            (static_cast<uint64_t>(id.generation) << 32u) |
            (id.value & kUiTextureIdValueMask);
    }

    std::optional<UiTextureId> UnpackUiTextureId(const uint64_t encodedTextureId)
    {
        if (encodedTextureId == 0u)
            return UiTextureId {};
        if ((encodedTextureId & kUiTextureIdSceneMarkerMask) != kUiTextureIdSceneMarker)
            return std::nullopt;

        const auto value = encodedTextureId & kUiTextureIdValueMask;
        const auto generation = static_cast<uint32_t>(
            (encodedTextureId >> 32u) & kUiTextureIdGenerationMask);
        if (value == 0u || generation == 0u)
            return std::nullopt;

        return UiTextureId { value, generation };
    }

    uint64_t ComputeUiDrawDataContentSignature(const UiDrawDataSnapshot& snapshot)
    {
        NLS_PROFILE_NAMED_SCOPE("UIOverlay::ComputeContentSignature");
        UiContentSignatureBuilder signature;
        signature.AddFloat(snapshot.displayPos[0]);
        signature.AddFloat(snapshot.displayPos[1]);
        signature.AddFloat(snapshot.displaySize[0]);
        signature.AddFloat(snapshot.displaySize[1]);
        signature.AddFloat(snapshot.framebufferScale[0]);
        signature.AddFloat(snapshot.framebufferScale[1]);
        signature.AddUint32(snapshot.totalVertexCount);
        signature.AddUint32(snapshot.totalIndexCount);
        signature.AddUint32(snapshot.drawListCount);
        signature.AddBool(snapshot.hasVisibleDraws);
        signature.AddBool(snapshot.containsUnsupportedUserCallback);
        signature.AddBool(snapshot.containsUnsupportedTextureId);
        signature.AddBool(snapshot.containsDeferredText);
        signature.AddUint64(snapshot.drawLists.size());

        for (const auto& drawList : snapshot.drawLists)
        {
            signature.AddUint64(drawList.vertices.size());
            static_assert(sizeof(UiDrawVertex) == 9u * sizeof(float));
            signature.AddBytes(drawList.vertices.data(), drawList.vertices.size() * sizeof(UiDrawVertex));

            signature.AddUint64(drawList.indices.size());
            signature.AddBytes(drawList.indices.data(), drawList.indices.size() * sizeof(uint32_t));
            for (const auto& command : drawList.commands)
            {
                const auto& effect = command.effect;
                const uint32_t fields[] = {
                    command.elementCount,
                    command.indexOffset,
                    command.vertexOffset,
                    command.clipTextureIndex,
                    static_cast<uint32_t>(command.textureId.value),
                    static_cast<uint32_t>(command.textureId.value >> 32u),
                    command.textureId.generation,
                    static_cast<uint32_t>(command.callbackKind),
                    static_cast<uint32_t>(command.hasUnsupportedTextureId),
                    static_cast<uint32_t>(command.usesFontAtlas),
                    command.maskStackIndex,
                    command.stencilWriteRef,
                    static_cast<uint32_t>(command.stencilClear),
                    static_cast<uint32_t>(effect.type),
                };
                signature.AddBytes(fields, sizeof(fields));
                signature.AddBytes(command.clipRect, sizeof(command.clipRect));
                if (effect.type != UIRenderEffectType::None)
                {
                    signature.AddFloat(effect.radius);
                    signature.AddFloat(effect.offsetX);
                    signature.AddFloat(effect.offsetY);
                    signature.AddBytes(effect.color, sizeof(effect.color));
                }
            }
        }

        signature.AddUint64(snapshot.textRuns.size());
        for (const auto& textRun : snapshot.textRuns)
        {
            signature.AddUint64(textRun.text.size());
            signature.AddBytes(textRun.text.data(), textRun.text.size());
            signature.AddFloat(textRun.x);
            signature.AddFloat(textRun.y);
            signature.AddFloat(textRun.width);
            signature.AddFloat(textRun.height);
            signature.AddFloat(textRun.fontSize);
            for (const auto color : textRun.color)
                signature.AddFloat(color);
            signature.AddUint32(textRun.clipIndex);
            signature.AddUint64(textRun.fontAssetId);
            signature.AddUint64(textRun.sortKey);
            signature.AddUint32(textRun.fontPixelSize);
            signature.AddUint32(textRun.maskStackIndex);
        }

        signature.AddUint64(snapshot.maskLayers.size());
        for (const auto& layer : snapshot.maskLayers)
        {
            signature.AddUint32(static_cast<uint32_t>(layer.kind));
            signature.AddFloat(layer.rect.left);
            signature.AddFloat(layer.rect.top);
            signature.AddFloat(layer.rect.right);
            signature.AddFloat(layer.rect.bottom);
            signature.AddFloat(layer.cornerRadii.x);
            signature.AddFloat(layer.cornerRadii.y);
            signature.AddFloat(layer.cornerRadii.z);
            signature.AddFloat(layer.cornerRadii.w);
            signature.AddFloat(layer.softness);
            signature.AddBool(layer.inverted);
            signature.AddUint32(layer.stencilDepth);
            signature.AddUint64(layer.textureId);
            signature.AddUint32(layer.textureGeneration);
        }
        signature.AddUint64(snapshot.maskStacks.size());
        for (const auto& stack : snapshot.maskStacks)
        {
            signature.AddUint64(stack.layerIndices.size());
            for (const auto layerIndex : stack.layerIndices)
                signature.AddUint32(layerIndex);
        }

        return signature.Finish();
    }

    uint64_t ResolveUiDrawDataContentSignature(const UiDrawDataSnapshot& snapshot)
    {
        return snapshot.contentSignature != 0u
            ? snapshot.contentSignature
            : ComputeUiDrawDataContentSignature(snapshot);
    }

}
