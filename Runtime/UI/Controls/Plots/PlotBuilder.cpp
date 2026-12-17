#include "UI/Controls/Plots/PlotBuilder.h"

#include "UI/Controls/Shape.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
namespace
{
    // A line segment drawn as two triangles. The shape API has no segment primitive, and a line is what a
    // plot is made of, so the quad is built here rather than in every caller.
    void AddThickSegment(
        Shape& element,
        const NLS::Maths::Vector2 from,
        const NLS::Maths::Vector2 to,
        const NLS::Maths::Color& colour,
        const float thickness)
    {
        const float dx = to.x - from.x;
        const float dy = to.y - from.y;
        const float length = std::sqrt(dx * dx + dy * dy);
        if (length <= 0.0f)
            return;

        // A vertical segment is common in a plot (two equal samples), and normalising by length avoids the
        // division by zero a slope-based normal would hit there.
        const float nx = -dy / length * thickness * 0.5f;
        const float ny = dx / length * thickness * 0.5f;

        const NLS::Maths::Vector2 a { from.x + nx, from.y + ny };
        const NLS::Maths::Vector2 b { to.x + nx, to.y + ny };
        const NLS::Maths::Vector2 c { to.x - nx, to.y - ny };
        const NLS::Maths::Vector2 d { from.x - nx, from.y - ny };

        element.AddShapeTriangle(a, b, c, colour);
        element.AddShapeTriangle(a, c, d, colour);
    }

    // A value's height inside the plot. Not clamped: a sample outside its own range draws past the plot
    // rectangle and is clipped by the element's clip rect, which is how an out-of-range spike is visible
    // as a line leaving the graph rather than as a silently flattened point.
    float ValueY(const double value, const PlotRange& range, const NLS::Maths::Rect& bounds)
    {
        if (!range.IsValid())
            return bounds.y + bounds.height;

        const double fraction = (value - range.minimum) / (range.maximum - range.minimum);
        return static_cast<float>(bounds.y + bounds.height - fraction * bounds.height);
    }

    NLS::Maths::Rect InsetBounds(const NLS::Maths::Rect& bounds, const float padding)
    {
        return {
            bounds.x + padding,
            bounds.y + padding,
            (std::max)(0.0f, bounds.width - padding * 2.0f),
            (std::max)(0.0f, bounds.height - padding * 2.0f) };
    }
} // namespace

NLS::Maths::Vector2 PlotSamplePosition(
    const size_t index,
    const size_t sampleCount,
    const double value,
    const PlotRange& range,
    const NLS::Maths::Rect& bounds)
{
    // A single sample has no interval to be a fraction of, so it sits at the left edge. Placing it at the
    // centre would depend on the rect's width and move when the panel is resized, which for one sample is
    // the least informative place to put it.
    const float x = sampleCount <= 1u
        ? bounds.x
        : static_cast<float>(bounds.x) +
            static_cast<float>(index) / static_cast<float>(sampleCount - 1u) * bounds.width;

    return { x, ValueY(value, range, bounds) };
}

std::unique_ptr<UIElement> BuildPlotElement(const PlotSpec& spec, std::string identity)
{
    auto element = std::make_unique<Shape>(std::move(identity));

    UILayoutParams layout = element->GetLayout();
    if (spec.width > 0.0f)
        layout.size.x = spec.width;
    if (spec.height > 0.0f)
        layout.size.y = spec.height;
    element->SetLayout(layout);

    UIStyle style = element->GetStyle();
    style.backgroundColor = spec.background;
    element->SetStyle(style);
    element->SetInteractive(false);

    const NLS::Maths::Rect bounds { 0.0f, 0.0f, layout.size.x, layout.size.y };
    const auto inner = InsetBounds(bounds, spec.innerPadding);
    if (inner.width <= 0.0f || inner.height <= 0.0f)
        return element;

    for (const auto& series : spec.series)
    {
        if (series.samples.empty())
            continue;

        const size_t count = series.samples.size();
        std::vector<NLS::Maths::Vector2> points;
        points.reserve(count);
        for (size_t index = 0u; index < count; ++index)
            points.push_back(PlotSamplePosition(index, count, series.samples[index], spec.range, inner));

        if (series.style == EPlotStyle::Area)
        {
            // The band is the polygon under the line, closed down to the baseline. Built as one polygon fan
            // rather than one triangle per segment so adjacent segments share an edge and do not show a
            // seam where the anti-aliasing of two separate triangles doubles up.
            std::vector<NLS::Maths::Vector2> band;
            band.reserve(count + 2u);
            for (const auto& point : points)
                band.push_back(point);
            band.push_back({ points.back().x, inner.y + inner.height });
            band.push_back({ points.front().x, inner.y + inner.height });

            // A band whose points wind back on themselves cannot be fanned; a flat series does exactly
            // that, and fanning it draws overlapping triangles that read as a darker stripe. Skipped rather
            // than drawn wrong -- a flat series is legible from its baseline alone.
            element->AddShapePolygon(band, series.colour);
        }

        if (series.style == EPlotStyle::Line || series.style == EPlotStyle::LineWithPoints)
        {
            for (size_t index = 1u; index < points.size(); ++index)
                AddThickSegment(*element, points[index - 1u], points[index], series.colour, 1.0f);

            if (series.style == EPlotStyle::LineWithPoints)
            {
                for (const auto& point : points)
                    element->AddShapeCircle(point, 2.0f, series.colour, 8u);
            }
        }
    }

    return element;
}

std::unique_ptr<UIElement> BuildBarPlotElement(
    const std::vector<double>& samples,
    const PlotRange& range,
    const NLS::Maths::Color colour,
    const float width,
    const float height,
    std::string identity,
    const std::size_t maximumBars)
{
    auto element = std::make_unique<Shape>(std::move(identity));

    UILayoutParams layout = element->GetLayout();
    if (width > 0.0f)
        layout.size.x = width;
    if (height > 0.0f)
        layout.size.y = height;
    element->SetLayout(layout);
    element->SetInteractive(false);

    // A bar plot of a thousand samples in a two-hundred-pixel strip is a solid block, and drawing all
    // thousand is work nobody can see. The caller says how many bars it is worth drawing; zero means every
    // sample.
    size_t count = samples.size();
    if (maximumBars > 0u)
        count = (std::min)(count, maximumBars);
    if (count == 0u || layout.size.x <= 0.0f)
        return element;

    const float barWidth = layout.size.x / static_cast<float>(count);
    const float gap = (std::min)(1.0f, barWidth * 0.2f);
    const float drawWidth = (std::max)(0.5f, barWidth - gap);

    for (size_t index = 0u; index < count; ++index)
    {
        const float x = static_cast<float>(index) * barWidth + gap * 0.5f;
        const float y = ValueY(samples[index], range, { 0.0f, 0.0f, layout.size.x, layout.size.y });
        const float bottom = layout.size.y;
        if (bottom - y <= 0.0f)
            continue;
        element->AddShapeTriangle({ x, y }, { x + drawWidth, y }, { x + drawWidth, bottom }, colour);
        element->AddShapeTriangle({ x, y }, { x + drawWidth, bottom }, { x, bottom }, colour);
    }

    return element;
}
} // namespace NLS::UI
