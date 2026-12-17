#pragma once

#include "UI/UIDef.h"
#include "UI/Layout/UICommon.h"

#include <string_view>

namespace NLS::UI
{
    // Shared NXML attribute semantics. Importer and native codec must apply the
    // same layout/style rules or a typed artifact would load differently from
    // the NXML it was imported from.
    [[nodiscard]] NLS_UI_API bool ApplyNxmlLayoutAttribute(
        UILayoutParams& layout, std::string_view name, std::string_view value);
    [[nodiscard]] NLS_UI_API bool ApplyNxmlStyleAttribute(
        UIStyle& style, std::string_view name, std::string_view value);
}
