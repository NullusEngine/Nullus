#include "UI/Documents/VisualTreeAssetCodec.h"

#include "UI/Documents/NxmlAttributeParser.h"
#include "UI/Styling/NSSWriter.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdlib>
#include <cmath>
#include <istream>
#include <sstream>
#include <string>
#include <vector>

namespace NLS::UI
{
namespace
{
    constexpr std::string_view kMagic = "NLSVTA1";

    std::string Quote(std::string_view value)
    {
        std::string result = "\"";
        for (const char character : value)
        {
            switch (character)
            {
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            case '"': result += "\\\""; break;
            case '\\': result += "\\\\"; break;
            default: result.push_back(character); break;
            }
        }
        result.push_back('"');
        return result;
    }

    template<typename T>
    std::string Number(const T value)
    {
        char buffer[64];
        const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
        return std::string(buffer, result.ptr);
    }

    std::string Vector(const Maths::Vector2& value)
    {
        return Number(value.x) + "," + Number(value.y);
    }

    std::string Color(const Maths::Color& value)
    {
        return Number(value.r) + "," + Number(value.g) + "," + Number(value.b) + "," + Number(value.a);
    }

    std::string LayoutModeText(const UILayoutMode mode)
    {
        switch (mode)
        {
        case UILayoutMode::Stack: return "Stack";
        case UILayoutMode::Flex: return "Flex";
        case UILayoutMode::Grid: return "Grid";
        case UILayoutMode::Overlay: return "Overlay";
        case UILayoutMode::Scroll: return "Scroll";
        default: return "Absolute";
        }
    }

    void WriteLayout(std::ostringstream& output, const UILayoutParams& layout)
    {
        output << "layout mode " << Quote(LayoutModeText(layout.mode)) << '\n';
        output << "layout direction " << Quote(layout.direction == UIStackDirection::Horizontal ? "Horizontal" : "Vertical") << '\n';
        for (const auto& [name, value] : std::initializer_list<std::pair<const char*, std::string>> {
            { "size", Vector(layout.size) },
            { "offsetmin", Vector(layout.offsetMin) },
            { "offsetmax", Vector(layout.offsetMax) },
            { "margin", Vector(layout.margin) },
            { "padding", Vector(layout.padding) },
            { "anchormin", Vector(layout.anchorMin) },
            { "anchormax", Vector(layout.anchorMax) },
            { "pivot", Vector(layout.pivot) },
            { "minsize", Vector(layout.minSize) },
            { "maxsize", Vector(layout.maxSize) },
            { "spacing", Number(layout.spacing) },
            { "flexgrow", Number(layout.flexGrow) },
            { "flexshrink", Number(layout.flexShrink) },
            { "aspectratio", Number(layout.aspectRatio) },
        })
            output << "layout " << name << ' ' << Quote(value) << '\n';
        output << "layout clipchildren " << (layout.clipChildren ? "true" : "false") << '\n';
        output << "layout gridcolumns " << layout.gridColumns << '\n';
        static constexpr const char* alignment[] = {"Start", "Center", "End", "Stretch"};
        output << "layout align " << alignment[static_cast<size_t>(layout.align)] << '\n';
    }

    void WriteStyle(std::ostringstream& output, const UIStyle& style)
    {
        output << "style backgroundcolor " << Quote(Color(style.backgroundColor)) << '\n';
        if (style.colorSpecified)
            output << "style color " << Quote(Color(style.color)) << '\n';
        output << "style opacity " << Quote(Number(style.opacity)) << '\n';
        output << "style cornerradius " << Quote(Number(style.cornerRadius)) << '\n';
        if (style.boxShadow != UIBoxShadow{})
            output << "style boxshadow " << Quote(NSSWriter::WriteBoxShadow(style.boxShadow)) << '\n';
        output << "style borderwidth " << Quote(Number(style.borderWidth)) << '\n';
        output << "style bordercolor " << Quote(Color(style.borderColor)) << '\n';
        output << "style visible " << (style.visible ? "true" : "false") << '\n';
        output << "style enabled " << (style.enabled ? "true" : "false") << '\n';
        if (style.interactiveSpecified)
            output << "style interactive " << (style.interactive ? "true" : "false") << '\n';
    }

