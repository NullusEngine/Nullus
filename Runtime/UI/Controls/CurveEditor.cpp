#include "UI/Controls/CurveEditor.h"

#include "UI/Controls/ControlGeometry.h"
#include "UI/Rendering/UiPaintContext.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace NLS::UI
{
namespace
{
    constexpr std::array<float, 4> kBackground{ 0.137f, 0.137f, 0.137f, 1.0f };
    constexpr std::array<float, 4> kGridLine{ 0.20f, 0.20f, 0.20f, 1.0f };
    constexpr std::array<float, 4> kZeroLine{ 0.34f, 0.34f, 0.34f, 1.0f };
    constexpr std::array<float, 4> kCurveLine{ 0.68f, 0.78f, 0.96f, 0.95f };
    constexpr std::array<float, 4> kKeyFill{ 0.92f, 0.92f, 0.92f, 1.0f };
    constexpr std::array<float, 4> kKeySelected{ 0.45f, 0.70f, 1.0f, 1.0f };
    constexpr std::array<float, 4> kKeyBorder{ 0.05f, 0.05f, 0.05f, 1.0f };
    constexpr std::array<float, 4> kTangentLine{ 0.55f, 0.58f, 0.62f, 1.0f };

    std::array<float, 4> Scaled(const std::array<float, 4>& color, const float opacity)
    {
        return { color[0], color[1], color[2], color[3] * opacity };
    }

    void AddSegment(UIDrawSnapshot& snapshot, const Maths::Vector2& a, const Maths::Vector2& b,
        const float halfWidth, const std::array<float, 4>& color, const uint32_t clipIndex, const uint64_t sortKey)
    {
        const float dx = b.x - a.x;
        const float dy = b.y - a.y;
        const float length = std::sqrt(dx * dx + dy * dy);
        if (length <= 0.0f)
            return;
        const Maths::Vector2 normal{ -dy / length * halfWidth, dx / length * halfWidth };
        snapshot.AddTriangleFan(
            { { a.x + normal.x, a.y + normal.y }, { b.x + normal.x, b.y + normal.y },
                { b.x - normal.x, b.y - normal.y }, { a.x - normal.x, a.y - normal.y } },
            color, clipIndex, sortKey);
    }

    void AddCircle(UIDrawSnapshot& snapshot, const Maths::Vector2& centre, const float radius,
        const std::array<float, 4>& color, const uint32_t clipIndex, const uint64_t sortKey)
    {
        constexpr int kSegments = 14;
        constexpr float kPi = 3.14159265358979323846f;
        std::vector<std::array<float, 2>> points;
        points.reserve(static_cast<size_t>(kSegments));
        for (int step = 0; step < kSegments; ++step)
        {
            const float angle = static_cast<float>(step) / static_cast<float>(kSegments) * 2.0f * kPi;
            points.push_back({ centre.x + std::cos(angle) * radius, centre.y + std::sin(angle) * radius });
        }
        snapshot.AddTriangleFan(points, color, clipIndex, sortKey);
    }

    float ChannelValue(const CurveKey& key, const int32_t channel, const bool tangentIn)
    {
        const auto index = static_cast<size_t>(std::clamp(channel, 0, 3));
        return tangentIn ? key.inTangent[index] : key.outTangent[index];
    }
}

CurveEditor::CurveEditor(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::CurveEditor, std::move(name), nodeGuid)
{
    AddClass("curve-editor");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);
}

void CurveEditor::Synchronize(const CurveEditorOptions& options)
{
    m_options = options;
    if (m_options.channel < 0)
        m_options.channel = 0;
    if (m_options.channel > 3)
        m_options.channel = 3;

    if (options.resetViewport)
    {
        m_hasUserViewport = false;
        FitViewport();
    }
    else if (options.viewportSpecified)
    {
        if (m_viewport.timeMin != options.viewport.timeMin || m_viewport.timeMax != options.viewport.timeMax ||
            m_viewport.valueMin != options.viewport.valueMin || m_viewport.valueMax != options.viewport.valueMax)
        {
            m_viewport = options.viewport;
            m_hasUserViewport = true;
        }
    }
    else if (!m_hasUserViewport && options.fitToCurve)
    {
        FitViewport();
    }

    if (!m_state.selected.empty() && m_state.selected.front() >= m_options.curve.keys.size())
        m_state.selected.clear();
    if (m_state.dragging >= static_cast<int32_t>(m_options.curve.keys.size()))
        m_state.dragging = -1;

    SetEnabled(!options.control.disabled && !options.control.readOnly);
    MarkPaintDirtyForElement();
}

