#pragma once

#include "Icons/EditorIconCatalog.h"
#include "Icons/EditorTheme.h"
#include "UI/Panels/Panel.h"

#include <string>

namespace NLS::Editor
{
class IconService;

// The editor host owns the arranged surface and its input routers. The browser owns the query,
// selection and scroll position, which survive layout changes and catalogue reloads.
class IconBrowser final : public UI::Panel
{
public:
    IconBrowser(const std::string& title, bool opened, const IconRegistry& registry, IconService& icons);
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;
    /// @brief Tracks the current icon catalog, resources, filter, and viewport.
    void PrepareContent() override;
    /// @brief Refreshes live lookup counters without resolving the icons again.
    /// @param root Current icon browser.
    /// @param width Available width in points.
    /// @param height Available height in points.
    void UpdateContent(UI::UIElement& root, float width, float height) override;
    void SetRasterScale(float pixelsPerPoint);

private:
    bool MatchesFilter(const IconDefinition& definition, std::string_view lowerQuery, uint32_t pixels) const;

    const IconRegistry& m_registry;
    IconService& m_icons;
    std::string m_query;
    std::string m_selectedId;
    IconToken m_token = IconToken::Small;
    IconState m_state = IconState::Normal;
    unsigned m_usageFilter = 0;
    bool m_missingOnly = false;
    float m_scrollY = 0.0f;
    float m_rasterScale = 1.0f;
    float m_scrollLimit = 0.0f;
    float m_rowHeight = 0.0f;
};
}