    void WriteValue(std::ostringstream& output, const NxmlAttributeValue& value)
    {
        if (const auto* boolean = std::get_if<bool>(&value))
            output << "b " << (*boolean ? "1" : "0");
        else if (const auto* integer = std::get_if<int64_t>(&value))
            output << "i " << *integer;
        else if (const auto* unsignedInteger = std::get_if<uint64_t>(&value))
            output << "u " << *unsignedInteger;
        else if (const auto* real = std::get_if<double>(&value))
            output << "d " << Number(*real);
        else
            output << "s " << Quote(std::get<std::string>(value));
    }

    void WriteNode(std::ostringstream& output, const VisualElementAsset& node)
    {
        output << "node " << Quote(node.xmlType) << ' ' << Quote(node.nodeGuid.ToString()) << '\n';
        output << "name " << Quote(node.name) << '\n';
        if (!node.text.empty() || std::find(node.authoredAttributes.begin(), node.authoredAttributes.end(), "text") != node.authoredAttributes.end())
            output << "text " << Quote(node.text) << '\n';
        for (const auto& name : node.authoredAttributes)
            output << "authored " << Quote(name) << '\n';
        for (const auto& className : node.classes)
            output << "class " << Quote(className) << '\n';
        if (!node.templateSource.empty())
            output << "template " << Quote(node.templateSource) << '\n';
        if (node.templateExpanded)
            output << "template-expanded 1\n";
        for (const auto& attribute : node.templateOverrides)
        {
            output << "override " << Quote(attribute.name) << ' ';
            WriteValue(output, attribute.value);
            output << '\n';
        }
        for (const auto& attribute : node.attributes)
        {
            output << "attr " << Quote(attribute.name) << ' ';
            WriteValue(output, attribute.value);
            output << '\n';
        }
        if (node.hasLayout)
            WriteLayout(output, node.layout);
        if (node.hasStyle)
            WriteStyle(output, node.style);
        if (node.requiresRenderTarget)
            output << "render-target 1\n";
        if (node.focusableSpecified)
            output << "focusable " << (node.focusable ? '1' : '0') << '\n';
        if (node.pickingModeSpecified)
            output << "picking-mode " << node.pickingMode << '\n';
        if (node.tabIndexSpecified)
            output << "tabindex " << node.tabIndex << '\n';
        if (!node.tooltip.empty())
            output << "tooltip " << Quote(node.tooltip) << '\n';
        if (!node.bindingPath.empty())
            output << "binding-path " << Quote(node.bindingPath) << '\n';
        if (!node.texture.IsNull() || node.textureId != 0u || node.textureGeneration != 0u)
            output << "texture " << Quote(node.texture.GetAssetIdString()) << ' '
                << Quote(node.texture.GetSubAssetKey()) << ' '
                << Quote(node.texture.GetResourcePath()) << ' '
                << node.textureId << ' ' << node.textureGeneration << '\n';
        if (!node.font.IsNull() || node.fontAssetId != 0u || node.fontPixelSize != 16u)
            output << "fontref " << Quote(node.font.GetAssetIdString()) << ' '
                << Quote(node.font.GetSubAssetKey()) << ' '
                << Quote(node.font.GetResourcePath()) << ' ' << node.fontAssetId << ' ' << node.fontPixelSize << '\n';
        if (node.hasNineSlice)
            output << "nine " << Number(node.nineSlice.left) << ' ' << Number(node.nineSlice.top) << ' '
                << Number(node.nineSlice.right) << ' ' << Number(node.nineSlice.bottom) << '\n';
        if (node.value.has_value())
            output << "value " << Number(*node.value) << '\n';
        if (node.checked.has_value())
            output << "checked " << (*node.checked ? "1" : "0") << '\n';
        if (node.selected.has_value())
            output << "selected " << *node.selected << '\n';
        if (node.passwordModeSpecified)
            output << "password " << (node.passwordMode ? "1" : "0") << '\n';
        output << "children " << node.children.size() << '\n';
        for (const auto& child : node.children)
            WriteNode(output, *child);
        output << "end\n";
    }

