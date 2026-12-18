#include "UI/Styling/NSSParser.h"

#include <algorithm>
#include <array>
#include <utility>
#include <unordered_map>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace NLS::UI
{
namespace
{
    std::string Trim(const std::string_view text)
    {
        size_t begin = 0u;
        size_t end = text.size();
        while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])))
            ++begin;
        while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])))
            --end;
        return std::string(text.substr(begin, end - begin));
    }

    bool ParseFloat(const std::string& text, float& output)
    {
        const auto result = std::from_chars(text.data(), text.data() + text.size(), output);
        return result.ec == std::errc{} && result.ptr == text.data() + text.size() && std::isfinite(output);
    }


    bool ParseAssetPath(const std::string& value, std::string& path)
    {
        std::string trimmed = Trim(value);
        if (trimmed == "none")
            return false;
        const bool url = trimmed.size() > 4u && trimmed.substr(0u, 4u) == "url(" && trimmed.back() == ')';
        const bool quoted = trimmed.size() >= 2u &&
            ((trimmed.front() == '"' && trimmed.back() == '"') ||
             (trimmed.front() == '\'' && trimmed.back() == '\''));
        if (!url && !quoted)
            return false;
        if (url)
            trimmed = Trim(trimmed.substr(4u, trimmed.size() - 5u));
        if (trimmed.size() >= 2u &&
            ((trimmed.front() == '"' && trimmed.back() == '"') ||
             (trimmed.front() == '\'' && trimmed.back() == '\'')))
            trimmed = trimmed.substr(1u, trimmed.size() - 2u);
        if (trimmed.empty())
            return false;
        path = trimmed;
        return true;
    }

    bool ParseBool(const std::string& text, bool& output)
    {
        if (text == "true" || text == "1")
        {
            output = true;
            return true;
        }
        if (text == "false" || text == "0")
        {
            output = false;
            return true;
        }
        return false;
    }

    bool ParseColor(const std::string& text, NLS::Maths::Color& output)
    {
        if (text.size() == 4 || text.size() == 5)
        {
            if (text.front() == '#')
            {
                std::string expanded{"#"};
                for (const char ch : std::string_view(text).substr(1))
                    expanded.append(2, ch);
                return ParseColor(expanded, output);
            }
        }
        static const std::unordered_map<std::string, std::string> keywords{
            {"transparent", "#00000000"}, {"black", "#000000"}, {"white", "#ffffff"}, {"red", "#ff0000"}, {"green", "#008000"}, {"blue", "#0000ff"}, {"gray", "#808080"}, {"grey", "#808080"}, {"yellow", "#ffff00"}, {"cyan", "#00ffff"}, {"magenta", "#ff00ff"}};
        if (const auto it = keywords.find(text); it != keywords.end())
            return ParseColor(it->second, output);
        const bool rgba = text.starts_with("rgba(");
        if ((rgba || text.starts_with("rgb(")) && text.back() == ')')
        {
            std::array<float, 4> channels{0, 0, 0, 1};
            const size_t count = rgba ? 4 : 3;
            size_t start = rgba ? 5 : 4;
            for (size_t index = 0; index < count; ++index)
            {
                const auto end = text.find_first_of(",)", start);
                if (end == std::string::npos || (index + 1 == count) != (end == text.size() - 1))
                    return false;
                auto token = Trim(std::string_view(text).substr(start, end - start));
                const bool percent = token.ends_with('%');
                if (percent)
                    token.pop_back();
                float number = 0;
                if (!ParseFloat(token, number))
                    return false;
                const float scale = percent ? 100.0f : (index < 3 ? 255.0f : 1.0f);
                channels[index] = std::clamp(number / scale, 0.0f, 1.0f);
                start = end + 1;
            }
            output = {channels[0], channels[1], channels[2], channels[3]};
            return true;
        }
        if (text.size() != 7u && text.size() != 9u)
            return false;
        if (text.front() != '#')
            return false;
        const auto component = [&text](const size_t index) -> std::optional<uint8_t>
        {
            const auto hex = text.substr(index, 2u);
            unsigned int value = 0u;
            for (const char character : hex)
            {
                if (!std::isxdigit(static_cast<unsigned char>(character)))
                    return std::nullopt;
                const auto digit = std::isdigit(static_cast<unsigned char>(character))
                    ? character - '0'
                    : static_cast<int>(std::tolower(static_cast<unsigned char>(character)) - 'a') + 10;
                if (digit < 0 || digit > 15)
                    return std::nullopt;
                value = value * 16u + static_cast<unsigned int>(digit);
            }
            return static_cast<uint8_t>(value);
        };
        const auto red = component(1u);
        const auto green = component(3u);
        const auto blue = component(5u);
        if (!red || !green || !blue)
            return false;
        const auto alpha = text.size() == 9u ? component(7u) : std::optional<uint8_t>{ 255u };
        if (!alpha)
            return false;
        output = { static_cast<float>(*red) / 255.0f, static_cast<float>(*green) / 255.0f,
            static_cast<float>(*blue) / 255.0f, static_cast<float>(*alpha) / 255.0f };
        return true;
    }

    bool ParsePixels(const std::string& text, float& output)
    {
        std::string number = text;
        if (number.size() > 2u && number.compare(number.size() - 2u, 2u, "px") == 0)
            number.resize(number.size() - 2u);
        return ParseFloat(Trim(number), output);
    }

    std::vector<std::string> SplitSpaces(const std::string& text)
    {
        std::vector<std::string> result;
        size_t start = 0u;
        while (start < text.size())
        {
            while (start < text.size() && std::isspace(static_cast<unsigned char>(text[start])))
                ++start;
            if (start == text.size())
                break;
            const auto end = text.find_first_of(" \t", start);
            result.push_back(text.substr(start, end == std::string::npos ? std::string::npos : end - start));
            if (end == std::string::npos)
                break;
            start = end + 1u;
        }
        return result;
    }

    template <typename T, size_t N>
    std::optional<T> LookupEnum(const std::string& text, const std::pair<const char*, T> (&names)[N])
    {
        for (const auto& entry : names)
            if (text == entry.first)
                return entry.second;
        return std::nullopt;
    }

    std::optional<UIElementType> ParseType(const std::string& name)
    {
        // One source of truth with the document/asset codec: ElementTypeFromString knows every control ToString
        // knows, so a selector can name Foldout, RepeatButton, the value fields and anything added later. A
        // hand-copied list here used to reject those types silently.
        if (name == "Label")
            return UIElementType::Text;
        if (name == "VisualElement")
            return UIElementType::Panel;
        const auto type = ElementTypeFromString(name);
        if (type == UIElementType::Unknown)
            return std::nullopt;
        return type;
    }

    bool ParseState(const std::string& name, uint32_t& required, uint32_t& negated, bool& rootOnly)
    {
        const auto addRequired = [&required](const UIStyleState state)
        {
            required |= static_cast<uint32_t>(state);
        };
        const auto addNegated = [&negated](const UIStyleState state)
        {
            negated |= static_cast<uint32_t>(state);
        };
        if (name == "hover" || name == "hovered") { addRequired(UIStyleState::Hovered); return true; }
        if (name == "active" || name == "pressed") { addRequired(UIStyleState::Pressed); return true; }
        if (name == "focus" || name == "focused") { addRequired(UIStyleState::Focused); return true; }
        if (name == "disabled") { addRequired(UIStyleState::Disabled); return true; }
        if (name == "checked") { addRequired(UIStyleState::Checked); return true; }
        if (name == "selected") { addRequired(UIStyleState::Selected); return true; }
        if (name == "invalid") { addRequired(UIStyleState::Invalid); return true; }
        // negated pseudo states: enabled is "not disabled", inactive is "not active".
        if (name == "enabled") { addNegated(UIStyleState::Disabled); return true; }
        if (name == "inactive") { addNegated(UIStyleState::Pressed); return true; }
        if (name == "root") { rootOnly = true; return true; }
        return false;
    }

    bool ParseCompound(const std::string& text, UIStyleSelectorPart& part, std::string& error)
    {
        if (text.empty())
        {
            error = "empty selector compound";
            return false;
        }

        size_t cursor = 0u;
        bool sawType = false;
        while (cursor < text.size())
        {
            const char marker = text[cursor];
            if (marker == '*')
            {
                if (sawType || !part.classes.empty() || !part.id.empty() || part.rootOnly ||
                    part.requiredStateMask != 0u || part.negatedStateMask != 0u)
                {
                    error = "wildcard must be the only type in a compound";
                    return false;
                }
                part.wildcard = true;
                sawType = true;
                ++cursor;
                continue;
            }

            if (marker == '.' || marker == '#' || marker == ':')
            {
                ++cursor;
                const auto end = text.find_first_of(".#:*", cursor);
                const auto value = text.substr(cursor,
                    end == std::string::npos ? std::string::npos : end - cursor);
                if (value.empty())
                {
                    error = marker == '.' ? "empty class selector"
                        : (marker == '#' ? "empty id selector" : "empty pseudo class");
                    return false;
                }
                if (marker == '.')
                {
                    part.classes.push_back(value);
                }
                else if (marker == '#')
                {
                    if (!part.id.empty())
                    {
                        error = "selector has multiple ids";
                        return false;
                    }
                    part.id = value;
                }
                else if (!ParseState(value, part.requiredStateMask, part.negatedStateMask, part.rootOnly))
                {
                    error = "unknown state ':" + value + "'";
                    return false;
                }
                cursor = end;
                continue;
            }

            // A bare identifier is a type selector.
            const auto end = text.find_first_of(".#:*", cursor);
            const auto value = text.substr(cursor,
                end == std::string::npos ? std::string::npos : end - cursor);
            if (sawType)
            {
                error = "selector has multiple type names";
                return false;
            }
            const auto type = ParseType(value);
            if (!type)
            {
                error = "unknown selector type '" + value + "'";
                return false;
            }
            part.type = *type;
            sawType = true;
            cursor = end;
        }

        if (!part.wildcard && !part.type.has_value() && part.id.empty() && part.classes.empty() &&
            part.requiredStateMask == 0u && part.negatedStateMask == 0u && !part.rootOnly)
        {
            error = "empty selector";
            return false;
        }
        return true;
    }

    bool ParseSelector(const std::string& text, UIStyleSelector& selector, std::string& error)
    {
        const std::string source = Trim(text);
        if (source.empty())
        {
            error = "empty selector";
            return false;
        }

        std::vector<UIStyleSelectorPart> parts;
        std::vector<UIStyleCombinator> combinators;
        size_t cursor = 0u;
        bool haveCompound = false;
        UIStyleCombinator pending = UIStyleCombinator::Descendant;

        while (cursor < source.size())
        {
            bool sawSpace = false;
            while (cursor < source.size() && std::isspace(static_cast<unsigned char>(source[cursor])))
            {
                ++cursor;
                sawSpace = true;
            }
            if (cursor >= source.size())
                break;

            // Whitespace between compounds is a descendant combinator. Whitespace before '>' belongs to the child
            // combinator, so it must not be consumed here as a descendant step.
            if (sawSpace && haveCompound && source[cursor] != '>')
            {
                haveCompound = false;
                pending = UIStyleCombinator::Descendant;
            }

            if (source[cursor] == '>')
            {
                if (!haveCompound)
                {
                    error = "unexpected '>' in selector";
                    return false;
                }
                pending = UIStyleCombinator::Child;
                haveCompound = false;
                ++cursor;
                continue;
            }

            const size_t start = cursor;
            while (cursor < source.size() &&
                !std::isspace(static_cast<unsigned char>(source[cursor])) && source[cursor] != '>')
            {
                ++cursor;
            }
            const auto compound = source.substr(start, cursor - start);
            if (compound.empty())
                continue;

            UIStyleSelectorPart part;
            if (!ParseCompound(compound, part, error))
                return false;

            if (!parts.empty())
            {
                if (haveCompound)
                {
                    error = "missing combinator between selectors";
                    return false;
                }
                combinators.push_back(pending);
            }
            parts.push_back(std::move(part));
            pending = UIStyleCombinator::Descendant;
            haveCompound = true;
        }

        if (parts.empty())
        {
            error = "empty selector";
            return false;
        }
        if (!haveCompound)
        {
            error = "selector ends with a combinator";
            return false;
        }

        // Keep the legacy named fields in sync with the subject compound (rightmost). A selector built in code has
        // empty `parts`, so callers of Specificity/Matches fall back to those fields; a parsed selector fills
        // both descriptions so existing consumers keep reading the same fields they always did.
        const auto& subject = parts.back();
        selector.type = subject.type;
        selector.className = subject.classes.empty() ? std::string{} : subject.classes.front();
        selector.classNames.clear();
        for (size_t index = 1u; index < subject.classes.size(); ++index)
            selector.classNames.push_back(subject.classes[index]);
        selector.id = subject.id;
        selector.requiredStateMask = subject.requiredStateMask;
        selector.negatedStateMask = subject.negatedStateMask;
        selector.rootOnly = subject.rootOnly;
        selector.parts = std::move(parts);
        selector.combinators = std::move(combinators);
        return true;
    }

    bool SubstituteVariables(std::string& value, const NSSVariables& variables, const NSSVariables* defaults,
                             std::vector<std::string>& active, size_t depth = 0)
    {
        if (depth > 64)
            return false;
        size_t cursor = 0;
        while ((cursor = value.find("var(", cursor)) != std::string::npos)
        {
            size_t comma = std::string::npos;
            size_t end = cursor + 4;
            int level = 1;
            for (; end < value.size(); ++end)
            {
                const char c = value[end];
                if (c == '(')
                    ++level;
                if (c == ')' && --level == 0)
                    break;
                if (c == ',' && level == 1 && comma == std::string::npos)
                    comma = end;
            }
            if (end == value.size())
                return false;

            const size_t start = cursor + 4;
            const auto name = Trim(value.substr(start, (std::min)(end, comma) - start));
            const auto& source = defaults && !variables.contains(name) ? *defaults : variables;
            const auto found = source.find(name);
            std::string replacement;
            bool resolved = false;
            if (found != source.end() && std::find(active.begin(), active.end(), name) == active.end())
            {
                active.push_back(name);
                replacement = found->second;
                resolved = SubstituteVariables(replacement, variables, defaults, active, depth + 1);
                active.pop_back();
            }
            if (!resolved)
            {
                if (comma == std::string::npos)
                    return false;
                replacement = Trim(value.substr(comma + 1, end - comma - 1));
                if (!SubstituteVariables(replacement, variables, defaults, active, depth + 1))
                    return false;
            }
            if (replacement.size() + value.size() - (end - cursor + 1) > 1024 * 1024)
                return false;
            value.replace(cursor, end - cursor + 1, replacement);
            cursor += replacement.size();
        }
        return true;
    }

    bool ParseLength(const std::string& text, float& value, UILengthUnit& unit, bool maximum)
    {
        if (text == (maximum ? "none" : "auto"))
        {
            unit = maximum ? UILengthUnit::None : UILengthUnit::Auto;
            value = 0.0f;
            return true;
        }
        const bool percent = text.ends_with('%');
        if (!(percent ? ParseFloat(text.substr(0, text.size() - 1), value) : ParsePixels(text, value)) || value < 0)
            return false;
        unit = percent ? UILengthUnit::Percent : UILengthUnit::Pixel;
        return true;
    }

    bool ApplyProperty(UIStylePatch& patch, const std::string& name, const std::string& value, std::string& error)
    {
        NLS::Maths::Color color;
        float number = 0.0f;
        bool flag = false;

        if (name == "margin" || name == "padding")
        {
            const auto parts = SplitSpaces(value);
            if (parts.empty() || parts.size() > 4u)
            {
                error = "invalid " + name;
                return false;
            }
            float values[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            for (size_t index = 0u; index < parts.size(); ++index)
                if (!ParsePixels(parts[index], values[index]))
                {
                    error = "invalid " + name;
                    return false;
                }
            const float top = values[0];
            const float right = parts.size() >= 2u ? values[1] : top;
            const float bottom = parts.size() >= 3u ? values[2] : top;
            const float left = parts.size() >= 4u ? values[3] : right;
            if (name == "margin")
            {
                patch.marginTop = top;
                patch.marginRight = right;
                patch.marginBottom = bottom;
                patch.marginLeft = left;
            }
            else
            {
                patch.paddingTop = top;
                patch.paddingRight = right;
                patch.paddingBottom = bottom;
                patch.paddingLeft = left;
            }
            return true;
        }

        if (name == "flex")
        {
            const auto parts = SplitSpaces(value);
            float grow = 0;
            float shrink = 1;
            float basis = 0;
            auto unit = UILengthUnit::Percent;
            if (value == "auto" || value == "none")
            {
                grow = value == "auto" ? 1.0f : 0.0f;
                shrink = grow;
                unit = UILengthUnit::Auto;
            }
            else if (parts.empty() || parts.size() > 3 || !ParseFloat(parts[0], grow) || grow < 0 || (parts.size() > 1 && (!ParseFloat(parts[1], shrink) || shrink < 0)) || (parts.size() == 3 && !ParseLength(parts[2], basis, unit, false)))
            {
                error = "invalid flex";
                return false;
            }
            patch.flexGrow = grow;
            patch.flexShrink = shrink;
            patch.flexBasis = basis;
            patch.lengthUnits.flexBasis = unit;
            return true;
        }

        if (name == "border-radius" || name == "border-width")
        {
            const auto parts = SplitSpaces(value);
            if (parts.empty() || parts.size() > 4u)
            {
                error = "invalid " + name;
                return false;
            }
            float values[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            for (size_t index = 0u; index < parts.size(); ++index)
                if (!ParsePixels(parts[index], values[index]))
                {
                    error = "invalid " + name;
                    return false;
                }
            const float top = values[0];
            const float right = parts.size() >= 2u ? values[1] : top;
            const float bottom = parts.size() >= 3u ? values[2] : top;
            const float left = parts.size() >= 4u ? values[3] : right;
            if (name == "border-radius")
            {
                patch.cornerTopLeft = top;
                patch.cornerTopRight = right;
                patch.cornerBottomRight = bottom;
                patch.cornerBottomLeft = left;
            }
            else
            {
                patch.borderWidth = top;
                patch.borderTopWidth = top;
                patch.borderRightWidth = right;
                patch.borderBottomWidth = bottom;
                patch.borderLeftWidth = left;
            }
            return true;
        }

        using FloatMember = std::optional<float> UIStylePatch::*;
        struct FloatBinding
        {
            const char* name;
            FloatMember member;
            UILengthUnit UILayoutLengthUnits::* unit = nullptr;
        };
        static constexpr FloatBinding floatBindings[] = {
            {"width", &UIStylePatch::width, &UILayoutLengthUnits::width},
            {"border-width", &UIStylePatch::borderWidth},
            {"border-top-width", &UIStylePatch::borderTopWidth},
            {"border-right-width", &UIStylePatch::borderRightWidth},
            {"border-bottom-width", &UIStylePatch::borderBottomWidth},
            {"border-left-width", &UIStylePatch::borderLeftWidth},
            {"border-top-left-radius", &UIStylePatch::cornerTopLeft},
            {"border-top-right-radius", &UIStylePatch::cornerTopRight},
            {"border-bottom-right-radius", &UIStylePatch::cornerBottomRight},
            {"border-bottom-left-radius", &UIStylePatch::cornerBottomLeft},
            {"height", &UIStylePatch::height, &UILayoutLengthUnits::height},
            {"min-width", &UIStylePatch::minWidth, &UILayoutLengthUnits::minWidth},
            {"max-width", &UIStylePatch::maxWidth, &UILayoutLengthUnits::maxWidth},
            {"min-height", &UIStylePatch::minHeight, &UILayoutLengthUnits::minHeight},
            {"max-height", &UIStylePatch::maxHeight, &UILayoutLengthUnits::maxHeight},
            {"flex-basis", &UIStylePatch::flexBasis, &UILayoutLengthUnits::flexBasis},
            {"margin-left", &UIStylePatch::marginLeft},
            {"margin-top", &UIStylePatch::marginTop},
            {"margin-right", &UIStylePatch::marginRight},
            {"margin-bottom", &UIStylePatch::marginBottom},
            {"padding-left", &UIStylePatch::paddingLeft},
            {"padding-top", &UIStylePatch::paddingTop},
            {"padding-right", &UIStylePatch::paddingRight},
            {"padding-bottom", &UIStylePatch::paddingBottom},
            {"gap", &UIStylePatch::gap},
            {"left", &UIStylePatch::left},
            {"top", &UIStylePatch::top},
            {"right", &UIStylePatch::right},
            {"bottom", &UIStylePatch::bottom}};
        for (const auto& binding : floatBindings)
        {
            if (name != binding.name)
                continue;
            const bool valid = binding.unit ?
                                   ParseLength(value, number, patch.lengthUnits.*(binding.unit), name.starts_with("max-")) :
                                   ParsePixels(value, number);
            if (!valid)
            {
                error = "invalid " + name;
                return false;
            }
            patch.*(binding.member) = number;
            return true;
        }
        if (name == "background")
        {
            const auto parts = SplitSpaces(value);
            bool foundColor = false;
            for (const auto& part : parts)
            {
                if (ParseColor(part, color))
                {
                    patch.backgroundColor = color;
                    foundColor = true;
                    break;
                }
            }
            if (!foundColor)
            {
                error = "background shorthand requires a color";
                return false;
            }
            return true;
        }
        if (name == "border")
        {
            const auto parts = SplitSpaces(value);
            bool foundWidth = false;
            bool foundColor = false;
            for (const auto& part : parts)
            {
                float width = 0.0f;
                if (ParsePixels(part, width))
                {
                    patch.borderWidth = width;
                    foundWidth = true;
                }
                else if (ParseColor(part, color))
                {
                    patch.borderColor = color;
                    foundColor = true;
                }
                else if (part != "none" && part != "solid" && part != "dotted" && part != "dashed")
                {
                    error = "invalid border shorthand";
                    return false;
                }
            }
            if (!foundWidth && !foundColor)
            {
                error = "border shorthand requires width or color";
                return false;
            }
            return true;
        }
        if (name == "font")
        {
            const auto parts = SplitSpaces(value);
            bool foundSize = false;
            bool foundFamily = false;
            for (const auto& part : parts)
            {
                float size = 0.0f;
                if (!foundSize && ParsePixels(part, size))
                {
                    patch.fontSize = static_cast<uint32_t>((std::max)(1.0f, size));
                    foundSize = true;
                }
                else if (part != "normal" && part != "bold" && part != "italic" && part != "bold-italic")
                {
                    patch.fontFamily = part;
                    foundFamily = true;
                }
            }
            if (!foundSize && !foundFamily)
            {
                error = "invalid font shorthand";
                return false;
            }
            return true;
        }
        if (name == "background-image")
        {
            if (value == "none")
            {
                patch.backgroundImageTextureId = 0u;
                patch.backgroundImagePath = std::string {};
                return true;
            }
            std::string assetPath;
            if (ParseAssetPath(value, assetPath))
            {
                patch.backgroundImagePath = assetPath;
                return true;
            }
            uint64_t textureId = 0u;
            if (std::from_chars(value.data(), value.data() + value.size(), textureId).ec != std::errc())
            {
                error = "background-image requires a texture id, asset path or none";
                return false;
            }
            patch.backgroundImageTextureId = textureId;
            return true;
        }
        if (name == "background-image-uv")
        {
            std::istringstream stream(value);
            NLS::Maths::Vector4 uv;
            if (!(stream >> uv.x >> uv.y >> uv.z >> uv.w))
            {
                error = "background-image-uv requires four numbers";
                return false;
            }
            patch.backgroundImageUv = uv;
            return true;
        }
        if (name == "slice-left" || name == "slice-bottom" ||
            name == "slice-right" || name == "slice-top")
        {
            if (!ParseFloat(value, number)) { error = "invalid " + name; return false; }
            if (name == "slice-left") patch.sliceLeft = number;
            else if (name == "slice-bottom") patch.sliceBottom = number;
            else if (name == "slice-right") patch.sliceRight = number;
            else patch.sliceTop = number;
            return true;
        }
        if (name == "paragraph-spacing")
        {
            if (!ParseFloat(value, number)) { error = "invalid paragraph-spacing"; return false; }
            patch.paragraphSpacing = number;
            return true;
        }
        if (name == "visibility")
        {
            if (value == "visible") patch.visible = true;
            else if (value == "hidden") patch.visible = false;
            else { error = "invalid visibility"; return false; }
            return true;
        }
        if (name == "background-scale-mode")
        {
            if (value == "stretch-to-fill") patch.backgroundSizeMode = UIBackgroundSizeMode::Auto;
            else if (value == "scale-and-crop") patch.backgroundSizeMode = UIBackgroundSizeMode::Cover;
            else if (value == "scale-to-fit") patch.backgroundSizeMode = UIBackgroundSizeMode::Contain;
            else { error = "invalid background-scale-mode"; return false; }
            return true;
        }
        if (name == "image-slice")
        {
            std::istringstream stream(value);
            float left = 0.0f;
            float bottom = 0.0f;
            float right = 0.0f;
            float top = 0.0f;
            if (!(stream >> left >> bottom >> right >> top))
            {
                // A single value applies to every side, matching the reference's
                // shorthand for a uniform slice.
                stream.clear();
                stream.str(value);
                if (!(stream >> left))
                {
                    error = "invalid image-slice";
                    return false;
                }
                bottom = right = top = left;
            }
            patch.sliceInsets = NLS::Maths::Vector4{ left, bottom, right, top };
            return true;
        }
        if (name == "background-size" || name == "background-position")
        {
            if (value == "auto" || value == "cover" || value == "contain")
            {
                patch.backgroundSize = NLS::Maths::Vector2{ 0.0f, 0.0f };
                if (value == "cover")
                    patch.backgroundSizeMode = UIBackgroundSizeMode::Cover;
                else if (value == "contain")
                    patch.backgroundSizeMode = UIBackgroundSizeMode::Contain;
                else
                    patch.backgroundSizeMode = UIBackgroundSizeMode::Auto;
                return true;
            }
            std::istringstream stream(value);
            float x = 0.0f;
            float y = 0.0f;
            if (!(stream >> x))
            {
                error = "invalid " + name;
                return false;
            }
            if (!(stream >> y))
                y = x;
            if (name == "background-size")
                patch.backgroundSize = NLS::Maths::Vector2{ x, y };
            else
                patch.backgroundPosition = NLS::Maths::Vector2{ x, y };
            return true;
        }
        if (name == "background-repeat")
        {
            if (value == "repeat") { patch.backgroundRepeatX = true; patch.backgroundRepeatY = true; }
            else if (value == "no-repeat") { patch.backgroundRepeatX = false; patch.backgroundRepeatY = false; }
            else if (value == "repeat-x") { patch.backgroundRepeatX = true; patch.backgroundRepeatY = false; }
            else if (value == "repeat-y") { patch.backgroundRepeatX = false; patch.backgroundRepeatY = true; }
            else { error = "invalid background-repeat"; return false; }
            return true;
        }
        if (name == "background-image-tint")
        {
            if (!ParseColor(value, color)) { error = "invalid background-image tint"; return false; }
            patch.backgroundImageTint = color;
            return true;
        }
        if (name == "border-top-color" || name == "border-right-color" ||
            name == "border-bottom-color" || name == "border-left-color")
        {
            if (!ParseColor(value, color)) { error = "invalid " + name; return false; }
            if (name == "border-top-color") patch.borderTopColor = color;
            else if (name == "border-right-color") patch.borderRightColor = color;
            else if (name == "border-bottom-color") patch.borderBottomColor = color;
            else patch.borderLeftColor = color;
            return true;
        }
        if (name == "border-top" || name == "border-right" || name == "border-bottom" || name == "border-left")
        {
            const auto parts = SplitSpaces(value);
            if (parts.empty() || parts.size() > 3u)
            {
                error = "invalid " + name;
                return false;
            }
            std::optional<float> width;
            std::optional<NLS::Maths::Color> edgeColor;
            for (const auto& part : parts)
            {
                float parsedWidth = 0.0f;
                if (ParsePixels(part, parsedWidth))
                    width = parsedWidth;
                else if (ParseColor(part, color))
                    edgeColor = color;
                else if (part != "none" && part != "solid" && part != "dotted" &&
                    part != "dashed" && part != "double")
                {
                    error = "invalid " + name;
                    return false;
                }
            }
            if (!width && !edgeColor)
            {
                error = "invalid " + name;
                return false;
            }
            if (name == "border-top")
            {
                if (width) patch.borderTopWidth = *width;
                if (edgeColor) patch.borderTopColor = *edgeColor;
            }
            else if (name == "border-right")
            {
                if (width) patch.borderRightWidth = *width;
                if (edgeColor) patch.borderRightColor = *edgeColor;
            }
            else if (name == "border-bottom")
            {
                if (width) patch.borderBottomWidth = *width;
                if (edgeColor) patch.borderBottomColor = *edgeColor;
            }
            else
            {
                if (width) patch.borderLeftWidth = *width;
                if (edgeColor) patch.borderLeftColor = *edgeColor;
            }
            return true;
        }

        if (name == "border-color")
        {
            const auto parts = SplitSpaces(value);
            if (parts.empty() || parts.size() > 4u)
            {
                error = "invalid border-color";
                return false;
            }
            NLS::Maths::Color colors[4];
            for (size_t index = 0u; index < parts.size(); ++index)
                if (!ParseColor(parts[index], colors[index]))
                {
                    error = "invalid border-color";
                    return false;
                }
            const auto top = colors[0];
            const auto right = parts.size() >= 2u ? colors[1] : top;
            const auto bottom = parts.size() >= 3u ? colors[2] : top;
            const auto left = parts.size() >= 4u ? colors[3] : right;
            if (parts.size() == 1u)
                patch.borderColor = top;
            patch.borderTopColor = top;
            patch.borderRightColor = right;
            patch.borderBottomColor = bottom;
            patch.borderLeftColor = left;
            return true;
        }
        if (name == "border-radius")
        {
            if (!ParseFloat(value, number)) { error = "invalid border-radius"; return false; }
            number = (std::max)(0.0f, number);
            patch.cornerTopLeft = number;
            patch.cornerTopRight = number;
            patch.cornerBottomRight = number;
            patch.cornerBottomLeft = number;
            return true;
        }
        if (name == "border-style" || name == "border-top-style" || name == "border-right-style" ||
            name == "border-bottom-style" || name == "border-left-style")
        {
            static constexpr std::array<std::string_view, 5> styles = {
                "none", "solid", "dotted", "dashed", "double" };
            if (std::find(styles.begin(), styles.end(), value) == styles.end())
            {
                error = "invalid " + name;
                return false;
            }
            patch.borderStyle = value;
            return true;
        }
        if (name == "list-style" || name == "list-style-image" || name == "list-style-position" ||
            name == "list-style-type" || name == "filter" || name == "clip" ||
            name == "stroke-dasharray")
        {
            if (value.empty())
            {
                error = "invalid " + name;
                return false;
            }
            if (name == "list-style") patch.listStyle = value;
            else if (name == "list-style-image") patch.listStyleImage = value;
            else if (name == "list-style-position") patch.listStylePosition = value;
            else if (name == "list-style-type") patch.listStyleType = value;
            else if (name == "filter") patch.filter = value;
            else if (name == "clip") patch.clip = value;
            else patch.strokeDasharray = value;
            return true;
        }
        if (name == "stroke-dashoffset" || name == "stroke-width")
        {
            if (!ParsePixels(value, number))
            {
                error = "invalid " + name;
                return false;
            }
            if (name == "stroke-dashoffset") patch.strokeDashoffset = number;
            else patch.strokeWidth = number;
            return true;
        }
        if (name == "clear" || name == "float" || name == "page-break-after" ||
            name == "page-break-before" || name == "size")
        {
            if (value.empty())
            {
                error = "invalid " + name;
                return false;
            }
            if (name == "clear") patch.clear = value;
            else if (name == "float") patch.floatMode = value;
            else if (name == "page-break-after") patch.pageBreakAfter = value;
            else if (name == "page-break-before") patch.pageBreakBefore = value;
            else patch.size = value;
            return true;
        }
        if (name == "font-weight")
        {
            uint32_t weight = 0u;
            if (value == "normal") weight = 400u;
            else if (value == "bold") weight = 700u;
            else
            {
                const auto result = std::from_chars(value.data(), value.data() + value.size(), weight);
                if (result.ec != std::errc() || result.ptr != value.data() + value.size())
                {
                    error = "invalid font-weight";
                    return false;
                }
            }
            patch.fontWeight = weight;
            return true;
        }
        if (name == "font-family" || name == "font-variant" || name == "text-decoration" ||
            name == "text-transform" || name == "vertical-align" || name == "background-attachment")
        {
            if (value.empty())
            {
                error = "invalid " + name;
                return false;
            }
            if (name == "font-family") patch.fontFamily = value;
            else if (name == "font-variant") patch.fontVariant = value;
            else if (name == "text-decoration") patch.textDecoration = value;
            else if (name == "text-transform") patch.textTransform = value;
            else if (name == "vertical-align") patch.verticalAlign = value;
            else patch.backgroundAttachment = value;
            return true;
        }
        if (name == "line-height" || name == "text-indent")
        {
            if (!ParsePixels(value, number))
            {
                error = "invalid " + name;
                return false;
            }
            if (name == "line-height") patch.lineHeight = number;
            else patch.textIndent = number;
            return true;
        }
        if (name == "z-index")
        {
            int32_t index = 0;
            const auto result = std::from_chars(value.data(), value.data() + value.size(), index);
            if (result.ec != std::errc() || result.ptr != value.data() + value.size())
            {
                error = "invalid z-index";
                return false;
            }
            patch.zIndex = index;
            return true;
        }
        if (name == "font-size")
        {
            if (!ParseFloat(value, number) || number <= 0.0f)
            {
                error = "invalid font-size";
                return false;
            }
            patch.fontSize = static_cast<uint32_t>(number);
            return true;
        }
        if (name == "font-asset")
        {
            std::string assetPath;
            if (ParseAssetPath(value, assetPath))
            {
                patch.fontAssetPath = assetPath;
                return true;
            }
            uint64_t fontAssetId = 0u;
            if (std::from_chars(value.data(), value.data() + value.size(), fontAssetId).ec != std::errc())
            {
                error = "invalid font asset id or path";
                return false;
            }
            patch.fontAssetId = fontAssetId;
            return true;
        }
        if (name == "font-style")
        {
            static constexpr std::pair<const char*, UIFontStyle> kStyles[] = {
                { "normal", UIFontStyle::Normal },
                { "bold", UIFontStyle::Bold },
                { "italic", UIFontStyle::Italic },
                { "bold-italic", UIFontStyle::BoldItalic },
                { "bold-and-italic", UIFontStyle::BoldItalic } };
            const auto found = LookupEnum(value, kStyles);
            if (!found) { error = "invalid font-style"; return false; }
            patch.fontStyle = *found;
            return true;
        }
        if (name == "text-align")
        {
            static constexpr std::pair<const char*, UITextAlign> kAlignments[] = {
                { "left", UITextAlign::Left },
                { "center", UITextAlign::Center },
                { "right", UITextAlign::Right } };
            const auto found = LookupEnum(value, kAlignments);
            if (!found) { error = "invalid text-align"; return false; }
            patch.textAlign = *found;
            return true;
        }
        if (name == "transition-property")
        {
            uint32_t mask = 0u;
            size_t start = 0u;
            while (start <= value.size())
            {
                const auto comma = value.find(',', start);
                const std::string token = Trim(value.substr(start,
                    comma == std::string::npos ? std::string::npos : comma - start));
                static constexpr std::pair<const char*, uint32_t> kProperties[] = {
                    { "background-color", TransitionBackgroundColor },
                    { "color", TransitionColor },
                    { "opacity", TransitionOpacity },
                    { "corner-radius", TransitionCornerRadius },
                    { "border", TransitionBorder },
                    { "border-color", TransitionBorder },
                    { "border-width", TransitionBorder },
                    { "translate", TransitionTranslate },
                    { "scale", TransitionScale },
                    { "rotate", TransitionRotate },
                    { "all", TransitionAll } };
                bool matched = false;
                for (const auto& property : kProperties)
                {
                    if (token == property.first)
                    {
                        mask |= property.second;
                        patch.transitionPropertyMasks.push_back(property.second);
                        matched = true;
                        break;
                    }
                }
                if (!matched && !token.empty())
                {
                    error = "unknown transition-property '" + token + "'";
                    return false;
                }
                if (comma == std::string::npos)
                    break;
                start = comma + 1u;
            }
            patch.transitionProperties = mask;
            return true;
        }
        if (name == "transition-duration" || name == "transition-delay")
        {
            size_t start = 0u;
            while (start <= value.size())
            {
                const auto comma = value.find(',', start);
                const std::string token = Trim(value.substr(start,
                    comma == std::string::npos ? std::string::npos : comma - start));
                if (token.empty())
                    break;
                float seconds = 0.0f;
                const bool milliseconds = token.size() > 2u && token.substr(token.size() - 2u) == "ms";
                const std::string numeric = milliseconds ? token.substr(0u, token.size() - 2u) :
                    (token.size() > 1u && token.back() == 's' ? token.substr(0u, token.size() - 1u) : token);
                if (!ParseFloat(numeric, seconds))
                {
                    error = "invalid " + name;
                    return false;
                }
                if (milliseconds)
                    seconds /= 1000.0f;
                if (name == "transition-duration")
                {
                    patch.transitionDuration = (std::max)(0.0f, seconds);
                    patch.transitionDurations.push_back(*patch.transitionDuration);
                }
                else
                {
                    patch.transitionDelay = (std::max)(0.0f, seconds);
                    patch.transitionDelays.push_back(*patch.transitionDelay);
                }
                if (comma == std::string::npos)
                    break;
                start = comma + 1u;
            }
            return true;
        }
        if (name == "transition-timing-function")
        {
            static constexpr std::pair<const char*, UIEasing> kEasings[] = {
                { "linear", UIEasing::Linear },
                { "ease-in", UIEasing::EaseIn },
                { "ease-out", UIEasing::EaseOut },
                { "ease", UIEasing::EaseInOut },
                { "ease-in-out", UIEasing::EaseInOut } };
            size_t start = 0u;
            while (start <= value.size())
            {
                const auto comma = value.find(',', start);
                const std::string token = Trim(value.substr(start,
                    comma == std::string::npos ? std::string::npos : comma - start));
                const auto found = LookupEnum(token, kEasings);
                if (!found) { error = "invalid transition-timing-function"; return false; }
                patch.transitionEasing = *found;
                patch.transitionEasings.push_back(*found);
                if (comma == std::string::npos)
                    break;
                start = comma + 1u;
            }
            return true;
        }
        if (name == "translate" || name == "scale" || name == "transform-origin")
        {
            std::istringstream stream(value);
            float x = 0.0f;
            float y = 0.0f;
            if (!(stream >> x))
            {
                error = "invalid " + name;
                return false;
            }
            if (!(stream >> y))
                y = name == "scale" ? x : 0.0f;
            if (name == "translate")
            {
                patch.translateX = x;
                patch.translateY = y;
            }
            else if (name == "scale")
            {
                patch.scaleX = x;
                patch.scaleY = y;
            }
            else
            {
                patch.transformOriginX = x;
                patch.transformOriginY = y;
            }
            return true;
        }
        if (name == "rotate")
        {
            if (!ParseFloat(value, number)) { error = "invalid rotate"; return false; }
            patch.rotate = number;
            return true;
        }
        if (name == "letter-spacing")
        {
            if (!ParseFloat(value, number)) { error = "invalid letter-spacing"; return false; }
            patch.letterSpacing = number;
            return true;
        }
        if (name == "word-spacing")
        {
            if (!ParseFloat(value, number)) { error = "invalid word-spacing"; return false; }
            patch.wordSpacing = number;
            return true;
        }
        if (name == "text-overflow")
        {
            static constexpr std::pair<const char*, UITextOverflow> kValues[] = {
                { "clip", UITextOverflow::Clip },
                { "ellipsis", UITextOverflow::Ellipsis } };
            const auto found = LookupEnum(value, kValues);
            if (!found) { error = "invalid text-overflow"; return false; }
            patch.textOverflow = *found;
            return true;
        }
        if (name == "white-space")
        {
            static constexpr std::pair<const char*, UITextWhiteSpace> kValues[] = {
                { "normal", UITextWhiteSpace::Normal },
                { "nowrap", UITextWhiteSpace::NoWrap },
                { "nowrap ", UITextWhiteSpace::NoWrap } };
            const auto found = LookupEnum(value, kValues);
            if (!found) { error = "invalid white-space"; return false; }
            patch.whiteSpace = *found;
            return true;
        }
        if (name == "text-overflow-position")
        {
            static constexpr std::pair<const char*, UITextOverflowPosition> kValues[] = {
                { "start", UITextOverflowPosition::Start },
                { "middle", UITextOverflowPosition::Middle },
                { "end", UITextOverflowPosition::End } };
            const auto found = LookupEnum(value, kValues);
            if (!found) { error = "invalid text-overflow-position"; return false; }
            patch.textOverflowPosition = *found;
            return true;
        }
        if (name == "box-shadow")
        {
            const auto shadow = NSSParser::ParseBoxShadow(value);
            if (!shadow)
            {
                error = "box-shadow expects none or x y [blur [spread]] color with non-negative blur";
                return false;
            }
            patch.boxShadow = *shadow;
            return true;
        }
        if (name == "text-shadow")
        {
            std::istringstream stream(value);
            float offsetX = 0.0f;
            float offsetY = 0.0f;
            float blur = 0.0f;
            if (!(stream >> offsetX >> offsetY >> blur))
            {
                error = "text-shadow requires offset x, offset y, blur";
                return false;
            }
            std::string colorText;
            std::getline(stream, colorText);
            const std::string trimmed = Trim(colorText);
            if (trimmed.empty() || !ParseColor(trimmed, color))
            {
                error = "text-shadow requires a color";
                return false;
            }
            patch.textShadowOffsetX = offsetX;
            patch.textShadowOffsetY = offsetY;
            patch.textShadowBlur = blur;
            patch.textShadowColor = color;
            return true;
        }
        if (name == "text-outline-width")
        {
            if (!ParseFloat(value, number)) { error = "invalid text-outline-width"; return false; }
            patch.textOutlineWidth = number;
            return true;
        }
        if (name == "text-outline-color")
        {
            if (!ParseColor(value, color)) { error = "invalid text-outline-color"; return false; }
            patch.textOutlineColor = color;
            return true;
        }
        if (name == "cursor")
        {
            static constexpr std::pair<const char*, UICursor> kCursors[] = {
                {"default", UICursor::Default},
                {"text", UICursor::Text},
                {"pointer", UICursor::Pointer},
                {"move", UICursor::Move},
                {"ew-resize", UICursor::ResizeHorizontal},
                {"numeric-drag", UICursor::NumericDrag},
                {"ns-resize", UICursor::ResizeVertical},
                {"not-allowed", UICursor::NotAllowed}};
            const auto found = LookupEnum(value, kCursors);
            if (!found) { error = "invalid cursor"; return false; }
            patch.cursor = *found;
            return true;
        }
        if (name == "flex-direction")
        {
            static constexpr std::pair<const char*, UIStackDirection> kDirections[] = {
                { "row", UIStackDirection::Horizontal },
                { "column", UIStackDirection::Vertical } };
            const auto found = LookupEnum(value, kDirections);
            if (!found) { error = "invalid flex-direction"; return false; }
            patch.direction = *found;
            return true;
        }
        if (name == "background-color")
        {
            if (!ParseColor(value, color)) { error = "invalid background-color"; return false; }
            patch.backgroundColor = color;
        }
        else if (name == "color" || name == "text-color")
        {
            if (!ParseColor(value, color)) { error = "invalid color"; return false; }
            patch.color = color;
        }
        else if (name == "opacity")
        {
            if (!ParseFloat(value, number)) { error = "invalid opacity"; return false; }
            patch.opacity = (std::clamp)(number, 0.0f, 1.0f);
        }
        else if (name == "corner-radius")
        {
            if (!ParseFloat(value, number)) { error = "invalid corner-radius"; return false; }
            patch.cornerRadius = number;
        }
        else if (name == "flex-grow")
        {
            if (!ParseFloat(value, number)) { error = "invalid flex-grow"; return false; }
            patch.flexGrow = number;
        }
        else if (name == "flex-shrink")
        {
            if (!ParseFloat(value, number)) { error = "invalid flex-shrink"; return false; }
            patch.flexShrink = number;
        }
        else if (name == "justify-content")
        {
            static constexpr std::pair<const char*, UIJustify> kNames[] = {
                { "flex-start", UIJustify::Start }, { "start", UIJustify::Start },
                { "center", UIJustify::Center }, { "flex-end", UIJustify::End },
                { "end", UIJustify::End }, { "space-between", UIJustify::SpaceBetween },
                { "space-around", UIJustify::SpaceAround } };
            const auto found = LookupEnum(value, kNames);
            if (!found) { error = "invalid justify-content"; return false; }
            patch.justify = *found;
        }
        else if (name == "align-items")
        {
            static constexpr std::pair<const char*, UIAlign> kNames[] = {
                { "flex-start", UIAlign::Start }, { "start", UIAlign::Start },
                { "center", UIAlign::Center }, { "flex-end", UIAlign::End },
                { "end", UIAlign::End }, { "stretch", UIAlign::Stretch } };
            const auto found = LookupEnum(value, kNames);
            if (!found) { error = "invalid align-items"; return false; }
            patch.alignItems = *found;
        }
        else if (name == "align-content")
        {
            static constexpr std::pair<const char*, UIAlign> kNames[] = {
                { "flex-start", UIAlign::Start }, { "start", UIAlign::Start },
                { "center", UIAlign::Center }, { "flex-end", UIAlign::End },
                { "end", UIAlign::End }, { "stretch", UIAlign::Stretch } };
            const auto found = LookupEnum(value, kNames);
            if (!found) { error = "invalid align-content"; return false; }
            patch.alignContent = *found;
        }
        else if (name == "align-self")
        {
            static constexpr std::pair<const char*, UIAlignSelf> kNames[] = {
                { "auto", UIAlignSelf::Auto }, { "flex-start", UIAlignSelf::Start },
                { "start", UIAlignSelf::Start }, { "center", UIAlignSelf::Center },
                { "flex-end", UIAlignSelf::End }, { "end", UIAlignSelf::End },
                { "stretch", UIAlignSelf::Stretch } };
            const auto found = LookupEnum(value, kNames);
            if (!found) { error = "invalid align-self"; return false; }
            patch.alignSelf = *found;
        }
        else if (name == "flex-wrap")
        {
            static constexpr std::pair<const char*, UIFlexWrap> kNames[] = {
                { "nowrap", UIFlexWrap::NoWrap }, { "no-wrap", UIFlexWrap::NoWrap },
                { "wrap", UIFlexWrap::Wrap } };
            const auto found = LookupEnum(value, kNames);
            if (!found) { error = "invalid flex-wrap"; return false; }
            patch.wrap = *found;
        }
        else if (name == "display")
        {
            static constexpr std::pair<const char*, UIDisplay> kNames[] = {
                { "flex", UIDisplay::Flex }, { "none", UIDisplay::None } };
            const auto found = LookupEnum(value, kNames);
            if (!found) { error = "invalid display"; return false; }
            patch.display = *found;
        }
        else if (name == "overflow")
        {
            static constexpr std::pair<const char*, UIOverflow> kNames[] = {
                { "visible", UIOverflow::Visible }, { "hidden", UIOverflow::Hidden },
                { "scroll", UIOverflow::Scroll } };
            const auto found = LookupEnum(value, kNames);
            if (!found) { error = "invalid overflow"; return false; }
            patch.overflow = *found;
        }
        else if (name == "position")
        {
            static constexpr std::pair<const char*, UIPositionType> kNames[] = {
                { "relative", UIPositionType::Relative }, { "absolute", UIPositionType::Absolute } };
            const auto found = LookupEnum(value, kNames);
            if (!found) { error = "invalid position"; return false; }
            patch.positionType = *found;
        }
        else if (name == "visible")
        {
            if (!ParseBool(value, flag)) { error = "invalid visible"; return false; }
            patch.visible = flag;
        }
        else if (name == "enabled")
        {
            if (!ParseBool(value, flag)) { error = "invalid enabled"; return false; }
            patch.enabled = flag;
        }
        else if (name == "interactive")
        {
            if (!ParseBool(value, flag)) { error = "invalid interactive"; return false; }
            patch.interactive = flag;
        }
        else if (name == "focus-ring")
        {
            if (value == "none") patch.focusRingVisible = false;
            else if (value == "visible") patch.focusRingVisible = true;
            else { error = "focus-ring must be none or visible"; return false; }
        }
        else
        {
            error = "unsupported property '" + name + "'";
            return false;
        }
        return true;
    }
}
}

