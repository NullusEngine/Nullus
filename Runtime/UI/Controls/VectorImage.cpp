#include "UI/Controls/VectorImage.h"

#include <Debug/Logger.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string_view>
#include <utility>

namespace NLS::UI
{
namespace
{
    std::optional<NLS::Maths::Color> ParseColorText(const std::string_view text)
    {
        size_t begin = 0u;
        size_t end = text.size();
        while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])))
            ++begin;
        while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1u])))
            --end;
        const std::string_view value = text.substr(begin, end - begin);
        if (value.empty())
            return std::nullopt;

        if (value.front() == '#')
        {
            const auto hex = [](const char character) -> int
            {
                if (character >= '0' && character <= '9')
                    return character - '0';
                if (character >= 'a' && character <= 'f')
                    return character - 'a' + 10;
                if (character >= 'A' && character <= 'F')
                    return character - 'A' + 10;
                return -1;
            };
            const size_t digits = value.size() - 1u;
            if (digits != 6u && digits != 8u)
                return std::nullopt;
            int channels[4] { 255, 255, 255, 255 };
            for (size_t index = 0u; index < digits / 2u; ++index)
            {
                const int high = hex(value[1u + index * 2u]);
                const int low = hex(value[1u + index * 2u + 1u]);
                if (high < 0 || low < 0)
                    return std::nullopt;
                channels[index] = high * 16 + low;
            }
            return NLS::Maths::Color {
                static_cast<float>(channels[0]) / 255.0f,
                static_cast<float>(channels[1]) / 255.0f,
                static_cast<float>(channels[2]) / 255.0f,
                static_cast<float>(channels[3]) / 255.0f };
        }

        float channels[4] { 0.0f, 0.0f, 0.0f, 1.0f };
        size_t offset = 0u;
        size_t channelCount = 0u;
        while (offset < value.size() && channelCount < 4u)
        {
            // libc++ has no floating-point std::from_chars; strtod reports how much it consumed.
            const std::string remainder(value.substr(offset));
            char* end = nullptr;
            const double parsed = std::strtod(remainder.c_str(), &end);
            const std::size_t consumed = end == nullptr ? 0u : static_cast<std::size_t>(end - remainder.c_str());
            if (consumed == 0u || !std::isfinite(parsed))
                return std::nullopt;
            channels[channelCount] = static_cast<float>(parsed);
            ++channelCount;
            offset += consumed;
            while (offset < value.size() && std::isspace(static_cast<unsigned char>(value[offset])))
                ++offset;
            if (offset < value.size())
            {
                if (value[offset] != ',')
                    return std::nullopt;
                ++offset;
            }
        }
        if (channelCount != 3u && channelCount != 4u)
            return std::nullopt;
        if (offset != value.size())
            return std::nullopt;
        return NLS::Maths::Color { channels[0], channels[1], channels[2], channels[3] };
    }

    std::string ColorText(const NLS::Maths::Color color)
    {
        const auto channel = [](const float value)
        {
            return static_cast<int>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
        };
        char buffer[16];
        std::snprintf(buffer, sizeof(buffer), "#%02X%02X%02X%02X",
            channel(color.r), channel(color.g), channel(color.b), channel(color.a));
        return buffer;
    }
}

VectorImage::VectorImage(std::string name, NLS::Guid nodeGuid)
    : UIElement(UIElementType::Shape, std::move(name), nodeGuid)
{
    AddClass("ui-vector-image");
}

void VectorImage::SetPath(UIVectorPath path)
{
    m_path = std::move(path);
    m_pathData = WriteVectorPathData(m_path);
    MarkPaintDirty();
    MarkLayoutDirty();
}

void VectorImage::SetPathData(std::string pathData)
{
    m_pathData = std::move(pathData);
    if (!ParseVectorPathData(m_pathData, m_path))
    {
        m_path.Clear();
        NLS_LOG_WARNING("[VectorImage] invalid path data: " + m_pathData);
    }
    MarkPaintDirty();
    MarkLayoutDirty();
}

void VectorImage::SetFillColor(const NLS::Maths::Color color)
{
    m_fill = color;
    m_fillColorText = ColorText(color);
    MarkPaintDirty();
}

void VectorImage::SetFillColorText(std::string text)
{
    const auto parsed = ParseColorText(text);
    if (!parsed.has_value())
    {
        NLS_LOG_WARNING("[VectorImage] invalid fill colour: " + text);
        return;
    }
    m_fillColorText = std::move(text);
    m_fill = *parsed;
    MarkPaintDirty();
}

void VectorImage::SetStroke(const NLS::Maths::Color color, const float width)
{
    m_stroke = color;
    m_strokeColorText = ColorText(color);
    SetStrokeWidth(width);
}

