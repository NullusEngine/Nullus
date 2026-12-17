#include "IMGUI/StyleCatalog.h"

namespace NLS::IMGUI
{
void StyleCatalog::Register(std::string name, const GUIStyle style)
{
    if (name.empty())
        return;
    m_styles[std::move(name)] = style;
}

bool StyleCatalog::Remove(const std::string_view name)
{
    return m_styles.erase(std::string(name)) != 0u;
}

void StyleCatalog::Clear()
{
    m_styles.clear();
}

const GUIStyle* StyleCatalog::Find(const std::string_view name) const
{
    const auto found = m_styles.find(std::string(name));
    return found == m_styles.end() ? nullptr : &found->second;
}

GUIStyle StyleCatalog::GetOrDefault(const std::string_view name) const
{
    const auto found = m_styles.find(std::string(name));
    return found == m_styles.end() ? GUIStyle{} : found->second;
}

StyleCatalog& StyleCatalog::Default()
{
    static StyleCatalog catalog;
    return catalog;
}
}
