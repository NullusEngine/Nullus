#include "UI/Styling/UIStyleSheet.h"

#include "UI/Styling/StyleResolver.h"
#include "UI/Styling/NSSParser.h"
#include "UI/Styling/NSSWriter.h"

#include "Assets/SerializedFile.h"
#include "UI/Core/UIElement.h"

#include <algorithm>
#include <chrono>
#include <deque>
#include <functional>
#include <mutex>
#include <fstream>
#include <sstream>

namespace NLS::UI
{
    namespace
    {
        std::mutex g_styleAssetResolverMutex;
        UIStyleAssetResolver g_styleAssetResolver;

        UIStyleAssetResolver GetStyleAssetResolver()
        {
            std::lock_guard<std::mutex> lock(g_styleAssetResolverMutex);
            return g_styleAssetResolver;
        }

        void ResolveStyleAssets(UIStyle& style)
        {
            if (style.backgroundImagePath.empty() && style.fontAssetPath.empty())
                return;

            const UIStyleAssetResolver resolver = GetStyleAssetResolver();
            if (resolver.texture && !style.backgroundImagePath.empty())
            {
                if (const auto texture = resolver.texture(style.backgroundImagePath))
                {
                    style.backgroundImageTextureId = texture->id;
                    style.backgroundImageGeneration = texture->generation;
                    style.backgroundImageWidth = static_cast<float>(texture->width);
                    style.backgroundImageHeight = static_cast<float>(texture->height);
                }
            }
            if (resolver.font && !style.fontAssetPath.empty())
            {
                if (const auto font = resolver.font(style.fontAssetPath))
                {
                    style.fontAssetId = *font;
                    style.fontSpecified = true;
                }
            }
        }

        void Diagnostic(
            std::vector<UIStyleDiagnostic>* diagnostics,
            std::string path,
            std::string message)
        {
            if (diagnostics)
                diagnostics->push_back({ std::move(path), std::move(message), true });
        }

    }

