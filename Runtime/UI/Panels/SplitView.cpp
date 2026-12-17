#include "UI/Panels/SplitView.h"

#include "UI/Panels/DockArea.h"
#include "UI/Panels/DockWindow.h"
#include "UI/Panels/GUIView.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <unordered_set>
#include <utility>

namespace NLS::UI
{
namespace
{
constexpr std::array<float, 4> kSeparatorColour{0.06f, 0.06f, 0.07f, 1.0f};
constexpr float kSplitterGrabDistance = 5.0f;

float RoundToPixelGrid(const float value, const float scale)
{
    const float safeScale = scale > 0.0f ? scale : 1.0f;
    return std::round(value * safeScale) / safeScale;
}

bool Contains(const NLS::Maths::Rect& rect, const NLS::Maths::Vector2 point)
{
    return point.x >= rect.x && point.x < rect.x + rect.width
           && point.y >= rect.y && point.y < rect.y + rect.height;
}

NLS::Maths::Rect RootEdgeRect(const NLS::Maths::Rect& rect, const DockDropZone zone)
{
    constexpr float thickness = 70.0f;
    constexpr float offsetVertical = 70.0f;
    constexpr float offsetHorizontal = 50.0f;
    switch (zone)
    {
    case DockDropZone::Left:
        return { rect.x - offsetHorizontal, rect.y, thickness, rect.height };
    case DockDropZone::Right:
        return { rect.x + rect.width - thickness + offsetHorizontal, rect.y, thickness, rect.height };
    case DockDropZone::Top:
        return { rect.x, rect.y - offsetVertical, rect.width, thickness };
    case DockDropZone::Bottom:
        return { rect.x, rect.y + rect.height - thickness + offsetVertical, rect.width, thickness };
    default:
        return {};
    }
}

NLS::Maths::Rect RootPreviewRect(const NLS::Maths::Rect& rect, const DockDropZone zone)
{
    constexpr float thickness = 200.0f;
    switch (zone)
    {
    case DockDropZone::Left: return { rect.x, rect.y, thickness, rect.height };
    case DockDropZone::Right: return { rect.x + rect.width - thickness, rect.y, thickness, rect.height };
    case DockDropZone::Top: return { rect.x, rect.y, rect.width, thickness };
    case DockDropZone::Bottom: return { rect.x, rect.y + rect.height - thickness, rect.width, thickness };
    default: return {};
    }
}

float ParseFloat(const std::string& text, bool& ok)
{
    char* end = nullptr;
    const float value = std::strtof(text.c_str(), &end);
    ok = end != text.c_str() && end == text.data() + text.size() && std::isfinite(value);
    return value;
}

std::vector<std::string> SplitTabs(const std::string& line)
{
    std::vector<std::string> tokens;
    std::string token;
    std::istringstream stream(line);
    while (std::getline(stream, token, '\t'))
        tokens.push_back(token);
    return tokens;
}

void CaptureNode(const DockView& node, std::ostringstream& out)
{
    if (node.IsDockArea())
    {
        const auto& area = static_cast<const DockArea&>(node);
        out << "L\t" << area.GetSelectedIndex();
        for (std::size_t index = 0u; index < area.GetPaneCount(); ++index)
        {
            const auto* pane = area.GetPane(index);
            out << '\t' << (pane != nullptr ? pane->GetIdentity() : std::string());
        }
        out << '\n';
        return;
    }

    const auto& split = static_cast<const SplitView&>(node);
    if (split.GetChildCount() == 0u)
        return;
    // A single-child split is an implementation wrapper, not a layout instruction. Flattening it
    // keeps the saved tree identical to the tree the user sees.
    if (split.GetChildCount() == 1u)
    {
        CaptureNode(*split.GetChild(0u), out);
        return;
    }

    out << "S\t" << (split.GetOrientation() == DockSplitOrientation::Horizontal ? 'H' : 'V');
    if (split.GetChildCount() == 2u)
    {
        float first = split.GetChildWeight(0u);
        float second = split.GetChildWeight(1u);
        const float total = first + second;
        const float ratio = total > 0.000001f ? first / total : 0.5f;
        out << '\t' << ratio << '\n';
    }
    else
    {
        out << '\t' << split.GetChildCount();
        float total = 0.0f;
        for (std::size_t index = 0u; index < split.GetChildCount(); ++index)
            total += (std::max)(0.0f, split.GetChildWeight(index));
        for (std::size_t index = 0u; index < split.GetChildCount(); ++index)
        {
            const float weight = (std::max)(0.0f, split.GetChildWeight(index));
            out << '\t' << (total > 0.000001f ? weight / total : 1.0f / split.GetChildCount());
        }
        out << '\n';
    }

    for (std::size_t index = 0u; index < split.GetChildCount(); ++index)
        CaptureNode(*split.GetChild(index), out);
}
} // namespace

SplitView::SplitView(const DockSplitOrientation orientation)
    : m_orientation(orientation)
{
}

void SplitView::SetOrientation(const DockSplitOrientation orientation)
{
    if (m_orientation == orientation)
        return;
    m_orientation = orientation;
    Reflow();
}

DockView* SplitView::GetChild(const std::size_t index) const
{
    return index < m_children.size() ? m_children[index].get() : nullptr;
}

std::size_t SplitView::IndexOfChild(const DockView& child) const
{
    for (std::size_t index = 0u; index < m_children.size(); ++index)
        if (m_children[index].get() == &child)
            return index;
    return static_cast<std::size_t>(-1);
}

DockView& SplitView::AddChild(std::unique_ptr<DockView> child, const std::size_t index,
    const float weight)
{
    const std::size_t insert = index == static_cast<std::size_t>(-1) || index > m_children.size()
        ? m_children.size() : index;
    DockView& reference = *child;
    child->SetParent(this);
    child->SetWindow(m_window);
    child->SetDPI(GetDPI());
    m_children.insert(m_children.begin() + static_cast<std::ptrdiff_t>(insert), std::move(child));
    m_weights.insert(m_weights.begin() + static_cast<std::ptrdiff_t>(insert),
        (std::max)(0.0f, weight));
    Reflow();
    return reference;
}

std::unique_ptr<DockView> SplitView::RemoveChild(DockView& child)
{
    const std::size_t index = IndexOfChild(child);
    if (index == static_cast<std::size_t>(-1))
        return nullptr;

    // RemoveChildNice gives the freed space to the immediate neighbours instead of
    // spreading it across every remaining child. The weights are relative, so donating the
    // removed weight to neighbours reproduces that intent before the next reflow normalizes.
    if (index < m_weights.size())
    {
        const float removedWeight = m_weights[index];
        if (index > 0u)
            m_weights[index - 1u] += removedWeight * (index + 1u < m_children.size() ? 0.5f : 1.0f);
        if (index + 1u < m_children.size())
            m_weights[index + 1u] += removedWeight * (index > 0u ? 0.5f : 1.0f);
    }

    std::unique_ptr<DockView> owned = std::move(m_children[index]);
    m_children.erase(m_children.begin() + static_cast<std::ptrdiff_t>(index));
    m_weights.erase(m_weights.begin() + static_cast<std::ptrdiff_t>(index));
    owned->SetParent(nullptr);
    owned->SetWindow(nullptr);
    Reflow();
    return owned;
}

void SplitView::TakeAllChildren(std::vector<std::unique_ptr<DockView>>& children,
    std::vector<float>& weights)
{
    children = std::move(m_children);
    weights = std::move(m_weights);
    m_children.clear();
    m_weights.clear();
}

void SplitView::Cleanup()
{
    for (std::size_t index = 0u; index < m_children.size();)
    {
        if (m_children[index] == nullptr || !m_children[index]->IsSplitView())
        {
            ++index;
            continue;
        }
        auto* split = static_cast<SplitView*>(m_children[index].get());
        split->Cleanup();
        if (split->GetChildCount() == 0u)
        {
            std::unique_ptr<DockView> removed = std::move(m_children[index]);
            m_children.erase(m_children.begin() + static_cast<std::ptrdiff_t>(index));
            m_weights.erase(m_weights.begin() + static_cast<std::ptrdiff_t>(index));
            removed->SetParent(nullptr);
            removed->SetWindow(nullptr);
            continue;
        }
        if (split->GetChildCount() == 1u)
        {
            std::vector<std::unique_ptr<DockView>> takenChildren;
            std::vector<float> takenWeights;
            split->TakeAllChildren(takenChildren, takenWeights);
            m_children[index] = std::move(takenChildren.front());
            m_children[index]->SetParent(this);
            m_children[index]->SetWindow(GetWindow());
            ++index;
            continue;
        }
        if (split->GetOrientation() == m_orientation)
        {
            std::vector<std::unique_ptr<DockView>> takenChildren;
            std::vector<float> takenWeights;
            split->TakeAllChildren(takenChildren, takenWeights);
            m_children.erase(m_children.begin() + static_cast<std::ptrdiff_t>(index));
            m_weights.erase(m_weights.begin() + static_cast<std::ptrdiff_t>(index));
            std::size_t insertAt = index;
            for (std::size_t childIndex = 0u; childIndex < takenChildren.size(); ++childIndex)
            {
                auto& child = takenChildren[childIndex];
                child->SetParent(this);
                child->SetWindow(GetWindow());
                m_children.insert(m_children.begin() + static_cast<std::ptrdiff_t>(insertAt), std::move(child));
                m_weights.insert(m_weights.begin() + static_cast<std::ptrdiff_t>(insertAt),
                    takenWeights[childIndex]);
                ++insertAt;
            }
            index = insertAt;
            continue;
        }
        ++index;
    }
    Reflow();
}

void SplitView::ClearChildren()
{
    for (auto& child : m_children)
    {
        if (child != nullptr)
        {
            child->SetParent(nullptr);
            child->SetWindow(nullptr);
        }
    }
    m_children.clear();
    m_weights.clear();
}

void SplitView::PruneEmpty()
{
    for (std::size_t index = 0u; index < m_children.size();)
    {
        auto* split = m_children[index] != nullptr && m_children[index]->IsSplitView()
            ? static_cast<SplitView*>(m_children[index].get()) : nullptr;
        if (split == nullptr)
        {
            ++index;
            continue;
        }
        split->PruneEmpty();
        if (split->GetChildCount() != 0u)
        {
            ++index;
            continue;
        }
        std::unique_ptr<DockView> removed = std::move(m_children[index]);
        m_children.erase(m_children.begin() + static_cast<std::ptrdiff_t>(index));
        m_weights.erase(m_weights.begin() + static_cast<std::ptrdiff_t>(index));
        removed->SetParent(nullptr);
        removed->SetWindow(nullptr);
    }
    Reflow();
}

float SplitView::GetChildWeight(const std::size_t index) const
{
    return index < m_weights.size() ? m_weights[index] : 1.0f;
}

void SplitView::SplitChild(DockView& target, std::unique_ptr<DockView> added,
                           const DockSplitOrientation orientation, const bool before, const float share)
{
    const auto index = IndexOfChild(target);
    if (!added || index == static_cast<std::size_t>(-1))
        return;
    if (m_children.size() == 1u)
        m_orientation = orientation;
    if (orientation == m_orientation)
    {
        const float weight = m_weights[index] * share;
        m_weights[index] -= weight;
        AddChild(std::move(added), index + (before ? 0u : 1u), weight);
        return;
    }

    auto split = std::make_unique<SplitView>(orientation);
    split->AddChild(std::move(m_children[index]), 0u, 1.0f - share);
    split->AddChild(std::move(added), before ? 0u : 1u, share);
    split->SetParent(this);
    split->SetWindow(GetWindow());
    split->SetDPI(GetDPI());
    m_children[index] = std::move(split);
    Reflow();
}

void SplitView::RefreshSizeConstraints()
{
    const bool horizontal = m_orientation == DockSplitOrientation::Horizontal;
    float minAxis = 0.0f;
    float minCross = 0.0f;
    float maxAxis = 0.0f;
    float maxCross = 0.0f;
    bool unboundedAxis = false;
    bool unboundedCross = false;
    for (const auto& child : m_children)
    {
        if (child->IsSplitView())
            static_cast<SplitView*>(child.get())->RefreshSizeConstraints();
        const auto& minimum = child->GetMinSize();
        const auto& maximum = child->GetMaxSize();
        const float fixed = child->GetFixedSize();
        const float axisLimit = fixed > 0.0f ? fixed : (horizontal ? maximum.x : maximum.y);
        const float crossLimit = horizontal ? maximum.y : maximum.x;
        minAxis += fixed > 0.0f ? fixed : (horizontal ? minimum.x : minimum.y);
        minCross = (std::max)(minCross, horizontal ? minimum.y : minimum.x);
        maxAxis += axisLimit;
        maxCross = (std::max)(maxCross, crossLimit);
        unboundedAxis |= axisLimit <= 0.0f;
        unboundedCross |= crossLimit <= 0.0f;
    }
    if (unboundedAxis)
        maxAxis = 0.0f;
    if (unboundedCross)
        maxCross = 0.0f;
    if (!horizontal)
    {
        std::swap(minAxis, minCross);
        std::swap(maxAxis, maxCross);
    }
    SetMinSize({minAxis, minCross});
    SetMaxSize({maxAxis, maxCross});
}

void SplitView::Reflow()
{
    RefreshSizeConstraints();
    if (m_children.empty())
        return;

    const bool horizontal = m_orientation == DockSplitOrientation::Horizontal;
    const NLS::Maths::Rect& rect = GetRect();
    const float axis = horizontal ? rect.width : rect.height;
    m_realSizes.assign(m_children.size(), 0.0f);
    if (axis <= 0.0f)
    {
        for (auto& child : m_children)
            child->SetRect({rect.x, rect.y, 0.0f, 0.0f});
        return;
    }

    m_flexibleIndices = FlexibleIndices();
    float fixedTotal = 0.0f;
    for (std::size_t index = 0u; index < m_children.size(); ++index)
    {
        const float fixed = RoundToPixelGrid(m_children[index]->GetFixedSize(), m_dpi);
        if (fixed <= 0.0f)
            continue;
        const float clamped = (std::min)(fixed, (std::max)(0.0f, axis - fixedTotal));
        m_realSizes[index] = clamped;
        fixedTotal += clamped;
    }

    const float flexibleSpace = (std::max)(0.0f, axis - fixedTotal);
    if (!m_flexibleIndices.empty())
    {
        std::vector<float> weights;
        weights.reserve(m_flexibleIndices.size());
        for (const std::size_t index : m_flexibleIndices)
            weights.push_back((std::max)(0.0f, GetChildWeight(index)));
        m_splitter = SplitterState::FromRelative(weights, FlexibleMinSizes(), FlexibleMaxSizes(), 10.0f);
        m_splitter.RelativeToRealSizes(flexibleSpace, m_dpi);
        for (std::size_t index = 0u; index + 1u < m_splitter.realSizes.size(); ++index)
            m_splitter.DoSplitter(index, index + 1u, 0.0f);
        for (std::size_t index = 0u; index < m_flexibleIndices.size(); ++index)
            m_realSizes[m_flexibleIndices[index]] = m_splitter.realSizes[index];
    }

    // A temporary minimum-size clamp during startup must not replace the saved proportions.
    ApplySizes(m_realSizes);
}

std::vector<std::size_t> SplitView::FlexibleIndices() const
{
    std::vector<std::size_t> indices;
    for (std::size_t index = 0u; index < m_children.size(); ++index)
        if (m_children[index] != nullptr && m_children[index]->GetFixedSize() <= 0.0f)
            indices.push_back(index);
    return indices;
}

std::vector<float> SplitView::FlexibleMinSizes() const
{
    const bool horizontal = m_orientation == DockSplitOrientation::Horizontal;
    std::vector<float> sizes;
    sizes.reserve(m_flexibleIndices.size());
    for (const std::size_t index : m_flexibleIndices)
    {
        const auto& min = m_children[index]->GetMinSize();
        sizes.push_back(horizontal ? min.x : min.y);
    }
    return sizes;
}

std::vector<float> SplitView::FlexibleMaxSizes() const
{
    const bool horizontal = m_orientation == DockSplitOrientation::Horizontal;
    std::vector<float> sizes;
    sizes.reserve(m_flexibleIndices.size());
    for (const std::size_t index : m_flexibleIndices)
    {
        const auto& max = m_children[index]->GetMaxSize();
        sizes.push_back(horizontal ? max.x : max.y);
    }
    return sizes;
}

std::vector<float> SplitView::FlexibleRealSizes() const
{
    std::vector<float> sizes;
    sizes.reserve(m_flexibleIndices.size());
    for (const std::size_t index : m_flexibleIndices)
        sizes.push_back(index < m_realSizes.size() ? m_realSizes[index] : 0.0f);
    return sizes;
}

void SplitView::UpdateWeightsFromRealSizes()
{
    if (m_flexibleIndices.empty())
        return;
    float total = 0.0f;
    for (const std::size_t index : m_flexibleIndices)
        total += (std::max)(0.0f, index < m_realSizes.size() ? m_realSizes[index] : 0.0f);
    if (total <= 0.000001f)
    {
        const float even = 1.0f / static_cast<float>(m_flexibleIndices.size());
        for (const std::size_t index : m_flexibleIndices)
            m_weights[index] = even;
        return;
    }
    for (const std::size_t index : m_flexibleIndices)
        m_weights[index] = (std::max)(0.0f, index < m_realSizes.size() ? m_realSizes[index] : 0.0f) / total;
}

void SplitView::ApplySizes(const std::vector<float>& sizes)
{
    if (m_children.empty())
        return;
    const bool horizontal = m_orientation == DockSplitOrientation::Horizontal;
    const NLS::Maths::Rect& rect = GetRect();
    const float axis = horizontal ? rect.width : rect.height;
    float flexibleSpace = axis;
    float requested = 0.0f;
    for (std::size_t index = 0u; index < m_children.size(); ++index)
    {
        if (m_children[index]->GetFixedSize() > 0.0f)
            flexibleSpace -= sizes[index];
        else
            requested += sizes[index];
    }
    const float scale = requested > flexibleSpace && requested > 0.0f ? (std::max)(0.0f, flexibleSpace) / requested : 1.0f;
    float cursor = 0.0f;
    for (std::size_t index = 0u; index < m_children.size(); ++index)
    {
        float size = (std::max)(0.0f, sizes[index]);
        if (m_children[index]->GetFixedSize() <= 0.0f)
            size *= scale;
        if (index + 1u == m_children.size())
            size = (std::max)(0.0f, axis - cursor);
        const float roundedPos = RoundToPixelGrid(cursor, m_dpi);
        float roundedSize = (std::max)(0.0f, (std::min)(axis, RoundToPixelGrid(cursor + size, m_dpi)) - roundedPos);
        if (index + 1u == m_children.size())
            roundedSize = (std::max)(0.0f, axis - roundedPos);
        const NLS::Maths::Rect childRect = horizontal
            ? NLS::Maths::Rect{rect.x + roundedPos, rect.y, roundedSize, rect.height}
            : NLS::Maths::Rect{rect.x, rect.y + roundedPos, rect.width, roundedSize};
        m_children[index]->SetRect(childRect);
        if (index < m_realSizes.size())
            m_realSizes[index] = roundedSize;
        cursor += size;
    }
}

std::size_t SplitView::FindSplitterAt(const NLS::Maths::Vector2 point) const
{
    if (m_children.size() < 2u || !Contains(GetRect(), point))
        return static_cast<std::size_t>(-1);
    const bool horizontal = m_orientation == DockSplitOrientation::Horizontal;
    const float position = horizontal ? point.x : point.y;
    for (std::size_t index = 0u; index + 1u < m_children.size(); ++index)
    {
        const auto* first = m_children[index].get();
        const auto* second = m_children[index + 1u].get();
        if (first == nullptr || second == nullptr)
            continue;
        if (first->GetFixedSize() > 0.0f || second->GetFixedSize() > 0.0f)
            continue;
        const auto& rect = first->GetRect();
        const float boundary = RoundToPixelGrid(
            horizontal ? rect.x + rect.width : rect.y + rect.height, m_dpi);
        if (std::abs(position - boundary) > kSplitterGrabDistance)
            continue;
        // Tabs and title bar controls take precedence over the splitter's extended hit area.
        const auto* area = FindAreaAt(point);
        if (area && area->IsTabStripVisible() && point.y < area->GetRect().y + area->GetTabHeight())
        {
            std::vector<NLS::Maths::Rect> controls;
            area->CollectTitleBarInteractiveRects(controls);
            if (std::any_of(controls.begin(), controls.end(), [point](const auto& rect)
                            { return Contains(rect, point); }))
                return static_cast<std::size_t>(-1);
        }
        return index;
    }
    return static_cast<std::size_t>(-1);
}

void SplitView::UpdateSplitterCursor()
{
    auto* window = GetWindow();
    if (window == nullptr)
        return;
    m_cursorActive = true;
    window->SetCursor(m_orientation == DockSplitOrientation::Horizontal ? UICursor::ResizeHorizontal : UICursor::ResizeVertical);
}

void SplitView::ClearSplitterCursor()
{
    if (!m_cursorActive)
        return;
    m_cursorActive = false;
    if (auto* window = GetWindow())
        window->SetCursor(UICursor::Default);
}

void SplitView::ClearSplitterCursorRecursive()
{
    ClearSplitterCursor();
    for (const auto& child : m_children)
        if (child != nullptr && child->IsSplitView())
            static_cast<SplitView*>(child.get())->ClearSplitterCursorRecursive();
}

SplitView* SplitView::FindSplitterHoverOwner(const NLS::Maths::Vector2 point)
{
    if (!Contains(GetRect(), point))
        return nullptr;
    if (FindSplitterAt(point) != static_cast<std::size_t>(-1))
        return this;
    for (auto it = m_children.rbegin(); it != m_children.rend(); ++it)
    {
        const auto& child = *it;
        if (child == nullptr || !child->IsVisible() || !child->IsSplitView())
            continue;
        if (auto* owner = static_cast<SplitView*>(child.get())->FindSplitterHoverOwner(point))
            return owner;
    }
    return nullptr;
}

bool SplitView::BeginSplitterDrag(const NLS::Maths::Vector2 point, const uint32_t pointerId)
{
    const std::size_t boundary = FindSplitterAt(point);
    if (boundary == static_cast<std::size_t>(-1))
        return false;
    m_flexibleIndices = FlexibleIndices();
    const auto lower = std::find(m_flexibleIndices.begin(), m_flexibleIndices.end(), boundary);
    if (lower == m_flexibleIndices.end() || lower + 1 == m_flexibleIndices.end())
        return false;
    const std::size_t stateIndex = static_cast<std::size_t>(lower - m_flexibleIndices.begin());
    m_splitter = SplitterState::FromAbsolute(FlexibleRealSizes(),
                                             FlexibleMinSizes(),
                                             FlexibleMaxSizes());
    m_splitter.splitSize = 10.0f;
    m_splitter.currentActiveSplitter = stateIndex;
    const bool horizontal = m_orientation == DockSplitOrientation::Horizontal;
    m_splitter.splitterInitialOffset = RoundToPixelGrid(horizontal ? point.x : point.y, m_dpi);
    m_activeSplitterBoundary = boundary;
    m_splitterPointerId = pointerId;
    m_draggingSplitter = true;
    UpdateSplitterCursor();
    return true;
}

bool SplitView::UpdateSplitterDrag(const NLS::Maths::Vector2 point)
{
    if (!m_draggingSplitter || !m_splitter.IsValid() ||
        m_splitter.currentActiveSplitter + 1u >= m_splitter.realSizes.size())
        return false;
    const bool horizontal = m_orientation == DockSplitOrientation::Horizontal;
    const float position = RoundToPixelGrid(horizontal ? point.x : point.y, m_dpi);
    const float diff = position - m_splitter.splitterInitialOffset;
    if (std::abs(diff) <= 0.01f)
        return true;
    m_splitter.splitterInitialOffset = position;
    m_splitter.DoSplitter(m_splitter.currentActiveSplitter,
        m_splitter.currentActiveSplitter + 1u, diff);

    m_flexibleIndices = FlexibleIndices();
    std::vector<float> sizes(m_children.size(), 0.0f);
    for (std::size_t index = 0u; index < m_children.size(); ++index)
        if (m_children[index]->GetFixedSize() > 0.0f)
            sizes[index] = RoundToPixelGrid(m_children[index]->GetFixedSize(), m_dpi);
    for (std::size_t index = 0u; index < m_flexibleIndices.size() &&
        index < m_splitter.realSizes.size(); ++index)
        sizes[m_flexibleIndices[index]] = m_splitter.realSizes[index];
    ApplySizes(sizes);
    UpdateWeightsFromRealSizes();
    UpdateSplitterCursor();
    return true;
}

bool SplitView::EndSplitterDrag()
{
    if (!m_draggingSplitter)
        return false;
    m_draggingSplitter = false;
    m_activeSplitterBoundary = static_cast<std::size_t>(-1);
    m_splitterPointerId = 0u;
    m_splitter.currentActiveSplitter = static_cast<std::size_t>(-1);
    return true;
}

void SplitView::CancelSplitterDrag()
{
    ClearSplitterCursor();
    m_draggingSplitter = false;
    m_activeSplitterBoundary = static_cast<std::size_t>(-1);
    m_splitterPointerId = 0u;
    m_splitter.currentActiveSplitter = static_cast<std::size_t>(-1);
    for (const auto& child : m_children)
        if (child != nullptr && child->IsSplitView())
            static_cast<SplitView*>(child.get())->CancelSplitterDrag();
}

bool SplitView::HasActiveSplitter(const uint32_t pointerId) const
{
    return m_draggingSplitter && m_splitterPointerId == pointerId;
}

SplitView* SplitView::FindActiveSplitterView()
{
    if (m_draggingSplitter)
        return this;
    for (const auto& child : m_children)
        if (child != nullptr && child->IsSplitView())
            if (auto* found = static_cast<SplitView*>(child.get())->FindActiveSplitterView())
                return found;
    return nullptr;
}

void SplitView::SetWindow(DockWindow* window)
{
    DockView::SetWindow(window);
    for (auto& child : m_children)
        if (child != nullptr)
            child->SetWindow(window);
}

void SplitView::SetDPI(const float pixelsPerPoint)
{
    if (GetDPI() == pixelsPerPoint)
        return;
    DockView::SetDPI(pixelsPerPoint);
    for (auto& child : m_children)
        if (child != nullptr)
            child->SetDPI(pixelsPerPoint);
    Reflow();
}

bool SplitView::BuildFrame(NLS::UI::UIDrawSnapshot& snapshot, const uint64_t frameId)
{
    if (m_children.empty())
        return false;

    bool painted = false;
    const bool horizontal = m_orientation == DockSplitOrientation::Horizontal;
    float cursor = horizontal ? GetRect().x : GetRect().y;
    for (std::size_t index = 0u; index < m_children.size(); ++index)
    {
        const auto& child = m_children[index];
        if (index > 0u && m_drawSeparators && child->GetFixedSize() <= 0.0f)
        {
            if (horizontal)
            {
                snapshot.AddQuad(cursor - 1.0f, GetRect().y, cursor, GetRect().y + GetRect().height,
                    kSeparatorColour, NLS::UI::UIClipIndexNone, 0u, 1u);
            }
            else
            {
                snapshot.AddQuad(GetRect().x, cursor - 1.0f, GetRect().x + GetRect().width, cursor,
                    kSeparatorColour, NLS::UI::UIClipIndexNone, 0u, 1u);
            }
        }
        if (child != nullptr && child->IsVisible() && !child->IsNativeSurface())
            painted = child->BuildFrame(snapshot, frameId) || painted;
        cursor = horizontal ? child->GetRect().x + child->GetRect().width
                            : child->GetRect().y + child->GetRect().height;
    }
    return painted;
}

bool SplitView::Dispatch(const UIInputEvent& input)
{
    if (m_draggingSplitter)
    {
        switch (input.type)
        {
        case UIEventType::PointerMove:
            (void)UpdateSplitterDrag(input.position);
            return true;
        case UIEventType::PointerUp:
            (void)EndSplitterDrag();
            return true;
        case UIEventType::PointerCancel:
            CancelSplitterDrag();
            return true;
        default:
            return true;
        }
    }

    if (input.type == UIEventType::PointerMove)
    {
        if (FindSplitterAt(input.position) != static_cast<std::size_t>(-1))
        {
            UpdateSplitterCursor();
            return true;
        }
        // Leaving this split view's splitter hands the cursor back; without this the resize
        // cursor sticks because pane input never learns the splitter claimed it. Clear the
        // whole subtree: a fast move may land in a sibling branch without this split view
        // (or an intermediate one) ever seeing a miss move.
        ClearSplitterCursorRecursive();
    }
    if (input.type == UIEventType::PointerDown && input.mouseButton == 0u && BeginSplitterDrag(input.position, input.pointerId))
        return true;

    for (auto it = m_children.rbegin(); it != m_children.rend(); ++it)
    {
        const auto& child = *it;
        if (child == nullptr || !child->IsVisible() || child->IsNativeSurface() || !Contains(child->GetRect(), input.position))
            continue;
        return child->Dispatch(input);
    }
    return false;
}

void SplitView::CollectAreas(std::vector<DockArea*>& areas) const
{
    for (const auto& child : m_children)
    {
        if (child == nullptr)
            continue;
        if (child->IsDockArea())
            areas.push_back(static_cast<DockArea*>(child.get()));
        else if (child->IsSplitView())
            static_cast<SplitView*>(child.get())->CollectAreas(areas);
    }
}

DockArea* SplitView::GetFirstArea() const
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    return areas.empty() ? nullptr : areas.front();
}