void CurveEditor::FitViewport()
{
    const auto& keys = m_options.curve.keys;
    if (keys.empty())
    {
        m_viewport = CurveViewport{};
        return;
    }

    const auto channel = static_cast<size_t>(m_options.channel);
    double timeMin = keys.front().time;
    double timeMax = keys.front().time;
    float valueMin = keys.front().value[channel];
    float valueMax = valueMin;
    for (const auto& key : keys)
    {
        timeMin = (std::min)(timeMin, key.time);
        timeMax = (std::max)(timeMax, key.time);
        valueMin = (std::min)(valueMin, key.value[channel]);
        valueMax = (std::max)(valueMax, key.value[channel]);
    }
    if (timeMax - timeMin < 1e-9)
    {
        timeMin -= 0.5;
        timeMax += 0.5;
    }
    else
    {
        const double pad = (timeMax - timeMin) * 0.08;
        timeMin -= pad;
        timeMax += pad;
    }
    if (valueMax - valueMin < 1e-5f)
    {
        valueMin -= 0.5f;
        valueMax += 0.5f;
    }
    else
    {
        const float pad = (valueMax - valueMin) * 0.1f;
        valueMin -= pad;
        valueMax += pad;
    }
    m_viewport.timeMin = timeMin;
    m_viewport.timeMax = timeMax;
    m_viewport.valueMin = valueMin;
    m_viewport.valueMax = valueMax;
}

void CurveEditor::SetSelectedKey(const int32_t index)
{
    m_state.selected.clear();
    if (index >= 0 && static_cast<size_t>(index) < m_options.curve.keys.size())
        m_state.selected.push_back(static_cast<size_t>(index));
    MarkPaintDirtyForElement();
}

void CurveEditor::SelectKey(const int32_t index)
{
    if (GetSelectedKey() == index)
        return;
    SetSelectedKey(index);
    if (OnSelectionChanged)
        OnSelectionChanged(index);
}

void CurveEditor::NotifyCurveChanged()
{
    MarkPaintDirtyForElement();
    if (OnCurveChanged)
        OnCurveChanged(m_options.curve);
}

Maths::Vector2 CurveEditor::KeyPoint(const int32_t index) const
{
    const auto& rect = GetLayoutRect();
    const auto& key = m_options.curve.keys[static_cast<size_t>(index)];
    const auto channel = static_cast<size_t>(m_options.channel);
    return { m_viewport.X(key.time, rect.width), m_viewport.Y(key.value[channel], rect.height) };
}

Maths::Vector2 CurveEditor::TangentHandlePoint(const int32_t index, const int32_t which) const
{
    const auto& keys = m_options.curve.keys;
    const auto& key = keys[static_cast<size_t>(index)];
    const auto channel = static_cast<size_t>(m_options.channel);
    const double span = m_viewport.timeMax - m_viewport.timeMin;
    double reach = span * 0.08;
    if (which == 1 && index > 0)
        reach = (std::min)(reach, (key.time - keys[static_cast<size_t>(index) - 1u].time) * 0.5);
    if (which == 2 && index + 1 < static_cast<int32_t>(keys.size()))
        reach = (std::min)(reach, (keys[static_cast<size_t>(index) + 1u].time - key.time) * 0.5);
    reach = (std::max)(reach, span * 0.005);

    const double handleTime = which == 1 ? key.time - reach : key.time + reach;
    const float slope = ChannelValue(key, m_options.channel, which == 1);
    float handleValue;
    if (std::isinf(slope))
        handleValue = slope > 0.0f ? m_viewport.valueMax : m_viewport.valueMin;
    else
        handleValue = key.value[channel] + slope * static_cast<float>(handleTime - key.time);

    const auto& rect = GetLayoutRect();
    return { m_viewport.X(handleTime, rect.width), m_viewport.Y(handleValue, rect.height) };
}