    void UIStylePatch::ApplyTo(UIStyle& style) const
    {
        if (backgroundColor) style.backgroundColor = *backgroundColor;
        if (color)
        {
            style.color = *color;
            style.colorSpecified = true;
            style.colorInherited = false;
        }
        // A rule that sets a font value is the source of the value, not an inherited copy.
        if (opacity) style.opacity = *opacity;
        if (visible) style.visible = *visible;
        if (enabled) style.enabled = *enabled;
        if (interactive)
        {
            style.interactive = *interactive;
            style.interactiveSpecified = true;
        }
        if (focusRingVisible) style.focusRingVisible = *focusRingVisible;
        if (cornerRadius)
            style.cornerRadius = (std::max)(0.0f, *cornerRadius);
        if (boxShadow)
            style.boxShadow = *boxShadow;
        if (borderWidth)
            style.borderWidth = (std::max)(0.0f, *borderWidth);
        if (borderColor)
            style.borderColor = *borderColor;
        if (borderTopColor) { style.borderTopColor = *borderTopColor; style.borderTopColorSpecified = true; }
        if (borderRightColor) { style.borderRightColor = *borderRightColor; style.borderRightColorSpecified = true; }
        if (borderBottomColor) { style.borderBottomColor = *borderBottomColor; style.borderBottomColorSpecified = true; }
        if (borderLeftColor) { style.borderLeftColor = *borderLeftColor; style.borderLeftColorSpecified = true; }
        if (borderTopWidth) { style.borderTopWidth = *borderTopWidth; style.borderTopWidthSpecified = true; }
        if (borderRightWidth) { style.borderRightWidth = *borderRightWidth; style.borderRightWidthSpecified = true; }
        if (borderBottomWidth) { style.borderBottomWidth = *borderBottomWidth; style.borderBottomWidthSpecified = true; }
        if (borderLeftWidth) { style.borderLeftWidth = *borderLeftWidth; style.borderLeftWidthSpecified = true; }
        if (backgroundImageTextureId)
        {
            style.backgroundImageTextureId = *backgroundImageTextureId;
            style.backgroundImageGeneration = style.backgroundImageTextureId != 0u ? 1u : 0u;
            style.backgroundImagePath.clear();
        }
        if (backgroundImagePath)
        {
            style.backgroundImagePath = *backgroundImagePath;
            style.backgroundImageTextureId = 0u;
            style.backgroundImageGeneration = 0u;
        }
        if (backgroundImageUv)
            style.backgroundImageUv = *backgroundImageUv;
        if (backgroundImageTint)
            style.backgroundImageTint = *backgroundImageTint;
        if (sliceInsets) style.sliceInsets = *sliceInsets;
        if (backgroundSize) style.backgroundSize = *backgroundSize;
        if (backgroundSizeMode) style.backgroundSizeMode = *backgroundSizeMode;
        if (backgroundPosition) style.backgroundPosition = *backgroundPosition;
        if (backgroundRepeatX) style.backgroundRepeatX = *backgroundRepeatX;
        if (backgroundRepeatY) style.backgroundRepeatY = *backgroundRepeatY;
        if (cursor)
            style.cursor = *cursor;
        if (fontAssetId)
        {
            style.fontAssetId = *fontAssetId;
            style.fontSpecified = true;
            style.fontInherited = false;
            style.fontAssetPath.clear();
        }
        if (fontAssetPath)
        {
            style.fontAssetPath = *fontAssetPath;
            style.fontAssetId = 0u;
            style.fontSpecified = true;
            style.fontInherited = false;
        }
        if (fontSize)
        {
            style.fontSize = *fontSize;
            style.fontSizeSpecified = true;
            style.fontInherited = false;
        }
        if (fontWeight) style.fontWeight = *fontWeight;
        if (fontFamily) style.fontFamily = *fontFamily;
        if (fontVariant) style.fontVariant = *fontVariant;
        if (lineHeight) { style.lineHeight = *lineHeight; style.lineHeightSpecified = true; }
        if (textIndent) { style.textIndent = *textIndent; style.textIndentSpecified = true; }
        if (textDecoration) style.textDecoration = *textDecoration;
        if (textTransform) { style.textTransform = *textTransform; style.textTransformSpecified = true; }
        if (verticalAlign) style.verticalAlign = *verticalAlign;
        if (zIndex) style.zIndex = *zIndex;
        if (backgroundAttachment) style.backgroundAttachment = *backgroundAttachment;
        if (borderStyle) style.borderStyle = *borderStyle;
        if (listStyle) style.listStyle = *listStyle;
        if (listStyleImage) style.listStyleImage = *listStyleImage;
        if (listStylePosition) style.listStylePosition = *listStylePosition;
        if (listStyleType) style.listStyleType = *listStyleType;
        if (filter) style.filter = *filter;
        if (clip) style.clip = *clip;
        if (strokeDasharray) style.strokeDasharray = *strokeDasharray;
        if (strokeDashoffset) style.strokeDashoffset = *strokeDashoffset;
        if (strokeWidth) style.strokeWidth = *strokeWidth;
        if (clear) style.clear = *clear;
        if (floatMode) style.floatMode = *floatMode;
        if (pageBreakAfter) style.pageBreakAfter = *pageBreakAfter;
        if (pageBreakBefore) style.pageBreakBefore = *pageBreakBefore;
        if (size) style.size = *size;
        if (fontStyle)
        {
            style.fontStyle = *fontStyle;
            style.fontStyleSpecified = true;
        }
        if (textAlign)
        {
            style.textAlign = *textAlign;
            style.textAlignSpecified = true;
        }
        if (letterSpacing)
        {
            style.letterSpacing = *letterSpacing;
            style.letterSpacingSpecified = true;
        }
        if (wordSpacing)
        {
            style.wordSpacing = *wordSpacing;
            style.wordSpacingSpecified = true;
        }
        if (whiteSpace)
        {
            style.whiteSpace = *whiteSpace;
            style.whiteSpaceSpecified = true;
        }
        if (textOverflow)
        {
            style.textOverflow = *textOverflow;
            style.textOverflowSpecified = true;
        }
        if (paragraphSpacing)
        {
            style.paragraphSpacing = (std::max)(0.0f, *paragraphSpacing);
            style.paragraphSpacingSpecified = true;
        }
        if (textOverflowPosition)
        {
            style.textOverflowPosition = *textOverflowPosition;
            style.textOverflowPositionSpecified = true;
        }
        if (sliceLeft) style.sliceInsets.x = (std::max)(0.0f, *sliceLeft);
        if (sliceBottom) style.sliceInsets.y = (std::max)(0.0f, *sliceBottom);
        if (sliceRight) style.sliceInsets.z = (std::max)(0.0f, *sliceRight);
        if (sliceTop) style.sliceInsets.w = (std::max)(0.0f, *sliceTop);
        if (translateX) style.translate.x = *translateX;
        if (translateY) style.translate.y = *translateY;
        if (scaleX) style.scale.x = *scaleX;
        if (scaleY) style.scale.y = *scaleY;
        if (rotate) style.rotate = *rotate;
        if (transformOriginX) style.transformOrigin.x = *transformOriginX;
        if (transformOriginY) style.transformOrigin.y = *transformOriginY;
        if (transitionProperties) style.transitionProperties = *transitionProperties;
        if (transitionDuration) style.transitionDuration = *transitionDuration;
        if (transitionDelay) style.transitionDelay = *transitionDelay;
        if (transitionEasing) style.transitionEasing = *transitionEasing;
        if (!transitionPropertyMasks.empty())
        {
            style.transitionSpecs.clear();
            for (size_t index = 0u; index < transitionPropertyMasks.size(); ++index)
            {
                UIStyleTransitionSpec spec;
                spec.properties = transitionPropertyMasks[index];
                spec.duration = transitionDurations.empty()
                    ? 0.0f : transitionDurations[(std::min)(index, transitionDurations.size() - 1u)];
                spec.delay = transitionDelays.empty()
                    ? 0.0f : transitionDelays[(std::min)(index, transitionDelays.size() - 1u)];
                spec.easing = transitionEasings.empty()
                    ? UIEasing::Linear : transitionEasings[(std::min)(index, transitionEasings.size() - 1u)];
                style.transitionSpecs.push_back(spec);
            }
            style.transitionProperties = 0u;
            for (const uint32_t mask : transitionPropertyMasks)
                style.transitionProperties |= mask;
            style.transitionDuration = style.transitionSpecs.front().duration;
            style.transitionDelay = style.transitionSpecs.front().delay;
            style.transitionEasing = style.transitionSpecs.front().easing;
        }
        if (textOutlineWidth) style.textOutlineWidth = (std::max)(0.0f, *textOutlineWidth);
        if (textOutlineColor) style.textOutlineColor = *textOutlineColor;
        if (textShadowOffsetX) style.textShadowOffset.x = *textShadowOffsetX;
        if (textShadowOffsetY) style.textShadowOffset.y = *textShadowOffsetY;
        if (textShadowBlur) style.textShadowBlur = (std::max)(0.0f, *textShadowBlur);
        if (textShadowColor) style.textShadowColor = *textShadowColor;
        if (transformOriginX) style.transformOrigin.x = *transformOriginX;
        if (transformOriginY) style.transformOrigin.y = *transformOriginY;

        const auto setCorner = [&style](std::optional<float> value, float& target)
        {
            if (value)
                target = (std::max)(0.0f, *value);
        };
        setCorner(cornerTopLeft, style.cornerRadii.x);
        setCorner(cornerTopRight, style.cornerRadii.y);
        setCorner(cornerBottomRight, style.cornerRadii.z);
        setCorner(cornerBottomLeft, style.cornerRadii.w);
    }