DockArea* SplitView::FindAreaAt(const NLS::Maths::Vector2 point) const
{
    for (const auto& child : m_children)
    {
        if (child == nullptr || !Contains(child->GetRect(), point))
            continue;
        if (child->IsDockArea())
            return static_cast<DockArea*>(child.get());
        if (child->IsSplitView())
            return static_cast<SplitView*>(child.get())->FindAreaAt(point);
    }
    return nullptr;
}

DockArea* SplitView::FindAreaContaining(const GUIView& view) const
{
    for (const auto& child : m_children)
    {
        if (child == nullptr)
            continue;
        if (child->IsDockArea())
        {
            auto* area = static_cast<DockArea*>(child.get());
            if (area->ContainsPane(view))
                return area;
        }
        else if (child->IsSplitView())
        {
            if (auto* found = static_cast<SplitView*>(child.get())->FindAreaContaining(view))
                return found;
        }
    }
    return nullptr;
}

std::size_t SplitView::GetPaneCount() const
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    std::size_t count = 0u;
    for (const auto* area : areas)
        count += area != nullptr ? area->GetPaneCount() : 0u;
    return count;
}

GUIView* SplitView::GetPane(const std::size_t index) const
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    std::size_t remaining = index;
    for (auto* area : areas)
    {
        if (area == nullptr)
            continue;
        const std::size_t count = area->GetPaneCount();
        if (remaining < count)
            return area->GetPane(remaining);
        remaining -= count;
    }
    return nullptr;
}

