#pragma once

#include "UI/UIDef.h"


#include <Math/Color.h>
#include <Math/Rect.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>

namespace NLS::UI { class UIDrawSnapshot; }

namespace NLS::IMGUI
{
    struct GUIContent;
    struct GUIStyle;

    using GUIStyleDrawHook = std::function<bool(const GUIStyle&, const NLS::Maths::Rect&, const GUIContent&,
        bool isHover, bool isActive, bool on, bool hasKeyboardFocus, NLS::UI::UIDrawSnapshot& snapshot)>;
    enum class TextAnchor : uint8_t
    {
        UpperLeft,
        UpperCenter,
        UpperRight,
        MiddleLeft,
        MiddleCenter,
        MiddleRight,
        LowerLeft,
        LowerCenter,
        LowerRight
    };

    // One of the eight visual states a GUIStyle carries. `on` states are the toggled/selected variants.
    struct GUIStyleState
    {
        NLS::Maths::Color background{ 0.0f, 0.0f, 0.0f, 0.0f };
        NLS::Maths::Color textColor{ 1.0f, 1.0f, 1.0f, 1.0f };
        // The texture the state draws as a nine-slice background. Zero falls back to a flat colour quad, matching a
        // GUIStyleState with no background texture.
        uint64_t backgroundTexture = 0u;
        uint32_t backgroundGeneration = 0u;
    };

    // The subset of GUIStyle the IMGUI controls need first. Border/padding/margin are four floats in the same
    // order as : left, right, top, bottom.
    struct GUIStyle
    {
        GUIStyleState normal{};
        GUIStyleState hover{};
        GUIStyleState active{};
        GUIStyleState focused{};
        GUIStyleState onNormal{};
        GUIStyleState onHover{};
        GUIStyleState onActive{};
        GUIStyleState onFocused{};

        float border[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
        float padding[4]{ 4.0f, 4.0f, 2.0f, 2.0f };
        float margin[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
        float overflow[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
        // Corner radii order: top-left, top-right, bottom-right, bottom-left. Zero keeps the rect path.
        float cornerRadiuses[4]{ 0.0f, 0.0f, 0.0f, 0.0f };

        TextAnchor alignment = TextAnchor::MiddleCenter;
        bool wordWrap = false;
        bool richText = false;
        uint16_t fontSize = 16u;

        // state priority: on variants first, then focused, active, hover, normal. The function lives in the
        // struct so a control can ask the same question without a separate helper name.
        [[nodiscard]] const GUIStyleState& GetState(bool isHover, bool isActive, bool on, bool hasKeyboardFocus) const
        {
            if (on)
            {
                if (hasKeyboardFocus)
                    return onFocused;
                if (isActive)
                    return onActive;
                if (isHover)
                    return onHover;
                return onNormal;
            }
            if (hasKeyboardFocus)
                return focused;
            if (isActive)
                return active;
            if (isHover)
                return hover;
            return normal;
        }

        [[nodiscard]] NLS::Maths::Rect ContentRect(const NLS::Maths::Rect& rect) const
        {
            return {
                rect.x + padding[0],
                rect.y + padding[2],
                (std::max)(0.0f, rect.width - padding[0] - padding[1]),
                (std::max)(0.0f, rect.height - padding[2] - padding[3]) };
        }

        // Optional host hook that can replace the built-in state drawing. Returning true means the hook drew the state.
        // The storage lives in the module so a host and the drawing module share one callback.
    };

    // Text plus an optional icon resource id. A resource id of zero means no image
    // image is null.
    struct GUIContent
    {
        std::string text{};
        uint64_t image = 0u;
        std::string tooltip{};
    };
}