    void UIStylePatch::ApplyTo(UILayoutParams& layout) const
{
        if (flexGrow) layout.flexGrow = (std::max)(0.0f, *flexGrow);
        if (flexShrink) layout.flexShrink = (std::max)(0.0f, *flexShrink);
        if (flexBasis)
        {
            layout.lengthUnits.flexBasis = lengthUnits.flexBasis;
            layout.flexBasis = lengthUnits.flexBasis == UILengthUnit::Auto ? -1.0f : (std::max)(-1.0f, *flexBasis);
        }
        if (justify) layout.justify = *justify;
        if (alignItems) layout.align = *alignItems;
        if (alignContent) layout.alignContent = *alignContent;
        if (alignSelf) layout.alignSelf = *alignSelf;
        if (wrap) layout.wrap = *wrap;
        if (display) layout.display = *display;
        if (overflow) layout.overflow = *overflow;
        if (positionType) layout.positionType = *positionType;
        if (direction)
        {
            // In NSS, flex-direction is a container declaration: a node that specifies it must
            // participate in flex layout. Leaving the default Absolute mode here silently
            // ignored every row/column rule in document-driven trees.
            layout.direction = *direction;
            layout.mode = UILayoutMode::Flex;
        }
        if (gap) layout.spacing = (std::max)(0.0f, *gap);
        const auto applyLength = [&](const std::optional<float>& length, float& target, UILengthUnit UILayoutLengthUnits::* unit)
        {
            if (!length)
                return;
            target = (std::max)(0.0f, *length);
            layout.lengthUnits.*unit = lengthUnits.*unit;
        };
        applyLength(width, layout.size.x, &UILayoutLengthUnits::width);
        applyLength(height, layout.size.y, &UILayoutLengthUnits::height);
        applyLength(minWidth, layout.minSize.x, &UILayoutLengthUnits::minWidth);
        applyLength(maxWidth, layout.maxSize.x, &UILayoutLengthUnits::maxWidth);
        applyLength(minHeight, layout.minSize.y, &UILayoutLengthUnits::minHeight);
        applyLength(maxHeight, layout.maxSize.y, &UILayoutLengthUnits::maxHeight);

        const auto applyEdge = [&layout](std::optional<float> value, float& target, uint32_t& mask,
            uint32_t bit)
        {
            if (!value)
                return;
            target = *value;
            mask |= bit;
        };
        applyEdge(marginLeft, layout.marginEdges.x, layout.marginEdgeMask, 1u << 0u);
        applyEdge(marginTop, layout.marginEdges.y, layout.marginEdgeMask, 1u << 1u);
        applyEdge(marginRight, layout.marginEdges.z, layout.marginEdgeMask, 1u << 2u);
        applyEdge(marginBottom, layout.marginEdges.w, layout.marginEdgeMask, 1u << 3u);
        applyEdge(paddingLeft, layout.paddingEdges.x, layout.paddingEdgeMask, 1u << 0u);
        applyEdge(paddingTop, layout.paddingEdges.y, layout.paddingEdgeMask, 1u << 1u);
        applyEdge(paddingRight, layout.paddingEdges.z, layout.paddingEdgeMask, 1u << 2u);
        applyEdge(paddingBottom, layout.paddingEdges.w, layout.paddingEdgeMask, 1u << 3u);
        applyEdge(left, layout.positionEdges.x, layout.positionEdgeMask, 1u << 0u);
        applyEdge(top, layout.positionEdges.y, layout.positionEdgeMask, 1u << 1u);
        applyEdge(right, layout.positionEdges.z, layout.positionEdgeMask, 1u << 2u);
        applyEdge(bottom, layout.positionEdges.w, layout.positionEdgeMask, 1u << 3u);
    }

