#pragma once

#include <algorithm>
#include <string>
#include <utility>

#include "Core/Assets/AssetId.h"
#include "UI/UIDef.h"
#include "Reflection/Macros.h"
#if !defined(__REFLECTION_PARSER__)
#include "Documents/UIDocumentReference.generated.h"
#endif

namespace NLS::UI
{
// Stable authoring reference to a UI document asset. The AssetId is the
// primary identity; resourcePath is retained for display and recovery while
// the asset database is rebuilding. It never owns a loaded document instance.
CLASS(NLS_UI_API UIDocumentReference)
{
public:
    GENERATED_BODY()
    UIDocumentReference() = default;

    UIDocumentReference(NLS::Core::AssetId assetId, std::string resourcePath)
        : assetId(assetId.IsValid() ? assetId.ToString() : std::string {})
        , resourcePath(NormalizePath(std::move(resourcePath)))
    {
    }

    [[nodiscard]] NLS::Core::AssetId GetAssetId() const
    { const auto parsed = Guid::TryParse(assetId); return parsed ? NLS::Core::AssetId(*parsed) : NLS::Core::AssetId {}; }
    [[nodiscard]] const std::string& GetResourcePath() const { return resourcePath; }
    [[nodiscard]] bool IsNull() const { return assetId.empty() && resourcePath.empty(); }

    void SetAssetId(NLS::Core::AssetId value) { assetId = value.IsValid() ? value.ToString() : std::string {}; }
    void SetResourcePath(std::string value) { resourcePath = NormalizePath(std::move(value)); }
    void Reset()
    {
        assetId.clear();
        resourcePath.clear();
    }

    // Reflection serializes the stable identifier as text so this value type
    // stays independent from AssetId's private representation.
    [[nodiscard]] std::string GetAssetIdString() const
    {
        return assetId;
    }

    void SetAssetIdString(std::string value)
    {
        const auto parsed = Guid::TryParse(value);
        assetId = parsed && parsed->IsValid() ? parsed->ToString() : std::string {};
    }

    friend bool operator==(const UIDocumentReference&, const UIDocumentReference&) = default;

private:
    static std::string NormalizePath(std::string value)
    {
        std::replace(value.begin(), value.end(), '\\', '/');
        return value;
    }

    PROPERTY(Getter(GetAssetIdString), Setter(SetAssetIdString)) std::string assetId;
    PROPERTY(Getter(GetResourcePath), Setter(SetResourcePath)) std::string resourcePath;
};
} // namespace NLS::UI