GUIView* SplitView::GetSelectedAt(const NLS::Maths::Vector2 point) const
{
    auto* area = FindAreaAt(point);
    return area != nullptr ? area->GetSelectedAt(point) : nullptr;
}

std::size_t SplitView::HitTestTab(const NLS::Maths::Vector2 point) const
{
    auto* area = FindAreaAt(point);
    if (area == nullptr)
        return static_cast<std::size_t>(-1);
    const std::size_t local = area->HitTestTab(point);
    if (local == static_cast<std::size_t>(-1))
        return local;
    const GUIView* view = area->GetPane(local);
    if (view == nullptr)
        return static_cast<std::size_t>(-1);
    const std::size_t count = GetPaneCount();
    for (std::size_t index = 0u; index < count; ++index)
        if (GetPane(index) == view)
            return index;
    return static_cast<std::size_t>(-1);
}

NLS::Maths::Rect SplitView::GetTabRect(const std::size_t index) const
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    std::size_t remaining = index;
    for (auto* area : areas)
    {
        if (area == nullptr)
            continue;
        const std::size_t count = area->GetPaneCount();
        if (remaining < count)
            return area->GetTabRect(remaining);
        remaining -= count;
    }
    return {};
}

DockDropZone SplitView::HitTestDropZone(const NLS::Maths::Vector2 point) const
{
    auto* area = FindAreaAt(point);
    return area != nullptr ? area->HitTestDropZone(point) : DockDropZone::None;
}

