#pragma once

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <Base/Guid.h>
#include <Reflection/Macros.h>

#include "EngineDef.h"

#if !defined(__REFLECTION_PARSER__) && !defined(NLS_INPUT_NO_REFLECTION)
#include "Serialize/SerializedEditorTypes.generated.h"
#endif

namespace NLS::Engine
{
CLASS(NLS_ENGINE_API ManagedReference final)
{
public:
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    std::string typeName;
    std::string json;

    [[nodiscard]] bool IsNull() const { return typeName.empty(); }
    friend bool operator==(const ManagedReference&, const ManagedReference&) = default;
};

CLASS(NLS_ENGINE_API RenderingLayerMask final)
{
public:
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    constexpr RenderingLayerMask() = default;
    constexpr explicit RenderingLayerMask(uint32_t bits) : value(bits) {}

    uint32_t value = 1u;

    friend constexpr bool operator==(RenderingLayerMask, RenderingLayerMask) = default;
};

CLASS(NLS_ENGINE_API EntityId final)
{
public:
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    constexpr EntityId() = default;
    constexpr explicit EntityId(uint64_t rawValue) : rawData(rawValue) {}

    uint64_t rawData = 0u;

    [[nodiscard]] std::string ToString() const
    {
        const auto index = static_cast<int32_t>(static_cast<uint32_t>(rawData));
        const auto version = static_cast<int32_t>(static_cast<uint32_t>(rawData >> 32u));
        return std::to_string(index) + ":" + std::to_string(version);
    }

    [[nodiscard]] static std::optional<EntityId> TryParse(const std::string_view text)
    {
        uint64_t raw = 0u;
        const auto rawResult = std::from_chars(text.data(), text.data() + text.size(), raw);
        if (rawResult.ec == std::errc{} && rawResult.ptr == text.data() + text.size())
            return EntityId(raw);

        const auto separator = text.find(':');
        if (separator == std::string_view::npos || separator == 0u || separator + 1u == text.size())
            return std::nullopt;
        int32_t index = 0;
        int32_t version = 0;
        const auto indexResult = std::from_chars(text.data(), text.data() + separator, index);
        const auto versionResult = std::from_chars(text.data() + separator + 1u,
            text.data() + text.size(), version);
        if (indexResult.ec != std::errc{} || indexResult.ptr != text.data() + separator ||
            versionResult.ec != std::errc{} || versionResult.ptr != text.data() + text.size())
        {
            return std::nullopt;
        }
        raw = static_cast<uint64_t>(static_cast<uint32_t>(index)) |
            (static_cast<uint64_t>(static_cast<uint32_t>(version)) << 32u);
        return EntityId(raw);
    }

    friend constexpr bool operator==(EntityId, EntityId) = default;
};

CLASS(NLS_ENGINE_API LoadableObjectId final)
{
public:
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    NLS::Guid guid;
    int64_t localIdentifierInFile = 0;
    int32_t fileIdentifierType = 0;
    uint8_t contentFileSourceType = 0u;
    std::array<uint8_t, 3> reserved{};

    [[nodiscard]] bool IsValid() const
    {
        return (guid.IsValid() && localIdentifierInFile != 0) || contentFileSourceType != 0u;
    }

    [[nodiscard]] std::string ToString() const
    {
        return guid.ToString() + "|" + std::to_string(localIdentifierInFile) + "|" +
            std::to_string(fileIdentifierType) + "|" + std::to_string(contentFileSourceType);
    }

    [[nodiscard]] static std::optional<LoadableObjectId> TryParse(const std::string_view text)
    {
        std::array<std::string_view, 4> parts{};
        size_t begin = 0u;
        for (size_t part = 0u; part < parts.size(); ++part)
        {
            const auto separator = text.find('|', begin);
            if (part + 1u == parts.size())
            {
                if (separator != std::string_view::npos)
                    return std::nullopt;
                parts[part] = text.substr(begin);
            }
            else
            {
                if (separator == std::string_view::npos)
                    return std::nullopt;
                parts[part] = text.substr(begin, separator - begin);
                begin = separator + 1u;
            }
        }

        const auto parsedGuid = NLS::Guid::TryParse(parts[0]);
        int64_t localId = 0;
        int32_t identifierType = 0;
        uint32_t contentSource = 0u;
        const auto localResult = std::from_chars(parts[1].data(), parts[1].data() + parts[1].size(), localId);
        const auto typeResult = std::from_chars(parts[2].data(), parts[2].data() + parts[2].size(), identifierType);
        const auto sourceResult = std::from_chars(parts[3].data(), parts[3].data() + parts[3].size(), contentSource);
        if (!parsedGuid || localResult.ec != std::errc{} || localResult.ptr != parts[1].data() + parts[1].size() ||
            typeResult.ec != std::errc{} || typeResult.ptr != parts[2].data() + parts[2].size() ||
            sourceResult.ec != std::errc{} || sourceResult.ptr != parts[3].data() + parts[3].size() ||
            contentSource > UINT8_MAX)
        {
            return std::nullopt;
        }

        LoadableObjectId result;
        result.guid = *parsedGuid;
        result.localIdentifierInFile = localId;
        result.fileIdentifierType = identifierType;
        result.contentFileSourceType = static_cast<uint8_t>(contentSource);
        return result;
    }

    friend bool operator==(const LoadableObjectId& left, const LoadableObjectId& right)
    {
        if (left.contentFileSourceType != right.contentFileSourceType)
            return false;
        if (left.contentFileSourceType != 0u)
            return left.guid == right.guid && left.localIdentifierInFile == right.localIdentifierInFile;
        return left.guid == right.guid && left.fileIdentifierType == right.fileIdentifierType &&
            left.localIdentifierInFile == right.localIdentifierInFile;
    }
};

CLASS(NLS_ENGINE_API LoadableSceneId final)
{
public:
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    NLS::Guid sceneGuid;
    int32_t flags = 0;

    [[nodiscard]] bool IsValid() const { return sceneGuid.IsValid(); }
    [[nodiscard]] std::string ToString() const { return sceneGuid.ToString(); }

    [[nodiscard]] static std::optional<LoadableSceneId> TryParse(const std::string_view text)
    {
        const auto parsed = NLS::Guid::TryParse(text);
        if (!parsed)
            return std::nullopt;
        LoadableSceneId result;
        result.sceneGuid = *parsed;
        return result;
    }

    friend bool operator==(const LoadableSceneId&, const LoadableSceneId&) = default;
};
} // namespace NLS::Engine
