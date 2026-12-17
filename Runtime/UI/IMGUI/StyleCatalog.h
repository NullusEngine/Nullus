#pragma once

#include "UI/UIDef.h"
#include "IMGUI/GUIStyle.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>

namespace NLS::IMGUI
{
    // Named style table used by the editor and IMGUI controls. A catalog is a value holder: the host decides when to
    // install it and which default skin backs it.
    class NLS_UI_API StyleCatalog final
    {
    public:
        void Register(std::string name, GUIStyle style);
        bool Remove(std::string_view name);
        void Clear();

        [[nodiscard]] const GUIStyle* Find(std::string_view name) const;
        [[nodiscard]] GUIStyle GetOrDefault(std::string_view name) const;
        [[nodiscard]] std::size_t GetCount() const { return m_styles.size(); }

        [[nodiscard]] static StyleCatalog& Default();

    private:
        std::unordered_map<std::string, GUIStyle> m_styles;
    };
}
