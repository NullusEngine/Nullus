#include "UI/Documents/NxmlWriter.h"

#include "UI/Layout/UICommon.h"
#include "UI/Styling/NSSWriter.h"

#include <algorithm>
#include <charconv>
#include <variant>
#include "Common/ParseFloatingPoint.h"

namespace NLS::UI
{
namespace
{
    std::string Escape(std::string_view value)
    {
        std::string result;
        result.reserve(value.size());
        for (const char character : value)
        {
            switch (character)
            {
            case '&': result += "&amp;"; break;
            case '<': result += "&lt;"; break;
            case '>': result += "&gt;"; break;
            case '"': result += "&quot;"; break;
            case '\n': result += "&#10;"; break;
            case '\r': result += "&#13;"; break;
            case '\t': result += "&#9;"; break;
            default: result.push_back(character); break;
            }
        }
        return result;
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

    template<typename T>
    std::string Number(const T value)
    {
        if constexpr (std::is_floating_point_v<T>)
            return NLS::Base::FormatFloatingPoint(value);
        else
            return std::to_string(value);
    }

    std::string Vector(const Maths::Vector2& value)
    {
        return Number(value.x) + "," + Number(value.y);
    }

    std::string Color(const Maths::Color& value)
    {
        return Number(value.r) + "," + Number(value.g) + "," + Number(value.b) + "," + Number(value.a);
    }

    bool IsAuthored(const VisualElementAsset& node, std::string_view attribute)
    {
        return std::find(node.authoredAttributes.begin(), node.authoredAttributes.end(), attribute) !=
            node.authoredAttributes.end();
    }

    std::string AttributeValue(const NxmlAttributeValue& value)
    {
        if (const auto* text = std::get_if<std::string>(&value))
            return Escape(*text);
        if (const auto* boolean = std::get_if<bool>(&value))
            return *boolean ? "true" : "false";
        if (const auto* integer = std::get_if<int64_t>(&value))
            return std::to_string(*integer);
        if (const auto* unsignedInteger = std::get_if<uint64_t>(&value))
            return std::to_string(*unsignedInteger);
        if (const auto* real = std::get_if<double>(&value))
            return Number(*real);
        return {};
    }

    void Line(std::string& output, const int indent, const std::string& text)
    {
        output.append(static_cast<size_t>(std::max(indent, 0)) * 2u, ' ');
        output += text;
        output.push_back('\n');
    }

    void AppendElementAttributes(std::string& open, const VisualElementAsset& node)
    {
        if (!node.name.empty())
            open += " name=\"" + Escape(node.name) + "\"";
        if (!node.classes.empty())
        {
            std::string classes;
            for (const auto& className : node.classes)
            {
                if (!classes.empty())
                    classes.push_back(' ');
                classes += className;
            }
            open += " class=\"" + Escape(classes) + "\"";
        }
        if (node.nodeGuid != NLS::Guid::Empty())
            open += " node-guid=\"" + node.nodeGuid.ToString() + "\"";
        if (node.focusableSpecified)
            open += std::string(" focusable=\"") + (node.focusable ? "true" : "false") + "\"";
        if (node.pickingModeSpecified)
            open += std::string(" picking-mode=\"") + (node.pickingMode == 1 ? "Ignore" : "Position") + "\"";
        if (node.tabIndexSpecified)
            open += " tabindex=\"" + std::to_string(node.tabIndex) + "\"";
        if (!node.tooltip.empty())
            open += " tooltip=\"" + Escape(node.tooltip) + "\"";
        if (!node.bindingPath.empty())
            open += " binding-path=\"" + Escape(node.bindingPath) + "\"";
        if (node.requiresRenderTarget || IsAuthored(node, "render-target"))
            open += std::string(" render-target=\"") + (node.requiresRenderTarget ? "true" : "false") + "\"";
        if (node.passwordModeSpecified)
            open += " password-mode=\"" + std::string(node.passwordMode ? "true" : "false") + "\"";
        if (node.value.has_value())
            open += " value=\"" + Number(*node.value) + "\"";
        if (node.checked.has_value())
            open += " checked=\"" + std::string(*node.checked ? "true" : "false") + "\"";
        if (node.selected.has_value())
            open += " selected=\"" + std::to_string(*node.selected) + "\"";
        if (node.fontAssetId != 0u)
            open += " font-asset-id=\"" + std::to_string(node.fontAssetId) + "\"";
        if (node.fontPixelSize != 16u)
            open += " font-pixel-size=\"" + std::to_string(node.fontPixelSize) + "\"";
        if (node.textureId != 0u)
            open += " texture-id=\"" + std::to_string(node.textureId) + "\"";
        if (node.textureGeneration != 0u)
            open += " texture-generation=\"" + std::to_string(node.textureGeneration) + "\"";
        if (!node.text.empty() || IsAuthored(node, "text"))
            open += " text=\"" + Escape(node.text) + "\"";
        for (const auto& attribute : node.attributes)
        {
            if (attribute.name == "text" || attribute.name == "visible" || attribute.name == "enabled")
                continue;
            open += " " + attribute.name + "=\"" + AttributeValue(attribute.value) + "\"";
        }
        const auto add = [&open, &node](std::string_view name, const std::string& value, bool nonDefault)
        {
            if (nonDefault || IsAuthored(node, name))
                open += " " + std::string(name) + "=\"" + value + "\"";
        };
        if (node.hasLayout)
        {
            const UILayoutParams defaults;
            const auto& layout = node.layout;
            add("layout-mode", LayoutModeText(layout.mode), layout.mode != defaults.mode);
            add("layout-direction", layout.direction == UIStackDirection::Horizontal ? "Horizontal" : "Vertical",
                layout.direction != defaults.direction);
            constexpr const char* alignments[] = {"Start", "Center", "End", "Stretch"};
            add("layout-align", alignments[static_cast<size_t>(layout.align)], layout.align != defaults.align);
            add("layout-size", Vector(layout.size), layout.size != defaults.size);
            add("layout-anchor-min", Vector(layout.anchorMin), layout.anchorMin != defaults.anchorMin);
            add("layout-anchor-max", Vector(layout.anchorMax), layout.anchorMax != defaults.anchorMax);
            add("layout-pivot", Vector(layout.pivot), layout.pivot != defaults.pivot);
            add("layout-offset-min", Vector(layout.offsetMin), layout.offsetMin != defaults.offsetMin);
            add("layout-offset-max", Vector(layout.offsetMax), layout.offsetMax != defaults.offsetMax);
            add("layout-min-size", Vector(layout.minSize), layout.minSize != defaults.minSize);
            add("layout-max-size", Vector(layout.maxSize), layout.maxSize != defaults.maxSize);
            add("layout-margin", Vector(layout.margin), layout.margin != defaults.margin);
            add("layout-padding", Vector(layout.padding), layout.padding != defaults.padding);
            add("layout-spacing", Number(layout.spacing), layout.spacing != defaults.spacing);
            add("layout-flex-grow", Number(layout.flexGrow), layout.flexGrow != defaults.flexGrow);
            add("layout-flex-shrink", Number(layout.flexShrink), layout.flexShrink != defaults.flexShrink);
            add("layout-aspect-ratio", Number(layout.aspectRatio), layout.aspectRatio != defaults.aspectRatio);
            add("layout-grid-columns", Number(layout.gridColumns), layout.gridColumns != defaults.gridColumns);
            add("layout-clip-children", layout.clipChildren ? "true" : "false", layout.clipChildren);
            // Keep an explicitly authored layout even when its values equal runtime defaults.
            if (open.find(" layout-") == std::string::npos)
                open += " layout-mode=\"Absolute\"";
        }
        if (node.hasStyle)
        {
            const UIStyle defaults;
            const auto& style = node.style;
            add("style-background-color", Color(style.backgroundColor), style.backgroundColor != defaults.backgroundColor);
            add("style-color", Color(style.color), style.colorSpecified || style.color != defaults.color);
            add("style-border-color", Color(style.borderColor), style.borderColor != defaults.borderColor);
            add("style-border-width", Number(style.borderWidth), style.borderWidth != defaults.borderWidth);
            add("style-corner-radius", Number(style.cornerRadius), style.cornerRadius != defaults.cornerRadius);
            if (style.boxShadow != defaults.boxShadow || IsAuthored(node, "style-box-shadow"))
                add("style-box-shadow", NSSWriter::WriteBoxShadow(style.boxShadow), true);
            add("style-opacity", Number(style.opacity), style.opacity != defaults.opacity);
            add("style-visible", style.visible ? "true" : "false", !style.visible || IsAuthored(node, "visible"));
            add("style-enabled", style.enabled ? "true" : "false", !style.enabled || IsAuthored(node, "enabled"));
            add("style-interactive", style.interactive ? "true" : "false", style.interactiveSpecified);
            if (open.find(" style-") == std::string::npos)
                open += " style-opacity=\"1\"";
        }
    }

    void WriteNode(std::string& output, const VisualElementAsset& node, const int indent)
    {
        const bool isTemplate = node.xmlType == "TemplateContainer" && !node.templateSource.empty();
        const auto tag = isTemplate ? std::string("template") : "ui:" + node.xmlType;
        std::string open = "<" + tag;
        if (isTemplate)
        {
            open += " src=\"" + Escape(node.templateSource) + "\"";
            if (!node.name.empty())
                open += " name=\"" + Escape(node.name) + "\"";
            if (node.nodeGuid.IsValid())
                open += " node-guid=\"" + node.nodeGuid.ToString() + "\"";
            for (const auto& attribute : node.templateOverrides)
                open += " " + attribute.name + "=\"" + AttributeValue(attribute.value) + "\"";
        }
        else
        {
            AppendElementAttributes(open, node);
        }
        output.append(static_cast<size_t>(std::max(indent, 0)) * 2u, ' ');
        output += open;
        if (node.children.empty() && !node.hasNineSlice && node.texture.IsNull() && node.font.IsNull())
        {
            output += " />\n";
            return;
        }
        output += ">\n";
        if (!node.texture.IsNull())
        {
            std::string line = "<texture";
            if (!node.texture.GetAssetIdString().empty())
                line += " asset-id=\"" + Escape(node.texture.GetAssetIdString()) + "\"";
            if (!node.texture.GetSubAssetKey().empty())
                line += " sub-asset-key=\"" + Escape(node.texture.GetSubAssetKey()) + "\"";
            if (!node.texture.GetResourcePath().empty())
                line += " path=\"" + Escape(node.texture.GetResourcePath()) + "\"";
            line += " />";
            Line(output, indent + 1, line);
        }
        if (!node.font.IsNull())
        {
            std::string line = "<font";
            if (!node.font.GetAssetIdString().empty())
                line += " asset-id=\"" + Escape(node.font.GetAssetIdString()) + "\"";
            if (!node.font.GetSubAssetKey().empty())
                line += " sub-asset-key=\"" + Escape(node.font.GetSubAssetKey()) + "\"";
            if (!node.font.GetResourcePath().empty())
                line += " path=\"" + Escape(node.font.GetResourcePath()) + "\"";
            line += " />";
            Line(output, indent + 1, line);
        }
        if (node.hasNineSlice)
        {
            Line(output, indent + 1,
                "<nine-slice left=\"" + Number(node.nineSlice.left) +
                "\" top=\"" + Number(node.nineSlice.top) +
                "\" right=\"" + Number(node.nineSlice.right) +
                "\" bottom=\"" + Number(node.nineSlice.bottom) + "\" />");
        }
        for (const auto& child : node.children)
            WriteNode(output, *child, indent + 1);
        output.append(static_cast<size_t>(std::max(indent, 0)) * 2u, ' ');
        output += "</" + tag + ">\n";
    }
}

NLS_UI_API std::string NxmlWriter::Write(const VisualTreeAsset& asset, const int indent, const bool xmlDeclaration)
{
    if (asset.GetRoot() == nullptr)
        return {};
    std::string output;
    if (xmlDeclaration)
        output += "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
    output += "<?visual-tree-asset version=\"" + std::to_string(asset.GetVersion()) + "\"";
    if (asset.GetDocumentId() != NLS::Guid::Empty())
        output += " document-id=\"" + asset.GetDocumentId().ToString() + "\"";
    output += "?>\n";
    output += "<NXML xmlns:ui=\"nullus:ui\">\n";
    for (const auto& dependency : asset.GetDependencies())
        Line(output, 1, "<dependency src=\"" + Escape(dependency) + "\" />");
    for (const auto& style : asset.GetStyleSheets())
        Line(output, 1, "<style src=\"" + Escape(style) + "\" />");
    // Metadata lives beside the visual root. Template elements inside the tree
    // are authored instances and must appear only once.
    for (const auto& templateSource : asset.GetTemplates())
        Line(output, 1, "<template src=\"" + Escape(templateSource) + "\" />");
    WriteNode(output, *asset.GetRoot(), 1);
    output += "</NXML>\n";
    return output;
}
}