namespace NLS::UI
{
std::optional<UIBoxShadow> NSSParser::ParseBoxShadow(std::string_view value)
{
    UIBoxShadow shadow;
    const auto text = Trim(value);
    if (text == "none")
        return shadow;

    // Leave the color intact so rgb() and rgba() can contain spaces.
    std::array<float*, 4> lengths{&shadow.offset.x, &shadow.offset.y, &shadow.blur, &shadow.spread};
    size_t start = 0;
    size_t count = 0;
    while (count < lengths.size())
    {
        const auto end = text.find_first_of(" \t\r\n", start);
        if (end == std::string::npos || !ParsePixels(text.substr(start, end - start), *lengths[count]))
            break;
        ++count;
        start = text.find_first_not_of(" \t\r\n", end);
        if (start == std::string::npos)
            return std::nullopt;
    }
    if (count < 2 || shadow.blur < 0.0f || !ParseColor(text.substr(start), shadow.color))
        return std::nullopt;
    return shadow;
}

void UIStyleRule::CollectVariables(NSSVariables& variables) const
{
    for (const auto& declaration : declarations)
        if (declaration.name.starts_with("--"))
            variables[declaration.name] = declaration.value;
}

void UIStyleRule::Apply(const NSSVariables& variables, UIStyle* style, UILayoutParams* layout) const
{
    const auto apply = [&](const UIStylePatch& resolved)
    {
        if (style)
            resolved.ApplyTo(*style);
        if (layout)
            resolved.ApplyTo(*layout);
    };
    if (declarations.empty())
    {
        apply(patch);
        return;
    }
    UIStylePatch resolved;
    std::vector<std::string> active;
    std::string error;
    for (const auto& declaration : declarations)
    {
        if (declaration.name.starts_with("--"))
            continue;
        auto value = declaration.value;
        if (SubstituteVariables(value, variables, defaults.get(), active))
            ApplyProperty(resolved, declaration.name, value, error);
    }
    apply(resolved);
}

namespace
{
using ImportHandler = std::function<bool(const std::string&, std::vector<UIStyleRule>&)>;

bool ScanSheet(std::string& clean, std::string& delimiters, size_t& position, std::string& error)
{
    // Keep offsets in the original file. Delimiters inside quoted strings and functions are data.
    delimiters = clean;
    char quote = 0;
    unsigned depth = 0;
    for (position = 0; position < clean.size(); ++position)
    {
        const char c = clean[position];
        if (quote)
        {
            delimiters[position] = ' ';
            if (c == '\\' && position + 1 < clean.size())
                delimiters[++position] = ' ';
            else if (c == quote)
                quote = 0;
            continue;
        }
        if (c == '/' && position + 1 < clean.size() && clean[position + 1] == '*')
        {
            const auto end = clean.find("*/", position + 2);
            if (end == std::string::npos)
            {
                error = "unterminated comment";
                return false;
            }
            std::fill_n(clean.begin() + position, end + 2 - position, ' ');
            std::fill_n(delimiters.begin() + position, end + 2 - position, ' ');
            position = end + 1;
            continue;
        }
        if (c == '"' || c == '\'')
            quote = c;
        if (c == '(')
            ++depth;
        if (depth || quote)
            delimiters[position] = ' ';
        if (c == ')')
        {
            if (!depth)
            {
                error = "unexpected closing parenthesis";
                return false;
            }
            --depth;
        }
    }
    if (quote || depth)
    {
        error = quote ? "unterminated string" : "unterminated function";
        return false;
    }
    return true;
}

std::optional<UIStyleSheet> ParseSheet(std::string_view text, std::vector<UIStyleDiagnostic>* diagnostics,
                                       const NSSVariables* inheritedVariables, const std::string& origin, const ImportHandler& importSheet)
{
    size_t position = 0;
    const auto report = [&](const std::string& message)
    {
        if (!diagnostics)
            return;
        const auto prefix = text.substr(0, position);
        const auto line = std::count(prefix.begin(), prefix.end(), '\n') + 1;
        const auto column = prefix.size() - prefix.rfind('\n');
        diagnostics->push_back({origin + ":" + std::to_string(line) + ":" + std::to_string(column), message, true});
    };
    if (text.starts_with("\xEF\xBB\xBF"))
        text.remove_prefix(3);
    std::string clean(text);
    std::string delimiters;
    std::string error;
    if (!ScanSheet(clean, delimiters, position, error))
    {
        report(error);
        return std::nullopt;
    }
    std::vector<UIStyleRule> rules;
    std::unordered_map<std::string, std::string> variables;
    if (inheritedVariables != nullptr)
        variables = *inheritedVariables;
    const auto defaults = inheritedVariables ? std::make_shared<const NSSVariables>(*inheritedVariables) : nullptr;
    uint32_t sourceOrder = 0u;
    size_t cursor = 0u;
    while ((cursor = clean.find_first_not_of(" \r\n\t", cursor)) != std::string::npos && clean.compare(cursor, 7, "@import") == 0)
    {
        position = cursor;
        const auto end = delimiters.find(';', cursor);
        std::string path;
        if (end == std::string::npos || !ParseAssetPath(clean.substr(cursor + 7, end - cursor - 7), path))
        {
            report("expected @import followed by a quoted path or url() and a semicolon");
            return std::nullopt;
        }
        if (!importSheet || !importSheet(path, rules))
        {
            report("cannot resolve import: " + path);
            return std::nullopt;
        }
        sourceOrder = static_cast<uint32_t>(rules.size());
        cursor = end + 1;
    }

    while (cursor < clean.size())
    {
        cursor = clean.find_first_not_of(" \t\r\n", cursor);
        if (cursor == std::string::npos)
            break;
        position = cursor;
        const auto open = delimiters.find_first_of("{};@", cursor);
        if (open == std::string::npos || delimiters[open] != '{')
        {
            report("expected selector and rule body; imports must precede rules");
            return std::nullopt;
        }
        const auto close = delimiters.find('}', open + 1u);
        if (close == std::string::npos)
        {
            report("unterminated rule");
            return std::nullopt;
        }

        const auto selectorOffset = cursor;
        const auto selectorText = Trim(clean.substr(cursor, open - cursor));
        const auto body = clean.substr(open + 1u, close - open - 1u);
        cursor = close + 1u;
        if (selectorText.empty())
        {
            report("missing selector");
            return std::nullopt;
        }
        const auto bodyDelimiters = std::string_view(delimiters).substr(open + 1, close - open - 1);

        std::vector<std::string> selectors;
        size_t selectorStart = 0u;
        while (selectorStart <= selectorText.size())
        {
            const auto comma = selectorText.find(',', selectorStart);
            if (comma == std::string::npos)
            {
                selectors.push_back(Trim(selectorText.substr(selectorStart)));
                break;
            }
            selectors.push_back(Trim(selectorText.substr(selectorStart, comma - selectorStart)));
            selectorStart = comma + 1u;
        }

        UIStylePatch patch;
        bool patchValid = true;
        bool scoped = false;
        std::vector<NSSDeclaration> declarations;
        size_t propertyStart = 0u;
        while (propertyStart < body.size())
        {
            position = open + 1 + propertyStart;
            const auto semicolon = bodyDelimiters.find(';', propertyStart);
            const auto declaration = Trim(body.substr(propertyStart,
                                                      semicolon == std::string::npos ? body.size() - propertyStart : semicolon - propertyStart));
            propertyStart = semicolon == std::string::npos ? body.size() : semicolon + 1u;
            if (declaration.empty())
                continue;
            const auto colon = declaration.find(':');
            if (colon == std::string::npos)
            {
                report("invalid declaration '" + declaration + "'");
                patchValid = false;
                continue;
            }
            const auto name = Trim(declaration.substr(0u, colon));
            std::string value = Trim(declaration.substr(colon + 1u));
            declarations.push_back({name, value});
            if (name.size() > 2u && name.starts_with("--"))
            {
                scoped = true;
                variables[name] = value;
                continue;
            }
            std::string error;
            if (value.find("var(") != std::string::npos)
            {
                scoped = true;
                // A value may be supplied by another sheet or a matching ancestor at application time.
                std::vector<std::string> active;
                if (SubstituteVariables(value, variables, nullptr, active))
                    ApplyProperty(patch, name, value, error);
                continue;
            }
            if (!ApplyProperty(patch, name, value, error))
            {
                report(error);
                patchValid = false;
            }
        }

        if (!patchValid)
            continue;

        for (const auto& selectorName : selectors)
        {
            position = selectorOffset;
            UIStyleSelector selector;
            std::string error;
            if (!ParseSelector(selectorName, selector, error))
            {
                report(error);
                continue;
            }
            UIStyleRule rule{selector, patch, sourceOrder++};
            if (scoped)
            {
                rule.declarations = declarations;
                rule.defaults = defaults;
            }
            rules.push_back(std::move(rule));
        }
    }

    return UIStyleSheet::FromRules(std::move(rules), std::move(variables));
}
} // namespace

std::optional<UIStyleSheet> NSSParser::Parse(std::string_view text, std::vector<UIStyleDiagnostic>* diagnostics,
                                             const NSSVariables* inheritedVariables)
{
    return ParseSheet(text, diagnostics, inheritedVariables, "nss", {});
}

std::optional<UIStyleRule> NSSParser::ParseInline(std::string_view declarations, std::vector<UIStyleDiagnostic>* diagnostics)
{
    std::vector<UIStyleDiagnostic> issues;
    const auto parsed = ParseSheet(".inline{" + std::string(declarations) + "}", &issues, nullptr, "style", {});
    if (parsed && issues.empty() && parsed->GetRules().size() == 1)
    {
        auto rule = parsed->GetRules().front();
        rule.selector = {};
        return rule;
    }
    if (diagnostics)
    {
        if (issues.empty())
            issues.push_back({"style", "expected declarations without a selector", true});
        diagnostics->insert(diagnostics->end(), issues.begin(), issues.end());
    }
    return std::nullopt;
}

std::optional<UIStyleSheet> NSSParser::ParseFile(const std::filesystem::path& path,
                                                 std::vector<UIStyleDiagnostic>* diagnostics, const ImportPolicy& allowImport)
{
    std::vector<std::filesystem::path> stack;
    const auto load = [&](const auto& self, const std::filesystem::path& file) -> std::optional<UIStyleSheet>
    {
        const auto fail = [&](std::string reason) -> std::optional<UIStyleSheet>
        {
            if (diagnostics)
                diagnostics->push_back({file.generic_string(), std::move(reason), true});
            return std::nullopt;
        };
        std::error_code ec;
        const auto canonical = std::filesystem::canonical(file, ec);
        if (ec)
            return fail("style sheet not found");
        if (stack.size() >= 64 || std::find(stack.begin(), stack.end(), canonical) != stack.end())
            return fail("cyclic or excessively deep NSS import");
        if (!stack.empty() && allowImport && !allowImport(canonical))
            return fail("import rejected by the asset resolver");
        std::ifstream input(canonical, std::ios::binary);
        if (!input)
            return fail("could not open style sheet");
        std::ostringstream contents;
        contents << input.rdbuf();
        stack.push_back(canonical);
        const auto importSheet = [&](const std::string& source, std::vector<UIStyleRule>& rules)
        {
            const std::filesystem::path relative(source);
            if (relative.has_root_path() || (relative.extension() != ".nss" && relative.extension() != ".style"))
                return false;
            const auto sheet = self(self, canonical.parent_path() / relative);
            if (!sheet)
                return false;
            for (const auto& rule : sheet->GetRules())
            {
                const auto order = static_cast<uint32_t>(rules.size());
                rules.push_back(rule);
                rules.back().sourceOrder = order;
            }
            return true;
        };
        std::vector<UIStyleDiagnostic> issues;
        auto result = ParseSheet(contents.str(), &issues, nullptr, canonical.generic_string(), importSheet);
        stack.pop_back();
        if (diagnostics)
            diagnostics->insert(diagnostics->end(), issues.begin(), issues.end());
        if (!issues.empty())
            return std::nullopt;
        return result;
    };
    return load(load, path);
}
} // namespace NLS::UI