int32_t CurveEditor::HitKey(const Maths::Vector2 localPoint) const
{
    int32_t best = -1;
    float bestDistance = 9.0f;
    for (size_t index = 0; index < m_options.curve.keys.size(); ++index)
    {
        const auto point = KeyPoint(static_cast<int32_t>(index));
        const float dx = localPoint.x - point.x;
        const float dy = localPoint.y - point.y;
        const float distance = std::sqrt(dx * dx + dy * dy);
        if (distance < bestDistance)
        {
            bestDistance = distance;
            best = static_cast<int32_t>(index);
        }
    }
    return best;
}

int32_t CurveEditor::HitTangentHandle(const Maths::Vector2 localPoint) const
{
    const int32_t selected = GetSelectedKey();
    if (selected < 0)
        return 0;
    for (const int32_t which : { 1, 2 })
    {
        const auto point = TangentHandlePoint(selected, which);
        const float dx = localPoint.x - point.x;
        const float dy = localPoint.y - point.y;
        if (dx * dx + dy * dy <= 64.0f)
            return which;
    }
    return 0;
}

Maths::Vector2 CurveEditor::MeasureContent(const Maths::Vector2 availableContentSize) const
{
    (void)availableContentSize;
    return { 200.0f, 150.0f };
}

void CurveEditor::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;
    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;

    const auto clipIndex = context.GetClipIndex();
    const auto sortKey = static_cast<uint64_t>(context.GetDepth());
    const float opacity = (std::clamp)(GetStyle().opacity, 0.0f, 1.0f);
    auto& snapshot = context.Snapshot();

    snapshot.AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height,
        Scaled(kBackground, opacity), clipIndex, 0u, sortKey);

    if (m_options.showGrid)
    {
        constexpr int kDivisions = 10;
        for (int step = 1; step < kDivisions; ++step)
        {
            const float fraction = static_cast<float>(step) / static_cast<float>(kDivisions);
            const float x = rect.x + rect.width * fraction;
            snapshot.AddQuad(x, rect.y, x + 1.0f, rect.y + rect.height, Scaled(kGridLine, opacity), clipIndex, 0u, sortKey);
            const float y = rect.y + rect.height * fraction;
            snapshot.AddQuad(rect.x, y, rect.x + rect.width, y + 1.0f, Scaled(kGridLine, opacity), clipIndex, 0u, sortKey);
        }
        if (m_viewport.valueMin < 0.0f && m_viewport.valueMax > 0.0f)
        {
            const float y = rect.y + m_viewport.Y(0.0f, rect.height);
            snapshot.AddQuad(rect.x, y, rect.x + rect.width, y + 1.0f, Scaled(kZeroLine, opacity), clipIndex, 0u, sortKey);
        }
        if (m_viewport.timeMin < 0.0 && m_viewport.timeMax > 0.0)
        {
            const float x = rect.x + m_viewport.X(0.0, rect.width);
            snapshot.AddQuad(x, rect.y, x + 1.0f, rect.y + rect.height, Scaled(kZeroLine, opacity), clipIndex, 0u, sortKey);
        }
    }

    const auto channel = static_cast<size_t>(m_options.channel);
    constexpr int kSamples = 160;
    Maths::Vector2 previous{};
    for (int sample = 0; sample < kSamples; ++sample)
    {
        const double time = m_viewport.timeMin +
            (m_viewport.timeMax - m_viewport.timeMin) * static_cast<double>(sample) / static_cast<double>(kSamples - 1);
        const float value = EvaluateCurve(m_options.curve, time, channel);
        const float clamped = (std::clamp)(value, m_viewport.valueMin, m_viewport.valueMax);
        const Maths::Vector2 point{
            rect.x + m_viewport.X(time, rect.width),
            rect.y + m_viewport.Y(clamped, rect.height) };
        if (sample > 0)
            AddSegment(snapshot, previous, point, 1.0f, Scaled(kCurveLine, opacity), clipIndex, sortKey + 1u);
        previous = point;
    }

    if (!m_options.showKeys)
        return;

    const int32_t selected = GetSelectedKey();
    for (size_t index = 0; index < m_options.curve.keys.size(); ++index)
    {
        const auto local = KeyPoint(static_cast<int32_t>(index));
        const Maths::Vector2 centre{ rect.x + local.x, rect.y + local.y };
        AddCircle(snapshot, centre, 5.5f, Scaled(kKeyBorder, opacity), clipIndex, sortKey + 2u);
        AddCircle(snapshot, centre, 4.0f,
            Scaled(static_cast<int32_t>(index) == selected ? kKeySelected : kKeyFill, opacity), clipIndex, sortKey + 3u);
    }

    if (selected >= 0 && m_options.interactive)
    {
        const auto centreLocal = KeyPoint(selected);
        const Maths::Vector2 centre{ rect.x + centreLocal.x, rect.y + centreLocal.y };
        for (const int32_t which : { 1, 2 })
        {
            const auto handleLocal = TangentHandlePoint(selected, which);
            const Maths::Vector2 handle{ rect.x + handleLocal.x, rect.y + handleLocal.y };
            AddSegment(snapshot, centre, handle, 0.5f, Scaled(kTangentLine, opacity), clipIndex, sortKey + 2u);
            snapshot.AddQuad(handle.x - 3.5f, handle.y - 3.5f, handle.x + 3.5f, handle.y + 3.5f,
                Scaled(kKeySelected, opacity), clipIndex, 0u, sortKey + 3u);
        }
    }

    if (m_boxSelecting)
    {
        const float left = rect.x + (std::clamp)((std::min)(m_boxAnchor.x, m_boxCurrent.x), 0.0f, rect.width);
        const float right = rect.x + (std::clamp)((std::max)(m_boxAnchor.x, m_boxCurrent.x), 0.0f, rect.width);
        const float top = rect.y + (std::clamp)((std::min)(m_boxAnchor.y, m_boxCurrent.y), 0.0f, rect.height);
        const float bottom = rect.y + (std::clamp)((std::max)(m_boxAnchor.y, m_boxCurrent.y), 0.0f, rect.height);
        const std::array<float, 4> fill{ 0.30f, 0.50f, 0.90f, 0.25f * opacity };
        const std::array<float, 4> border{ 0.30f, 0.50f, 0.90f, 0.85f * opacity };
        snapshot.AddQuad(left, top, right, bottom, fill, clipIndex, 0u, sortKey + 4u);
        snapshot.AddQuad(left, top, right, top + 1.0f, border, clipIndex, 0u, sortKey + 4u);
        snapshot.AddQuad(left, bottom - 1.0f, right, bottom, border, clipIndex, 0u, sortKey + 4u);
        snapshot.AddQuad(left, top, left + 1.0f, bottom, border, clipIndex, 0u, sortKey + 4u);
        snapshot.AddQuad(right - 1.0f, top, right, bottom, border, clipIndex, 0u, sortKey + 4u);
    }
}