    namespace
    {
        int PopCount(uint32_t value)
        {
            int count = 0;
            while (value != 0u)
            {
                value &= value - 1u;
                ++count;
            }
            return count;
        }

        template<typename Compound>
        int CompoundSpecificity(const Compound& selector, const size_t classCount, const bool wildcard)
        {
            const int classes = static_cast<int>(classCount) + PopCount(selector.requiredStateMask) + PopCount(selector.negatedStateMask) + (selector.rootOnly ? 1 : 0);
            const int types = (selector.type.has_value() && !wildcard) ? 1 : 0;
            return (selector.id.empty() ? 0 : 10000) + classes * 100 + types;
        }

        template<typename Compound>
        bool MatchesCompound(const Compound& selector, const UIElement& element, const uint32_t stateMask,
                             const bool wildcard, const std::string_view firstClass, const std::vector<std::string>& classes)
        {
            if ((stateMask & selector.requiredStateMask) != selector.requiredStateMask || (stateMask & selector.negatedStateMask) != 0u)
                return false;
            if (!wildcard && selector.type.has_value() && *selector.type != element.GetElementType())
                return false;
            if (selector.rootOnly && element.GetParent() != nullptr)
                return false;
            if (!selector.id.empty() && selector.id != element.GetName())
                return false;
            if (!firstClass.empty() && !element.HasClass(firstClass))
                return false;
            for (const auto& requiredClass : classes)
                if (!element.HasClass(requiredClass))
                    return false;
            return true;
        }
    }