    bool Split(const std::string& line, std::vector<std::string>& tokens)
    {
        tokens.clear();
        size_t index = 0u;
        while (index < line.size())
        {
            while (index < line.size() && std::isspace(static_cast<unsigned char>(line[index])))
                ++index;
            if (index == line.size())
                break;
            if (line[index] == '"')
            {
                ++index;
                std::string token;
                while (index < line.size())
                {
                    if (line[index] == '\\' && index + 1u < line.size())
                    {
                        const auto escaped = line[index + 1u];
                        token.push_back(escaped == 'n' ? '\n' : escaped == 'r' ? '\r' : escaped);
                        index += 2u;
                        continue;
                    }
                    if (line[index] == '"')
                        break;
                    token.push_back(line[index++]);
                }
                if (index >= line.size())
                    return false;
                ++index;
                tokens.push_back(std::move(token));
                continue;
            }
            const auto start = index;
            while (index < line.size() && !std::isspace(static_cast<unsigned char>(line[index])))
                ++index;
            tokens.push_back(line.substr(start, index - start));
        }
        return true;
    }

    bool ParseFloat(const std::string& text, float& value)
    {
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        return result.ec == std::errc() && result.ptr == text.data() + text.size();
    }

    bool ParseBool(const std::string& text, bool& value)
    {
        if (text == "1" || text == "true") { value = true; return true; }
        if (text == "0" || text == "false") { value = false; return true; }
        return false;
    }

