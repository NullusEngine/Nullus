// DISCARDED: this file is being replaced, not patched.
//
// It is written in terms of ImGui widgets, which are being removed in favour of NLS::UI::Core.
// Converting it in place would leave a panel that is half of each system, which is the intermediate
// state this migration exists to avoid. The replacement is built on Core element trees from the start.

#pragma once

#include <cstdint>
#include <memory>
#include <string>


// IconButtonSpec names the core drawing data ResolveForCore returns. The core header
// depends only on core headers, so this does not pull the editor back into the core.
#include "UI/Controls/PanelTreeBuilders.h"
// MakeIconElement returns a core element, so the header needs its definition.
#include "UI/Core/UIElement.h"

#include "Icons/EditorIconCatalog.h"
#include "Icons/EditorTheme.h"
#include "Icons/IconService.h"

namespace NLS::Editor
{
    struct IconMetrics
    {
        float uiScale = 1.0f;          // Layout scale in logical points.
        float framebufferScale = 1.0f; // Physical pixels per UI unit (ImGui IO).
    };

    // Reads the live UI metrics. Editor code must not multiply GetScale() into
    // icon sizes itself; IconPainter owns the logical-to-raster conversion.
    IconMetrics CurrentIconMetrics();

    // tokenPixels * uiScale * framebufferScale. The product is the physical
    // raster target used for tier selection.
    std::uint32_t ComputeIconTargetPixels(float p_logicalPixels, const IconMetrics& p_metrics);

    struct IconButtonOptions
    {
        const char* tooltip = nullptr;
        bool selected = false;
        bool enabled = true;
        bool danger = false;
    };

    /**
    * The only supported editor entry point for drawing icons. Widget ids are
    * supplied by the caller and must never be derived from the icon id.
    */
    class IconPainter
    {
    public:
        explicit IconPainter(IconService& p_service);

        // Refreshes metrics and retires stale GPU resources once per frame.
        // The icon as a core element, or null when it could not be resolved.
        //
        // This is the core-native counterpart of the Draw overloads above: a host that draws
        // through the core appends the returned element and never touches an ImDrawList. The
        // element is an Image of the icon's atlas cell, so it composes with layout like any
        // other element rather than being painted at a position the caller computed.
        //
        // `identity` names the element, because a caller placing many icons in one tree needs to
        // tell them apart when a click comes back.
        [[nodiscard]] std::unique_ptr<::NLS::UI::UIElement> MakeIconElement(
            const std::string& identity,
            IconId p_icon,
            const ::NLS::Maths::Vector2& size,
            IconState p_state);

        [[nodiscard]] NLS::UI::IconButtonSpec ResolveForCore(
            const IconId p_icon,
            const IconToken p_token,
            const IconState p_state,
            const bool p_danger = false);

        IconService& GetService() { return m_service; }
        const IconMetrics& GetMetrics() const { return m_metrics; }

    private:
        IconMetrics m_metrics;
        IconService& m_service;
        int m_metricsFrame = -1;
    };
}