NLS::Maths::Rect SplitView::GetDropPreviewRect(const DockDropZone zone) const
{
    if (auto* area = FindActiveTabDragArea())
        return area->GetDropPreviewRect(zone);
    if (auto* area = GetFirstArea())
        return area->GetDropPreviewRect(zone);
    return {};
}

bool SplitView::DockPane(GUIView& view, const DockDropZone zone)
{
    return DockPane(view, zone, nullptr);
}

bool SplitView::DockPane(GUIView& view, const DockDropZone zone, GUIView* targetView)
{
    auto* window = GetWindow();
    if (window == nullptr)
        return false;
    auto* target = targetView != nullptr ? FindAreaContaining(*targetView) : FindAreaContaining(view);
    if (target == nullptr)
        target = GetFirstArea();
    return window->DockPane(view, zone, target);
}

bool SplitView::RemovePane(GUIView& view)
{
    auto* area = FindAreaContaining(view);
    if (area == nullptr)
        return false;
    area->DetachPane(view);

    SplitView* parent = area->GetParent();
    if (parent != nullptr && area->GetPaneCount() == 0u)
    {
        (void)parent->RemoveChild(*area);
        while (parent != nullptr && parent->GetChildCount() == 0u)
        {
            SplitView* grandParent = parent->GetParent();
            if (grandParent == nullptr)
                break;
            (void)grandParent->RemoveChild(*parent);
            parent = grandParent;
        }
    }
    return true;
}

