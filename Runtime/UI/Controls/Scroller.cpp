#include "UI/Controls/Scroller.h"

#include "UI/Controls/ControlGeometry.h"
#include "UI/Rendering/UiPaintContext.h"
#include "UI/Controls/ScrollView.h"

#include <algorithm>
#include <array>

namespace NLS::UI
{
namespace
{
    // UI Toolkit default scroller metrics and dark-theme colours.
    constexpr float kButtonLength = 16.0f;
    constexpr float kThumbCrossSize = 12.0f;
    constexpr float kThumbMinLength = 20.0f;
    constexpr float kThumbRadius = 6.0f;
    constexpr float kThumbBorderWidth = 1.0f;
    const Maths::Color kGrooveColor{0.0f, 0.0f, 0.0f, 0.05098039f};
    const Maths::Color kGrooveBorderColor{0.0f, 0.0f, 0.0f, 0.1019608f};
    const Maths::Color kThumbColor{0.37254903f, 0.37254903f, 0.37254903f, 1.0f};
    const Maths::Color kThumbBorderColor{0.19607843f, 0.19607843f, 0.19607843f, 1.0f};
    const Maths::Color kButtonHoverColor{0.28627452f, 0.28627452f, 0.28627452f, 1.0f};
    const Maths::Color kButtonGlyphColor{0.75f, 0.75f, 0.75f, 1.0f};
}

Scroller::Scroller(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Scrollbar, std::move(name), nodeGuid)
{
    // A scrollbar is meaningful only after its bound view has a measured viewport and reports overflow.
    // Keep it out of the initial tree while layout is pending; RefreshFromScrollView makes it visible when needed.
    SetVisible(false);
    SetInteractive(true);
    AddClass("scroller");
}

void Scroller::SetFieldValue(const float value)
{
    const float clamped = (std::clamp)(value, 0.0f, 1.0f);
    if (m_value == clamped)
        return;
    m_value = clamped;
    if (m_scrollView && !m_syncingScrollView)
    {
        const auto maxOffset = m_scrollView->GetMaxOffset();
        const auto current = m_scrollView->GetScrollOffset();
        m_syncingScrollView = true;
        m_scrollView->SetOffset(m_direction == UISliderDirection::Vertical
            ? NLS::Maths::Vector2{ current.x, m_value * maxOffset.y }
            : NLS::Maths::Vector2{ m_value * maxOffset.x, current.y });
        m_syncingScrollView = false;
    }
    if (OnValueChanged)
        OnValueChanged(m_value);
    MarkPaintDirty();
}

void Scroller::BindScrollView(ScrollView* scrollView)
{
    if (m_scrollView == scrollView)
        return;
    m_scrollView = scrollView;
    if (m_scrollView)
    {
        m_scrollView->SetScrollChangedCallback([this](const NLS::Maths::Vector2) { RefreshFromScrollView(); });
        RefreshFromScrollView();
    }
}

void Scroller::RefreshFromScrollView()
{
    if (!m_scrollView || m_syncingScrollView)
        return;
    const auto maxOffset = m_scrollView->GetMaxOffset();
    const auto current = m_scrollView->GetScrollOffset();
    const float travel = m_direction == UISliderDirection::Vertical ? maxOffset.y : maxOffset.x;
    const float position = m_direction == UISliderDirection::Vertical ? current.y : current.x;
    const float extent = m_direction == UISliderDirection::Vertical
        ? m_scrollView->GetContentExtent().y : m_scrollView->GetContentExtent().x;
    const float view = m_direction == UISliderDirection::Vertical
        ? m_scrollView->GetViewExtent().y : m_scrollView->GetViewExtent().x;
    // Documents are rebuilt into candidate trees before layout. Their scroll view has no measured viewport yet, and
    // the reconciler copies the candidate's style onto the retained element; do not publish a false "no overflow"
    // visibility result until that viewport is known.
    if (view <= 0.0f)
        return;
    SetVisible(travel > 0.0f);
    SetInteractive(travel > 0.0f);
    SetPageSize(extent > 0.0f && view > 0.0f ? (std::min)(1.0f, view / extent) : 1.0f);
    m_syncingScrollView = true;
    const float value = travel > 0.0f ? position / travel : 0.0f;
    SetFieldValue(value);
    m_syncingScrollView = false;
}

void Scroller::SetPageSize(const float pageSize)
{
    const float clamped = (std::clamp)(pageSize, 0.0f, 1.0f);
    if (m_pageSize == clamped)
        return;
    m_pageSize = clamped;
    MarkPaintDirty();
}

void Scroller::SetDirection(const UISliderDirection direction)
{
    m_direction = direction;
    MarkPaintDirty();
}

float Scroller::ButtonLength(const float length) const
{
    return (std::min)(kButtonLength, (std::max)(0.0f, length * 0.5f));
}

float Scroller::ThumbLength(const float travel) const
{
    if (travel <= 0.0f)
        return 0.0f;
    return (std::clamp)((std::max)(m_pageSize * travel, (std::min)(kThumbMinLength, travel)), 0.0f, travel);
}

void Scroller::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;
    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;