    int UIStyleSelectorPart::Specificity() const
    {
        return CompoundSpecificity(*this, classes.size(), wildcard);
    }

    bool UIStyleSelectorPart::Matches(const UIElement& element, const uint32_t stateMask) const
    {
        return MatchesCompound(*this, element, stateMask, wildcard, {}, classes);
    }

    int UIStyleSelector::Specificity() const
    {
        if (parts.empty())
            return CompoundSpecificity(*this, classNames.size() + !className.empty(), false);

        // Every part packs ids/classes/types with the same bases, so the sum is the CSS specificity of the whole
        // complex selector rather than the specificity of one compound.
        int total = 0;
        for (const auto& part : parts)
            total += part.Specificity();
        return total;
    }

    bool UIStyleSelector::Matches(const UIElement& element, const uint32_t stateMask) const
    {
        if (parts.empty())
            return MatchesCompound(*this, element, stateMask, false, className, classNames);
        if (parts.size() == 1u)
            return parts.front().Matches(element, stateMask);

        // Match right-to-left: the subject must match first, then the combinator decides
        // whether the next compound has to be the parent (child) or any ancestor (descendant).
        const auto matchFrom = [&](const auto& self, const UIElement* current, const std::size_t index) -> bool
        {
            if (current == nullptr)
                return false;
            // Pseudo classes belong to the element they are written on, not to the subject: `.parent:hover .child`
            // must test the parent's hover state, not whether the child is hovered. The caller's synthetic mask only
            // overrides the subject, which is what lets a host evaluate a selector for a state it is about to enter
            // without mutating every ancestor.
            const uint32_t currentState = index == parts.size() - 1u ? stateMask : current->GetStateMask();
            if (!parts[index].Matches(*current, currentState))
                return false;
            if (index == 0u)
                return true;

            const UIStyleCombinator combinator = (index - 1u) < combinators.size()
                ? combinators[index - 1u] : UIStyleCombinator::Descendant;
            if (combinator == UIStyleCombinator::Child)
                return self(self, current->GetParent(), index - 1u);

            for (const UIElement* ancestor = current->GetParent(); ancestor != nullptr;
                ancestor = ancestor->GetParent())
            {
                if (self(self, ancestor, index - 1u))
                    return true;
            }
            return false;
        };
        return matchFrom(matchFrom, &element, parts.size() - 1u);
    }

    UIStyleSheet UIStyleSheet::FromRules(std::vector<UIStyleRule> rules,
        std::unordered_map<std::string, std::string> variables)
    {
        UIStyleSheet sheet;
        // Rules are applied in specificity order, then source order. A generated sheet can arrive in any order --
        // a theme names its rules by element type, a project may append overrides -- so sorting here is what makes
        // a later rule of equal specificity win, which is the behaviour a designer expects.
        std::stable_sort(rules.begin(), rules.end(),
            [](const UIStyleRule& left, const UIStyleRule& right)
            {
                const int leftSpecificity = left.selector.Specificity();
                const int rightSpecificity = right.selector.Specificity();
                if (leftSpecificity != rightSpecificity)
                    return leftSpecificity < rightSpecificity;
                return left.sourceOrder < right.sourceOrder;
            });
        sheet.m_definition.rules = std::move(rules);
        sheet.m_variables = std::move(variables);
        return sheet;
    }

    std::optional<UIStyleSheet> UIStyleSheet::LoadFromUss(
        const std::string_view text, std::vector<UIStyleDiagnostic>* diagnostics)
    {
        return NSSParser::Parse(text, diagnostics);
    }

    std::optional<std::string> UIStyleSheet::CanonicalizeSource(
        std::string_view text, std::vector<UIStyleDiagnostic>* diagnostics)
    {
        std::vector<UIStyleDiagnostic> validation;
        auto sheet = NSSParser::Parse(text, &validation);
        if (!sheet.has_value() || !validation.empty())
        {
            if (diagnostics != nullptr)
                *diagnostics = std::move(validation);
            return std::nullopt;
        }
        return NSSWriter::Write(*sheet);
    }

