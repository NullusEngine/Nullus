#pragma once

#include "UI/UIDef.h"
#include "UI/Documents/VisualTreeAsset.h"

#include <string>

namespace NLS::UI
{
    // Writes the typed visual tree back to neutral NXML. This is the editor/import
    // boundary writer; runtime loading does not require it.
    class NLS_UI_API NxmlWriter final
    {
    public:
        [[nodiscard]] static std::string Write(const VisualTreeAsset& asset, int indent = 2,
            bool xmlDeclaration = true);
    };
}