    const auto clipIndex = context.GetClipIndex();
    const auto depth = static_cast<uint64_t>(context.GetDepth());
    const auto& style = GetStyle();
    const float opacity = (std::clamp)(style.opacity, 0.0f, 1.0f);
    auto& snapshot = context.Snapshot();
    const bool vertical = m_direction == UISliderDirection::Vertical;
    const float length = vertical ? rect.height : rect.width;
    const float cross = vertical ? rect.width : rect.height;
    const float button = ButtonLength(length);
    const float travel = (std::max)(0.0f, length - button * 2.0f);
    const float thumbLen = ThumbLength(travel);
    const float thumbStart = button + m_value * (std::max)(0.0f, travel - thumbLen);
    const float pointerPx = m_pointerAlong * length;
    const bool pointerKnown = IsHovered() && m_pointerAlong >= 0.0f;
    const bool lowHovered = pointerKnown && pointerPx < button;
    const bool highHovered = pointerKnown && pointerPx > length - button;
    const bool thumbHovered = pointerKnown && pointerPx >= thumbStart && pointerPx <= thumbStart + thumbLen;

    const auto groove = style.backgroundColor.a > 0.0f ? style.backgroundColor : kGrooveColor;
    const std::array<float, 4> groovePaint{ groove.r, groove.g, groove.b, opacity * groove.a };
    snapshot.AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height,
        groovePaint, clipIndex, 0u, depth);
    const std::array<float, 4> grooveBorderPaint{ kGrooveBorderColor.r, kGrooveBorderColor.g,
        kGrooveBorderColor.b, opacity * kGrooveBorderColor.a };
    if (vertical && rect.width >= 1.0f)
        snapshot.AddQuad(rect.x, rect.y, rect.x + 1.0f, rect.y + rect.height,
            grooveBorderPaint, clipIndex, 0u, depth);
    else if (!vertical && rect.height >= 1.0f)
        snapshot.AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + 1.0f,
            grooveBorderPaint, clipIndex, 0u, depth);

    const auto paintButton = [&](const bool high)
    {
        const float along = high ? length - button * 0.5f : button * 0.5f;
        const bool hovered = high ? highHovered : lowHovered;
        if (hovered)
        {
            const std::array<float, 4> hoverPaint{ kButtonHoverColor.r, kButtonHoverColor.g,
                kButtonHoverColor.b, opacity * kButtonHoverColor.a };
            if (vertical)
                snapshot.AddQuad(rect.x, high ? rect.y + length - button : rect.y,
                    rect.x + rect.width, high ? rect.y + length : rect.y + button,
                    hoverPaint, clipIndex, 0u, depth + 1u);
            else
                snapshot.AddQuad(high ? rect.x + length - button : rect.x, rect.y,
                    high ? rect.x + length : rect.x + button, rect.y + rect.height,
                    hoverPaint, clipIndex, 0u, depth + 1u);
        }
        const Maths::Color glyphBase = hovered ? Maths::Color{1.0f, 1.0f, 1.0f, 1.0f} : kButtonGlyphColor;
        const std::array<float, 4> glyphPaint{ glyphBase.r, glyphBase.g, glyphBase.b, opacity * glyphBase.a };
        constexpr float kGlyphHalf = 3.5f;
        constexpr float kGlyphDepth = 2.5f;
        if (vertical)
        {
            const float cx = rect.x + cross * 0.5f;
            const float cy = rect.y + along;
            if (!high)
                snapshot.AddTriangle({cx - kGlyphHalf, cy + kGlyphDepth}, {cx + kGlyphHalf, cy + kGlyphDepth},
                    {cx, cy - kGlyphDepth}, glyphPaint, clipIndex, depth + 1u);
            else
                snapshot.AddTriangle({cx - kGlyphHalf, cy - kGlyphDepth}, {cx + kGlyphHalf, cy - kGlyphDepth},
                    {cx, cy + kGlyphDepth}, glyphPaint, clipIndex, depth + 1u);
        }
        else
        {
            const float cx = rect.x + along;
            const float cy = rect.y + cross * 0.5f;
            if (!high)
                snapshot.AddTriangle({cx + kGlyphDepth, cy - kGlyphHalf}, {cx + kGlyphDepth, cy + kGlyphHalf},
                    {cx - kGlyphDepth, cy}, glyphPaint, clipIndex, depth + 1u);
            else
                snapshot.AddTriangle({cx - kGlyphDepth, cy - kGlyphHalf}, {cx - kGlyphDepth, cy + kGlyphHalf},
                    {cx + kGlyphDepth, cy}, glyphPaint, clipIndex, depth + 1u);
        }
    };
    if (button > 0.0f)
    {
        paintButton(false);
        paintButton(true);
    }

    if (thumbLen > 0.0f && cross > 0.0f)
    {
        const float thumbCross = (std::min)(kThumbCrossSize, cross);
        const float crossStart = (cross - thumbCross) * 0.5f;
        auto thumbColor = style.colorSpecified ? style.color : kThumbColor;
        auto thumbBorder = style.colorSpecified
            ? MixColor(style.color, Maths::Color{0.0f, 0.0f, 0.0f, style.color.a}, 0.45f)
            : kThumbBorderColor;
        if (m_dragging || thumbHovered)
            thumbColor = MixColor(thumbColor, Maths::Color{1.0f, 1.0f, 1.0f, thumbColor.a},
                style.colorSpecified ? 0.12f : 0.056f);
        const std::array<float, 4> borderPaint{ thumbBorder.r, thumbBorder.g, thumbBorder.b,
            opacity * thumbBorder.a };
        const std::array<float, 4> thumbPaint{ thumbColor.r, thumbColor.g, thumbColor.b,
            opacity * thumbColor.a };
        const float left = vertical ? rect.x + crossStart : rect.x + thumbStart;
        const float top = vertical ? rect.y + thumbStart : rect.y + crossStart;
        const float right = vertical ? left + thumbCross : left + thumbLen;
        const float bottom = vertical ? top + thumbLen : top + thumbCross;
        AddRoundedRect(snapshot, left, top, right, bottom, kThumbRadius, borderPaint, clipIndex, depth + 1u);
        if (right - left > kThumbBorderWidth * 2.0f && bottom - top > kThumbBorderWidth * 2.0f)
            AddRoundedRect(snapshot, left + kThumbBorderWidth, top + kThumbBorderWidth,
                right - kThumbBorderWidth, bottom - kThumbBorderWidth,
                (std::max)(0.0f, kThumbRadius - kThumbBorderWidth), thumbPaint, clipIndex, depth + 2u);
    }
}