    bool UIStyleSheetAsset::Read(std::string_view text, std::vector<UIStyleDiagnostic>* diagnostics)
    {
        auto sheet = UIStyleSheet::LoadFromUss(text, diagnostics);
        if (!sheet.has_value())
            return false;
        m_source.assign(text);
        return true;
    }

    void UIStyleSheetAsset::Transfer(Core::ObjectArchive& archive)
    {
        if (archive.IsWriting())
        {
            meta::Variant asset(this, meta::variant_policy::WrapObject {});
            archive.TransferObject(asset, {"source"});
            archive.TransferField("source", m_source);
            return;
        }

        UIStyleSheetAsset candidate;
        std::string sourceText;
        if (archive.HasField("source"))
        {
            meta::Variant asset(&candidate, meta::variant_policy::WrapObject {});
            archive.TransferObject(asset, {"source"});
            archive.TransferField("source", sourceText);
        }
        else
        {
            // Older definitions stored the source stylesheet as the root value.
            meta::Variant source(sourceText, meta::variant_policy::NoCopy {});
            archive.TransferRoot(source);
            candidate.name = name;
        }

        std::vector<UIStyleDiagnostic> diagnostics;
        if (!candidate.Read(sourceText, &diagnostics))
            throw std::invalid_argument(diagnostics.empty() ? "Invalid UI style sheet." : diagnostics.front().message);
        name = std::move(candidate.name);
        m_source = std::move(candidate.m_source);
    }

    std::optional<UIStyleSheet> UIStyleSheet::LoadFromFile(
        const std::filesystem::path& path,
        std::vector<UIStyleDiagnostic>* diagnostics)
    {
        return NSSParser::ParseFile(path, diagnostics);
    }

    std::optional<UIStyleSheet> UIStyleSheet::LoadFromArtifactFile(
        const std::filesystem::path& path,
        std::vector<UIStyleDiagnostic>* diagnostics)
    {
        const auto payload = NLS::Core::ReadSerializedFilePayloadTextFromFile(
            path,
            NLS::Core::ArtifactType::UIStyleSheet,
            CurrentSchemaVersion);
        if (!payload.has_value())
        {
            Diagnostic(diagnostics, path.string(), "could not read .nss artifact container");
            return std::nullopt;
        }
        return LoadFromUss(payload->payload, diagnostics);
    }

    UIStyle UIStyleSheet::Resolve(
        const UIElement& element,
        UIStyle base,
        const uint32_t stateMask) const
    {
        // Forwarded rather than reimplemented: the cascade is StyleResolver's now, and a second copy here would be
        // the one that drifts. The surviving signature is what keeps every caller unchanged -- a resolver is
        // available to callers that want the cascade on its own, and a sheet is what callers that have rules reach
        // for.
        return StyleResolver(m_definition.rules).Resolve(element, base, stateMask);
    }

    UILayoutParams UIStyleSheet::ResolveLayout(
        const UIElement& element,
        UILayoutParams base,
        const uint32_t stateMask) const
    {
        return StyleResolver(m_definition.rules).ResolveLayout(element, base, stateMask);
    }

