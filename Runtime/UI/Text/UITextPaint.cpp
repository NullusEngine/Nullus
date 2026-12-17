#include "UI/Text/UITextPaint.h"

#include "UI/Core/UIElement.h"
#include "UI/Text/UITextMeasure.h"

#include <algorithm>
#include <utility>

namespace NLS::UI
{
    void PaintTextRun(UiPaintContext& context, const UIElement& element,
        const std::string_view text, const std::span<const UITextSpan> spans)
    {
        if (text.empty() || !context.IsValid())
            return;

        auto& snapshot = context.Snapshot();
        const auto rect = context.ToSurface(element.GetLayoutRect());
        const auto& style = element.GetStyle();
        std::string displayText(text);
        // The style's text indent shifts the text (and shrinks what it may occupy) for every
        // alignment. It was silently dropped here, so a label authored with an indent -- the
        // menu rows' check gutter, for one -- painted flush to the edge instead.
        const float textIndent = (std::max)(0.0f, style.textIndent);
        const float availableWidth = (std::max)(0.0f, rect.width - textIndent);
        if (style.textOverflow == UITextOverflow::Ellipsis && spans.empty() && availableWidth > 0.0f &&
            MeasureTextWidth(displayText, element.GetFontPixelSize()) > availableWidth)
        {
            const auto position = style.textOverflowPosition == UITextOverflowPosition::Start
                ? UITextEllipsisPosition::Start
                : (style.textOverflowPosition == UITextOverflowPosition::Middle
                    ? UITextEllipsisPosition::Middle : UITextEllipsisPosition::End);
            displayText = ElideToWidthAt(displayText, availableWidth, position, element.GetFontPixelSize());
        }
        UIDrawTextRun run;
        run.text = displayText;
        run.renderKey = element.GetRenderKey();
        run.fontAssetId = element.GetFontAssetId();
        run.fontPixelSize = element.GetFontPixelSize();
        run.fontSize = static_cast<float>(run.fontPixelSize);
        run.letterSpacing = style.letterSpacing;
        run.paragraphSpacing = style.paragraphSpacing;
        run.fontStyle = style.fontStyle;
        run.wordSpacing = style.wordSpacing;
        run.noWrap = style.whiteSpace == UITextWhiteSpace::NoWrap;
        run.outlineWidth = style.textOutlineWidth;
        run.outlineColor = style.textOutlineColor;
        run.outlineColor.a = std::clamp(run.outlineColor.a * style.opacity, 0.0f, 1.0f);
        run.shadowOffset = style.textShadowOffset;
        run.shadowBlur = style.textShadowBlur;
        run.shadowColor = style.textShadowColor;
        run.shadowColor.a = std::clamp(run.shadowColor.a * style.opacity, 0.0f, 1.0f);
        run.transform = context.GetInheritedTransform();
        run.hasTransform = !run.transform.IsIdentity();
        float alignedX = rect.x + textIndent;
        if (style.textAlign != UITextAlign::Left)
        {
            const float textWidth = MeasureTextWidth(displayText, run.fontPixelSize);
            const float remaining = (std::max)(0.0f, availableWidth - textWidth);
            alignedX += style.textAlign == UITextAlign::Center ? remaining * 0.5f : remaining;
        }
        run.x = alignedX;
        // A single line sits centred in its rect, as a label in a taller row does;
        // multi-line text keeps the top alignment its lines were laid out from.
        const float lineHeight = static_cast<float>(run.fontPixelSize) * 1.25f;
        run.y = displayText.find('\n') == std::string::npos
            ? rect.y + (std::max)(0.0f, (rect.height - lineHeight) * 0.5f)
            : rect.y;
        run.width = run.noWrap ? 0.0f : availableWidth;
        run.height = rect.height;
        run.color = {style.color.r, style.color.g, style.color.b,
            std::clamp(style.color.a * style.opacity, 0.0f, 1.0f)};
        run.clipIndex = context.GetClipIndex();
        run.sortKey = static_cast<uint64_t>(context.GetDepth());
        run.batchAnchor = static_cast<uint32_t>(snapshot.batches.size());

        // Keep spans in a single shaped run; boundaries are byte offsets in its UTF-8 text.
        run.colorSpans.reserve(spans.size());
        size_t offset = 0u;
        for (const auto& span : spans)
        {
            run.colorSpans.push_back({offset, {span.color.r, span.color.g, span.color.b,
                std::clamp(span.color.a * style.opacity, 0.0f, 1.0f)}});
            offset += span.text.size();
        }
        snapshot.AddTextRun(std::move(run));
        snapshot.diagnostics.textRunCount = static_cast<uint32_t>(snapshot.textRuns.size());
    }
}