void VectorImage::SetStrokeColorText(std::string text)
{
    const auto parsed = ParseColorText(text);
    if (!parsed.has_value())
    {
        NLS_LOG_WARNING("[VectorImage] invalid stroke colour: " + text);
        return;
    }
    m_strokeColorText = std::move(text);
    m_stroke = *parsed;
    MarkPaintDirty();
}

void VectorImage::SetStrokeWidth(const float width)
{
    const float clamped = (std::max)(0.0f, width);
    if (m_strokeWidth == clamped)
        return;
    m_strokeWidth = clamped;
    MarkPaintDirty();
}

void VectorImage::SetViewBox(const NLS::Maths::Vector2 viewBox)
{
    m_viewBoxWidth = (std::max)(0.0f, viewBox.x);
    m_viewBoxHeight = (std::max)(0.0f, viewBox.y);
    MarkPaintDirty();
    MarkLayoutDirty();
}

void VectorImage::SetViewBoxWidth(const float width)
{
    const float clamped = (std::max)(0.0f, width);
    if (m_viewBoxWidth == clamped)
        return;
    m_viewBoxWidth = clamped;
    MarkPaintDirty();
    MarkLayoutDirty();
}

void VectorImage::SetViewBoxHeight(const float height)
{
    const float clamped = (std::max)(0.0f, height);
    if (m_viewBoxHeight == clamped)
        return;
    m_viewBoxHeight = clamped;
    MarkPaintDirty();
    MarkLayoutDirty();
}

void VectorImage::SetScaleMode(const EImageFit mode)
{
    if (m_scaleMode == mode)
        return;
    m_scaleMode = mode;
    MarkPaintDirty();
}

void VectorImage::SetTolerance(const float tolerance)
{
    const float clamped = (std::max)(0.01f, tolerance);
    if (m_tolerance == clamped)
        return;
    m_tolerance = clamped;
    MarkPaintDirty();
}

NLS::Maths::Vector2 VectorImage::MeasureContent(NLS::Maths::Vector2) const
{
    // A view box gives the element an intrinsic size. Without one, the layout is expected to provide the rect.
    return { m_viewBoxWidth, m_viewBoxHeight };
}

void VectorImage::OnPaint(UiPaintContext& context) const
{
    if (m_path.IsEmpty() || !context.IsValid())
        return;

    const auto& style = GetStyle();
    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;

    UIVectorPaintOptions options;
    options.fill = m_fill;
    options.stroke = m_stroke;
    options.strokeWidth = m_strokeWidth;
    options.fillRule = m_fillRule;
    options.offset = { rect.x, rect.y };
    options.scale = {
        m_viewBoxWidth > 0.0f ? rect.width / m_viewBoxWidth : 1.0f,
        m_viewBoxHeight > 0.0f ? rect.height / m_viewBoxHeight : 1.0f };
    options.tolerance = m_tolerance;
    options.opacity = style.opacity;
    options.clipIndex = context.GetClipIndex();
    options.sortKey = static_cast<uint64_t>(context.GetDepth());

    // ScaleToFit is Image default, so it is this element's: one uniform scale, centred,
    // aspect preserved. Cover uses the larger uniform scale and crops to the rect through a
    // clip; Stretch keeps the per-axis mapping above.
    if (m_scaleMode != EImageFit::Stretch && m_viewBoxWidth > 0.0f && m_viewBoxHeight > 0.0f)
    {
        const float uniform = m_scaleMode == EImageFit::Contain
            ? (std::min)(options.scale.x, options.scale.y)
            : (std::max)(options.scale.x, options.scale.y);
        options.scale = { uniform, uniform };
        options.offset = {
            rect.x + (rect.width - m_viewBoxWidth * uniform) * 0.5f,
            rect.y + (rect.height - m_viewBoxHeight * uniform) * 0.5f,
        };
        if (m_scaleMode == EImageFit::Cover)
        {
            UIClipRect clip{ rect.x, rect.y, rect.x + rect.width, rect.y + rect.height };
            if (const auto* inherited = context.GetInheritedClip())
            {
                clip.left = (std::max)(clip.left, inherited->left);
                clip.top = (std::max)(clip.top, inherited->top);
                clip.right = (std::min)(clip.right, inherited->right);
                clip.bottom = (std::min)(clip.bottom, inherited->bottom);
            }
            if (clip.right > clip.left && clip.bottom > clip.top)
                options.clipIndex = context.Snapshot().AddClip(clip);
        }
    }

    (void)Painter2D::Render(context.Snapshot(), m_path, options);
}
}