    namespace
    {
        // Copies the properties USS inherits from a parent's resolved style into a child's authored base, but only
        // where the child did not author a value of its own. Because the base is authored rather than last-frame
        // resolved, this recomputes every pass: an ancestor change propagates and a rule that stops matching reverts.
        void InheritStyleProperties(UIStyle& base, const UIStyle& parent)
        {
            if ((!base.colorSpecified || base.colorInherited) && parent.colorSpecified)
            {
                base.color = parent.color;
                base.colorSpecified = true;
                base.colorInherited = true;
            }
            if ((!base.fontSizeSpecified || base.fontInherited) && parent.fontSizeSpecified)
            {
                base.fontAssetId = parent.fontAssetId;
                base.fontAssetPath = parent.fontAssetPath;
                base.fontSize = parent.fontSize;
                base.fontSizeSpecified = true;
                base.fontSpecified = parent.fontSpecified;
                base.fontInherited = true;
            }
            else if ((!base.fontSpecified || base.fontInherited) && parent.fontSpecified)
            {
                // A child that authored a size but not a face still inherits the parent's face.
                base.fontAssetId = parent.fontAssetId;
                base.fontAssetPath = parent.fontAssetPath;
                base.fontSpecified = true;
                base.fontInherited = true;
            }

            if (!base.fontStyleSpecified && parent.fontStyleSpecified)
            {
                base.fontStyle = parent.fontStyle;
                base.fontStyleSpecified = true;
            }
            if (!base.textAlignSpecified && parent.textAlignSpecified)
            {
                base.textAlign = parent.textAlign;
                base.textAlignSpecified = true;
            }
            if (!base.whiteSpaceSpecified && parent.whiteSpaceSpecified)
            {
                base.whiteSpace = parent.whiteSpace;
                base.whiteSpaceSpecified = true;
            }
            if (!base.textOverflowSpecified && parent.textOverflowSpecified)
            {
                base.textOverflow = parent.textOverflow;
                base.textOverflowSpecified = true;
            }
            if (!base.textOverflowPositionSpecified && parent.textOverflowPositionSpecified)
            {
                base.textOverflowPosition = parent.textOverflowPosition;
                base.textOverflowPositionSpecified = true;
            }
            if (!base.lineHeightSpecified && parent.lineHeightSpecified)
            {
                base.lineHeight = parent.lineHeight;
                base.lineHeightSpecified = true;
            }
            if (!base.letterSpacingSpecified && parent.letterSpacingSpecified)
            {
                base.letterSpacing = parent.letterSpacing;
                base.letterSpacingSpecified = true;
            }
            if (!base.wordSpacingSpecified && parent.wordSpacingSpecified)
            {
                base.wordSpacing = parent.wordSpacing;
                base.wordSpacingSpecified = true;
            }
            if (!base.paragraphSpacingSpecified && parent.paragraphSpacingSpecified)
            {
                base.paragraphSpacing = parent.paragraphSpacing;
                base.paragraphSpacingSpecified = true;
            }
            if (!base.textIndentSpecified && parent.textIndentSpecified)
            {
                base.textIndent = parent.textIndent;
                base.textIndentSpecified = true;
            }
            if (!base.textTransformSpecified && parent.textTransformSpecified)
            {
                base.textTransform = parent.textTransform;
                base.textTransformSpecified = true;
            }
        }

        struct RuleCandidate
        {
            const UIStyleRule* rule;
            uint64_t required;
        };

        uint64_t TypeBit(const UIElementType type)
        {
            return uint64_t{1} << (static_cast<uint64_t>(type) % 64u);
        }

        uint64_t ClassBit(const std::string& name)
        {
            return uint64_t{1} << (std::hash<std::string>{}(name) % 64u);
        }

        uint64_t SubjectMask(const UIStyleSelector& selector)
        {
            // Only the rightmost compound constrains this element. Ancestors are checked by Matches.
            const auto* subject = selector.parts.empty() ? nullptr : &selector.parts.back();
            const auto& type = subject ? subject->type : selector.type;
            uint64_t required = type && !(subject && subject->wildcard) ? TypeBit(*type) : 0u;
            if (!subject && !selector.className.empty())
                required |= ClassBit(selector.className);
            for (const auto& name : subject ? subject->classes : selector.classNames)
                required |= ClassBit(name);
            return required;
        }

