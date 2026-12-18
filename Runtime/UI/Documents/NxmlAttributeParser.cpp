#include "UI/Documents/NxmlAttributeParser.h"
#include "UI/Styling/NSSParser.h"

#include <charconv>
#include <cctype>
#include <cmath>
#include <iterator>

namespace NLS::UI
{
namespace
{
    std::string Normalized(std::string_view name)
    {
        std::string result;
        for (const char character : name)
            if (character != '-' && character != '_')
                result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
        return result;
    }

    bool Float(std::string_view text, float& value)
    {
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        return result.ec == std::errc() && result.ptr == text.data() + text.size() && std::isfinite(value);
    }

    bool Boolean(std::string_view text, bool& value)
    {
        if (text == "true" || text == "1") { value = true; return true; }
        if (text == "false" || text == "0") { value = false; return true; }
        return false;
    }

    bool Vector(std::string_view text, NLS::Maths::Vector2& value)
    {
        const auto comma = text.find(',');
        if (comma == std::string_view::npos)
            return false;
        return Float(text.substr(0u, comma), value.x) && Float(text.substr(comma + 1u), value.y);
    }

    bool Color(std::string_view text, NLS::Maths::Color& color)
    {
        if (text.empty())
            return false;
        if (text.front() != '#')
        {
            float* channels[] = {&color.r, &color.g, &color.b, &color.a};
            for (size_t index = 0; index < std::size(channels); ++index)
            {
                const auto comma = text.find(',');
                const bool last = index + 1u == std::size(channels);
                if (last != (comma == std::string_view::npos) || !Float(text.substr(0, comma), *channels[index]))
                    return false;
                if (!last)
                    text.remove_prefix(comma + 1u);
            }
            return true;
        }
        const auto bytes = text.substr(1u);
        if (bytes.size() != 6u && bytes.size() != 8u)
            return false;
        auto channel = [&](size_t index, float& value)
        {
            const auto part = bytes.substr(index, 2u);
            uint32_t byte = 0u;
            const auto result = std::from_chars(part.data(), part.data() + part.size(), byte, 16);
            if (result.ec != std::errc() || result.ptr != part.data() + part.size())
                return false;
            value = static_cast<float>(byte) / 255.0f;
            return true;
        };
        if (!channel(0u, color.r) || !channel(2u, color.g) || !channel(4u, color.b))
            return false;
        color.a = 1.0f;
        if (bytes.size() == 8u && !channel(6u, color.a))
            return false;
        return true;
    }
}

bool ApplyNxmlLayoutAttribute(UILayoutParams& layout, const std::string_view name, const std::string_view value)
{
    const auto key = Normalized(name);
    const std::string text(value);
    if (key == "mode") { layout.mode = LayoutModeFromString(text); return true; }
    if (key == "direction")
    {
        layout.direction = text == "Horizontal" ? UIStackDirection::Horizontal : UIStackDirection::Vertical;
        return true;
    }
    if (key == "align")
    {
        constexpr std::string_view alignment[] = {"Start", "Center", "End", "Stretch"};
        for (size_t index = 0; index < std::size(alignment); ++index)
            if (alignment[index] == value)
            {
                layout.align = static_cast<UIAlign>(index);
                return true;
            }
        return false;
    }
    if (key == "size") return Vector(text, layout.size);
    if (key == "offsetmin") return Vector(text, layout.offsetMin);
    if (key == "offsetmax") return Vector(text, layout.offsetMax);
    if (key == "margin") return Vector(text, layout.margin);
    if (key == "padding") return Vector(text, layout.padding);
    if (key == "anchormin") return Vector(text, layout.anchorMin);
    if (key == "anchormax") return Vector(text, layout.anchorMax);
    if (key == "pivot") return Vector(text, layout.pivot);
    if (key == "minsize") return Vector(text, layout.minSize);
    if (key == "maxsize") return Vector(text, layout.maxSize);
    if (key == "clipchildren") { bool value{}; if (!Boolean(text, value)) return false; layout.clipChildren = value; return true; }
    if (key == "spacing") return Float(text, layout.spacing);
    if (key == "flexgrow") return Float(text, layout.flexGrow);
    if (key == "flexshrink") return Float(text, layout.flexShrink);
    if (key == "aspectratio") return Float(text, layout.aspectRatio);
    if (key == "gridcolumns")
    {
        uint32_t parsed = 0u;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed);
        if (result.ec != std::errc() || result.ptr != text.data() + text.size())
            return false;
        layout.gridColumns = parsed;
        return true;
    }
    return false;
}

bool ApplyNxmlStyleAttribute(UIStyle& style, const std::string_view name, const std::string_view value)
{
    const auto key = Normalized(name);
    const std::string text(value);
    if (key == "backgroundcolor") return Color(text, style.backgroundColor);
    if (key == "color")
    {
        if (!Color(text, style.color))
            return false;
        style.colorSpecified = true;
        return true;
    }
    if (key == "opacity") return Float(text, style.opacity);
    if (key == "cornerradius") return Float(text, style.cornerRadius);
    if (key == "boxshadow")
    {
        const auto shadow = NSSParser::ParseBoxShadow(value);
        if (!shadow)
            return false;
        style.boxShadow = *shadow;
        return true;
    }
    if (key == "borderwidth") return Float(text, style.borderWidth);
    if (key == "bordercolor") return Color(text, style.borderColor);
    if (key == "visible") { bool v{}; if (!Boolean(text, v)) return false; style.visible = v; return true; }
    if (key == "enabled") { bool v{}; if (!Boolean(text, v)) return false; style.enabled = v; return true; }
    if (key == "interactive") { bool v{}; if (!Boolean(text, v)) return false; style.interactive = v; style.interactiveSpecified = true; return true; }
    return false;
}
}
