#include "UI/Styling/NSSWriter.h"

#include "UI/Layout/UICommon.h"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace NLS::UI
{
namespace
{
    std::string Number(const float value)
    {
        std::ostringstream output;
        output << std::setprecision(8) << value;
        std::string text = output.str();
        if (text.find('.') != std::string::npos)
        {
            while (!text.empty() && text.back() == '0')
                text.pop_back();
            if (!text.empty() && text.back() == '.')
                text.pop_back();
        }
        return text;
    }

    std::string ColorText(const NLS::Maths::Color& color)
    {
        std::ostringstream output;
        output << '#';
        for (const float channel : { color.r, color.g, color.b, color.a })
        {
            const uint32_t byte = static_cast<uint32_t>((std::clamp)(channel, 0.0f, 1.0f) * 255.0f + 0.5f);
            output << std::hex << std::uppercase << std::setw(2) << std::setfill('0') << byte;
        }
        return output.str();
    }

    void Property(std::ostringstream& output, const std::string_view name, const std::string& value)
    {
        output << "    " << name << ": " << value << ";\n";
    }

    const char* FontStyleText(const UIFontStyle value)
    {
        switch (value)
        {
        case UIFontStyle::Bold: return "bold";
        case UIFontStyle::Italic: return "italic";
        case UIFontStyle::BoldItalic: return "bold-and-italic";
        default: return "normal";
        }
    }

    const char* TextAlignText(const UITextAlign value)
    {
        switch (value)
        {
        case UITextAlign::Center: return "center";
        case UITextAlign::Right: return "right";
        default: return "left";
        }
    }

    const char* TextOverflowText(const UITextOverflow value)
    {
        switch (value)
        {
        case UITextOverflow::Ellipsis: return "ellipsis";
        default: return "clip";
        }
    }

    const char* WhiteSpaceText(const UITextWhiteSpace value)
    {
        return value == UITextWhiteSpace::NoWrap ? "nowrap" : "normal";
    }

    const char* JustifyText(const UIJustify value)
    {
        switch (value)
        {
        case UIJustify::Center: return "center";
        case UIJustify::End: return "flex-end";
        case UIJustify::SpaceBetween: return "space-between";
        case UIJustify::SpaceAround: return "space-around";
        default: return "flex-start";
        }
    }

    const char* AlignText(const UIAlign value)
    {
        switch (value)
        {
        case UIAlign::Center: return "center";
        case UIAlign::End: return "flex-end";
        case UIAlign::Stretch: return "stretch";
        default: return "flex-start";
        }
    }

    const char* AlignSelfText(const UIAlignSelf value)
    {
        switch (value)
        {
        case UIAlignSelf::Center: return "center";
        case UIAlignSelf::End: return "flex-end";
        case UIAlignSelf::Stretch: return "stretch";
        case UIAlignSelf::Start: return "flex-start";
        default: return "auto";
        }
    }

    const char* DisplayText(const UIDisplay value) { return value == UIDisplay::None ? "none" : "flex"; }
    const char* OverflowText(const UIOverflow value)
    {
        switch (value)
        {
        case UIOverflow::Hidden: return "hidden";
        case UIOverflow::Scroll: return "scroll";
        default: return "visible";
        }
    }
    const char* PositionText(const UIPositionType value) { return value == UIPositionType::Absolute ? "absolute" : "relative"; }
    const char* WrapText(const UIFlexWrap value) { return value == UIFlexWrap::Wrap ? "wrap" : "nowrap"; }
    const char* DirectionText(const UIStackDirection value) { return value == UIStackDirection::Horizontal ? "row" : "column"; }

    std::string SelectorPartText(const UIStyleSelectorPart& part)
    {
        std::string text;
        if (part.wildcard)
            text += "*";
        else if (part.type.has_value())
            text += ToString(*part.type);
        if (!part.id.empty())
            text += "#" + part.id;
        for (const auto& className : part.classes)
            text += "." + className;

        const auto stateText = [&text](const uint32_t mask, const uint32_t flag, const char* name)
        {
            if ((mask & flag) != 0u)
            {
                text += ":";
                text += name;
            }
        };
        stateText(part.requiredStateMask, static_cast<uint32_t>(UIStyleState::Hovered), "hover");
        stateText(part.requiredStateMask, static_cast<uint32_t>(UIStyleState::Pressed), "active");
        stateText(part.requiredStateMask, static_cast<uint32_t>(UIStyleState::Focused), "focus");
        stateText(part.requiredStateMask, static_cast<uint32_t>(UIStyleState::Disabled), "disabled");
        stateText(part.requiredStateMask, static_cast<uint32_t>(UIStyleState::Checked), "checked");
        stateText(part.requiredStateMask, static_cast<uint32_t>(UIStyleState::Selected), "selected");
        stateText(part.requiredStateMask, static_cast<uint32_t>(UIStyleState::Invalid), "invalid");
        stateText(part.negatedStateMask, static_cast<uint32_t>(UIStyleState::Disabled), "enabled");
        stateText(part.negatedStateMask, static_cast<uint32_t>(UIStyleState::Pressed), "inactive");
        if (part.rootOnly)
            text += ":root";
        return text;
    }

    std::string SelectorText(const UIStyleSelector& selector)
    {
        if (!selector.parts.empty())
        {
            std::string text;
            for (size_t index = 0u; index < selector.parts.size(); ++index)
            {
                if (index > 0u)
                {
                    const bool child = (index - 1u) < selector.combinators.size() &&
                        selector.combinators[index - 1u] == UIStyleCombinator::Child;
                    text += child ? " > " : " ";
                }
                text += SelectorPartText(selector.parts[index]);
            }
            return text;
        }

        // A selector built in code has the subject fields but no parts; write it as the one compound it is.
        UIStyleSelectorPart subject;
        subject.type = selector.type;
        subject.id = selector.id;
        if (!selector.className.empty())
            subject.classes.push_back(selector.className);
        for (const auto& className : selector.classNames)
            subject.classes.push_back(className);
        subject.requiredStateMask = selector.requiredStateMask;
        subject.negatedStateMask = selector.negatedStateMask;
        subject.rootOnly = selector.rootOnly;
        return SelectorPartText(subject);
    }

    void WritePatch(std::ostringstream& output, const UIStylePatch& patch)
    {
        if (patch.backgroundColor) Property(output, "background-color", ColorText(*patch.backgroundColor));
        if (patch.color) Property(output, "color", ColorText(*patch.color));
        if (patch.opacity) Property(output, "opacity", Number(*patch.opacity));
        if (patch.visible) Property(output, "visible", *patch.visible ? "true" : "false");
        if (patch.enabled) Property(output, "enabled", *patch.enabled ? "true" : "false");
        if (patch.interactive) Property(output, "interactive", *patch.interactive ? "true" : "false");
        if (patch.focusRingVisible) Property(output, "focus-ring", *patch.focusRingVisible ? "visible" : "none");
        if (patch.cornerRadius) Property(output, "corner-radius", Number(*patch.cornerRadius));
        if (patch.boxShadow)
            Property(output, "box-shadow", NSSWriter::WriteBoxShadow(*patch.boxShadow));
        if (patch.cornerTopLeft) Property(output, "border-top-left-radius", Number(*patch.cornerTopLeft));
        if (patch.cornerTopRight) Property(output, "border-top-right-radius", Number(*patch.cornerTopRight));
        if (patch.cornerBottomRight) Property(output, "border-bottom-right-radius", Number(*patch.cornerBottomRight));
        if (patch.cornerBottomLeft) Property(output, "border-bottom-left-radius", Number(*patch.cornerBottomLeft));
        if (patch.borderWidth) Property(output, "border-width", Number(*patch.borderWidth));
        if (patch.borderColor) Property(output, "border-color", ColorText(*patch.borderColor));
        if (patch.borderTopColor) Property(output, "border-top-color", ColorText(*patch.borderTopColor));
        if (patch.borderRightColor) Property(output, "border-right-color", ColorText(*patch.borderRightColor));
        if (patch.borderBottomColor) Property(output, "border-bottom-color", ColorText(*patch.borderBottomColor));
        if (patch.borderLeftColor) Property(output, "border-left-color", ColorText(*patch.borderLeftColor));
        if (patch.borderTopWidth) Property(output, "border-top-width", Number(*patch.borderTopWidth));
        if (patch.borderRightWidth) Property(output, "border-right-width", Number(*patch.borderRightWidth));
        if (patch.borderBottomWidth) Property(output, "border-bottom-width", Number(*patch.borderBottomWidth));
        if (patch.borderLeftWidth) Property(output, "border-left-width", Number(*patch.borderLeftWidth));
        if (patch.backgroundImagePath) Property(output, "background-image", "url(\"" + *patch.backgroundImagePath + "\")");
        else if (patch.backgroundImageTextureId) Property(output, "background-image", std::to_string(*patch.backgroundImageTextureId));
        if (patch.backgroundImageTint) Property(output, "background-image-tint", ColorText(*patch.backgroundImageTint));
        if (patch.fontSize) Property(output, "font-size", std::to_string(*patch.fontSize));
        if (patch.fontWeight) Property(output, "font-weight", std::to_string(*patch.fontWeight));
        if (patch.fontFamily) Property(output, "font-family", *patch.fontFamily);
        if (patch.fontVariant) Property(output, "font-variant", *patch.fontVariant);
        if (patch.lineHeight) Property(output, "line-height", Number(*patch.lineHeight));
        if (patch.textIndent) Property(output, "text-indent", Number(*patch.textIndent));
        if (patch.textDecoration) Property(output, "text-decoration", *patch.textDecoration);
        if (patch.textTransform) Property(output, "text-transform", *patch.textTransform);
        if (patch.verticalAlign) Property(output, "vertical-align", *patch.verticalAlign);
        if (patch.zIndex) Property(output, "z-index", std::to_string(*patch.zIndex));
        if (patch.backgroundAttachment) Property(output, "background-attachment", *patch.backgroundAttachment);
        if (patch.borderStyle) Property(output, "border-style", *patch.borderStyle);
        if (patch.listStyle) Property(output, "list-style", *patch.listStyle);
        if (patch.listStyleImage) Property(output, "list-style-image", *patch.listStyleImage);
        if (patch.listStylePosition) Property(output, "list-style-position", *patch.listStylePosition);
        if (patch.listStyleType) Property(output, "list-style-type", *patch.listStyleType);
        if (patch.filter) Property(output, "filter", *patch.filter);
        if (patch.clip) Property(output, "clip", *patch.clip);
        if (patch.strokeDasharray) Property(output, "stroke-dasharray", *patch.strokeDasharray);
        if (patch.strokeDashoffset) Property(output, "stroke-dashoffset", Number(*patch.strokeDashoffset));
        if (patch.strokeWidth) Property(output, "stroke-width", Number(*patch.strokeWidth));
        if (patch.clear) Property(output, "clear", *patch.clear);
        if (patch.floatMode) Property(output, "float", *patch.floatMode);
        if (patch.pageBreakAfter) Property(output, "page-break-after", *patch.pageBreakAfter);
        if (patch.pageBreakBefore) Property(output, "page-break-before", *patch.pageBreakBefore);
        if (patch.size) Property(output, "size", *patch.size);
        if (patch.fontAssetPath) Property(output, "font-asset", "url(\"" + *patch.fontAssetPath + "\")");
        else if (patch.fontAssetId) Property(output, "font-asset", std::to_string(*patch.fontAssetId));
        if (patch.fontStyle) Property(output, "font-style", FontStyleText(*patch.fontStyle));
        if (patch.textAlign) Property(output, "text-align", TextAlignText(*patch.textAlign));
        if (patch.letterSpacing) Property(output, "letter-spacing", Number(*patch.letterSpacing));
        if (patch.wordSpacing) Property(output, "word-spacing", Number(*patch.wordSpacing));
        if (patch.whiteSpace) Property(output, "white-space", WhiteSpaceText(*patch.whiteSpace));
        if (patch.textOverflow) Property(output, "text-overflow", TextOverflowText(*patch.textOverflow));
        if (patch.paragraphSpacing) Property(output, "paragraph-spacing", Number(*patch.paragraphSpacing));
        if (patch.translateX || patch.translateY)
            Property(output, "translate", Number(patch.translateX.value_or(0.0f)) + "," +
                Number(patch.translateY.value_or(0.0f)));
        if (patch.scaleX || patch.scaleY)
            Property(output, "scale", Number(patch.scaleX.value_or(1.0f)) + "," +
                Number(patch.scaleY.value_or(1.0f)));
        if (patch.rotate) Property(output, "rotate", Number(*patch.rotate));
        if (patch.transformOriginX || patch.transformOriginY)
            Property(output, "transform-origin", Number(patch.transformOriginX.value_or(0.5f)) + "," +
                Number(patch.transformOriginY.value_or(0.5f)));
        if (patch.flexGrow) Property(output, "flex-grow", Number(*patch.flexGrow));
        if (patch.flexShrink) Property(output, "flex-shrink", Number(*patch.flexShrink));
        const auto writeLength = [&](const char* name, const std::optional<float>& length, UILengthUnit unit)
        {
            if (!length)
                return;
            switch (unit)
            {
                case UILengthUnit::Percent:
                    Property(output, name, Number(*length) + "%");
                    break;
                case UILengthUnit::Auto:
                    Property(output, name, "auto");
                    break;
                case UILengthUnit::None:
                    Property(output, name, "none");
                    break;
                default:
                    Property(output, name, Number(*length));
                    break;
            }
        };
        writeLength("width", patch.width, patch.lengthUnits.width);
        writeLength("height", patch.height, patch.lengthUnits.height);
        writeLength("min-width", patch.minWidth, patch.lengthUnits.minWidth);
        writeLength("max-width", patch.maxWidth, patch.lengthUnits.maxWidth);
        writeLength("min-height", patch.minHeight, patch.lengthUnits.minHeight);
        writeLength("max-height", patch.maxHeight, patch.lengthUnits.maxHeight);
        writeLength("flex-basis", patch.flexBasis, patch.lengthUnits.flexBasis);
        if (patch.marginLeft) Property(output, "margin-left", Number(*patch.marginLeft));
        if (patch.marginTop) Property(output, "margin-top", Number(*patch.marginTop));
        if (patch.marginRight) Property(output, "margin-right", Number(*patch.marginRight));
        if (patch.marginBottom) Property(output, "margin-bottom", Number(*patch.marginBottom));
        if (patch.paddingLeft) Property(output, "padding-left", Number(*patch.paddingLeft));
        if (patch.paddingTop) Property(output, "padding-top", Number(*patch.paddingTop));
        if (patch.paddingRight) Property(output, "padding-right", Number(*patch.paddingRight));
        if (patch.paddingBottom) Property(output, "padding-bottom", Number(*patch.paddingBottom));
        if (patch.gap) Property(output, "gap", Number(*patch.gap));
        if (patch.left) Property(output, "left", Number(*patch.left));
        if (patch.top) Property(output, "top", Number(*patch.top));
        if (patch.right) Property(output, "right", Number(*patch.right));
        if (patch.bottom) Property(output, "bottom", Number(*patch.bottom));
        if (patch.direction) Property(output, "flex-direction", DirectionText(*patch.direction));
        if (patch.justify) Property(output, "justify-content", JustifyText(*patch.justify));
        if (patch.alignItems) Property(output, "align-items", AlignText(*patch.alignItems));
        if (patch.alignContent) Property(output, "align-content", AlignText(*patch.alignContent));
        if (patch.alignSelf) Property(output, "align-self", AlignSelfText(*patch.alignSelf));
        if (patch.wrap) Property(output, "flex-wrap", WrapText(*patch.wrap));
        if (patch.display) Property(output, "display", DisplayText(*patch.display));
        if (patch.overflow) Property(output, "overflow", OverflowText(*patch.overflow));
        if (patch.positionType) Property(output, "position", PositionText(*patch.positionType));
    }
}

std::string NSSWriter::WriteBoxShadow(const UIBoxShadow& shadow)
{
    if (shadow == UIBoxShadow{})
        return "none";
    return Number(shadow.offset.x) + "px " + Number(shadow.offset.y) + "px " + Number(shadow.blur) + "px " + Number(shadow.spread) + "px " + ColorText(shadow.color);
}

std::string NSSWriter::Write(const UIStyleSheet& sheet)
{
    std::ostringstream output;
    for (const auto& rule : sheet.GetRules())
    {
        const auto selector = SelectorText(rule.selector);
        if (selector.empty())
            continue;
        output << selector << " {\n";
        if (rule.declarations.empty())
            WritePatch(output, rule.patch);
        else
            for (const auto& declaration : rule.declarations)
                Property(output, declaration.name, declaration.value);
        output << "}\n";
    }
    return output.str();
}
}