        void ApplyTree(const std::vector<RuleCandidate>& candidates, UIElement& element, std::deque<UIStyle>& styles,
                       const size_t depth, const uint32_t stateMask, const double nowSeconds,
                       const NSSVariables& inherited, std::vector<const UIStyleRule*>& matches, bool dirtyOnly)
        {
            if (dirtyOnly && !element.IsStyleDirty() && !element.HasActiveStyleTransition())
                return;
            dirtyOnly = dirtyOnly && !element.IsLocalStyleDirty();
            // Siblings can reuse storage. Growing the deque preserves every active ancestor reference.
            if (styles.size() == depth)
                styles.emplace_back(element.GetAuthoredStyle());
            else
                styles[depth] = element.GetAuthoredStyle();
            UIStyle& resolved = styles[depth];
            InheritStyleProperties(resolved, styles[depth - 1u]);
            UILayoutParams layout = element.GetAuthoredLayout();

            uint64_t available = TypeBit(element.GetElementType());
            for (const auto& name : element.GetClasses())
                available |= ClassBit(name);

            // A missing bit rules out a match. Collisions still go through the full selector in cascade order.
            const uint32_t mask = stateMask | element.GetStateMask();
            matches.clear();
            NSSVariables local;
            for (const auto& candidate : candidates)
            {
                if ((candidate.required & ~available) != 0u || !candidate.rule->selector.Matches(element, mask))
                    continue;
                matches.push_back(candidate.rule);
                candidate.rule->CollectVariables(local);
            }
            if (const auto& inlineRule = element.GetInlineStyleRule())
            {
                matches.push_back(inlineRule.get());
                inlineRule->CollectVariables(local);
            }
            if (!local.empty())
                local.insert(inherited.begin(), inherited.end());
            const auto& variables = local.empty() ? inherited : local;
            for (const auto* rule : matches)
                rule->Apply(variables, &resolved, &layout);
            ResolveStyleAssets(resolved);
            element.ApplyStyleTarget(resolved, nowSeconds);
            if (resolved.fontSizeSpecified || resolved.fontSpecified)
                element.SetFont(resolved.fontAssetId, static_cast<uint16_t>(resolved.fontSize));
            element.SetResolvedLayout(layout);
            for (const auto& child : element.GetChildren())
                if (child)
                    ApplyTree(candidates, *child, styles, depth + 1u, stateMask, nowSeconds, variables, matches, dirtyOnly);
        }
    }

    void UIStyleSheet::Apply(UIElement& root, const uint32_t stateMask) const
    {
        ApplyTreeStyles(root, stateMask, false);
    }

    void UIStyleSheet::ApplyTreeStyles(UIElement& root, const uint32_t stateMask, const bool dirtyOnly) const
    {
        const double nowSeconds = std::chrono::duration<double>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        std::deque<UIStyle> styles(1u);
        std::vector<RuleCandidate> candidates;
        candidates.reserve(GetRules().size());
        for (const auto& rule : GetRules())
            candidates.push_back({&rule, SubjectMask(rule.selector)});
        std::vector<const UIStyleRule*> matches;
        ApplyTree(candidates, root, styles, 1u, stateMask, nowSeconds, {}, matches, dirtyOnly);
    }

    std::shared_ptr<const UIStyleSheet> UIStyleSheet::Combine(
        const std::vector<std::shared_ptr<const UIStyleSheet>>& sheets)
    {
        if (sheets.size() == 1 && sheets.front() && !sheets.front()->GetRules().empty())
            return sheets.front();
        std::vector<UIStyleRule> combined;
        uint32_t order = 0u;
        for (const auto& sheet : sheets)
        {
            if (!sheet)
                continue;
            // A sheet's rules are already in its own cascade order. Re-numbering them monotonically preserves that
            // order inside the sheet while making every rule of a later sheet sort after every rule of an earlier
            // one at equal specificity, which is the cross-sheet rule USS documents.
            for (const auto& rule : sheet->GetRules())
            {
                UIStyleRule copy = rule;
                copy.sourceOrder = order++;
                combined.push_back(std::move(copy));
            }
        }
        if (combined.empty())
            return nullptr;
        return std::make_shared<UIStyleSheet>(FromRules(std::move(combined)));
    }

    void ApplyStyleSheets(UIElement& root, const std::vector<std::shared_ptr<const UIStyleSheet>>& sheets)
    {
        if (const auto sheet = UIStyleSheet::Combine(sheets))
            sheet->Apply(root);
    }

    void SetUIStyleAssetResolver(UIStyleAssetResolver resolver)
    {
        std::lock_guard<std::mutex> lock(g_styleAssetResolverMutex);
        g_styleAssetResolver = std::move(resolver);
    }

    void ClearUIStyleAssetResolver()
    {
        std::lock_guard<std::mutex> lock(g_styleAssetResolverMutex);
        g_styleAssetResolver = {};
    }
}