DockDropZone SplitView::HitTestRootDropZone(const NLS::Maths::Vector2 point,
    NLS::Maths::Rect& previewRect) const
{
    const auto& rect = GetRect();
    const DockDropZone zones[] = { DockDropZone::Bottom, DockDropZone::Top,
        DockDropZone::Left, DockDropZone::Right };
    for (const auto zone : zones)
    {
        if (Contains(RootEdgeRect(rect, zone), point))
        {
            previewRect = RootPreviewRect(rect, zone);
            return zone;
        }
    }
    return DockDropZone::None;
}

DockArea* SplitView::InsertRootDock(GUIView& view, const DockDropZone zone, const float thickness,
    std::string identity)
{
    if (zone == DockDropZone::None)
        return nullptr;
    const bool before = zone == DockDropZone::Left || zone == DockDropZone::Top;
    const bool wantsVertical = zone == DockDropZone::Top || zone == DockDropZone::Bottom;
    const DockSplitOrientation wanted = wantsVertical
        ? DockSplitOrientation::Vertical : DockSplitOrientation::Horizontal;
    const float axis = wantsVertical ? GetRect().height : GetRect().width;
    const float share = axis > 0.0f ? (std::clamp)(thickness / axis, 0.0f, 1.0f) : 0.5f;

    auto area = std::make_unique<DockArea>(std::move(identity));
    DockArea* inserted = area.get();
    inserted->AddPane(view);
    inserted->Select(0u);

    if (m_orientation == wanted || m_children.size() < 2)
    {
        m_orientation = wanted;
        // Reflow normalizes weights. Use the current extents so only neighbours that
        // need to make room for the preview move, starting at the dropped edge.
        float remaining = (std::clamp)(thickness, 0.0f, (std::max)(0.0f, axis));
        float reserved = 0.0f;
        for (std::size_t offset = 0u; offset < m_children.size(); ++offset)
        {
            const auto index = before ? offset : m_children.size() - 1u - offset;
            const auto& child = *m_children[index];
            if (child.GetFixedSize() > 0.0f)
                continue;
            const auto& rect = child.GetRect();
            const auto& minimum = child.GetMinSize();
            const float size = wantsVertical ? rect.height : rect.width;
            const float limit = wantsVertical ? minimum.y : minimum.x;
            const float taken = (std::min)(remaining, (std::max)(0.0f, size - limit));
            if (axis > 0.0f)
                m_weights[index] = size - taken;
            remaining -= taken;
            reserved += taken;
        }
        AddChild(std::move(area), before ? 0u : m_children.size(), axis > 0.0f ? reserved : 1.0f);
    }
    else
    {
        // Preserve this object: a host may hold a stable pointer to the workspace root. Move the old
        // contents into a child SplitView and turn this node into the new orientation.
        auto content = std::make_unique<SplitView>(m_orientation);
        content->m_children = std::move(m_children);
        content->m_weights = std::move(m_weights);
        for (auto& child : content->m_children)
            if (child != nullptr)
                child->SetParent(content.get());
        m_children.clear();
        m_weights.clear();
        m_orientation = wanted;
        content->SetDPI(GetDPI());
        content->SetParent(this);
        content->SetWindow(GetWindow());
        m_children.push_back(std::move(content));
        m_weights.push_back(1.0f - share);
        AddChild(std::move(area), before ? 0u : 1u, share);
    }
    return inserted;
}

