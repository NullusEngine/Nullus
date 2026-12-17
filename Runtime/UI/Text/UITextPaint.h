#pragma once

#include "UI/Layout/UICommon.h"
#include "UI/UIDef.h"

#include <span>
#include <string>
#include <string_view>

namespace NLS::UI
{
    class UIElement;
    class UiPaintContext;

    struct UITextSpan
    {
        std::string text;
        NLS::Maths::Color color {1.0f, 1.0f, 1.0f, 1.0f};
        friend bool operator==(const UITextSpan&, const UITextSpan&) = default;
    };

    NLS_UI_API void PaintTextRun(UiPaintContext& context, const UIElement& element,
        std::string_view text, std::span<const UITextSpan> spans = {});
}