void Scroller::OnDefaultAction(UIEvent& event)
{
    const auto rect = GetLayoutRect();
    const float length = m_direction == UISliderDirection::Vertical ? rect.height : rect.width;
    if (length <= 0.0f)
        return;
    const auto surfaceOrigin = GetSurfaceOrigin(*this);
    const float position = m_direction == UISliderDirection::Vertical
        ? (std::clamp)((event.position.y - surfaceOrigin.y) / length, 0.0f, 1.0f)
        : (std::clamp)((event.position.x - surfaceOrigin.x) / length, 0.0f, 1.0f);
    if (event.type == UIEventType::PointerMove || event.type == UIEventType::PointerDown)
        m_pointerAlong = position;
    const float button = ButtonLength(length);
    const float travel = (std::max)(0.0f, length - button * 2.0f);
    const float thumbLen = ThumbLength(travel);
    const float thumbStart = button + m_value * (std::max)(0.0f, travel - thumbLen);
    const float pointerPx = position * length;
    if (event.type == UIEventType::PointerDown && pointerPx < button)
    {
        SetFieldValue(m_value - m_pageSize);
        event.consumed = true;
        MarkPaintDirty();
        return;
    }
    if (event.type == UIEventType::PointerDown && pointerPx > length - button)
    {
        SetFieldValue(m_value + m_pageSize);
        event.consumed = true;
        MarkPaintDirty();
        return;
    }
    if (event.type == UIEventType::PointerDown)
    {
        // Slider behaviour: pressing the thumb keeps the grab offset, pressing the track
        // jumps the thumb so the pointer lands at its centre.
        const bool onThumb = pointerPx >= thumbStart && pointerPx <= thumbStart + thumbLen;
        m_dragGrabOffset = onThumb ? pointerPx - thumbStart : thumbLen * 0.5f;
        m_dragging = true;
        event.requestPointerCapture = true;
    }
    if ((event.type == UIEventType::PointerDown || event.type == UIEventType::PointerMove) && m_dragging)
    {
        const float valueTravel = travel - thumbLen;
        if (valueTravel > 0.0f)
            SetFieldValue((pointerPx - m_dragGrabOffset - button) / valueTravel);
        event.consumed = true;
        return;
    }
    if (event.type == UIEventType::PointerMove)
        MarkPaintDirty();
    if ((event.type == UIEventType::PointerUp || event.type == UIEventType::PointerCancel) && m_dragging)
    {
        m_dragging = false;
        event.consumed = true;
        return;
    }
    if (event.type == UIEventType::Click)
        event.consumed = true;
}
}
