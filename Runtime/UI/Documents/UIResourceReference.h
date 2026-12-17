#pragma once

#include <string>
#include <utility>

#include "Core/Assets/AssetId.h"
#include "UI/UIDef.h"
#include "Reflection/Macros.h"
#if !defined(__REFLECTION_PARSER__)
#include "Documents/UIResourceReference.generated.h"
#endif

namespace NLS::UI
{
    // Authoring reference to a project texture/font asset. The AssetId is the
    // durable identity; subAssetKey selects an imported sub-resource; the path
    // is retained for display and recovery only and is never used for identity.
    //
    // The runtime-resolved texture id / font id stay transient and are filled by
    // IUIDocumentResourceResolver; they are not authored in new documents.
    CLASS(NLS_UI_API UITextureReference)
    {
    public:
        GENERATED_BODY()
        UITextureReference() = default;
        UITextureReference(
            NLS::Core::AssetId assetId,
            std::string subAssetKey,
            std::string resourcePath)
            : assetId(assetId.IsValid() ? assetId.ToString() : std::string {})
            , subAssetKey(std::move(subAssetKey))
            , resourcePath(NormalizePath(std::move(resourcePath)))
        {
        }

        [[nodiscard]] NLS::Core::AssetId GetAssetId() const
        { const auto parsed = Guid::TryParse(assetId); return parsed ? NLS::Core::AssetId(*parsed) : NLS::Core::AssetId {}; }
        [[nodiscard]] const std::string& GetSubAssetKey() const { return subAssetKey; }
        [[nodiscard]] const std::string& GetResourcePath() const { return resourcePath; }
        [[nodiscard]] bool IsNull() const
        {
            return assetId.empty() && subAssetKey.empty() && resourcePath.empty();
        }

        [[nodiscard]] std::string GetAssetIdString() const
        {
            return assetId;
        }
        void SetAssetIdString(std::string value)
        {
            const auto parsed = Guid::TryParse(value);
            assetId = parsed && parsed->IsValid() ? parsed->ToString() : std::string {};
        }
        void SetAssetId(NLS::Core::AssetId value) { assetId = value.IsValid() ? value.ToString() : std::string {}; }
        void SetSubAssetKey(std::string value) { subAssetKey = std::move(value); }
        void SetResourcePath(std::string value)
        {
            resourcePath = NormalizePath(std::move(value));
        }
        void Reset()
        {
            assetId.clear();
            subAssetKey.clear();
            resourcePath.clear();
        }

        friend bool operator==(const UITextureReference&, const UITextureReference&) = default;

    private:
        static std::string NormalizePath(std::string value)
        {
            for (auto& character : value)
            {
                if (character == '\\')
                    character = '/';
            }
            return value;
        }

        PROPERTY(Getter(GetAssetIdString), Setter(SetAssetIdString)) std::string assetId;
        PROPERTY(Getter(GetSubAssetKey), Setter(SetSubAssetKey)) std::string subAssetKey;
        PROPERTY(Getter(GetResourcePath), Setter(SetResourcePath)) std::string resourcePath;
    };

    CLASS(NLS_UI_API UIFontReference)
    {
    public:
        GENERATED_BODY()
        UIFontReference() = default;
        UIFontReference(
            NLS::Core::AssetId assetId,
            std::string subAssetKey,
            std::string resourcePath)
            : assetId(assetId.IsValid() ? assetId.ToString() : std::string {})
            , subAssetKey(std::move(subAssetKey))
            , resourcePath(NormalizePath(std::move(resourcePath)))
        {
        }

        [[nodiscard]] NLS::Core::AssetId GetAssetId() const
        { const auto parsed = Guid::TryParse(assetId); return parsed ? NLS::Core::AssetId(*parsed) : NLS::Core::AssetId {}; }
        [[nodiscard]] const std::string& GetSubAssetKey() const { return subAssetKey; }
        [[nodiscard]] const std::string& GetResourcePath() const { return resourcePath; }
        [[nodiscard]] bool IsNull() const
        {
            return assetId.empty() && subAssetKey.empty() && resourcePath.empty();
        }

        [[nodiscard]] std::string GetAssetIdString() const
        {
            return assetId;
        }
        void SetAssetIdString(std::string value)
        {
            const auto parsed = Guid::TryParse(value);
            assetId = parsed && parsed->IsValid() ? parsed->ToString() : std::string {};
        }
        void SetAssetId(NLS::Core::AssetId value) { assetId = value.IsValid() ? value.ToString() : std::string {}; }
        void SetSubAssetKey(std::string value) { subAssetKey = std::move(value); }
        void SetResourcePath(std::string value)
        {
            resourcePath = NormalizePath(std::move(value));
        }
        void Reset()
        {
            assetId.clear();
            subAssetKey.clear();
            resourcePath.clear();
        }

        friend bool operator==(const UIFontReference&, const UIFontReference&) = default;

    private:
        static std::string NormalizePath(std::string value)
        {
            for (auto& character : value)
            {
                if (character == '\\')
                    character = '/';
            }
            return value;
        }

        PROPERTY(Getter(GetAssetIdString), Setter(SetAssetIdString)) std::string assetId;
        PROPERTY(Getter(GetSubAssetKey), Setter(SetSubAssetKey)) std::string subAssetKey;
        PROPERTY(Getter(GetResourcePath), Setter(SetResourcePath)) std::string resourcePath;
    };
}
