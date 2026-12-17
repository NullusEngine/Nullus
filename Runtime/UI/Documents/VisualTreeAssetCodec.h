#pragma once

#include "UI/UIDef.h"
#include "UI/Documents/VisualTreeAsset.h"

#include <optional>
#include <string>
#include <string_view>

namespace NLS::UI
{
    // Native artifact codec for the typed tree. The runtime never parses NXML:
    // the importer writes this payload, and loading reconstructs the typed
    // VisualTreeAsset directly.
    class NLS_UI_API VisualTreeAssetCodec final
    {
    public:
        [[nodiscard]] static std::string Encode(const VisualTreeAsset& asset);
        [[nodiscard]] static std::optional<VisualTreeAsset> Decode(std::string_view payload);
    };
}