    bool ReadNode(std::istream& input, VisualElementAsset& node)
    {
        std::string line;
        while (std::getline(input, line))
        {
            std::vector<std::string> tokens;
            if (!Split(line, tokens))
                return false;
            if (tokens.empty())
                continue;
            const auto key = tokens[0];
            if (key == "node")
            {
                if (tokens.size() < 3u)
                    return false;
                node.xmlType = tokens[1];
                node.type = node.xmlType == "VisualElement" ? UIElementType::Panel
                    : node.xmlType == "Label" ? UIElementType::Text : ElementTypeFromString(node.xmlType);
                node.nodeGuid = NLS::Guid::TryParse(tokens[2]).value_or(NLS::Guid::Empty());
            }
            else if (key == "name" && tokens.size() >= 2u)
                node.name = tokens[1];
            else if (key == "text" && tokens.size() >= 2u)
                node.text = tokens[1];
            else if (key == "authored" && tokens.size() == 2u)
                node.authoredAttributes.push_back(tokens[1]);
            else if (key == "class" && tokens.size() >= 2u)
                node.classes.push_back(tokens[1]);
            else if (key == "render-target" && tokens.size() == 2u)
            {
                if (!ParseBool(tokens[1], node.requiresRenderTarget))
                    return false;
            }
            else if (key == "focusable" && tokens.size() == 2u)
            {
                if (!ParseBool(tokens[1], node.focusable))
                    return false;
                node.focusableSpecified = true;
            }
            else if ((key == "picking-mode" || key == "tabindex") && tokens.size() == 2u)
            {
                const auto& token = tokens[1];
                auto& value = key == "picking-mode" ? node.pickingMode : node.tabIndex;
                const auto parsed = std::from_chars(token.data(), token.data() + token.size(), value);
                if (parsed.ec != std::errc() || parsed.ptr != token.data() + token.size())
                    return false;
                if (key == "picking-mode")
                {
                    if (value < 0 || value > 1)
                        return false;
                    node.pickingModeSpecified = true;
                }
                else
                    node.tabIndexSpecified = true;
            }
            else if (key == "tooltip" && tokens.size() == 2u)
                node.tooltip = tokens[1];
            else if (key == "binding-path" && tokens.size() == 2u)
                node.bindingPath = tokens[1];
            else if (key == "template" && tokens.size() >= 2u)
                node.templateSource = tokens[1];
            else if (key == "template-expanded" && tokens.size() == 2u)
            {
                if (!ParseBool(tokens[1], node.templateExpanded))
                    return false;
            }
            else if (key == "override" && tokens.size() >= 3u)
            {
                NxmlAttribute attribute;
                attribute.name = tokens[1];
                const auto kind = tokens[2];
                const auto valueText = tokens.size() >= 4u ? tokens[3] : std::string {};
                if (kind == "s") attribute.value = valueText;
                else if (kind == "b") { bool value{}; if (!ParseBool(valueText, value)) return false; attribute.value = value; }
                else if (kind == "i") { int64_t value{}; if (std::from_chars(valueText.data(), valueText.data() + valueText.size(), value).ec != std::errc()) return false; attribute.value = value; }
                else if (kind == "u") { uint64_t value{}; if (std::from_chars(valueText.data(), valueText.data() + valueText.size(), value).ec != std::errc()) return false; attribute.value = value; }
                else if (kind == "d") { double value{}; if (std::from_chars(valueText.data(), valueText.data() + valueText.size(), value).ec != std::errc()) return false; attribute.value = value; }
                else return false;
                node.templateOverrides.push_back(std::move(attribute));
            }
            else if (key == "attr" && tokens.size() >= 3u)
            {
                NxmlAttribute attribute;
                attribute.name = tokens[1];
                const auto kind = tokens[2];
                const auto valueText = tokens.size() >= 4u ? tokens[3] : std::string {};
                if (kind == "s")
                    attribute.value = valueText;
                else if (kind == "b")
                {
                    bool value = false;
                    if (!ParseBool(valueText, value)) return false;
                    attribute.value = value;
                }
                else if (kind == "i")
                {
                    int64_t value = 0;
                    const auto result = std::from_chars(valueText.data(), valueText.data() + valueText.size(), value);
                    if (result.ec != std::errc()) return false;
                    attribute.value = value;
                }
                else if (kind == "u")
                {
                    uint64_t value = 0;
                    const auto result = std::from_chars(valueText.data(), valueText.data() + valueText.size(), value);
                    if (result.ec != std::errc()) return false;
                    attribute.value = value;
                }
                else if (kind == "d")
                {
                    double value = 0;
                    const auto result = std::from_chars(valueText.data(), valueText.data() + valueText.size(), value);
                    if (result.ec != std::errc()) return false;
                    attribute.value = value;
                }
                else return false;
                node.attributes.push_back(std::move(attribute));
            }
            else if (key == "layout" && tokens.size() >= 3u)
            {
                if (!ApplyNxmlLayoutAttribute(node.layout, tokens[1], tokens[2]))
                    return false;
                node.hasLayout = true;
            }
            else if (key == "style" && tokens.size() >= 3u)
            {
                if (!ApplyNxmlStyleAttribute(node.style, tokens[1], tokens[2]))
                    return false;
                node.hasStyle = true;
            }
            else if (key == "texture" && tokens.size() >= 5u)
            {
                node.texture.SetAssetIdString(tokens[1]);
                node.texture.SetSubAssetKey(tokens[2]);
                node.texture.SetResourcePath(tokens[3]);
                node.textureId = std::strtoull(tokens[4].c_str(), nullptr, 10);
                if (tokens.size() >= 6u)
                    node.textureGeneration = static_cast<uint32_t>(std::strtoul(tokens[5].c_str(), nullptr, 10));
            }
            else if (key == "fontref" && tokens.size() >= 5u)
            {
                node.font.SetAssetIdString(tokens[1]);
                node.font.SetSubAssetKey(tokens[2]);
                node.font.SetResourcePath(tokens[3]);
                node.fontAssetId = std::strtoull(tokens[4].c_str(), nullptr, 10);
                if (tokens.size() >= 6u)
                {
                    const auto& size = tokens[5];
                    const auto parsed = std::from_chars(size.data(), size.data() + size.size(), node.fontPixelSize);
                    if (parsed.ec != std::errc() || parsed.ptr != size.data() + size.size() ||
                        node.fontPixelSize < 1u || node.fontPixelSize > 65535u)
                        return false;
                }
            }
            else if (key == "nine" && tokens.size() >= 5u)
            {
                if (!ParseFloat(tokens[1], node.nineSlice.left) ||
                    !ParseFloat(tokens[2], node.nineSlice.top) ||
                    !ParseFloat(tokens[3], node.nineSlice.right) ||
                    !ParseFloat(tokens[4], node.nineSlice.bottom))
                    return false;
                node.hasNineSlice = true;
            }
            else if (key == "value" && tokens.size() >= 2u)
            {
                double value = 0;
                const auto result = std::from_chars(tokens[1].data(), tokens[1].data() + tokens[1].size(), value);
                if (result.ec != std::errc()) return false;
                node.value = value;
            }
            else if (key == "checked" && tokens.size() >= 2u)
            {
                bool value = false;
                if (!ParseBool(tokens[1], value)) return false;
                node.checked = value;
            }
            else if (key == "selected" && tokens.size() >= 2u)
            {
                int32_t value = 0;
                const auto result = std::from_chars(tokens[1].data(), tokens[1].data() + tokens[1].size(), value);
                if (result.ec != std::errc()) return false;
                node.selected = value;
            }
            else if (key == "password" && tokens.size() >= 2u)
            {
                bool value = false;
                if (!ParseBool(tokens[1], value)) return false;
                node.passwordMode = value;
                node.passwordModeSpecified = true;
            }
            else if (key == "children" && tokens.size() >= 2u)
            {
                const auto count = std::strtoull(tokens[1].c_str(), nullptr, 10);
                if (count > 100000u)
                    return false;
                node.children.reserve(count);
                for (uint64_t index = 0u; index < count; ++index)
                {
                    auto child = std::make_unique<VisualElementAsset>();
                    if (!ReadNode(input, *child))
                        return false;
                    node.children.push_back(std::move(child));
                }
            }
            else if (key == "end")
                return true;
        }
        return false;
    }
}

std::string VisualTreeAssetCodec::Encode(const VisualTreeAsset& asset)
{
    std::ostringstream output;
    output << kMagic << '\n';
    output << "version " << asset.GetVersion() << '\n';
    output << "doc " << Quote(asset.GetDocumentId().ToString()) << '\n';
    for (const auto& dependency : asset.GetDependencies())
        output << "dep " << Quote(dependency) << '\n';
    for (const auto& style : asset.GetStyleSheets())
        output << "sheet " << Quote(style) << '\n';
    for (const auto& templateSource : asset.GetTemplates())
        output << "template " << Quote(templateSource) << '\n';
    if (asset.GetRoot() != nullptr)
        WriteNode(output, *asset.GetRoot());
    output << "done\n";
    return output.str();
}

std::optional<VisualTreeAsset> VisualTreeAssetCodec::Decode(const std::string_view payload)
{
    std::istringstream input{std::string(payload)};
    std::string line;
    if (!std::getline(input, line) || line != kMagic)
        return std::nullopt;

    VisualTreeAsset asset;
    std::unique_ptr<VisualElementAsset> root;
    while (std::getline(input, line))
    {
        std::vector<std::string> tokens;
        if (!Split(line, tokens) || tokens.empty())
            continue;
        if (tokens[0] == "version" && tokens.size() >= 2u)
            asset.SetVersion(static_cast<uint32_t>(std::strtoul(tokens[1].c_str(), nullptr, 10)));
        else if (tokens[0] == "doc" && tokens.size() >= 2u)
            asset.SetDocumentId(NLS::Guid::TryParse(tokens[1]).value_or(NLS::Guid::Empty()));
        else if (tokens[0] == "dep" && tokens.size() >= 2u)
        {
            auto values = asset.GetDependencies();
            values.push_back(tokens[1]);
            asset.SetDependencies(std::move(values));
        }
        else if (tokens[0] == "sheet" && tokens.size() >= 2u)
        {
            auto values = asset.GetStyleSheets();
            values.push_back(tokens[1]);
            asset.SetStyleSheets(std::move(values));
        }
        else if (tokens[0] == "template" && tokens.size() >= 2u)
        {
            auto values = asset.GetTemplates();
            values.push_back(tokens[1]);
            asset.SetTemplates(std::move(values));
        }
        else if (tokens[0] == "node")
        {
            root = std::make_unique<VisualElementAsset>();
            std::ostringstream nodeText;
            nodeText << line << '\n';
            while (std::getline(input, line))
                nodeText << line << '\n';
            std::istringstream nodeInput(nodeText.str());
            if (!ReadNode(nodeInput, *root))
                return std::nullopt;
        }
        else if (tokens[0] == "done")
            break;
    }
    if (root == nullptr)
        return std::nullopt;
    asset.SetRoot(std::move(root));
    return asset;
}
}