bool CurveEditor::HandleWheel(const double delta)
{
    if (!m_options.interactive || m_options.control.disabled || m_options.control.readOnly || delta == 0.0)
        return false;
    const double factor = delta > 0.0 ? 0.9 : 1.0 / 0.9;
    const double timeSpan = (m_viewport.timeMax - m_viewport.timeMin) * factor;
    const float valueSpan = (m_viewport.valueMax - m_viewport.valueMin) * static_cast<float>(factor);
    if (timeSpan < 1e-4 || valueSpan < 1e-4f)
        return false;
    m_viewport.Zoom((m_viewport.timeMin + m_viewport.timeMax) * 0.5,
        (m_viewport.valueMin + m_viewport.valueMax) * 0.5f, factor);
    m_hasUserViewport = true;
    MarkPaintDirtyForElement();
    return true;
}

void CurveEditor::OnDefaultAction(UIEvent& event)
{
    const bool active = m_options.interactive && !m_options.control.disabled && !m_options.control.readOnly;
    if (!active)
        return;

    const auto& layoutRect = GetLayoutRect();
    if (layoutRect.width <= 0.0f || layoutRect.height <= 0.0f)
        return;
    const Maths::Vector2 local = event.position - GetSurfaceOrigin(*this);
    const double curveTime = m_viewport.Time(local.x, layoutRect.width);
    const float curveValue = m_viewport.Value(local.y, layoutRect.height);
    const auto channel = static_cast<size_t>(m_options.channel);

    if (event.type == UIEventType::PointerDown)
    {
        const int32_t hitKey = HitKey(local);
        if ((event.modifiers & UIInputModifierAlt) != 0u && hitKey >= 0)
        {
            if (m_options.curve.keys.size() > 1u)
            {
                m_options.curve.keys.erase(m_options.curve.keys.begin() + hitKey);
                SelectKey((std::min)(hitKey, static_cast<int32_t>(m_options.curve.keys.size()) - 1));
                NotifyCurveChanged();
            }
            event.consumed = true;
            return;
        }

        if (event.clickCount >= 2u)
        {
            if (hitKey >= 0)
            {
                SelectKey(hitKey);
            }
            else
            {
                // The key lands on the curve itself, with the segment's slope as its tangents: a
                // key added inside a segment must not change the curve's shape around it.
                CurveKey added;
                for (size_t ch = 0; ch < 4u; ++ch)
                    added.value[ch] = EvaluateCurve(m_options.curve, curveTime, ch);
                added.time = curveTime;
                size_t insertAt = 0;
                while (insertAt < m_options.curve.keys.size() && m_options.curve.keys[insertAt].time < curveTime)
                    ++insertAt;
                for (size_t ch = 0; ch < 4u; ++ch)
                {
                    float slope = 0.0f;
                    if (insertAt > 0u && insertAt < m_options.curve.keys.size())
                    {
                        const auto& before = m_options.curve.keys[insertAt - 1u];
                        const auto& after = m_options.curve.keys[insertAt];
                        const double dt = after.time - before.time;
                        slope = dt > 0.0 ? (after.value[ch] - before.value[ch]) / static_cast<float>(dt) : 0.0f;
                    }
                    else if (insertAt > 0u)
                    {
                        slope = m_options.curve.keys[insertAt - 1u].outTangent[ch];
                    }
                    else if (insertAt < m_options.curve.keys.size())
                    {
                        slope = m_options.curve.keys[insertAt].inTangent[ch];
                    }
                    added.inTangent[ch] = slope;
                    added.outTangent[ch] = slope;
                }
                m_options.curve.keys.insert(
                    m_options.curve.keys.begin() + static_cast<std::ptrdiff_t>(insertAt), added);
                SelectKey(static_cast<int32_t>(insertAt));
                NotifyCurveChanged();
            }
            const int32_t selected = GetSelectedKey();
            if (selected >= 0)
            {
                m_draggingKey = true;
                m_state.dragging = selected;
                m_dragStartTime = curveTime;
                m_dragStartValue = curveValue;
                m_keyStartTime = m_options.curve.keys[static_cast<size_t>(selected)].time;
                m_keyStartValue = m_options.curve.keys[static_cast<size_t>(selected)].value[channel];
                event.requestPointerCapture = true;
            }
            event.consumed = true;
            return;
        }

        if (const int32_t tangent = HitTangentHandle(local); tangent != 0)
        {
            m_draggingTangent = tangent;
            m_state.tangent = tangent;
            event.requestPointerCapture = true;
            event.consumed = true;
            return;
        }

        if (hitKey >= 0)
        {
            // Grabbing an already-selected key keeps a box selection intact so the whole set
            // moves together; grabbing an unselected one starts a fresh single selection.
            const bool alreadySelected = std::find(m_state.selected.begin(), m_state.selected.end(),
                static_cast<size_t>(hitKey)) != m_state.selected.end();
            if (!alreadySelected)
                SelectKey(hitKey);
            m_draggingKey = true;
            m_state.dragging = hitKey;
            m_dragStartTime = curveTime;
            m_dragStartValue = curveValue;
            m_keyStartTime = m_options.curve.keys[static_cast<size_t>(hitKey)].time;
            m_keyStartValue = m_options.curve.keys[static_cast<size_t>(hitKey)].value[channel];
            event.requestPointerCapture = true;
            event.consumed = true;
            return;
        }

        if ((event.modifiers & UIInputModifierAlt) != 0u)
        {
            // Alt+drag pans; a plain left-drag on empty space box-selects instead.
            m_panning = true;
            m_lastPoint = local;
        }
        else
        {
            m_boxSelecting = true;
            m_boxAnchor = local;
            m_boxCurrent = local;
        }
        event.requestPointerCapture = true;
        event.consumed = true;
        return;
    }

    if (event.type == UIEventType::PointerMove)
    {
        if (m_draggingTangent != 0)
        {
            const int32_t selected = GetSelectedKey();
            if (selected < 0)
                return;
            auto& key = m_options.curve.keys[static_cast<size_t>(selected)];
            const double dt = curveTime - key.time;
            float slope;
            if (std::abs(dt) < 1e-9)
                slope = (curveValue >= key.value[channel] ? 1.0f : -1.0f) *
                    std::numeric_limits<float>::infinity();
            else
                slope = (curveValue - key.value[channel]) / static_cast<float>(dt);
            if (m_draggingTangent == 1)
                key.inTangent[channel] = slope;
            else
                key.outTangent[channel] = slope;
            // Bit 8 of weightedMode marks broken tangents for this key: the two handles then move
            // independently. The bit rides the serialized weightedMode int, so it survives the
            // engine conversion without a new field neither side can store.
            const bool brokenTangents = (key.weightedMode & 256) != 0;
            if (m_options.linkTangents && !brokenTangents)
            {
                key.inTangent[channel] = slope;
                key.outTangent[channel] = slope;
            }
            NotifyCurveChanged();
            event.consumed = true;
            return;
        }
        if (m_draggingKey)
        {
            const int32_t selected = GetSelectedKey();
            if (selected < 0)
                return;
            double targetTime = m_keyStartTime + (curveTime - m_dragStartTime);
            float targetValue = m_keyStartValue + (curveValue - m_dragStartValue);
            if (m_options.snapTime > 0.0f)
                targetTime = std::round(targetTime / m_options.snapTime) * m_options.snapTime;
            if (m_options.snapValue > 0.0f)
                targetValue = std::round(targetValue / m_options.snapValue) * m_options.snapValue;
            if (MoveCurveKeys(m_options.curve, m_state.selected,
                    targetTime - m_keyStartTime, targetValue - m_keyStartValue, channel))
                NotifyCurveChanged();
            event.consumed = true;
            return;
        }
        if (m_boxSelecting)
        {
            m_boxCurrent = local;
            MarkPaintDirtyForElement();
            event.consumed = true;
            return;
        }
        if (m_panning)
        {
            const float dx = local.x - m_lastPoint.x;
            const float dy = local.y - m_lastPoint.y;
            m_lastPoint = local;
            const double timeSpan = m_viewport.timeMax - m_viewport.timeMin;
            const float valueSpan = m_viewport.valueMax - m_viewport.valueMin;
            const double shiftTime = dx / layoutRect.width * timeSpan;
            const float shiftValue = dy / layoutRect.height * valueSpan;
            m_viewport.timeMin -= shiftTime;
            m_viewport.timeMax -= shiftTime;
            m_viewport.valueMin += shiftValue;
            m_viewport.valueMax += shiftValue;
            m_hasUserViewport = true;
            MarkPaintDirtyForElement();
            event.consumed = true;
            return;
        }
        return;
    }

    if (event.type == UIEventType::PointerUp || event.type == UIEventType::PointerCancel)
    {
        if (m_boxSelecting && event.type == UIEventType::PointerUp)
        {
            const float left = (std::min)(m_boxAnchor.x, local.x);
            const float right = (std::max)(m_boxAnchor.x, local.x);
            const float top = (std::min)(m_boxAnchor.y, local.y);
            const float bottom = (std::max)(m_boxAnchor.y, local.y);
            std::vector<size_t> selected;
            for (size_t index = 0; index < m_options.curve.keys.size(); ++index)
            {
                const auto point = KeyPoint(static_cast<int32_t>(index));
                if (point.x >= left && point.x <= right && point.y >= top && point.y <= bottom)
                    selected.push_back(index);
            }
            m_state.selected = selected;
            if (OnSelectionChanged)
                OnSelectionChanged(selected.empty() ? -1 : static_cast<int32_t>(selected.front()));
        }
        m_boxSelecting = false;
        m_draggingKey = false;
        m_draggingTangent = 0;
        m_state.dragging = -1;
        m_state.tangent = 0;
        m_panning = false;
        MarkPaintDirtyForElement();
    }
}
}