std::string SplitView::CaptureLayout() const
{
    std::ostringstream out;
    CaptureNode(*this, out);
    return out.str();
}

bool SplitView::RestoreLayout(const std::string_view text,
    const std::function<GUIView*(std::string_view)>& lookup, std::string* error)
{
    std::vector<std::string> lines;
    std::istringstream stream{std::string(text)};
    std::string line;
    while (std::getline(stream, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (!line.empty())
            lines.push_back(line);
    }
    if (lines.empty())
    {
        if (error) *error = "empty dock layout";
        return false;
    }

    std::size_t cursor = 0u;
    struct PendingLeaf
    {
        DockArea* area;
        uint32_t selection;
        std::vector<std::string> panes;
    };
    std::vector<PendingLeaf> leaves;
    std::function<std::unique_ptr<DockView>(std::string&, std::size_t)> parse =
        [&](std::string& failure, const std::size_t depth) -> std::unique_ptr<DockView>
    {
        if (depth > 128u)
        {
            failure = "dock layout nesting exceeds the parser limit";
            return nullptr;
        }
        if (cursor >= lines.size())
        {
            failure = "truncated dock layout";
            return nullptr;
        }
        const auto tokens = SplitTabs(lines[cursor++]);
        if (tokens.empty() || tokens[0].empty())
        {
            failure = "malformed dock layout";
            return nullptr;
        }

        if (tokens[0] == "L")
        {
            if (tokens.size() < 2u)
            {
                failure = "leaf without selection";
                return nullptr;
            }
            uint32_t selected = 0u;
            const auto parsed = std::from_chars(tokens[1].data(), tokens[1].data() + tokens[1].size(), selected);
            if (parsed.ec != std::errc() || parsed.ptr != tokens[1].data() + tokens[1].size())
            {
                failure = "invalid leaf selection";
                return nullptr;
            }
            auto area = std::make_unique<DockArea>("leaf-" + std::to_string(leaves.size()));
            leaves.push_back({area.get(), selected, {tokens.begin() + 2, tokens.end()}});
            return area;
        }

        if (tokens[0] != "S" || tokens.size() < 3u || (tokens[1] != "H" && tokens[1] != "V"))
        {
            failure = "malformed split";
            return nullptr;
        }

        auto split = std::make_unique<SplitView>(tokens[1] == "H"
            ? DockSplitOrientation::Horizontal : DockSplitOrientation::Vertical);
        std::size_t count = 2u;
        std::vector<float> weights;
        if (tokens.size() >= 4u)
        {
            uint32_t parsedCount = 0u;
            const auto parsed = std::from_chars(tokens[2].data(), tokens[2].data() + tokens[2].size(), parsedCount);
            if (parsed.ec != std::errc() || parsed.ptr != tokens[2].data() + tokens[2].size() || parsedCount == 0u)
            {
                failure = "invalid split child count";
                return nullptr;
            }
            count = parsedCount;
            if (tokens.size() != 3u + count)
            {
                failure = "split weight count mismatch";
                return nullptr;
            }
            for (std::size_t index = 0u; index < count; ++index)
            {
                bool ok = false;
                const float weight = ParseFloat(tokens[3u + index], ok);
                if (!ok || weight < 0.0f)
                {
                    failure = "invalid split weight";
                    return nullptr;
                }
                weights.push_back(weight);
            }
        }
        else
        {
            bool ok = false;
            const float ratio = ParseFloat(tokens[2], ok);
            if (!ok || ratio < 0.0f || ratio > 1.0f)
            {
                failure = "invalid split ratio";
                return nullptr;
            }
            weights.push_back(ratio);
            weights.push_back(1.0f - ratio);
        }

        for (std::size_t index = 0u; index < count; ++index)
        {
            auto child = parse(failure, depth + 1u);
            if (!child)
                return nullptr;
            split->AddChild(std::move(child), static_cast<std::size_t>(-1), weights[index]);
        }
        return split;
    };

    std::string failure;
    auto root = parse(failure, 0u);
    if (!root || cursor != lines.size())
    {
        if (error)
            *error = root ? "unexpected trailing dock nodes" : failure;
        return false;
    }
    // Looking up a pane can consume its identity in the host. Bind only after validating the whole tree.
    std::unordered_set<GUIView*> attached;
    for (const auto& leaf : leaves)
    {
        std::size_t selected = 0u;
        for (std::size_t index = 0; index < leaf.panes.size(); ++index)
        {
            if (leaf.panes[index].empty())
                continue;
            auto* pane = lookup(leaf.panes[index]);
            if (!pane || !attached.insert(pane).second)
                continue;
            if (index <= leaf.selection)
                selected = leaf.area->GetPaneCount();
            leaf.area->AddPane(*pane);
        }
        if (leaf.area->GetPaneCount() > 0u)
            leaf.area->Select(selected);
    }
    SetChildrenFromRoot(std::move(root));
    return true;
}

void SplitView::SetChildrenFromRoot(std::unique_ptr<DockView> root)
{
    std::vector<std::unique_ptr<DockView>> children;
    std::vector<float> weights;
    DockSplitOrientation orientation = m_orientation;
    if (root != nullptr)
    {
        if (root->IsSplitView())
        {
            auto* split = static_cast<SplitView*>(root.get());
            orientation = split->m_orientation;
            children = std::move(split->m_children);
            weights = std::move(split->m_weights);
            root.reset();
        }
        else
        {
            children.push_back(std::move(root));
            weights.push_back(1.0f);
        }
    }

    ClearChildren();
    m_orientation = orientation;
    m_children = std::move(children);
    m_weights = std::move(weights);
    for (auto& child : m_children)
    {
        if (child == nullptr)
            continue;
        child->SetParent(this);
        child->SetWindow(GetWindow());
        child->SetDPI(GetDPI());
    }
    Reflow();
}

void SplitView::ToggleMaximize(GUIView& view)
{
    if (auto* window = GetWindow())
        window->ToggleMaximize(view);
}

bool SplitView::IsMaximized() const
{
    const auto* window = GetWindow();
    return window != nullptr && window->IsMaximized();
}

GUIView* SplitView::GetMaximizedView() const
{
    const auto* window = GetWindow();
    return window != nullptr ? window->GetMaximizedView() : nullptr;
}

bool SplitView::ConsumeMaximizeChange()
{
    auto* window = GetWindow();
    return window != nullptr && window->ConsumeMaximizeChange();
}

DockArea* SplitView::FindActiveTabDragArea() const
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    for (auto* area : areas)
        if (area != nullptr && area->IsTabDragActive())
            return area;
    return nullptr;
}

DockArea* SplitView::FindPointerInteractionArea(const uint32_t pointerId) const
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    for (auto* area : areas)
        if (area != nullptr && area->HasActivePointerInteraction(pointerId))
            return area;
    return nullptr;
}

bool SplitView::IsTabDragActive() const
{
    return FindActiveTabDragArea() != nullptr;
}

bool SplitView::IsDraggingTab() const
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    for (auto* area : areas)
        if (area != nullptr && area->IsDraggingTab())
            return true;
    return false;
}

DockDropZone SplitView::GetDragPreviewZone() const
{
    if (auto* area = FindActiveTabDragArea())
        return area->GetDragPreviewZone();
    return DockDropZone::None;
}

NLS::Maths::Rect SplitView::GetDragPreviewRect() const
{
    if (auto* area = FindActiveTabDragArea())
        return area->GetDragPreviewRect();
    return {};
}

void SplitView::CancelTabDrag()
{
    std::vector<DockArea*> areas;
    CollectAreas(areas);
    for (auto* area : areas)
        if (area != nullptr)
            area->CancelTabDrag();
}
} // namespace NLS::UI
