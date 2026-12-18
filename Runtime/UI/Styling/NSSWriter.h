#pragma once

#include "UI/UIDef.h"
#include "UI/Styling/UIStyleSheet.h"

#include <string>

namespace NLS::UI
{
    // Serializes a parsed stylesheet back to canonical NSS. The runtime
    // canonicalizer uses this instead of echoing authored text, so imported
    // artifacts and source files share one rule representation.
    class NLS_UI_API NSSWriter final
    {
    public:
        [[nodiscard]] static std::string Write(const UIStyleSheet& sheet);

        /**
         * @brief Serializes a shadow for NSS or NXML.
         * @param shadow Resolved shadow in logical units.
         * @return Canonical value for the box-shadow property.
         */
        [[nodiscard]] static std::string WriteBoxShadow(const UIBoxShadow& shadow);
    };
}
